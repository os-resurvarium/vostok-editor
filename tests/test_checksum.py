# ClientConfirmed needs VOSTOK_GAME047 set to a 0.47b2 game folder (holding resources.NN.db), else it is skipped.

import os
import struct
import sys
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME = os.environ.get('VOSTOK_GAME047', '')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import binconfig
import checksum
import resindex
from make_fixtures import array, boolean, config, floats, integer, string, table

# Map -> (checksum, number of hashed objects) as the client computed them.
CLIENT_CONFIRMED = {
    'level_01/day_tdm': (0xC572C924, 1118),
    'level_04/evn_ah_v1': (0x345D7436, 1160),  # artefact containers own two geometries: not in the static world
    'level_01/day_ctp': (0x9E9B6BC1, 1203),  # capture zones' geometry comes last
    'level_01/day_br': (0x546940C0, 1265),  # no temporary objects; geometry ordered by owner type
}
MESH_VERTICES = struct.pack('<2I9f', 25, 36, 0, 0, 0, 1, 0, 0, 0, 0, 1)
MESH_INDICES = struct.pack('<2I3I', 26, 12, 0, 1, 2)


def primitives(*placed):
    """An exported_primitives config: one primitive per (type, position)."""
    entries = [table('', integer('type', kind), floats('position', *position)) for kind, position in placed]
    return config(array('primitives', *entries))


def collision_object(model, position=(0, 0, 0), rotation=(0, 0, 0)):
    return table(
        '',
        string('model_name', model),
        floats('position', *position),
        floats('rotation', *rotation),
        floats('scale', 1, 1, 1),
    )


def geometry(name, enabled=True, *extra):
    """A collision_geometry client object with one box mesh at its origin."""
    mesh = table('', integer('type', 1), floats('position', 0, 0, 0))
    return table(
        '',
        string('game_object_type', 'collision_geometry'),
        string('full_name', name),
        boolean('is_enabled', enabled),
        floats('position', 1, 2, 3),
        floats('rotation', 0, 0, 0),
        array('meshes', mesh),
        *extra,
    )


def owner(kind, *references, removed=False):
    entries = [table('', string('resolved_path', name), boolean('__removed', removed)) for name in references]
    return table('', string('game_object_type', kind), array('collision_geometries', *entries))


FILES = {
    'models/mesh.model/vertices': MESH_VERTICES,
    'models/mesh.model/indices': MESH_INDICES,
    'models/box.model/exported_primitives': primitives((1, (0, 0, 0))),
    'models/two.model/exported_primitives': primitives((1, (0, 0, 0)), (0, (0, 1, 0))),
    'models/moved.model/exported_primitives': primitives((2, (0, 1, 0))),
}


def project(*parts):
    return binconfig.load(config(*parts))


class Placement(unittest.TestCase):
    def test_identity_placement(self):
        """No rotation: the identity matrix with z mirrored, the position with -z."""
        expected = struct.pack('<16f', 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, -3, 0)
        self.assertEqual(checksum.transform((1, 2, 3), (0, 0, 0)), expected)

    def test_scale_is_normalized_away(self):
        """The client hashes the rotation only: a scaled object's matrix is the unscaled one (to float rounding)."""
        rotation = (0.3, -1.1, 2.0)
        scaled = struct.unpack('<16f', checksum.transform((5, 6, 7), rotation, (2, 3, 4)))
        unscaled = struct.unpack('<16f', checksum.transform((5, 6, 7), rotation))
        for got, wanted in zip(scaled, unscaled, strict=True):
            self.assertAlmostEqual(got, wanted, places=6)
        self.assertNotEqual(checksum.transform((5, 6, 7), rotation), checksum.transform((5, 6, 7), (0, 0, 0)))


class Shapes(unittest.TestCase):
    def test_model_shapes(self):
        """A primitive at the origin stands alone; several or a moved one add the scaling once more; a mesh adds its
        data and the mirrored scaling; a scale suffix sets the scaling."""
        unit = struct.pack('<4f', 1, 1, 1, 0)
        box = struct.pack('<i', checksum.SHAPE_BOX)
        cache = {}
        self.assertEqual(checksum.model_shape('models/box.model', FILES.get, cache), box + unit)
        self.assertEqual(
            checksum.model_shape('models/two.model', FILES.get, cache),
            box + unit + struct.pack('<i', checksum.SHAPE_SPHERE) + unit + unit,
        )
        moved = checksum.model_shape('models/moved.model', FILES.get, cache)
        self.assertEqual(moved, struct.pack('<i', checksum.SHAPE_CYLINDER) + unit + unit)
        mesh = checksum.model_shape('resources/models/mesh.model', FILES.get, cache)
        self.assertEqual(mesh, MESH_VERTICES[8:] + MESH_INDICES[8:] + struct.pack('<4f', 1, 1, -1, 0))
        scaled = checksum.model_shape('models/box.model#[2][3][4]', FILES.get, cache)
        self.assertEqual(scaled, box + struct.pack('<4f', 2, 3, 4, 0))
        with self.assertRaises(ValueError):
            checksum.model_shape('models/none.model', FILES.get, cache)


class Checksum(unittest.TestCase):
    def test_static_objects_in_file_order(self):
        """Each static object adds its shape, then its placement, to one CRC-32; the order matters."""
        first = collision_object('models/box.model', (1, 0, 0))
        second = collision_object('models/mesh.model', (0, 0, 5), (0, 1.0, 0))
        value, count = checksum.collision_checksum(project(array('collision_objects', first, second)), FILES.get)
        expected = 0
        for model, position, rotation in (
            ('models/box.model', (1, 0, 0), (0, 0, 0)),
            ('models/mesh.model', (0, 0, 5), (0, 1.0, 0)),
        ):
            shape = checksum.model_shape(model, FILES.get, {})
            expected = zlib.crc32(checksum.transform(position, rotation), zlib.crc32(shape, expected))
        self.assertEqual((value, count), (expected & 0xFFFFFFFF, 2))
        swapped = checksum.collision_checksum(project(array('collision_objects', second, first)), FILES.get)
        self.assertNotEqual(swapped[0], value)

    def test_collision_geometry_by_owner(self):
        """Geometries count after the static objects, once, in their owners' order; subobjects and owners of the
        skipped server groups do not add to the checksum."""
        static = array('collision_objects', collision_object('models/box.model'))
        alone, _ = checksum.collision_checksum(project(static), FILES.get)
        client_objects = array(
            'client_objects',
            geometry('geo/zone'),
            geometry('geo/part', True, string('__type', 'subobject')),
            geometry('geo/off', False),
            owner('damage_zone', 'geo/zone', 'geo/zone'),
        )
        value, count = checksum.collision_checksum(project(static, client_objects), FILES.get)
        self.assertEqual(count, 2)
        self.assertEqual(value, checksum.hash_geometry(geometry('geo/zone'), alone) & 0xFFFFFFFF)
        # A container in a skipped server group claims its geometry without hashing it.
        claimed = array('client_objects', geometry('geo/container'))
        skipped = table('server_objects', array('victory_items_containers', owner('container', 'geo/container')))
        self.assertEqual(checksum.collision_checksum(project(static, claimed, skipped), FILES.get), (alone, 1))

    def test_geometry_without_owner_is_refused(self):
        """A geometry nothing claims (or only a removed reference) has no known place in the client's order."""
        client_objects = array('client_objects', geometry('geo/lost'), owner('damage_zone', 'geo/lost', removed=True))
        with self.assertRaises(ValueError):
            checksum.collision_checksum(project(client_objects), FILES.get)


@unittest.skipUnless(os.path.isdir(GAME), 'set VOSTOK_GAME047 to a 0.47b2 game folder')
class ClientConfirmed(unittest.TestCase):
    def test_maps(self):
        index = resindex.Index(GAME, '047')
        for project_name, expected in CLIENT_CONFIRMED.items():
            with self.subTest(project_name):
                root = binconfig.load(index.read(f'projects/{project_name}/client_project'))
                self.assertEqual(checksum.collision_checksum(root, index.read), expected)


if __name__ == '__main__':
    unittest.main()
