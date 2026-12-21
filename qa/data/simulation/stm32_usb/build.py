#!/usr/bin/env python3
"""Rebuild USB fixtures with Arm GNU 14.3.rel1 and the same pinned ST/CMSIS
versions as ../stm32/build.py. No toolchain/download is required to run fixtures.
SPDX-License-Identifier: GPL-3.0-or-later
"""
from pathlib import Path
import argparse,subprocess
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--gcc',type=Path,required=True)
p.add_argument('--dependencies',type=Path,required=True,help='cmsis/{CMSIS/Core/Include}, device-f1/f4 and hal-f1/f4 trees')
a=p.parse_args();here=Path(__file__).resolve().parent
for family,target,core in (('f1','STM32F103xB','cortex-m3'),('f4','STM32F427xx','cortex-m4')):
    hal=a.dependencies/('hal-'+family);device=a.dependencies/('device-'+family)
    name='f103-usb' if family=='f1' else 'f427-usb';output=here/(name+'.elf')
    sources=[here/'main.c',device/f'Source/Templates/system_stm32{family}xx.c']
    sources += [hal/f'Src/stm32{family}xx_hal{suffix}.c' for suffix in ('','_rcc','_rcc_ex','_gpio','_cortex','_flash','_pwr','_pcd','_pcd_ex')]
    sources.append(hal/f'Src/stm32{family}xx_ll_usb.c')
    subprocess.run([str(a.gcc),'-Os','-g1','-mthumb','-mcpu='+core,'-mfloat-abi=soft','-ffreestanding',
        '-ffunction-sections','-fdata-sections','-nostdlib','-D'+target,'-DUSE_HAL_DRIVER',
        '-I'+str(here),'-I'+str(hal/'Inc'),'-I'+str(device/'Include'),'-I'+str(a.dependencies/'cmsis/CMSIS/Core/Include'),
        '-T'+str(here/'firmware.ld'),'-Wl,--gc-sections','-o',str(output),*map(str,sources),'-lgcc'],check=True)
    objcopy=a.gcc.with_name(a.gcc.name.replace('gcc','objcopy'))
    for fmt,suffix in (('ihex','.hex'),('binary','.bin')):
        subprocess.run([str(objcopy),'-O',fmt,str(output),str(here/(name+suffix))],check=True)
