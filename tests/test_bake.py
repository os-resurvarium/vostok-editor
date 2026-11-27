import contextlib
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import binconfig as bc
import checksum
import resindex
from make_fixtures import box_collision, fake_game_files, map_project, write_fake_game
from mapbuild import collect, exepatch, pipeline, testcopy, texturepool, write

try:
    import build
except OSError:  # no D3D compilers on this machine: the build.py tests are skipped
    build = None

BAKE = os.path.join(ROOT, 'tools', 'bake.py')
EXE = os.path.join('binaries', 'x86', 'survarium.exe')
FIXTURE_OVERLAY = os.path.join(ROOT, 'tests', 'fixtures', 'overlay')
# The stub look's files: a shader, and its own copy of the overlay's map (the overlay's must win).
LOOK_FILES = {'shaders/tone_mapping.ps/00000': b'look shader', 'projects/test/map/client_project': b'the look copy'}


def write_file(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as out:
        out.write(data)


def run_quietly(function, *arguments):
    printed = io.StringIO()
    with contextlib.redirect_stdout(printed):
        function(*arguments)
    return printed.getvalue().splitlines()


class FakeGame(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.folder, ignore_errors=True)
        write_fake_game(self.folder)
        files = fake_game_files()
        self.game = os.path.join(self.folder, 'Survarium', 'game')
        self.exe_bytes = files['Survarium/game/' + EXE.replace(os.sep, '/')]
        self.game_files = box_collision()
        self.overlay = os.path.join(self.folder, 'overlay')
        prefix = 'overlay/'
        self.overlay_files = {path[len(prefix) :]: data for path, data in files.items() if path.startswith(prefix)}
        self.copy = os.path.join(self.folder, 'test_copy')
        self.addCleanup(setattr, resindex, 'CACHE', resindex.CACHE)  # the in-process runs point it at the cache


class Bake(FakeGame):
    def run_bake(self, *extra):
        command = [sys.executable, '-I', BAKE, '--game', self.game, '--overlay', self.overlay, '--install', self.copy]
        return subprocess.run([*command, *extra], check=False, capture_output=True, text=True)

    def test_builds_the_test_copy(self):
        for skipped in ('apatch.exe', 'survarium_service.exe', os.path.join('BattlEye', 'BEClient_x86.dll')):
            write_file(os.path.join(self.game, 'binaries', 'x86', skipped), b'not for the copy')
        result = self.run_bake()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        copy_game = os.path.join(self.copy, 'game')
        self.assertTrue(os.path.exists(os.path.join(self.copy, testcopy.MARKER)))
        self.assertTrue(os.path.exists(os.path.join(copy_game, 'resources.00.db')))
        self.assertTrue(os.path.exists(os.path.join(copy_game, 'configs', 'system.cfg')))
        for skipped in ('survarium_updater.exe', 'apatch.exe', 'survarium_service.exe', 'BattlEye'):
            self.assertFalse(os.path.exists(os.path.join(copy_game, 'binaries', 'x86', skipped)), skipped)
        with open(os.path.join(copy_game, EXE), 'rb') as patched:
            self.assertEqual(patched.read()[64:67], exepatch.RETURN_ZERO_OLD_CLIENT)
        with open(os.path.join(self.game, EXE), 'rb') as original:
            self.assertEqual(original.read(), self.exe_bytes)
        self.assertEqual(write.read_back(os.path.join(copy_game, 'resources.01.db')), self.overlay_files)
        root = bc.load(self.overlay_files['projects/test/map/client_project'])
        value, count = checksum.collision_checksum(root, self.game_files.get)
        self.assertIn(f'test/map: collision checksum {value:x} ({count} collision objects)', result.stdout)
        with open(os.path.join(self.copy, 'bake', 'checksums_047.json')) as table_file:
            self.assertEqual(json.load(table_file), {'test_map': f'{value:x}'})

    def test_archives_only_into_a_folder(self):
        folder = os.path.join(self.folder, 'archives')
        command = [sys.executable, '-I', BAKE, '--game', self.game, '--overlay', self.overlay, '--archives', folder,
                   '--cache', os.path.join(self.folder, 'cache')]
        result = subprocess.run(command, check=False, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(os.listdir(folder), ['resources.01.db'])
        self.assertEqual(write.read_back(os.path.join(folder, 'resources.01.db')), self.overlay_files)
        self.assertFalse(os.path.exists(self.copy))

    def test_a_second_bake_replaces_the_first(self):
        self.assertEqual(self.run_bake().returncode, 0)
        os.remove(os.path.join(self.overlay, 'textures', 'test', 'note.txt'))
        self.assertEqual(self.run_bake().returncode, 0)
        copy_game = os.path.join(self.copy, 'game')
        archives = sorted(name for name in os.listdir(copy_game) if testcopy.ARCHIVE_NAME.fullmatch(name))
        self.assertEqual(archives, ['resources.00.db', 'resources.01.db'])
        self.assertEqual(
            list(write.read_back(os.path.join(copy_game, 'resources.01.db'))), ['projects/test/map/client_project']
        )

    def test_refuses_unsafe_folders(self):
        write_file(os.path.join(self.copy, 'my_file.txt'), b'keep me')
        result = self.run_bake()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('not marked as a test copy', result.stderr)
        self.copy = os.path.join(self.folder, 'Survarium', 'copy')
        self.assertIn('folder of its own', self.run_bake().stderr)
        self.copy = os.path.join(self.folder, 'new_copy')
        os.makedirs(os.path.join(self.folder, 'empty_overlay'))
        self.overlay = os.path.join(self.folder, 'empty_overlay')
        self.assertIn('nothing to bake', self.run_bake().stderr)
        self.game = self.folder
        self.assertIn('not a game folder', self.run_bake().stderr)
        self.assertFalse(os.path.exists(self.copy))

    def test_another_build_of_the_game_is_refused(self):
        write_file(os.path.join(self.game, EXE), b'MZ' + bytes(100))
        result = self.run_bake()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('signature check was not found', result.stderr)
        self.assertFalse(os.path.exists(self.copy))

    def test_map_json_and_editor_data_never_reach_the_game(self):
        self.overlay = FIXTURE_OVERLAY
        result = self.run_bake()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('warning: test/map: the teams spawn only 30 m apart', result.stdout)
        baked = write.read_back(os.path.join(self.copy, 'game', 'resources.01.db'))
        self.assertNotIn('projects/test/map/map.json', baked)
        stripped = map_project((1, 2, 3), (4, 0, 4), spawns=[(0, 0, 0), (30, 0, 1)])
        self.assertEqual(baked['projects/test/map/client_project'], stripped)

    def test_a_validation_error_writes_nothing(self):
        write_file(os.path.join(self.overlay, 'projects', 'test', 'map', 'map.json'), b'{"players": -1}')
        write_file(os.path.join(self.overlay, 'projects', 'test', 'other', 'client_project'), b'damaged')
        result = self.run_bake()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('test/map: map.json: version must be 1 or more, players 0 or more', result.stderr)
        self.assertIn('projects/test/other/client_project: the map project is not a binary config', result.stderr)
        self.assertFalse(os.path.exists(self.copy))


class QuickBake(FakeGame):
    def test_a_quick_bake_keeps_the_program_files(self):
        first = testcopy.TestCopyTarget(self.game, self.copy, self.folder)
        run_quietly(pipeline.run, self.overlay, self.game, first, self.folder)
        kept = os.path.join(self.copy, 'game', 'configs', 'system.cfg')
        write_file(kept, b'changed in the copy')
        os.remove(os.path.join(self.overlay, 'textures', 'test', 'note.txt'))
        target = testcopy.TestCopyTarget(self.game, self.copy, self.folder, quick=True)
        lines = run_quietly(pipeline.run, self.overlay, self.game, target, self.folder)
        self.assertTrue(target.keep_program)
        self.assertFalse(any("copying the game's program files" in line for line in lines))
        with open(kept, 'rb') as kept_file:
            self.assertEqual(kept_file.read(), b'changed in the copy')
        baked = write.read_back(os.path.join(self.copy, 'game', 'resources.01.db'))
        self.assertEqual(list(baked), ['projects/test/map/client_project'])


class StubLook:
    def __init__(self, options, shipped, env_projects):
        """Takes what build.py's Look takes."""

    def step_count(self):
        return 1

    def files(self, progress):
        progress.step('building the look')
        return dict(LOOK_FILES)


@unittest.skipUnless(build, 'build.py needs the D3D compilers (d3dcompiler_43 / _47) to load')
class BuildPath(FakeGame):
    def run_build(self, *arguments):
        command = ['build.py', '--game', self.game, '--cache', os.path.join(self.folder, 'cache'), *arguments]
        with mock.patch.object(build, 'Look', StubLook), mock.patch.object(sys, 'argv', command):
            return run_quietly(build.main)

    def test_map_json_and_editor_data_never_reach_the_game(self):
        lines = self.run_build('--overlay', FIXTURE_OVERLAY, '--install', self.copy)
        self.assertIn('warning: test/map: the teams spawn only 30 m apart', lines)
        baked = write.read_back(os.path.join(self.copy, 'game', 'resources.01.db'))
        self.assertNotIn('projects/test/map/map.json', baked)
        stripped = map_project((1, 2, 3), (4, 0, 4), spawns=[(0, 0, 0), (30, 0, 1)])
        self.assertEqual(baked['projects/test/map/client_project'], stripped)
        self.assertEqual(baked['shaders/tone_mapping.ps/00000'], b'look shader')
        self.assertTrue(os.path.exists(os.path.join(self.copy, testcopy.MARKER)))
        self.assertTrue(os.path.exists(os.path.join(self.copy, 'play_047look.bat')))
        with open(os.path.join(self.copy, 'game', EXE), 'rb') as patched:
            self.assertEqual(patched.read()[64:67], exepatch.RETURN_ZERO_OLD_CLIENT)
        self.assertEqual(lines[-1], f'{self.copy}: start with play_047look.bat')

    def test_the_look_alone_into_a_folder(self):
        out = os.path.join(self.folder, 'out')
        self.run_build('--no-install', '--out', out)
        self.assertEqual(sorted(os.listdir(out)), ['resources.01.db'])
        self.assertEqual(write.read_back(os.path.join(out, 'resources.01.db')), LOOK_FILES)
        self.assertFalse(os.path.exists(self.copy))

    def test_refuses_a_folder_of_other_files(self):
        write_file(os.path.join(self.copy, 'my_file.txt'), b'keep me')
        with self.assertRaises(SystemExit) as stopped:
            self.run_build('--overlay', self.overlay, '--install', self.copy)
        self.assertIn('not marked as a test copy', str(stopped.exception.code))
        self.run_build('--overlay', self.overlay, '--install', self.copy, '--existing')
        self.assertTrue(os.path.exists(os.path.join(self.copy, 'game', 'resources.01.db')))


class Helpers(unittest.TestCase):
    def test_folder_relations(self):
        """is_inside: the folder itself or below it, never a sibling with the same prefix."""
        self.assertTrue(testcopy.is_inside(os.path.join('a', 'b', 'c'), os.path.join('a', 'b')))
        self.assertTrue(testcopy.is_inside(os.path.join('a', 'b'), os.path.join('a', 'b')))
        self.assertFalse(testcopy.is_inside(os.path.join('a', 'bc'), os.path.join('a', 'b')))

    def test_overlay_paths_are_sorted_archive_paths(self):
        with tempfile.TemporaryDirectory() as overlay:
            for path in ('b/two.txt', 'a/one.txt', 'a/z/three.txt'):
                write_file(os.path.join(overlay, *path.split('/')), b'')
            self.assertEqual(list(collect.overlay_paths(overlay)), ['a/one.txt', 'a/z/three.txt', 'b/two.txt'])

    def test_streamed_texture_class(self):
        """A streamed texture's pool class: its smallest resident mip (short side 32 px); none for small ones."""
        header = bytearray(128)
        struct.pack_into('<II', header, 12, 256, 1024)  # height, width
        header[84:88] = next(iter(texturepool.POOL_FORMATS))
        width, height, _, layers = texturepool.streamed_texture_class(bytes(header))
        self.assertEqual((width, height, layers), (128, 32, 1))
        struct.pack_into('<II', header, 12, 16, 16)
        self.assertIsNone(texturepool.streamed_texture_class(bytes(header)))


if __name__ == '__main__':
    unittest.main()
