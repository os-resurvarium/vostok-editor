"""Exports an Unreal Engine 5 level for the Vostok Editor's Import asset window."""

# Run it inside the Unreal editor (Tools > Execute Python Script) with the level open; it needs the Python Editor
# Script Plugin and the glTF Exporter plugin. It writes one folder, <project>/Saved/vostok_export, holding:
#   scene.glb: every actor except landscapes (static meshes, foliage instances), through Unreal's own glTF exporter;
#              import it on the Scene tab with scale 1.
#   height_<n>.png + terrain_<n>.json: each landscape's heightmap and description, for the Terrain tab; one weight
#              map per paint layer when Unreal exports them. Layer textures are filled in by hand, because the
#              landscape material decides them.
# Frame: the editor imports in glTF's frame. AXES says how Unreal's glTF exporter maps Unreal's axes (x forward,
# y right, z up, centimetres) into glTF (right-handed, y up, metres). Check it on the first export: an actor at Unreal (1000, 0, 0) must land 10 m along the glTF axis that AXES names
# for Unreal x, and the landscape must sit under the scene's buildings; if not, change AXES (the terrain's transpose
# follows it).

import json
import os
import struct

import unreal

AXES = ('y', 'z', 'x')  # glTF x, y, z = Unreal y, z, x (as Unreal's glTF exporter does it)
CENTIMETRES = 0.01  # metres per Unreal unit


def to_gltf(point):
    """Returns an Unreal location (cm) in the editor's import frame (glTF axes, metres)."""
    axis = {'x': point.x, 'y': point.y, 'z': point.z}
    return [axis[name] * CENTIMETRES for name in AXES]


def png_size(path):
    """Returns a PNG picture's (width, height), read from its header."""
    with open(path, 'rb') as picture:
        header = picture.read(24)
    return struct.unpack('>II', header[16:24])


def export_scene(folder, world, report):
    """Writes every actor except landscapes to scene.glb."""
    actors = [
        actor
        for actor in unreal.EditorLevelLibrary.get_all_level_actors()
        if not isinstance(actor, unreal.LandscapeProxy)
    ]
    options = unreal.GLTFExportOptions()
    path = os.path.join(folder, 'scene.glb')
    unreal.GLTFExporter.export_to_gltf(world, path, options, set(actors))
    report.append(f'{len(actors)} actors -> scene.glb (Import asset > Scene, scale 1)')


def export_landscape(folder, landscape, index, report):
    """Writes one landscape's heightmap, weight maps and terrain description."""
    # Heightmap: one PNG pixel per landscape vertex.
    height_path = os.path.join(folder, f'height_{index}.png')
    landscape.export_heightmap(height_path)
    columns, rows = png_size(height_path)  # picture x = Unreal x, picture y = Unreal y
    location, scale = landscape.get_actor_location(), landscape.get_actor_scale3d()
    # Height range: a stored height of 32768 is the actor's z; one step is scale.z / 128 cm.
    low = -32768 * scale.z / 128 * CENTIMETRES
    high = (65535 - 32768) * scale.z / 128 * CENTIMETRES
    size_along = {'x': (columns - 1) * scale.x * CENTIMETRES, 'y': (rows - 1) * scale.y * CENTIMETRES}
    origin = to_gltf(location)
    # The description wants picture columns along glTF x; with AXES = (y, z, x) Unreal x is glTF z, so transpose.
    transpose = AXES[0] == 'y'
    # Paint layers: one weight map each, where this engine version can export it.
    layers = []
    info = landscape.get_editor_property('editor_layer_settings') if hasattr(landscape, 'get_editor_property') else []
    for number, setting in enumerate(info or []):
        layer = setting.get_editor_property('layer_info_obj')
        if layer is None:
            continue
        name = str(layer.get_editor_property('layer_name'))
        weights = f'weights_{index}_{number}.png'
        try:
            landscape.export_weightmap(name, os.path.join(folder, weights))
        except Exception as error:  # not every engine version has it: the layer is listed, no weights
            report.append(f'landscape {index}: weight map of {name} not exported ({error})')
            weights = ''
        layers.append(
            {'name': name, 'albedo': '', 'normal': '', 'tile': 4, 'weights': weights, 'channel': 0, 'surface': 'ground'}
        )
    # Write the terrain description the editor's Terrain tab reads.
    description = {
        'heightmap': f'height_{index}.png',
        'transpose': transpose,
        'flip_rows': False,
        'size': [size_along[AXES[0]], size_along[AXES[2]]],
        'height': [low, high],
        'origin': origin,
        'tile': 64,
        'spacing': 1,
        'texels': 1024,
        'layers': layers,
    }
    with open(os.path.join(folder, f'terrain_{index}.json'), 'w') as out:
        json.dump(description, out, indent=1)
    report.append(
        f'landscape {index}: {columns} x {rows}, {len(layers)} layers -> terrain_{index}.json (Import asset > Terrain; '
        'fill in each layer\'s albedo / normal texture and tile size)'
    )


def main():
    """Exports the open level into <project>/Saved/vostok_export and logs a report."""
    folder = os.path.join(unreal.Paths.project_saved_dir(), 'vostok_export')
    os.makedirs(folder, exist_ok=True)
    world = unreal.EditorLevelLibrary.get_editor_world()
    report = []
    export_scene(folder, world, report)
    landscapes = [
        actor for actor in unreal.EditorLevelLibrary.get_all_level_actors() if isinstance(actor, unreal.LandscapeProxy)
    ]
    for index, landscape in enumerate(landscapes):
        export_landscape(folder, landscape, index, report)
    with open(os.path.join(folder, 'export_report.txt'), 'w') as out:
        out.write('\n'.join(report) + '\n')
    unreal.log('Vostok export in ' + folder + ':\n' + '\n'.join(report))


main()
