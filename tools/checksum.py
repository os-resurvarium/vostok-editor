"""Computes a map's collision world checksum the way the game client does."""

# A CRC-32 over every static collision object in the client's order (shape, then placement); every step rounds to
# 32-bit floats like the client. Usage: python checksum.py <game folder> <project> [overlay folder]
import math
import os
import re
import struct
import sys
import zlib

SHAPE_BOX = 0
SHAPE_SPHERE = 8
SHAPE_CAPSULE = 10
SHAPE_CYLINDER = 13
MODEL_PRIMITIVE_SHAPES = {1: SHAPE_BOX, 2: SHAPE_CYLINDER, 3: SHAPE_CAPSULE, 0: SHAPE_SPHERE}
GEOMETRY_MESH_SHAPES = {0: SHAPE_SPHERE, 1: SHAPE_BOX, 2: SHAPE_CYLINDER, 3: SHAPE_CAPSULE}
SCALE_SUFFIX = re.compile(r"#\[([^\]]+)\]\[([^\]]+)\]\[([^\]]+)\]")
UNIT_SCALING = struct.pack("<4f", 1.0, 1.0, 1.0, 0.0)
FILE_HEADER_SIZE = 8
STATIC_OBJECT_LISTS = (
    ("collision_objects", "model_name"),
    ("visibility_occluders", "lib_name"),
)


def single(number):
    """Rounds a number to a 32-bit float."""
    return struct.unpack("<f", struct.pack("<f", number))[0]


def vector3(node):
    """Reads the three floats of a float3 config node."""
    return struct.unpack("<3f", node.value[:12])


def rotation_rows(rotation):
    """The 3x3 rotation matrix of Euler angles (radians), rounded step by step like the client."""
    sine_x = single(math.sin(rotation[0]))
    cosine_x = single(math.cos(rotation[0]))
    sine_y = single(math.sin(rotation[1]))
    cosine_y = single(math.cos(rotation[1]))
    sine_z = single(math.sin(rotation[2]))
    cosine_z = single(math.cos(rotation[2]))
    return [
        [
            single(cosine_z * cosine_y),
            -single(sine_z * cosine_y),
            sine_y,
        ],
        [
            single(single(sine_z * cosine_x) + single(sine_y * single(cosine_z * sine_x))),
            single(single(cosine_z * cosine_x) - single(single(sine_y * sine_z) * sine_x)),
            -single(cosine_y * sine_x),
        ],
        [
            single(single(sine_z * sine_x) - single(single(sine_y * cosine_z) * cosine_x)),
            single(single(single(sine_y * sine_z) * cosine_x) + single(cosine_z * sine_x)),
            single(cosine_x * cosine_y),
        ],
    ]


def normalized(row):
    """The row scaled to length 1, in 32-bit float steps."""
    squared_length = single(single(single(row[0] * row[0]) + single(row[1] * row[1])) + single(row[2] * row[2]))
    inverse_length = single(1.0 / single(math.sqrt(squared_length)))
    return [single(component * inverse_length) for component in row]


def transform(position, rotation, scale=(1.0, 1.0, 1.0)):
    """The placement matrix the client hashes: 16 floats, the scale normalized away, the z axis mirrored."""
    rows = []
    for row_index, rotation_row in enumerate(rotation_rows(rotation)):
        scaled_row = [single(component * scale[row_index]) for component in rotation_row]
        rows.append(normalized(scaled_row))

    # Write the matrix column by column; mirroring z flips the sign of the entries that mix z with x or y.
    values = []
    for column_index in range(3):
        for row_index in range(3):
            mirrored = (column_index == 2) != (row_index == 2)
            component = rows[row_index][column_index]
            values.append(-component if mirrored else component)
        values.append(0.0)
    values += [position[0], position[1], -position[2], 0.0]
    return struct.pack("<16f", *[value + 0.0 for value in values])


def model_shape(model_name, read, cache):
    """The shape bytes of a collision model (cached by name); `read` returns a resource file's bytes."""
    if model_name in cache:
        return cache[model_name]

    # The name may end in a scale suffix: "model#[x][y][z]".
    model_path = model_name.split("#")[0]
    if model_path.startswith("resources/"):
        model_path = model_path[len("resources/") :]
    suffix = SCALE_SUFFIX.search(model_name)
    if suffix:
        scale = tuple(float(text) for text in suffix.groups())
    else:
        scale = (1.0, 1.0, 1.0)
    scaling = struct.pack("<4f", scale[0], scale[1], scale[2], 0.0)
    mirrored_scaling = struct.pack("<4f", scale[0], scale[1], -scale[2], 0.0)

    # Primitive shapes (box, sphere, ...): each adds its type and the scaling.
    hashed = b""
    shape_count = 0
    single_primitive_at_origin = False
    primitives_file = read(model_path + "/exported_primitives")
    if primitives_file:
        import binconfig

        primitives = binconfig.load(primitives_file).child("primitives").value
        for primitive in primitives:
            shape_type = MODEL_PRIMITIVE_SHAPES[primitive.child("type").value]
            hashed += struct.pack("<i", shape_type) + scaling
        shape_count += len(primitives)
        single_primitive_at_origin = len(primitives) == 1 and vector3(primitives[0].child("position")) == (
            0.0,
            0.0,
            0.0,
        )

    # A triangle mesh adds its vertex and index data and the scaling with z mirrored.
    vertices_file = read(model_path + "/vertices")
    if vertices_file:
        indices_file = read(model_path + "/indices")
        hashed += vertices_file[FILE_HEADER_SIZE:]
        hashed += indices_file[FILE_HEADER_SIZE:]
        hashed += mirrored_scaling
        shape_count += 1
    if shape_count == 0:
        raise ValueError(f"collision model without shapes: {model_name}")

    # Several shapes (or one moved primitive) form a compound shape, which adds the scaling once more.
    stands_alone = shape_count == 1 and (vertices_file or single_primitive_at_origin)
    if not stands_alone:
        hashed += scaling
    cache[model_name] = hashed
    return hashed


def is_active_collision_geometry(client_object):
    """True for an enabled collision_geometry object that is not a subobject."""
    if client_object.kind() != 0x30:
        return False
    object_type = client_object.child("game_object_type")
    if object_type is None or object_type.text() != "collision_geometry":
        return False
    link_type = client_object.child("__type")
    if link_type is not None and link_type.text() == "subobject":
        return False
    enabled = client_object.child("is_enabled")
    return enabled is not None and bool(enabled.value)


# Collision geometries are hashed in the order of the objects that own them: these client object types first,
# then these server object groups. Owners in the skipped groups claim their geometry but do not hash it.
CLIENT_OWNER_ORDER = ("damage_zone", "resupply_zone", "effect_zone")
SERVER_GROUPS_HASHED = ("capturable_zones",)
SERVER_GROUPS_SKIPPED = ("victory_artefact_containers", "victory_items_containers")


def geometry_references(owner):
    """Yields the full names of the collision geometries an object refers to (removed references skipped)."""
    references = owner.child("collision_geometries") if owner.kind() == 0x30 else None
    for reference in references.value if references is not None else []:
        removed = reference.child("__removed")
        if removed is None or not removed.value:
            yield reference.child("resolved_path").text()


def owned_geometry_order(root, client_objects):
    """Returns (geometry name, hashed?) in the client's order of owners."""
    owners = []
    for owner_type in CLIENT_OWNER_ORDER:
        for client_object in client_objects:
            object_type = client_object.child("game_object_type") if client_object.kind() == 0x30 else None
            if object_type is not None and object_type.text() == owner_type:
                owners.extend((name, True) for name in geometry_references(client_object))
    server_objects = root.child("server_objects")
    for object_group in server_objects.value if server_objects is not None else []:
        group_name = object_group.name.decode()
        if group_name in SERVER_GROUPS_HASHED or group_name in SERVER_GROUPS_SKIPPED:
            for server_object in object_group.value:
                owners.extend((name, group_name in SERVER_GROUPS_HASHED) for name in geometry_references(server_object))
    return owners


def geometry_shape(client_object):
    """The shape bytes of a collision_geometry object (its meshes are primitive shapes)."""
    meshes = client_object.child("meshes").value
    hashed = b""
    for mesh in meshes:
        shape_type = GEOMETRY_MESH_SHAPES[mesh.child("type").value]
        hashed += struct.pack("<i", shape_type) + UNIT_SCALING
    stands_alone = len(meshes) == 1 and vector3(meshes[0].child("position")) == (
        0.0,
        0.0,
        0.0,
    )
    if not stands_alone:
        hashed += UNIT_SCALING
    return hashed


def hash_geometry(client_object, register):
    """Adds one collision_geometry object (shape, then placement) to the CRC `register`."""
    placement = transform(
        vector3(client_object.child("position")),
        vector3(client_object.child("rotation")),
    )
    return zlib.crc32(placement, zlib.crc32(geometry_shape(client_object), register))


def collision_checksum(root, read):
    """Returns (checksum, number of hashed objects) of a map's client_project config."""
    register = 0
    object_count = 0
    shape_cache = {}

    # Static collision models and occluders, in file order.
    for list_name, model_key in STATIC_OBJECT_LISTS:
        object_list = root.child(list_name)
        if object_list is None:
            continue
        for collision_object in object_list.value:
            shape = model_shape(collision_object.child(model_key).text(), read, shape_cache)
            placement = transform(
                vector3(collision_object.child("position")),
                vector3(collision_object.child("rotation")),
                vector3(collision_object.child("scale")),
            )
            register = zlib.crc32(placement, zlib.crc32(shape, register))
            object_count += 1

    # Collision geometry objects, in the order of their owners; each one counts once.
    client_objects = root.child("client_objects")
    client_objects = client_objects.value if client_objects is not None else []
    active = {
        client_object.child("full_name").text(): client_object
        for client_object in client_objects
        if is_active_collision_geometry(client_object)
    }
    claimed = set()
    for name, hashed in owned_geometry_order(root, client_objects):
        if name not in active or name in claimed:
            continue
        claimed.add(name)
        if hashed:
            register = hash_geometry(active[name], register)
            object_count += 1

    # A geometry no known owner claims has an unknown place in the client's order.
    unowned = sorted(set(active) - claimed)
    if unowned:
        raise ValueError(f"collision geometry without a known owner, client order unknown: {unowned}")
    return register & 0xFFFFFFFF, object_count


def main():
    """Prints the checksum of one map; files in the overlay folder replace the game's."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import binconfig
    import resindex

    game_folder = sys.argv[1]
    project = sys.argv[2]
    overlay = sys.argv[3] if len(sys.argv) > 3 else None
    is_old_client = os.path.isdir(os.path.join(game_folder, "binaries", "x86"))
    index = resindex.Index(game_folder, "047" if is_old_client else "069")

    def read(path):
        """Reads a resource from the overlay folder if it has it, else from the archives."""
        if overlay:
            overlay_path = os.path.join(overlay, path)
            if os.path.exists(overlay_path):
                with open(overlay_path, "rb") as overlay_file:
                    return overlay_file.read()
        return index.read(path)

    root = binconfig.load(read(f"projects/{project}/client_project"))
    value, object_count = collision_checksum(root, read)
    print(f"{project}: collision world checksum {value:08x} ({object_count} collision objects)")


if __name__ == "__main__":
    main()
