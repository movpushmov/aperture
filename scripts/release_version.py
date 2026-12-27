"""Select the release number once and apply it identically on every runner."""
import os
import re
import sys
from pathlib import Path

import publish
import version


def parts(value):
    if not re.fullmatch(r'(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}', value):
        raise ValueError('Expected a stable x.y.z version')
    result = tuple(map(int, value.split('.')))
    if max(result[:2]) > 255 or result[2] > 65535:
        raise ValueError('Version exceeds the Windows Installer limit of 255.255.65535')
    return result


def choose(current, requested, releases):
    latest = max((publish.numbered(r['tag_name']) for r in releases
                  if not r['draft'] and not r['prerelease']), default=())
    if requested:
        target = requested
    elif parts(current) > latest:
        target = current
    else:
        major, minor, patch = latest
        target = f'{major}.{minor}.{patch + 1}'
    if parts(target) < parts(current):
        raise ValueError('Version must not go backwards')
    publish.check_version('v' + target, releases)
    return target


def apply(root, current, target, build):
    if parts(target) < parts(current):
        raise ValueError('Refusing to downgrade a checkout')
    if target == current:
        return
    new_build = str(int(build) + 1)
    if int(new_build) > 65535:
        raise ValueError('Windows build number exceeds 65535')
    old_numeric = current.replace('.', ',') + ',' + build
    new_numeric = target.replace('.', ',') + ',' + new_build
    changes = {}
    for filename in ('project.json', 'macos/Info.plist', 'windows/app.rc',
                     'windows/README.txt', 'src/aperture/version.te'):
        path = root / filename
        text = path.read_text(encoding='utf-8')
        if filename == 'windows/app.rc':
            if text.count(old_numeric) != 2:
                raise ValueError('Inconsistent Windows build number')
            text = text.replace(old_numeric, new_numeric)
        if filename == 'macos/Info.plist':
            key = '<string>' + build + '</string>'
            if text.count(key) != 1:
                raise ValueError('Inconsistent CFBundleVersion')
            text = text.replace(key, '<string>' + new_build + '</string>')
        expected = 2 if filename == 'windows/app.rc' else 1
        if text.count(current) != expected:
            raise ValueError('Unexpected version field in ' + filename)
        changes[path] = text.replace(current, target)
    for path, text in changes.items():
        path.write_text(text, encoding='utf-8')


if __name__ == '__main__':
    if sys.argv[1:] == ['plan']:
        target = choose(version.version, os.getenv('REQUESTED_VERSION', '').strip(),
                        publish.releases(os.environ['GH_REPO']))
        with Path(os.environ['GITHUB_OUTPUT']).open('a') as f:
            print('version=' + target, file=f)
        print('Preparing Aperture ' + target)
    elif len(sys.argv) == 3 and sys.argv[1] == 'apply':
        apply(version.root, version.version, sys.argv[2], version.plist['CFBundleVersion'])
    else:
        raise SystemExit('Usage: release_version.py plan | apply x.y.z')
