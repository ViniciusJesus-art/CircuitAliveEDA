"""Offline publication tests: partial uploads, provenance and overwrite safety."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
from release_test_support import artifact, VERSION, COMMIT, PACKAGE_NAMES
import release


class IncrementalReleaseTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        for kind in PACKAGE_NAMES:
            artifact(self.directory, kind)
        self.existing = None
        self.tag_sha = None
        self.policy = {'enabled': False}
        self.repo = {'permissions': {'push': True}}
        self.state = {'commit': COMMIT, 'dirty': False}
        for name, value in [('source_identity', lambda root: self.state),
                            ('api', self.api), ('remote_release', lambda repo, tag: self.existing)]:
            mock = patch.object(release, name, side_effect=value)
            mock.start()
            self.addCleanup(mock.stop)
        self.command_mock = patch.object(release, 'run')
        self.run = self.command_mock.start()
        self.addCleanup(self.command_mock.stop)

    def api(self, repo, path):
        if not path: return self.repo
        if path == 'immutable-releases': return self.policy
        if path == 'commits/' + COMMIT: return {'sha': COMMIT}
        if path.startswith('git/matching-refs/tags/'):
            return ([{'ref': 'refs/tags/v' + VERSION, 'object': {'type': 'commit', 'sha': self.tag_sha}}]
                    if self.tag_sha else [])
        raise AssertionError(path)

    def existing_release(self, assets=None, **changes):
        self.tag_sha = COMMIT
        self.existing = dict(tag_name='v' + VERSION, draft=False,
                             body='Custom description\n' + release.MARKER + json.dumps({'version': VERSION, 'commit': COMMIT}) + ' -->',
                             name='Custom title', prerelease=True, immutable=False, assets=assets or [])
        self.existing.update(changes)

    def upload(self, formats='exe', **kwargs):
        return release.upload(self.directory, VERSION, COMMIT, 'owner/repo', formats, **kwargs)

    def commands(self):
        return [call.args for call in self.run.call_args_list]

    def test_first_machine_creates_exact_tag_then_draft_uploads_and_publishes(self):
        result = self.upload('rpm,appimage')
        commands = self.commands()
        self.assertEqual(commands[0][:4], ('gh', 'api', '--method', 'POST'))
        payload = json.loads(self.run.call_args_list[0].kwargs['input'])
        self.assertEqual(payload, {'ref': 'refs/tags/v' + VERSION, 'sha': COMMIT})
        create = next(c for c in commands if c[:3] == ('gh', 'release', 'create'))
        self.assertIn('--verify-tag', create)
        self.assertIn('--prerelease', create)
        self.assertIn('--draft', create)
        self.assertNotIn('--clobber', sum((list(c) for c in commands), []))
        self.assertEqual(result['pending'], ['deb', 'exe'])
        self.assertEqual(commands[-1][:3], ('gh', 'release', 'edit'))
        self.assertIn('--draft=false', commands[-1])

    def test_windows_can_follow_linux_and_linux_can_follow_windows(self):
        for previous, selection in [('rpm', 'exe'), ('exe', 'rpm,appimage')]:
            with self.subTest(previous=previous):
                previous_name = PACKAGE_NAMES[previous]
                self.existing_release([{'name': previous_name, 'digest': 'sha256:unrelated'}])
                before = dict(self.existing)
                self.run.reset_mock()
                self.upload(selection)
                commands = self.commands()
                self.assertTrue(all(c[:3] == ('gh', 'release', 'upload') for c in commands))
                self.assertFalse(any(c[-1].endswith(previous_name) for c in commands))
                self.assertEqual(self.existing, before)

    def test_repeated_identical_upload_is_a_noop(self):
        self.existing_release()
        self.upload()
        uploaded = [Path(c[-1]) for c in self.commands()]
        self.existing['assets'] = [{'name': p.name, 'digest': 'sha256:' + hashlib.sha256(p.read_bytes()).hexdigest()}
                                   for p in uploaded]
        self.run.reset_mock()
        result = self.upload()
        self.run.assert_not_called()
        self.assertEqual(result['uploaded'], [])
        self.assertEqual(set(result['unchanged']), {p.name for p in uploaded})

    def test_conflicting_asset_requires_replace_before_any_remote_mutation(self):
        self.existing_release([{'name': PACKAGE_NAMES['exe'], 'digest': 'sha256:' + '0' * 64}])
        with self.assertRaisesRegex(ValueError, '--replace'):
            self.upload()
        self.run.assert_not_called()
        self.upload(replace=True)
        commands = self.commands()
        self.assertIn('--clobber', commands[0])
        self.assertNotIn('--clobber', commands[1])  # New auxiliary archive.

    def test_tag_on_another_commit_is_never_moved_even_with_replace(self):
        self.existing_release()
        self.tag_sha = 'b' * 40
        with self.assertRaisesRegex(ValueError, 'another commit'):
            self.upload(replace=True)
        self.run.assert_not_called()

    def test_existing_tag_is_reused_without_moving_it(self):
        self.tag_sha = COMMIT
        self.upload()
        self.assertFalse(any(c[:2] == ('gh', 'api') for c in self.commands()))

    def test_immutable_policy_missing_permission_and_unknown_policy_fail_closed(self):
        for policy, repo in [({'enabled': True}, self.repo), ({}, self.repo),
                             ({'enabled': False}, {'permissions': {'push': False}})]:
            with self.subTest(policy=policy, repo=repo):
                self.policy, self.repo = policy, repo
                with self.assertRaises(ValueError): self.upload()
                self.run.assert_not_called()

    def test_immutable_existing_release_is_rejected(self):
        self.existing_release(immutable=True)
        with self.assertRaisesRegex(ValueError, 'immutable'): self.upload()
        self.run.assert_not_called()

    def test_dirty_checkout_and_wrong_package_commit_are_rejected(self):
        self.state = {'commit': COMMIT, 'dirty': True}
        with self.assertRaisesRegex(ValueError, 'local changes'): self.upload()
        self.run.assert_not_called()
        self.state = {'commit': COMMIT, 'dirty': False}
        artifact(self.directory, 'exe', commit='b' * 40)
        with self.assertRaisesRegex(ValueError, 'provenance'): self.upload()
        self.run.assert_not_called()

    def test_missing_provenance_does_not_become_trusted_by_cli_arguments(self):
        (self.directory / (PACKAGE_NAMES['exe'] + '.metadata.json')).unlink()
        with self.assertRaisesRegex(ValueError, 'provenance'): self.upload()
        self.run.assert_not_called()

    def test_api_failure_never_creates_a_release(self):
        with patch.object(release, 'api', side_effect=subprocess.CalledProcessError(1, 'gh')):
            with self.assertRaises(subprocess.CalledProcessError): self.upload()
        self.run.assert_not_called()

    def test_partial_upload_is_resumed_without_recompiling_or_replacing(self):
        attempts = []
        def fail_auxiliary(*args, **kwargs):
            attempts.append(args)
            if args[:3] == ('gh', 'release', 'upload') and args[-1].endswith('.zip'):
                raise subprocess.CalledProcessError(1, args)
        self.run.side_effect = fail_auxiliary
        with self.assertRaises(subprocess.CalledProcessError): self.upload()
        self.assertFalse(any(c[:3] == ('gh', 'release', 'edit') for c in attempts))
        exe = self.directory / PACKAGE_NAMES['exe']
        self.existing_release([{'name': exe.name, 'digest': 'sha256:' + release.digest(exe)}], draft=True)
        self.run.side_effect = None
        self.run.reset_mock()
        result = self.upload()
        self.assertEqual(result['uploaded'], ['CircuitAliveEDA-exe-auxiliares.zip'])
        self.assertEqual(self.commands()[-1][:3], ('gh', 'release', 'edit'))

    def test_release_marker_cannot_disagree_with_tag_identity(self):
        self.existing_release(body=release.MARKER + json.dumps({'version': VERSION, 'commit': 'b' * 40}) + ' -->')
        with self.assertRaisesRegex(ValueError, 'another version or commit'): self.upload()
        self.run.assert_not_called()

    def test_annotated_tag_is_resolved_to_its_commit(self):
        def annotated(repo, path):
            if path.startswith('git/matching-refs'):
                return [{'ref': 'refs/tags/v' + VERSION, 'object': {'type': 'tag', 'sha': 'c' * 40}}]
            return {'object': {'type': 'commit', 'sha': COMMIT}}
        with patch.object(release, 'api', side_effect=annotated):
            self.assertEqual(release.tag_commit('owner/repo', 'v' + VERSION), COMMIT)

    def test_legacy_release_without_provenance_is_not_silently_trusted(self):
        self.existing_release([{'name': PACKAGE_NAMES['rpm'], 'digest': 'sha256:' + 'b' * 64}], body='Old release')
        with self.assertRaisesRegex(ValueError, 'lack verifiable provenance'):
            self.upload()
        self.run.assert_not_called()

    def test_legacy_asset_without_api_digest_is_compared_by_content(self):
        asset = {'name': PACKAGE_NAMES['exe']}
        def download(*args, **kwargs):
            destination = Path(args[args.index('--dir') + 1])
            (destination / asset['name']).write_bytes(b'MZ fixture')
        with patch.object(release, 'run', side_effect=download):
            self.assertEqual(release.remote_digest('owner/repo', 'v' + VERSION, asset),
                             hashlib.sha256(b'MZ fixture').hexdigest())


if __name__ == '__main__':
    unittest.main()
