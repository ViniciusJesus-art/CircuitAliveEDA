"""A shared model must preserve functional and physical differences."""
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('model_families', ROOT / 'tools/circuitalive/model-families.py')
families = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(families)
sys.path.insert(0, str(ROOT / 'tools/circuitalive'))
from model_files import load_model


class ModelFamilies(unittest.TestCase):
    def setUp(self):
        self.core = {'schema_version': 1, 'backend': 'ngspice', 'id': 'device_a', 'name': 'A',
                     'category': 'Analog/Test', 'pins': [{'id': 'a', 'label': 'A', 'role': 'passive', 'default_pin': '1'}],
                     'parameters': [{'id': 'r', 'label': 'Resistance', 'unit': 'Ohm', 'default': '1k', 'min': 1, 'max': 10000}],
                     'matches': {'library_ids': ['Test:A']}, 'spice': {'instance': ['R${id} ${pin:a} 0 ${param:r}']}}

    def test_equal_pin_counts_do_not_merge_different_functions_pin_roles_or_wiring(self):
        for section in ('equation', 'role', 'pin', 'type'):
            changed = copy.deepcopy(self.core)
            if section == 'equation':
                changed['spice']['instance'][0] = 'C${id} ${pin:a} 0 ${param:r}'
            elif section == 'role':
                changed['pins'][0]['role'] = 'input'
            elif section == 'pin':
                changed['pins'][0]['default_pin'] = '2'
            else:
                changed['parameters'][0]['type'] = 'choice'
                changed['parameters'][0]['choices'] = ['a', 'b']
            self.assertNotEqual(families.functional_contract(self.core), families.functional_contract(changed), section)

    def test_consolidation_preserves_profile_limits_provenance_and_identity(self):
        changed = copy.deepcopy(self.core)
        changed.update(id='device_b', name='B', sources=['datasheet-b'], model_notes=['B limitation'])
        changed['matches']['library_ids'] = ['Test:B']
        changed['parameters'][0].update(default='2k', min=20, max=20000)
        self.assertEqual(families.functional_contract(self.core), families.functional_contract(changed))
        result = families.consolidate([(Path('a.casim'), self.core), (Path('b.casim'), changed)])
        profile = result['symbol_variants']['builtin:device_b']
        self.assertEqual(profile['parameter_defaults']['r'], '2k')
        self.assertEqual(profile['parameter_limits']['r'], {'min': 20, 'max': 20000})
        self.assertEqual(profile['sources'], ['datasheet-b'])
        self.assertEqual(profile['model_notes'], ['B limitation'])
        self.assertEqual(result['spice'], self.core['spice'])

    def test_runtime_protocols_are_not_merged_as_electrical_variants(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            for name in ('a', 'b'):
                model = copy.deepcopy(self.core)
                model['id'] = name
                model['runtime'] = {'engine': 'native', 'device': 'host_uart'}
                (directory / (name + '.casim')).write_text(json.dumps(model))
            self.assertEqual(families.candidates(directory), [])

    def test_migration_is_idempotent_and_keeps_direct_compatibility_files(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            for name in ('a', 'b'):
                model = copy.deepcopy(self.core)
                model.update(id='device_' + name, name=name)
                model['matches']['library_ids'] = ['Test:' + name]
                (directory / (name + '.casim')).write_text(json.dumps(model))
            command = [sys.executable, str(ROOT / 'tools/circuitalive/model-families.py'), '--models', str(directory),
                       '--write', '--report', str(directory / 'report.json')]
            subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
            before = {p.name: p.read_bytes() for p in directory.glob('*.casim')}
            subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
            self.assertEqual(before, {p.name: p.read_bytes() for p in directory.glob('*.casim')})
            self.assertEqual(json.loads((directory / 'a.casim').read_text())['symbol_variant'], 'builtin:device_a')
            self.assertEqual(load_model(directory / 'a.casim')['parameters'][0]['default'], '1k')

    def test_tool_loader_rejects_traversal_chains_unknown_profiles_and_symlink_escapes(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            (directory / 'core.casim').write_text(json.dumps(self.core))
            for target in ('../core.casim', '/tmp/core.casim', 'alias.casim'):
                (directory / 'alias.casim').write_text(json.dumps({'alias_of': target}))
                with self.assertRaises(ValueError):
                    load_model(directory / 'alias.casim')
            (directory / 'alias.casim').write_text(json.dumps({'alias_of': 'core.casim', 'symbol_variant': 'typo'}))
            with self.assertRaises(ValueError):
                load_model(directory / 'alias.casim')
            nested = directory / 'nested'
            nested.mkdir()
            (nested / 'core.casim').symlink_to(directory / 'core.casim')
            (nested / 'alias.casim').write_text(json.dumps({'alias_of': 'core.casim'}))
            with self.assertRaises(ValueError):
                load_model(nested / 'alias.casim')


if __name__ == '__main__':
    unittest.main()
