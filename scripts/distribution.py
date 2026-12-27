"""Release inventory shared by packing, checking, and publishing."""
from pathlib import Path

targets = ('Windows-x64', 'Linux-x64', 'macOS-arm64')
installer_types = {
    'Windows-x64': ('exe', 'msi'),
    'Linux-x64': ('deb',),
    'macOS-arm64': ('dmg',),
}


def installers(version, target):
    return [f'Aperture-{version}-{target}.{suffix}' for suffix in installer_types[target]]


def artifacts(version):
    names = [f'Aperture-{version}-{target}.zip' for target in (*targets, 'source')]
    for target in targets:
        names.extend(installers(version, target))
    return sorted(names)


def check_installer(path):
    """Check the expected container, including the volume trailer on a DMG."""
    path = Path(path)
    magic = {'.msi': bytes.fromhex('d0cf11e0a1b11ae1'), '.exe': b'MZ',
             '.dmg': b'koly', '.deb': b'!<arch>\n'}
    if (path.suffix not in magic or path.is_symlink() or not path.is_file() or
            not 1024 * 1024 < path.stat().st_size <= 512 * 1024 * 1024):
        raise ValueError(f'Missing or invalid installer: {path.name}')
    signature = magic[path.suffix]
    with path.open('rb') as source:
        if path.suffix == '.dmg':
            source.seek(-512, 2)
        if source.read(len(signature)) != signature:
            raise ValueError(f'Invalid installer format: {path.name}')
