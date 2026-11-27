import json
import os
import random
import shutil
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIXTURES = os.path.join(ROOT, 'tests', 'fixtures')
OVERLAY = os.path.join(FIXTURES, 'overlay')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, FIXTURES)
import binconfig as bc
import checksum
from make_fixtures import array, boolean, config, floats, integer, map_project, number, string, table
from mapbuild import checksums, collect, deliver, metadata, normalize, playmodes, texturepool, validate, write
from mapbuild.model import ERROR, WARNING, Finding, MapBuild, Progress

PROJECT = 'projects/test/map/client_project'


def quiet():
    lines = []
    return Progress(100, out=lines.append), lines


def collected(folder=OVERLAY, tag='047'):
    return collect.collect(folder, collect.overlay_paths(folder), tag, quiet()[0])


def write_overlay(folder, files):
    for path, data in files.items():
        target = os.path.join(folder, *path.split('/'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, 'wb') as out:
            out.write(data)


class Collect(unittest.TestCase):
    def test_reads_the_files_and_keeps_map_json_out_of_them(self):
        build = collected()
        self.assertEqual(
            sorted(build.files),
            [
                'models/box.model/indices',
                'models/box.model/vertices',
                PROJECT,
                'textures/test/note.txt',
            ],
        )
        info = build.maps['test/map']
        self.assertEqual((info.name, info.author, info.version), ('Fixture map', 'Vostok Editor tests', 2))
        self.assertEqual(build.findings, [])

    def test_a_map_without_map_json_gets_the_defaults(self):
        """id from the project path, name = id, version 1, the default base mode as its only mode, players unknown."""
        with tempfile.TemporaryDirectory() as folder:
            write_overlay(folder, {'projects/level_01/day_new/client_project': map_project((0, 0, 0))})
            info = collected(folder).maps['level_01/day_new']
        self.assertEqual(info, metadata.defaults('level_01/day_new'))
        self.assertEqual((info.id, info.name, info.author, info.version), ('level_01/day_new',) * 2 + ('', 1))
        self.assertEqual((info.modes, info.players), ((metadata.DEFAULT_BASE_MODE,), 0))

    def test_a_broken_map_json_is_an_error_finding(self):
        with tempfile.TemporaryDirectory() as folder:
            write_overlay(folder, {PROJECT: map_project((0, 0, 0)), 'projects/test/map/map.json': b'{"name": 3}'})
            build = collected(folder)
        self.assertEqual(build.findings, [Finding(ERROR, 'map.json: name must be a str', 'test/map')])
        self.assertEqual(build.maps['test/map'], metadata.defaults('test/map'))


class Metadata(unittest.TestCase):
    def test_every_field(self):
        fields = {
            'format': 1,
            'id': 'test/map',
            'name': 'Yard',
            'author': 'someone',
            'version': 3,
            'base_mode': 'level_01_day_tdm',
            'modes': ['level_01_day_tdm', 'level_01_day_sad'],
            'players': 16,
            'loading_text': 'Hold the yard.',
        }
        info = metadata.parse('test/map', json.dumps(fields).encode())
        self.assertEqual(info, metadata.MapInfo(**{**fields, 'modes': tuple(fields['modes'])}))

    def test_what_is_refused(self):
        """Broken JSON, unknown fields, wrong types (true is no number), a newer format, another id, a mode path."""
        refused = {
            b'{': 'not valid JSON',
            b'[]': 'one JSON object',
            b'{"colour": 1}': "unknown field 'colour'",
            b'{"version": "2"}': 'version must be a int',
            b'{"version": true}': 'version must be a int',
            b'{"modes": [1]}': 'modes must be a list of mode names',
            b'{"format": 2}': 'format 2 is newer',
            b'{"id": "test/other"}': "id 'test/other' is not the project's folder",
            b'{"version": 0}': 'version must be 1 or more',
            b'{"base_mode": "gameplay/x"}': 'base_mode must name a mode',
        }
        for data, reason in refused.items():
            with self.subTest(data=data), self.assertRaises(metadata.MetadataError) as caught:
                metadata.parse('test/map', data)
            self.assertIn(reason, str(caught.exception))


class Normalize(unittest.TestCase):
    def test_strips_an_editor_field_and_nothing_else(self):
        build = collected()
        normalize.normalize(build)
        self.assertEqual(build.files[PROJECT], map_project((1, 2, 3), (4, 0, 4), spawns=[(0, 0, 0), (30, 0, 1)]))
        self.assertNotIn(b'editor_', build.files[PROJECT])

    def test_a_project_without_editor_data_keeps_its_bytes(self):
        """Nothing to strip: the very same bytes stay (the project is not written again)."""
        build = collected()
        original = map_project((1, 2, 3))
        build.files[PROJECT] = original
        normalize.normalize(build)
        self.assertIs(build.files[PROJECT], original)

    def test_strips_the_outliners_data_and_keeps_hidden_objects(self):
        def placed(east, *editor_fields):
            return table('', string('model_name', 'models/box.model'), floats('position', east, 0, 0), *editor_fields)

        bookmark = table('3', floats('position', 1, 20, -3), number('yaw', 0.5), number('pitch', -0.25))
        edited = config(
            array(
                'render_visuals',
                placed(1, boolean('editor_hidden', True), boolean('editor_frozen', True)),
                placed(2, string('editor_group', 'fence'), string('editor_layer', 'props')),
                placed(3, string('editor_sets', 'doors\nwest')),
            ),
            table('editor_bookmarks', bookmark),
        )
        build = MapBuild(source='', tag='069', files={PROJECT: edited})
        normalize.normalize(build)
        self.assertEqual(build.files[PROJECT], config(array('render_visuals', placed(1), placed(2), placed(3))))

    def test_linked_prefab_copies_bake_as_plain_objects(self):
        def placed(east, model, *editor_fields):
            return table('', string('model_name', model), floats('position', east, 0, 0), *editor_fields)

        def linked(east, model, instance, key, *more):
            link = (
                string('editor_prefab', 'Buildings/house'),
                integer('editor_prefab_instance', instance),
                string('editor_prefab_key', key),
                integer('editor_prefab_revision', 2),
                string('editor_group', f'house {instance}'),
            )
            return placed(east, model, *link, *more)

        def collision(east, model, *editor_fields):
            return table('', string('model_name', f'resources/models/{model}.model/collision'),
                         floats('position', east, 0, 0), integer('cmask', 16), *editor_fields)

        edited = config(
            array(
                'render_visuals',
                linked(1, 'building/house', 1, '1'),
                linked(2, 'props/fence', 1, '2', string('editor_layer', 'yards')),
                linked(11, 'building/house', 2, '1'),
                linked(12, 'props/fence', 2, '2'),
                placed(21, 'building/house', string('editor_group', 'house 3')),
            ),
            array(
                'collision_objects',
                collision(1, 'building/house', string('editor_prefab', 'Buildings/house'),
                          integer('editor_prefab_instance', 1), string('editor_prefab_key', '1/collision')),
                collision(11, 'building/house', string('editor_prefab', 'Buildings/house'),
                          integer('editor_prefab_instance', 2), string('editor_prefab_key', '1/collision')),
                collision(21, 'building/house'),
            ),
        )
        build = MapBuild(source='', tag='069', files={PROJECT: edited})
        normalize.normalize(build)
        plain = config(
            array(
                'render_visuals',
                placed(1, 'building/house'),
                placed(2, 'props/fence'),
                placed(11, 'building/house'),
                placed(12, 'props/fence'),
                placed(21, 'building/house'),
            ),
            array('collision_objects', collision(1, 'building/house'), collision(11, 'building/house'),
                  collision(21, 'building/house')),
        )
        self.assertEqual(build.files[PROJECT], plain)
        self.assertNotIn(b'editor_', build.files[PROJECT])

    def test_editor_keys_only_at_the_top(self):
        project = config(table('bookmarks', integer('count', 1)), table('lights', table('bookmarks')))
        build = MapBuild(source='', tag='069', files={PROJECT: project})
        with mock.patch.object(normalize, 'EDITOR_KEYS', (b'bookmarks',)):
            normalize.normalize(build)
        self.assertEqual(build.files[PROJECT], config(table('lights', table('bookmarks'))))

    def test_other_files_are_left_alone(self):
        other = config(string('editor_note', 'kept'))
        build = MapBuild(source='', tag='069', files={'gameplay/game_modes/test.options': other})
        normalize.normalize(build)
        self.assertIs(build.files['gameplay/game_modes/test.options'], other)


def signed(name, value):
    """An int node as the game writes it: a negative number has type 0x1f and extra 255 (bc::Node::set_int)."""
    field = integer(name, value)
    if value < 0:
        field.type, field.extra = bc.KIND_INT | 0x0F, 0xFF
    return field


class Decals(unittest.TestCase):
    def placed_decal(self):
        """A decal as the editor places one (a copy of the map's first decal, editor_ fields added): the fields of a
        shipped decal in their order, integer sizes and angles of -90 degrees as the game stores them."""
        return table(
            '',
            boolean('projection_on_terrain_geometry', True),
            string('decal_material', 'decals/decal_moss_tile_01'),
            boolean('projection_on_static_geometry', True),
            string('game_object_type', 'decal'),
            signed('clip_angle', -90),
            string('full_name', 'decals/decal_moss_tile_01'),
            floats('pivot', 0, 0, 0),
            floats('rotation', -1.5707964, 0.5, 0),
            floats('scale', 1, 1, 1),
            string('tool_name', 'misc'),
            boolean('is_enabled', True),
            number('decal_width', 2.5),
            string('name', 'decal_moss_tile_01'),
            signed('alpha_angle', -90),
            integer('decal_height', 3),
            boolean('projection_on_foliage_geometry', False),
            string('lib_name', 'base:decal'),
            boolean('projection_on_particle_geometry', True),
            boolean('is_scripted', False),
            floats('position', 4, 1, -2),
            boolean('projection_on_skeleton_geometry', True),
            number('decal_far_distance', 0.5),
            string('guid_path', '<editor>-<new>-<0>'),
            integer('draw_priority', 2),
            string('editor_layer', 'decals'),
        )

    def test_a_placed_decal_bakes_with_the_games_field_types(self):
        """Normalize strips the decal's editor field only; written and read back from the archive, every other field
        keeps its name, order, type, extra byte and value (u32 angles: -90 = 4294967206, type 0x1f, extra 255)."""
        decal = self.placed_decal()
        build = MapBuild(source='', tag='069', files={PROJECT: config(array('client_objects', decal))})
        normalize.normalize(build)
        folder = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, folder, ignore_errors=True)
        archive_path = os.path.join(folder, 'resources.01.db')
        write.write_verified(archive_path, build.files, quiet()[0])
        baked = bc.load(write.read_back(archive_path)[PROJECT]).get('client_objects').value[0]
        expected = [field for field in decal.value if not field.name.startswith(b'editor_')]
        self.assertEqual([field.name for field in baked.value], [field.name for field in expected])
        for got, want in zip(baked.value, expected):
            self.assertEqual((got.type, got.extra, got.value), (want.type, want.extra, want.value), got.name)
        clip = baked.child('clip_angle')
        self.assertEqual((clip.value, clip.type, clip.extra), (4294967206, 0x1F, 0xFF))
        self.assertEqual(baked.child('decal_height').type, bc.KIND_INT)
        self.assertEqual(baked.child('decal_width').type, bc.KIND_FLOAT)


class Validate(unittest.TestCase):
    def test_the_fixture_spawns_too_close(self):
        """The fixture's teams spawn 30 m apart: one warning, no error."""
        build = collected()
        findings = validate.validate(build)
        self.assertEqual(findings, [Finding(WARNING, 'the teams spawn only 30 m apart', 'test/map')])
        self.assertEqual(validate.errors(findings), [])

    def test_spawns_far_enough_apart(self):
        """40 m and more, one team only or no spawns at all: no finding."""
        for spawns in ([(0, 0, 0), (40, 0, 1)], [(0, 0, 0), (1, 0, 0)], []):
            build = MapBuild(source='', tag='069', files={PROJECT: map_project((0, 0, 0), spawns=spawns)})
            with self.subTest(spawns=spawns):
                self.assertEqual(validate.validate(build), [])

    def test_an_empty_build_and_a_damaged_project_are_errors(self):
        empty = MapBuild(source='overlay', tag='069')
        self.assertEqual(
            [str(finding) for finding in validate.errors(validate.validate(empty))],
            ['overlay: nothing to bake (Save a map in the editor first)'],
        )
        damaged = MapBuild(source='overlay', tag='069', files={PROJECT: b'not a config'})
        self.assertEqual([finding.path for finding in validate.errors(validate.validate(damaged))], [PROJECT])

    def test_a_build_with_only_base_files_has_something_to_bake(self):
        look = MapBuild(source='', tag='069', base={PROJECT: b'not a config', 'shaders/a': b'1'})
        self.assertEqual(validate.validate(look), [])


class Checksums(unittest.TestCase):
    def test_the_value_of_checksum_py(self):
        build = collected()
        progress, lines = quiet()
        checksums.compute(build, lambda path: None, progress)
        value, count = checksum.collision_checksum(bc.load(build.files[PROJECT]), build.files.get)
        self.assertEqual(build.checksums, {'test/map': value})
        self.assertIn(f'test/map: collision checksum {value:x} ({count} collision objects)', lines)

    def test_a_map_it_cannot_compute_is_reported_not_fatal(self):
        build = MapBuild(source='', tag='047', files={PROJECT: map_project((0, 0, 0))})
        progress, lines = quiet()
        checksums.compute(build, lambda path: None, progress)
        self.assertEqual(build.checksums, {})
        self.assertTrue(any(line.startswith('test/map: collision checksum not computed') for line in lines))


class Write(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.folder, ignore_errors=True)

    def archive_bytes(self, name, files):
        path = os.path.join(self.folder, name)
        write.write_verified(path, files, quiet()[0])
        with open(path, 'rb') as written:
            return written.read()

    def test_the_same_files_give_the_same_bytes(self):
        files = collected().files
        shuffled = list(files.items())
        random.Random(1).shuffle(shuffled)
        self.assertEqual(self.archive_bytes('a.db', files), self.archive_bytes('b.db', dict(shuffled)))
        self.assertEqual(write.read_back(os.path.join(self.folder, 'a.db')), files)

    def test_the_build_overrides_its_base(self):
        build = MapBuild(source='', tag='069', files={'a': b'overlay'}, base={'a': b'look', 'b': b'look'})
        self.assertEqual(build.archive_files(), {'a': b'overlay', 'b': b'look'})
        self.assertEqual([project for project, _ in build.projects()], [])

    def test_archives_numbered_from_the_first_number(self):
        with mock.patch.object(write, 'ARCHIVE_PART_BYTES', 4):
            lines = write.write_archives(self.folder, 7, {'a': b'1', 'b': b'2222'}, quiet()[0])
        self.assertEqual(sorted(os.listdir(self.folder)), ['resources.07.db', 'resources.08.db'])
        self.assertEqual(write.read_back(os.path.join(self.folder, 'resources.08.db')), {'b': b'2222'})
        self.assertTrue(lines[0].startswith('resources.07.db: 1 files, '))

    def test_parts_stay_under_the_limit_in_path_order(self):
        files = {'d': b'4444', 'a': b'1', 'b': b'22', 'c': b'333333'}
        with mock.patch.object(write, 'ARCHIVE_PART_BYTES', 4):
            parts = write.archive_parts(files)
        self.assertEqual([list(part) for part in parts], [['a', 'b'], ['c'], ['d']])


class PlayModes(unittest.TestCase):
    def setUp(self):
        mode = table('mode', integer('mode', 2), table('match_making_params', string('map_name', 'test/map')))
        template = table('mode', integer('mode', 1), table('match_making_params', string('map_name', '')))
        entry = table('', string('config_name', 'test_map.options'))
        self.game = {
            playmodes.GAME_MAPS: config(array('game_maps', entry)),
            'gameplay/game_modes/test_map.options': config(mode),
            f'gameplay/game_modes/{metadata.DEFAULT_BASE_MODE}.options': config(template),
            'gameplay/game_modes/other_tdm.options': config(template),
        }
        self.build = MapBuild(source='', tag='069', files={PROJECT: map_project((0, 0, 0))})
        self.build.maps['test/map'] = metadata.defaults('test/map')

    def test_a_map_without_a_team_match_gets_one(self):
        files = playmodes.play_mode_files(self.build, self.game.get, quiet()[0])
        play = bc.load(files['gameplay/game_modes/vostok_play_test_map.options'])
        self.assertEqual(play.get('mode.match_making_params.map_name').text(), 'test/map')
        listed = bc.load(files[playmodes.GAME_MAPS]).child('game_maps').value
        self.assertEqual([entry.child('config_name').text() for entry in listed][-1], 'vostok_play_test_map.options')

    def test_the_base_mode_comes_from_map_json(self):
        self.build.maps['test/map'] = metadata.MapInfo(id='test/map', base_mode='other_tdm')
        game = dict(self.game)
        del game[f'gameplay/game_modes/{metadata.DEFAULT_BASE_MODE}.options']
        self.assertIn(
            'gameplay/game_modes/vostok_play_test_map.options',
            playmodes.play_mode_files(self.build, game.get, quiet()[0]),
        )
        self.build.maps['test/map'] = metadata.MapInfo(id='test/map', base_mode='missing_tdm')
        progress, lines = quiet()
        self.assertEqual(playmodes.play_mode_files(self.build, game.get, progress), {})
        self.assertEqual(lines, ['test/map: no play-test mode (the game has no base mode missing_tdm)'])

    def test_only_for_069(self):
        """0.47 maps start through the server's own modes: no play-test modes."""
        self.build.tag = '047'
        self.assertEqual(playmodes.play_mode_files(self.build, self.game.get, quiet()[0]), {})


class TexturePool(unittest.TestCase):
    def setUp(self):
        dds = bytearray(128)
        dds[0:4] = b'DDS '
        struct.pack_into('<II', dds, 12, 64, 128)  # height, width
        dds[84:88] = b'DXT1'
        self.files = {'textures/test/wall.dds': bytes(dds)}

    def pool(self, slots_name):
        """A pool config with one 64x32 BC1 slot class of 5 slots under pool_props.<slots_name>."""
        slot = table('', integer('width', 64), integer('height', 32), integer('format', 71), integer('count', 5))
        return config(table('pool_props', array(slots_name, slot)))

    def test_the_matching_class_gets_a_slot_per_texture(self):
        """A 128x64 BC1 texture always holds a 64x32 slot: that class's count goes up by one."""
        game = {texturepool.TEXTURE_POOL_CONFIG: self.pool('mandatory_slots')}
        widened = bc.load(texturepool.widen_texture_pool(self.files, game.get)[texturepool.TEXTURE_POOL_CONFIG])
        self.assertEqual(widened.get('pool_props.mandatory_slots.0.count').value, 6)

    def test_a_pool_without_mandatory_slots_stays_as_shipped(self):
        """0.47's pool keeps its classes elsewhere: no new config."""
        game = {texturepool.TEXTURE_POOL_CONFIG: self.pool('needed_max_possible_quality_slots')}
        self.assertEqual(texturepool.widen_texture_pool(self.files, game.get), {})


class Deliver(unittest.TestCase):
    def test_the_interface_defaults(self):
        """A target adds no files and takes no steps unless it says so; write and commit must be written by each."""
        target = deliver.DeliveryTarget()
        self.assertEqual((target.step_count(), target.extra_files(None, None, None)), (0, {}))
        with self.assertRaises(NotImplementedError):
            target.write(None, None)
        with self.assertRaises(NotImplementedError):
            target.commit(None)


if __name__ == '__main__':
    unittest.main()
