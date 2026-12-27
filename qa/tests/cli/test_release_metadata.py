"""Real temporary checkouts exercise dirty/stale build and package rejection."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from release_test_support import VERSION
import release_metadata as metadata


class ProvenanceTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        def git(*args):
            return subprocess.check_output(['git', *args], cwd=self.root, stderr=subprocess.DEVNULL).decode().strip()
        self.git = git
        git('init', '-q')
        git('config', 'user.name', 'Release test')
        git('config', 'user.email', 'release-test@example.invalid')
        (self.root / '.gitignore').write_text('stage/\ndist/\n.circuitalive/\n')
        (self.root / 'source.cpp').write_text('original source')
        git('add', '.')
        git('commit', '-qm', 'fixture')
        self.commit = git('rev-parse', 'HEAD')
        self.stage = self.root / 'stage/linux'
        self.stage.mkdir(parents=True)
        (self.stage / 'application').write_bytes(b'compiled fixture')

    def test_build_reuse_requires_matching_version_commit_source_and_stage(self):
        metadata.record_build(self.stage, VERSION, self.commit, self.root)
        metadata.verify_build(self.stage, VERSION, self.commit, self.root)
        for version, commit in [('10.0.7-alpha.1', self.commit), (VERSION, 'b' * 40)]:
            with self.assertRaises(ValueError): metadata.verify_build(self.stage, version, commit, self.root)
        (self.stage / 'application').write_bytes(b'edited binary')
        with self.assertRaisesRegex(ValueError, 'Staged build differs'):
            metadata.verify_build(self.stage, VERSION, self.commit, self.root)

    def test_changed_source_or_untracked_file_invalidates_build_reuse(self):
        metadata.record_build(self.stage, VERSION, self.commit, self.root)
        source = self.root / 'source.cpp'
        source.write_text('edited source')
        with self.assertRaises(ValueError): metadata.verify_build(self.stage, VERSION, self.commit, self.root)
        source.write_text('original source')
        metadata.verify_build(self.stage, VERSION, self.commit, self.root)
        (self.root / 'new-source.h').write_text('new header')
        with self.assertRaises(ValueError): metadata.verify_build(self.stage, VERSION, self.commit, self.root)

    def test_package_is_bound_to_its_binary_version_and_actual_commit(self):
        path = self.root / 'dist/CircuitAliveEDA-x86_64.exe'
        path.parent.mkdir()
        path.write_bytes(b'MZ fixture')
        metadata.record_package(path, VERSION, self.commit, 'exe', self.root)
        metadata.verify_package(path, VERSION, self.commit, 'exe')
        path.write_bytes(b'MZ changed')
        with self.assertRaises(ValueError): metadata.verify_package(path, VERSION, self.commit, 'exe')
        with self.assertRaises(ValueError): metadata.record_package(path, VERSION, 'b' * 40, 'exe', self.root)

    def test_dirty_build_receipt_never_becomes_publishable_after_source_is_reverted(self):
        source = self.root / 'source.cpp'
        source.write_text('uncommitted build')
        path = self.root / 'dist/CircuitAliveEDA-x86_64.exe'
        path.parent.mkdir()
        path.write_bytes(b'MZ dirty fixture')
        metadata.record_package(path, VERSION, self.commit, 'exe', self.root)
        source.write_text('original source')
        self.assertFalse(metadata.source_identity(self.root)['dirty'])
        with self.assertRaisesRegex(ValueError, 'dirty build'):
            metadata.verify_package(path, VERSION, self.commit, 'exe')

    def test_build_receipts_stay_outside_the_distributed_install_tree(self):
        before = metadata.stage_inventory(self.stage)
        metadata.record_build(self.stage, VERSION, self.commit, self.root)
        self.assertEqual(metadata.stage_inventory(self.stage), before)
        self.assertTrue((self.root / metadata.BUILD_RECEIPT / 'linux.json').exists())


if __name__ == '__main__':
    unittest.main()
