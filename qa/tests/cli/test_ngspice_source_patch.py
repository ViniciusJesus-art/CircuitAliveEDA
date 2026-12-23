"""A clean release checkout must really apply its runtime patch exactly once."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
HELPER = ROOT / 'tools/circuitalive/apply-ngspice-patch.sh'


@unittest.skipUnless(shutil.which('bash') and shutil.which('patch'), 'Requires GNU patch and bash')
class NgspiceSourcePatchTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='ngspice source with spaces ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.patch = self.root / 'source.patch'
        self.patch.write_text('--- a/callback.c\n+++ b/callback.c\n@@ -1 +1 @@\n-original\n+patched\n'
                              '--- a/model.c\n+++ b/model.c\n@@ -1 +1 @@\n-old ABI\n+new ABI\n')
        (self.root / 'callback.c').write_text('original\n')
        (self.root / 'model.c').write_text('old ABI\n')

    def apply(self):
        return subprocess.run(['bash', str(HELPER), str(self.root), str(self.patch)],
                              capture_output=True, text=True)

    def test_clean_sources_are_patched_and_second_application_is_unchanged(self):
        result = self.apply()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / 'callback.c').read_text(), 'patched\n')
        self.assertEqual((self.root / 'model.c').read_text(), 'new ABI\n')
        result = self.apply()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('already applied', result.stdout)
        self.assertEqual((self.root / 'callback.c').read_text(), 'patched\n')

    def test_partial_patch_is_rejected_without_modifying_sources(self):
        (self.root / 'callback.c').write_text('patched\n')
        self.assertNotEqual(self.apply().returncode, 0)
        self.assertEqual((self.root / 'model.c').read_text(), 'old ABI\n')

    def test_unknown_source_revision_is_rejected(self):
        (self.root / 'model.c').write_text('unexpected ABI\n')
        self.assertNotEqual(self.apply().returncode, 0)
        self.assertEqual((self.root / 'callback.c').read_text(), 'original\n')


if __name__ == '__main__':
    unittest.main()
