"""mapkit: make new maps from the game's own assets, as data. The interface a person or an agent (Claude) uses to
compose a map, compile it into a project, check it and look at it."""

# python -I tools/mapkit.py --game G69 --overlay DIR [--cache DIR] COMMAND: catalog [--out F], sheet FILTER OUT.bmp
# [--cols N], new SPEC --base MAP --name MAP, build SPEC, survey SPEC, check SPEC, shot SPEC OUT_DIR.
# Spec (JSON): name (in the base map's level folder), base (a shipped map), keep ("structures", "terrain" or "all"),
# mode, place [{model, at [x, z] or [x, y, z], yaw, scale} | {line, from, to, spacing} | {scatter [models], area,
# count, min_spacing, seed, scale [lo, hi]}], spawns [{team, at, count, radius, yaw}].
# Coordinates: metres, x east, z north, y up; yaw in degrees about up (0 = the model's own front).

import argparse
import json
import math
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import binconfig as bc
import maps
from mapbuild import validate
from portmap import typical

GAME = OVERLAY = None
EDITOR = None


def is047():
    """True if GAME is a 0.47 game folder (32-bit binaries only)."""
    binaries = os.path.join(GAME, 'binaries')
    return os.path.isdir(os.path.join(binaries, 'x86')) and not os.path.isdir(
        os.path.join(binaries, 'x64')
    )


def game_index():
    """The resource index of the game being edited (0.47 or 0.69)."""
    return maps.index('047' if is047() else '069', GAME)


def vec(node):
    """The floats of a float-vector node, as a list."""
    return list(struct.unpack(f'<{len(node.value) // 4}f', node.value))


def set_floats(node, values):
    """Stores floats in a float-vector node."""
    node.value = struct.pack(f'<{len(values)}f', *values)


def text(game_object, key):
    """The text of an object's string field, or ''."""
    child = game_object.child(key) if game_object.kind() == 0x30 else None
    return child.text() if child is not None else ''


def read(path):
    """A game file (archive path): the overlay's copy if it has one, else the game's."""
    file_path = os.path.join(OVERLAY, *path.split('/'))
    if os.path.exists(file_path):
        return open(file_path, 'rb').read()
    return game_index().read(path)


def write(path, data):
    """Writes a game file (archive path) into the overlay."""
    file_path = os.path.join(OVERLAY, *path.split('/'))
    os.makedirs(os.path.dirname(file_path), exist_ok=True)
    open(file_path, 'wb').write(data)


def find_editor():
    """The path of VostokEditor.exe; exits if there is none."""
    if os.path.exists(os.environ.get('VOSTOK_EXE', '')):
        return os.environ['VOSTOK_EXE']  # set by the editor for its helpers
    for candidate in (
        os.path.join(os.path.dirname(HERE), 'build', 'dev', 'bin', 'VostokEditor.exe'),
        os.path.join(os.path.dirname(HERE), 'VostokEditor.exe'),
    ):
        if os.path.exists(candidate):
            return candidate
    sys.exit('VostokEditor.exe not found (build the editor first: build.bat)')


def editor(*args):
    """Runs VostokEditor.exe on the game and overlay with these arguments; exits on failure."""
    result = subprocess.run(
        [EDITOR, '--game', GAME, '--overlay', OVERLAY, *map(str, args)], capture_output=True, text=True
    )
    if result.returncode:
        sys.exit(f'VostokEditor {args[:3]} failed ({result.returncode})')


_BOUNDS = {}


def bounds(model):
    """(min, max) of the model's LOD0 render mesh in model space (cached)."""
    # LOD0: the most detailed level of detail. A converted_model starts with chunk 3: size, vertex count, vertices
    # (position first); up to 2000 vertices per surface are sampled.
    if model in _BOUNDS:
        return _BOUNDS[model]
    low, high = [1e9] * 3, [-1e9] * 3
    settings = read(f'models/{model}.model/settings')
    surfaces = []
    if settings:
        config = bc.load(settings)
        surface_list = config.get('lod_hierrarchy.LOD0.surfaces')
        surfaces = (
            [child.text() for child in surface_list.value]
            if surface_list is not None
            else [
                child.name.decode()
                for child in (config.child('material_settings').value if config.child('material_settings') else [])
            ]
        )
    for surface in surfaces:
        mesh = read(f'models/{model}.model/render/{surface}/converted_model')
        if not mesh or struct.unpack_from('<I', mesh, 0)[0] != 3:
            continue
        size, vertex_count = struct.unpack_from('<2I', mesh, 4)
        stride = (size - 4) // vertex_count if vertex_count else 0
        for vertex in range(0, vertex_count, max(1, vertex_count // 2000)):
            position = struct.unpack_from('<3f', mesh, 12 + vertex * stride)
            for axis in range(3):
                low[axis] = min(low[axis], position[axis])
                high[axis] = max(high[axis], position[axis])
    _BOUNDS[model] = (low, high) if low[0] < 1e9 else ([-0.5, 0, -0.5], [0.5, 1, 0.5])
    return _BOUNDS[model]


_FLOOR = {}


def floor_level(model):
    """The height (model space) of the largest upward-facing area in the lower 60 % of a building: its floor."""
    if model in _FLOOR:
        return _FLOOR[model]
    low, high = bounds(model)
    bins = {}
    settings = read(f'models/{model}.model/settings')
    config = bc.load(settings) if settings else None
    surface_list = config.get('lod_hierrarchy.LOD0.surfaces') if config is not None else None
    for surface in [surface_entry.text() for surface_entry in surface_list.value] if surface_list is not None else []:
        mesh = read(f'models/{model}.model/render/{surface}/converted_model')
        if not mesh or struct.unpack_from('<I', mesh, 0)[0] != 3:
            continue
        size, vertex_count = struct.unpack_from('<2I', mesh, 4)
        stride = (size - 4) // vertex_count if vertex_count else 0
        # The index chunk follows the vertex chunk; indices are 16 or 32 bit.
        index_offset = 8 + size
        chunk_type, index_size, index_count = struct.unpack_from('<3I', mesh, index_offset)
        index_width = (index_size - 4) // index_count if index_count else 2
        indices = struct.unpack_from(f'<{index_count}{"H" if index_width == 2 else "I"}', mesh, index_offset + 12)
        vertex_at = lambda vertex_index: struct.unpack_from('<3f', mesh, 12 + vertex_index * stride)
        # Add up the area of flat, upward-facing triangles per height (in 0.25 m steps).
        for triangle_start in range(0, index_count - 2, 3):
            corner_a, corner_b, corner_c = (
                vertex_at(indices[triangle_start]),
                vertex_at(indices[triangle_start + 1]),
                vertex_at(indices[triangle_start + 2]),
            )
            edge_u = [corner_b[axis] - corner_a[axis] for axis in range(3)]
            edge_v = [corner_c[axis] - corner_a[axis] for axis in range(3)]
            nx, ny, nz = (
                edge_u[1] * edge_v[2] - edge_u[2] * edge_v[1],
                edge_u[2] * edge_v[0] - edge_u[0] * edge_v[2],
                edge_u[0] * edge_v[1] - edge_u[1] * edge_v[0],
            )
            area = math.sqrt(nx * nx + ny * ny + nz * nz) / 2
            height = (corner_a[1] + corner_b[1] + corner_c[1]) / 3
            if area > 0 and abs(ny) / (2 * area) > 0.95 and height < low[1] + 0.6 * (high[1] - low[1]):
                bins[round(height * 4) / 4] = bins.get(round(height * 4) / 4, 0) + area
    _FLOOR[model] = max(bins, key=bins.get) if bins else low[1]
    return _FLOOR[model]


def catalog(out):
    """Writes a JSON list of every model: uses in shipped maps, levels, collision, size."""
    # Count how often each model is placed in the shipped projects, and in which levels.
    index = game_index()
    models = sorted(
        file_path[len('models/') : -len('.model/settings')]
        for file_path in index.files
        if file_path.startswith('models/') and file_path.endswith('.model/settings')
    )
    use, levels = {}, {}
    for file_path in sorted(
        file_path
        for file_path in index.files
        if file_path.startswith('projects/') and file_path.endswith('/client_project')
    ):
        try:
            record = bc.load(index.read(file_path))
        except Exception:
            continue
        visuals = record.get('render_visuals')
        for visual in visuals.value if visuals is not None else []:
            model = text(visual, 'model_name')
            use[model] = use.get(model, 0) + 1
            levels.setdefault(model, set()).add(file_path.split('/')[1])
    # One row per model (characters skipped).
    rows = []
    for model in models:
        if model.startswith('character/'):
            continue
        model_folder = f'models/{model}.model/'
        low, high = bounds(model) if use.get(model) else (None, None)
        rows.append(
            {
                'model': model,
                'uses': use.get(model, 0),
                'levels': sorted(levels.get(model, ())),
                'collision': model_folder + 'collision/vertices' in index.files
                or model_folder + 'collision/exported_primitives' in index.files,
                'size': [round(high[axis] - low[axis], 2) for axis in range(3)] if low else None,
            }
        )
    json.dump(rows, open(out, 'w'), indent=0)
    print(f'{out}: {len(rows)} models, {sum(1 for record in rows if record["uses"])} used by shipped maps')


class Heights:
    """A heightmap the editor rendered: ground height (and water level) per cell, NaN where there is none."""

    def __init__(self, raw):
        """Loads <raw> (floats), <raw>.json (w, h, x0, z1, cell, ...) and <raw>.water if present."""
        # The JSON: the grid size in cells (w, h), the map edges in metres (x0..x1, z0..z1) and the cell size.
        info = json.load(open(raw + '.json'))
        self.width, self.height, self.cell = info['w'], info['h'], info['cell']
        self.x0, self.x1, self.z0, self.z1 = info['x0'], info['x1'], info['z0'], info['z1']
        raw_bytes = open(raw, 'rb').read()
        self.ground = struct.unpack(f'<{self.width * self.height}f', raw_bytes)
        self.water = (
            struct.unpack(f'<{self.width * self.height}f', open(raw + '.water', 'rb').read())
            if os.path.exists(raw + '.water')
            else None
        )

    def wet(self, pos_x, pos_z, depth=0.2):
        """True if the water surface is more than `depth` above the ground here."""
        # Rows run from z1 (north) southwards; NaN != NaN marks a cell without ground or water.
        if self.water is None:
            return False
        column = math.floor((pos_x - self.x0) / self.cell)
        row = math.floor((self.z1 - pos_z) / self.cell)
        if not (0 <= column < self.width and 0 <= row < self.height):
            return False
        water, ground = self.water[row * self.width + column], self.ground[row * self.width + column]
        return water == water and (ground != ground or water > ground + depth)

    def at(self, pos_x, pos_z):
        """The ground height here, or None outside the map or where there is no ground."""
        column = math.floor((pos_x - self.x0) / self.cell)
        row = math.floor((self.z1 - pos_z) / self.cell)
        if not (0 <= column < self.width and 0 <= row < self.height):
            return None
        height = self.ground[row * self.width + column]
        return None if height != height else height

    def over(self, pos_x, pos_z, half):
        """Highest ground under a footprint (centre + corners; `half` = half extents)."""
        heights = [
            self.at(pos_x + dx, pos_z + dz)
            for dx, dz in ((0, 0), (-half[0], -half[1]), (half[0], -half[1]), (-half[0], half[1]), (half[0], half[1]))
        ]
        heights = [height for height in heights if height is not None]
        return max(heights) if heights else None

    def under(self, pos_x, pos_z, half):
        """Lowest ground under a footprint (centre + corners): objects never float on slopes."""
        heights = [
            self.at(pos_x + dx, pos_z + dz)
            for dx, dz in ((0, 0), (-half[0], -half[1]), (half[0], -half[1]), (-half[0], half[1]), (half[0], half[1]))
        ]
        heights = [height for height in heights if height is not None]
        return min(heights) if heights else None


def heights_of(project, tag):
    """Has the editor render a project's heightmap (0.5 m cells) and loads it."""
    raw = os.path.join(
        os.path.dirname(os.path.abspath(OVERLAY)), '_mapkit', f'{project.replace("/", "_")}_{tag}.raw'
    )  # beside, not in, the overlay (not baked)
    os.makedirs(os.path.dirname(raw), exist_ok=True)
    editor('--shot', project, raw, '--heightmap', 0.5)
    return Heights(raw)


def classify_keep(root, keep):
    """Strips the base map down to what `keep` keeps; returns the removed structures as (model, position)."""
    # Always kept: ground, background, sky, outdoor light, sounds, map edges. "structures" also keeps buildings.
    if keep == 'all':
        return []
    visuals = root.get('render_visuals')
    level = (
        'level/' + root.child('project_name').text().split('_')[-1] + '/'
        if root.child('project_name') is not None
        else 'level/'
    )
    structure = lambda model: model.startswith(('building/', level)) and '/house_details/' not in model
    ground = lambda model: '/terrain/' in model or '/background/' in model
    # Render visuals: ground (and structures) stay; in "terrain" mode the structures are listed as removed.
    removed = [
        (text(scene_object, 'model_name'), vec(scene_object.child('position')))
        for scene_object in visuals.value
        if structure(text(scene_object, 'model_name'))
        and not ground(text(scene_object, 'model_name'))
        and keep == 'terrain'
    ]
    dropped = [
        scene_object
        for scene_object in visuals.value
        if not (
            ground(text(scene_object, 'model_name'))
            or (keep == 'structures' and structure(text(scene_object, 'model_name')))
        )
    ]
    visuals.value = [
        scene_object
        for scene_object in visuals.value
        if ground(text(scene_object, 'model_name'))
        or (keep == 'structures' and structure(text(scene_object, 'model_name')))
    ]
    # collision: drop only the collision of the meshes removed above (same model, same place); collision-only meshes
    # (much of the level's ground physics has no visible mesh of its own) stay, or players fall through the map
    gone = {
        (
            text(scene_object, 'model_name'),
            tuple(round(coordinate, 2) for coordinate in vec(scene_object.child('position'))),
        )
        for scene_object in dropped
    }
    collision = root.get('collision_objects')
    collision.value = [
        scene_object
        for scene_object in collision.value
        if (
            text(scene_object, 'model_name').replace('resources/models/', '').split('.model/')[0],
            tuple(round(coordinate, 2) for coordinate in vec(scene_object.child('position'))),
        )
        not in gone
    ]
    client_objects = root.get('client_objects')

    # Client objects: only environment, sounds, outdoor probes and similar stay.
    def stays(game_object):
        """True for the client objects every new map keeps."""
        object_type, full_name = text(game_object, 'game_object_type'), text(game_object, 'full_name')
        if object_type in (
            'environment',
            'sound_environment',
            'volume_fog',
            'object_sound',
            'vegetation',
            'winner_point',
        ):
            return True  # winner points: the end-of-match scene
        if object_type == 'primitive_geometry':
            return full_name.startswith('sounds/')
        if object_type == 'environment_probe':
            return game_object.child('layer') is None or game_object.child('layer').value == 0  # outdoor probes only
        if object_type == 'collision_geometry':
            return full_name.startswith('logic/radiation')
        return False

    client_objects.value = [scene_object for scene_object in client_objects.value if stays(scene_object)]
    # Server object lists are emptied, except logic objects and the radiation damage zones.
    server_objects = root.get('server_objects')
    for lst in server_objects.value:
        list_name = lst.name.decode()
        if lst.kind() != 0x40 or list_name == 'logic_objects':
            continue
        if list_name == 'damage_zones':
            lst.value = [
                scene_object
                for scene_object in lst.value
                if text(scene_object, 'full_name').startswith('logic/radiation')
            ]
        else:
            lst.value = []
    return removed


def guid():
    """A new random guid_path in the game's format, marked as made by mapkit."""
    return (
        '<mapkit>-<'
        + ''.join(random.choice('0123456789abcdef') for _ in range(8))
        + '>-<'
        + '-'.join(''.join(random.choice('0123456789abcdef') for _ in range(length)) for length in (8, 4, 4, 4, 12))
        + '>'
    )


def expand(spec):
    """The spec's "place" entries as single models: [(model, x, z, yaw, scale, y or None, collision)]."""
    out = []
    for entry in spec.get('place', []):
        if 'model' in entry:
            out.append(
                (
                    entry['model'],
                    entry['at'][0],
                    entry['at'][-1],
                    entry.get('yaw', 0),
                    entry.get('scale', 1),
                    entry['at'][1] if len(entry['at']) == 3 else entry.get('y'),
                    entry.get('collision', True),
                )
            )
        elif 'line' in entry:
            (x0, z0), (x1, z1) = entry['from'], entry['to']
            length = math.hypot(x1 - x0, z1 - z0)
            steps = max(1, int(length / entry.get('spacing', 3)))
            yaw = math.degrees(math.atan2(-(x1 - x0), z1 - z0)) + entry.get('yaw', 0)  # the model's +z along the line
            for step in range(steps + 1 if entry.get('ends', True) else steps):
                fraction = step / steps
                out.append(
                    (
                        entry['line'],
                        x0 + (x1 - x0) * fraction,
                        z0 + (z1 - z0) * fraction,
                        yaw,
                        entry.get('scale', 1),
                        None,
                        entry.get('collision', True),
                    )
                )
        elif 'scatter' in entry:
            rnd = random.Random(entry.get('seed', 1))
            (ax, az), (bx, bz) = entry['area']
            points = []
            models = entry['scatter'] if isinstance(entry['scatter'], list) else [entry['scatter']]
            for _ in range(entry.get('count', 10) * 30):
                if len(points) >= entry.get('count', 10):
                    break
                pos_x, pos_z = rnd.uniform(min(ax, bx), max(ax, bx)), rnd.uniform(min(az, bz), max(az, bz))
                if all(math.hypot(pos_x - px, pos_z - pz) >= entry.get('min_spacing', 3) for px, pz in points):
                    points.append((pos_x, pos_z))
                    lo, hi = entry.get('scale', [1, 1])
                    out.append(
                        (
                            rnd.choice(models),
                            pos_x,
                            pos_z,
                            rnd.uniform(0, 360),
                            rnd.uniform(lo, hi),
                            None,
                            entry.get('collision', True),
                        )
                    )
    return out


def walkable(root, name, spec, ground, log):
    """Gives the map its own walker collision; returns the map rectangle (X0, X1, Z0, Z1)."""
    # Characters walk on walker collision, which the level only has inside its original play area. A map elsewhere
    # gets its own: the terrain's collision triangles inside the map rectangle (> 50 deg slopes: dont_walk) plus
    # 5 m walls along the rectangle (the map limit). Written as models/mapkit/<map>_walk.model/walker_collision.
    # The map rectangle: around the placed lines (or models), else around everything placed and the spawns.
    points = []
    for entry in spec.get('place', []):
        if 'line' in entry:
            points += [entry['from'], entry['to']]
        elif 'at' in entry and 'line' not in json.dumps(spec.get('place', [])):
            points.append(entry['at'])
    if not points:
        points = [entry['at'] for entry in spec.get('place', []) if 'at' in entry] + [
            spawn['at'] for spawn in spec.get('spawns', [])
        ]
    x0, x1 = min(point[0] for point in points), max(point[0] for point in points)
    z0, z1 = min(point[-1] for point in points), max(point[-1] for point in points)
    margin = 1.5
    X0, X1, Z0, Z1 = x0 - margin, x1 + margin, z0 - margin, z1 + margin
    # Collect the terrain collision triangles near the rectangle; steep ones are flagged dont_walk (1).
    vertices, indices, face_flags = [], [], []
    for collision_object in root.get('collision_objects').value:
        model_name = text(collision_object, 'model_name')
        if '/terrain/' not in model_name or not model_name.endswith('/collision'):
            continue
        base = model_name.replace('resources/', '', 1)
        vertex_file, index_file = read(base + '/vertices'), read(base + '/indices')
        if not vertex_file or not index_file:
            continue
        positions = struct.unpack_from(f'<{(len(vertex_file) - 8) // 4}f', vertex_file, 8)
        index_list = struct.unpack_from(f'<{(len(index_file) - 8) // 4}I', index_file, 8)
        offset = vec(collision_object.child('position'))
        for triangle_start in range(0, len(index_list) - 2, 3):
            triangle = [
                (
                    positions[3 * index] + offset[0],
                    positions[3 * index + 1] + offset[1],
                    positions[3 * index + 2] + offset[2],
                )
                for index in index_list[triangle_start : triangle_start + 3]
            ]
            cx = sum(vertex[0] for vertex in triangle) / 3
            cz = sum(vertex[2] for vertex in triangle) / 3
            if not (X0 - 4 <= cx <= X1 + 4 and Z0 - 4 <= cz <= Z1 + 4):
                continue
            edge_u = [triangle[1][axis] - triangle[0][axis] for axis in range(3)]
            edge_w = [triangle[2][axis] - triangle[0][axis] for axis in range(3)]
            nx, ny, nz = (
                edge_u[1] * edge_w[2] - edge_u[2] * edge_w[1],
                edge_u[2] * edge_w[0] - edge_u[0] * edge_w[2],
                edge_u[0] * edge_w[1] - edge_u[1] * edge_w[0],
            )
            normal_length = math.sqrt(nx * nx + ny * ny + nz * nz) or 1
            indices += [len(vertices), len(vertices) + 1, len(vertices) + 2]
            vertices += triangle
            face_flags.append(0 if abs(ny) / normal_length > 0.64 else 1)
    floor = len(face_flags)

    def wall(start, end):
        """Adds a vertical quad from 2 m below to 5 m above the ground, both sides, flagged dont_walk."""
        ga = ground.at(*start) or 0
        gb = ground.at(*end) or 0
        quad = [
            (start[0], ga - 2, start[1]),
            (end[0], gb - 2, end[1]),
            (end[0], gb + 5, end[1]),
            (start[0], ga + 5, start[1]),
        ]
        first = len(vertices)
        vertices.extend(quad)
        indices.extend(
            [
                first,
                first + 1,
                first + 2,
                first,
                first + 2,
                first + 3,
                first,
                first + 2,
                first + 1,
                first,
                first + 3,
                first + 2,
            ]
        )
        face_flags.extend([1, 1, 1, 1])

    # Walls around the rectangle, in segments of about 6 m.
    corners = [(X0, Z0), (X1, Z0), (X1, Z1), (X0, Z1)]
    for index in range(4):
        start, end = corners[index], corners[(index + 1) % 4]
        length = math.hypot(end[0] - start[0], end[1] - start[1])
        segment_count = max(1, int(length / 6))
        for segment in range(segment_count):
            wall(
                (
                    start[0] + (end[0] - start[0]) * segment / segment_count,
                    start[1] + (end[1] - start[1]) * segment / segment_count,
                ),
                (
                    start[0] + (end[0] - start[0]) * (segment + 1) / segment_count,
                    start[1] + (end[1] - start[1]) * (segment + 1) / segment_count,
                ),
            )
    # Write the model files (chunks 25 vertices, 26 indices, 27 face type names, 28 face types) and place it.
    model = f'mapkit/{name.replace("/", "_")}_walk'
    folder = f'models/{model}.model/walker_collision/'
    vertex_bytes = struct.pack(f'<{len(vertices) * 3}f', *[coordinate for vertex in vertices for coordinate in vertex])
    index_bytes = struct.pack(f'<{len(indices)}I', *indices)
    write(folder + 'vertices', struct.pack('<2I', 25, len(vertex_bytes)) + vertex_bytes)
    write(folder + 'indices', struct.pack('<2I', 26, len(index_bytes)) + index_bytes)
    names = struct.pack('<H', 2) + b'walk\0dont_walk\0'
    face_bytes = struct.pack(f'<{len(face_flags)}H', *face_flags)
    write(
        folder + 'face_data',
        struct.pack('<2I', 27, len(names)) + names + struct.pack('<2I', 28, len(face_bytes)) + face_bytes,
    )
    tmpl = typical(
        [
            collision_object
            for collision_object in root.get('collision_objects').value
            if text(collision_object, 'model_name').endswith('/walker_collision')
        ]
    )
    walker = tmpl.copy()
    walker.child('model_name').set_text(f'resources/models/{model}.model/walker_collision')
    set_floats(walker.child('position'), [0.0, 0.0, 0.0])
    set_floats(walker.child('rotation'), [0.0, 0.0, 0.0])
    set_floats(walker.child('scale'), [1.0, 1.0, 1.0])
    root.get('collision_objects').value.append(walker)
    log(
        f'  walkable ground: {floor} terrain faces in x {X0:.0f}..{X1:.0f}, z {Z0:.0f}..{Z1:.0f} + {len(face_flags) - floor} wall faces ({model})'
    )
    return X0, X1, Z0, Z1


def patrols(root, tmpl, rect, spec, ok, log):
    """Replaces the patrol graphs (bot routes) with routes across the new map."""
    # Bots need patrol graphs (the match server crashes assigning a bot's patrol path when its team has none).
    # Per team: a ring inside the map limit, a route spawn -> centre -> enemy spawn and back, and a zigzag across
    # the field. Waypoints on blocked spots (water, structures) are dropped; the bots path-find between the rest.
    # `ok(x, z)` gives a waypoint's ground height, or None where it is blocked.
    X0, X1, Z0, Z1 = rect
    margin = 6
    x0, x1, z0, z1 = X0 + margin, X1 - margin, Z0 + margin, Z1 - margin

    def line(start, end, step=10):
        """Points every `step` metres from start towards end (end itself left out)."""
        steps = max(1, int(math.hypot(end[0] - start[0], end[1] - start[1]) / step))
        return [
            (start[0] + (end[0] - start[0]) * step_index / steps, start[1] + (end[1] - start[1]) * step_index / steps)
            for step_index in range(steps)
        ]

    ring = line((x0, z0), (x1, z0)) + line((x1, z0), (x1, z1)) + line((x1, z1), (x0, z1)) + line((x0, z1), (x0, z0))
    centre = ((x0 + x1) / 2, (z0 + z1) / 2)
    spawn_at = {spawn['team']: tuple(spawn['at']) for spawn in spec.get('spawns', [])}
    zig = []
    for index in range(4):
        pos_z = z0 + (z1 - z0) * index / 3
        zig += line((x0, pos_z), (x1, pos_z)) if index % 2 == 0 else line((x1, pos_z), (x0, pos_z))
    zig += line(zig[-1], zig[0])
    # the mode's bot logic looks its paths up by name (an unknown name -> a bad graph pointer -> a server crash):
    # keep every base graph's name and team, give each one of the routes (rotated so the bots spread out)
    pg = root.get('server_objects.patrol_graphs')
    pg.value = []
    team_counts = {}
    for base_g in tmpl:
        team = base_g.child('team_id').value
        index = team_counts[team] = team_counts.get(team, -1) + 1
        own, enemy = spawn_at.get(team, centre), spawn_at.get(1 - team, centre)
        routes = [
            ring if team == 0 else ring[::-1],
            line(own, centre) + line(centre, enemy) + line(enemy, centre) + line(centre, own),
            zig if team == 0 else zig[::-1],
        ]
        points = [(pos_x, pos_z) for pos_x, pos_z in routes[index % 3] if ok(pos_x, pos_z) is not None]
        if len(points) < 3:
            points = [(pos_x, pos_z) for pos_x, pos_z in ring if ok(pos_x, pos_z) is not None]
        rotation = (index // 3) * len(points) // 3
        points = points[rotation:] + points[:rotation]
        graph = base_g.copy()
        graph.child('guid').set_text(guid())
        edge_template, vertex_template = graph.child('edges').value[0], graph.child('vertices').value[0]
        vertex_nodes = []
        for pos_x, pos_z in points:
            vertex = vertex_template.copy()
            set_floats(vertex.child('position'), [pos_x, ok(pos_x, pos_z), pos_z])
            vertex_nodes.append(vertex)
        edge_nodes = []
        for point_index in range(len(points)):
            edge = edge_template.copy()
            edge.child('p0').value = point_index
            edge.child('p1').value = (point_index + 1) % len(points)
            edge_nodes.append(edge)
        graph.child('vertices').value = vertex_nodes
        graph.child('edges').value = edge_nodes
        pg.value.append(graph)
    log(
        f'  patrol graphs: {len(pg.value)} ('
        + ', '.join(f'{len(graph.child("vertices").value)} pts' for graph in pg.value)
        + ')'
    )


def build(spec, log=print):
    """Compiles a spec into the overlay (project, walker collision, mode config); returns the project root."""
    # Load the base map and keep one typical object of each kind to copy from.
    name, base = spec['name'], spec['base']
    if name.split('/')[0] != base.split('/')[0]:
        sys.exit('the new map must be in the base map\'s level folder (same terrain / loading data)')
    root = bc.load(read(f'projects/{base}/client_project'))
    tmpl = {
        'visual': typical(root.get('render_visuals').value),
        'collision': typical(
            [entry for entry in root.get('collision_objects').value if text(entry, 'model_name').endswith('/collision')]
        ),
        'walker': typical(
            [
                entry
                for entry in root.get('collision_objects').value
                if text(entry, 'model_name').endswith('/walker_collision')
            ]
            or root.get('collision_objects').value
        ),
        'respawn': typical(root.get('server_objects.respawn_points').value),
    }
    patrol_templates = [graph.copy() for graph in root.get('server_objects.patrol_graphs').value]
    # Two heightmaps: the bare ground (to stand things on) and the ground with what the base keeps (to see what is
    # occupied). The editor renders them from projects written into the overlay for that.
    removed = classify_keep(root, spec.get('keep', 'structures'))
    bare = root.copy()
    classify_keep(bare, 'terrain')
    write(f'projects/{name}/client_project', bc.dump(bare))  # the bare ground, for snapping
    ground = heights_of(name, 'ground')
    write(f'projects/{name}/client_project', bc.dump(root))  # what the base keeps, for occupied spots
    occupied = heights_of(name, 'kept')
    # Place the models: find their height, skip spots in water or already occupied, add visual and collision.
    placed, skipped, blocked = 0, [], []
    for model, pos_x, pos_z, yaw, scale, pos_y, has_collision in expand(spec):
        if not read(f'models/{model}.model/settings'):
            skipped.append(model)
            continue
        low, high = bounds(model)
        if pos_y is None:
            hx, hz = (high[0] - low[0]) * scale / 2 * 0.8, (high[2] - low[2]) * scale / 2 * 0.8
            ground_y = ground.under(pos_x, pos_z, (hx, hz))
            if ground_y is None:
                skipped.append(f'{model} at ({pos_x:.0f}, {pos_z:.0f}): outside the ground')
                continue
            if any(
                ground.wet(pos_x + dx, pos_z + dz) for dx, dz in ((0, 0), (-hx, -hz), (hx, hz), (-hx, hz), (hx, -hz))
            ):
                skipped.append(f'{model} at ({pos_x:.0f}, {pos_z:.0f}): in water')
                continue
            # occupied: at some footprint point, something kept stands above the bare ground there (not just the slope)
            footprint = ((0, 0), (-hx, -hz), (hx, hz), (-hx, hz), (hx, -hz), (0, hz), (0, -hz), (hx, 0), (-hx, 0))
            over = max(
                (
                    (occupied.at(pos_x + dx, pos_z + dz) or -1e9) - (ground.at(pos_x + dx, pos_z + dz) or 1e9)
                    for dx, dz in footprint
                ),
                default=0,
            )
            if over > 1.2:
                skipped.append(
                    f'{model} at ({pos_x:.0f}, {pos_z:.0f}): occupied by a kept structure ({over:.1f} m high)'
                )
                continue
            # buildings (> 3 m tall) stand on their floor (foundations / cellars below it go into the ground);
            # smaller models sit on their lowest point
            pos_y = ground_y - (floor_level(model) if high[1] - low[1] > 3 else low[1]) * scale
        # the model's own footprint centre lands on `at` (some level models are authored away from their origin)
        cx, cz = (low[0] + high[0]) / 2 * scale, (low[2] + high[2]) / 2 * scale
        yaw_radians = math.radians(yaw)
        pos_x -= cx * math.cos(yaw_radians) - cz * math.sin(yaw_radians)
        pos_z -= cx * math.sin(yaw_radians) + cz * math.cos(yaw_radians)  # engine: local * Ry(-yaw)
        pos, rot, sc = [pos_x, pos_y, pos_z], [0.0, math.radians(yaw), 0.0], [scale] * 3
        visual = tmpl['visual'].copy()
        visual.child('model_name').set_text(model)
        set_floats(visual.child('position'), pos)
        set_floats(visual.child('rotation'), rot)
        set_floats(visual.child('scale'), sc)
        root.get('render_visuals').value.append(visual)
        placed += 1
        # A solid model's footprint (centre, yaw, half extents + 1 m) keeps bot waypoints out.
        if (
            has_collision and high[1] - low[1] > 1
        ):
            blocked.append(
                (
                    pos_x + cx * math.cos(yaw_radians) - cz * math.sin(yaw_radians),
                    pos_z + cx * math.sin(yaw_radians) + cz * math.cos(yaw_radians),
                    yaw_radians,
                    (high[0] - low[0]) * scale / 2 + 1,
                    (high[2] - low[2]) * scale / 2 + 1,
                )
            )
        if has_collision:
            for kind, template in (('collision', tmpl['collision']), ('walker_collision', tmpl['walker'])):
                if template is None:
                    continue
                files = [
                    file_path
                    for file_path in (
                        f'models/{model}.model/{kind}/vertices',
                        f'models/{model}.model/{kind}/exported_primitives',
                    )
                ]
                if not any(read(file_path) for file_path in files):
                    continue
                collision = template.copy()
                collision.child('model_name').set_text(f'resources/models/{model}.model/{kind}')
                set_floats(collision.child('position'), pos)
                set_floats(collision.child('rotation'), rot)
                set_floats(collision.child('scale'), sc)
                root.get('collision_objects').value.append(collision)
    # Spawn points: `count` per spawn entry on a circle of `radius` (the first one in the centre).
    respawns = root.get('server_objects.respawn_points')
    pid = 0
    for entry in spec.get('spawns', []):
        count, radius = entry.get('count', 8), entry.get('radius', 5)
        for point_index in range(count):
            yaw_radians = 2 * math.pi * point_index / count
            pos_x, pos_z = (
                entry['at'][0] + radius * math.cos(yaw_radians) * (point_index > 0),
                entry['at'][-1] + radius * math.sin(yaw_radians) * (point_index > 0),
            )
            ground_y = ground.at(pos_x, pos_z)
            occupied_y = occupied.at(pos_x, pos_z)
            if ground_y is not None and occupied_y is not None and occupied_y > ground_y + 1.2:
                skipped.append(f'spawn at ({pos_x:.0f}, {pos_z:.0f}): inside a kept structure')
                continue
            if ground_y is None or ground.wet(pos_x, pos_z):
                skipped.append(
                    f'spawn at ({pos_x:.0f}, {pos_z:.0f}): '
                    + ('in water' if ground_y is not None else 'outside the ground')
                )
                continue
            point = tmpl['respawn'].copy()
            set_floats(point.child('position'), [pos_x, ground_y + 0.05, pos_z])
            set_floats(point.child('rotation'), [0.0, math.radians(entry.get('yaw', 0)), 0.0])
            point.child('team').value = entry['team']
            point.child('point_id').value = pid
            pid += 1
            if point.child('guid_path') is not None:
                point.child('guid_path').set_text(guid())
            if point.child('use_for_first_respawn') is not None:
                point.child('use_for_first_respawn').value = 1
            respawns.value.append(point)
    # Walker collision and bot routes for the new play area.
    if spec.get('walkable', True):
        rect = walkable(root, name, spec, ground, log)

        def ok(pos_x, pos_z):
            """Ground height for a waypoint here, or None if it is blocked."""
            ground_y, occupied_y = ground.at(pos_x, pos_z), occupied.at(pos_x, pos_z)
            if ground_y is None or ground.wet(pos_x, pos_z) or (occupied_y is not None and occupied_y > ground_y + 1.2):
                return None
            for bx, bz, yaw_radians, hx, hz in blocked:  # world -> model local: inverse of local * Ry(-yaw) above
                dx, dz = pos_x - bx, pos_z - bz
                if (
                    abs(dx * math.cos(yaw_radians) + dz * math.sin(yaw_radians)) < hx
                    and abs(-dx * math.sin(yaw_radians) + dz * math.cos(yaw_radians)) < hz
                ):
                    return None
            return ground_y

        if patrol_templates:
            patrols(root, patrol_templates, rect, spec, ok, log)
    if spec.get('camera') and root.child('camera') is not None:
        pos_x, pos_z = spec['camera']['at'][0], spec['camera']['at'][-1]
        ground_y = ground.at(pos_x, pos_z) or 0
        set_floats(root.get('camera.position'), [pos_x, ground_y + spec['camera'].get('height', 30), pos_z])
    # Write the project and its mode config, and register the mode config in game_maps.options.
    write(f'projects/{name}/client_project', bc.dump(root))
    level, variant = name.split('/')
    base_level, base_variant = base.split('/')
    mode_src = read(f'gameplay/game_modes/{base_level}_{base_variant}.options')
    if mode_src:
        mode_config = bc.load(mode_src)
        map_name = mode_config.get('mode.match_making_params.map_name')
        if map_name is not None:
            map_name.set_text(name)
        write(f'gameplay/game_modes/{level}_{variant}.options', bc.dump(mode_config))
        # the game finds maps through gameplay/game_maps.options ([{config_name: "<map>.options"}]):
        # register the new one
        game_maps = bc.load(read('gameplay/game_maps.options'))
        map_list = game_maps.child('game_maps')
        config_name = f'{level}_{variant}.options'
        if not any(
            map_entry.get('config_name') is not None and map_entry.get('config_name').text() == config_name
            for map_entry in map_list.value
        ):
            map_entry = map_list.value[0].copy()
            map_entry.child('config_name').set_text(config_name)
            map_list.value.append(map_entry)
            write('gameplay/game_maps.options', bc.dump(game_maps))
    log(
        f'{name}: base {base} ({spec.get("keep", "terrain")}), {placed} models placed, {pid} spawns, '
        f'{len(root.get("collision_objects").value)} collision objects; mode config '
        + ('from ' + base_variant if mode_src else 'none')
    )
    for entry in skipped[:20]:
        log('  skipped: ' + entry)
    for removed_model, removed_position in removed:
        log(
            f'  removed structure {removed_model} at ({removed_position[0]:.0f}, {removed_position[2]:.0f}): its terrain cut-out shows unless something covers it'
        )
    return root


def check(spec, log=print):
    """Checks a built map (spawns, reachability, floating objects); logs and returns the issues."""
    name = spec['name']
    root = bc.load(read(f'projects/{name}/client_project'))
    full = heights_of(name, 'full')
    issues = []
    spawns = validate.team_spawns(root)
    for (pos_x, pos_y, pos_z), team in spawns:  # slope and clearance at each spawn
        heights = [full.at(pos_x + dx, pos_z + dz) for dx, dz in ((1, 0), (-1, 0), (0, 1), (0, -1))]
        if None in heights:
            issues.append(f'spawn team {team} at ({pos_x:.0f}, {pos_z:.0f}): at the map edge')
            continue
        slope = math.degrees(math.atan(max(abs(heights[0] - heights[1]), abs(heights[2] - heights[3])) / 2))
        top = full.at(pos_x, pos_z)
        if full.wet(pos_x, pos_z):
            issues.append(f'spawn team {team} at ({pos_x:.0f}, {pos_z:.0f}): in water')
            continue
        if top is not None and top > pos_y + 0.6:
            issues.append(
                f'spawn team {team} at ({pos_x:.0f}, {pos_z:.0f}): something {top - pos_y:.1f} m above it (inside an object?)'
            )
        elif slope > 30:
            issues.append(f'spawn team {team} at ({pos_x:.0f}, {pos_z:.0f}): ground slope {slope:.0f} deg')
    # reachability over the walkable surface (steps <= 0.6 m between 1 m cells, outdoors): a flood fill from
    # each team's first spawn over a grid of every `step`-th heightmap cell
    step = 2

    def cell(pos_x, pos_z):
        """The grid cell (column, row) of a position."""
        return (int((pos_x - full.x0) / full.cell) // step, int((full.z1 - pos_z) / full.cell) // step)

    grid_width, grid_height = full.width // step, full.height // step

    def hgt(column, row):
        """The ground height of a grid cell, or None for no ground or deep water."""
        index = (row * step) * full.width + column * step
        height = full.ground[index]
        if (
            full.water is not None
            and full.water[index] == full.water[index]
            and (height != height or full.water[index] > height + 0.5)
        ):
            return None  # deep water
        return None if height != height else height

    for team in (0, 1):
        starts = [cell(pos_x, pos_z) for (pos_x, pos_y, pos_z), spawn_team in spawns if spawn_team == team]
        if not starts:
            issues.append(f'team {team} has no spawns')
            continue
        seen, todo = set(starts[:1]), [starts[0]]
        while todo:
            column, row = todo.pop()
            h0 = hgt(column, row)
            for dc, dr in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                neighbour = (column + dc, row + dr)
                if neighbour in seen or not (0 <= neighbour[0] < grid_width and 0 <= neighbour[1] < grid_height):
                    continue
                h1 = hgt(*neighbour)
                if h0 is None or h1 is None or abs(h1 - h0) > 0.6:
                    continue  # a 0.6 m step per metre
                seen.add(neighbour)
                todo.append(neighbour)
        other = [cell(pos_x, pos_z) for (pos_x, pos_y, pos_z), spawn_team in spawns if spawn_team != team]
        unreach = sum(1 for spawn_cell in starts + other if spawn_cell not in seen)
        if unreach:
            issues.append(
                f'from team {team}\'s first spawn, {unreach} spawns are not reachable on foot (outdoor surface)'
            )
    too_close = validate.teams_too_close(spawns)  # the bake's validator runs the same rule
    if too_close:
        issues.append(too_close)
    for visual in root.get('render_visuals').value:  # floating placed objects
        model = text(visual, 'model_name')
        if '/terrain/' in model or '/background/' in model:
            continue
        pos_x, pos_y, pos_z = vec(visual.child('position'))
        low, high = bounds(model)
        scale_y = vec(visual.child('scale'))[1]
        yaw = vec(visual.child('rotation'))[1]
        cx, cz = (
            (low[0] + high[0]) / 2 * scale_y,
            (low[2] + high[2]) / 2 * scale_y,
        )  # under the geometry, not the origin
        pos_x, pos_z = pos_x + cx * math.cos(yaw) - cz * math.sin(yaw), pos_z + cx * math.sin(yaw) + cz * math.cos(yaw)
        ground_y = full.at(pos_x, pos_z)
        if (
            ground_y is not None
            and pos_y + low[1] * scale_y > ground_y + 1.0
            and ground_y < pos_y + high[1] * scale_y - 0.5
        ):
            issues.append(f'{model} at ({pos_x:.0f}, {pos_z:.0f}): floats {pos_y + low[1] * scale_y - ground_y:.1f} m')
    log(f'{name}: {len(spawns)} spawns, {len(issues)} issues')
    for issue in issues[:60]:
        log('  ' + issue)
    return issues


def survey(spec, log=print):
    """Logs a table of 20 m blocks of the base terrain: height range (lower = flatter), W = water, - = no ground."""
    # Builds the spec without models or spawns to get the bare ground of its base map. It builds into a copy of the
    # overlay, so a map already built under the spec's name keeps its files.
    global OVERLAY
    real_overlay = OVERLAY
    with tempfile.TemporaryDirectory() as temp_folder:
        OVERLAY = os.path.join(temp_folder, 'overlay')
        if os.path.isdir(real_overlay):
            shutil.copytree(real_overlay, OVERLAY)
        try:
            # No walker collision: it is made around the placed models and spawns, and there are none.
            empty_spec = dict(spec, place=[], spawns=[], walkable=False)
            build(empty_spec, log=lambda message: None)
            heights = heights_of(spec['name'], 'ground')
        finally:
            OVERLAY = real_overlay
    xs = range(int(heights.x0 + 20) // 20 * 20, int(heights.x1 - 20), 20)
    zs = range(int(heights.z1 - 20) // 20 * 20, int(heights.z0 + 20), -20)
    log('height range (m) per 20 m block; rows z (north on top), columns x; W water, - none')
    log('   z/x ' + ' '.join(f'{pos_x:5d}' for pos_x in xs))
    for pos_z in zs:
        row = []
        for pos_x in xs:
            pts = [(pos_x + dx, pos_z - dz) for dx in range(0, 20, 4) for dz in range(0, 20, 4)]
            if any(heights.wet(*point) for point in pts):
                row.append('    W')
                continue
            hs = [height for height in (heights.at(*point) for point in pts) if height is not None]
            row.append(f'{max(hs) - min(hs):5.1f}' if len(hs) > 10 else '    -')
        log(f'{pos_z:6d} ' + ' '.join(row))


def shot(spec, out_dir):
    """Has the editor take a top-down shot around the spawns and a view from each team's first spawn."""
    name = spec['name']
    os.makedirs(out_dir, exist_ok=True)
    root = bc.load(read(f'projects/{name}/client_project'))
    spawns = [
        (vec(game_object.child('position')), game_object.child('team').value)
        for game_object in root.get('server_objects.respawn_points').value
    ]
    points = [position for position, _ in spawns] or [
        vec(game_object.child('position')) for game_object in root.get('render_visuals').value[-20:]
    ]
    cx = sum(position[0] for position in points) / len(points)
    cz = sum(position[2] for position in points) / len(points)
    size = max(80, max(max(abs(position[0] - cx), abs(position[2] - cz)) for position in points) * 2.6)
    editor('--shot', name, os.path.join(out_dir, 'top.bmp'), '--top', cx, cz, size)
    for team in (0, 1):
        team_spawns = [position for position, spawn_team in spawns if spawn_team == team]
        if not team_spawns:
            continue
        pos_x, pos_y, pos_z = team_spawns[0]
        yaw = math.atan2(cx - pos_x, cz - pos_z)
        editor('--shot', name, os.path.join(out_dir, f'team{team}.bmp'), '--cam', pos_x, pos_y + 1.7, pos_z, yaw, -0.05)
    print(f'{out_dir}: top.bmp (centre {cx:.0f}, {cz:.0f}, {size:.0f} m wide), team0.bmp, team1.bmp')


def main():
    """Reads the command line and runs one command."""
    global GAME, OVERLAY, EDITOR
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--game', required=True)
    parser.add_argument('--overlay', required=True)
    parser.add_argument('--cache')
    parser.add_argument('command')
    parser.add_argument('args', nargs='*')
    parser.add_argument('--out')
    parser.add_argument('--cols', type=int, default=8)
    parser.add_argument('--base')
    parser.add_argument('--name')
    options = parser.parse_args()
    GAME, OVERLAY, EDITOR = options.game, options.overlay, find_editor()
    if options.cache:
        maps.resindex.CACHE = options.cache
    if options.command == 'catalog':
        catalog(options.out or os.path.join(OVERLAY, '_mapkit', 'catalog.json'))
        return
    if options.command == 'sheet':
        name_filter, out = options.args
        names = sorted(
            file_path[len('models/') : -len('.model/settings')]
            for file_path in game_index().files
            if file_path.startswith('models/') and file_path.endswith('.model/settings') and name_filter in file_path
        )
        list_file = out + '.txt'
        open(list_file, 'w').write('\n'.join(names[:400]))
        editor('--contact', list_file, out, '--cols', options.cols)
        print(f'{out}: {min(len(names), 400)} of {len(names)} models (index = line in {list_file})')
        return
    if options.command == 'new':
        spec = {
            'name': options.name,
            'base': options.base,
            'keep': 'structures',
            'mode': options.base.split('_')[-1],
            'place': [],
            'spawns': [],
        }
        json.dump(spec, open(options.args[0], 'w'), indent=1)
        print(options.args[0])
        return
    spec = json.load(open(options.args[0]))
    if options.command == 'build':
        build(spec)
    elif options.command == 'check':
        check(spec)
    elif options.command == 'survey':
        survey(spec)
    elif options.command == 'shot':
        shot(spec, options.args[1])
    else:
        parser.error('unknown command')


if __name__ == '__main__':
    main()
