"""Release tools must never strip or inspect MCU firmware as host programs."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools/circuitalive/release'))
from host_elf import runtime_elf_files


class HostElfTests(unittest.TestCase):
    def test_only_host_runtime_files_are_selected_and_firmware_is_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            app = Path(directory)
            def put(name, data):
                p = app / name
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(data)
                return p
            header = bytearray(64)
            header[:6] = b'\x7fELF\x02\x01'
            header[16:20] = bytes((3, 0, 62, 0))
            host = put('lib64/plugin.so', header)
            put('share/demos/host-firmware.elf', header)
            header[16] = 1  # Relocatable object, not a runtime binary.
            put('lib/object.o', header)
            put('bin/truncated', b'\x7fELF')
            firmware = put('bin/arm-firmware.elf', (ROOT / 'qa/data/simulation/stm32/f427-hal.elf').read_bytes())
            original = firmware.read_bytes()
            self.assertEqual(set(runtime_elf_files(app)), {host})
            self.assertEqual(firmware.read_bytes(), original)

    @unittest.skipUnless(sys.platform.startswith('linux') and shutil.which('strip'), 'Linux strip required')
    def test_real_host_strip_leaves_real_arm_example_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            app = Path(directory)
            (app / 'bin').mkdir()
            host = app / 'bin/true'
            shutil.copy2('/bin/true', host)
            firmware = app / 'bin/firmware.elf'
            shutil.copy2(ROOT / 'qa/data/simulation/stm32/f427-hal.elf', firmware)
            original = firmware.read_bytes()
            for binary in runtime_elf_files(app):
                subprocess.run(['strip', '--strip-unneeded', str(binary)], check=True)
            self.assertEqual(firmware.read_bytes(), original)
            subprocess.run([str(host)], check=True)


if __name__ == '__main__':
    unittest.main()
