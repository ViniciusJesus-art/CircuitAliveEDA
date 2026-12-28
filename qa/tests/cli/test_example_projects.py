"""Offline packaging checks for the ready-to-open CircuitAlive example projects.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import importlib.util
import json
import os
from pathlib import Path
import re
import unittest

ROOT=Path(__file__).resolve().parents[3]
COLLECTION=Path(os.environ.get('CIRCUITALIVE_TEST_EXAMPLES',ROOT/'demos/simulation/New-Feature'))
spec=importlib.util.spec_from_file_location('example_schematic',ROOT/'tools/circuitalive/examples/schematic.py')
module=importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ExampleProjectsTests(unittest.TestCase):
    def test_catalog_is_self_contained_and_has_all_requested_areas(self):
        catalog=json.loads((COLLECTION/'catalog.json').read_text(encoding='utf-8'))
        self.assertEqual(catalog['schema_version'],1)
        categories={c['id'] for c in catalog['categories']}
        self.assertEqual(categories,{'basic','analog','digital','memory','ir','avr','stm32','host','systems','esp'})
        self.assertEqual(len({entry['id'] for entry in catalog['examples']}),len(catalog['examples']))
        # A project added to the collection must also appear in the menu.
        self.assertEqual({entry['project'] for entry in catalog['examples']},
                         {path.relative_to(COLLECTION).as_posix() for path in COLLECTION.rglob('*.kicad_pro')})
        for entry in catalog['examples']:
            with self.subTest(example=entry['id']):
                paths=[(COLLECTION/entry[key]).resolve() for key in ('project','schematic','readme')]
                for path in paths:
                    self.assertTrue(path.is_relative_to(COLLECTION.resolve()))
                    self.assertTrue(path.is_file(),path)
                self.assertEqual(paths[0].stem,paths[1].stem)
                self.assertIn(entry['category'],categories)
                text=paths[1].read_text(encoding='utf-8')
                self.assertNotIn('/home/',text)
                self.assertNotIn('qa/data/',text)
                for part in module.children(text):
                    if not re.match(r'\(symbol\s+\(lib_id',part):continue
                    props={}
                    for prop in module.children(part):
                        match=re.match(r'\(property ("(?:[^"\\]|\\.)*") ("(?:[^"\\]|\\.)*")',prop)
                        if match:props[json.loads(match[1])]=json.loads(match[2])
                    for resource in json.loads(props.get('CA.Resources','{}')).values():
                        file=Path(resource['path'])
                        self.assertFalse(file.is_absolute())
                        target=(paths[1].parent/file).resolve()
                        self.assertTrue(target.is_relative_to(paths[1].parent))
                        self.assertTrue(target.is_file(),target)
                        self.assertGreater(target.stat().st_size,0)
                    model=props.get('CA.Model','')
                    if model and not model.startswith('builtin:'):
                        self.assertTrue((paths[1].parent/model).is_file())
                if entry['id']=='usb_diagnostico':self.assertEqual(entry['status'],'diagnostic')

    def test_generated_firmware_matches_the_bundled_images(self):
        spec=importlib.util.spec_from_file_location('example_firmware',ROOT/'tools/circuitalive/examples/firmware.py')
        firmware=importlib.util.module_from_spec(spec);spec.loader.exec_module(firmware)
        import tempfile
        with tempfile.TemporaryDirectory() as temporary:
            dest=Path(temporary)
            firmware.uart_echo(dest);firmware.wifi_http(dest)
            for project,stem in (('terminal_tcp','uart_echo'),('terminal_pty','uart_echo'),('wifi_at_http','wifi_http')):
                for suffix in ('.hex','.bin'):
                    self.assertEqual((dest/(stem+suffix)).read_bytes(),
                        (COLLECTION/'08_host_interfaces'/project/'firmware'/(stem+suffix)).read_bytes())


if __name__=='__main__':unittest.main()
