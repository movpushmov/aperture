"""Assemble public source, portable archives, and clean-install packages."""
from pathlib import Path, PurePosixPath
from tempfile import TemporaryDirectory
from version import root, version
import hashlib
import io
import os
import re
import shutil
import stat
import subprocess
import sys
import zipfile

from distribution import artifacts, check_installer, installers, targets

top_files = {'.gitattributes', '.gitignore', 'LICENSE', 'README.md', 'README.ru.md',
             'APERTURE-NODES.md', 'PLUGINS.md', 'project.json',
             'build-macos.sh', 'build-windows.sh', 'build-linux.sh'}
trees = {'.github', 'docs', 'examples', 'linux', 'macos', 'scripts', 'site', 'src', 'tests', 'updater', 'windows'}
ignore = {'.git', '.teyra', '__pycache__', '.cache', '.build', 'dist', '.DS_Store'}
sensitive = {'.ssh', '.aws', '.idea', '.vscode', '.codex', 'profiling', 'TASKS.md', 'PARITY.md'}
private_extensions = {'.key', '.pem', '.p12', '.pfx', '.mobileprovision', '.log', '.dSYM', '.pdb', '.pyc'}
bundles = {'.aplugin', '.apack', '.anode', '.yasip-plugin', '.aproj', '.zip'}
# Do not print matching bytes to the public Actions log.
secrets = re.compile(rb'(?:gh[pousr]_[A-Za-z0-9]{32,}|github_pat_[A-Za-z0-9_]{30,}|'
                     rb'\bAKIA[A-Z0-9]{16}\b|-----BEGIN (?:[A-Z0-9]+ )?PRIVATE KEY-----\s+[A-Za-z0-9+/]{24,}|'
                     rb'https?://[^\s/:@]{1,100}:[^\s/@]{1,100}@)')
paths = re.compile(rb'(?:/[U]sers/(?!Shared/)[^/\x00\n ]+/|/[V]olumes/|/[p]rivate/[v]ar/folders/|'
                   rb'/[v]ar/folders/|[A-Za-z]:[\\/]Users[\\/](?!runneradmin[\\/])[^\\/\x00\n ]+[\\/]|'
                   rb'/[h]ome/[^/ \x00\n]+/(?:Documents|Downloads|Desktop|projects)/)')

def safe_name(name):
    p = PurePosixPath(name)
    if (not p.parts or p.is_absolute() or str(p) != name or '..' in p.parts or
        '\\' in name or ':' in name or p.suffix in private_extensions or
        any(part in sensitive | ignore or part.startswith(('.env', '._')) for part in p.parts)):
        raise ValueError(f'Unexpected file in release: {name}')
    return p

def scan(data, name, depth=0):
    for pattern, label in ((paths, 'local path'), (secrets, 'possible credential')):
        if pattern.search(data):
            raise ValueError(f'{label} in {name}')
    if b'\x00' in data:
        for key in ('/'+'Users/', '/'+'private/'+'var/folders/', '\\'+'Users\\', '/'+'Volumes/'):
            if key.encode('utf-16le') in data:
                raise ValueError(f'Local UTF-16 path in {name}')
    if PurePosixPath(name).suffix in bundles or data.startswith(b'PK\x03\x04'):
        if depth > 4:
            raise ValueError(f'Excessive archive nesting in {name}')
        with zipfile.ZipFile(io.BytesIO(data)) as nested:
            verify_zip(nested, depth=depth+1)

def verify_zip(zip_file, prefix=None, depth=0):
    seen = set()
    total = 0
    for entry in zip_file.infolist():
        name = entry.filename.rstrip('/')
        path = safe_name(name)
        total += entry.file_size
        if (name.casefold() in seen or (prefix and path.parts[0] != prefix) or
            stat.S_ISLNK(entry.external_attr >> 16) or entry.flag_bits & 1 or
            total > 2 * 1024**3 or entry.file_size > 512 * 1024**2):
            raise ValueError(f'Invalid ZIP entry: {name}')
        seen.add(name.casefold())
        if not entry.is_dir():
            scan(zip_file.read(entry), name, depth)
    if not seen:
        raise ValueError('Empty package')

def sources():
    for name in sorted(top_files | trees):
        if not (root/name).exists():
            raise ValueError(f'Missing {name}')
    if (root/'.git').exists():
        names = subprocess.check_output(['git', 'ls-files', '-z'], cwd=root).decode().split('\0')
        files = [root/n for n in names if n]
    else:
        files = [root/name for name in top_files]
        for name in trees:
            for parent, dirs, names in os.walk(root/name):
                dirs[:] = [d for d in dirs if d not in ignore]
                if any((Path(parent)/d).is_symlink() for d in dirs):
                    raise ValueError('Unexpected source symlink')
                files.extend(Path(parent)/n for n in names if n not in ignore and not n.startswith('._'))
    for path in sorted(files):
        rel = path.relative_to(root)
        if (path.is_symlink() or not path.is_file() or (rel.parts[0] not in trees and
            str(rel) not in top_files) or str(rel).startswith('macos/visual/')):
            raise ValueError(f'Unexpected source: {rel}')
        safe_name(rel.as_posix())
        yield path

def make_source(archive):
    folder = f'Aperture-{version}'
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as package:
        for path in sources():
            name = folder+'/'+path.relative_to(root).as_posix()
            entry = zipfile.ZipInfo(name)
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.external_attr = (stat.S_IFREG | (0o755 if path.stat().st_mode & 0o111 else 0o644)) << 16
            package.writestr(entry, path.read_bytes())
    with zipfile.ZipFile(archive) as package:
        verify_zip(package, folder)
        for name in top_files | {'.github/workflows/release.yml', 'examples/Aperture-Branches.aproj',
                                 'tests/fixtures/xisf-r2-mixed.xisf'}:
            package.getinfo(folder+'/'+name)

def check_build(target, archive):
    mac = target.startswith('macOS')
    prefix = 'Aperture.app' if mac else 'Aperture'
    contents = prefix+'/Contents' if mac else prefix
    binary = contents+'/MacOS/' if mac else contents+'/'
    exe = '.exe' if target.startswith('Windows') else ''
    with zipfile.ZipFile(archive) as package:
        verify_zip(package, prefix)
        helper = 'aperture-mcp' if mac else 'Resources/aperture-mcp'
        for name in ['Aperture', 'aperture-update', 'aperture-cli', helper]:
            item = package.getinfo(binary+name+exe)
            if not item.file_size or (not exe and not (item.external_attr >> 16) & 0o111):
                raise ValueError(f'Invalid executable {item.filename}')
        for name in ['teyra', 'wasm-ld', 'opt', 'llvm-objdump', 'git-reader']:
            package.getinfo(contents+'/Resources/NodeSDK/bin/'+name+exe)
        package.getinfo(contents+'/Resources/NodeSDK/bin/std/.teyra-standard-bundle.json')
        if package.read(contents+'/Resources/Aperture.version').decode().strip() != version:
            raise ValueError(f'Wrong release version for {target}')

def main():
    dist = root/'dist'
    dist.mkdir(exist_ok=True)
    base = f'Aperture-{version}-'
    with TemporaryDirectory(dir=dist) as temp:
        staging = Path(temp)/'release'
        staging.mkdir()
        make_source(staging/(base+'source.zip'))
        print('Source verified', flush=True)
        if sys.argv[1:] == ['--check-source']:
            return
        for target in targets:
            name = base+target+'.zip'
            check_build(target, dist/name)
            shutil.copyfile(dist/name, staging/name)
            print('Verified', name, flush=True)
            for package in installers(version, target):
                check_installer(dist/package)
                shutil.copyfile(dist/package, staging/package)
                print('Verified', package, flush=True)
        lines = [hashlib.sha256((staging/name).read_bytes()).hexdigest()+'  '+name+'\n'
                 for name in artifacts(version)]
        (staging/'SHA256SUMS').write_text(''.join(lines))
        output = dist/'release'
        if output.exists():
            if output.is_symlink() or any(p.is_symlink() or not p.is_file() or not (p.name == 'SHA256SUMS' or
                re.fullmatch(r'Aperture-\d+\.\d+\.\d+-(?:(?:macOS-arm64|Windows-x64|Linux-x64|source)\.zip|'
                             r'Windows-x64\.(?:msi|exe)|Linux-x64\.deb|macOS-arm64\.dmg)', p.name))
                for p in output.iterdir()):
                raise ValueError('Move unrelated files out of dist/release before packaging')
            output.rename(Path(temp)/'previous')
        try:
            staging.rename(output)
        except OSError:
            if (Path(temp)/'previous').exists():
                (Path(temp)/'previous').rename(output)
            raise
        print(''.join(lines), end='')

if __name__ == '__main__':
    main()
