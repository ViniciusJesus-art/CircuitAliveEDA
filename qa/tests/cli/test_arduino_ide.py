#!/usr/bin/env python3
"""Opt-in integration test using the real Arduino CLI, avrdude and monitor frontend.

Use an isolated Arduino CLI config with Arduino AVR Boards already installed.
No physical serial device, system driver, or normal Arduino sketchbook is touched.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import os
from pathlib import Path
import queue
import signal
import shutil
import subprocess
import threading
import time


class ProcessTree:
    """Retain a job handle so Windows timeouts also stop helper/avrdude children."""
    def __init__(self, process):
        self.handle = None
        if os.name == 'nt':
            import ctypes
            from ctypes import wintypes
            self.kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            self.kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
            self.kernel.CreateJobObjectW.restype = wintypes.HANDLE
            self.kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
            self.kernel.TerminateJobObject.argtypes = [wintypes.HANDLE, wintypes.UINT]
            self.kernel.CloseHandle.argtypes = [wintypes.HANDLE]
            self.handle = self.kernel.CreateJobObjectW(None, None)
            if not self.handle or not self.kernel.AssignProcessToJobObject(self.handle, int(process._handle)):
                self.close()
                process.kill()
                raise ctypes.WinError(ctypes.get_last_error())

    def kill(self, process):
        if self.handle:
            self.kernel.TerminateJobObject(self.handle, 1)
        else:
            os.killpg(process.pid, signal.SIGKILL)

    def close(self):
        if self.handle:
            self.kernel.CloseHandle(self.handle)
            self.handle = None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qa', type=Path, required=True)
    parser.add_argument('--cli', type=Path, required=True)
    parser.add_argument('--discovery', type=Path, required=True)
    parser.add_argument('--config', type=Path, required=True)
    parser.add_argument('--artifacts', type=Path, required=True)
    parser.add_argument("--board", choices=("uno", "uno_r2", "nano", "nano168"), default="uno")
    args = parser.parse_args()
    fqbn = "circuitalive:avr:" + args.board
    root = Path(__file__).resolve().parents[3]
    artifacts = args.artifacts.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    config = json.loads(args.config.read_text())
    # This test requires an explicit JSON config and a sketchbook contained in
    # its artifact directory, so rerunning cannot replace the user's platform.
    sketchbook = Path(config['directories']['user']).resolve()
    if not sketchbook.is_relative_to(artifacts):
        raise RuntimeError('The test sketchbook must be inside --artifacts')
    platform = sketchbook / 'hardware/circuitalive/avr'
    (platform / 'tools').mkdir(parents=True, exist_ok=True)
    for name in ('boards.txt', 'platform.txt'):
        shutil.copy2(root / 'simulation/arduino/avr' / name, platform / name)
    helper_name = 'circuitalive-arduino-discovery' + ('.exe' if os.name == 'nt' else '')
    shutil.copy2(args.discovery, platform / 'tools' / helper_name)
    cli = [str(args.cli.resolve()), '--config-file', str(args.config.resolve())]

    def run(arguments, name):
        process = subprocess.Popen(cli + arguments, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   text=True, start_new_session=True)
        tree = ProcessTree(process)
        try:
            stdout, stderr = process.communicate(timeout=35)
        except subprocess.TimeoutExpired:
            tree.kill(process)
            stdout, stderr = process.communicate(timeout=5)
            (artifacts / (name + '.log')).write_text(stdout + stderr)
            raise
        finally:
            tree.close()
        (artifacts / (name + '.log')).write_text(stdout + stderr)
        if process.returncode:
            raise RuntimeError(name + ': ' + stdout + stderr)
        return stdout

    for state in ('HIGH', 'LOW'):
        sketch = sketchbook / ('Upload' + state)
        sketch.mkdir(exist_ok=True)
        (sketch / (sketch.name + '.ino')).write_text(
            f'void setup(){{pinMode(LED_BUILTIN,OUTPUT);digitalWrite(LED_BUILTIN,{state});Serial.begin(9600);}}\n'
            'void loop(){if(Serial.available())Serial.write(Serial.read());}\n')
        run(['compile', '--fqbn', fqbn, '--output-dir', str(artifacts / state), str(sketch)], 'compile-' + state)
    session = artifacts / 'session'
    session.mkdir(exist_ok=True)
    for name in ('ready.json', 'sample.json', 'finish', 'pause', 'resume'):
        (session / name).unlink(missing_ok=True)
    environment = dict(os.environ, CIRCUITALIVE_ARDUINO_E2E=str(session), CIRCUITALIVE_ARDUINO_BOARD=args.board)
    with (artifacts / 'editor-session.log').open('w') as output:
        editor = subprocess.Popen([str(args.qa.resolve()), '--run_test=ArduinoProgramming/ArduinoIdeEndToEnd',
                                   '--report_level=detailed'], env=environment, stdout=output, stderr=output)
        try:
            def wait_value(path, predicate=lambda value: True, timeout=15):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    if editor.poll() is not None:
                        raise RuntimeError((artifacts / 'editor-session.log').read_text())
                    try:
                        value = json.loads(path.read_text())
                        if predicate(value):
                            return value
                    except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                        pass
                    time.sleep(.03)
                raise TimeoutError(str(path))

            ready = wait_value(session / 'ready.json')
            port = ready['endpoint'].split(';')[0]
            boards = json.loads(run(['board', 'list', '--json', '--discovery-timeout', '2s'], 'board-list'))
            selected = next(p for p in boards['detected_ports'] if p['port']['address'] == port)
            assert any(b['fqbn'] == fqbn for b in selected['matching_boards']), selected
            levels = {}
            for state in ('HIGH', 'LOW'):
                run(['upload', '--fqbn', fqbn, '--port', port,
                     '--input-dir', str(artifacts / state)], 'upload-' + state)
                sample = wait_value(session / 'sample.json', lambda s: s['led'] > 4.5 if state == 'HIGH' else s['led'] < .1)
                levels[state] = sample['led']

            messages = queue.Queue()
            (session / 'pause').touch()
            wait_value(session / 'sample.json', lambda s: s['paused'])
            with (artifacts / 'monitor-errors.log').open('w') as errors:
                monitor = subprocess.Popen(cli + ['monitor', '--fqbn', fqbn, '--port', port,
                    '--config', 'baudrate=9600', '--raw'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors)
                def read_output():
                    while True:
                        byte = monitor.stdout.read(1)
                        if not byte:
                            break
                        messages.put(byte)
                reader = threading.Thread(target=read_output, daemon=True)
                reader.start()
                try:
                    time.sleep(1)
                    payload = b'CircuitAlive IDE serial echo 123\n'
                    monitor.stdin.write(payload)
                    monitor.stdin.flush()
                    time.sleep(.2)
                    assert messages.empty(), 'Firmware serial input advanced while paused'
                    (session / 'resume').touch()
                    wait_value(session / 'sample.json', lambda s: not s['paused'])
                    received = b''
                    deadline = time.monotonic() + 10
                    while payload not in received and time.monotonic() < deadline:
                        try:
                            received += messages.get(timeout=.1)
                        except queue.Empty:
                            if monitor.poll() is not None:
                                break
                    (artifacts / 'serial-output.bin').write_bytes(received)
                    assert payload in received, (received, (artifacts / 'monitor-errors.log').read_text())
                finally:
                    monitor.terminate()
                    monitor.wait(timeout=5)
                    try:
                        monitor.stdin.close()
                    except BrokenPipeError:
                        pass
                    monitor.stdout.close()
                    reader.join(timeout=2)
            first = wait_value(session / 'sample.json')
            start = time.monotonic()
            time.sleep(1)
            last = wait_value(session / 'sample.json')
            result = dict(board=selected, led_levels=levels, serial_echo=True, pause_buffers_serial=True,
                          observed_speed=(last['time'] - first['time']) / (time.monotonic() - start))
            (artifacts / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        finally:
            (session / 'finish').touch()
            code = editor.wait(timeout=15)
            if code:
                raise RuntimeError((artifacts / 'editor-session.log').read_text())
    remaining = json.loads(subprocess.check_output([str(args.discovery.resolve()), '--list'], text=True))
    assert not any(p.get('hardwareId') == selected['port']['hardware_id'] for p in remaining), remaining
    persistence = json.loads((session / 'persistence.json').read_text())
    assert persistence == dict(saved_bytes=16384 if args.board == "nano168" else 32768, reopened=True), persistence
    result['firmware_persisted_and_reopened'] = True
    result['discovery_removed_on_stop'] = True
    (artifacts / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
