"""Flash layout and firmware/symbol integrity checks, without an SDK dependency."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / 'tools/circuitalive/prepare_esp_firmware.py'
SPEC = importlib.util.spec_from_file_location('ca_esp_firmware', SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class EspFirmwareTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix='ca esp firmware with spaces ')
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.binary = self.root / 'firmware.bin'
        self.binary.write_bytes(b'\xe9' + bytes(63))

    def test_binary_is_frozen_without_modifying_input(self):
        original = self.binary.read_bytes()
        result = MODULE.prepare('esp8266', 1048576, binary=self.binary)
        self.assertEqual(bytes.fromhex(result['flash']), original)
        self.assertEqual(result['sha256'], hashlib.sha256(original).hexdigest())
        self.assertEqual(self.binary.read_bytes(), original)

    def test_esp32_segments_keep_flash_offsets_and_erased_gaps(self):
        application = self.root / 'app.bin'
        application.write_bytes(b'CA_APP')
        result = MODULE.prepare('esp32', 4194304, segments=[(0x1000, self.binary), (0x10000, application)])
        image = bytes.fromhex(result['flash'])
        self.assertEqual(image[:0x1000], b'\xff' * 0x1000)
        self.assertEqual(image[0x1000], 0xe9)
        self.assertEqual(image[0x10000:], b'CA_APP')

    def test_bad_capacity_layout_and_overlap_are_rejected(self):
        for capacity in (0, 262145, 32 * 1024 * 1024):
            with self.subTest(capacity=capacity), self.assertRaises(ValueError):
                MODULE.prepare('esp8266', capacity, binary=self.binary)
        for segments in ([(-1, self.binary)], [(4194300, self.binary)],
                         [(0x1000, self.binary), (0x1010, self.binary)], [(0x10000, self.binary)]):
            with self.subTest(segments=segments), self.assertRaises(ValueError):
                MODULE.prepare('esp32', 4194304, segments=segments)

    def test_arm_elf_cannot_supply_xtensa_symbols(self):
        elf = self.root / 'wrong.elf'
        data = bytearray(52)
        data[:6] = b'\x7fELF\x01\x01'
        struct.pack_into('<H', data, 18, 40)
        elf.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'Xtensa'):
            MODULE.prepare('esp8266', 1048576, binary=self.binary, elf=elf, sdk='arduino-esp8266-3.1.2')

    def test_cli_cannot_overwrite_the_firmware_input(self):
        original = self.binary.read_bytes()
        result = subprocess.run([sys.executable, SCRIPT, '--chip', 'esp8266', '--bin', self.binary,
                                 '--out', self.binary], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('must not overwrite', result.stderr)
        self.assertEqual(self.binary.read_bytes(), original)


if __name__ == '__main__':
    unittest.main()
