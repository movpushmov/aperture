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

        conditions = current.findall('Product/Condition')
        self.assertTrue(any('RollbackDisabled' in c.text for c in conditions))
        self.assertEqual('amus', current.find("Product/Property[@Id='REINSTALLMODE']").get('Value'))
        plan = installers.snapshot_list(app)
        self.assertEqual(3, plan.count('Call ProtectFile'))
        self.assertIn('Aperture.exe', plan)
        self.assertIn(r'Resources\.standard-library.json', plan)
        plan = installers.recovery_header(app)
        self.assertIn('L"Aperture.exe"', plan)
        self.assertIn(r'L"Resources\\.standard-library.json"', plan)
        (app / 'unsafe$0').touch()
        with self.assertRaises(ValueError):
            installers.snapshot_list(app)

    def test_msi_removal_is_after_commit_and_repair_does_not_run_on_uninstall(self):
        actions = ['CostInitialize', 'InstallInitialize', 'ProcessComponents', 'InstallFiles',
                   'CreateShortcuts', 'RegisterProduct', 'PublishProduct', 'InstallFinalize']
        rows = [(name, '', 100 * (i + 1)) for i, name in enumerate(actions)]
        rows.extend([('FindRelatedProducts', '', 25), ('AperturePrevious', installers.previous_condition, 50),
                     ('LaunchConditions', '', 60)])
        rows.extend([('CostFinalize', '', 130), ('ApertureMenu', 'ALLUSERS', 150), ('InstallValidate', '', 180)])
        rows.extend((name, installers.recovery_condition, 210 + i)
                    for i, (name, _) in enumerate(installers.recovery_actions))
        repair = ('RepairAperture', installers.repair_condition, 99)
        retire = ('RemoveExistingProducts', installers.upgrade_condition, 900)
        installers.check_transaction(rows + [repair, retire])
        for unsafe in [(retire[0], retire[1], n) for n in (150, 500, 800)] + [(retire[0], '', 900)]:
            with self.assertRaises(ValueError):
                installers.check_transaction(rows + [repair, unsafe])
        with self.assertRaises(ValueError):
            installers.check_transaction(rows + [('RepairAperture', 'Installed', 99), retire])

        for target, _ in (('AperturePrevious', 1), ('ApertureMenu', 1), *installers.recovery_actions):
            invalid = [(a, '' if a == target else c, i) for a, c, i in rows]
            with self.assertRaises(ValueError):
                installers.check_transaction(invalid + [repair, retire])

    def test_fallback_matches_earlier_shipped_msi_ids_only(self):
        old = ['{7CED58E9-0054-578C-8767-8ABA127929AC}', '{76344971-567E-5D21-B3C3-D881189831E6}']
        self.assertEqual(old, installers.previous_codes('0.3.13'))
        self.assertEqual(old[:1], installers.previous_codes('0.3.12'))
        self.assertEqual([], installers.previous_codes('0.3.11'))
        self.assertLessEqual(len(installers.previous_codes('8.2.65535')), 11)

    def test_backup_only_uses_literal_package_paths(self):
        app = self.temp / 'Aperture'
        app.mkdir()
        for name in ['bad:name', 'quoted"', 'wild*', 'file?', 'file.', 'end ', 'line\nfeed', 'bad\\dir']:
            path = app / name
            path.touch()
            with self.subTest(name=name), self.assertRaises(ValueError):
                installers.recovery_header(app)
            path.unlink()
        (app / 'shortcut').symlink_to(self.temp)
        with self.assertRaises(ValueError):
            installers.recovery_header(app)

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
