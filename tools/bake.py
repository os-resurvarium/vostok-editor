"""Bake: builds a playable test copy of the game that holds the editor's saved files."""

# Usage: python bake.py --game DIR --overlay DIR (--install COPY [--existing] [--quick] | --archives DIR) [--cache DIR]
#        [--stdin-control]  (a line "cancel" on standard input cancels; the test copy stays as it was)
# --quick (the editor's bakes): a test copy that has its survarium.exe keeps its program files and exe.

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mapbuild import archivefolder, model, pipeline, testcopy


def main():
    """Reads the folders and bakes the overlay into the test copy."""
    parser = argparse.ArgumentParser()
    parser.add_argument("--game", required=True)
    parser.add_argument("--overlay", required=True)
    target_group = parser.add_mutually_exclusive_group(required=True)
    target_group.add_argument("--install")
    target_group.add_argument("--archives")
    parser.add_argument("--cache")
    parser.add_argument("--existing", action="store_true")
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--stdin-control", action="store_true")
    arguments = parser.parse_args()
    game_folder = os.path.abspath(arguments.game)
    out_folder = os.path.abspath(arguments.install or arguments.archives)
    cache_folder = arguments.cache or os.path.join(out_folder, "bake")
    if arguments.archives:
        target = archivefolder.ArchiveFolderTarget(game_folder, out_folder)
    else:
        target = testcopy.TestCopyTarget(game_folder, out_folder, cache_folder, arguments.existing, arguments.quick)
    cancel = model.cancel_from_stdin() if arguments.stdin_control else None
    pipeline.run(arguments.overlay, game_folder, target, cache_folder, cancel=cancel)


if __name__ == "__main__":
    main()
