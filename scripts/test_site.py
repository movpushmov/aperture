"""Offline contract for the public page and the CI release inventory."""
from html.parser import HTMLParser
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from build_site import build, downloads, repo
from distribution import artifacts, targets
from version import root


def fixture(version='0.3.11'):
    release = dict(tag_name='v' + version, draft=False, prerelease=False,
                   html_url=f'{repo}/releases/tag/v{version}', assets=[])
    for name in artifacts(version) + ['SHA256SUMS']:
        release['assets'].append(dict(name=name, state='uploaded', size=1234,
            browser_download_url=f'{repo}/releases/download/v{version}/{name}'))
    return release


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.ids = []
        self.links = []
        self.files = {}
        self.code = ''
        self.in_code = False
        self.feed(path.read_text(encoding='utf-8'))

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if 'id' in attrs:
            self.ids.append(attrs['id'])
        self.links.extend(attrs[key] for key in ('href', 'src', 'data-ru') if key in attrs)
        if 'data-file' in attrs:
            self.files[attrs['data-file']] = attrs['href']
        if tag == 'code':
            self.in_code = True

    def handle_endtag(self, tag):
        if tag == 'code':
            self.in_code = False

    def handle_data(self, data):
        if self.in_code:
            self.code += data


class SiteTest(unittest.TestCase):
    def test_site_is_self_contained_and_points_to_the_verified_build(self):
        with TemporaryDirectory() as folder:
            output = Path(folder) / 'website'
            release = fixture('1.23.4')
            build(output, release)
            page = Page(output / 'index.html')
            self.assertEqual(len(page.ids), len(set(page.ids)))
            for link in page.links:
                if link.startswith('#'):
                    self.assertIn(link[1:], page.ids)
                elif not link.startswith('https://'):
                    self.assertTrue((output / link).is_file(), link)
                    self.assertTrue((output / link).resolve().is_relative_to(output.resolve()))
            for target in targets:
                self.assertIn(target + '.zip', page.files)
            _, urls = downloads(release)
            self.assertEqual(set(page.files.values()), {
                url for name, url in urls.items() if not name.endswith('-source.zip')})
            self.assertEqual((root / 'examples/Aperture-Branches.aproj').read_bytes(),
                             (output / 'assets/Aperture-Branches.aproj').read_bytes())
            self.assertEqual(''.join(page.code.split()), ''.join(
                (root / 'examples/teyra-gain/gain.te').read_text().split()))
            with self.assertRaises(FileExistsError):
                build(output, None)

    def test_rejects_unpublished_incomplete_or_redirected_releases(self):
        for change in [dict(draft=True), dict(prerelease=True), dict(tag_name='v../1'),
                       dict(html_url='https://example.org'), dict(assets=[])]:
            with self.assertRaises(ValueError):
                downloads({**fixture(), **change})
        for change in [dict(size=0), dict(state='open'), dict(browser_download_url='https://example.org')]:
            release = fixture()
            release['assets'][0].update(change)
            with self.assertRaises(ValueError):
                downloads(release)
        duplicate = fixture()
        duplicate['assets'].append(duplicate['assets'][0])
        with self.assertRaises(ValueError):
            downloads(duplicate)

    def test_preview_never_guesses_release_urls(self):
        with TemporaryDirectory() as folder:
            output = Path(folder) / 'website'
            build(output, None)
            page = Page(output / 'index.html')
            self.assertEqual(set(page.files.values()), {repo + '/releases/latest'})


if __name__ == '__main__':
    unittest.main()
