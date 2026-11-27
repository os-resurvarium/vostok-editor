import os
import struct
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import binconfig as bc
from make_fixtures import array, boolean, floats, integer, number, string, table


def sample_bytes():
    with open(os.path.join(ROOT, 'tests', 'fixtures', 'sample.binconfig'), 'rb') as sample:
        return sample.read()


class ReadWrite(unittest.TestCase):
    def test_every_kind_reads(self):
        root = bc.load(sample_bytes())
        self.assertEqual(root.get('flag').value, 1)
        self.assertEqual(root.get('count').value, 42)
        self.assertEqual(struct.unpack('<i', struct.pack('<I', root.get('negative').value))[0], -7)
        self.assertEqual(root.get('title').text(), 'Zone \u2116 5')
        self.assertEqual(root.get('empty').text(), '')
        self.assertEqual(struct.unpack('<3f', root.get('position').value), (1.0, 2.0, 3.0))
        self.assertEqual(root.get('nested.inner.count').value, 3)
        self.assertEqual(root.get('items.1.name').text(), 'second')
        self.assertEqual([item.value for item in root.get('numbers').value], [1, 2, 3])
        self.assertIsNone(root.get('nested.missing'))
        self.assertIsNone(root.child('count').text())  # not a string

    def test_reading_and_writing_changes_nothing(self):
        data = sample_bytes()
        self.assertEqual(bc.dump(bc.load(data)), data)

    def test_tables_are_sorted_by_name_hash(self):
        """Keys added in any order are written sorted by their hash, as the game looks them up."""
        root = bc.load(bc.dump(table('', integer('zeta', 1), integer('alpha', 2), integer('mid', 3))))
        hashes = [child.hash for child in root.value]
        self.assertEqual(hashes, sorted(hashes))
        self.assertEqual(hashes, [bc.name_hash(child.name) for child in root.value])

    def test_name_hash_is_crc16(self):
        """CRC-16/ARC of the name in the high 16 bits."""
        self.assertEqual(bc.name_hash('a'), 0xE8C10000)
        self.assertEqual(bc.name_hash(b'a'), 0xE8C10000)
        self.assertEqual(bc.name_hash(''), 0)

    def test_not_a_binary_config(self):
        with self.assertRaises(AssertionError):
            bc.load(bytes(32))


class Helpers(unittest.TestCase):
    def test_text_numbers_copy_and_walk(self):
        root = table('', string('name', 'old'), integer('speed', 3), array('list', integer('', 1)))
        root.child('name').set_text('new name')
        self.assertEqual(root.child('name').text(), 'new name')
        self.assertEqual(root.child('name').count, len('new name') + 1)
        root.child('speed').set_float(2.5)
        self.assertEqual(root.child('speed').kind(), bc.KIND_FLOAT)
        self.assertEqual(struct.unpack('<f', struct.pack('<I', root.child('speed').value))[0], 2.5)
        duplicate = root.copy()
        duplicate.get('list').value.append(integer('', 2))
        self.assertEqual(len(root.get('list').value), 1)
        self.assertEqual(len(list(root.walk())), 5)
        self.assertEqual([path for path, *_ in bc.flatten(root)], ['.name', '.speed', '.list.0'])

    def test_environment_values_reach_every_key_frame(self):
        """Writing an environment copies its top-level values into each key frame, textures also into the effect."""
        frame = table('', table('properties', number('fog_density', 0.1)))
        environment = table(
            '',
            string('game_object_type', 'environment'),
            number('fog_density', 0.75),
            string('sky_clouds_texture', 'sky/clouds_02'),
            floats('sun_tint', 1, 0.5, 0.25),
            boolean('use_rain', True),
            table('effect', array('key_frames', frame, frame.copy())),
        )
        root = bc.load(bc.dump(table('', array('client_objects', environment))))
        written = root.get('client_objects.0')
        for index in range(2):
            properties = written.get(f'effect.key_frames.{index}.properties')
            self.assertAlmostEqual(
                struct.unpack('<f', struct.pack('<I', properties.child('fog_density').value))[0], 0.75
            )
            self.assertEqual(properties.child('sky_clouds_texture').text(), 'sky/clouds_02')
            self.assertEqual(properties.child('use_rain').value, 1)
        self.assertEqual(written.get('effect.sky_clouds_texture').text(), 'sky/clouds_02')
        self.assertIsNone(written.get('effect.fog_density'))


if __name__ == '__main__':
    unittest.main()
