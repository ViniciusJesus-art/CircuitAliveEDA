#!/usr/bin/env python3
"""Rebuild the original bare-metal firmware fixtures with Xtensa GCC."""
import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def build(chip, compiler, destination):
    base = 0x40100000 if chip == 'esp8266' else 0x40080000
    with tempfile.TemporaryDirectory(prefix='ca-esp-fixture-') as temp:
        elf = Path(temp) / 'gpio.elf'
        args = [compiler, '-Os', '-mtext-section-literals', '-nostdlib',
                f'-Wl,-Ttext=0x{base:x},-e,_start', str(destination / 'gpio.c'), '-o', str(elf)]
        if chip == 'esp8266':
            args.insert(1, '-DCA_ESP8266')
        subprocess.run(args, check=True)
        data = elf.read_bytes()
        entry, = struct.unpack_from('<I', data, 24)
        shoff, = struct.unpack_from('<I', data, 32)
        stride, count, names_index = struct.unpack_from('<HHH', data, 46)
        sections = [struct.unpack_from('<10I', data, shoff + i * stride) for i in range(count)]
        strings = sections[names_index]
        names = data[strings[4]:strings[4] + strings[5]]
        section = next(s for s in sections if names[s[0]:].split(b'\0', 1)[0] == b'.text')
        text = data[section[4]:section[4] + section[5]]
        image = bytearray(struct.pack('<BBBBI', 0xe9, 1, 2, 0x20, entry))
        if chip == 'esp32':
            image.extend(bytes([0xee]) + bytes(15))
        image.extend(struct.pack('<II', base, len(text)))
        image.extend(text)
        checksum = 0xef
        for byte in text:
            checksum ^= byte
        image.extend(bytes((15 - len(image) % 16) % 16))
        image.append(checksum)
        if chip == 'esp32':
            image = bytes([255]) * 0x1000 + image
        (destination / f'{chip}-gpio.bin').write_bytes(image)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--esp8266-cc', default='xtensa-lx106-elf-gcc')
    parser.add_argument('--esp32-cc', default='xtensa-esp32-elf-gcc')
    options = parser.parse_args()
    for chip, compiler in [('esp8266', options.esp8266_cc), ('esp32', options.esp32_cc)]:
        build(chip, compiler, Path(__file__).resolve().parent)
    directory = Path(__file__).resolve().parent
    subprocess.run([sys.executable, directory.parents[3] / 'tools/circuitalive/prepare_esp_firmware.py',
                    '--chip', 'esp8266', '--flash-size', '1048576',
                    '--bin', directory / 'esp8266-gpio.bin', '--out', directory / 'esp8266-gpio.caesp'], check=True)
