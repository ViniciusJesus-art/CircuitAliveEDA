"""Small, auditable Thumb assembler for the bundled UART/AT examples.
No toolchain or network is needed to generate or execute these firmware images.
SPDX-License-Identifier: GPL-3.0-or-later
"""
from pathlib import Path
import struct


class Firmware:
    def __init__(self):
        self.words, self.literals, self.branches, self.labels, self.data = [], [], [], {}, {}

    def emit(self, *values): self.words.extend(values)
    def ldr(self, reg, value): self.literals.append((len(self.words),reg,value));self.emit(0)
    def label(self, name): self.labels[name] = len(self.words)
    def branch(self, opcode, name): self.branches.append((len(self.words),opcode,name));self.emit(0)

    def uart(self):
        self.ldr(0,0x40021018);self.ldr(1,0x4005);self.emit(0x6001)
        self.ldr(0,0x40010804);self.ldr(1,0x444444b4);self.emit(0x6001)
        self.ldr(4,0x40013800);self.emit(0x2145,0x60a1)
        self.ldr(1,0x200c);self.emit(0x60e1)

    def receive(self, name):
        self.label(name);self.emit(0x6820,0x2120,0x4208);self.branch(0xd000,name);self.emit(0x6860)

    def send(self, name, data):
        assert 0 < len(data) < 256
        self.data[name] = data
        self.ldr(6,name);self.emit(0x2700|len(data))
        self.label(name+'_tx');self.emit(0x6820,0x2180,0x4208);self.branch(0xd000,name+'_tx')
        self.emit(0x7830,0x6060,0x3601,0x3f01);self.branch(0xd100,name+'_tx')

    def wait(self, name, sequence):
        self.emit(0x2500)
        self.receive(name)
        self.emit(0x022d,0x4305)  # Accumulate received bytes in r5.
        self.ldr(1,int.from_bytes(sequence,'big'))
        if len(sequence) < 4:
            self.ldr(2,(1<<(len(sequence)*8))-1);self.emit(0x4015) # AND r5,r2
        self.emit(0x428d);self.branch(0xd100,name)

    def save(self, directory, stem):
        if len(self.words)%2:self.emit(0xbf00)
        pool = 0x100+2*len(self.words)
        offset = pool+4*len(self.literals)
        addresses = {}
        for name,data in self.data.items():addresses[name]=0x08000000+offset;offset+=len(data)
        image = bytearray(b'\xff')*offset
        struct.pack_into('<II',image,0,0x20001000,0x08000101)
        for index,opcode,target in self.branches:
            delta = self.labels[target]-index-2
            mask = 0x7ff if opcode == 0xe000 else 0xff
            assert -(mask+1)//2 <= delta <= mask//2,(target,delta)
            self.words[index]=opcode|(delta&mask)
        for index,reg,value in self.literals:
            immediate=(pool-((0x100+2*index+4)&~3))//4
            assert 0<=immediate<=255
            self.words[index]=0x4800|(reg<<8)|immediate
            struct.pack_into('<I',image,pool,addresses[value] if isinstance(value,str) else value);pool+=4
        for index,word in enumerate(self.words):struct.pack_into('<H',image,0x100+2*index,word)
        for name,data in self.data.items():image[addresses[name]-0x08000000:addresses[name]-0x08000000+len(data)]=data
        def record(address,kind,data):
            data=bytes([len(data),address>>8,address&255,kind])+bytes(data)
            return ':'+(data+bytes([-sum(data)&255])).hex().upper()
        lines=[record(0,4,b'\x08\x00')]+[record(i,0,image[i:i+16]) for i in range(0,len(image),16)]+[record(0,1,b'')]
        directory.mkdir(parents=True,exist_ok=True)
        (directory/(stem+'.bin')).write_bytes(image)
        (directory/(stem+'.hex')).write_text('\n'.join(lines)+'\n')


def uart_echo(directory):
    f=Firmware();f.uart()
    f.send('banner',b'CircuitAlive STM32 UART echo\r\n')
    f.receive('echo_rx');f.emit(0x4603) # MOV r3,r0
    f.label('echo_tx');f.emit(0x6820,0x2180,0x4208);f.branch(0xd000,'echo_tx')
    f.emit(0x6063);f.branch(0xe000,'echo_rx')
    f.save(directory,'uart_echo')


def wifi_http(directory):
    f=Firmware();f.uart()
    f.send('echo_off',b'ATE0\r\n');f.wait('echo_ok',b'OK')
    f.send('join',b'AT+CWJAP="CircuitAlive",""\r\n');f.wait('join_ok',b'OK')
    f.label('restart_server')
    f.send('listen',b'AT+CIPSERVER=1,07777\r\n');f.wait('listen_ok',b'OK')
    f.wait('http_header',b'\r\n\r\n')
    body=b'Hello through virtual Wi-Fi AT and real STM32 firmware!\n'
    response=b'HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: '+str(len(body)).encode()+b'\r\nConnection: close\r\n\r\n'+body
    f.send('length',b'AT+CIPSEND='+str(len(response)).encode()+b'\r\n');f.wait('prompt',b'>')
    f.send('payload',response);f.wait('sent',b'OK')
    f.send('close',b'AT+CIPCLOSE\r\n');f.wait('closed_ok',b'OK')
    f.branch(0xe000,'restart_server')
    f.save(directory,'wifi_http')
