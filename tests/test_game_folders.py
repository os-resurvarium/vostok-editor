import os
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import game_folders


def fake_registry(steam_folder):
    """A stand-in for the winreg module whose Steam key names steam_folder (None: Steam is not installed)."""

    class Key:
        def __enter__(self):
            return self

        def __exit__(self, *details):
            return False

    def open_key(root, path):
        if steam_folder is None:
            raise OSError('no such key')
        return Key()

    return types.SimpleNamespace(
        HKEY_CURRENT_USER=0, OpenKey=open_key, QueryValueEx=lambda key, name: (steam_folder, 1)
    )


class SteamGame(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.steam = os.path.join(self.folder.name, 'Steam')
        self.library = os.path.join(self.folder.name, 'Games', 'SteamLibrary')
        os.makedirs(os.path.join(self.steam, 'steamapps'))
        # Valve's key-value text doubles the backslashes of a path.
        with open(os.path.join(self.steam, 'steamapps', 'libraryfolders.vdf'), 'w', encoding='utf-8') as vdf:
            library = self.library.replace('\\', '\\\\')
            vdf.write(f'"libraryfolders"\n{{\n\t"0"\n\t{{\n\t\t"path"\t\t"{library}"\n\t}}\n}}\n')

    def steam_game(self, steam_folder):
        with mock.patch.dict(sys.modules, {'winreg': fake_registry(steam_folder)}):
            return game_folders.steam_game()

    def test_found_in_a_second_library(self):
        game = os.path.join(self.library, 'steamapps', 'common', 'Survarium', 'game')
        os.makedirs(game)
        self.assertEqual(self.steam_game(self.steam), os.path.normpath(game))

    def test_found_in_steams_own_folder(self):
        game = os.path.join(self.steam, 'steamapps', 'common', 'Survarium', 'game')
        os.makedirs(game)
        self.assertEqual(self.steam_game(self.steam), os.path.normpath(game))

    def test_not_installed(self):
        self.assertIsNone(self.steam_game(self.steam))
        self.assertIsNone(self.steam_game(None))
        os.remove(os.path.join(self.steam, 'steamapps', 'libraryfolders.vdf'))
        self.assertIsNone(self.steam_game(self.steam))


class CommandLine(unittest.TestCase):
    def test_a_given_folder_wins(self):
        argv = ['tool.py', '--game', 'D:/Survarium/game', 'build']
        self.assertEqual(game_folders.game_from_argv(argv), 'D:/Survarium/game')
        self.assertEqual(argv, ['tool.py', 'build'])

    def test_no_game_exits_with_a_hint(self):
        with mock.patch.object(game_folders, 'steam_game', return_value=None):
            with self.assertRaises(SystemExit) as stopped:
                game_folders.game_or_exit()
            self.assertIn('--game', str(stopped.exception))
            with mock.patch.object(game_folders, 'steam_game', return_value='C:/Steam/game'):
                self.assertEqual(game_folders.game_from_argv(['tool.py']), 'C:/Steam/game')


if __name__ == '__main__':
    unittest.main()
