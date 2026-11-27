"""Texture pool: the game's texture pool config with room for the build's streamed textures."""

import struct
import sys

import binconfig

TEXTURE_POOL_CONFIG = "texture_pool_config.cfg"
POOL_FORMATS = {b"DXT1": 71, b"DXT5": 77}  # DDS fourcc -> the DXGI format id the pool config names (BC1, BC3)


def streamed_texture_class(dds):
    """Returns the texture pool class (width, height, format, 6 for a cube or 1) a streamed texture always occupies."""
    # The class is the smallest resident mip (short side 32 px); None for what the pool does not stream.
    height, width = struct.unpack_from("<II", dds, 12)
    pool_format = POOL_FORMATS.get(dds[84:88])
    shortest = min(width, height)
    if pool_format is None or shortest < 32:
        return None
    cube = struct.unpack_from("<I", dds, 112)[0] & 0x200  # DDSCAPS2_CUBEMAP
    return width * 32 // shortest, height * 32 // shortest, pool_format, 6 if cube else 1


def widen_texture_pool(files, read):
    """Returns the game's texture pool config with each slot class raised by the overlay's textures, or {}."""
    # The shipped counts fit the shipped maps; a texture past them crashes the game ('Slot was not found', then an
    # access violation).
    # Count the overlay's streamed textures per class.
    needed = {}
    for path, data in files.items():
        if path.endswith(".dds") and data[:4] == b"DDS ":
            kind = streamed_texture_class(data)
            if kind:
                needed[kind] = needed.get(kind, 0) + 1
    shipped = read(TEXTURE_POOL_CONFIG)
    if not needed or shipped is None:
        return {}
    # Raise the matching slot class, or add one.
    config = binconfig.load(shipped)
    slots = config.get("pool_props.mandatory_slots")
    if slots is None:
        # shortcut: 0.47's pool (needed_max_possible_quality_slots) stays as shipped, widen it when a 0.47 bake of
        # many textures shows 'Slot was not found'
        return {}
    for (width, height, pool_format, array_size), count in needed.items():
        for entry in slots.value:
            size = entry.child("array_size")
            if (entry.child("width").value, entry.child("height").value, entry.child("format").value) == (
                width,
                height,
                pool_format,
            ) and (size.value if size else 1) == array_size:
                entry.child("count").value += count
                break
        else:  # a class the game never needed: a new entry shaped like the first one
            entry = slots.value[0].copy()
            for name, value in (("width", width), ("height", height), ("format", pool_format), ("count", count)):
                entry.child(name).value = value
            if array_size != 1:
                if entry.child("array_size") is None:
                    sys.exit(f"texture pool: no template for a cube class {width}x{height} format {pool_format}")
                entry.child("array_size").value = array_size
            elif entry.child("array_size") is not None:
                entry.value.remove(entry.child("array_size"))
            slots.value.append(entry)
    return {TEXTURE_POOL_CONFIG: binconfig.dump(config)}
