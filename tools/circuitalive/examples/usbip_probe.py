#!/usr/bin/env python3
"""Manual USB/IP protocol probe. Does not install drivers or attach an OS device.
Start the USB example and authorize Play before running this script.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse,socket,struct
p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',type=int,default=3240);a=p.parse_args()
def read(port,size):
    out=bytearray()
    while len(out)<size:
        chunk=port.recv(size-len(out))
        if not chunk:raise ConnectionError('USB/IP disconnected')
        out.extend(chunk)
    return bytes(out)
with socket.create_connection(('127.0.0.1',a.port),timeout=60) as port:
    port.sendall(struct.pack('!HHI32s',0x111,0x8003,0,b'1-1'))
    version,operation,status=struct.unpack('!HHI',read(port,8))
    if version!=0x111 or operation!=3 or status:raise RuntimeError('USB/IP import failed')
    device=read(port,312);print('USB/IP attached in user space; VID/PID:',device[300:304].hex())
    sequence=0
    def submit(ep,input,length,setup=b'\0'*8,payload=b''):
        global sequence
        sequence+=1
        packet=struct.pack('!IIIIIIIII',1,sequence,0x10001,int(input),ep,0,length,0,0xffffffff)+struct.pack('!I',0)+setup
        port.sendall(packet+(b'' if input else payload))
        return sequence
    def reply():
        header=struct.unpack('!IIIIIIIIII8s',read(port,48))
        if header[0]!=3 or header[5]:raise RuntimeError('USB transfer failed: '+str(header))
        return header
    submit(0,True,18,bytes([128,6,0,1,0,0,18,0]));header=reply();descriptor=read(port,header[6]);print('Firmware device descriptor:',descriptor.hex())
    submit(0,False,0,bytes([0,9,1,0,0,0,0,0]));reply()
    payload=b'CircuitAlive USB CDC\0\xc0\xdb\xff'
    incoming=submit(1,True,len(payload));submit(1,False,len(payload),payload=payload)
    echoed=None
    for _ in range(2):
        header=reply()
        if header[1]==incoming:echoed=read(port,header[6])
    if echoed!=payload:raise RuntimeError('USB CDC binary echo mismatch')
    print('Firmware USB descriptors and CDC binary echo passed. OS enumeration was not requested.')
