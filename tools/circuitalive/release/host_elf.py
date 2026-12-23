"""Select packaged amd64 runtime binaries, preserving example firmware verbatim."""
from pathlib import Path
import struct


def runtime_elf_files(app):
    for directory in ('bin', 'lib', 'lib64'):
        for file in (Path(app) / directory).rglob('*'):
            if not file.is_file() or file.is_symlink():
                continue
            with file.open('rb') as stream:
                header = stream.read(20)
            if (len(header) == 20 and header[:6] == b'\x7fELF\x02\x01'
                    and struct.unpack_from('<HH', header, 16) in ((2, 62), (3, 62))):
                yield file
