"""Reads files straight from a game folder's archives (resources.NN.db), without an index cache."""

# The same path may be in several archives; the archive with the highest number is the newest.

import os
import re
import struct

ARCHIVE_NAME = re.compile(r'resources\.\d+\.db')
MAX_DEPTH = 64  # the deepest folder nesting accepted (guards against a broken tree)
MAX_FILE_SIZE = 1 << 28  # rows with a larger size hold no data


def read_u64(data, offset):
    """Reads a little-endian 64-bit number."""
    return struct.unpack_from('<Q', data, offset)[0]


def walk_tree(data, folder_node, folder_path, out, depth=0):
    """Adds every file below a folder node to out as {path: (offset, size)}."""
    seen = set()
    child = read_u64(data, folder_node + 0x08)
    while child and child not in seen and depth < MAX_DEPTH:
        seen.add(child)
        flags = data[child + 0x48]
        name_start = child + 0x4B
        name = data[name_start : data.index(b'\0', name_start)].decode('utf-8', 'replace')
        path = f'{folder_path}/{name}' if folder_path else name
        if flags & 0x01 and flags != 0x04:  # a folder
            walk_tree(data, child, path, out, depth + 1)
        else:
            out[path] = (read_u64(data, child + 0x08), read_u64(data, child))
        child = read_u64(data, child + 0x30)


def archives(game_dir):
    """Returns the archive file names of a game folder, newest first."""
    names = [name for name in os.listdir(game_dir) if ARCHIVE_NAME.fullmatch(name)]
    return sorted(names, key=lambda name: int(name.split('.')[1]), reverse=True)


def read_tree(archive_file):
    """Returns {path: (offset, size)} of an open archive, or None when it is not a readable archive."""
    head = archive_file.read(0x60)
    if not head.startswith(b'little-endian'):
        return None
    table_end = struct.unpack_from('<I', head, 0x14)[0]
    archive_file.seek(0)
    data = archive_file.read(table_end + 0x1000)
    files = {}
    try:
        walk_tree(data, read_u64(data, 0x58), '', files)
    except (IndexError, ValueError, struct.error):
        return None
    return files


def list_files(game_dir, prefix):
    """Returns {name below prefix: (archive path, offset, size)} for the files under prefix, newest copy of each."""
    found = {}
    for archive_name in archives(game_dir):
        archive_path = os.path.join(game_dir, archive_name)
        with open(archive_path, 'rb') as archive_file:
            files = read_tree(archive_file)
        if files is None:
            continue
        for path, (offset, size) in files.items():
            # Some rows hold no data: offset 0 or a wild size.
            if path.startswith(prefix) and offset > 0 and 0 < size < MAX_FILE_SIZE:
                found.setdefault(path[len(prefix) :], (archive_path, offset, size))
    return found


def read_newest(game_dir, wanted, quiet=False):
    """Returns {path: bytes} for each wanted path, from the newest archive that holds it."""
    found = {}
    for archive_name in archives(game_dir):
        missing = [path for path in wanted if path not in found]
        if not missing:
            break
        with open(os.path.join(game_dir, archive_name), 'rb') as archive_file:
            files = read_tree(archive_file)
            if files is None:
                continue
            for path in missing:
                if path in files:
                    offset, size = files[path]
                    archive_file.seek(offset)
                    found[path] = archive_file.read(size)
                    if not quiet:
                        print(f'content: {path} from {archive_name}')
    return found
