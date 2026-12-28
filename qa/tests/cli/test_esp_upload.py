#!/usr/bin/env python3
"""Opt-in unmodified esptool upload to a powered simulated ESP over RFC2217.
Uses a temporary circuit/project and never touches physical serial devices.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from test_arduino_ide import ProcessTree

ROOT=Path(__file__).resolve().parents[3]

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qa',type=Path,required=True)
    parser.add_argument('--python',default=sys.executable)
    parser.add_argument('--esptool',type=Path)
    parser.add_argument('--platformio',type=Path,help='Use stock PlatformIO compile/upload instead of a tiny fixture BIN')
    parser.add_argument('--chip',choices=('esp8266','esp32'),default='esp8266')
    parser.add_argument('--artifacts',type=Path)
    args=parser.parse_args()
    if not args.esptool and not args.platformio:parser.error('--esptool or --platformio is required')
    temporary=None
    if args.artifacts:
        directory=args.artifacts.resolve();directory.mkdir(parents=True,exist_ok=True)
    else:
        temporary=tempfile.TemporaryDirectory(prefix='ca esp standard upload ');directory=Path(temporary.name)
    control=directory/'session.json';control.unlink(missing_ok=True)
    done=Path(str(control)+'.done');done.unlink(missing_ok=True)
    project=None
    if args.platformio:
        project=directory/'pio-project';(project/'src').mkdir(parents=True,exist_ok=True)
        (project/'src/main.cpp').write_text('#include <Arduino.h>\nvoid setup(){pinMode(2,OUTPUT);digitalWrite(2,HIGH);}\nvoid loop(){delay(100);}\n')
        small=args.chip=='esp8266'
        (project/'platformio.ini').write_text('[env:test]\nplatform = '+('espressif8266@4.2.1' if small else 'espressif32@6.12.0')
            +'\nboard = '+('d1_mini' if small else 'esp32dev')+'\nframework = arduino\nupload_protocol = esptool\n')
        result=subprocess.run([str(args.platformio.resolve()),'run','--project-dir',str(project)],
            stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=300)
        (directory/'pio-build.log').write_text(result.stdout)
        if result.returncode:raise RuntimeError(result.stdout)
    env={**os.environ,'CIRCUITALIVE_ESP_UPLOAD_SESSION':str(control),'CIRCUITALIVE_ESP_UPLOAD_CHIP':args.chip}
    with (directory/'simulation.log').open('w') as log:
        qa=subprocess.Popen([str(args.qa.resolve()),'--run_test=EspProgramming/ExternalToolSession','--log_level=message'],
            env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
        tree=ProcessTree(qa)
        try:
            started=time.monotonic();endpoint=None
            while time.monotonic()-started<30:
                if qa.poll() is not None:raise RuntimeError((directory/'simulation.log').read_text())
                try:endpoint=json.loads(control.read_text())['endpoint'];break
                except (FileNotFoundError,json.JSONDecodeError):time.sleep(.02)
            if not endpoint:raise TimeoutError('Simulated ESP did not publish its serial port')
            image=project/'.pio/build/test/firmware.bin' if project else ROOT/'qa/data/simulation/esp'/(args.chip+'-gpio.bin')
            command=([str(args.platformio.resolve()),'run','--project-dir',str(project),'--target','upload','--upload-port',endpoint]
                if project else [args.python,str(args.esptool.resolve()),'--chip',args.chip,'--port',endpoint,
                '--baud','921600','write_flash','--flash_size','4MB','0x0',str(image)])
            result=subprocess.run(command,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=90)
            (directory/'esptool.log').write_text(result.stdout)
            if result.returncode:raise RuntimeError(result.stdout+'\n'+(directory/'simulation.log').read_text())
            if not project:
                # Exercise the stock stub's windowed read protocol, including
                # client acknowledgements and its final image digest.
                result=subprocess.run([args.python,str(args.esptool.resolve()),'--chip',args.chip,'--port',endpoint,
                    'read_flash','0x0','0x100',str(directory/'readback.bin')],stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,text=True,timeout=30)
                (directory/'readback.log').write_text(result.stdout)
                if result.returncode:raise RuntimeError(result.stdout)
            done.write_text('{}')
            qa.wait(timeout=40)
            if qa.returncode:raise RuntimeError((directory/'simulation.log').read_text())
            saved=next((directory/'firmware/circuitalive').glob('*.bin')).read_bytes()
            original=bytearray(image.read_bytes())
            if args.chip=='esp8266':
                # Standard esptool applies the requested flash-size header.
                original[3]=(original[3]&15)|0x40
            offset=0x10000 if project and args.chip=='esp32' else 0
            if saved[offset:offset+len(original)]!=original:raise AssertionError('Saved flash differs from standard uploaded BIN')
            if not project and (directory/'readback.bin').read_bytes()!=saved[:256]:
                raise AssertionError('Standard esptool readback differs from persisted flash')
            print(args.chip+': '+('stock PlatformIO compile/upload' if project else 'unmodified esptool upload')
                +', flash persistence and native GPIO execution passed.')
        finally:
            if qa.poll() is None:tree.kill(qa);qa.wait(timeout=5)
            tree.close()
    if temporary:temporary.cleanup()

if __name__=='__main__':main()
