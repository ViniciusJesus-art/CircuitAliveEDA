#!/usr/bin/env python3
"""Find models with identical functions and pin contracts; optionally consolidate.

Only declared electrical parameters and presentation may differ. Runtime models
and pre-existing families are left intact. No equivalence is inferred from a part
number or pin count. Run without --write to review candidates before migration.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import copy
import hashlib
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PRESENTATION = {'id', 'name', 'description', 'category', 'family', 'sources',
                'model_notes', 'default_footprint', 'measurement_ports'}


def functional_contract(model):
    """Exact structural comparison, preserving device physics and terminal roles."""
    result = copy.deepcopy(model)
    for key in PRESENTATION:
        result.pop(key, None)
    for pin in result['pins']:
        pin.pop('label', None)
    result['pins'].sort(key=lambda p: p['id'])
    for parameter in result.get('parameters', []):
        for key in ('default', 'min', 'max', 'label'):
            parameter.pop(key, None)
    result['parameters'].sort(key=lambda p: p['id'])
    for key in ('library_ids', 'symbol_names', 'part_names'):
        result.get('matches', {}).pop(key, None)
    return result


def candidates(directory):
    groups = defaultdict(list)
    for path in sorted(directory.glob('*.casim')):
        model = json.loads(path.read_text(encoding='utf-8'))
        if 'alias_of' in model or 'runtime' in model or model.get('symbol_variants') or model.get('aliases'):
            continue
        signature = json.dumps(functional_contract(model), sort_keys=True)
        groups[signature].append((path, model))
    return [group for group in groups.values() if len(group) > 1]


def identity(group):
    ids = [m['id'] for _, m in group]
    logic = [re.fullmatch(r'74[a-z]+(\d.*)', name) for name in ids if name.startswith('74')]
    if logic and all(logic) and len({m[1] for m in logic}) == 1:
        return '74xx' + logic[0][1]
    for pattern, name in ((r'l78\d\d', 'l78xx'), (r'l78l\d\d', 'l78lxx'),
                           (r'l78l\d\d_so8', 'l78lxx_so8'), (r'l79\d\d', 'l79xx'),
                           (r'(ams|lm)1117_(?!adj).*', 'ldo_1117_fixed'),
                           (r'(ams|lm)1117_adj', 'ldo_1117_adjustable')):
        if all(re.fullmatch(pattern, name_id) for name_id in ids):
            return name
    # Stable descriptive fallback: identify the shared function, then distinguish
    # different pinouts/equations in that class by their structural fingerprint.
    prefix = ids[0].split('_')[0]
    digest = hashlib.sha256(json.dumps(functional_contract(group[0][1]), sort_keys=True).encode()).hexdigest()[:10]
    return prefix + '_family_' + digest


def consolidate(group):
    base = copy.deepcopy(group[0][1])
    base['id'] = identity(group)
    base['name'] = base['id'].upper() + ' — shared ' + base['category'].split('/')[-1]
    base['family'] = base['id'].upper()
    base['description'] = 'Shared functional core and pin contract. Symbol identity selects its electrical profile; see model_notes and profile sources.'
    base['aliases'] = [m['id'] for _, m in group]
    base['symbol_variants'] = {}
    for key in ('library_ids', 'symbol_names', 'part_names'):
        names = sorted({name for _, model in group for name in model.get('matches', {}).get(key, [])})
        if names:
            base['matches'][key] = names
    base['sources'] = sorted({url for _, model in group for url in model.get('sources', [])})
    for _, model in group:
        profile = {key: copy.deepcopy(model[key]) for key in sorted(PRESENTATION - {'id', 'category'}) if key in model}
        profile['default_footprint'] = model.get('default_footprint', '')
        profile['measurement_ports'] = model.get('measurement_ports', {})
        profile['pin_labels'] = {pin['id']: pin['label'] for pin in model['pins']}
        profile['parameter_defaults'] = {p['id']: p['default'] for p in model.get('parameters', [])}
        profile['parameter_labels'] = {p['id']: p['label'] for p in model.get('parameters', [])}
        profile['parameter_limits'] = {p['id']: {'min': p.get('min', -sys.float_info.max), 'max': p.get('max', sys.float_info.max)}
                                       for p in model.get('parameters', []) if p.get('type', 'number') == 'number'}
        key = 'builtin:' + model['id']
        base['symbol_variants'][key] = profile
        for symbol in model.get('matches', {}).get('library_ids', []):
            if symbol in base['symbol_variants']:
                raise ValueError('Overlapping profile associations: ' + symbol)
            base['symbol_variants'][symbol] = {'inherits': key}
        for part in model.get('matches', {}).get('part_names', []):
            alias = 'part:' + part.strip().upper()
            if alias in base['symbol_variants'] and base['symbol_variants'][alias] != {'inherits': key}:
                raise ValueError('Overlapping part-name profiles: ' + part)
            base['symbol_variants'][alias] = {'inherits': key}
    base['model_notes'] = [
        'The functional equations, physical terminal numbers and roles are identical across these profiles.',
        'Electrical values, parameter limits, provenance and model limitations are preserved from the original models in each concrete profile.',
        'This consolidation does not add electrical accuracy or imply interchangeable packages. Select the real symbol/footprint for manufacturing.'
    ]
    return base


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--models', type=Path, default=ROOT / 'simulation/models')
    parser.add_argument('--write', action='store_true')
    parser.add_argument('--report', type=Path, default=ROOT / '.circuitalive/reports/model-families.json')
    args = parser.parse_args()
    plan = []
    for group in candidates(args.models):
        core = consolidate(group)
        target = args.models / (core['id'] + '.casim')
        if target.exists() or any(target == item[0] for item in plan):
            raise ValueError('Canonical model already exists: ' + str(target))
        encoded = json.dumps(core, indent=2, ensure_ascii=False) + '\n'
        if len(encoded.encode()) > 512 * 1024:
            raise ValueError('Family exceeds model size limit: ' + str(target))
        plan.append((target, group, encoded))
    report = {'families': [{'core': target.name, 'models': [p.name for p, _ in group]} for target, group, _ in plan],
              'shared_cores': len(plan), 'variants': sum(len(group) for _, group, _ in plan),
              'duplicate_cores_removed': sum(len(group) - 1 for _, group, _ in plan)}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, indent=2) + '\n')
    if args.write:
        for target, group, encoded in plan:
            target.write_text(encoded, encoding='utf-8')
            for path, model in group:
                path.write_text(json.dumps({'alias_of': target.name, 'symbol_variant': 'builtin:' + model['id']}, indent=2) + '\n')
    print(json.dumps({k: v for k, v in report.items() if k != 'families'}))


if __name__ == '__main__':
    main()
