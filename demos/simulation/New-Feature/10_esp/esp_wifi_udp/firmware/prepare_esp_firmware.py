#!/usr/bin/env python3
"""Freeze an ESP flash image and optional verified ESP8266 Wi-Fi symbols.

ESP32: supply --segment OFFSET FILE for bootloader, partitions, application and
any initial data, or --bin with an already merged esptool image. ESP8266 Arduino:
--bin firmware.bin --elf firmware.elf --sdk arduino-esp8266-3.1.2 enables its
version-specific virtual station after validating executable bytes and CRC.
"""
import argparse
import hashlib
import importlib.util
import json
import struct
from pathlib import Path


def prepare(chip, capacity, binary=None, segments=(), elf=None, sdk=None):
    if chip not in ('esp8266', 'esp32'):
        raise ValueError('unsupported ESP chip')
    minimum = 256 * 1024 if chip == 'esp8266' else 2 * 1024 * 1024
    if capacity < minimum or capacity > 16 * 1024 * 1024 or capacity & (capacity - 1):
        raise ValueError('flash size must be a supported power of two in bytes')
    if bool(binary) == bool(segments):
        raise ValueError('choose one --bin or one or more --segment OFFSET FILE pairs')
    flash = bytearray(b'\xff' * capacity)
    occupied = bytearray(capacity)
    end = 0
    for offset, path in ([(0, binary)] if binary else segments):
        data = Path(path).read_bytes()
        if not data or offset < 0 or offset > capacity or len(data) > capacity - offset:
            raise ValueError(f'{path}: empty image or segment outside flash')
        if any(occupied[offset:offset + len(data)]):
            raise ValueError(f'{path}: overlapping flash segments')
        flash[offset:offset + len(data)] = data
        occupied[offset:offset + len(data)] = b'\x01' * len(data)
        end = max(end, offset + len(data))
    payload = bytes(flash[:end])
    boot_offset = 0 if chip == 'esp8266' else 0x1000
    if end <= boot_offset or flash[boot_offset] != 0xe9:
        raise ValueError('image does not contain the selected chip bootloader at its flash offset')
    result = {'schema_version': 1, 'chip': chip, 'flash_bytes': capacity,
              'flash': payload.hex(), 'sha256': hashlib.sha256(payload).hexdigest()}
    if sdk or elf:
        if chip != 'esp8266' or not binary or not elf or sdk != 'arduino-esp8266-3.1.2':
            raise ValueError('network symbols require ESP8266 Arduino 3.1.2 BIN and its matching ELF')
        source = Path(__file__).resolve().parents[2] / 'thirdparty/esp8266-emulator/scripts/network_profile.py'
        if not source.is_file():
            source = Path(__file__).resolve().with_name('network_profile.py')
        spec = importlib.util.spec_from_file_location('ca_esp8266_profile', source)
        profile = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(profile)
        elf_bytes = Path(elf).read_bytes()
        if len(elf_bytes) < 52 or elf_bytes[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<H', elf_bytes, 18)[0] != 94:
            raise ValueError('network symbols require a 32-bit little-endian Xtensa ELF')
        result.update(sdk=sdk, network_symbols=profile.check_image(payload, elf_bytes, str(binary)),
                      elf_sha256=hashlib.sha256(elf_bytes).hexdigest())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--chip', choices=('esp8266', 'esp32'), required=True)
    parser.add_argument('--flash-size', type=lambda s: int(s, 0), default=4 * 1024 * 1024)
    parser.add_argument('--bin', type=Path)
    parser.add_argument('--segment', action='append', nargs=2, metavar=('OFFSET', 'FILE'), default=[])
    parser.add_argument('--elf', type=Path)
    parser.add_argument('--sdk', choices=('arduino-esp8266-3.1.2',))
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    try:
        inputs = [p.resolve() for p in [args.bin, args.elf] if p]
        inputs.extend(Path(p).resolve() for _, p in args.segment)
        if args.out.resolve() in inputs:
            raise ValueError('output must not overwrite firmware or symbols')
        document = prepare(args.chip, args.flash_size, args.bin,
                           [(int(offset, 0), path) for offset, path in args.segment], args.elf, args.sdk)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(document, separators=(',', ':')) + '\n')
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f'Wrote {args.out} ({args.chip}, {args.flash_size} bytes flash)')


if __name__ == '__main__':
    main()
