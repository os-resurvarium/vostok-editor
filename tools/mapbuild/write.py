"""Write: splits the build's files into archives and writes them; the same files always give the same bytes."""

# The same build always gives the same archive bytes (registries pin their hashes).

import os

import archive
import resindex

from mapbuild.model import BakeError

ARCHIVE_PART_BYTES = 1400 << 20  # the largest archive the game ships is 1.34 GB


def archive_parts(files):
    """Splits {path: bytes} into archives of at most ARCHIVE_PART_BYTES each (one file never splits), in path order."""
    # The game reads files past 4 GB of an archive from the wrong place (a 6.4 GB bake showed other textures' data on
    # most surfaces); its own archives stay under 1.4 GB.
    parts = []
    part = {}
    part_bytes = 0
    for path in sorted(files):
        if part and part_bytes + len(files[path]) > ARCHIVE_PART_BYTES:
            parts.append(part)
            part = {}
            part_bytes = 0
        part[path] = files[path]
        part_bytes += len(files[path])
    parts.append(part)
    return parts


def write_verified(archive_path, files, progress):
    """Writes one archive and checks that it reads back as the game would read it (bytes reported for big ones)."""
    name = os.path.basename(archive_path)

    def report(done, total):
        progress.bytes(done, total, name)

    progress.step(f"generating {name}")
    archive.write_archive(archive_path, files, report)
    progress.step(f"verifying {name}")
    if read_back(archive_path, report) != files:
        raise BakeError(
            "the archive does not read back as it was written",
            name,
            "Check the drive of the test copy (free space, errors), then bake again",
        )


def write_archives(folder, first_number, files, progress):
    """Writes the files as resources.NN.db archives from first_number on; returns a line per archive for the log."""
    lines = []
    for number, part in enumerate(archive_parts(files), first_number):
        archive_path = os.path.join(folder, f"resources.{number:02d}.db")
        write_verified(archive_path, part, progress)
        size = os.path.getsize(archive_path) / 1048576
        lines.append(f"{os.path.basename(archive_path)}: {len(part)} files, {size:.1f} MB")
    return lines


def read_back(archive_path, on_bytes=None):
    """Returns {name: bytes} of every file in an archive, as the game reads them; on_bytes(done, total) per file."""
    found, _ = resindex.list_archive(archive_path)
    total = sum(content_size for _, content_size in found.values())
    done = 0
    files = {}
    with open(archive_path, "rb") as archive_file:
        for name, (content_offset, content_size) in found.items():
            archive_file.seek(content_offset)
            files[name] = archive_file.read(content_size)
            done += content_size
            if on_bytes:
                on_bytes(done, total)
    return files
