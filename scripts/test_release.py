"""Offline tests for privacy checks and the release transaction."""
import hashlib
import io
import json
import os
from pathlib import Path
import re
from tempfile import TemporaryDirectory
from unittest import TestCase, mock
import zipfile

import publish
import release


class SourceTests(TestCase):
    def test_release_actions_use_consistent_full_commit_ids(self):
        workflow = (release.root / '.github/workflows/release.yml').read_text(encoding='utf-8')
        pins = {}
        for line, text in enumerate(workflow.splitlines(), 1):
            step = re.match(r'^\s*(?:-\s+)?uses:\s*(\S+)', text)
            if not step or step[1].startswith('./'):
                continue
            action, _, revision = step[1].partition('@')
            with self.subTest(line=line, action=action):
                self.assertRegex(revision, r'^[0-9a-f]{40}$')
                self.assertEqual(pins.setdefault(action, revision), revision)
        self.assertIn('actions/upload-artifact', pins)

    def test_reject_local_paths_and_credentials(self):
        for data in [b'/' + b'Users/demo/Desktop/sample.fits',
                     ('C:' + '\\Users\\demo\\sample.fits').encode('utf-16le'),
                     b'ghp_' + b'X' * 36,
                     b'-----BEGIN OPENSSH PRIVATE KEY-----\n' + b'A' * 45]:
            with self.assertRaises(ValueError):
                release.scan(data, 'test.bin')

    def test_reject_hidden_files_and_nested_private_data(self):
        for path in ['../escape', 'test/.env', 'keys/identity.pem', 'a/.DS_Store', 'foo/.teyra/build']:
            with self.assertRaises(ValueError):
                release.safe_name(path)
        data = io.BytesIO()
        with zipfile.ZipFile(data, 'w') as package:
            package.writestr('nested.json', b'/private/' + b'var/folders/temporary')
        with self.assertRaises(ValueError):
            release.scan(data.getvalue(), 'test.apack')


class PublishTests(TestCase):
    def test_monotonic_version(self):
        entry = {'draft': False, 'prerelease': False, 'tag_name': 'v1.10.0'}
        for tag in ['v1.9.0', 'v1.10.0']:
            with self.assertRaises(ValueError):
                publish.check_version(tag, [entry])
        publish.check_version('v1.11.0', [entry])

    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.sha = 'e' * 40
        self.tag = 'v' + publish.version
        hashes = []
        for name in release.artifacts(publish.version):
            file = self.folder/name
            file.write_bytes(name.encode())
            hashes.append(hashlib.sha256(file.read_bytes()).hexdigest() + '  ' + file.name + '\n')
        (self.folder/'SHA256SUMS').write_text(''.join(hashes))
        self.assets = [dict(name=n, digest='sha256:'+h, state='uploaded', size=(self.folder/n).stat().st_size)
                       for n,h in publish.checksums(self.folder).items()]

    def transaction(self, assets, expect_success):
        draft = dict(draft=True, prerelease=False, target_commitish=self.sha, tag_name=self.tag, assets=assets)
        calls = []

        def github(*args):
            if args[0] == 'api':
                if 'matching-refs' in args[-1]:
                    return '[]'
                return json.dumps([[draft]] if calls else [[]])
            calls.append(args)
            return 'ok'

        env = {'GH_REPO':'example/aperture', 'GITHUB_SHA':self.sha, 'GITHUB_EVENT_NAME':'workflow_dispatch'}
        with mock.patch.dict(os.environ, env), mock.patch.object(publish, 'gh', github), \
                mock.patch.object(publish.time, 'sleep'), mock.patch('builtins.print'):
            if expect_success:
                publish.main(self.folder)
                self.assertEqual(calls[-1], ('release', 'edit', self.tag, '--draft=false', '--latest'))
            else:
                with self.assertRaises(ValueError):
                    publish.main(self.folder)
                self.assertFalse(any(cmd[1] == 'edit' for cmd in calls))
            self.assertIn('--draft', calls[0])

    def test_publish_verified_assets(self):
        self.transaction(self.assets, True)

    def test_failed_upload_cannot_be_made_latest(self):
        self.transaction(self.assets[:-1], False)
        self.assets[0]['digest'] = 'sha256:'+'0'*64
        self.transaction(self.assets, False)

    def test_installer_required_and_no_unverified_extras(self):
        msi = self.folder/f'Aperture-{publish.version}-Windows-x64.msi'
        msi.rename(self.folder/'other.msi')
        with self.assertRaises(ValueError):
            publish.checksums(self.folder)

    def test_modified_artifact_fails_locally(self):
        (self.folder/self.assets[0]['name']).write_bytes(b'corrupt')
        with self.assertRaises(ValueError):
            publish.checksums(self.folder)
