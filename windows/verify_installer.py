"""Exercise installation, rollback and repair on a clean Windows runner."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import zipfile


def msi_log(file):
    if not file.is_file():
        return ''
    data = file.read_bytes()
    return data.decode('utf-16' if b'\0' in data[:64] else 'utf-8', errors='replace')


def check(archive, fixtures):
    if sys.platform != 'win32' or os.environ.get('GITHUB_ACTIONS') != 'true':
        raise RuntimeError('The install/uninstall test runs on a clean Windows runner')
    location = Path(os.environ['ProgramFiles']) / 'Aperture'
    shortcut = Path(os.environ['ProgramData']) / 'Microsoft/Windows/Start Menu/Programs/Aperture.lnk'
    exe = location / 'Aperture.exe'
    if location.exists() or shortcut.exists():
        raise RuntimeError('Aperture is already installed')
    msi = archive.with_suffix('.msi')
    setup = archive.with_suffix('.exe')
    msiexec = Path(os.environ['SystemRoot']) / 'System32/msiexec.exe'
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / 'install.log'
        env = dict(os.environ, APERTURE_HOME=tmp, APERTURE_NODE_DIR=tmp, YASIP_PLUGIN_DIR=tmp,
                   TEMP=tmp, TMP=tmp)

        def install(file, action='/i', *, failure=False):
            log.unlink(missing_ok=True)
            wrapper = file.suffix == '.exe'
            args = [file, '/S'] if wrapper else [msiexec, action, file, '/qn', '/norestart', '/L*v', log]
            result = subprocess.run(args, timeout=240, env=env)
            if failure:
                logs = list(Path(tmp).glob('*.tmp.log')) if wrapper else [log]
                if result.returncode != 1603 or not any('ApertureTestFailure' in msi_log(f) for f in logs):
                    raise RuntimeError(f'{file.name} failed outside the injected failure point ({result.returncode})')
            elif result.returncode not in (0, 3010):
                lines = msi_log(log).splitlines()
                for i, line in enumerate(lines):
                    if 'Return value 3' in line:
                        print('\n'.join(lines[max(i-6, 0):i+1]))
                        break
                raise RuntimeError(f'{file.name} returned {result.returncode}')

        def verify_cleanup():
            if any(location.parent.glob('Aperture.restore-*')):
                raise RuntimeError('Aperture left an obsolete installer backup in Program Files')

        def verify():
            verify_cleanup()
            if not exe.is_file() or not shortcut.is_file():
                raise RuntimeError('Missing installed application or Start menu entry')
            if (location / 'Resources/Installation').read_text().strip() != 'msi':
                raise RuntimeError('Missing package type for updates')
            with zipfile.ZipFile(archive) as z:
                for info in z.infolist():
                    item = location / info.filename.split('/', 1)[1]
                    with item.open('rb') as f, z.open(info) as entry:
                        if hashlib.file_digest(f, 'sha256').digest() != hashlib.file_digest(entry, 'sha256').digest():
                            raise RuntimeError('Unexpected installed bytes in ' + info.filename)
            subprocess.run([location / 'Resources/aperture-mcp.exe', '--version'], check=True, cwd=tmp, env=env, timeout=30)
            subprocess.run([location / 'aperture-cli.exe', 'gpu'], check=True, cwd=tmp, env=env, timeout=45)
            subprocess.run([location / 'Resources/NodeSDK/bin/teyra.exe', '--version'],
                           check=True, cwd=tmp, env=env, timeout=45)

        def remove():
            install(msi, '/x')
            if exe.exists() or shortcut.exists():
                raise RuntimeError('Windows Installer left the application or its shortcut behind')

        # A missing GUI with a registered product must be repairable by
        # relaunching the original installer, without touching user files.
        for file in (msi, setup):
            install(file)
            verify()
            shutil.move(exe, Path(tmp) / ('hidden-' + file.suffix[1:]))
            install(file)
            verify()
            remove()
            print(file.suffix, 'clean install, repair and uninstall passed', flush=True)

        for suffix, file in (('msi', msi), ('exe', setup)):
            install(fixtures / 'baseline.msi')
            original = {p: p.read_bytes() for p in location.rglob('*') if p.is_file()}
            note = location / 'session.aproj'
            note.write_bytes(b'keep this project')
            install(fixtures / ('failure.' + suffix), failure=True)
            verify_cleanup()
            if note.read_bytes() != b'keep this project':
                raise RuntimeError('Failed update modified a user project')
            if not shortcut.exists() or any(p.read_bytes() != data for p, data in original.items()):
                raise RuntimeError('Interrupted update lost the installed application or shortcut')
            # Retry the exact version that failed before the real upgrade.
            # The first attempt may have lost the old UpgradeCode association.
            install(fixtures / 'retry.msi')
            if (location / 'Resources/Aperture.version').read_text().strip() != '0.0.2':
                raise RuntimeError('Retry after a failed upgrade did not install the new version')
            verify_cleanup()
            install(file)
            verify()
            remove()
            if note.read_bytes() != b'keep this project':
                raise RuntimeError('Update modified a user project')
            note.unlink()
            print(file.suffix, 'late failure, rollback, upgrade and cleanup passed', flush=True)


if __name__ == '__main__':
    check(Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]).resolve(strict=True))
