import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'tests', 'fixtures'))
import resindex
from make_fixtures import write_fake_game
from mapbuild import deliver, model, pipeline, testcopy, write

BAKE = os.path.join(ROOT, 'tools', 'bake.py')
BAKE_STAGES = ['check', 'collect', 'normalize', 'validate', 'prepare', 'checksums', 'write', 'deliver']


def folder_state(folder):
    """{path below the folder: SHA-1 of the file} of every file below a folder ({} when it does not exist)."""
    state = {}
    for base, _, names in os.walk(folder):
        for name in names:
            path = os.path.join(base, name)
            with open(path, 'rb') as opened:
                state[os.path.relpath(path, folder)] = hashlib.sha1(opened.read()).hexdigest()
    return state


def stages_of(lines):
    return [line.split('] ', 1)[1] for line in lines if line.startswith('[stage ')]


class Protocol(unittest.TestCase):
    def test_lines(self):
        """Steps, stages, bytes (only for big files, every 8 MB and at the end), failure and cancel lines."""
        lines = []
        progress = model.Progress(2, out=lines.append, stages=('one', 'two'))
        progress.stage('two')
        progress.step('packing a')
        progress.bytes(100, 1000, 'small')  # under BYTES_STEP: no line
        big = 3 * model.BYTES_STEP
        for done in range(0, big + 1, model.BYTES_STEP // 2):
            progress.bytes(done, big, 'big.db')
        progress.failed('does not | read back', 'big.db', 'Free disk space')
        progress.cancelled()
        step = model.BYTES_STEP
        self.assertEqual(
            lines,
            [
                '[stage 2/2] two',
                '[1/2] packing a',
                f'[bytes {step}/{big}] big.db',
                f'[bytes {2 * step}/{big}] big.db',
                f'[bytes {big}/{big}] big.db',
                '[failed] two | big.db | does not / read back | Free disk space',
                '[cancelled]',
            ],
        )

    def test_a_cancel_stops_at_the_next_report_but_never_inside_shield(self):
        cancel = threading.Event()
        progress = model.Progress(5, out=lambda line: None, cancel=cancel)
        progress.step('one')
        cancel.set()
        with progress.shield():
            progress.step('two')
            progress.bytes(1, 2)
        for report in (lambda: progress.step('three'), lambda: progress.stage('x'), lambda: progress.bytes(1, 2)):
            with self.assertRaises(model.Cancelled):
                report()

    def test_cancel_from_standard_input(self):
        script = (
            'import sys; sys.path.insert(0, sys.argv[1]); from mapbuild import model; '
            'event = model.cancel_from_stdin(); print("ready", flush=True); '
            'print("cancelled" if event.wait(20) else "timeout", flush=True)'
        )
        command = [sys.executable, '-c', script, os.path.join(ROOT, 'tools')]
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as child:
            self.assertEqual(child.stdout.readline().strip(), 'ready')
            child.stdin.write('something else\ncancel\n')
            child.stdin.flush()
            self.assertEqual(child.stdout.readline().strip(), 'cancelled')


class Staged(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.folder, ignore_errors=True)
        self.addCleanup(setattr, resindex, 'CACHE', resindex.CACHE)
        write_fake_game(self.folder)
        self.game = os.path.join(self.folder, 'Survarium', 'game')
        self.overlay = os.path.join(self.folder, 'overlay')
        self.copy = os.path.join(self.folder, 'test_copy')
        self.cache = os.path.join(self.folder, 'cache')

    def bake(self, cancel_at=None):
        """Bakes in this process; cancel_at: the stage whose line cancels. Returns (printed lines, exit code)."""
        lines = []
        cancel = threading.Event()

        def out(line):
            lines.append(line)
            if cancel_at and line.endswith(f'] {cancel_at}') and line.startswith('[stage '):
                cancel.set()

        target = testcopy.TestCopyTarget(self.game, self.copy, self.cache)
        try:
            pipeline.run(self.overlay, self.game, target, self.cache, cancel=cancel, out=out)
        except SystemExit as stop:
            return lines, stop.code
        return lines, 0

    def change_overlay(self):
        source = os.path.join(self.overlay, 'projects', 'test', 'map', 'client_project')
        os.makedirs(os.path.join(self.overlay, 'projects', 'test', 'second'))
        shutil.copyfile(source, os.path.join(self.overlay, 'projects', 'test', 'second', 'client_project'))

    def test_the_stages_in_order(self):
        lines, code = self.bake()
        self.assertEqual(code, 0, lines)
        self.assertEqual(stages_of(lines), BAKE_STAGES)
        steps = [line for line in lines if line[1:2].isdigit()]
        numbers = [int(line[1 : line.index('/')]) for line in steps]
        self.assertEqual(numbers, list(range(1, len(numbers) + 1)))

    def test_a_cancel_at_any_stage_leaves_the_copy_as_it_was(self):
        self.assertEqual(self.bake()[1], 0)
        before = folder_state(self.copy)
        cache_before = folder_state(self.cache)
        self.change_overlay()
        for stage in BAKE_STAGES[:-1]:
            with self.subTest(stage=stage):
                lines, code = self.bake(cancel_at=stage)
                self.assertEqual(code, model.EXIT_CANCELLED, lines)
                self.assertEqual(lines[-1], '[cancelled]')
                self.assertEqual(folder_state(self.copy), before)
                self.assertEqual(folder_state(self.cache).get('checksums_047.json'), cache_before['checksums_047.json'])

    def test_a_cancel_of_the_first_bake_leaves_no_folder(self):
        lines, code = self.bake(cancel_at='write')
        self.assertEqual(code, model.EXIT_CANCELLED, lines)
        self.assertFalse(os.path.exists(self.copy))

    def test_a_cancel_once_deliver_began_is_too_late(self):
        lines, code = self.bake(cancel_at='deliver')
        self.assertEqual(code, 0, lines)
        self.assertNotIn('[cancelled]', lines)

    def test_a_failed_write_leaves_the_copy_as_it_was(self):
        self.assertEqual(self.bake()[1], 0)
        before = folder_state(self.copy)
        self.change_overlay()
        with mock.patch.object(write, 'read_back', return_value={}):
            lines, code = self.bake()
        self.assertNotEqual(code, 0)
        failed = [line for line in lines if line.startswith('[failed] ')]
        self.assertEqual(len(failed), 1, lines)
        stage, file, message, fix = failed[0][len('[failed] ') :].split(' | ')
        self.assertEqual((stage, file), ('write', 'resources.01.db'))
        self.assertIn('does not read back', message)
        self.assertIn('free space', fix)
        self.assertEqual(folder_state(self.copy), before)

    def test_a_damaged_project_names_the_file(self):
        damaged = os.path.join(self.overlay, 'projects', 'test', 'broken', 'client_project')
        os.makedirs(os.path.dirname(damaged))
        with open(damaged, 'wb') as out:
            out.write(b'damaged')
        lines, code = self.bake()
        failed = [line for line in lines if line.startswith('[failed] ')]
        self.assertTrue(failed and code != 0, lines)
        stage, file, _, fix = failed[0][len('[failed] ') :].split(' | ')
        self.assertEqual((stage, file), ('validate', 'projects/test/broken/client_project'))
        self.assertIn('save it again', fix)

    def test_a_file_in_use_stops_the_commit_with_nothing_changed(self):
        """A file of the copy that cannot be renamed (the game holds it open) stops the commit before any change."""
        self.assertEqual(self.bake()[1], 0)
        before = folder_state(self.copy)
        self.change_overlay()
        real_replace = os.replace

        def refuse_the_archive(source, target):
            """Refuses to move the copy's archive aside, as Windows does for an open file."""
            if source.endswith('resources.01.db') and target.endswith(deliver.ASIDE_SUFFIX):
                raise PermissionError(13, 'The process cannot access the file')
            return real_replace(source, target)

        with mock.patch.object(os, 'replace', refuse_the_archive):
            lines, code = self.bake()
        failed = [line for line in lines if line.startswith('[failed] ')]
        self.assertTrue(failed and code != 0, lines)
        self.assertTrue(failed[0].startswith(f'[failed] deliver | {os.path.join("game", "resources.01.db")} | '))
        self.assertEqual(folder_state(self.copy), before)

    def test_bake_py_cancels_on_standard_input(self):
        """bake.py --stdin-control, paused at write (the test hook), cancelled by a "cancel" line: exit code 3."""
        environment = dict(os.environ, **{model.PAUSE_VARIABLE: 'write'})
        command = [sys.executable, '-I', BAKE, '--game', self.game, '--overlay', self.overlay, '--install', self.copy,
                   '--cache', self.cache, '--stdin-control']
        pipes = {'stdin': subprocess.PIPE, 'stdout': subprocess.PIPE}
        with subprocess.Popen(command, text=True, env=environment, **pipes) as child:
            for line in child.stdout:
                if line.startswith('[stage ') and line.strip().endswith('] write'):
                    child.stdin.write('cancel\n')
                    child.stdin.flush()
                    break
            rest = child.stdout.read()
            self.assertEqual(child.wait(20), model.EXIT_CANCELLED, rest)
        self.assertIn('[cancelled]', rest)
        self.assertFalse(os.path.exists(self.copy))


if __name__ == '__main__':
    unittest.main()
