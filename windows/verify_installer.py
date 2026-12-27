"""Exercise both Windows installation paths on a disposable hosted runner."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile


def check(archive):
    if sys.platform != 'win32' or os.environ.get('GITHUB_ACTIONS') != 'true':
        raise RuntimeError('The install/uninstall test runs on a clean Windows runner')
    location = Path(os.environ['ProgramFiles']) / 'Aperture'
    shortcut = Path(os.environ['ProgramData']) / 'Microsoft/Windows/Start Menu/Programs/Aperture.lnk'
    if location.exists() or shortcut.exists():
        raise RuntimeError('Aperture is already installed')
    msi = archive.with_suffix('.msi')
    setup = archive.with_suffix('.exe')
    msiexec = Path(os.environ['SystemRoot']) / 'System32/msiexec.exe'
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / 'install.log'
        env = dict(os.environ, APERTURE_HOME=tmp, APERTURE_NODE_DIR=tmp, YASIP_PLUGIN_DIR=tmp)

        def installer(*args):
            result = subprocess.run(args, timeout=240)
            if result.returncode not in (0, 3010):
                if log.is_file():
                    lines = log.read_text(encoding='utf-16', errors='replace').splitlines()
                    for i, line in enumerate(lines):
                        if 'Return value 3' in line:
                            print('\n'.join(lines[max(i-6, 0):i+1]))
                            break
                raise RuntimeError(f'{Path(args[0]).name} returned {result.returncode}')

        for method in ('MSI', 'EXE'):
            print('Installing', method, flush=True)
            if method == 'MSI':
                installer(msiexec, '/i', msi, '/qn', '/norestart', '/L*v', log)
            else:
                installer(setup, '/S')
            try:
                if not (location / 'Aperture.exe').is_file() or not shortcut.is_file():
                    raise RuntimeError('Missing installed application or Start menu entry')
                if (location / 'Resources/Installation').read_text().strip() != 'msi':
                    raise RuntimeError('Missing package type for updates')
                with zipfile.ZipFile(archive) as z:
                    for info in z.infolist():
                        item = location / info.filename.split('/', 1)[1]
                        if item.stat().st_size != info.file_size:
                            raise RuntimeError('Unexpected size of ' + info.filename)
                subprocess.run([location / 'aperture-cli.exe', 'gpu'], check=True, cwd=tmp, env=env, timeout=45)
                subprocess.run([location / 'Resources/NodeSDK/bin/teyra.exe', '--version'],
                               check=True, cwd=tmp, env=env, timeout=45)
            finally:
                installer(msiexec, '/x', msi, '/qn', '/norestart', '/L*v', log)
            if (location / 'Aperture.exe').exists() or shortcut.exists():
                raise RuntimeError('Windows Installer left the application or its shortcut behind')
            print(method, 'install, CLI, compiler and removal passed', flush=True)


if __name__ == '__main__':
    check(Path(sys.argv[1]).resolve(strict=True))
