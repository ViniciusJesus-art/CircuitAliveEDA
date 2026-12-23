"""Release failures must be caught before a dependency download or C++ build."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/circuitalive/release'))
from release_inputs import (NGSPICE_PATCH, REQUIRED_SOURCE_FILES, copy_project_licenses,
                            project_license_path, validate_release_inputs)


class ReleaseInputsTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='release inputs with spaces ')
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / 'checkout'
        self.root.mkdir()
        for name in REQUIRED_SOURCE_FILES:
            source = self.root / name
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text('fixture source input')
        (self.root / 'Licenses').mkdir()
        (self.root / 'Licenses/LICENSE.GPLv3').write_text('fixture GPL')

    def test_complete_source_inputs_are_accepted(self):
        self.assertEqual(len(validate_release_inputs(self.root)), len(REQUIRED_SOURCE_FILES) + 1)
        validate_release_inputs(ROOT)

    def test_missing_and_empty_patch_fail_before_building(self):
        patch = self.root / NGSPICE_PATCH
        patch.write_bytes(b'')
        with self.assertRaisesRegex(FileNotFoundError, 'Include it in the source commit'):
            validate_release_inputs(self.root)
        patch.unlink()
        with self.assertRaisesRegex(FileNotFoundError, 'sharedspice-callback-vectors.patch'):
            validate_release_inputs(self.root)

    def test_required_patch_is_visible_to_git_add_instead_of_ignored(self):
        result = subprocess.run(['git', 'check-ignore', '--no-index', '--', *REQUIRED_SOURCE_FILES],
                                cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)

    def test_missing_runtime_helper_or_port_input_fails_before_dependencies(self):
        for name in REQUIRED_SOURCE_FILES:
            with self.subTest(source=name):
                source = self.root / name
                contents = source.read_bytes()
                source.unlink()
                with self.assertRaises(FileNotFoundError):
                    validate_release_inputs(self.root)
                source.write_bytes(contents)

    def test_current_license_layout_and_root_authors_are_packaged(self):
        (self.root / 'Licenses/LICENSE.MIT').write_text('fixture MIT')
        (self.root / 'AUTHORS.txt').write_text('fixture authors')
        app = self.root / 'app'
        copy_project_licenses(self.root, app)
        self.assertEqual((app / 'LICENSE.GPLv3').read_text(), 'fixture GPL')
        self.assertEqual((app / 'LICENSE.MIT').read_text(), 'fixture MIT')
        self.assertEqual((app / 'AUTHORS.txt').read_text(), 'fixture authors')

    def test_legacy_source_layout_remains_supported(self):
        (self.root / 'Licenses/LICENSE.GPLv3').rename(self.root / 'LICENSE.GPLv3')
        validate_release_inputs(self.root)
        self.assertEqual(project_license_path(self.root, 'LICENSE.GPLv3'), self.root / 'LICENSE.GPLv3')
        copy_project_licenses(self.root, self.root / 'app')
        self.assertEqual((self.root / 'app/LICENSE.GPLv3').read_text(), 'fixture GPL')

    def test_windows_validation_propagates_each_native_python_failure(self):
        workflow = (ROOT / '.github/workflows/release.yml').read_text()
        lines = workflow.splitlines()
        for index, line in enumerate(lines):
            if line.startswith('          python '):
                self.assertEqual(lines[index + 1].strip(),
                                 'if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }')

    def test_missing_license_cannot_silently_produce_a_package(self):
        (self.root / 'Licenses/LICENSE.GPLv3').unlink()
        with self.assertRaisesRegex(FileNotFoundError, 'Missing release source input'):
            validate_release_inputs(self.root)
        with self.assertRaisesRegex(FileNotFoundError, 'Missing project license'):
            copy_project_licenses(self.root, self.root / 'app')
        self.assertFalse((self.root / 'app').exists())


if __name__ == '__main__':
    unittest.main()
