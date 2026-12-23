"""Check release sources before acquiring dependencies and preserve project licenses."""
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[3]
NGSPICE_PATCH = 'thirdparty/ngspice-xspice/sharedspice-callback-vectors.patch'
PROJECT_LICENSES = ('LICENSE', 'LICENSE.README', 'LICENSE.GPLv3', 'LICENSE.GPLv2',
                    'LICENSE.3-CLAUSE-BSD', 'LICENSE.APACHE-2.0', 'LICENSE.BOOSTv1_0',
                    'LICENSE.CC-BY-SA-4.0', 'LICENSE.CC0', 'LICENSE.ISC', 'LICENSE.MIT',
                    'AUTHORS.txt')


def project_license_path(root, name):
    """Prefer the current Licenses/ layout; accept older preserved source roots."""
    root = Path(root)
    current = root / 'Licenses' / name
    legacy = root / name
    return current if current.is_file() or not legacy.is_file() else legacy


def copy_project_licenses(root, destination):
    required = project_license_path(root, 'LICENSE.GPLv3')
    if not required.is_file() or not required.stat().st_size:
        raise FileNotFoundError(f'Missing project license: {required}')
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    for name in PROJECT_LICENSES:
        source = project_license_path(root, name)
        if source.is_file():
            shutil.copy2(source, destination / name)


def validate_release_inputs(root=ROOT):
    required = [Path(root) / NGSPICE_PATCH, project_license_path(root, 'LICENSE.GPLv3')]
    for path in required:
        if not path.is_file() or not path.stat().st_size:
            raise FileNotFoundError(f'Missing release source input: {path}. Include it in the source commit.')
    return required


if __name__ == '__main__':
    for source in validate_release_inputs():
        print(f'Release source input OK: {source.relative_to(ROOT)}')
