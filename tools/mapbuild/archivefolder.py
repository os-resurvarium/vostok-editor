"""The archive folder target: only the build's archives, numbered after the game's own, into a folder of your choice."""

from mapbuild import exepatch, testcopy, write
from mapbuild.deliver import DeliveryTarget, Staging


class ArchiveFolderTarget(DeliveryTarget):
    """Writes the build's archives into a folder."""

    def __init__(self, game_folder, folder):
        """Names the game (only read: its version and archive numbers) and the folder the archives go into."""
        self.game_folder = game_folder
        self.folder = folder
        self.description = f"the folder {folder}"
        self.first_number = 0  # the number after the game's highest archive
        self.staging = Staging(folder)
        self.lines = []  # a line per archive written, for the log

    def step_count(self):
        """One archive written and verified."""
        return 2

    def check(self):
        """Stops unless the game folder is one."""
        self.tag = exepatch.CLIENTS[testcopy.check_game(self.game_folder)][0]
        self.first_number = testcopy.highest_archive_number(self.game_folder) + 1

    def prepare(self, progress):
        """Makes the staging folder."""
        self.staging.begin()

    def write(self, build, progress):
        """Stages the archives."""
        self.lines = write.write_archives(self.staging.folder, self.first_number, build.archive_files(), progress)

    def commit(self, progress):
        """Moves the archives into the folder and prints their sizes."""
        self.staging.commit()
        for line in self.lines:
            progress.note(line)

    def discard(self):
        """Removes the staged archives."""
        self.staging.discard()
