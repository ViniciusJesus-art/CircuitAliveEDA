#!/usr/bin/env python3
"""Optional rebuild of the precompiled ESP demo firmware. Never runs on Play.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent
    images = json.loads((root / 'images.json').read_text(encoding='utf-8'))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pio', default='pio', help='PlatformIO executable (or full path)')
    parser.add_argument('--env', action='append', choices=sorted(images))
    parser.add_argument('--jobs', type=int, default=2)
    args = parser.parse_args()
    for environment in args.env or images:
        subprocess.run([args.pio, 'run', '-d', str(root), '-e', environment,
                        '-j', str(args.jobs)], check=True)
        chip = images[environment]['chip']
        build = root / '.pio' / 'build' / environment
        command = [sys.executable, str(root / 'prepare_esp_firmware.py'), '--chip', chip,
                   '--flash-size', '0x400000', '--out', str(root / images[environment]['output'])]
        if chip == 'esp8266':
            command += ['--bin', str(build / 'firmware.bin')]
            if images[environment].get('wifi'):
                command += ['--elf', str(build / 'firmware.elf'), '--sdk', 'arduino-esp8266-3.1.2']
        else:
            for offset, filename in [('0x1000', 'bootloader.bin'), ('0x8000', 'partitions.bin'),
                                     ('0x10000', 'firmware.bin')]:
                command += ['--segment', offset, str(build / filename)]
        subprocess.run(command, check=True)


if __name__ == '__main__':
    main()
