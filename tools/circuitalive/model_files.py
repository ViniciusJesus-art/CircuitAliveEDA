"""Data-only .casim family/profile loading for catalog maintenance tools.

The application remains responsible for validating and compiling model behavior.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import copy
import json
import re
from pathlib import Path

LIMIT = 512 * 1024
MERGED_FIELDS = {'parameter_defaults', 'parameter_limits', 'parameter_labels', 'pin_map',
                 'pin_labels', 'controls', 'segments', 'settings'}


def resolve_profile(model, identity):
    profiles = model.get('symbol_variants', {})
    child = copy.deepcopy(profiles[identity])
    if 'inherits' not in child:
        return child
    parent = profiles[child.pop('inherits')]
    if 'inherits' in parent:
        raise ValueError('Profile inheritance requires one concrete parent')
    result = copy.deepcopy(parent)
    for key, value in child.items():
        if key in MERGED_FIELDS and isinstance(value, dict):
            result.setdefault(key, {}).update(value)
        else:
            result[key] = value
    return result


def for_symbol(model, identity):
    result = copy.deepcopy(model)
    profiles = model.get('symbol_variants', {})
    if identity not in profiles:
        return result
    profile = resolve_profile(model, identity)
    for key in ('name', 'description', 'family', 'default_footprint', 'measurement_ports', 'sources', 'model_notes'):
        if key in profile:
            result[key] = profile[key]
    for pin in result['pins']:
        pin['default_pin'] = profile.get('pin_map', {}).get(pin['id'], pin.get('default_pin', ''))
        pin['label'] = profile.get('pin_labels', {}).get(pin['id'], pin['label'])
    omitted = set(profile.get('omit_unconnected_pins', []))
    result['pins'] = [pin for pin in result['pins'] if pin['id'] not in omitted]
    for parameter in result.get('parameters', []):
        parameter['default'] = profile.get('parameter_defaults', {}).get(parameter['id'], parameter['default'])
        parameter['label'] = profile.get('parameter_labels', {}).get(parameter['id'], parameter['label'])
        parameter.update(profile.get('parameter_limits', {}).get(parameter['id'], {}))
    if 'behavioral_electrical' in profile:
        result['behavioral']['electrical'] = profile['behavioral_electrical']
    return result


def load_model(path):
    path = Path(path)
    if not path.is_file() or path.stat().st_size > LIMIT:
        raise ValueError('Missing or oversized model: ' + str(path))
    model = json.loads(path.read_text(encoding='utf-8'))
    if 'alias_of' not in model:
        return model
    name = model['alias_of']
    if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_]{1,80}\.casim', name):
        raise ValueError('Model aliases must name a sibling .casim file')
    target = path.parent / name
    if target.resolve().parent != path.parent.resolve() or not target.is_file() or target.stat().st_size > LIMIT:
        raise ValueError('Invalid model alias target')
    data = json.loads(target.read_text(encoding='utf-8'))
    if 'alias_of' in data:
        raise ValueError('Nested model aliases are not supported')
    identity = model.get('symbol_variant', '')
    if identity and identity not in data.get('symbol_variants', {}):
        raise ValueError('Unknown model alias profile: ' + identity)
    return for_symbol(data, identity)
