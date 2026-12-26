"""Reject a release when a platform or the updater would report another version."""
from pathlib import Path
import json
import plistlib
import re

root = Path(__file__).resolve().parents[1]
version = json.loads((root/'project.json').read_text())['version']
if not re.fullmatch(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}', version):
    raise SystemExit('Expected a stable x.y.z version')
plist = plistlib.loads((root/'macos/Info.plist').read_bytes())
rc = (root/'windows/app.rc').read_text()
numeric = version.replace('.', ',') + ',' + plist['CFBundleVersion']
if (plist['CFBundleShortVersionString'] != version or
    any(f'{key} {numeric}\n' not in rc for key in ('FILEVERSION','PRODUCTVERSION')) or
    any(f'"{key}", "{version}"' not in rc for key in ('FileVersion','ProductVersion')) or
    f'"{version}"' not in (root/'src/aperture/version.te').read_text() or
    version not in (root/'windows/README.txt').read_text().splitlines()[0]):
    raise SystemExit('Update the app version in project.json, version.te, Info.plist, app.rc and windows/README.txt')
if __name__ == '__main__':
    print(version)
