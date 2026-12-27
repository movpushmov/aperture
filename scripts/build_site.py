"""Build a static site with direct download links from a verified release.

    gh api repos/movpushmov/aperture/releases/latest | python3 scripts/build_site.py dist/site

To preview without network access use --preview. The output directory must
not exist. Only the site's public files and the listed examples are copied.
"""
from argparse import ArgumentParser
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
from tempfile import TemporaryDirectory

from distribution import artifacts
from version import root

repo = 'https://github.com/movpushmov/aperture'
resources = (
    'mark.svg', 'style.css', 'locale.js', 'aperture.js',
    'assets/helix.jpg', 'assets/orion.jpg', 'assets/manrope-OFL.txt',
    'assets/manrope-cyrillic.woff2', 'assets/manrope-latin.woff2',
)
shared = (
    '.github/assets/graph.png', '.github/assets/graph-en.png',
    'examples/Aperture-Branches.aproj', 'examples/teyra-gain/Orion.apack',
)


def downloads(release):
    tag = release.get('tag_name', '')
    if (not re.fullmatch(r'v[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}', tag)
            or release.get('draft') is not False or release.get('prerelease') is not False
            or release.get('html_url') != f'{repo}/releases/tag/{tag}'):
        raise ValueError('Expected a stable Aperture release')
    number = tag[1:]
    expected = set(artifacts(number)) | {'SHA256SUMS'}
    urls = {}
    for asset in release['assets']:
        name = asset['name']
        if name not in expected:
            continue
        url = f'{repo}/releases/download/{tag}/{name}'
        if (name in urls or asset['state'] != 'uploaded' or asset['size'] <= 0
                or asset['browser_download_url'] != url):
            raise ValueError('Invalid or ambiguous release asset: ' + name)
        urls[name] = url
    if expected != set(urls):
        raise ValueError('Missing assets: ' + ', '.join(sorted(expected - set(urls))))
    return number, urls


def bind_links(page, release):
    version, urls = downloads(release)
    page = page.replace('data-version=""', f'data-version="{version}"')
    page = page.replace('<span>GitHub Releases</span>', f'<span>v{version}</span>')
    for name, url in urls.items():
        if name.endswith('-source.zip'):
            continue
        key = name.removeprefix(f'Aperture-{version}-')
        marker = f'data-file="{key}" href="{repo}/releases/latest"'
        if page.count(marker) != 1:
            raise ValueError('Missing or duplicate download button: ' + key)
        page = page.replace(marker, f'data-file="{key}" href="{url}"')
    return page


def build(output, release):
    if output.exists() or output.is_symlink():
        raise FileExistsError('Choose a new directory for the site')
    output.parent.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(dir=output.parent, prefix='.aperture-site-') as tmp:
        destination = Path(tmp) / 'aperture'
        (destination / 'assets').mkdir(parents=True)
        page = (root / 'site/index.html').read_text(encoding='utf-8')
        if release is not None:
            page = bind_links(page, release)
        for item in resources:
            path = root / 'site' / item
            if path.is_symlink() or not path.is_file():
                raise ValueError('Missing resource: ' + item)
            # Hash scripts and styles so a new deployment never reuses stale JS.
            if path.suffix in ('.js', '.css'):
                digest = hashlib.sha256(path.read_bytes()).hexdigest()[:12]
                name = f'{path.stem}.{digest}{path.suffix}'
                page = page.replace('"' + item + '"', '"' + name + '"')
            else:
                name = item
            shutil.copyfile(path, destination / name)
        for item in shared:
            path = root / item
            ref = '../' + item
            if path.is_symlink() or not path.is_file() or page.count(ref) != 1:
                raise ValueError('Check example reference: ' + item)
            page = page.replace(ref, 'assets/' + path.name)
            shutil.copyfile(path, destination / 'assets' / path.name)
        if '../' in page:
            raise ValueError('Found an unresolved resource')
        (destination / 'index.html').write_text(page, encoding='utf-8')
        destination.rename(output)


if __name__ == '__main__':
    parser = ArgumentParser(description='Build the static Aperture site.')
    parser.add_argument('output', type=Path)
    parser.add_argument('--preview', action='store_true', help='Skip reading a release from stdin')
    args = parser.parse_args()
    build(args.output, None if args.preview else json.load(sys.stdin))
