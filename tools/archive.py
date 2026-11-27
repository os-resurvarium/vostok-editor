"""Writes a game resource archive (resources.N.db) from a set of files."""

# Layout: header, file table (a tree: each folder points at its first entry, each entry at its next sibling),
# signature area, contents. Records of later archives replace those of earlier ones.
import struct
import zlib

HEADER_AREA_SIZE = 0x3B8
RECORD_FIXED_SIZE = 0x4B
ROOT_NAME_SIZE = 0x105
SIGNATURE_SIZE = 256
FLAG_ROOT = 0x0D
FLAG_FOLDER = 0x05
FLAG_FILE = 0x04
WRITE_CHUNK = 8 << 20  # the contents are written in parts of this size, each reported to on_bytes


def file_checksum(content):
    """The checksum the archive stores per file: CRC-32 with the bit order reversed."""
    register = zlib.crc32(content, 0xFFFFFFFF) ^ 0xFFFFFFFF
    return int(f"{register:032b}"[::-1], 2)


def write_archive(archive_path, files, on_bytes=None):
    """Writes `files` ({"folder/name": bytes}) as one archive at `archive_path`; on_bytes(done, total) per part."""
    # Turn the flat paths into a folder tree: {name: subfolder dict or full path}.
    tree = {}
    for file_path in files:
        folder = tree
        parts = file_path.split("/")
        for part in parts[:-1]:
            folder = folder.setdefault(part, {})
        folder[parts[-1]] = file_path

    table = bytearray(HEADER_AREA_SIZE)
    content = bytearray()
    file_record_offsets = []
    record_count = 0

    def add_record(name_bytes, parent_offset, flags):
        """Appends one record (fixed part + name) to the table; returns its offset."""
        nonlocal record_count
        record_offset = len(table)
        record_count += 1
        record = bytearray(RECORD_FIXED_SIZE) + name_bytes
        parent_reference = parent_offset - 0x10 if parent_offset else 0
        struct.pack_into("<Q", record, 0x38, parent_reference)
        record[0x48] = flags
        table.extend(record)
        return record_offset

    def add_folder_entries(folder, folder_offset):
        """Adds the records of one folder's entries (sorted by name), recursing into subfolders."""
        previous_offset = None
        for entry_name in sorted(folder):
            entry = folder[entry_name]
            name_bytes = entry_name.encode() + b"\0"
            if isinstance(entry, dict):
                record_offset = add_record(name_bytes, folder_offset, FLAG_FOLDER)
                add_folder_entries(entry, record_offset)
            else:
                # A file record holds size, content offset (relative for now) and checksum.
                record_offset = add_record(name_bytes, folder_offset, FLAG_FILE)
                body = files[entry]
                struct.pack_into(
                    "<QQI",
                    table,
                    record_offset,
                    len(body),
                    len(content),
                    file_checksum(body),
                )
                file_record_offsets.append(record_offset)
                content.extend(body)
            # Link the entry: the first one from its folder, the others from the previous sibling.
            if previous_offset is None:
                struct.pack_into("<Q", table, folder_offset + 8, record_offset)
            else:
                struct.pack_into("<Q", table, previous_offset + 0x30, record_offset)
            previous_offset = record_offset

    # Build the records, then pad the table to a multiple of 8 bytes.
    root_offset = add_record(bytes(ROOT_NAME_SIZE), 0, FLAG_ROOT)
    add_folder_entries(tree, root_offset)
    table.extend(bytes(-len(table) % 8))

    # Content offsets become absolute: the contents follow the table and the signature area.
    content_start = len(table) + SIGNATURE_SIZE
    for record_offset in file_record_offsets:
        relative_offset = struct.unpack_from("<Q", table, record_offset + 8)[0]
        struct.pack_into("<Q", table, record_offset + 8, relative_offset + content_start)

    table[0:16] = b"little-endian".ljust(16, b"\0")
    struct.pack_into("<II", table, 0x10, record_count, len(table) - 0x18)
    struct.pack_into("<Q", table, 0x58, root_offset)
    struct.pack_into("<I", table, 0x74, 2)
    # Written in parts: a big archive reports its progress (and can be cancelled) between them; same bytes as one write.
    total = len(table) + SIGNATURE_SIZE + len(content)
    with open(archive_path, "wb") as archive_file:
        archive_file.write(table)
        archive_file.write(bytes(SIGNATURE_SIZE))
        view = memoryview(content)
        for start in range(0, len(content), WRITE_CHUNK):
            archive_file.write(view[start : start + WRITE_CHUNK])
            if on_bytes:
                on_bytes(total - len(content) + min(start + WRITE_CHUNK, len(content)), total)
