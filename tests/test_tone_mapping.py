"""The editor's tone_mapping.hlsl still compiles to the operations of every tone mapping shader the game ships."""

import ctypes
import os
import re
import sys
import unittest
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import game_archives
import game_folders

SOURCE = os.path.join(ROOT, 'tools', 'shaders', 'tone_mapping.hlsl')
# Variant name digits 1..4 switch these features on.
FEATURES = ('COLOR_GRADING', 'DEBUG_CURVE', 'LENS_DIRT', 'BLOOM')
# Instructions that run once per written component, so a packed vector op and its scalar split compare equal.
COMPONENTWISE = {'add', 'mul', 'mad', 'div', 'max', 'min', 'mov', 'movc', 'exp', 'log', 'sqrt', 'rsq', 'frc',
                 'round_ni', 'round_z', 'lt', 'ge', 'eq', 'ne', 'and', 'or', 'itof', 'ftoi', 'ftou', 'utof', 'ult',
                 'uge', 'ieq', 'ine', 'iadd'}


class Macro(ctypes.Structure):
    _fields_ = [('Name', ctypes.c_char_p), ('Definition', ctypes.c_char_p)]


def blob_bytes(blob):
    """The bytes of an ID3DBlob, which is released."""
    vtable = ctypes.cast(ctypes.cast(blob, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    pointer = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(vtable[3])(blob)
    size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(vtable[4])(blob)
    data = ctypes.string_at(pointer, size)
    ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vtable[2])(blob)
    return data


def compile_shader(source, defines):
    """DXBC of the source with the game's own compiler (d3dcompiler_43, which Windows still ships)."""
    macros = (Macro * (len(defines) + 1))(*[Macro(name.encode(), b'1') for name in defines], Macro(None, None))
    code, errors = ctypes.c_void_p(), ctypes.c_void_p()
    text = source.encode()
    result = ctypes.WinDLL('d3dcompiler_43').D3DCompile(text, len(text), b'tone_mapping.ps', macros, None, b'main',
                                                        b'ps_4_0', 0, 0, ctypes.byref(code), ctypes.byref(errors))
    if result != 0:
        raise RuntimeError(blob_bytes(errors).decode('ascii', 'replace') if errors else f'D3DCompile {result:#x}')
    return blob_bytes(code)


def instructions(dxbc):
    """The shader's instruction lines from the disassembler, without comments."""
    listing = ctypes.c_void_p()
    result = ctypes.WinDLL('d3dcompiler_47').D3DDisassemble(dxbc, len(dxbc), 0, None, ctypes.byref(listing))
    if result != 0:
        raise RuntimeError(f'D3DDisassemble {result:#x}')
    text = blob_bytes(listing).decode('ascii', 'replace').replace('\r', '').rstrip('\0')
    body = text[text.index('\nps_') + 1:]
    return [line.strip() for line in body.split('\n') if line.strip() and not line.lstrip().startswith('//')]


def normalize(line):
    """One instruction with registers replaced by R and its arguments sorted."""
    line = re.sub(r'\b[rvo]\d+(\.[xyzw]+)?', 'R', line)
    line = re.sub(r'\b(cb\d+\[\d+\])\.([xyzw]+)', lambda match: match[1] + '.' + ''.join(sorted(set(match[2]))), line)
    line = re.sub(r'l\(([^)]*)\)',
                  lambda match: 'l(' + ','.join(sorted(set(match[1].replace(' ', '').split(',')) - {'0.000000', '0'}))
                  + ')', line)
    operation, _, arguments = line.partition(' ')
    return operation + ' ' + ' '.join(sorted(arguments.split(', ')))


def lane(swizzle, component):
    """The component a source swizzle feeds into the destination component."""
    if len(swizzle) == 4:
        return swizzle['xyzw'.index(component)]
    return swizzle[0] if len(swizzle) == 1 else swizzle


def literal(text, component):
    """The literal l(...) holding only the lane that feeds the destination component."""
    values = text.replace(' ', '').split(',')
    return 'l(' + values['xyzw'.index(component) if len(values) == 4 else 0] + ')'


def per_component(line):
    """The normalized instruction, or one per written component for component-wise ops and texture reads."""
    base = line.split(' ', 1)[0].split('_sat')[0].split('(')[0]
    written = re.match(r'\S+ [ro]\d+\.([xyzw]+),', line)
    if not written or not (base in COMPONENTWISE or base.startswith(('sample', 'ld'))):
        return [normalize(line)]
    result = []
    for component in written[1]:
        single = re.sub(r'\b(cb\d+\[\d+\]|t\d+)\.([xyzw]+)',
                        lambda match, component=component: match[1] + '.' + lane(match[2], component), line)
        single = re.sub(r'l\(([^)]*)\)', lambda match, component=component: literal(match[1], component), single)
        result.append(normalize(single))
    return result


def operations(dxbc):
    """The shader's instructions with register allocation erased, as a set."""
    # A set: the compiler may merge two scalar ops into one vector op.
    return {normalized
            for line in instructions(dxbc) if not line.startswith('dcl_temps')
            for normalized in per_component(line)}


class ToneMappingShader(unittest.TestCase):
    def test_matches_the_games_shipped_variants(self):
        game = game_folders.steam_game()
        if not game or not os.path.exists(os.path.join(os.environ.get('SystemRoot', ''), 'System32',
                                                       'd3dcompiler_43.dll')):
            self.skipTest('Survarium 0.69 or the D3D compiler is not available')
        names = [name for name in game_archives.list_files(game, 'shaders/') if name.startswith('tone_mapping.ps/')]
        shipped = game_archives.read_newest(game, ['shaders/' + name for name in names], quiet=True)
        self.assertEqual(len(shipped), len(names))
        with open(SOURCE) as source_file:
            source = source_file.read()
        checked = {}  # each distinct shipped file once
        for name in sorted(names):
            checked.setdefault(shipped['shaders/' + name], name.split('/')[1])
        for file, variant in checked.items():
            defines = [FEATURES[index - 1] for index in range(1, 5) if variant[index] == '1']
            with self.subTest(variant=variant):
                mine = compile_shader(source, defines)
                self.assertEqual(operations(mine), operations(file[file.find(b'DXBC'):]))


if __name__ == '__main__':
    unittest.main()
