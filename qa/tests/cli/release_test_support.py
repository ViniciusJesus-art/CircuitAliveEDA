"""Small deterministic package fixtures; no compiler, GitHub or installer required."""
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/circuitalive/release'))
from release_metadata import PACKAGE_NAMES

VERSION = '10.0.7-alpha.4.3.0'
COMMIT = 'a' * 40
HEADERS = {'exe': b'MZ fixture', 'rpm': b'\xed\xab\xee\xdb fixture',
           'deb': b'!<arch>\nfixture', 'appimage': b'\x7fELF' + b'\0' * 4 + b'AI\x02 fixture'}


def artifact(directory, kind, version=VERSION, commit=COMMIT, dirty=False):
    path = Path(directory) / PACKAGE_NAMES[kind]
    path.write_bytes(HEADERS[kind])
    sha = hashlib.sha256(path.read_bytes()).hexdigest()
    Path(str(path) + '.sha256').write_text(f'{sha}  {path.name}\n')
    Path(str(path) + '.metadata.json').write_text(json.dumps({
        'version': version, 'commit': commit, 'format': kind, 'asset': path.name,
        'sha256': sha, 'dirty': dirty}))
    return path
