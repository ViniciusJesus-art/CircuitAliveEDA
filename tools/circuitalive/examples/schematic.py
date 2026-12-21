"""Deterministic embedded KiCad schematics for the bundled CircuitAlive examples.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import json
from pathlib import Path
import re
import uuid

def quote(value):
    # KiCad strings contain UTF-8, rather than JSON's optional \uXXXX escapes.
    return json.dumps(value, ensure_ascii=False)


def children(text):
    depth = 0
    quoted = escaped = False
    start = 0
    # The outer form is omitted; quoted parentheses never affect nesting.
    body = re.sub(r'^\([^()\s]+', '', text[:-1], count=1)
    for i, char in enumerate(body):
        if quoted:
            if escaped: escaped = False
            elif char == '\\': escaped = True
            elif char == '"': quoted = False
        elif char == '"': quoted = True
        elif char == '(':
            if not depth: start = i
            depth += 1
        elif char == ')':
            depth -= 1
            if not depth: yield body[start:i+1]


class Schematic:
    def __init__(self, root, directory, name):
        self.root, self.directory, self.name = root, directory, name
        self.directory.mkdir(parents=True, exist_ok=True)
        self.counter = 0
        self.sheet = self.uid()
        self.libraries, self.parts = {}, []

    def uid(self):
        self.counter += 1
        return str(uuid.uuid5(uuid.NAMESPACE_URL, f'CircuitAliveEDA/Exemple/{self.name}/{self.counter}'))

    def library(self, identity):
        if identity in self.libraries: return self.libraries[identity]
        nickname, name = identity.split(':')
        paths = [self.root / '.circuitalive/libraries/usr/share/kicad/symbols', Path('/usr/share/kicad/symbols')]
        file = next(path / (nickname+'.kicad_sym') for path in paths if (path/(nickname+'.kicad_sym')).is_file())
        entry = next(entry for entry in children(file.read_text(encoding='utf-8')) if entry.startswith('(symbol '+json.dumps(name)+'\n')
                     or entry.startswith('(symbol '+json.dumps(name)+' '))
        pieces = list(children(entry))
        parent = next((re.match(r'\(extends "([^"]+)"', p)[1] for p in pieces if p.startswith('(extends ')), None)
        if parent:
            own = {re.match(r'\(property "([^"]+)"', p)[1] for p in pieces if p.startswith('(property ')}
            inherited = []
            for piece in children(self.library(nickname+':'+parent)):
                prop = re.match(r'\(property "([^"]+)"', piece)
                if prop and prop[1] in own: continue
                inherited.append(piece.replace('"'+parent+'_', '"'+name+'_'))
            pieces = inherited + [p for p in pieces if p.startswith('(property ')]
        result = '(symbol '+json.dumps(identity)+'\n'+'\n'.join(p for p in pieces if not p.startswith('(embedded_fonts'))+')'
        self.libraries[identity] = result
        return result

    def model_symbol(self, model_id):
        model = json.loads((self.root / 'simulation/models' / (model_id+'.casim')).read_text(encoding='utf-8'))
        identity = model['matches']['library_ids'][0]
        name = identity.split(':')[1]
        count = len(model['pins'])
        pins = []
        for index, pin in enumerate(model['pins']):
            pins.append(f'(pin passive line (at -12.7 {-index*2.54} 0) (length 5.08)'
                        f' (name {json.dumps(pin["label"])} (effects (font (size 1 1))))'
                        f' (number {json.dumps(pin["default_pin"])} (effects (font (size 1 1)))))')
        self.libraries[identity] = f'(symbol "{identity}" (pin_names (offset 1)) (in_bom yes) (on_board yes)'
        self.libraries[identity] += f'(property "Reference" "U" (at 0 5.08 0) (effects (font (size 1 1))))'
        self.libraries[identity] += f'(symbol "{name}_0_1" (rectangle (start -7.62 2.54) (end 12.7 {-count*2.54}) (stroke (width .254) (type default)) (fill (type background))))'
        self.libraries[identity] += f'(symbol "{name}_1_1"'+''.join(pins)+'))'
        return identity

    def wire(self, a, b):
        self.parts.append(f'(wire (pts (xy {a[0]} {a[1]}) (xy {b[0]} {b[1]})) (stroke (width 0) (type default)) (uuid "{self.uid()}"))')

    def label(self, value, point):
        self.parts.append(f'(label {quote(value)} (at {point[0]} {point[1]} 0) (effects (font (size 1 1)) (justify left bottom)) (uuid "{self.uid()}"))')

    def text(self, value, x=25, y=20):
        self.parts.append(f'(text {quote(value)} (at {x} {y} 0) (effects (font (size 1.27 1.27)) (justify left bottom)) (uuid "{self.uid()}"))')

    def symbol(self, identity, ref, value, x, y, nets, fields=None, simulation_only=False):
        lib = self.libraries.get(identity) or self.library(identity)
        pins, positions, rails = [], [], {}
        for section in children(lib):
            match = re.match(r'\(symbol "[^\"]+_(\d+)_(\d+)"', section)
            if not match or int(match[1]) not in (0, 1) or int(match[2]) not in (0, 1): continue
            for pin in children(section):
                if not pin.startswith('(pin '): continue
                number = re.search(r'\(number "([^"]+)"', pin)[1]
                pins.append(number)
                at = re.search(r'\(at ([\d.-]+) ([\d.-]+) ([\d.-]+)', pin)
                point = (round(x+float(at[1]), 4), round(y-float(at[2]), 4))
                positions.append(point)
                if number not in nets: continue
                dx, dy = {0:(-5.08,0), 180:(5.08,0), 90:(0,5.08), 270:(0,-5.08)}[float(at[3])]
                end = (round(point[0]+dx,4), round(point[1]+dy,4))
                self.wire(point, end)
                if float(at[3]) in (90,270):rails.setdefault((nets[number],end[1]),set()).add(end)
                else:self.label(nets[number], end)
        for (net,_),ends in rails.items():
            ends=sorted(ends)
            for first,second in zip(ends,ends[1:]):self.wire(first,second)
            self.label(net,ends[0])
        def prop(key, text, px, py, hide=False):
            return f'(property {quote(key)} {quote(text)} (at {px} {py} 0) (effects (font (size 1.27 1.27))'+(' (hide yes)' if hide else '')+'))'
        if len(pins)>16:
            top=min(point[1] for point in positions)
            props=prop('Reference',ref,x+30,top-11)+prop('Value',value,x+30,top-6)
        elif identity.startswith(('CircuitAlive_Modules:','CircuitAlive_Host:')):
            props=prop('Reference',ref,x+2.54,y-10)+prop('Value',value,x+2.54,y-5)
        else:props=prop('Reference',ref,x+3,y-5)+prop('Value',value,x+3,y+5)
        for key,text in (fields or {}).items(): props += prop(key,text,x,y,True)
        flags = 'no' if simulation_only else 'yes'
        pin_ids = ''.join(f'(pin "{n}" (uuid "{self.uid()}"))' for n in pins)
        self.parts.append(f'(symbol (lib_id {json.dumps(identity)}) (at {x} {y} 0) (unit 1) (in_bom {flags}) (on_board {flags}) (in_pos_files {flags})'
                          f' (dnp no) (uuid "{self.uid()}") {props} {pin_ids}'
                          f' (instances (project "{self.name}" (path "/{self.sheet}" (reference "{ref}") (unit 1)))))')

    def probe(self, name, net, x, y):
        identity = 'CircuitAlive_Instruments:Probe_voltage'
        source = (self.root/'demos/simulation/New-Feature/01_basico/medicoes/measurement_probes.kicad_sch').read_text(encoding='utf-8')
        libraries = next(p for p in children(source) if p.startswith('(lib_symbols'))
        self.libraries[identity] = next(p for p in children(libraries) if p.startswith('(symbol "'+identity+'"'))
        self.symbol(identity, '#P'+str(self.counter), name, x, y, {'1':net}, {'CA.Probe':'voltage'}, True)

    def save(self):
        libraries = '\n'.join(self.libraries.values())
        text = f'(kicad_sch (version 20260306) (generator "eeschema") (uuid "{self.sheet}") (paper "A3") (lib_symbols {libraries})'
        text += '\n'.join(self.parts)+'\n(embedded_fonts no))\n'
        (self.directory/(self.name+'.kicad_sch')).write_text(text, encoding='utf-8')
        (self.directory/(self.name+'.kicad_pro')).write_text('{}\n')
