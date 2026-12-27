#!/usr/bin/env python3
"""Verify every selected package before creating and publishing a GitHub release."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import unicodedata
import zipfile
from release_version import parse_version
from release_metadata import PACKAGE_NAMES, verify_package


PACKAGE_SUFFIXES = PACKAGE_NAMES  # Compatibility name for the established format selection API.


def package_filename(version, kind):
    parse_version(version)
    return PACKAGE_NAMES[kind]


def package_source(directory, version, kind):
    return Path(directory) / package_filename(version, kind)


def auxiliary_filename(version, kind=None):
    return f'CircuitAliveEDA-{kind}-auxiliares.zip' if kind else f'CircuitAliveEDA-{version}-auxiliares.zip'


def read_auxiliary(path, version):
    try:
        with zipfile.ZipFile(path) as archive:
            if len(archive.infolist()) > 64 or sum(info.file_size for info in archive.infolist()) > 16 * 1024 * 1024:
                raise ValueError('Unexpectedly large auxiliary archive')
            manifest = json.loads(archive.read('manifest.json'))
    except (zipfile.BadZipFile, KeyError) as error:
        raise ValueError('Invalid auxiliary archive; existing release was not modified') from error
    if not isinstance(manifest, dict) or manifest.get('version') != version or not isinstance(manifest.get('packages'), dict):
        raise ValueError('Auxiliary archive belongs to another version')
    records = manifest['packages']
    if not records:
        raise ValueError('Empty auxiliary package metadata')
    for kind, record in records.items():
        if (kind not in PACKAGE_SUFFIXES or not isinstance(record, dict) or record.get('version') != version
                or record.get('asset') != package_filename(version, kind)
                or not isinstance(record.get('sha256'), str)
                or not re.fullmatch(r'[0-9a-f]{64}', record['sha256'])
                or not isinstance(record.get('commit'), str)
                or not re.fullmatch(r'[0-9a-f]{40}', record['commit'])):
            raise ValueError('Invalid auxiliary package metadata')
    return records


def write_auxiliary(directory, version, records, kind=None):
    path = Path(directory) / auxiliary_filename(version, kind)
    with zipfile.ZipFile(path, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        def write(name, data):
            entry = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(entry, data)
        write('manifest.json', json.dumps({'version': version, 'packages': records}, indent=2) + '\n')
        write('SHA256SUMS.txt', ''.join(
            f"{record['sha256']}  {record['asset']}\n" for _, record in sorted(records.items())))
        for kind, record in sorted(records.items()):
            write(f'{kind}/manifest.json', json.dumps(record, indent=2) + '\n')
            write(f"{kind}/{record['asset']}.sha256", f"{record['sha256']}  {record['asset']}\n")
    return path


def release_slug(label):
    """Turn a human-friendly release label into a portable asset/tag identifier."""
    if (not isinstance(label, str) or not label.strip() or len(label) > 100
            or any(ord(char) < 32 or ord(char) == 127 for char in label)):
        raise ValueError('Release label must be 1–100 printable characters')
    normalized = unicodedata.normalize('NFKD', label.strip())
    normalized = ''.join(char for char in normalized if not unicodedata.combining(char))
    slug = re.sub(r'[^A-Za-z0-9._-]+', '-', normalized).strip('._-')
    slug = re.sub(r'\.{2,}', '.', slug)[:80].rstrip('._-')
    if not slug:
        raise ValueError('Release label needs at least one letter or number')
    return slug


def release_tag(slug):
    return slug if re.match(r'^v[0-9]', slug) else 'v' + slug


def selected_formats(formats):
    if formats == 'all':
        return tuple(PACKAGE_SUFFIXES)
    if formats == 'linux':
        return ('rpm', 'appimage', 'deb')
    values = formats.split(',') if isinstance(formats, str) else tuple(formats)
    if not values or len(set(values)) != len(values) or any(f not in PACKAGE_SUFFIXES for f in values):
        raise ValueError('Select all, linux, or a nonempty list of rpm, appimage, deb, exe')
    return tuple(f for f in PACKAGE_SUFFIXES if f in values)


def verify_packages(directory, version, commit, formats='all', release_label=None):
    parse_version(version)
    if not re.fullmatch(r'[0-9a-f]{40}', commit):
        raise ValueError('Expected the full source commit SHA')
    label = version if release_label is None else release_label
    slug = release_slug(label)
    directory = Path(directory).resolve()
    formats = selected_formats(formats)
    packages, checksums, sources = [], {}, {}
    for format in formats:
        suffix = PACKAGE_SUFFIXES[format]
        package = package_source(directory, version, format)
        checksum = package.with_suffix(package.suffix + '.sha256')
        with package.open('rb') as stream:
            header = stream.read(12)
            stream.seek(0)
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        valid_format = (header.startswith(b'\xed\xab\xee\xdb') if suffix.endswith('.rpm') else
                        header.startswith(b'\x7fELF') and header[8:11] == b'AI\x02'
                        if suffix.endswith('.AppImage') else header.startswith(b'!<arch>\n')
                        if suffix.endswith('.deb') else header.startswith(b'MZ'))
        if not valid_format:
            raise ValueError(f'Invalid package format: {package.name}')
        fields = checksum.read_text().strip().split()
        if len(fields) != 2 or fields[0] != digest or fields[1].lstrip('*') != package.name:
            raise ValueError(f'Checksum mismatch: {package.name}')
        verify_package(package, version, commit, format, sha256=digest)
        public_name = package_filename(version, format)
        public_package = directory / public_name
        packages.append((package, public_package))
        checksums[public_name] = digest
        sources[public_name] = package.name
    # Every selected binary and its sidecars passed before any summary is written.
    assets = [public for _, public in packages]
    sums = directory / 'SHA256SUMS.txt'
    sums.write_text(''.join(f'{digest}  {name}\n' for name, digest in checksums.items()))
    manifest = directory / 'release-manifest.json'
    manifest.write_text(json.dumps({'version': version, 'release_label': label,
                                    'tag': release_tag(slug), 'commit': commit,
                                    'formats': formats, 'sha256': checksums,
                                    'source_packages': sources}, indent=2) + '\n')
    notes = directory / 'RELEASE_NOTES.md'
    descriptions = {
        'rpm': '- Fedora 44 x86_64: `.rpm`, installable with `sudo dnf install ./CircuitAliveEDA-*.rpm`.\n',
        'appimage': '- Linux x86_64: `.AppImage`; requires Fedora 44 / glibc 2.43 or newer compatible runtime.\n',
        'deb': '- Ubuntu 24.04 amd64: native `.deb`; install with `sudo apt install ./CircuitAliveEDA-*.deb`.\n',
        'exe': '- Windows x86_64: `.exe` installer (MSVC).\n',
    }
    notes.write_text(
        f'CircuitAliveEDA {label}\n\nSource commit: `{commit}`. '
        f'Internal package version: `{version}`.\n\n'
        + ''.join(descriptions[f] for f in formats) + '\n'
        'Packages can be added independently from local builds or GitHub Actions. '
        'Every platform must use this same source commit and internal version. '
        'Checksums and build metadata are grouped in the auxiliary ZIP.\n')
    records = {kind: {'version': version, 'commit': commit, 'asset': package_filename(version, kind),
                      'sha256': checksums[package_filename(version, kind)],
                      'source_package': sources[package_filename(version, kind)]} for kind in formats}
    auxiliary = write_auxiliary(directory, version, records)
    return [*assets, auxiliary], notes


def publish(directory, version, commit, repository, formats='all', release_label=None, replace=False):
    # Use the same incremental upload as local builds, including existing releases.
    from release import upload
    return upload(directory, version, commit, repository, formats, release_label, replace=replace)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--version', required=True)
    parser.add_argument('--release-label', help='Human-friendly release name; defaults to --version')
    parser.add_argument('--commit', required=True)
    parser.add_argument('--repository')
    parser.add_argument('--formats', default='all', help='all, linux, or a comma-separated package selection')
    parser.add_argument('--publish', action='store_true', help='Create and publish the remote release')
    parser.add_argument('--replace', action='store_true', help='Explicitly allow replacement of differing published assets')
    args = parser.parse_args()
    if args.publish:
        if not args.repository:
            parser.error('--repository is required with --publish')
        publish(args.directory, args.version, args.commit, args.repository, args.formats, args.release_label, args.replace)
    else:
        assets, _ = verify_packages(args.directory, args.version, args.commit, args.formats, args.release_label)
        print('Verified packages:', *(asset.name for asset in assets), sep='\n')
