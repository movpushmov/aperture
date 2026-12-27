"""Check automatic numbering and synchronization across release targets."""
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest import TestCase

from release_version import apply, choose
from version import root, version, plist


class ReleaseVersionTests(TestCase):
    def setUp(self):
        self.published = [dict(tag_name='v0.3.10', draft=False, prerelease=False)]

    def test_default_and_explicit_version(self):
        self.assertEqual(choose('0.3.10', '', self.published), '0.3.11')
        self.assertEqual(choose('0.3.10', '0.4.0', self.published), '0.4.0')
        self.assertEqual(choose('0.4.0', '', self.published), '0.4.0')
        self.assertEqual(choose('0.3.9', '', self.published), '0.3.11')
        self.assertEqual(choose('0.3.10', '', []), '0.3.10')

    def test_refuse_duplicate_downgrade_or_invalid_input(self):
        for requested in ['0.3.10', '0.3.9', '0.03.12', '1.2.65536', '256.1.0', '1.256.0', '1.0', 'v1.2.3', '1.2.3\nref=main']:
            with self.subTest(requested=requested), self.assertRaises(ValueError):
                choose('0.3.10', requested, self.published)
        self.published.append(dict(tag_name='v0.3.11', draft=True, prerelease=False))
        with self.assertRaises(ValueError):
            choose('0.3.10', '', self.published)

    def test_version_is_consistent_and_idempotent(self):
        with TemporaryDirectory() as temp:
            dest = Path(temp)
            for name in ['project.json', 'macos/Info.plist', 'src/aperture/version.te',
                         'windows/app.rc', 'windows/README.txt', 'scripts/version.py']:
                (dest/name).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(root/name, dest/name)
            target = choose(version, '', [dict(tag_name='v'+version, draft=False, prerelease=False)])
            build = plist['CFBundleVersion']
            apply(dest, version, target, build)
            apply(dest, target, target, str(int(build)+1))
            checked = subprocess.check_output([sys.executable, dest/'scripts/version.py'], text=True)
            self.assertEqual(checked.strip(), target)
            self.assertIn(f'<string>{int(build)+1}</string>', (dest/'macos/Info.plist').read_text())
