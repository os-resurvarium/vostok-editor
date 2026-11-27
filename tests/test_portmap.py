import os
import struct
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import portmap
from make_fixtures import array, boolean, config, floats, integer, number, string, table


def chunk(kind, body):
    """One chunk of a mesh file: u32 type, u32 size, the bytes."""
    return struct.pack('<2I', kind, len(body)) + body


def as_float(node):
    return struct.unpack('<f', struct.pack('<I', node.value))[0]


class Merge(unittest.TestCase):
    def test_numbers_convert_into_the_templates_kind(self):
        """int -> float, float -> int (truncated), bool -> float; other kind changes keep the template's value."""
        report = portmap.Report()
        self.assertEqual(as_float(portmap.merge(integer('x', 3), number('x', 0), report, 'x')), 3.0)
        self.assertEqual(portmap.merge(number('x', 2.7), integer('x', 0), report, 'x').value, 2)
        self.assertEqual(as_float(portmap.merge(boolean('x', True), number('x', 0), report, 'x')), 1.0)
        kept = portmap.merge(string('x', 'text'), integer('x', 7), report, 'x')
        self.assertEqual(kept.value, 7)
        self.assertEqual(report.counts['type changed, 0.69 default kept: x'], 1)

    def test_tables_take_the_sources_values_for_shared_fields(self):
        """Template fields the source lacks keep the template's value; source-only fields are dropped and counted."""
        report = portmap.Report()
        source = table('object', integer('shared', 5), integer('old_only', 9))
        template = table('object', integer('shared', 1), integer('new_only', 2))
        merged = portmap.merge(source, template, report, 'object')
        self.assertEqual([child.name for child in merged.value], [b'shared', b'new_only'])
        self.assertEqual(merged.child('shared').value, 5)
        self.assertEqual(merged.child('new_only').value, 2)
        self.assertEqual(report.counts['0.47-only field dropped: object.old_only'], 1)

    def test_tables_keyed_by_guid_take_the_sources_entries(self):
        """A table whose keys are all guids (<...>) gets the source's entries, each shaped like the template's first."""
        source = table('probes', table('<b>', integer('value', 1)), table('<c>', integer('value', 2)))
        template = table('probes', table('<a>', integer('value', 0), integer('extra', 7)))
        merged = portmap.merge(source, template, portmap.Report(), 'probes')
        self.assertEqual([child.name for child in merged.value], [b'<b>', b'<c>'])
        self.assertEqual([child.child('value').value for child in merged.value], [1, 2])
        self.assertEqual(merged.value[1].child('extra').value, 7)

    def test_arrays_and_vectors(self):
        """Array items merge into the template's first item; a vector of another length keeps the template's."""
        source = array('list', table('', integer('a', 1)), table('', integer('a', 2)))
        template = array('list', table('', integer('a', 0), integer('b', 3)))
        merged = portmap.merge(source, template, portmap.Report(), 'list')
        self.assertEqual([(item.child('a').value, item.child('b').value) for item in merged.value], [(1, 3), (2, 3)])
        longer = portmap.merge(floats('v', 1, 2), floats('v', 0, 0, 0), portmap.Report(), 'v')
        self.assertEqual(struct.unpack('<3f', longer.value), (0, 0, 0))
        same = portmap.merge(floats('v', 1, 2, 3), floats('v', 0, 0, 0), portmap.Report(), 'v')
        self.assertEqual(struct.unpack('<3f', same.value), (1, 2, 3))


class Objects(unittest.TestCase):
    def test_typical_and_type_of(self):
        plain = table('', string('game_object_type', 'prop'), integer('a', 1))
        other = table('', string('game_object_type', 'prop'), integer('a', 2))
        extended = table('', string('game_object_type', 'prop'), integer('a', 3), string('visual_name', 'x'))
        self.assertIs(portmap.typical([extended, plain, other]), plain)
        self.assertIsNone(portmap.typical([integer('', 1)]))
        self.assertEqual(portmap.type_of(plain), 'prop')
        self.assertIsNone(portmap.type_of(table('')))
        self.assertIsNone(portmap.type_of(integer('', 1)))

    def test_reference_of(self):
        """A variant's 0.69 reference: weather -> day, a version suffix dropped."""
        self.assertEqual(portmap.reference_of('level_08/day_tdm_v2'), 'level_08/day_tdm')
        self.assertEqual(portmap.reference_of('level_03/rain_slr_vn'), 'level_03/day_slr_vn')
        self.assertEqual(portmap.reference_of('level_01/evn_tdm'), 'level_01/day_tdm')
        self.assertEqual(portmap.reference_of('level_02/day_sad'), 'level_02/day_sad')


class Meshes(unittest.TestCase):
    def test_direction_packing_round_trips(self):
        for direction in ((1, 0, 0), (0, -1, 0), (0.6, 0, 0.8), (-0.48, 0.6, -0.64)):
            for got, wanted in zip(portmap.unpack_069(portmap.pack_dir(direction)), direction, strict=True):
                self.assertAlmostEqual(got, wanted, delta=0.02)
            packed = bytes(round((component + 1) * 127.5) for component in reversed(direction)) + b'\xff'
            for got, wanted in zip(portmap.unpack_047(packed), direction, strict=True):
                self.assertAlmostEqual(got, wanted, delta=0.02)

    def test_convert_mesh(self):
        """0.47 byte directions become packed floats, bounds chunk 113 becomes 114; a 0.69 mesh stays as it is."""
        up = bytes((128, 255, 128, 255))  # z, y, x, w bytes: straight up
        vertex = struct.pack('<3f', 1, 2, 3) + up * 3 + struct.pack('<2e', 0.5, 0.25)
        old = (
            chunk(3, struct.pack('<I', 1) + vertex) + chunk(4, struct.pack('<I3H', 3, 0, 0, 0)) + chunk(113, bytes(72))
        )
        new = portmap.convert_mesh(old)
        kinds = []
        offset = 0
        while offset < len(new):
            kind, size = struct.unpack_from('<2I', new, offset)
            kinds.append(kind)
            offset += 8 + size
        self.assertEqual(kinds, [3, 4, 114])
        self.assertEqual(new[12:24], vertex[:12])  # the position stays
        for packed in (new[24:28], new[28:32], new[32:36]):
            for got, wanted in zip(portmap.unpack_069(packed), (0, 1, 0), strict=True):
                self.assertAlmostEqual(got, wanted, delta=0.02)
        self.assertEqual(portmap.convert_mesh(new), new)


class Materials(unittest.TestCase):
    def test_set_param_and_texture_names(self):
        effect = table(
            'effect',
            table('t_albedo', string('value', 'old/albedo')),
            table('texture_normal', string('value', 'rocks/normal')),
            table('t_empty', string('value', '')),
            table('tint', string('value', 'not/a/texture')),
            table('use_t_albedo', boolean('value', False)),
        )
        portmap.set_param(effect, 't_albedo', string('value', 'new/albedo'))
        portmap.set_param(effect, 'use_t_albedo', integer('value', 5))  # another kind: unchanged
        portmap.set_param(effect, 'missing', string('value', 'x'))
        self.assertEqual(effect.get('t_albedo.value').text(), 'new/albedo')
        self.assertEqual(effect.get('use_t_albedo.value').value, 0)
        material = config(table('material', table('g_stage', effect)))
        self.assertEqual(portmap.texture_names(material), {'new/albedo', 'rocks/normal'})


if __name__ == '__main__':
    unittest.main()
