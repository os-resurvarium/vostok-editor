"""Reads and writes the game's binary config files (map projects, model settings and the like)."""

# A tree of 16-byte nodes (value, extra, type, count, name offset, name hash): containers point at a block of child
# nodes, strings and vectors at the data area, numbers sit in the value. The root's name fields hold the magic.
import struct

KIND_BOOL = 0x00
KIND_INT = 0x10
KIND_FLOAT = 0x20
KIND_TABLE = 0x30
KIND_ARRAY = 0x40
KIND_STRING = 0x50
KIND_FLOAT2 = 0x60
KIND_FLOAT3 = 0x70
KIND_FLOAT4 = 0x80
CONTAINERS = (KIND_TABLE, KIND_ARRAY)
REF_DATA = (KIND_STRING, KIND_FLOAT2, KIND_FLOAT3, KIND_FLOAT4)
MAGIC = (0xCD276319, 0xD993B427)
NODE_FORMAT = "<IBBHII"
NODE_SIZE = 16
EFFECT_TEXTURE_NAMES = (
    b"stratosphere_texture",
    b"sky_clouds_texture",
    b"color_grading_texture",
)
KEYS_NOT_IN_KEY_FRAMES = (b"full_name", b"guid_path", b"effect")


class Node:
    """One config node: a table, an array or a value; `value` is a child list for tables and arrays."""

    __slots__ = ("name", "hash", "type", "extra", "count", "value")

    def __init__(self, name, name_hash_value, type_code, extra, count, value):
        self.name = name
        self.hash = name_hash_value
        self.type = type_code
        self.extra = extra
        self.count = count
        self.value = value

    def kind(self):
        """The node's kind (one of the KIND_ constants): the high half of the type byte."""
        return self.type & 0xF0

    def child(self, name):
        """The first child with this name, or None."""
        wanted = name.encode()
        for candidate in self.value:
            if candidate.name == wanted:
                return candidate
        return None

    def get(self, path):
        """The node at a dotted path ("objects.3.position"; numbers index arrays), or None."""
        node = self
        for part in path.split("."):
            if node.kind() == KIND_ARRAY:
                node = node.value[int(part)]
            else:
                node = node.child(part)
            if node is None:
                return None
        return node

    def copy(self):
        """A deep copy of the node and its children."""
        if self.kind() in CONTAINERS:
            value = [child_node.copy() for child_node in self.value]
        else:
            value = self.value
        return Node(self.name, self.hash, self.type, self.extra, self.count, value)

    def text(self):
        """The string value without its trailing zero, or None if the node is not a string."""
        if self.kind() != KIND_STRING:
            return None
        return self.value.rstrip(b"\0").decode("utf-8", "replace")

    def set_text(self, text):
        """Replaces a string node's value."""
        assert self.kind() == KIND_STRING
        self.value = text.encode() + b"\0"
        self.count = len(self.value)

    def set_float(self, number):
        """Stores a number in an int or float node; the node becomes a float."""
        assert self.kind() in (KIND_INT, KIND_FLOAT)
        self.value = struct.unpack("<I", struct.pack("<f", number))[0]
        self.type = KIND_FLOAT
        self.extra = 0

    def walk(self):
        """Yields this node and every node below it."""
        yield self
        if self.kind() in CONTAINERS:
            for child_node in self.value:
                yield from child_node.walk()


def _parse(data, offset, is_root=False):
    """Reads the node at `offset` and everything below it."""
    raw_value, extra, type_code, count, name_offset, name_hash_value = struct.unpack_from(NODE_FORMAT, data, offset)
    if is_root or not name_offset:
        name = b""
    else:
        name = data[name_offset : data.index(b"\0", name_offset)]
    kind = type_code & 0xF0
    if kind in CONTAINERS:
        value = [_parse(data, raw_value + NODE_SIZE * child_index) for child_index in range(count)]
    elif kind in REF_DATA:
        value = bytes(data[raw_value : raw_value + count])
    else:
        value = raw_value
    return Node(name, 0 if is_root else name_hash_value, type_code, extra, count, value)


def load(data):
    """Parses a binary config file; returns its root node."""
    assert struct.unpack_from("<II", data, 8) == MAGIC, "not a binary config"
    return _parse(data, 0, is_root=True)


def name_hash(name):
    """The hash the game sorts table children by: a CRC-16 of the name, in the high 16 bits."""
    register = 0
    for byte in name.encode() if isinstance(name, str) else name:
        register ^= byte
        for bit_step in range(8):
            if register & 1:
                register = (register >> 1) ^ 0xA001
            else:
                register >>= 1
    return register << 16


def _put_copy(table, source_node):
    """Puts a copy of `source_node` into `table`, replacing a child of the same name."""
    for position, existing in enumerate(table.value):
        if existing.name == source_node.name:
            table.value[position] = source_node.copy()
            return
    table.value.append(source_node.copy())


def _is_environment(node):
    """True for an environment object (sky, fog, colour grading) with key frames."""
    if node.kind() != KIND_TABLE:
        return False
    object_type = node.child("game_object_type")
    effect = node.child("effect")
    return (
        object_type is not None
        and object_type.text() == "environment"
        and effect is not None
        and effect.kind() == KIND_TABLE
        and effect.child("key_frames") is not None
    )


def sync_env_keyframes(root):
    """Copies each environment object's settings into its effect and key frames; returns how many frames it updated."""
    # The game reads the environment's look from its key frames, so edits to the object must reach them too.
    environments = []
    pending = [root]
    while pending:
        node = pending.pop()
        if node.kind() not in CONTAINERS:
            continue
        if _is_environment(node):
            environments.append(node)
        else:
            pending.extend(node.value)
    synced_key_frames = 0
    for environment in environments:
        # The effect gets the textures (sky, clouds, colour grading).
        effect = environment.child("effect")
        texture_nodes = [
            child_node
            for child_node in environment.value
            if child_node.kind() == KIND_STRING and child_node.name in EFFECT_TEXTURE_NAMES
        ]
        for texture_node in texture_nodes:
            _put_copy(effect, texture_node)

        # Every key frame gets all settings, and its own nested effect the textures.
        for key_frame in effect.child("key_frames").value:
            if key_frame.kind() != KIND_TABLE:
                continue
            properties = key_frame.child("properties")
            if properties is None:
                continue
            for child_node in environment.value:
                if child_node.name not in KEYS_NOT_IN_KEY_FRAMES:
                    _put_copy(properties, child_node)
            nested_effect = properties.child("effect")
            if nested_effect is not None:
                for texture_node in texture_nodes:
                    _put_copy(nested_effect, texture_node)
            synced_key_frames += 1
    return synced_key_frames


def _sort_tables_by_name_hash(root):
    """Recomputes every table child's name hash and sorts the children by it, as the game expects."""
    for node in root.walk():
        if node.kind() == KIND_TABLE:
            for child_node in node.value:
                child_node.hash = name_hash(child_node.name)
            node.value.sort(key=lambda child_node: child_node.hash)


def dump(root):
    """Writes a node tree as a binary config file; returns the bytes (environments are synced first)."""
    sync_env_keyframes(root)
    _sort_tables_by_name_hash(root)

    # Place the nodes breadth first: each container's children form one block in the node area.
    node_area = bytearray(NODE_SIZE)
    data_area = bytearray()
    placed_nodes = [(root, 0)]
    name_offsets = {}
    references = {}
    next_index = 0
    while next_index < len(placed_nodes):
        node, node_offset = placed_nodes[next_index]
        next_index += 1
        if node.kind() in CONTAINERS:
            children_offset = len(node_area)
            references[node_offset] = children_offset
            node_area.extend(bytes(NODE_SIZE * len(node.value)))
            for child_index, child_node in enumerate(node.value):
                placed_nodes.append((child_node, children_offset + NODE_SIZE * child_index))
        elif node.kind() in REF_DATA:
            # Strings and vectors go to the data area, 4-byte aligned.
            data_area.extend(bytes(-len(data_area) % 4))
            references[node_offset] = len(data_area)
            data_area.extend(node.value)
        if node.name:
            name_offsets.setdefault(node.name, None)

    # The names follow the data area, each stored once.
    data_base = len(node_area)
    name_area = bytearray()
    for name in name_offsets:
        name_offsets[name] = data_base + len(data_area) + len(name_area)
        name_area.extend(name + b"\0")

    # Fill in every node now that all offsets are known.
    for node, node_offset in placed_nodes:
        if node.kind() in CONTAINERS:
            stored_value = references[node_offset]
            stored_count = len(node.value)
        elif node.kind() in REF_DATA:
            stored_value = data_base + references[node_offset]
            stored_count = len(node.value)
        else:
            stored_value = node.value
            stored_count = node.count
        if node_offset == 0:
            name_offset, name_hash_value = MAGIC
        else:
            name_offset = name_offsets[node.name] if node.name else 0
            name_hash_value = node.hash
        struct.pack_into(
            NODE_FORMAT,
            node_area,
            node_offset,
            stored_value,
            node.extra,
            node.type,
            stored_count,
            name_offset,
            name_hash_value,
        )
    return bytes(node_area + data_area + name_area)


def flatten(node, path=""):
    """Lists every leaf as (dotted path, type, extra, count, value), for comparing two configs."""
    if node.kind() not in CONTAINERS:
        return [(path, node.type, node.extra, node.count, node.value)]
    rows = []
    for child_index, child_node in enumerate(node.value):
        if node.kind() == KIND_TABLE:
            child_path = f"{path}.{child_node.name.decode()}"
        else:
            child_path = f"{path}.{child_index}"
        rows += flatten(child_node, child_path)
    return rows
