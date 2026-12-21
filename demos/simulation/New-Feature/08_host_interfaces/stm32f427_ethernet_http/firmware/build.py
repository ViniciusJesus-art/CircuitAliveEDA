#!/usr/bin/env python3
"""Rebuild the real HAL ETH + lwIP 2.2.1 ARM fixture (GNU Arm 14.3.rel1).
HAL/CMSIS versions and layout: ../stm32_usb/build.py. --lwip is upstream
lwip-tcpip/lwip tag STABLE-2_2_1_RELEASE. No downloads during normal tests.
SPDX-License-Identifier: GPL-3.0-or-later
"""
from pathlib import Path
import argparse, subprocess
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--gcc',type=Path,required=True)
p.add_argument('--dependencies',type=Path,required=True)
p.add_argument('--lwip',type=Path,required=True)
a=p.parse_args();here=Path(__file__).resolve().parent;hal=a.dependencies/'hal-f4';device=a.dependencies/'device-f4'
sources=[here/'main.c',device/'Source/Templates/system_stm32f4xx.c']
sources += [hal/f'Src/stm32f4xx_hal{suffix}.c' for suffix in ('','_rcc','_rcc_ex','_gpio','_cortex','_flash','_pwr','_eth')]
core=a.lwip/'src/core'
sources += sorted(core.glob('*.c'))+sorted((core/'ipv4').glob('*.c'))+[a.lwip/'src/netif/ethernet.c']
output=here/'f427-ethernet.elf'
subprocess.run([str(a.gcc),'-Os','-g1','-mthumb','-mcpu=cortex-m4','-mfloat-abi=soft','-ffreestanding','-fno-builtin',
    '-ffunction-sections','-fdata-sections','-nostdlib','-DSTM32F427xx','-DUSE_HAL_DRIVER',
    '-I'+str(here),'-I'+str(hal/'Inc'),'-I'+str(device/'Include'),'-I'+str(a.dependencies/'cmsis/CMSIS/Core/Include'),
    '-I'+str(a.lwip/'src/include'),'-T'+str(here/'firmware.ld'),'-Wl,--gc-sections','-o',str(output),*map(str,sources),'-lgcc'],check=True)
objcopy=a.gcc.with_name(a.gcc.name.replace('gcc','objcopy'))
for fmt,suffix in (('ihex','.hex'),('binary','.bin')):
    subprocess.run([str(objcopy),'-O',fmt,str(output),str(here/('f427-ethernet'+suffix))],check=True)
