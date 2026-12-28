#!/usr/bin/env python3
"""Build the pinned, source-available ESP32 backend for CircuitAlive.

Needs a C toolchain, Ninja, Git, Python, GLib, libgcrypt and libslirp development
packages. On Windows run with the MSYS2 UCRT64 tools; --cross-prefix also supports
a prepared MinGW cross toolchain. The editor/worker itself may use MSVC.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import tarfile
import io

REVISION = '1d913c12dcc73f03b511d803592183382d818fd9'
REPOSITORY = 'https://github.com/lcgamboa/qemu.git'


def run(args, cwd, **kwargs):
    display = shlex.join(map(str, args))
    print('+', display if len(display) < 1500 else display[:400] + ' ... [link command]', flush=True)
    return subprocess.run(list(map(str, args)), cwd=cwd, check=True, **kwargs)


def archive_source(source, root, destination):
    """Ship the exact modified sources, populated subprojects and build scripts."""
    listing = (run(['git', 'ls-files', '-z'], source, capture_output=True).stdout.split(b'\0')
               if (source / '.git').exists() else [])
    def filtered(info):
        return None if '.git' in Path(info.name).parts or '__pycache__' in Path(info.name).parts else info
    with tarfile.open(destination, 'w:xz', preset=3) as archive:
        if not listing:
            for folder, directories, files in os.walk(source):
                directories[:] = [d for d in directories if d not in ('.git', 'build', '__pycache__', '.cache')]
                for name in files:
                    path = Path(folder) / name
                    archive.add(path, arcname=str(Path('qemu') / path.relative_to(source)), filter=filtered)
        for name in listing:
            if name:
                path = Path(os.fsdecode(name))
                if (source / path).exists():
                    archive.add(source / path, arcname=str(Path('qemu') / path), filter=filtered)
        # Meson downloads these outside Git's index when they are not submodules.
        tracked = {os.fsdecode(p) for p in listing}
        for folder in (source / 'subprojects').iterdir():
            if listing and folder.is_dir() and str(folder.relative_to(source)) not in tracked and not folder.name.startswith('.') and folder.name != 'packagecache':
                archive.add(folder, arcname=str(Path('qemu/subprojects') / folder.name), filter=filtered)
        marker = (REVISION + '\n').encode()
        info = tarfile.TarInfo('qemu/.circuitalive-source-revision'); info.size = len(marker)
        archive.addfile(info, io.BytesIO(marker))
        for name in ('build_esp32_backend.py', 'patch_esp32_qemu.py'):
            archive.add(root / 'tools/circuitalive' / name, arcname='tools/circuitalive/' + name)


def main():
    root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--prefix', type=Path, default=root / '.circuitalive/esp32')
    parser.add_argument('--work', type=Path, default=Path(tempfile.gettempdir()) / ('circuitalive-esp32-' + REVISION[:12]))
    parser.add_argument('--jobs', type=int, default=min(3, os.cpu_count() or 1))
    parser.add_argument('--cross-prefix', default='')
    parser.add_argument('--source', type=Path, help='reuse a checkout at the pinned revision')
    args = parser.parse_args()
    if args.jobs < 1 or args.jobs > 64:
        parser.error('--jobs must be 1..64')
    work = args.work.absolute()
    if ' ' in str(work):
        parser.error('--work must have no spaces (upstream configure limitation)')
    work.mkdir(parents=True, exist_ok=True)
    source = args.source.absolute() if args.source else work / 'source'
    if not source.exists():
        source.mkdir()
        run(['git', 'init'], source)
        run(['git', 'remote', 'add', 'origin', REPOSITORY], source)
        run(['git', 'fetch', '--depth', '1', 'origin', REVISION], source)
        run(['git', 'checkout', '--detach', 'FETCH_HEAD'], source)
    marker = source / '.circuitalive-source-revision'
    revision = (marker.read_text().strip() if marker.is_file() and not (source / '.git').exists()
                else run(['git', 'rev-parse', 'HEAD'], source, capture_output=True, text=True).stdout.strip())
    if revision != REVISION:
        raise SystemExit(f'Expected pinned QEMU {REVISION}, found {revision}')
    run([sys.executable, root / 'tools/circuitalive/patch_esp32_qemu.py', source], work)
    configure = ['bash', source / 'configure', '--target-list=xtensa-softmmu',
                 '--without-default-features', '--enable-system', '--enable-tcg',
                 '--enable-gcrypt', '--enable-slirp', '--disable-pie', '--disable-werror',
                 '--extra-cflags=-fPIC -std=gnu11']
    if args.cross_prefix:
        configure.append('--cross-prefix=' + args.cross_prefix)
    build = work / 'build'
    build.mkdir(exist_ok=True)
    run(configure, build)
    # Old libfdt needs const-correct memchr results with current glibc/GCC.
    overlay = source / 'subprojects/dtc/libfdt/fdt_overlay.c'
    if overlay.exists():
        text = overlay.read_text().replace('char *sep, *endptr;', 'const char *sep;\n\t\tchar *endptr;')
        overlay.write_text(text)
    windows = bool(args.cross_prefix) or sys.platform == 'win32' or sys.platform.startswith(('msys', 'cygwin'))
    target = 'qemu-system-xtensa.exe' if windows else 'qemu-system-xtensa'
    run(['ninja', '-j', args.jobs, target], build)
    commands = run(['ninja', '-t', 'commands', target], build, capture_output=True, text=True).stdout.splitlines()
    link = next((shlex.split(line) for line in reversed(commands) if ('-o ' + target) in line), None)
    if not link:
        raise SystemExit('Cannot find QEMU link command')
    library = 'libqemu-xtensa.dll' if windows else 'libqemu-xtensa.so'
    index = link.index('-o')
    link[index + 1] = library
    link = [word for word in link if 'system_main.c.o' not in word and word not in ('-pie', '-no-pie')]
    # QEMU's executable may select the compiler's non-PIC static libatomic.
    # A shared backend must use the corresponding dynamic runtime instead.
    link = ['-latomic' if word.endswith('/libatomic.a') else word for word in link]
    link += ['-shared']
    if windows:
        link += ['-Wl,--export-all-symbols']
    run(link, build)
    prefix = args.prefix.absolute()
    for subdir in ('lib', 'share', 'licenses', 'source'):
        (prefix / subdir).mkdir(parents=True, exist_ok=True)
    shutil.copy2(build / library, prefix / 'lib' / library)
    for name in ('esp32-v3-rom.bin', 'esp32-v3-rom-app.bin'):
        shutil.copy2(source / 'pc-bios' / name, prefix / 'share' / name)
    for name in ('LICENSE', 'COPYING', 'COPYING.LIB'):
        shutil.copy2(source / name, prefix / 'licenses' / name)
    shutil.copy2(source / 'pc-bios/README', prefix / 'licenses/firmware-README')
    archive = prefix / 'source' / ('esp32-qemu-' + REVISION[:12] + '.tar.xz')
    archive_source(source, root, archive)
    manifest = {'repository': REPOSITORY, 'revision': REVISION, 'abi': 2,
                'patch_sha256': hashlib.sha256((root / 'tools/circuitalive/patch_esp32_qemu.py').read_bytes()).hexdigest(),
                'library_sha256': hashlib.sha256((prefix / 'lib' / library).read_bytes()).hexdigest()}
    manifest['source_archive'] = archive.name
    manifest['source_sha256'] = hashlib.sha256(archive.read_bytes()).hexdigest()
    (prefix / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'ESP32 backend ready: {prefix / "lib" / library}')


if __name__ == '__main__':
    main()
