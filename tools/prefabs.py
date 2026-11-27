"""Cuts buildings out of the shipped maps, with what stands around them (sheds, fences, porches, props)."""

# Usage: python prefabs.py --game <game> --out prefabs.json SET [SET ...]
# SET = <project>:<anchor>[,<anchor>...]; an anchor is a model path, or a folder prefix ending in "/" or "_"
# (the models directly under it).
# Many shipped buildings are world-authored: placed at 0 0 0, with the geometry modelled at its spot in the map.
# So everything is measured from the geometry: an anchor's pivot is the centre of its floor plan at its lowest
# point, its footprint the smallest rotated rectangle around the plan (length >= width; "axis" is the long side's
# direction, in radians in the editor's yaw sense). Every other placed model whose geometry centre lies within the
# footprint grown by a margin joins the prefab (other anchors, terrain, far background and trees are left out).
# Objects are stored relative to the pivot with the map's own rotation.

import argparse
import json
import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import binconfig  # noqa: E402
import mapkit  # noqa: E402

# Model path parts that never join a prefab: terrain, background, vegetation, editor helpers.
LEAVE_OUT = (
    'terrain',
    '/background',
    'bkg',
    'bg_',
    'back_plane',
    'black_box',
    'l7back',
    'flora/',
    'flora2/',
    'forest/',
    'tree',
    'editor/',
    'logic/',
    'to_del',
    'character/',
    'dno_',
)


def field(node, name):
    """Returns the value of the child called name in a binconfig node, or None."""
    for child in node.value if isinstance(node.value, list) else []:
        if child.name == name.encode():
            return child.value
    return None


def vector(raw, default):
    """Returns three little-endian floats from raw bytes as a list, or default when raw is too short."""
    return (
        list(struct.unpack('<3f', raw[:12]))
        if isinstance(raw, (bytes, bytearray)) and len(raw) >= 12
        else list(default)
    )


def placed_models(project):
    """Yields every model placed in a shipped map: model path, position p, rotation r and scale s."""
    root = binconfig.load(mapkit.read(f'projects/{project}/client_project'))
    for top in root.value:
        if top.name == b'render_visuals':
            for item in top.value:
                name = field(item, 'model_name')
                if isinstance(name, (bytes, bytearray)):
                    yield {
                        'model': name.rstrip(b'\x00').decode(),
                        'p': vector(field(item, 'position'), (0, 0, 0)),
                        'r': vector(field(item, 'rotation'), (0, 0, 0)),
                        's': vector(field(item, 'scale'), (1, 1, 1)),
                    }


def turn(pos_x, pos_z, yaw):
    """Turns a model-space offset into map space, like the editor's XMMatrixRotationY(-yaw) on row vectors."""
    return pos_x * math.cos(yaw) - pos_z * math.sin(yaw), pos_x * math.sin(yaw) + pos_z * math.cos(yaw)


_PLANS = {}  # cache: model path -> its floor plan


def plan(model):
    """Returns a model's floor plan in model space: (centre x, centre z, floor y, length, width, axis)."""
    # The plan comes from the render mesh's vertices (up to about 1500 per surface).
    if model in _PLANS:
        return _PLANS[model]
    # Collect the vertices of every LOD0 surface: x, z for the plan, the lowest y for the floor.
    points, low = [], 1e9
    data = mapkit.read(f'models/{model}.model/settings')
    root = binconfig.load(data) if data else None
    lods = root.get('lod_hierrarchy.LOD0.surfaces') if root is not None else None
    for surface in [child.text() for child in lods.value] if lods is not None else []:
        mesh = mapkit.read(f'models/{model}.model/render/{surface}/converted_model')
        if not mesh or struct.unpack_from('<I', mesh, 0)[0] != 3:
            continue
        size, count = struct.unpack_from('<2I', mesh, 4)
        stride = (size - 4) // count if count else 0
        for index in range(0, count, max(1, count // 1500)):
            pos_x, pos_y, pos_z = struct.unpack_from('<3f', mesh, 12 + index * stride)
            points.append((pos_x, pos_z))
            low = min(low, pos_y)
    if not points:
        _PLANS[model] = (0, 0, 0, 1, 1, 0)
        return _PLANS[model]
    # Find the rotated rectangle with the smallest area around the points.
    best = None
    for step in range(0, 90, 2):  # smallest-area rectangle over 2 degree steps
        angle = math.radians(step)
        along = [pos_x * math.cos(angle) + pos_z * math.sin(angle) for pos_x, pos_z in points]
        across = [-pos_x * math.sin(angle) + pos_z * math.cos(angle) for pos_x, pos_z in points]
        area = (max(along) - min(along)) * (max(across) - min(across))
        if best is None or area < best[0]:
            best = (area, angle, min(along), max(along), min(across), max(across))
    # Its centre back in model space; the long side becomes the length.
    _, angle, along_min, along_max, across_min, across_max = best
    centre_along, centre_across = (along_min + along_max) / 2, (across_min + across_max) / 2
    centre_x, centre_z = (
        centre_along * math.cos(angle) - centre_across * math.sin(angle),
        centre_along * math.sin(angle) + centre_across * math.cos(angle),
    )
    length, width, axis = along_max - along_min, across_max - across_min, angle
    if width > length:
        length, width, axis = width, length, angle + math.pi / 2
    _PLANS[model] = (centre_x, centre_z, low, length, width, axis)
    return _PLANS[model]


def is_anchor(model, anchors):
    """True if the model matches an anchor: the exact path, or directly inside a folder prefix ending in / or _."""
    for anchor in anchors:
        if anchor.endswith(('/', '_')):
            if model.startswith(anchor) and '/' not in model[len(anchor) :]:
                return True
        elif model == anchor:
            return True
    return False


def main():
    """Reads the command line, cuts the prefabs of every set and writes them to the --out JSON file."""
    parser = argparse.ArgumentParser()
    parser.add_argument('--game', required=True)
    parser.add_argument('--out', required=True)
    parser.add_argument('--margin', type=float, default=5)
    parser.add_argument('sets', nargs='+')
    args = parser.parse_args()
    mapkit.GAME, mapkit.OVERLAY = args.game, os.path.join(os.path.dirname(args.out), '_no_overlay')
    prefabs = []
    for spec in args.sets:
        project, anchors = spec.split(':', 1)
        anchors = anchors.split(',')
        placed = list(placed_models(project))
        for item in placed:  # each placed model's geometry centre in the map
            centre_x, centre_z, low, length, width, _ = plan(item['model'])
            offset_x, offset_z = turn(centre_x * item['s'][0], centre_z * item['s'][2], item['r'][1])
            item['centre'] = (item['p'][0] + offset_x, item['p'][2] + offset_z)
            item['area'] = length * width * item['s'][0] * item['s'][2]
        # Each anchor becomes a prefab: the anchor itself, then every small model near it.
        for item in placed:
            if not is_anchor(item['model'], anchors):
                continue
            centre_x, centre_z, low, length, width, axis = plan(item['model'])
            pivot = (item['centre'][0], item['p'][1] + low * item['s'][1], item['centre'][1])
            reach = math.hypot(length, width) / 2 + args.margin
            objects = [
                {
                    'model': item['model'],
                    'p': [round(item['p'][index] - pivot[index], 3) for index in range(3)],
                    'r': item['r'],
                    's': item['s'],
                    'collision': True,
                }
            ]
            for other in placed:
                if (
                    other is item
                    or is_anchor(other['model'], anchors)
                    or any(part in other['model'] for part in LEAVE_OUT)
                ):
                    continue
                if other['area'] > item['area'] * 0.8:
                    continue  # as big as the house: scenery, not its yard
                if (
                    math.hypot(other['centre'][0] - pivot[0], other['centre'][1] - pivot[2]) > reach
                    or abs(other['p'][1] - pivot[1]) > 12
                ):
                    continue
                objects.append(
                    {
                        'model': other['model'],
                        'p': [round(other['p'][index] - pivot[index], 3) for index in range(3)],
                        'r': other['r'],
                        's': other['s'],
                        'collision': True,
                    }
                )
            prefabs.append(
                {
                    'name': f'{item["model"].split("/")[-1]}@{pivot[0]:.0f},{pivot[2]:.0f}',
                    'source': project,
                    'anchor': item['model'],
                    'length': round(length, 1),
                    'width': round(width, 1),
                    'axis': round(axis + item['r'][1], 4),
                    'reach': round(reach, 1),
                    'source_pivot': [round(value, 2) for value in pivot],
                    'objects': objects,
                }
            )
            print(f'{prefabs[-1]["name"]:<40} {len(objects):>3} objects, {length:.0f} x {width:.0f} m', file=sys.stderr)
    json.dump(prefabs, open(args.out, 'w'), indent=1)
    print(len(prefabs), 'prefabs')


if __name__ == '__main__':
    main()
