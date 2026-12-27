"""Package validation fixtures and relocatable Debian launcher checks."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from release_test_support import artifact, VERSION, COMMIT, PACKAGE_NAMES, ROOT
import release as publisher

release = publisher.packages
SPEC = importlib.util.spec_from_file_location('package_deb', ROOT / 'tools/circuitalive/release/package-deb.py')
deb = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(deb)


class ReleaseArtifactTests(unittest.TestCase):
    version = VERSION
    commit = COMMIT

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.paths = {kind: artifact(self.directory, kind) for kind in PACKAGE_NAMES}

    def verify(self, formats='all'):
        return release.verify_packages(self.directory, self.version, self.commit, formats)

    def test_names_are_fixed_for_alpha_and_final_versions(self):
        expected = {'rpm': 'CircuitAliveEDA-x86_64.rpm', 'appimage': 'CircuitAliveEDA-x86_64.AppImage',
                    'deb': 'CircuitAliveEDA-amd64.deb', 'exe': 'CircuitAliveEDA-x86_64.exe'}
        for version in ('10.0.7-alpha.4.1', '10.0.7-4.1'):
            for kind in expected:
                self.assertEqual(release.package_filename(version, kind), expected[kind])

    def test_all_formats_have_verified_version_commit_and_hashes(self):
        assets, notes = self.verify()
        self.assertEqual(len(assets), 5)
        manifest = json.loads((self.directory / 'release-manifest.json').read_text())
        self.assertEqual(manifest['commit'], self.commit)
        self.assertEqual(manifest['version'], self.version)
        self.assertEqual(set(manifest['sha256']), set(PACKAGE_NAMES.values()))
        self.assertIn(self.commit, notes.read_text())
        records = release.read_auxiliary(assets[-1], self.version)
        self.assertEqual(set(records), set(PACKAGE_NAMES))
        self.assertTrue(all(record['commit'] == self.commit for record in records.values()))

    def test_each_format_and_linux_can_be_packaged_independently(self):
        for formats in (*PACKAGE_NAMES, 'linux'):
            with self.subTest(formats=formats), tempfile.TemporaryDirectory() as temporary:
                directory = Path(temporary)
                for kind in release.selected_formats(formats): artifact(directory, kind)
                assets, _ = release.verify_packages(directory, self.version, self.commit, formats)
                self.assertEqual(len(assets), len(release.selected_formats(formats)) + 1)

    def test_missing_package_prevents_every_remote_call(self):
        self.paths['exe'].unlink()
        with patch.object(publisher, 'publication_target') as remote:
            with self.assertRaises(FileNotFoundError):
                publisher.upload(self.directory, self.version, self.commit, 'owner/repo', 'all')
            remote.assert_not_called()

    def test_corruption_and_wrong_checksum_filename_are_rejected(self):
        package = self.paths['rpm']
        with package.open('ab') as stream: stream.write(b'corruption')
        with self.assertRaisesRegex(ValueError, 'Checksum mismatch'): self.verify()
        artifact(self.directory, 'rpm')
        sidecar = Path(str(package) + '.sha256')
        sidecar.write_text(sidecar.read_text().replace(package.name, 'other.rpm'))
        with self.assertRaisesRegex(ValueError, 'Checksum mismatch'): self.verify()

    def test_format_and_provenance_are_required_even_with_matching_checksum(self):
        package = self.paths['appimage']
        package.write_bytes(b'<html>failed download</html>')
        Path(str(package) + '.sha256').write_text(hashlib.sha256(package.read_bytes()).hexdigest() + '  ' + package.name)
        with self.assertRaisesRegex(ValueError, 'Invalid package format'): self.verify()
        artifact(self.directory, 'appimage', commit='b' * 40)
        with self.assertRaisesRegex(ValueError, 'provenance'): self.verify()

    def test_dirty_or_other_version_build_cannot_be_relabelled(self):
        for changes in ({'dirty': True}, {'version': '10.0.7-alpha.1'}):
            artifact(self.directory, 'exe', **changes)
            with self.assertRaisesRegex(ValueError, 'provenance'): self.verify('exe')

    def test_auxiliary_is_deterministic_for_idempotent_retries(self):
        assets, _ = self.verify('exe')
        previous = assets[-1].read_bytes()
        self.verify('exe')
        self.assertEqual(assets[-1].read_bytes(), previous)

    def test_empty_unknown_and_duplicate_formats_are_rejected(self):
        for formats in ('', 'rpm,unknown', 'rpm,rpm', [], ['exe', 'exe']):
            with self.subTest(formats=formats), self.assertRaises(ValueError): self.verify(formats)

    def test_version_and_full_commit_are_required(self):
        for version, commit in (('v' + self.version, self.commit), (self.version, 'main')):
            with self.assertRaises(ValueError):
                release.verify_packages(self.directory, version, commit)


class DebianLauncherTests(unittest.TestCase):
    def test_debian_metadata_keeps_base_and_circuitalive_versions(self):
        self.assertEqual(deb.debian_version('10.0.7-alpha.4.1'), '10.0.7~alpha.4.1-1')
        self.assertEqual(deb.debian_version('10.0.7-4.1'), '10.0.7+4.1-1')

    @unittest.skipIf(os.name == 'nt', 'Exercises the Linux executable launcher')
    def test_relocated_launcher_routes_cli_and_configures_private_runtime(self):
        with tempfile.TemporaryDirectory(prefix='ca deb path with spaces ') as temporary:
            app = Path(temporary) / 'installation'
            (app / 'bin/ngspice').mkdir(parents=True)
            (app / 'bin/ngspice/digital.cm').write_text('test module')
            cli = app / 'bin/kicad-cli'
            cli.write_text('#!/usr/bin/env bash\nset -eu\n[[ "$1" == version ]]\n'
                           'printf "%s\\n" "$APPDIR" "$PYTHONPATH" "$SPICE_SCRIPTS"\n')
            cli.chmod(0o755)
            launcher = deb.prepare_launcher(app)
            env = dict(os.environ, XDG_CACHE_HOME=temporary + '/cache')
            result = subprocess.check_output([str(launcher), 'cli', 'version'], env=env, text=True).splitlines()
            self.assertEqual(result[0], str(app))
            self.assertTrue(result[1].startswith(str(app / 'lib/python3/dist-packages')))
            init = Path(result[2]) / 'spinit'
            self.assertIn(f"codemodel '{app}/bin/ngspice/digital.cm'", init.read_text())

    @unittest.skipIf(os.name == 'nt', 'Exercises Linux executable symlinks')
    def test_system_entry_symlink_finds_its_actual_installation(self):
        with tempfile.TemporaryDirectory(prefix='ca deb relocation ') as temporary:
            app = Path(temporary) / 'opt/circuitaliveeda'
            (app / 'bin/ngspice').mkdir(parents=True)
            (app / 'bin/ngspice/digital.cm').touch()
            cli = app / 'bin/kicad-cli'
            cli.write_text('#!/usr/bin/env bash\nprintf "%s" "$APPDIR"\n')
            cli.chmod(0o755)
            launcher = deb.prepare_launcher(app)
            entry = Path(temporary) / 'circuitalive-eda'
            entry.symlink_to(launcher)
            env = dict(os.environ, XDG_CACHE_HOME=temporary + '/cache')
            result = subprocess.check_output([str(entry), 'cli', 'version'], env=env, text=True)
            self.assertEqual(result, str(app))


if __name__ == '__main__':
    unittest.main()
