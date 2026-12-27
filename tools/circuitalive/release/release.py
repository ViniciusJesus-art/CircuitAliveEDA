#!/usr/bin/env python3
"""Incremental GitHub publication shared by the CLI and Actions."""
import importlib.util
import json
from pathlib import Path
import platform
import re
import subprocess
import tempfile
from urllib.parse import quote
from release_metadata import PACKAGE_NAMES, source_identity, digest
from release_version import parse_version

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('publish_release', Path(__file__).with_name('publish-release.py'))
packages = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(packages)
MARKER = '<!-- circuitalive-release '


def run(*args, **kwargs):
    try:
        return subprocess.run(list(args), cwd=ROOT, check=True, **kwargs)
    except FileNotFoundError:
        if args[0] != 'gh':
            raise
        install = ('winget install --id GitHub.cli --exact' if platform.system() == 'Windows'
                   else 'sudo apt install gh (Ubuntu/Debian) / sudo dnf install gh (Fedora)')
        raise ValueError(f'GitHub CLI (gh) not found. Install: {install}\nThen run: gh auth login') from None


def output(*args):
    return run(*args, capture_output=True, text=True).stdout.strip()


def api(repository, path):
    return json.loads(output('gh', 'api', f'repos/{repository}' + ('/' + path if path else '')))


def list_releases(repository):
    pages = json.loads(output('gh', 'api', '--paginate', '--slurp',
                              f'repos/{repository}/releases?per_page=100'))
    return [item for page in pages for item in page]


def remote_release(repository, tag):
    matches = [item for item in list_releases(repository) if item['tag_name'] == tag]
    return matches[0] if matches else None


def tag_commit(repository, tag):
    refs = api(repository, 'git/matching-refs/tags/' + quote(tag, safe=''))
    matches = [ref for ref in refs if ref['ref'] == 'refs/tags/' + tag]
    if not matches:
        return None
    target = matches[0]['object']
    for _ in range(16):
        if target['type'] == 'commit':
            return target['sha']
        if target['type'] != 'tag':
            break
        target = api(repository, 'git/tags/' + target['sha'])['object']
    raise ValueError('Release tag does not resolve to a commit')


def clean_checkout(commit):
    state = source_identity(ROOT)
    if state['dirty']:
        raise ValueError('Commit or remove local changes (including untracked files) before publication')
    if state['commit'] != commit:
        raise ValueError('Package commit differs from the current checkout')


def check_identity(existing, version, commit=None):
    if existing['tag_name'] != 'v' + version:
        raise ValueError('Release tag does not match the requested version')
    if existing.get('immutable'):
        raise ValueError('This release is immutable; incremental uploads are disabled. Use a new version.')
    body = existing.get('body') or ''
    if MARKER in body:
        raw = body.split(MARKER, 1)[1].split(' -->', 1)[0]
        try:
            recorded = json.loads(raw)
        except ValueError as error:
            raise ValueError('Malformed release identity marker; no release was modified') from error
        if not isinstance(recorded, dict):
            raise ValueError('Malformed release identity marker; no release was modified')
        if recorded.get('version') != version or (commit and recorded.get('commit', commit) != commit):
            raise ValueError('Existing release metadata belongs to another version or commit')


def publication_target(repository, version, commit):
    clean_checkout(commit)
    repo = api(repository, '')
    if repo.get('permissions', {}).get('push') is False:
        raise ValueError('GitHub credentials do not have write access to this repository')
    # Fail closed if this policy cannot be checked; never change repository settings.
    policy = api(repository, 'immutable-releases')
    if not isinstance(policy.get('enabled'), bool):
        raise ValueError('Cannot determine repository release immutability policy')
    if policy['enabled']:
        raise ValueError('Repository has immutable releases enabled; disable it to use incremental publication')
    if api(repository, 'commits/' + commit).get('sha') != commit:
        raise ValueError('Push the source commit to the destination repository before publishing')
    existing = remote_release(repository, 'v' + version)
    resolved = tag_commit(repository, 'v' + version)
    if resolved is not None and resolved != commit:
        raise ValueError('Existing tag points to another commit; tags are never moved. Use a new version.')
    if existing:
        check_identity(existing, version, commit)
        if resolved is None:
            raise ValueError('Existing release has no resolvable source tag')
    return existing, resolved


def remote_digest(repository, tag, asset):
    value = asset.get('digest') or ''
    if value.startswith('sha256:'):
        return value[7:]
    # Older assets have no API digest. Compare downloaded content instead of overwriting it.
    with tempfile.TemporaryDirectory(prefix='ca-release-compare-') as temporary:
        run('gh', 'release', 'download', tag, '--repo', repository,
            '--pattern', asset['name'], '--dir', temporary)
        return digest(Path(temporary) / asset['name'])


def verify_existing_provenance(repository, version, commit, existing):
    """Do not bless legacy mixed-commit assets merely because their tag matches."""
    if not existing:
        return
    body = existing.get('body') or ''
    if MARKER in body:
        marker = json.loads(body.split(MARKER, 1)[1].split(' -->', 1)[0])
        if marker.get('commit') == commit:
            return
    binaries = [asset for asset in existing.get('assets', [])
                if asset['name'].startswith('CircuitAliveEDA-')
                and asset['name'].endswith(('.exe', '.rpm', '.deb', '.AppImage'))]
    if not binaries:
        return
    available = {asset['name']: asset for asset in existing.get('assets', [])}
    tag = 'v' + version
    with tempfile.TemporaryDirectory(prefix='ca-release-provenance-') as temporary:
        for binary in binaries:
            kind = next((key for key, name in PACKAGE_NAMES.items() if name == binary['name']), None)
            archive_name = packages.auxiliary_filename(version, kind) if kind else packages.auxiliary_filename(version)
            archive = available.get(archive_name)
            if not archive or archive.get('size', 0) > 16 * 1024 * 1024:
                raise ValueError('Existing packages lack verifiable provenance. Preserve this release and use a new version.')
            destination = Path(temporary) / binary['name']
            destination.mkdir()
            run('gh', 'release', 'download', tag, '--repo', repository, '--pattern', archive_name,
                '--dir', str(destination))
            records = packages.read_auxiliary(destination / archive_name, version)
            matching = [record for record in records.values() if record['asset'] == binary['name']]
            if (not matching or any(record['commit'] != commit for record in records.values())
                    or matching[0]['sha256'] != remote_digest(repository, tag, binary)):
                raise ValueError('Existing package provenance disagrees with the release commit or content')


def upload(directory, version, commit, repository, formats, release_label=None, replace=False):
    if not re.fullmatch(r'[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+', repository):
        raise ValueError('Repository must be owner/name')
    if release_label not in (None, version):
        raise ValueError('Release tag/version must match; custom aliases cannot bypass provenance checks')
    parse_version(version)
    directory = Path(directory).resolve()
    selected = packages.selected_formats(formats)
    # Verify every selected package before contacting GitHub or creating a tag.
    packages.verify_packages(directory, version, commit, selected)
    records = packages.read_auxiliary(directory / packages.auxiliary_filename(version), version)
    assets = []
    for kind in selected:
        assets.append(directory / PACKAGE_NAMES[kind])
        assets.append(packages.write_auxiliary(directory, version, {kind: records[kind]}, kind=kind))
    existing, resolved = publication_target(repository, version, commit)
    verify_existing_provenance(repository, version, commit, existing)
    tag = 'v' + version
    remote_assets = {asset['name']: asset for asset in (existing or {}).get('assets', [])}
    pending, unchanged, conflicts = [], [], []
    for asset in assets:
        previous = remote_assets.get(asset.name)
        if previous and remote_digest(repository, tag, previous) == digest(asset):
            unchanged.append(asset.name)
        elif previous and not replace:
            conflicts.append(asset.name)
        else:
            pending.append((asset, bool(previous)))
    if conflicts:
        raise ValueError('Existing assets differ; use --replace to authorize replacement: ' + ', '.join(conflicts))
    # No remote mutation occurs before all identity and overwrite checks pass.
    clean_checkout(commit)
    if resolved is None:
        payload = json.dumps({'ref': 'refs/tags/' + tag, 'sha': commit})
        run('gh', 'api', '--method', 'POST', f'repos/{repository}/git/refs', '--input', '-', input=payload, text=True)
    if not existing:
        with tempfile.TemporaryDirectory(prefix='ca-release-notes-') as temporary:
            notes = Path(temporary) / 'notes.md'
            notes.write_text(f'CircuitAliveEDA {version}\n\nSource commit: `{commit}`.\n\n'
                             'Platforms are added independently from the same source commit. '
                             'Checksums and provenance are stored in one auxiliary archive per format.\n\n'
                             + MARKER + json.dumps({'version': version, 'commit': commit}) + ' -->\n', encoding='utf-8')
            command = ['gh', 'release', 'create', tag, '--repo', repository, '--verify-tag',
                       '--title', 'CircuitAliveEDA ' + version, '--draft', '--notes-file', str(notes)]
            if parse_version(version).alpha:
                command += ['--prerelease']
            run(*command)
    # One asset at a time makes partial failure retryable. --clobber is only used
    # for an explicitly approved conflicting name, never for other platforms.
    for asset, replacing in pending:
        clean_checkout(commit)
        run('gh', 'release', 'upload', tag, '--repo', repository,
            *(['--clobber'] if replacing and replace else []), str(asset))
    if not existing or existing.get('draft'):
        run('gh', 'release', 'edit', tag, '--repo', repository, '--draft=false')
    present = set(remote_assets) | {p.name for p, _ in pending}
    missing = [kind for kind, name in PACKAGE_NAMES.items()
               if name not in present or packages.auxiliary_filename(version, kind) not in present]
    print('Uploaded:', ', '.join(p.name for p, _ in pending) or '(none)')
    print('Already identical:', ', '.join(unchanged) or '(none)')
    print('Pending formats:', ', '.join(missing) or '(none)')
    print(f'https://github.com/{repository}/releases/tag/{tag}')
    return {'uploaded': [p.name for p, _ in pending], 'unchanged': unchanged, 'pending': missing}


def main():
    # Keep the established entry point while exposing scripts/release.py.
    from release_cli import main as cli_main
    cli_main()


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error)) from error
