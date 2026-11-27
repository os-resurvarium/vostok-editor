import json
import math
import os
import re
import struct
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import binconfig as bc
import mapkit
from make_fixtures import array, config, floats, integer, string, table

NAN = float('nan')


def placed(model, position=(0, 0, 0)):
    return table('', string('model_name', model), floats('position', *position))


def client_object(kind, full_name='', *extra):
    return table('', string('game_object_type', kind), string('full_name', full_name), *extra)


def base_map():
    """A small base map: ground, a building, a prop and its collision, client objects of each kind, server lists."""
    return bc.load(
        config(
            string('project_name', 'level_01'),
            array(
                'render_visuals',
                placed('level/01/terrain/ground_01'),
                placed('building/house_1', (10, 0, 5)),
                placed('level/01/house_details/door', (10, 0, 5)),
                placed('props/barrel', (3, 0, 4)),
            ),
            array(
                'collision_objects',
                placed('resources/models/props/barrel.model/collision', (3, 0, 4)),
                placed('resources/models/level/01/physics_only.model/collision', (0, 0, 0)),
            ),
            array(
                'client_objects',
                client_object('environment'),
                client_object('player_spawn'),
                client_object('environment_probe', 'outdoor', integer('layer', 0)),
                client_object('environment_probe', 'indoor', integer('layer', 1)),
                client_object('primitive_geometry', 'sounds/wind'),
                client_object('primitive_geometry', 'logic/spawn_area'),
            ),
            table(
                'server_objects',
                array('logic_objects', client_object('logic')),
                array('damage_zones', client_object('zone', 'logic/radiation_1'), client_object('zone', 'logic/fire')),
                array('spawn_points', client_object('spawn')),
            ),
        )
    )


def names(root, path, key='model_name'):
    return [mapkit.text(item, key) for item in root.get(path).value]


class Helpers(unittest.TestCase):
    def test_node_helpers(self):
        node = floats('position', 1, 2, 3)
        self.assertEqual(mapkit.vec(node), [1, 2, 3])
        mapkit.set_floats(node, [4, 5, 6])
        self.assertEqual(mapkit.vec(node), [4, 5, 6])
        game_object = client_object('prop', 'a/b')
        self.assertEqual(mapkit.text(game_object, 'full_name'), 'a/b')
        self.assertEqual(mapkit.text(game_object, 'missing'), '')
        self.assertEqual(mapkit.text(integer('', 1), 'full_name'), '')

    def test_guid_format(self):
        pattern = r'<mapkit>-<[0-9a-f]{8}>-<[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}>'
        self.assertRegex(mapkit.guid(), re.compile(pattern))
        self.assertNotEqual(mapkit.guid(), mapkit.guid())

    def test_game_version_of_a_folder(self):
        """0.47 folders have 32-bit binaries only."""
        with tempfile.TemporaryDirectory() as game:
            os.makedirs(os.path.join(game, 'binaries', 'x86'))
            mapkit.GAME = game
            self.assertTrue(mapkit.is047())
            os.makedirs(os.path.join(game, 'binaries', 'x64'))
            self.assertFalse(mapkit.is047())


class Heightmap(unittest.TestCase):
    def setUp(self):
        """A 3 x 2 heightmap of 2 m cells from x 0, z 4 (north edge); one cell without ground, water in one corner."""
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        raw = os.path.join(self.folder.name, 'map.raw')
        with open(raw, 'wb') as out:
            out.write(struct.pack('<6f', 1, 2, 3, 4, NAN, 6))
        with open(raw + '.water', 'wb') as out:
            out.write(struct.pack('<6f', 1.5, NAN, NAN, NAN, 9, NAN))
        with open(raw + '.json', 'w') as out:
            json.dump({'w': 3, 'h': 2, 'cell': 2, 'x0': 0, 'x1': 6, 'z0': 0, 'z1': 4}, out)
        self.heights = mapkit.Heights(raw)

    def test_heights_by_position(self):
        """Rows run southwards from z1; outside the map and cells without ground give None."""
        self.assertEqual(self.heights.at(1, 3), 1)
        self.assertEqual(self.heights.at(5, 3), 3)
        self.assertEqual(self.heights.at(1, 1), 4)
        self.assertIsNone(self.heights.at(3, 1))
        self.assertIsNone(self.heights.at(-1, 3))
        self.assertIsNone(self.heights.at(1, 5))

    def test_footprints_and_water(self):
        """over / under: highest / lowest ground under a footprint; wet: water deeper than 0.2 m."""
        self.assertEqual(self.heights.over(3, 3, (2, 0)), 3)
        self.assertEqual(self.heights.under(3, 3, (2, 0)), 1)
        self.assertIsNone(self.heights.over(30, 30, (1, 1)))
        self.assertTrue(self.heights.wet(1, 3))  # 1.5 m water over 1 m ground
        self.assertFalse(self.heights.wet(1, 3, depth=0.6))
        self.assertTrue(self.heights.wet(3, 1))  # water without ground
        self.assertFalse(self.heights.wet(5, 3))
        self.assertFalse(self.heights.wet(99, 3))


class Expand(unittest.TestCase):
    def test_single_models(self):
        """A model at (x, z) has its y from the ground; at (x, y, z) or "y" keeps it."""
        spec = {
            'place': [
                {'model': 'm', 'at': [1, 2]},
                {'model': 'm', 'at': [1, 5, 2], 'yaw': 90, 'scale': 2},
                {'model': 'm', 'at': [1, 2], 'y': 7, 'collision': False},
            ]
        }
        self.assertEqual(
            mapkit.expand(spec),
            [('m', 1, 2, 0, 1, None, True), ('m', 1, 2, 90, 2, 5, True), ('m', 1, 2, 0, 1, 7, False)],
        )

    def test_lines(self):
        """A line places models every `spacing` metres, both ends included unless ends is false, facing along it."""
        north = mapkit.expand({'place': [{'line': 'fence', 'from': [0, 0], 'to': [0, 10], 'spacing': 5}]})
        self.assertEqual([(entry[1], entry[2], entry[3]) for entry in north], [(0, 0, 0), (0, 5, 0), (0, 10, 0)])
        east = mapkit.expand({'place': [{'line': 'fence', 'from': [0, 0], 'to': [10, 0], 'spacing': 5, 'ends': False}]})
        self.assertEqual(len(east), 2)
        self.assertEqual(east[0][3], -90)

    def test_scatter(self):
        entry = {
            'scatter': ['rock', 'bush'],
            'area': [[10, 10], [0, 0]],
            'count': 12,
            'min_spacing': 1.5,
            'seed': 4,
            'scale': [0.5, 0.8],
        }
        first = mapkit.expand({'place': [entry]})
        self.assertEqual(first, mapkit.expand({'place': [entry]}))
        self.assertNotEqual(first, mapkit.expand({'place': [{**entry, 'seed': 5}]}))
        self.assertEqual(len(first), 12)
        for index, (model, pos_x, pos_z, yaw, scale, height, collides) in enumerate(first):
            self.assertIn(model, ('rock', 'bush'))
            self.assertTrue(0 <= pos_x <= 10 and 0 <= pos_z <= 10 and 0 <= yaw <= 360 and 0.5 <= scale <= 0.8)
            self.assertIsNone(height)
            self.assertTrue(collides)
            for other in first[index + 1 :]:
                self.assertGreaterEqual(math.hypot(pos_x - other[1], pos_z - other[2]), 1.5)


class KeepBaseMap(unittest.TestCase):
    def test_structures(self):
        """ "structures": ground and buildings stay; props, their collision and the other client objects go."""
        root = base_map()
        self.assertEqual(mapkit.classify_keep(root, 'structures'), [])
        self.assertEqual(names(root, 'render_visuals'), ['level/01/terrain/ground_01', 'building/house_1'])
        self.assertEqual(names(root, 'collision_objects'), ['resources/models/level/01/physics_only.model/collision'])
        self.assertEqual(
            names(root, 'client_objects', 'full_name'), ['', 'outdoor', 'sounds/wind']
        )  # environment, outdoor probe, sound
        self.assertEqual(len(root.get('server_objects.logic_objects').value), 1)
        self.assertEqual(names(root, 'server_objects.damage_zones', 'full_name'), ['logic/radiation_1'])
        self.assertEqual(root.get('server_objects.spawn_points').value, [])

    def test_terrain_lists_the_removed_buildings(self):
        """ "terrain": only the ground stays; the removed buildings are returned with their positions."""
        root = base_map()
        self.assertEqual(mapkit.classify_keep(root, 'terrain'), [('building/house_1', [10, 0, 5])])
        self.assertEqual(names(root, 'render_visuals'), ['level/01/terrain/ground_01'])

    def test_all_keeps_everything(self):
        root = base_map()
        self.assertEqual(mapkit.classify_keep(root, 'all'), [])
        self.assertEqual(len(root.get('render_visuals').value), 4)


class Bounds(unittest.TestCase):
    def test_bounds_from_the_overlay(self):
        """A model's LOD0 mesh bounds come from its converted_model; a model without one gets a default box."""
        with tempfile.TemporaryDirectory() as overlay:
            mapkit.OVERLAY = overlay
            mapkit._BOUNDS.clear()
            settings = config(table('lod_hierrarchy', table('LOD0', array('surfaces', string('', 'body')))))
            vertices = struct.pack('<3f16x', -1, 0, 2) + struct.pack('<3f16x', 3, 4, 5)
            mesh = struct.pack('<3I', 3, 4 + len(vertices), 2) + vertices
            mapkit.write('models/test/crate.model/settings', settings)
            mapkit.write('models/test/crate.model/render/body/converted_model', mesh)
            self.assertEqual(mapkit.bounds('test/crate'), ([-1, 0, 2], [3, 4, 5]))
            mapkit.write('models/test/empty.model/settings', config(table('material_settings')))
            self.assertEqual(mapkit.bounds('test/empty'), ([-0.5, 0, -0.5], [0.5, 1, 0.5]))


if __name__ == '__main__':
    unittest.main()
