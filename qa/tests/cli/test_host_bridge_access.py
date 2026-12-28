"""Verify denied Host Bridge access through the raw worker protocol, without GUI/API guards.

SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import os
from pathlib import Path
import queue
import socket
import subprocess
import sys
import tempfile
import threading
import unittest

WORKER = os.environ.get('CIRCUITALIVE_TEST_WORKER')


class HostBridgeAccessTests(unittest.TestCase):
    def setUp(self):
        if not WORKER:
            self.skipTest('Set CIRCUITALIVE_TEST_WORKER or run with --worker')

    def test_native_models_cannot_grant_themselves_network_access(self):
        for kind in ('host_uart', 'host_usb', 'host_wifi', 'host_ethernet'):
            with self.subTest(kind=kind):
                with socket.socket() as probe:
                    probe.bind(('127.0.0.1', 0))
                    port = probe.getsockname()[1]
                bindings = []
                if kind == 'host_uart':
                    for name, signal, slot in (('VCC', 'v(out)', -1), ('GND', '', -1),
                                               ('RX', 'v(out)', -1), ('CTS', '', -1),
                                               ('TX', '', 0), ('RTS', '', 1)):
                        bindings.append(dict(id=name, signal=signal, high='', low='',
                                             pullup='', driver_slot=slot))
                device = dict(id='U1', engine='native', device=kind, source='',
                              clock_hz=16000000, quantum=1e-6, firmware='', firmware_size=0,
                              eeprom='', eeprom_size=0, pins=[], bindings=bindings,
                              options=json.dumps(dict(transport='nat' if kind in ('host_ethernet', 'host_wifi') else 'tcp-server', address='127.0.0.1',
                                                      port=port, localPort=80, authorized=True,
                                                      host_access_grants=['*'])))
                configure = dict(op='configure', netlist='Consent test\nV1 out 0 3.3\nR1 out 0 1k\n.end\n',
                                 step=1e-6, max_step=1e-6, horizon=.01, uic=False, capacity=32,
                                 signals=['v(out)'], programmable_devices=[device])
                with tempfile.TemporaryFile(mode='w+') as errors:
                    worker = subprocess.Popen([str(Path(WORKER).resolve())], text=True,
                                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                              stderr=errors, bufsize=1)
                    lines = queue.Queue()

                    def read_responses():
                        for line in worker.stdout:
                            lines.put(line)
                        lines.put('')

                    reader = threading.Thread(target=read_responses, daemon=True)
                    reader.start()

                    def exchange(request):
                        worker.stdin.write(json.dumps(request)+'\n')
                        worker.stdin.flush()
                        line = lines.get(timeout=30)
                        self.assertTrue(line, 'Worker exited without a response')
                        return json.loads(line)

                    try:
                        self.assertEqual(exchange(dict(op='hello'))['version'], 9)
                        prepared = exchange(configure)
                        self.assertTrue(prepared['ok'], prepared)
                        denied = exchange(dict(op='advance', time=.00001))
                        self.assertFalse(denied['ok'], denied)
                        self.assertIn('authorization', denied['error'])
                        self.assertTrue(exchange(dict(op='snapshot'))['ok'])
                        # Check while the worker is alive, before Stop could close
                        # an accidentally opened listener and hide the violation.
                        self.assertIsNone(worker.poll())
                        with socket.socket() as available:
                            available.bind(('127.0.0.1', port))
                        self.assertTrue(exchange(dict(op='stop'))['ok'])
                        worker.stdin.close()
                        self.assertEqual(worker.wait(timeout=30), 0)
                    finally:
                        if worker.poll() is None:
                            worker.kill()
                            worker.wait(timeout=5)
                        reader.join(timeout=5)
                        worker.stdout.close()
                        if not worker.stdin.closed:
                            worker.stdin.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--worker', type=Path, required=True)
    args, remaining = parser.parse_known_args()
    WORKER = args.worker
    unittest.main(argv=[sys.argv[0]] + remaining)
