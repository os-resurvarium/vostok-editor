"""Finds every resource file in the game's archives (resources.N.db) and reads it."""

# A later archive may replace a file or erase files and folders of earlier ones (file table format: archive.py).
import os
import pickle
import re
import struct

CACHE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "work")
ARCHIVE_NAME = re.compile(r"resources\.(\d+)\.db")
FLAG_HAS_CHILDREN = 0x01
FLAG_PLAIN_FILE = 0x04
STATE_LINK = 0x02
STATE_ERASED = 0x08
MAX_LINK_DEPTH = 8


def read_number(table, offset):
    """Reads a little-endian 64-bit number."""
    return struct.unpack_from("<Q", table, offset)[0]


def _walk(table, folder_offset, folder_path, found, erased):
    """Collects a folder's files into `found` ({path: (offset, size)}) and erased paths into `erased`."""
    record_offset = read_number(table, folder_offset + 8)
    visited = set()
    while record_offset and record_offset not in visited:
        visited.add(record_offset)

        flags = table[record_offset + 0x48]
        name_start = record_offset + 0x4B
        name_end = table.index(b"\0", name_start)
        entry_name = table[name_start:name_end].decode("utf-8", "replace")
        entry_path = f"{folder_path}/{entry_name}" if folder_path else entry_name
        if flags & FLAG_HAS_CHILDREN and flags != FLAG_PLAIN_FILE:
            _walk(table, record_offset, entry_path, found, erased)
        else:
            # A link record points at another record that holds the file; follow a few steps at most.
            target_offset = record_offset
            for link_step in range(MAX_LINK_DEPTH):
                if not table[target_offset + 0x49] & STATE_LINK:
                    break
                target_offset = read_number(table, target_offset + 0x10)
            if table[target_offset + 0x49] & STATE_ERASED:
                erased.add(entry_path)
            else:
                content_offset = read_number(table, target_offset + 8)
                content_size = read_number(table, target_offset)
                found[entry_path] = (content_offset, content_size)
        record_offset = read_number(table, record_offset + 0x30)


def read_table(archive_path):
    """Reads an archive's file table (plus some slack)."""
    with open(archive_path, "rb") as archive_file:
        table_end = struct.unpack_from("<I", archive_file.read(0x18), 0x14)[0]
        archive_file.seek(0)
        return archive_file.read(table_end + 0x1000)


def list_archive(archive_path):
    """Returns ({path: (offset, size)}, erased paths) of one archive."""
    table = read_table(archive_path)
    found = {}
    erased = set()
    _walk(table, read_number(table, 0x58), "", found, erased)
    return found, erased


def is_erased(entry_path, erased):
    """True if the path or one of its folders is in `erased`."""
    while entry_path:
        if entry_path in erased:
            return True
        entry_path = entry_path.rpartition("/")[0]
    return False


class Index:
    """All resource files of one game folder: path -> (archive name, offset, size)."""

    def __init__(self, game_dir, tag):
        """Loads the index from the cache, or builds it from the archives; `tag` names the cache file."""
        self.dir = game_dir
        archive_names = sorted(
            (name for name in os.listdir(game_dir) if ARCHIVE_NAME.fullmatch(name)),
            key=lambda name: int(name.split(".")[1]),
        )

        # The cache is valid while every archive keeps its name and size.
        stamp = [(name, os.path.getsize(os.path.join(game_dir, name))) for name in archive_names]
        cache_path = os.path.join(CACHE, f"index_{tag}.pkl")
        if os.path.exists(cache_path):
            with open(cache_path, "rb") as cache_file:
                saved = pickle.load(cache_file)
            if saved["stamp"] == stamp and saved.get("erase"):
                self.files = saved["files"]
                return

        # Apply the archives in order: erasures remove earlier files, later files replace earlier ones.
        self.files = {}
        for archive_name in archive_names:
            found, erased = list_archive(os.path.join(game_dir, archive_name))
            if erased:
                self.files = {
                    entry_path: location
                    for entry_path, location in self.files.items()
                    if not is_erased(entry_path, erased)
                }
            for entry_path, (content_offset, content_size) in found.items():
                self.files[entry_path] = (archive_name, content_offset, content_size)
        os.makedirs(CACHE, exist_ok=True)
        with open(cache_path, "wb") as cache_file:
            pickle.dump({"stamp": stamp, "files": self.files, "erase": True}, cache_file)

    def read(self, path):
        """Returns the file's bytes, or None if no archive has it."""
        if path not in self.files:
            return None
        archive_name, content_offset, content_size = self.files[path]
        with open(os.path.join(self.dir, archive_name), "rb") as archive_file:
            archive_file.seek(content_offset)
            return archive_file.read(content_size)

    def list(self, prefix):
        """Returns every file path that starts with `prefix`."""
        return [path for path in self.files if path.startswith(prefix)]
