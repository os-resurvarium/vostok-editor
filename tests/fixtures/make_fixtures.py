"""Writes the binary test fixtures (none holds game bytes); tests/test_fixtures.py checks the committed ones match."""

import base64
import json
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(HERE)), 'tools'))
import archive
import binconfig as bc

TEMPLATE_MODEL = 'models/props/cover/plywood_01.model/'  # the importer's template (model_write.cpp)
TEMPLATE_MATERIAL = 'material_instances/props/cover/plywood.material'
COLOUR_OPTIONS = 'textures/props/covers/plywood.options'


def node(name, kind, value, count=0):
    """One config node; tables get their name hash when written."""
    return bc.Node(name.encode(), bc.name_hash(name) if name else 0, kind, 0, count, value)


def table(name, *children):
    return node(name, bc.KIND_TABLE, list(children))


def array(name, *children):
    return node(name, bc.KIND_ARRAY, list(children))


def string(name, text):
    """A string node (stored with its NUL)."""
    data = text.encode() + b'\0'
    return node(name, bc.KIND_STRING, data, len(data))


def integer(name, number):
    """An int node (stored as u32)."""
    return node(name, bc.KIND_INT, number & 0xFFFFFFFF)


def boolean(name, on):
    return node(name, bc.KIND_BOOL, 1 if on else 0)


def number(name, value):
    return node(name, bc.KIND_FLOAT, struct.unpack('<I', struct.pack('<f', value))[0])


def floats(name, *values):
    kind = {2: bc.KIND_FLOAT2, 3: bc.KIND_FLOAT3, 4: bc.KIND_FLOAT4}[len(values)]
    data = struct.pack(f'<{len(values)}f', *values)
    return node(name, kind, data, len(data))


def config(*children):
    return bc.dump(table('', *children))


def sample_config():
    """sample.binconfig: every kind of node, nested containers, a shared name and a UTF-8 string."""
    return config(
        boolean('flag', True),
        integer('count', 42),
        integer('negative', -7),
        number('ratio', 0.25),
        string('title', 'Zone \u2116 5'),
        string('empty', ''),
        floats('uv', 0.5, -1.5),
        floats('position', 1.0, 2.0, 3.0),
        floats('colour', 0.1, 0.2, 0.3, 1.0),
        table('nested', table('inner', integer('count', 3)), table('empty_table')),
        array('items', table('', string('name', 'first')), table('', string('name', 'second'))),
        array('numbers', integer('', 1), integer('', 2), integer('', 3)),
        array('empty_array'),
    )


def template_files():
    """The importer's template model, material and texture options (the keys model_write.cpp sets)."""
    bounds = table('bounding_box', floats('min', 0, 0, 0), floats('max', 1, 1, 1))
    settings = config(
        table('material_settings', table('surface_0', string('material_name', 'props/cover/plywood'))),
        table(
            'lod_hierrarchy',
            table('LOD0', array('surfaces', string('', 'surface_0'))),
            table('LOD1', array('surfaces')),
            table('LOD2'),
        ),
        table('lod_switching', number('param0', 0.5), number('param1', 0.25), number('param2', 0.1)),
        table(
            'game_material_settings',
            table('coll_wood', string('game_material_name', 'wood_thin'), integer('game_material_id', 35)),
        ),
        boolean('collision_enabled', True),
        boolean('walker_collision_enabled', True),
    )
    render_properties = config(bounds, string('src_filename', 'plywood_01.fbx'))
    surface_properties = config(
        bounds,
        table('bounding_sphere', floats('center', 0.5, 0.5, 0.5), number('radius', 0.87)),
        table(
            'source',
            string('mesh_name', 'surface_0'),
            string('texture_name', 'plywood'),
            integer('indices', 0),
            integer('primitives', 0),
            integer('vertices', 0),
        ),
    )

    def parameter(name, value):
        return table(name, value)

    material = config(
        table(
            'material',
            table(
                'g_stage',
                table(
                    'effect',
                    parameter('t_albedo', string('value', 'props/covers/plywood')),
                    parameter('use_t_albedo', boolean('value', True)),
                    parameter('t_normal', string('value', '')),
                    parameter('use_t_normal', boolean('value', False)),
                    parameter('use_alpha_test', boolean('value', False)),
                    parameter('albedo_color', floats('value', 1, 1, 1, 1)),
                    parameter('two_sided', boolean('value', False)),
                ),
                parameter('two_sided', boolean('value', False)),
            ),
        )
    )
    options = config(table('options', string('format', 'DXT5'), boolean('srgb', True)))
    return {
        TEMPLATE_MODEL + 'settings': settings,
        TEMPLATE_MODEL + 'render/export_properties': render_properties,
        TEMPLATE_MODEL + 'render/surface_0/export_properties': surface_properties,
        TEMPLATE_MATERIAL: material,
        COLOUR_OPTIONS: options,
    }


def game_archives():
    """game/resources.00.db and .01.db: the template files and a texture, and a file the newer archive replaces."""
    older = {**template_files(), 'test/override.txt': b'old\n', 'test/only_old.txt': b'kept\n'}
    newer = {'test/override.txt': b'new\n', 'test/only_new.txt': b'added\n', 'textures/test/two_blocks.dds': dxt1()}
    return {'game/resources.00.db': older, 'game/resources.01.db': newer}


def fbx_property(kind, value):
    """One FBX property: S string, L / I integer, D double, d / i arrays (zlib compressed, as exporters write)."""
    if kind == 'S':
        data = value.encode()
        return b'S' + struct.pack('<I', len(data)) + data
    if kind in 'LID':
        return kind.encode() + struct.pack({'L': '<q', 'I': '<i', 'D': '<d'}[kind], value)
    packed = struct.pack(f'<{len(value)}{"d" if kind == "d" else "i"}', *value)
    compressed = zlib.compress(packed, 9)
    return kind.encode() + struct.pack('<III', len(value), 1, len(compressed)) + compressed


def fbx_record(offset, name, properties=(), children=()):
    """One FBX 7.4 record at `offset` (32-bit header fields): its properties, then its children and a null record."""
    property_bytes = b''.join(fbx_property(kind, value) for kind, value in properties)
    start = offset + 13 + len(name) + len(property_bytes)
    body = b''
    for child in children:
        body += child(start + len(body))
    if children:
        body += bytes(13)
    end = start + len(body)
    header = struct.pack('<III', end, len(properties), len(property_bytes)) + bytes([len(name)]) + name.encode()
    return header + property_bytes + body


def record(name, properties=(), children=()):
    """A record to be placed later (records hold their own end offset)."""
    return lambda offset: fbx_record(offset, name, properties, children)


def fbx_p(name, kind_name, *values):
    """A Properties70 entry: name, type, label, flags, then the values."""
    props = [('S', name), ('S', kind_name), ('S', ''), ('S', 'A')]
    props += [('D', value) if isinstance(value, float) else ('I', value) for value in values]
    return record('P', props)


def fbx_scene():
    """scene.fbx: centimetres, z up; one model with a quad (two materials' worth: a floor quad and a wall triangle)."""
    # Corners in centimetres, z up: a 2 m x 1 m floor and a 0.5 m high wall triangle on its front edge.
    vertices = [0, 0, 0, 200, 0, 0, 200, 100, 0, 0, 100, 0, 0, 0, 50]
    polygons = [0, 1, 2, ~3, 0, 4, ~1]  # the last corner of each polygon is stored as ~index
    normals = [0.0, 0.0, 1.0] * 4 + [0.0, -1.0, 0.0] * 3
    uvs = [0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0]
    uv_index = [0, 1, 2, 3, 0, 3, 1]
    geometry = record(
        'Geometry',
        [('L', 1001), ('S', 'floor\0\x01Geometry'), ('S', 'Mesh')],
        [
            record('Vertices', [('d', [float(value) for value in vertices])]),
            record('PolygonVertexIndex', [('i', polygons)]),
            record(
                'LayerElementNormal',
                [('I', 0)],
                [
                    record('MappingInformationType', [('S', 'ByPolygonVertex')]),
                    record('ReferenceInformationType', [('S', 'Direct')]),
                    record('Normals', [('d', normals)]),
                ],
            ),
            record(
                'LayerElementUV',
                [('I', 0)],
                [
                    record('MappingInformationType', [('S', 'ByPolygonVertex')]),
                    record('ReferenceInformationType', [('S', 'IndexToDirect')]),
                    record('UV', [('d', uvs)]),
                    record('UVIndex', [('i', uv_index)]),
                ],
            ),
            record(
                'LayerElementMaterial',
                [('I', 0)],
                [
                    record('MappingInformationType', [('S', 'ByPolygon')]),
                    record('ReferenceInformationType', [('S', 'IndexToDirect')]),
                    record('Materials', [('i', [0, 1])]),
                ],
            ),
        ],
    )
    model = record(
        'Model',
        [('L', 2001), ('S', 'floor\0\x01Model'), ('S', 'Mesh')],
        [record('Properties70', [], [fbx_p('Lcl Translation', 'Lcl Translation', 0.0, 0.0, 0.0)])],
    )
    stone = record(
        'Material',
        [('L', 3001), ('S', 'stone\0\x01Material'), ('S', '')],
        [record('Properties70', [], [fbx_p('DiffuseColor', 'Color', 0.5, 0.25, 0.125)])],
    )
    wood = record('Material', [('L', 3002), ('S', 'wood\0\x01Material'), ('S', '')])
    settings = record(
        'GlobalSettings',
        [],
        [record('Properties70', [], [fbx_p('UpAxis', 'int', 2), fbx_p('UnitScaleFactor', 'double', 1.0)])],
    )
    connections = record(
        'Connections',
        [],
        [
            record('C', [('S', 'OO'), ('L', 1001), ('L', 2001)]),
            record('C', [('S', 'OO'), ('L', 2001), ('L', 0)]),
            record('C', [('S', 'OO'), ('L', 3001), ('L', 2001)]),
            record('C', [('S', 'OO'), ('L', 3002), ('L', 2001)]),
        ],
    )
    data = b'Kaydara FBX Binary  \0\x1a\0' + struct.pack('<I', 7400)
    for top in (settings, record('Objects', [], [geometry, model, stone, wood]), connections):
        data += top(len(data))
    return data + bytes(13)


def gltf_triangle_buffer():
    """One triangle: positions, normals, uvs (floats) and u16 indices, each part 4-byte aligned."""
    positions = struct.pack('<9f', 0, 0, 0, 1, 0, 0, 0, 1, 0)
    normals = struct.pack('<9f', 0, 0, 1, 0, 0, 1, 0, 0, 1)
    uvs = struct.pack('<6f', 0, 0, 1, 0, 0, 1)
    indices = struct.pack('<3H', 0, 1, 2) + bytes(2)
    return positions + normals + uvs + indices


def gltf_document(buffer_entry):
    """A glTF document drawing the triangle twice: at the origin, and as a child node moved 2 m up and scaled x2."""
    views = [
        {'buffer': 0, 'byteOffset': 0, 'byteLength': 36},
        {'buffer': 0, 'byteOffset': 36, 'byteLength': 36},
        {'buffer': 0, 'byteOffset': 72, 'byteLength': 24},
        {'buffer': 0, 'byteOffset': 96, 'byteLength': 6},
    ]
    accessors = [
        {'bufferView': 0, 'componentType': 5126, 'count': 3, 'type': 'VEC3'},
        {'bufferView': 1, 'componentType': 5126, 'count': 3, 'type': 'VEC3'},
        {'bufferView': 2, 'componentType': 5126, 'count': 3, 'type': 'VEC2'},
        {'bufferView': 3, 'componentType': 5123, 'count': 3, 'type': 'SCALAR'},
    ]
    return {
        'asset': {'version': '2.0'},
        'scene': 0,
        'scenes': [{'nodes': [0]}],
        'nodes': [{'mesh': 0, 'children': [1]}, {'mesh': 0, 'translation': [0, 2, 0], 'scale': [2, 2, 2]}],
        'meshes': [
            {'primitives': [{'attributes': {'POSITION': 0, 'NORMAL': 1, 'TEXCOORD_0': 2}, 'indices': 3, 'material': 0}]}
        ],
        'materials': [
            {
                'name': 'Painted Metal',
                'doubleSided': True,
                'pbrMetallicRoughness': {'baseColorFactor': [1.0, 0.5, 0.25, 1.0]},
            }
        ],
        'accessors': accessors,
        'bufferViews': views,
        'buffers': [buffer_entry],
    }


def gltf_text():
    """triangle.gltf: the buffer embedded as a base64 data URI."""
    buffer = gltf_triangle_buffer()
    uri = 'data:application/octet-stream;base64,' + base64.b64encode(buffer).decode()
    return (json.dumps(gltf_document({'byteLength': len(buffer), 'uri': uri}), indent=1) + '\n').encode()


def glb():
    """triangle.glb: the same document as a binary glTF (header, JSON chunk, BIN chunk)."""
    buffer = gltf_triangle_buffer()
    text = json.dumps(gltf_document({'byteLength': len(buffer)})).encode()
    text += b' ' * (-len(text) % 4)
    chunks = struct.pack('<II', len(text), 0x4E4F534A) + text + struct.pack('<II', len(buffer), 0x004E4942) + buffer
    return struct.pack('<4sII', b'glTF', 2, 12 + len(chunks)) + chunks


def checker_tga():
    """checker.tga: 4 x 4 pixels, 32-bit, top row first; red and blue squares of 2 x 2, opaque."""
    pixels = b''
    for row in range(4):
        for column in range(4):
            red = (row < 2) == (column < 2)
            pixels += bytes((0, 0, 255, 255)) if red else bytes((255, 0, 0, 255))  # b g r a
    header = struct.pack('<BBBHHBHHHHBB', 0, 0, 2, 0, 0, 0, 0, 0, 4, 4, 32, 0x28)  # 0x28: top row first, 8 alpha bits
    return header + pixels


def dxt1():
    """textures/test/two_blocks.dds: 8 x 4 pixels, DXT1, two blocks: red and black quarters, then plain green."""
    header = bytearray(128)
    header[0:4] = b'DDS '
    struct.pack_into('<7I', header, 4, 124, 0x81007, 4, 8, 16, 0, 1)  # size, flags, height, width, linear size, ...
    struct.pack_into('<2I4s', header, 76, 32, 4, b'DXT1')  # pixel format: size, flags (four cc), four cc
    struct.pack_into('<I', header, 108, 0x1000)  # caps: a texture
    # A 2-bit palette index per pixel, pixel 0 in the lowest bits: 0 = colour 0 (red), 1 = colour 1 (black).
    quarters = sum(((row < 2) != (column < 2)) << (2 * (4 * row + column)) for row in range(4) for column in range(4))
    red_black = struct.pack('<HHI', 0xF800, 0x0000, quarters)
    green = struct.pack('<HHI', 0x07E0, 0x07E0, 0)
    return bytes(header) + red_black + green


def terrain_raw():
    """terrain.raw: a 3 x 2 heightmap of big-endian 16-bit samples (0, 1/4, 1/2 of the range; then the top row)."""
    samples = [0, 16384, 32768, 65535, 49152, 0]
    return struct.pack('>6H', *samples)


def box_collision():
    """A collision model of one triangle, as {archive path: bytes}: its vertices and indices with their headers."""
    return {
        'models/box.model/vertices': struct.pack('<2I9f', 25, 36, 0, 0, 0, 1, 0, 0, 0, 0, 1),
        'models/box.model/indices': struct.pack('<2I3I', 26, 12, 0, 1, 2),
    }


def map_project(*positions, note='', spawns=()):
    """A map project placing the box at each position; note: an editor-only field of the first; spawns: (x, z, team)."""
    placed = []
    for position in positions:
        fields = [
            string('model_name', 'models/box.model'),
            floats('position', *position),
            floats('rotation', 0, 0, 0),
            floats('scale', 1, 1, 1),
        ]
        if note and not placed:
            fields.append(string('editor_note', note))
        placed.append(table('', *fields))
    points = [table('', floats('position', east, 0, north), integer('team', team)) for east, north, team in spawns]
    respawns = [table('server_objects', array('respawn_points', *points))] if spawns else []
    return config(array('collision_objects', *placed), *respawns)


def bake_overlay():
    """overlay/: the bake check's fixed overlay: a map with an editor note and spawns 30 m apart, its map.json."""
    metadata = {'name': 'Fixture map', 'author': 'Vostok Editor tests', 'version': 2}
    project = map_project((1, 2, 3), (4, 0, 4), note='by hand', spawns=[(0, 0, 0), (30, 0, 1)])
    files = {
        'projects/test/map/client_project': project,
        'projects/test/map/map.json': (json.dumps(metadata, indent=1) + '\n').encode(),
        'textures/test/note.txt': b'hi\n',
        **box_collision(),
    }
    return {'overlay/' + path: data for path, data in files.items()}


def fixtures():
    """Every binary fixture: {path relative to this folder: bytes}."""
    files = {
        'sample.binconfig': sample_config(),
        'scene.fbx': fbx_scene(),
        'triangle.gltf': gltf_text(),
        'triangle.glb': glb(),
        'checker.tga': checker_tga(),
        'terrain.raw': terrain_raw(),
    }
    return files


def write_all(folder):
    for name, data in fixtures().items():
        with open(os.path.join(folder, name), 'wb') as out:
            out.write(data)
    os.makedirs(os.path.join(folder, 'game'), exist_ok=True)
    for name, files in game_archives().items():
        archive.write_archive(os.path.join(folder, name), files)
    for name, data in bake_overlay().items():
        os.makedirs(os.path.dirname(os.path.join(folder, name)), exist_ok=True)
        with open(os.path.join(folder, name), 'wb') as out:
            out.write(data)


def fake_game_files():
    """A tiny fake 0.47 game folder and an overlay, as {path relative to the folder they go into: bytes}."""
    # The game: binaries/x86/survarium.exe holding the archive signature check the bake patches, a program file, an
    # updater (never copied) and one archive with a collision model (written by write_fake_game). The overlay: a map
    # project placing that model, and a text file.
    from mapbuild import exepatch

    game = 'Survarium/game/'
    return {
        game + 'binaries/x86/survarium.exe': b'MZ' + bytes(62) + exepatch.SIGNATURE_CHECK_OLD_CLIENT + bytes(16),
        game + 'binaries/x86/survarium_updater.exe': b'updater',
        game + 'configs/system.cfg': b'setting = 1\n',
        'overlay/projects/test/map/client_project': map_project((1, 2, 3)),
        'overlay/textures/test/note.txt': b'hi',
    }


def write_fake_game(folder):
    """Writes the fake game (folder/Survarium/game) and its overlay (folder/overlay) for the editor's --bake-test."""
    for name, data in fake_game_files().items():
        path = os.path.join(folder, *name.split('/'))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as out:
            out.write(data)
    archive.write_archive(os.path.join(folder, 'Survarium', 'game', 'resources.00.db'), box_collision())


if __name__ == '__main__':
    if sys.argv[1:2] == ['--fake-game']:
        write_fake_game(sys.argv[2])
    else:
        write_all(HERE)
