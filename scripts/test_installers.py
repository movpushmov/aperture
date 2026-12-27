"""Offline checks of native package inputs, release names, and platform boundaries."""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import TestCase
import stat
import zipfile

import distribution
import installers


class Installers(TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.temp = Path(folder.name)

    def write_zip(self, *members):
        path = self.temp / 'payload.zip'
        with zipfile.ZipFile(path, 'w') as z:
            for name, mode in members:
                info = zipfile.ZipInfo(name)
                info.external_attr = mode << 16
                z.writestr(info, b'Aperture')
        return path

    def test_names(self):
        names = distribution.artifacts('1.2.3')
        self.assertEqual(len(set(names)), 8)
        for target, suffix in [('Windows-x64', 'msi'), ('Windows-x64', 'exe'),
                               ('Linux-x64', 'deb'), ('macOS-arm64', 'dmg')]:
            self.assertIn(f'Aperture-1.2.3-{target}.{suffix}', names)
            self.assertIn(f'Aperture-1.2.3-{target}.zip', names)

    def test_unpack_keeps_tools_executable(self):
        payload = self.write_zip(('Aperture/bin', stat.S_IFREG | 0o755))
        app = installers.unpack(payload, self.temp / 'output', 'Aperture')
        self.assertTrue((app / 'bin').stat().st_mode & 0o111)

    def test_no_escape_links_or_windows_collisions(self):
        mode = stat.S_IFREG | 0o644
        for invalid in [[('Aperture/../outside', mode)], [('wrong/file', mode)],
                        [('Aperture/b', stat.S_IFLNK | 0o777)],
                        [('Aperture/b', mode), ('Aperture/B', mode)]]:
            with self.subTest(names=invalid), self.assertRaises(ValueError):
                installers.unpack(self.write_zip(*invalid), self.temp / 'out', 'Aperture')

    def test_major_upgrade_preserves_component_ids_and_sdk_coverage(self):
        app = self.temp / 'Aperture'
        (app / 'Resources').mkdir(parents=True)
        for item in ['Aperture.exe', 'Resources/aperture.ico', 'Resources/.standard-library.json']:
            (app / item).write_text('data')
        current = installers.make_wxs(app, '1.2.3')
        next_release = installers.make_wxs(app, '1.3.0')
        self.assertNotEqual(current.find('Product').get('Id'), next_release.find('Product').get('Id'))
        self.assertEqual(current.find('Product').get('UpgradeCode'), next_release.find('Product').get('UpgradeCode'))
        before = {e.get('Guid') for e in current.findall('.//Component')}
        self.assertEqual(before, {e.get('Guid') for e in next_release.findall('.//Component')})
        self.assertEqual(len(before), 3)
        self.assertEqual(len(current.findall('.//Shortcut')), 1)
        self.assertEqual({e.get('Id') for e in current.findall('.//ComponentRef')},
                         {e.get('Id') for e in current.findall('.//Component')})

    def test_container_signatures(self):
        for suffix, marker in [('exe', b'MZ'), ('deb', b'!<arch>\n'), ('dmg', b'koly'),
                               ('msi', bytes.fromhex('d0cf11e0a1b11ae1'))]:
            with self.subTest(extension=suffix):
                package = self.temp / ('example.' + suffix)
                with package.open('wb') as output:
                    output.truncate(2 << 20)
                with self.assertRaises(ValueError):
                    distribution.check_installer(package)
                with package.open('r+b') as output:
                    if suffix == 'dmg':
                        output.seek(-512, 2)
                    output.write(marker)
                distribution.check_installer(package)
