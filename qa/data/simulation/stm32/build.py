#!/usr/bin/env python3
"""Rebuild the checked-in HAL fixtures with an external Arm GNU toolchain.

Inputs: CMSIS Core 5.9.0; cmsis-device-f1 c8e9a4a4f16b6d2cb2a2083cbe5161025280fb22;
cmsis-device-f4 8c79dcf2f1d866d139a5d66240083ae6194b6dd1;
stm32f1xx-hal-driver v1.1.10; stm32f4xx-hal-driver v1.8.3.
No download or compiler is needed by the regression tests or installed runtime.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--gcc', required=True, type=Path)
parser.add_argument('--cmsis', required=True, type=Path,
                    help='Directory containing Core headers, device headers and system_stm32f{1,4}xx.c')
parser.add_argument('--hal-f1', required=True, type=Path)
parser.add_argument('--hal-f4', required=True, type=Path)
parser.add_argument('--family', choices=('f1', 'f4'), help='Rebuild only one family')
parser.add_argument('--variant', choices=('hal', 'io', 'dac', 'expanded'), help='Rebuild only one fixture')
args = parser.parse_args()
here = Path(__file__).resolve().parent
for family, target, core, hal in [('f1', 'STM32F103xB', 'cortex-m3', args.hal_f1),
                                   ('f4', 'STM32F427xx', 'cortex-m4', args.hal_f4)]:
    if args.family and family != args.family:
        continue
    name = 'f103' if family == 'f1' else 'f427'
    for variant in (('hal', 'io', 'dac', 'expanded') if family == 'f4' else ('hal', 'io')):
        if args.variant and variant != args.variant:
            continue
        elf = here / (name + '-' + variant + '.elf')
        sources = [here / 'main.c', args.cmsis / f'system_stm32{family}xx.c']
        modules = ['', '_rcc', '_rcc_ex', '_gpio', '_cortex', '_flash', '_pwr']
        flags = ['-mfloat-abi=soft']
        if variant == 'expanded':
            sources.append(here/'expanded.c')
            modules += ['_can', '_dma2d', '_dma']
            flags += ['-DTEST_EXPANDED']
        if variant in ('io', 'dac'):
            sources.append(here / ('io.c' if variant == 'io' else 'dac.c'))
            modules += ['_dma', '_uart', '_spi', '_adc', '_adc_ex', '_tim'] if variant == 'io' else ['_dac']
            flags += ['-DTEST_IO']
            if family == 'f4':
                flags = ['-mfloat-abi=hard', '-mfpu=fpv4-sp-d16', '-DTEST_IO']
        sources += [hal / f'Src/stm32{family}xx_hal{suffix}.c' for suffix in modules]
        subprocess.run([str(args.gcc), '-Os', '-g1', '-mthumb', f'-mcpu={core}', *flags,
                    '-ffreestanding', '-ffunction-sections', '-fdata-sections', '-nostdlib',
                    f'-D{target}', '-DUSE_HAL_DRIVER', f'-I{here}', f'-I{args.cmsis}', f'-I{hal / "Inc"}',
                    '-T' + str(here / 'firmware.ld'), '-Wl,--gc-sections', '-o', str(elf),
                    *map(str, sources), '-lgcc'], check=True)
        objcopy = args.gcc.with_name(args.gcc.name.replace('gcc', 'objcopy'))
        subprocess.run([str(objcopy), '-O', 'ihex', str(elf), str(here / (name + '-' + variant + '.hex'))], check=True)
