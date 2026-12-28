"""Exercise a real ARM GDB client through TCP, Host Bridge and the solver worker.

SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
from pathlib import Path
import queue
import shutil
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[3]
WORKER = None
GDB = None


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'))


class Stm32GdbTests(unittest.TestCase):
    def run_target(self, f4, stateless):
        with socket.socket() as probe:
            probe.bind(('127.0.0.1', 0))
            port = probe.getsockname()[1]
        source = '\n'.join((ROOT/'simulation/runtime'/name).read_text() for name in (
            'mcu-serial.js', 'cortex-m.js', 'stm32-devices.js', 'stm32-serial.js',
            'stm32-analog-dma.js', 'stm32-timers.js', 'stm32-system.js',
            'stm32-usb.js', 'stm32-ethernet.js', 'stm32-can.js', 'stm32-storage.js', 'stm32-media.js', 'stm32-protection.js', 'stm32.js'))
        firmware = bytearray(512)
        struct.pack_into('<II', firmware, 0, 0x20001000, 0x08000101)
        struct.pack_into('<4H', firmware, 0x100, 0x2001, 0x3001, 0x6008, 0xe7fc)
        device = 'stm32f427vi' if f4 else 'stm32f103c8'
        config = dict(id='U1', engine='javascript', device=device, source=source,
                      clock_hz=8e6, quantum=1e-6, firmware=firmware.hex(),
                      firmware_size=len(firmware), eeprom='', eeprom_size=0,
                      pins=['VCC', 'GND'], options=canonical(dict(gdbEnabled=1, gdbPort=port)),
                      bindings=[dict(id='VCC', signal='v(vcc)', high='', low='', pullup='', driver_slot=-1),
                                dict(id='GND', signal='', high='', low='', pullup='', driver_slot=-1)])
        # Exact authorization issued by this trusted test host, as the editor
        # does after its existing Host Bridge consent dialog.
        grant = canonical(dict(id='U1:gdb', transport='gdb', endpoint='', address='127.0.0.1',
                               port=port, local_port=0, baud=115200, data_bits=8, parity='none',
                               stop_bits=1.0, flow='none', reconnect=True, auto_open=True,
                               queue_bytes=65536, context=dict(device=device, target='U1',
                               options=dict(gdbEnabled=1, gdbPort=float(port)))))
        with tempfile.TemporaryFile(mode='w+') as errors, tempfile.TemporaryDirectory() as directory:
            worker = subprocess.Popen([str(WORKER)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=errors, text=True, bufsize=1)
            lines = queue.Queue()

            def reader():
                for line in worker.stdout:
                    lines.put(line)
                lines.put('')

            thread = threading.Thread(target=reader, daemon=True)
            thread.start()

            def exchange(request):
                worker.stdin.write(json.dumps(request)+'\n')
                worker.stdin.flush()
                line = lines.get(timeout=15)
                self.assertTrue(line, 'Worker exited')
                result = json.loads(line)
                self.assertTrue(result.get('ok'), result)
                return result

            child = None
            try:
                exchange(dict(op='configure', netlist='GDB target\nV1 vcc 0 3.3\nR1 vcc 0 1k\n.end\n',
                              step=1e-6, max_step=1e-6, horizon=10., capacity=64, uic=False,
                              accelerate_stateless=stateless, signals=['v(vcc)'],
                              programmable_devices=[config], host_access_grants=[grant]))
                exchange(dict(op='advance', time=1e-6))
                first = exchange(dict(op='snapshot'))
                for _ in range(5):
                    exchange(dict(op='advance', time=.001))
                    self.assertEqual(exchange(dict(op='snapshot'))['time'], first['time'],
                                     'Circuit time must hold while waiting for GDB')
                # An interrupted download/client must not leak protocol mode,
                # staged Flash or queued replies into the next connection.
                def rsp(client, payload):
                    wire = payload.encode('ascii')
                    client.sendall(b'$'+wire+b'#'+f'{sum(wire)&255:02x}'.encode())
                    received = b''
                    until = time.monotonic()+5
                    while time.monotonic() < until:
                        exchange(dict(op='snapshot'))
                        try:
                            received += client.recv(32768)
                        except socket.timeout:
                            pass
                        if b'#' in received and len(received.rsplit(b'#', 1)[1]) >= 2:
                            return received
                    self.fail(f'RSP timed out: {payload!r}, received {received!r}')

                with socket.create_connection(('127.0.0.1', port), timeout=5) as client:
                    client.settimeout(.005)
                    self.assertIn(b'+$OK#', rsp(client, 'QStartNoAckMode'))
                    self.assertTrue(rsp(client, 'vFlashErase:8000000,400').startswith(b'$OK#'))
                    self.assertTrue(rsp(client, 'vFlashWrite:8000100:ab').startswith(b'$OK#'))
                for _ in range(10):
                    exchange(dict(op='snapshot'))
                    time.sleep(.002)
                with socket.create_connection(('127.0.0.1', port), timeout=5) as client:
                    client.settimeout(.005)
                    self.assertIn(b'+$0120#', rsp(client, 'm8000100,2'))
                for _ in range(10):
                    exchange(dict(op='snapshot'))
                    time.sleep(.002)
                elf = ROOT/'qa/data/simulation/stm32'/('f427-hal.elf' if f4 else 'f103-hal.elf')
                commands = [
                    'set pagination off', 'set confirm off', 'set remotetimeout 10',
                    f'target extended-remote 127.0.0.1:{port}', 'monitor reset halt',
                    'set $r1=0x20000000', 'set {unsigned int}0x20000000=0x12345678',
                    'stepi', 'printf "STEP_R0=%u\\n", $r0', 'break *0x08000104',
                    'continue', 'printf "BREAK_R0=%u\\n", $r0', 'delete breakpoints',
                    'stepi', 'printf "STORE=%u\\n", *(unsigned int*)0x20000000',
                    'set $msp=0x20000800', 'printf "MSP=%x SP=%x\\n", $msp, $sp',
                ]
                if f4:
                    commands += ['set $s0=1.5', 'printf "FLOAT=%.1f\\n", $s0']
                commands += [f'file "{elf}"', 'load', 'monitor reset halt',
                             'break main', 'continue', 'printf "MAIN_REACHED\\n"',
                             'detach']
                script = Path(directory)/'gdb-commands.txt'
                script.write_text('\n'.join(commands)+'\n')
                output = tempfile.TemporaryFile(mode='w+')
                child = subprocess.Popen([GDB, '-q', '-nx', '-batch', '-x', str(script)],
                                         stdout=output, stderr=subprocess.STDOUT, text=True)
                deadline = time.monotonic()+45
                while child.poll() is None and time.monotonic() < deadline:
                    snapshot = exchange(dict(op='snapshot'))
                    exchange(dict(op='advance', time=min(9., snapshot['time']+.000128)))
                    time.sleep(.001)
                if child.poll() is None:
                    child.kill()
                    child.wait(timeout=5)
                output.seek(0)
                transcript = output.read()
                output.close()
                self.assertEqual(child.returncode, 0, transcript)
                for expected in ('STEP_R0=1', 'BREAK_R0=2', 'STORE=2', 'MSP=20000800 SP=20000800', 'MAIN_REACHED'):
                    self.assertIn(expected, transcript)
                if f4:
                    self.assertIn('FLOAT=1.5', transcript)
                self.assertNotIn('rejected', transcript)
                self.assertNotIn('Remote failure', transcript)
                exchange(dict(op='stop'))
                with socket.socket() as closed:
                    self.assertNotEqual(closed.connect_ex(('127.0.0.1', port)), 0,
                                        'Stop must close the GDB listener')
            finally:
                if child and child.poll() is None:
                    child.kill()
                    child.wait(timeout=5)
                worker.stdin.close()
                try:
                    worker.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    worker.kill()
                    worker.wait(timeout=5)
                thread.join(timeout=5)
                worker.stdout.close()

    def test_f103_with_real_gdb(self):
        self.run_target(False, True)

    def test_f427_fpu_with_real_gdb_and_transient_solver(self):
        self.run_target(True, False)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--worker', type=Path, required=True)
    parser.add_argument('--gdb', default=shutil.which('gdb-multiarch') or shutil.which('arm-none-eabi-gdb') or shutil.which('gdb'))
    args, remaining = parser.parse_known_args()
    WORKER = args.worker.resolve()
    GDB = args.gdb
    if not GDB:
        parser.error('An ARM-capable GDB is required')
    unittest.main(argv=[__file__]+remaining)
