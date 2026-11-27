# The servers bind 127.0.0.1 on ports the system picks (port 0); the game's real ports are never used. The fake game is
# playtest.py itself with --stub-game: it signs in, walks the lobby and the match as the game does, and quits.

import asyncio
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import playtest
import resindex
from make_fixtures import write_fake_game
from mapbuild import model, pipeline, testcopy

PLAYTEST = os.path.join(ROOT, 'tools', 'playtest.py')
FREE_PORTS = ['--login-port', '0', '--lobby-port', '0', '--match-port', '0']


def stage_names(lines):
    return [line.split('] ', 1)[1] for line in lines if line.startswith('[stage ')]


class FakePlayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.mkdtemp()
        write_fake_game(cls.folder)
        cls.copy = os.path.join(cls.folder, 'test_copy')
        cls.cache = os.path.join(cls.folder, 'cache')
        game = os.path.join(cls.folder, 'Survarium', 'game')
        saved_cache = resindex.CACHE
        try:
            target = testcopy.TestCopyTarget(game, cls.copy, cls.cache)
            pipeline.run(os.path.join(cls.folder, 'overlay'), game, target, cls.cache, out=lambda line: None)
        finally:
            resindex.CACHE = saved_cache

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.folder, ignore_errors=True)

    def command(self, seconds):
        checksums = os.path.join(self.cache, 'checksums_047.json')
        return [sys.executable, '-I', PLAYTEST, '--install', self.copy, '--map', 'test/map', '--checksums', checksums,
                '--fake-game', str(seconds), '--stdin-control', *FREE_PORTS]

    def test_every_stage_in_order(self):
        result = subprocess.run(self.command(0.3), capture_output=True, text=True, timeout=60, stdin=subprocess.PIPE)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(stage_names(result.stdout.splitlines()), list(playtest.PLAY_STAGES))
        self.assertIn('[stage 7/7] game closed', result.stdout)

    def test_stop_ends_the_game(self):
        pipes = {'stdin': subprocess.PIPE, 'stdout': subprocess.PIPE}
        with subprocess.Popen(self.command(120), text=True, **pipes) as child:
            for line in child.stdout:
                if line.strip() == '[stage 6/7] in the match':
                    child.stdin.write('stop\n')
                    child.stdin.flush()
                    break
            rest = child.stdout.read().splitlines()
            self.assertEqual(child.wait(30), model.EXIT_CANCELLED, rest)
        self.assertEqual(stage_names(rest), ['game closed'])
        self.assertEqual(rest[-1], '[cancelled]')

    def test_a_copy_without_the_map_fails_with_advice(self):
        command = self.command(0.3)
        command[command.index('test/map')] = 'test/other'
        result = subprocess.run(command, capture_output=True, text=True, timeout=60, stdin=subprocess.PIPE)
        self.assertNotEqual(result.returncode, 0)
        failed = [line for line in result.stdout.splitlines() if line.startswith('[failed] ')]
        self.assertEqual(len(failed), 1, result.stdout)
        self.assertTrue(failed[0].endswith('| Save and bake this map first'), failed[0])


class Local069(unittest.TestCase):
    def test_the_game_log_tells_the_match(self):
        lines = []
        with tempfile.TemporaryDirectory() as folder:
            log_path = os.path.join(folder, playtest.GAME_LOG_NAME)
            asyncio.run(self.play_069(lines, log_path))
        self.assertEqual(stage_names(lines), list(playtest.PLAY_STAGES[2:6]))

    async def play_069(self, lines, log_path):
        stages = playtest.Stages(out=lines.append)
        server = playtest.Playtest('level_03_day_tdm', 0, 0, 0, 0, 'level_03/day_tdm', stages)
        packet_servers = await server.serve()
        game_log = playtest.GameLog(log_path)
        game = asyncio.ensure_future(
            playtest.stub_game(f'{playtest.LOCAL_ADDRESS}:{server.login_port}', 0.2, '069', log_path)
        )
        for _ in range(400):
            await asyncio.sleep(playtest.TICK_SECONDS)
            for packet_server in packet_servers:
                packet_server.tick()
            if game_log.level_loaded():
                stages.reach('in the match')
            if game.done():
                break
        self.assertEqual(await game, 0)


class Pieces(unittest.TestCase):
    def test_stages_only_move_forward(self):
        lines = []
        stages = playtest.Stages(out=lines.append)
        for name in ('server listening', 'in the lobby', 'logged in', 'in the lobby', 'in the match'):
            stages.reach(name)
        self.assertEqual(stage_names(lines), ['server listening', 'in the lobby', 'in the match'])
        self.assertTrue(stages.reached('loading the map'))
        self.assertFalse(stages.reached('game closed'))

    def test_the_game_log_line_split_between_reads(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, 'log.txt')
            game_log = playtest.GameLog(path)
            self.assertFalse(game_log.level_loaded())  # no file yet
            marker = playtest.GAME_LOG_LEVEL_LOADED
            with open(path, 'ab') as log_file:
                log_file.write(b'other lines\n' + marker[:9])
            self.assertFalse(game_log.level_loaded())
            with open(path, 'ab') as log_file:
                log_file.write(marker[9:] + b' 6f4633d5\n')
            self.assertTrue(game_log.level_loaded())


if __name__ == '__main__':
    unittest.main()
