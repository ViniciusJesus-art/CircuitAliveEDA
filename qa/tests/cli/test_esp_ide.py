#!/usr/bin/env python3
"""Opt-in stock Arduino CLI compile/discovery/upload/monitor against a virtual ESP.

Requires an isolated JSON CLI config and installed official ESP board cores.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import os
from pathlib import Path
import queue
import subprocess
import threading
import time
from test_arduino_ide import ProcessTree


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qa', type=Path, required=True)
    parser.add_argument('--cli', type=Path, required=True)
    parser.add_argument('--config', type=Path, required=True)
    parser.add_argument('--chip', choices=('esp8266', 'esp32'), required=True)
    parser.add_argument('--artifacts', type=Path, required=True)
    args = parser.parse_args()
    directory = args.artifacts.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    config = json.loads(args.config.read_text())
    data = Path(config['directories']['data']).resolve()
    if not data.is_relative_to(directory.parent):
        raise RuntimeError('Use isolated ESP core data inside the artifact parent directory')
    cli = [str(args.cli.resolve()), '--config-file', str(args.config.resolve())]
    fqbn = 'esp8266:esp8266:d1_mini' if args.chip == 'esp8266' else 'esp32:esp32:esp32'

    def run(command, name, timeout=120, env=None):
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, start_new_session=True, env=env)
        tree = ProcessTree(process)
        try:
            try:
                output, _ = process.communicate(timeout=timeout)
            except subprocess.TimeoutExpired:
                tree.kill(process)
                output, _ = process.communicate(timeout=5)
                (directory / (name + '.log')).write_text(output)
                raise
            (directory / (name + '.log')).write_text(output)
            if process.returncode:
                raise RuntimeError(name + ': ' + output)
            return output
        finally:
            tree.close()

    run([str(args.qa.resolve()), '--run_test=EspProgramming/InstallExternalIdeIntegration'], 'integration',
        env={**os.environ, 'CIRCUITALIVE_ESP_IDE_DATA': str(data)})
    sketch = directory / 'UploadTest'
    sketch.mkdir(exist_ok=True)
    (sketch / 'UploadTest.ino').write_text(
        '#include <Arduino.h>\n'
        'void setup(){pinMode(2,OUTPUT);digitalWrite(2,HIGH);Serial.begin(115200);}\n'
        'void loop(){Serial.println("CA_ESP_STANDARD_IDE");'
        'for(unsigned i=0;i<100;++i){while(Serial.available())Serial.write(Serial.read());delay(1);}}\n')
    run(cli + ['compile', '--jobs', '2', '--fqbn', fqbn, '--output-dir', str(directory / 'compiled'), str(sketch)],
        'compile', timeout=300)
    control = directory / 'session.json'
    done = Path(str(control) + '.done')
    control.unlink(missing_ok=True)
    done.unlink(missing_ok=True)
    env = {**os.environ, 'CIRCUITALIVE_ESP_UPLOAD_SESSION': str(control), 'CIRCUITALIVE_ESP_UPLOAD_CHIP': args.chip}
    with (directory / 'simulation.log').open('w') as log:
        qa = subprocess.Popen([str(args.qa.resolve()), '--run_test=EspProgramming/ExternalToolSession'],
                              env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        tree = ProcessTree(qa)
        try:
            deadline = time.monotonic() + 30
            endpoint = None
            while time.monotonic() < deadline:
                if qa.poll() is not None:
                    raise RuntimeError((directory / 'simulation.log').read_text())
                try:
                    endpoint = json.loads(control.read_text())['endpoint']
                    break
                except (FileNotFoundError, json.JSONDecodeError):
                    time.sleep(.02)
            if not endpoint:
                raise TimeoutError('ESP serial endpoint was not published')
            ports = json.loads(run(cli + ['board', 'list', '--json', '--discovery-timeout', '2s'], 'board-list'))
            selected = next(p for p in ports['detected_ports'] if p['port']['address'] == endpoint)
            assert selected['port']['protocol'] == 'circuitalive-esp', selected
            assert any(board['fqbn'] == fqbn for board in selected['matching_boards']), selected
            run(cli + ['upload', '--fqbn', fqbn, '--port', endpoint, '--protocol', 'circuitalive-esp',
                       '--input-dir', str(directory / 'compiled')], 'upload', timeout=60)
            messages = queue.Queue()
            with (directory / 'monitor-errors.log').open('w') as errors:
                monitor = subprocess.Popen(cli + ['monitor', '--fqbn', fqbn, '--port', endpoint,
                    '--protocol', 'circuitalive-esp', '--config', 'baudrate=115200', '--raw'],
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors, start_new_session=True)
                monitor_tree = ProcessTree(monitor)

                def read_output():
                    while True:
                        byte = monitor.stdout.read(1)
                        if not byte:
                            return
                        messages.put(byte)

                reader = threading.Thread(target=read_output, daemon=True)
                reader.start()
                received = b''
                try:
                    deadline = time.monotonic() + 35
                    sent = False
                    payload = b'CA_SERIAL_ECHO_123\n'
                    while time.monotonic() < deadline:
                        if b'CA_ESP_STANDARD_IDE' in received and not sent:
                            monitor.stdin.write(payload)
                            monitor.stdin.flush()
                            sent = True
                        if sent and payload in received:
                            break
                        try:
                            received += messages.get(timeout=.1)
                        except queue.Empty:
                            if monitor.poll() is not None:
                                break
                    (directory / 'monitor-output.bin').write_bytes(received)
                    assert b'CA_ESP_STANDARD_IDE' in received, (received, (directory / 'monitor-errors.log').read_text())
                    assert payload in received, received
                finally:
                    if monitor.poll() is None:
                        monitor_tree.kill(monitor)
                    monitor.wait(timeout=5)
                    monitor_tree.close()
                    monitor.stdin.close()
                    monitor.stdout.close()
                    reader.join(timeout=2)
            done.write_text('{}')
            qa.wait(timeout=40)
            if qa.returncode:
                raise RuntimeError((directory / 'simulation.log').read_text())
            print(args.chip + ': official Arduino compile, port discovery, upload, serial output/echo and electrical GPIO passed.')
        finally:
            if qa.poll() is None:
                tree.kill(qa)
                qa.wait(timeout=5)
            tree.close()


if __name__ == '__main__':
    main()
