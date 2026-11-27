"""The test copy target: a separate, playable copy of the game that holds the build's archives (Bake, Bake and play)."""

# Everything is staged in <copy>/.vostok_bake and moved into place at commit, so a cancelled or failed bake changes
# nothing. The collision checksums go to <cache>/checksums_<tag>.json, where playtest.py reads them.

import json
import os
import re
import shutil
import sys

from mapbuild import exepatch, playmodes, texturepool, write
from mapbuild.deliver import STAGING_NAME, DeliveryTarget, Staging

# The game's archives are resources.NN.db; NN orders them (later archives override earlier ones).
ARCHIVE_NAME = re.compile(r"resources\.(\d+)\.db")
# The file that marks a folder as a test copy, so a bake may overwrite it.
MARKER = "VOSTOK_TEST_COPY.txt"
MARKER_TEXT = (
    "This folder is a test copy made by Vostok Editor (Bake). Its files are replaced on every bake.\n"
    "Do not run updaters or repair tools here: the resources archives may be links to the original game's files,\n"
    "and changing them here would change the original game too.\n"
)
# Never copied: the updater would "repair" the copy's linked archives. The copy is started directly, so it has no use for
# BattlEye (the game logs "cannot load BattlEye client library" and goes on), the launchers, the patch program, the
# service or the runtime installer.
SKIPPED_FILES = {
    "survarium_updater.exe",
    "survarium_launcher.exe",
    "survarium_battleye_launcher.exe",
    "apatch.exe",
    "survarium_service.exe",
    "vc_redist.x64.exe",
}
SKIPPED_FOLDERS = {"BattlEye"}
COPY_CHUNK = 8 << 20  # copies go in parts of this size, each reported


def is_inside(folder, container):
    """True when folder is container or lies inside it."""
    folder_path = os.path.normcase(os.path.abspath(folder)) + os.sep
    container_path = os.path.normcase(os.path.abspath(container)) + os.sep
    return folder_path.startswith(container_path)


def game_archives(game_folder):
    """Returns the names of the game's archives, sorted."""
    return sorted(name for name in os.listdir(game_folder) if ARCHIVE_NAME.fullmatch(name))


def highest_archive_number(game_folder):
    """Returns the game's highest archive number; a build's archives follow it."""
    return max(int(ARCHIVE_NAME.fullmatch(name).group(1)) for name in game_archives(game_folder))


def check_game(game_folder):
    """Returns the binaries subfolder of the game's survarium.exe; stops when the folder is no game folder."""
    binaries_folder = exepatch.find_client(game_folder)
    if binaries_folder is None or not game_archives(game_folder):
        sys.exit(f"{game_folder}: not a game folder (needs resources.NN.db and binaries)")
    return binaries_folder


def has_linked_archives(copy_game_folder):
    """True when an archive of the copy is a hard link to the game's file."""
    for name in os.listdir(copy_game_folder):
        if ARCHIVE_NAME.fullmatch(name) and os.stat(os.path.join(copy_game_folder, name)).st_nlink > 1:
            return True
    return False


def copy_file(source, target, on_bytes, done=0, total=0):
    """Copies a file in parts (on_bytes(done, total) after each, counted on from `done`); returns the bytes done."""
    total = total or os.path.getsize(source)
    with open(source, "rb") as source_file, open(target, "wb") as target_file:
        while chunk := source_file.read(COPY_CHUNK):
            target_file.write(chunk)
            done += len(chunk)
            on_bytes(done, total)
    shutil.copystat(source, target)
    return done


def program_files(game_folder):
    """The game's program files: the path below the game folder of every file in its folders (never SKIPPED_*)."""
    found = []
    for name in sorted(os.listdir(game_folder)):
        top = os.path.join(game_folder, name)
        if not os.path.isdir(top):
            continue
        for folder, subfolders, names in os.walk(top):
            subfolders[:] = [subfolder for subfolder in subfolders if subfolder not in SKIPPED_FOLDERS]
            found += [
                os.path.relpath(os.path.join(folder, file_name), game_folder)
                for file_name in sorted(names)
                if file_name not in SKIPPED_FILES
            ]
    return found


class TestCopyTarget(DeliveryTarget):
    """Bakes into a test copy of the game folder; everything is staged and moved into place at commit."""

    def __init__(self, game_folder, copy_folder, cache_folder, existing=False, quick=False):
        """Names the game (only read), the test copy, the cache (index, checksum table); existing: may overwrite."""
        # quick (iteration bakes): a copy that has its survarium.exe keeps its program files and exe as they are.
        self.game_folder = game_folder
        self.copy_folder = copy_folder
        self.copy_game_folder = os.path.join(copy_folder, "game")
        self.cache_folder = cache_folder
        self.existing = existing
        self.quick = quick
        self.keep_program = False  # quick and the copy has its exe: the program files are not copied again
        self.description = f"the test copy {copy_folder}"
        self.binaries_folder = None
        self.client = b""  # the patched survarium.exe
        self.missing = []  # the game's archives the copy lacks
        self.highest_number = 0  # the game's highest archive number; the build's archives follow it
        self.copy_notice_shown = False  # the slow-copy notice is printed once per bake
        self.staging = Staging(copy_folder)
        self.archive_lines = []  # a line per archive written, for the log
        self.checksums = {}  # the build's entries of the checksum table, written at commit

    def step_count(self):
        """Links, program files and exe (unless kept), play-test modes, one archive written and verified, ready."""
        return len(self.missing) + (4 if self.keep_program else 6)

    def check(self):
        """Never into the game or a folder of other files, never with another build of the game."""
        self.binaries_folder = check_game(self.game_folder)
        if is_inside(self.copy_folder, os.path.dirname(self.game_folder)) or is_inside(
            self.game_folder, self.copy_folder
        ):
            sys.exit("the test copy must be a folder of its own, not inside the game (and not around it)")
        marker_path = os.path.join(self.copy_folder, MARKER)
        # A staging folder alone is what an interrupted bake left: not someone else's files.
        holds_files = os.path.isdir(self.copy_folder) and bool(set(os.listdir(self.copy_folder)) - {STAGING_NAME})
        if holds_files and not os.path.exists(marker_path) and not self.existing:
            sys.exit(
                f"{self.copy_folder}: this folder already holds files and is not marked as a test copy ({MARKER}). "
                "Bake overwrites files in the test copy folder and that cannot be undone: "
                "choose a new, empty folder (--existing if this folder really may be overwritten)"
            )
        self.tag = exepatch.CLIENTS[self.binaries_folder][0]
        self.keep_program = self.quick and os.path.exists(self.client_path())
        if not self.keep_program:
            self.client = exepatch.patched_client(self.game_folder, self.binaries_folder)
        self.highest_number = highest_archive_number(self.game_folder)
        self.missing = [
            name
            for name in game_archives(self.game_folder)
            if not os.path.exists(os.path.join(self.copy_game_folder, name))
        ]

    def prepare(self, progress):
        """Stages the marker, the game's archives (linked), its program files and the patched exe."""
        self.staging.begin()
        if not os.path.exists(os.path.join(self.copy_folder, MARKER)):
            with open(self.staging.path(MARKER), "w") as marker_file:
                marker_file.write(MARKER_TEXT)
        for name in self.missing:
            progress.step(f"linking {name}")
            self.link_or_copy(os.path.join(self.game_folder, name), self.staging.path("game", name), progress)
        if not self.keep_program:
            self.copy_program(progress)

    def copy_program(self, progress):
        """Stages the game's program folders (never its updater) and the patched survarium.exe."""
        progress.step("copying the game's program files")
        names = program_files(self.game_folder)
        total = sum(os.path.getsize(os.path.join(self.game_folder, name)) for name in names)
        report = report_to(progress, "program files")
        done = 0
        for name in names:
            done = copy_file(os.path.join(self.game_folder, name), self.staging.path("game", name), report, done, total)
        progress.step("preparing survarium.exe")
        with open(self.staging.path("game", "binaries", self.binaries_folder, "survarium.exe"), "wb") as client_file:
            client_file.write(self.client)

    def link_or_copy(self, source, target, progress):
        """Hard-links a file, or copies it when a link is not possible (another drive)."""
        try:
            os.link(source, target)
        except OSError:
            if not self.copy_notice_shown:
                progress.note(
                    "copying the archives (hard links need the game and the test copy on one drive): "
                    "this takes a while and needs the full disk space"
                )
                self.copy_notice_shown = True
            copy_file(source, target, report_to(progress, os.path.basename(source)))

    def client_path(self):
        """The copy's survarium.exe."""
        return os.path.join(self.copy_game_folder, "binaries", self.binaries_folder, "survarium.exe")

    def extra_files(self, build, game_read, progress):
        """The play-test modes and the texture pool config widened for the build's textures."""
        progress.step("preparing the play-test modes")
        return {
            **playmodes.play_mode_files(build, game_read, progress),
            **texturepool.widen_texture_pool(build.files, game_read),
        }

    def write(self, build, progress):
        """Stages the archives, numbered after the game's own; keeps the checksums for the table."""
        staged_game = os.path.dirname(self.staging.path("game", "archives"))
        self.archive_lines = write.write_archives(staged_game, self.highest_number + 1, build.archive_files(), progress)
        self.checksums = {
            (project_name.replace("/", "_") if build.tag == "047" else project_name): f"{value:x}"
            for project_name, value in build.checksums.items()
        }

    def commit(self, progress):
        """Moves the staged files into the copy (an earlier bake's archives removed), writes the checksum table."""
        self.staging.commit(remove=self.earlier_bakes())
        self.write_checksum_table()
        progress.step("test copy ready")
        for line in self.archive_lines:
            progress.note(line)
        if has_linked_archives(self.copy_game_folder):
            progress.note(
                "WARNING: the archives of the test copy are links to the game's own files. Never let an updater, "
                "a repair function or another tool change files in the test copy: "
                "that would change the game itself, irreversibly."
            )
        progress.note(self.start_note())

    def discard(self):
        """Removes the staged files: the copy is as it was."""
        self.staging.discard()

    def earlier_bakes(self):
        """The archives an earlier bake added (numbers above the game's own), relative to the copy folder."""
        if not os.path.isdir(self.copy_game_folder):
            return []
        numbered = (ARCHIVE_NAME.fullmatch(name) for name in os.listdir(self.copy_game_folder))
        return [
            os.path.join("game", found.group(0))
            for found in numbered
            if found and int(found.group(1)) > self.highest_number
        ]

    def start_note(self):
        """How to start the copy (the last line of the bake)."""
        return (
            f'start: "{self.client_path()}" -server=<address of a local or private server>:65000 '
            "-product_name=Survarium-test"
        )

    def write_checksum_table(self):
        """Adds the build's checksums to checksums_<tag>.json in the cache (0.47 keys: the project with _ for /)."""
        table_path = os.path.join(self.cache_folder, f"checksums_{self.tag}.json")
        table = {}
        if os.path.exists(table_path):
            with open(table_path) as table_file:
                table = json.load(table_file)
        table.update(self.checksums)
        os.makedirs(self.cache_folder, exist_ok=True)
        with open(table_path + ".tmp", "w") as table_file:
            json.dump(table, table_file, indent=1)
        os.replace(table_path + ".tmp", table_path)


def report_to(progress, label):
    """A bytes callback that reports to the progress under a label."""
    return lambda done, total: progress.bytes(done, total, label)
