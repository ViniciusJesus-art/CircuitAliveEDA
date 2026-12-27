"""Shared artifact names and build provenance for local builds and Actions."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from release_version import parse_version

ROOT = Path(__file__).resolve().parents[3]
PACKAGE_NAMES = {
    'rpm': 'CircuitAliveEDA-x86_64.rpm',
    'appimage': 'CircuitAliveEDA-x86_64.AppImage',
    'deb': 'CircuitAliveEDA-amd64.deb',
    'exe': 'CircuitAliveEDA-x86_64.exe',
}
BUILD_RECEIPT = '.circuitalive/release-builds'


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def git(*args, root=ROOT):
    return subprocess.check_output(['git', *args], cwd=root)


def source_identity(root=ROOT):
    commit = git('rev-parse', 'HEAD', root=root).decode().strip()
    status = git('status', '--porcelain', '--untracked-files=normal', root=root)
    changes = hashlib.sha256(git('diff', '--binary', 'HEAD', root=root))
    for name in git('ls-files', '--others', '--exclude-standard', '-z', root=root).split(b'\0'):
        if name:
            path = Path(root) / name.decode('utf-8', errors='surrogateescape')
            changes.update(name)
            if path.is_file():
                changes.update(bytes.fromhex(digest(path)))
    return {'commit': commit, 'dirty': bool(status), 'changes': changes.hexdigest()}


def identity(version, commit):
    parse_version(version)
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ValueError('Expected the full source commit SHA')
    return {'version': version, 'commit': commit}


def write_json(path, data):
    path = Path(path)
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(json.dumps(data, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    temporary.replace(path)


def stage_inventory(stage):
    # Detect edited/stale staged binaries even if their filenames remain unchanged.
    stage = Path(stage)
    return {p.relative_to(stage).as_posix(): digest(p)
            for p in sorted(stage.rglob('*')) if p.is_file()}


def record_build(stage, version, commit, root=ROOT):
    stage = Path(stage)
    state = source_identity(root)
    if state['commit'] != commit:
        raise ValueError('Checkout changed during the build')
    files = stage_inventory(stage)
    if not files:
        raise ValueError('Cannot record an empty build stage')
    receipt = Path(root) / BUILD_RECEIPT / (stage.name + '.json')
    receipt.parent.mkdir(parents=True, exist_ok=True)
    write_json(receipt, dict(identity(version, commit), source=state, files=files))


def verify_build(stage, version, commit, root=ROOT):
    stage = Path(stage)
    try:
        saved = json.loads((Path(root) / BUILD_RECEIPT / (stage.name + '.json')).read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise ValueError(f'Missing/invalid build receipt in {stage}; run --build first') from error
    if (not isinstance(saved, dict)
            or any(saved.get(k) != v for k, v in identity(version, commit).items())
            or saved.get('source') != source_identity(root)
            or saved.get('files') != stage_inventory(stage)):
        raise ValueError('Staged build differs from the version, commit or checkout; run --build first')
    return saved


def assert_source_commit(commit, root=ROOT):
    state = source_identity(root)
    if state['commit'] != commit:
        raise ValueError('Package source commit differs from the current checkout')
    return state


def record_package(path, version, commit, kind, root=ROOT):
    path = Path(path)
    state = assert_source_commit(commit, root)
    record = dict(identity(version, commit), format=kind, asset=path.name,
                  sha256=digest(path), dirty=state['dirty'])
    write_json(str(path) + '.metadata.json', record)
    Path(str(path) + '.sha256').write_text(f"{record['sha256']}  {path.name}\n", encoding='utf-8')
    return record


def verify_package(path, version, commit, kind, sha256=None):
    path = Path(path)
    try:
        saved = json.loads(Path(str(path) + '.metadata.json').read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise ValueError(f'Missing/invalid provenance: {path.name}.metadata.json; repackage the verified build') from error
    expected = dict(identity(version, commit), format=kind, asset=path.name, sha256=sha256 if sha256 is not None else digest(path), dirty=False)
    if saved != expected:
        raise ValueError(f'Package provenance mismatch (version, commit, content or dirty build): {path.name}')
    return saved


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('record-build', 'verify-build'))
    parser.add_argument('--stage', type=Path, required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--commit', required=True)
    args = parser.parse_args()
    function = record_build if args.operation == 'record-build' else verify_build
    function(args.stage, args.version, args.commit)


if __name__ == '__main__':
    main()
