"""Finds the Survarium 0.69 game folder for the map tools when the command line names none."""

import os
import re
import sys


def steam_game():
    """Returns the game folder of Steam's Survarium (it holds resources.NN.db), or None when there is none."""
    try:
        import winreg

        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam') as key:
            steam = winreg.QueryValueEx(key, 'SteamPath')[0]
    except (ImportError, OSError):
        return None
    libraries = [steam]
    try:
        vdf = open(os.path.join(steam, 'steamapps', 'libraryfolders.vdf'), encoding='utf-8').read()
    except OSError:
        vdf = ''
    # The file is Valve's key-value text, one line per library: "path"  "D:\\Games\\Steam" (backslashes doubled).
    libraries += [path.replace('\\\\', '\\') for path in re.findall(r'"path"\s+"([^"]*)"', vdf)]
    for library in libraries:
        game = os.path.normpath(os.path.join(library, 'steamapps', 'common', 'Survarium', 'game'))
        if os.path.isdir(game):
            return game
    return None


def game_or_exit(game=None):
    """Returns `game` when given, else Steam's Survarium game folder; exits asking for --game when there is neither."""
    game = game or steam_game()
    if not game:
        sys.exit('Survarium 0.69 was not found through Steam: give its game folder with --game FOLDER')
    return game


def game_from_argv(argv):
    """Like game_or_exit for a tool without an option parser: takes `--game FOLDER` out of argv if it is there."""
    game = None
    if '--game' in argv[:-1]:
        position = argv.index('--game')
        game = argv[position + 1]
        del argv[position : position + 2]
    return game_or_exit(game)
