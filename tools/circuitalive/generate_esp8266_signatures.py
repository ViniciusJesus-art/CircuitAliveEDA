#!/usr/bin/env python3
"""Developer-only SDK recognizer regeneration from Arduino 3.1.2 ELF files.
Users upload ordinary BIN files through unmodified esptool; this is not a user
firmware converter. Run only when updating the supported emulator SDK adapter.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import hashlib
from pathlib import Path
import struct
import sys

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'thirdparty/esp8266-emulator/scripts'))
import network_profile

def signatures(path):
    raw=path.read_bytes();sections,_=network_profile.parse_elf(raw,str(path))
    result=[]
    for s in sections:
        if s['type']!=2:continue
        strings_section=sections[s['link']]
        strings=raw[strings_section['offset']:strings_section['offset']+strings_section['size']]
        for at in range(s['offset'],s['offset']+s['size'],s['entsize'] or 16):
            no,address,size,info,other,shndx=struct.unpack_from('<IIIBBH',raw,at)
            name=strings[no:].split(b'\0',1)[0].decode('latin1')
            if name not in network_profile.SYMBOLS:continue
            section=sections[shndx];offset=section['offset']+address-section['addr']
            code=raw[offset:offset+size];mask=bytearray([255])*len(code)
            i=0
            while i<len(code):
                length=2 if code[i]&8 else 3
                if i+length>len(code):raise ValueError('Truncated Xtensa function '+name)
                if length==3 and code[i]&15==1:mask[i+1:i+3]=bytes(2) # L32R pool offset
                if length==3 and code[i]&15==5: # CALLn relative target
                    mask[i]&=0x3f;mask[i+1:i+3]=bytes(2)
                i+=length
            normalized=bytes(b&m for b,m in zip(code,mask))
            prefix=14695981039346656037
            for byte in normalized[:min(len(normalized),12)]:prefix=((prefix^byte)*1099511628211)&0xffffffffffffffff
            result.append((name,len(normalized),prefix,hashlib.sha256(normalized).hexdigest()))
    return result

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf',type=Path,action='append',required=True)
    parser.add_argument('--out',type=Path,default=ROOT/'eeschema/sim/esp_8266_signatures.inc')
    args=parser.parse_args()
    patterns=sorted({pattern for elf in args.elf for pattern in signatures(elf)})
    missing=network_profile.REQUIRED-{p[0] for p in patterns}
    if missing:raise ValueError('Missing SDK functions: '+str(sorted(missing)))
    text='// Generated SDK identification data; see esp_8266_profile.cpp and thirdparty/esp8266-sdk-signatures/NOTICE.md.\n'
    text+='\n'.join('{"%s",%d,0x%xULL,"%s"},'%pattern for pattern in patterns)+'\n'
    args.out.write_text(text)
    print('Wrote',len(patterns),'SDK signatures')

if __name__=='__main__':main()
