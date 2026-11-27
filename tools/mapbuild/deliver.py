"""Deliver: where a finished build goes. Every target implements DeliveryTarget; Bake uses the test copy."""

# pipeline.run calls check, prepare, extra_files, write and commit (never cancelled), or discard after a failure or a
# cancel. Until commit a target changes nothing a user or the game sees.

import os
import shutil

from mapbuild.model import BakeError

STAGING_NAME = ".vostok_bake"  # the staging folder inside a target's folder
ASIDE_SUFFIX = ".vostok_old"  # a replaced file's name while the commit runs
IN_USE_FIX = "Close the game started from the test copy (and any program using its files), then bake again"


class DeliveryTarget:
    """The interface every delivery target implements (see the call order above)."""

    description = ""  # what the bake writes into, for "baking N edited files into <description>"
    tag = ""  # the game version the target is for ("047" / "069"), known after check()

    def step_count(self):
        """The number of progress steps the target prints."""
        return 0

    def check(self):
        """Stops (sys.exit with the reason) when the target cannot or must not take a build; writes nothing."""

    def prepare(self, progress):
        """Stages what the target needs besides the archives."""

    def extra_files(self, build, game_read, progress):
        """Returns {archive path: bytes} the target adds to the build; game_read(path) reads the game's files."""
        return {}

    def write(self, build, progress):
        """Writes the build's archives into the staging area."""
        raise NotImplementedError

    def commit(self, progress):
        """Moves what was staged into place (short: pipeline.run never cancels it); prints how to use the result."""
        raise NotImplementedError

    def discard(self):
        """Removes what prepare and write staged; the target is as it was before the bake."""


class Staging:
    """A folder of files staged inside `home`, moved into `home` at commit (the same drive: renames, no copies)."""

    def __init__(self, home):
        """Names the folder the staged files go into (created at commit if it was missing)."""
        self.home = home
        self.folder = os.path.join(home, STAGING_NAME)
        self.made_home = False

    def begin(self):
        """Makes an empty staging folder (an interrupted bake's leftovers are removed first)."""
        self.made_home = not os.path.isdir(self.home)
        shutil.rmtree(self.folder, ignore_errors=True)
        os.makedirs(self.folder)

    def path(self, *parts):
        """The staged path of a file of `home` (its folders made)."""
        staged = os.path.join(self.folder, *parts)
        os.makedirs(os.path.dirname(staged), exist_ok=True)
        return staged

    def staged_files(self):
        """Every staged file, relative to the staging folder."""
        found = []
        for folder, _, names in os.walk(self.folder):
            found += [os.path.relpath(os.path.join(folder, name), self.folder) for name in names]
        return sorted(found)

    def commit(self, remove=()):
        """Moves every staged file into place, the files of `home` it replaces and those named in `remove` going
        away; a file in use stops it before anything changed (BakeError)."""
        staged = self.staged_files()
        candidates = dict.fromkeys([*staged, *remove])  # in order, each once
        leaving = [relative for relative in candidates if os.path.exists(self.at_home(relative))]
        # First every file that goes away is renamed aside: a file the game holds open refuses that, and the ones
        # already renamed come back, so the copy stays as it was.
        moved = []
        try:
            for relative in leaving:
                os.replace(self.at_home(relative), self.at_home(relative) + ASIDE_SUFFIX)
                moved.append(relative)
        except OSError as error:
            in_use = leaving[len(moved)]
            for relative in moved:
                os.replace(self.at_home(relative) + ASIDE_SUFFIX, self.at_home(relative))
            raise BakeError(f"{error.strerror}: {in_use}", in_use, IN_USE_FIX) from error
        for relative in staged:
            os.makedirs(os.path.dirname(self.at_home(relative)), exist_ok=True)
            os.replace(os.path.join(self.folder, relative), self.at_home(relative))
        for relative in moved:
            os.remove(self.at_home(relative) + ASIDE_SUFFIX)
        shutil.rmtree(self.folder, ignore_errors=True)

    def at_home(self, relative):
        """A file's path in `home`."""
        return os.path.join(self.home, relative)

    def discard(self):
        """Removes the staging folder, and `home` too when begin() made it and it holds nothing else."""
        shutil.rmtree(self.folder, ignore_errors=True)
        if self.made_home and os.path.isdir(self.home) and not os.listdir(self.home):
            os.rmdir(self.home)
