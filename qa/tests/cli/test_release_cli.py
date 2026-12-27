"""CLI planning and orchestration, without compilation or publication."""
import contextlib
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from release_test_support import VERSION, COMMIT, artifact
import release_cli as cli


class ReleaseCliTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.state = {'commit': COMMIT, 'dirty': False, 'changes': 'unchanged'}
        for target, value in [('ROOT', self.root), ('source_identity', self.state), ('host_platform', 'fedora')]:
            mock = patch.object(cli, target, return_value=value) if target != 'ROOT' else patch.object(cli, target, value)
            mock.start()
            self.addCleanup(mock.stop)
        for target, value in [('system', 'Linux'),
                              ('freedesktop_os_release', {'ID': 'fedora', 'VERSION_ID': '44'})]:
            mock = patch.object(cli.platform, target, return_value=value)
            mock.start()
            self.addCleanup(mock.stop)
        # Linux planning can also be exercised by the offline suite on Windows.
        for name in ('getuid', 'getgid'):
            mock = patch.object(cli.os, name, return_value=1000, create=True)
            mock.start()
            self.addCleanup(mock.stop)
        self.execution = patch.object(cli, 'execute')
        self.execute = self.execution.start()
        self.addCleanup(self.execution.stop)
        self.out = io.StringIO()
        self.redirect = contextlib.redirect_stdout(self.out)
        self.redirect.__enter__()
        self.addCleanup(self.redirect.__exit__, None, None, None)

    def main(self, *arguments):
        return cli.main(['--tag', 'v' + VERSION, *arguments])

    def test_dry_run_does_not_build_download_write_or_publish(self):
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}), \
             patch.object(cli.release, 'run') as run, patch.object(cli.release, 'upload') as upload:
            self.main('--build', '--publish', '--dry-run')
        run.assert_not_called()
        upload.assert_not_called()
        self.assertTrue(all(c.args[1] is True for c in self.execute.call_args_list))
        self.assertEqual(list(self.root.iterdir()), [])
        self.assertIn('replacement forbidden', self.out.getvalue())

    def test_build_publish_automatically_packages_same_formats(self):
        with patch.object(cli, 'linux_phases') as linux, \
             patch.object(cli.release, 'publication_target'), patch.object(cli.release, 'clean_checkout'), \
             patch.object(cli.release, 'upload') as upload:
            self.main('--build', '--publish', '--formats', 'appimage')
        self.assertTrue(linux.call_args.args[2].package)
        self.assertEqual(linux.call_args.args[1], ('appimage',))
        upload.assert_called_once_with(self.root / 'dist', VERSION, COMMIT, 'ViniciusJesus-art/CircuitAliveEDA',
                                       ('appimage',), replace=False)

    def test_publish_only_never_invokes_any_build_or_packager(self):
        dist = self.root / 'dist'
        dist.mkdir()
        artifact(dist, 'exe')
        with patch.object(cli, 'linux_phases') as linux, patch.object(cli, 'windows_phases') as windows, \
             patch.object(cli.release, 'publication_target'), patch.object(cli.release, 'clean_checkout'), \
             patch.object(cli.release, 'upload') as upload:
            self.main('--publish')
        linux.assert_not_called()
        windows.assert_not_called()
        self.assertEqual(upload.call_args.args[4], ('exe',))

    def test_package_only_does_not_request_dependencies_or_build_phase(self):
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}), \
             patch.object(cli, 'require_tools'), patch.object(cli, 'verify_build'):
            self.main('--package', '--formats', 'rpm')
        self.assertEqual([c.args[0][-1] for c in self.execute.call_args_list], ['package'])

    def test_fedora_can_plan_ubuntu_container_without_writing_context_in_dry_run(self):
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}):
            self.main('--build', '--package', '--formats', 'deb', '--engine', 'docker', '--dry-run')
        commands = [c.args[0] for c in self.execute.call_args_list]
        self.assertEqual(commands[0][0:2], ['docker', 'build'])
        self.assertEqual([command[-1] for command in commands[1:]], ['dependencies', 'build', 'package'])
        self.assertTrue(all('circuitalive-release-ubuntu2404' in command for command in commands[1:]))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_native_and_container_build_trees_are_kept_separate(self):
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}):
            self.main('--build', '--formats', 'rpm', '--container', '--dry-run')
        env = self.execute.call_args_list[1].args[2]
        self.assertEqual(env['CA_RELEASE_BUILD_DIR'], 'build/fedora-container')
        self.assertEqual(env['CA_RELEASE_STAGE_DIR'], 'stage/fedora-container')

    def test_invalid_build_receipt_prevents_even_container_image_preparation(self):
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}),              patch.object(cli, 'verify_build', side_effect=ValueError('stale stage')):
            with self.assertRaisesRegex(ValueError, 'stale stage'):
                self.main('--package', '--formats', 'deb', '--container')
        self.execute.assert_not_called()

    def test_container_uses_its_own_dependencies_and_preserves_host_ownership(self):
        (self.root / '.circuitalive/deps').mkdir(parents=True)
        with patch.object(cli.platform, 'freedesktop_os_release', return_value={'ID': 'fedora', 'VERSION_ID': '44'}):
            self.main('--build', '--formats', 'rpm', '--engine', 'docker', '--dry-run')
        command = self.execute.call_args_list[1].args[0]
        self.assertIn('--tmpfs', command)
        self.assertIn('/work/.circuitalive/deps', command)
        import os
        self.assertEqual(command[command.index('--user') + 1], f'{os.getuid()}:{os.getgid()}')

    def test_windows_build_and_package_use_existing_native_scripts(self):
        with patch.object(cli, 'host_platform', return_value='windows'), patch.object(cli, 'record_build'), \
             patch.object(cli, 'verify_build'), patch.object(cli, 'require_tools'), \
             patch.object(cli.Path, 'is_file', return_value=True):
            self.main('--build', '--package')
        commands = [c.args[0] for c in self.execute.call_args_list]
        self.assertEqual([c[c.index('-Phase') + 1] for c in commands], ['prepare', 'build', 'libraries', 'package'])
        self.assertTrue(all('dev-windows.ps1' in str(c) for c in commands))

    def test_source_changes_during_build_prevent_publication(self):
        with patch.object(cli, 'source_identity', side_effect=[self.state, dict(self.state, dirty=True)]), \
             patch.object(cli, 'linux_phases'), patch.object(cli.release, 'publication_target'), \
             patch.object(cli.release, 'clean_checkout'), patch.object(cli.release, 'upload') as upload:
            with self.assertRaisesRegex(ValueError, 'Checkout changed'):
                self.main('--build', '--publish')
        upload.assert_not_called()

    def test_replace_is_only_passed_when_explicitly_selected(self):
        with patch.object(cli.release, 'publication_target'), patch.object(cli.release, 'clean_checkout'), \
             patch.object(cli.release, 'upload') as upload:
            self.main('--publish', '--formats', 'exe', '--replace')
        self.assertTrue(upload.call_args.kwargs['replace'])

    def test_version_comes_from_existing_git_tags_without_duplicate_version_file(self):
        with patch.object(cli.release, 'output', return_value='upstream-tag\nv' + VERSION), patch.dict('os.environ', {}, clear=True):
            self.assertEqual(cli.detect_version(), VERSION)
        with patch.dict('os.environ', {}, clear=True), self.assertRaises(ValueError):
            cli.detect_version('10.0.7-alpha.1', 'v' + VERSION)

    def test_actual_help_and_dry_run_entry_points(self):
        import subprocess
        import sys
        root = Path(__file__).resolve().parents[3]
        help_result = subprocess.run([sys.executable, root / 'scripts/release.py', '--help'], capture_output=True, text=True)
        self.assertEqual(help_result.returncode, 0, help_result.stderr)
        for flag in ('--build', '--package', '--publish', '--tag', '--replace', '--dry-run'):
            self.assertIn(flag, help_result.stdout)
        for formats in (('exe',) if sys.platform == 'win32' else ('rpm', 'appimage', 'deb')):
            result = subprocess.run([sys.executable, root / 'scripts/release.py', '--build', '--package',
                                     '--formats', formats, '--tag', 'v' + VERSION, '--dry-run'], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn('[dry-run]', result.stdout)

    def test_menu_uses_exact_existing_tag_and_native_formats(self):
        for host, formats in [('fedora', ('rpm', 'appimage')), ('windows', ('exe',))]:
            with self.subTest(host=host), patch.object(cli, 'host_platform', return_value=host), \
                 patch('builtins.input', side_effect=['4', '2', '1']), \
                 patch.object(cli.release, 'list_releases', return_value=[
                     {'tag_name': 'v' + VERSION, 'name': 'Minha pré-release', 'prerelease': True}]), \
                 patch.object(cli.release, 'publication_target'), patch.object(cli.release, 'clean_checkout'), \
                 patch.object(cli.release, 'upload') as upload:
                cli.main(['--menu'])
            upload.assert_called_once_with(self.root / 'dist', VERSION, COMMIT,
                                           'ViniciusJesus-art/CircuitAliveEDA', formats, replace=False)
        self.assertIn('Minha pré-release', self.out.getvalue())
        self.execute.assert_not_called()

    def test_menu_new_release_can_be_previewed_without_mutation(self):
        with patch('builtins.input', side_effect=['1', '1', 'v' + VERSION, '2']), \
             patch.object(cli.release, 'list_releases', return_value=[]), \
             patch.object(cli.release, 'run') as run, patch.object(cli.release, 'upload') as upload:
            cli.main(['--menu'])
        run.assert_not_called()
        upload.assert_not_called()
        self.assertTrue(all(call.args[1] for call in self.execute.call_args_list))
        self.assertEqual(list(self.root.iterdir()), [])

    def test_menu_cancel_and_listing_failure_never_publish(self):
        with patch.object(cli.release, 'upload') as upload, \
             patch.object(cli.release, 'list_releases', side_effect=ValueError('authentication failed')) as listing:
            with patch('builtins.input', return_value='0'):
                cli.main(['--menu'])
            listing.assert_not_called()
            with patch('builtins.input', return_value='4'), self.assertRaisesRegex(ValueError, 'authentication failed'):
                cli.main(['--menu'])
        upload.assert_not_called()
        self.execute.assert_not_called()

    def test_menu_rejects_existing_tag_in_create_new_option(self):
        with patch('builtins.input', side_effect=['4', '1', 'v' + VERSION]), \
             patch.object(cli.release, 'list_releases', return_value=[{'tag_name': 'v' + VERSION}]), \
             patch.object(cli.release, 'upload') as upload:
            with self.assertRaisesRegex(ValueError, 'já existe'):
                cli.main(['--menu'])
        upload.assert_not_called()

    def test_no_arguments_opens_menu_only_on_terminal(self):
        with patch.object(cli.sys.stdin, 'isatty', return_value=True), \
             patch('builtins.input', side_effect=['invalid', '2', 'v' + VERSION, '2']), \
             patch.object(cli, 'detect_version', return_value=VERSION), patch.object(cli.release, 'run') as run:
            cli.main([])
        run.assert_not_called()
        self.assertIn('Digite um dos números', self.out.getvalue())
        self.assertTrue(all(call.args[1] for call in self.execute.call_args_list))


if __name__ == '__main__':
    unittest.main()
