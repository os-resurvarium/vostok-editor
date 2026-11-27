"""Builds the evening and rain variants of 0.69 maps (0.69 shipped only the day versions of the PvP maps)."""

# 0.69 still has the mode configs and game_maps entries of every removed evening / rain map; only their projects are
# gone. A variant is the 0.69 day project (same collision, so the same checksum) with the weather's environment and
# relit probes and fill lights (the game cannot capture probes; the day's light under a rain sky looks sunny).

import math
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import binconfig as bc
import probes
import resindex
from game_archives import list_files, read_newest

# rgb: outdoor probe brightness of the weather / of day (capture EV taken into account), flatten: directional SH bands.
WEATHER = {
    # Measured from level_03's day and rain_slr_vn probes (flatten: login_scene day -> rain). Environment:
    # level_03/rain_slr_vn with its rain particles switched on.
    'rain': dict(
        template='level_03/rain_slr_vn',
        rgb=(0.34, 0.38, 0.29),
        flatten=0.55,
        set={'use_rain': True, 'use_sun': True, 'use_sun_shadows': True, 'use_wet_surfaces': True},
    ),
    # Measured from login_scene's day and evening open probes (value x 2^EV).
    'evn': dict(template='login_scene/evn_default', rgb=(0.95, 0.69, 0.27), flatten=0.9, set={}),
}
SUN_FROM_047 = ('sun_elevation', 'sun_azimuth')
# Environment keys that belong to the map (geometry, terrain, vegetation), not to the weather: they keep the day
# environment's values (the template's ambient occlusion and fog heights looked wrong on other maps).
MAP_KEYS = (
    'ssao_intensity',
    'ssao_radius',
    'fog_base_height',
    'fog_falloff_height',
    'fog_start_distance',
    'translucency_amb_scale',
    'translucency_dir_power',
    'translucency_dir_scale',
    'translucency_normal_distortion',
)


def is_type(node, type_name):
    """True if the node is a game object of type `type_name` (its game_object_type)."""
    type_node = node.child('game_object_type') if node.kind() == 0x30 else None
    return type_node is not None and type_node.text() == type_name


def env_slots(root):
    """[(array node, index)] of every environment object: client_objects and server_objects.logic_objects."""
    out = []
    for path in ('client_objects', 'server_objects.logic_objects'):
        array = root.get(path)
        if array is not None:
            out += [(array, slot) for slot, candidate in enumerate(array.value) if is_type(candidate, 'environment')]
    return out


def first_env(root):
    """The project's first environment object; raises if it has none."""
    slots = env_slots(root)
    if not slots:
        raise ValueError('no environment object')
    array, slot = slots[0]
    return array.value[slot]


def num(node):
    """The number in a float or int node."""
    if node.kind() == 0x20:
        return struct.unpack('<f', struct.pack('<I', node.value))[0]
    return float(struct.unpack('<i', struct.pack('<I', node.value))[0])


def set_all(node, name, value):
    """Sets every bool or number node called `name` below `node` (an environment repeats keys in its key frames)."""
    for sub in node.walk():
        if sub.name == name.encode():
            if isinstance(value, bool) and sub.kind() == 0x00:
                sub.value = int(value)
            elif sub.kind() in (0x10, 0x20):
                sub.set_float(float(value))


def scale_vec(node, factors):
    """Multiplies a float-vector node's components by `factors`."""
    values = struct.unpack(f'<{len(node.value) // 4}f', node.value)
    node.value = struct.pack(f'<{len(values)}f', *(value * factor for value, factor in zip(values, factors)))


def relight(root, rgb, flatten, skip=None):
    """Relights the day probes and fill lights for the weather; returns (probes, fill lights) changed."""
    # Probes: the SH gets the tint (and the directional bands `flatten`), the brightness goes into the capture EV.
    # Fill lights: the colour gets the tint, the brightness goes into the multiplier.
    # skip: texture prefix of probes already ported from 0.47 (probes.py), left alone.
    mean = sum(rgb) / 3
    tint = [part / mean for part in rgb]
    probes_changed = lights_changed = 0
    for client_object in root.get('client_objects').value:
        if is_type(client_object, 'environment_probe'):
            if (
                skip
                and client_object.child('texture') is not None
                and client_object.child('texture').text().startswith(skip)
            ):
                continue
            for coefficient_index in range(9):
                part = client_object.child(f'sh_coefficient_{coefficient_index}')
                if part is not None and part.kind() == 0x70:
                    scale_vec(part, [factor * (1 if coefficient_index == 0 else flatten) for factor in tint])
            exposure = client_object.child('capture_exposure_value')
            if exposure is not None:
                exposure.set_float(num(exposure) + math.log2(mean))  # brightness = value x 2^EV
            probes_changed += 1
        elif is_type(client_object, 'ambient_light'):
            part, multiplier = client_object.child('color'), client_object.child('multiplier')
            if part is not None and part.kind() == 0x70:
                scale_vec(part, tint)
            if multiplier is not None and multiplier.kind() in (0x10, 0x20):
                multiplier.set_float(num(multiplier) * mean)
            lights_changed += 1
    return probes_changed, lights_changed


def put(env, node):
    """env's child named like `node` replaced by a copy of it (added when missing); None = nothing."""
    if node is None:
        return
    names = [child.name for child in env.value]
    if node.name in names:
        env.value[names.index(node.name)] = node.copy()
    else:
        env.value.append(node.copy())


def read_one(game_dir, path):
    """One resource file of a game folder (the newest archive's copy), or None."""
    return read_newest(game_dir, [path], quiet=True).get(path)


def add_map(game069, game047, new_project, template_project=None, log=print):
    """Builds one variant ('level_01/rain_tdm'); returns its files {archive path: bytes}."""
    # Find the day project of the same map and mode.
    level, variant = new_project.split('/')
    weather, rest = variant.split('_', 1)
    weather_config = WEATHER[weather]
    template_project = template_project or weather_config['template']
    base_project = f'{level}/day_{rest}'
    base_files = list_files(game069, f'projects/{base_project}/')
    if 'client_project' not in base_files:
        raise SystemExit(f'0.69 has no projects/{base_project}')
    data = read_newest(game069, [f'projects/{base_project}/{file_path}' for file_path in base_files], quiet=True)
    root = bc.load(data[f'projects/{base_project}/client_project'])

    # Load the weather's template environment and 0.47's environments of this map (weather and day), if any.
    template = first_env(bc.load(read_one(game069, f'projects/{template_project}/client_project')))
    port = probes.Port(index('069', game069), index('047', game047), level, weather, rest, log)
    port.add = ADD_PROBES
    old_env = first_env(port.w47) if port.w47 is not None else None
    old_day = first_env(port.day47) if port.day47 is not None else None
    sun_tint_node = first_env(bc.load(read_one(game069, 'projects/login_scene/rain_default/client_project'))).child(
        'sun_tint'
    )

    # Replace every environment object with the template, keeping the map's own keys.
    for array, slot in env_slots(root):
        day_env, env = array.value[slot], template.copy()
        for keep in ('guid_path', 'name', 'full_name', 'position') + MAP_KEYS:  # the map's own object and properties
            put(env, day_env.child(keep))
        for name in SUN_FROM_047 if old_env is not None else ():
            src = old_env.child(name)
            if src is not None and src.kind() in (0x10, 0x20):
                set_all(env, name, num(src))
        for name, value in weather_config['set'].items():
            set_all(env, name, value)
        if old_env is not None and old_day is not None:
            translate_env(env, day_env, old_day, old_env, sun_tint_node)
        array.value[slot] = env

    # Port 0.47's probes where it has them; relight the rest with the measured or the table's transfer.
    measured = port.run(root)
    rgb, flatten, skip = (
        (measured[0], measured[1], f'{level}/{weather}/')
        if measured
        else (weather_config['rgb'], weather_config['flatten'], None)
    )
    n_probes, lights = relight(root, rgb, flatten, skip)

    # The variant's files: the day project's files under the new name, the new config, the ported probe textures.
    files = {
        file_path.replace(f'projects/{base_project}/', f'projects/{new_project}/'): file_data
        for file_path, file_data in data.items()
    }
    files[f'projects/{new_project}/client_project'] = bc.dump(root)
    files.update(port.files)
    log(
        f'{new_project}: day_{rest} + {template_project} environment'
        + (' + 0.47 sun, fog, colours' if old_env is not None else '')
        + f'; {n_probes} probes / {lights} fill lights relit x{[round(factor, 2) for factor in rgb]}'
    )
    return files


def ratio3(node_a, node_b):
    """Per-channel ratio of two colour nodes (RGB only; 1 where the second is 0)."""
    values_a, values_b = probes.vec(node_a), probes.vec(node_b)
    return [value_a / value_b if value_b else 1.0 for value_a, value_b in zip(values_a[:3], values_b[:3])]


def translate_env(env, day69, day47, w47, sun_tint_node):
    """Sets each key both renderers have to 0.69's day value x 0.47's (weather / day) ratio."""
    # Rain (0.47's composition shader): diffuse light on rain-exposed surfaces x0.5 (the sun's diffuse share too).
    # The sky did not dim with the sun (0.47 rain: atmosphere off, the cloud layer was the sky), so sky_intensity
    # makes up for the weaker sun. Shadows as transparent as 0.47's; 0.47's cloud texture.

    def ratio(key, fallback=None):
        """0.47's weather / day ratio of a number key (or its fallback key), or None."""
        node_a, node_b = (
            w47.child(key) or (w47.child(fallback) if fallback else None),
            day47.child(key) or (day47.child(fallback) if fallback else None),
        )
        return None if node_a is None or node_b is None or not num(node_b) else num(node_a) / num(node_b)

    # Sun and sky brightness.
    rain = bool(w47.child('use_rain') is not None and w47.child('use_rain').value)
    sun = ratio('sun_intensity_r2', 'sun_intensity')
    if sun is not None and day69.child('sun_intensity_r2') is not None:
        put(env, day69.child('sun_intensity_r2'))
        set_all(
            env, 'sun_intensity_r2', num(day69.child('sun_intensity_r2')) * sun * (probes.RAIN_EXPOSED if rain else 1)
        )
        if rain and sun > 0 and day69.child('sky_intensity') is not None:
            put(env, day69.child('sky_intensity'))
            set_all(env, 'sky_intensity', num(day69.child('sky_intensity')) / (sun * probes.RAIN_EXPOSED))

    # Shadows and clouds: 0.47's values are taken as they are.
    radius = w47.child('sun_shadow_filter_radius')
    if radius is not None and num(radius) and num(radius) > 0:
        set_shadow_radius(env, num(radius))
    shadow_transparency = w47.child('sun_shadow_transparency')
    if shadow_transparency is not None and env.child('sun_shadow_transparency') is not None:
        set_all(env, 'sun_shadow_transparency', num(shadow_transparency))
    clouds = w47.child('sky_clouds_texture')
    if (
        clouds is not None
        and env.child('sky_clouds_texture') is not None
        and index('069', None).read(f'textures/{clouds.text()}.dds')
    ):
        env.child('sky_clouds_texture').set_text(clouds.text())

    # Fog density and colour.
    fog = ratio('fog_density')
    if fog is not None and day69.child('fog_density') is not None:
        put(env, day69.child('fog_density'))
        set_all(env, 'fog_density', num(day69.child('fog_density')) * fog)
    if (
        w47.child('fog_color') is not None
        and day47.child('fog_color') is not None
        and day69.child('fog_tint') is not None
    ):
        put(env, day69.child('fog_tint'))
        tint_node = env.child('fog_tint')
        vector = probes.vec(tint_node)
        probes.set_vec(
            tint_node,
            [
                channel * factor
                for channel, factor in zip(vector[:3], ratio3(w47.child('fog_color'), day47.child('fog_color')))
            ]
            + list(vector[3:]),
        )

    # Sun colour: 0.69's sun_tint gets 0.47's weather / day sun colour ratio.
    if w47.child('sun_color') is not None and day47.child('sun_color') is not None and sun_tint_node is not None:
        put(env, sun_tint_node)
        tint_node = env.child('sun_tint')
        probes.set_vec(tint_node, ratio3(w47.child('sun_color'), day47.child('sun_color')) + [1.0])


SHADOW_RADIUS_UNIT = 0.001  # shadow_mask.hlsl STYLE_047_RADIUS_UNIT


def set_shadow_radius(env, radius):
    """Passes 0.47's sun shadow filter radius to shadow_mask.hlsl, hidden in the wind direction's y component."""
    # The shader gets it through the per-frame m_wind_direction_strength: wind_direction.y = radius x unit x |xz|.
    # y is 0 in every map, and the ratio survives the normalisation.
    for candidate in env.walk():
        if candidate.name == b'wind_direction' and candidate.kind() in (0x70, 0x80):
            vector = list(probes.vec(candidate))
            horizontal = (vector[0] ** 2 + vector[2] ** 2) ** 0.5
            if horizontal == 0:
                vector[0], horizontal = 0.01, 0.01
            vector[1] = radius * SHADOW_RADIUS_UNIT * horizontal
            probes.set_vec(candidate, vector)


ADD_PROBES = False  # build.py --add-probes
_INDEX = {}


def index(tag, game_dir):
    """The resource index of a game folder ('069' or '047'), built once per run."""
    if tag not in _INDEX:
        _INDEX[tag] = resindex.Index(game_dir, tag)
    return _INDEX[tag]


def fix_mode(game069, level, variant):
    """The evn / rain mode config with the day map's loading screen (the client hangs on the deleted weather ones)."""
    root = bc.load(read_one(game069, f'gameplay/game_modes/{level}_{variant}.options'))
    day = bc.load(read_one(game069, f'gameplay/game_modes/{level}_day_{variant.split("_", 1)[1]}.options'))
    mode = root.get('mode').value
    mode[[child.name for child in mode].index(b'ui')] = day.get('mode.ui').copy()
    return bc.dump(root)


def missing_variants(game069):
    """Every evn / rain project 0.69 still has a mode config for, whose day project exists: 'level_01/rain_tdm', ..."""
    modes = {
        file_path[: -len('.options')]
        for file_path in list_files(game069, 'gameplay/game_modes/')
        if file_path.endswith('.options') and '/' not in file_path
    }
    projects = {
        file_path.rsplit('/', 1)[0]
        for file_path in list_files(game069, 'projects/')
        if file_path.endswith('/client_project')
    }
    # Each mode name ("level_01_rain_tdm") splits at its weather into map and mode.
    out = []
    for mode_name in sorted(modes):
        for weather_name in WEATHER:
            if f'_{weather_name}_' in mode_name:
                level, rest = mode_name.split(f'_{weather_name}_', 1)
                if f'{level}/{weather_name}_{rest}' not in projects and f'{level}/day_{rest}' in projects:
                    out.append(f'{level}/{weather_name}_{rest}')
    return out


def add_maps(game069, game047, specs, log=print):
    """specs: ['level_01/rain_tdm', 'level_01/evn_tdm=login_scene/evn_default', 'all'] -> {archive path: bytes}."""
    if 'all' in specs:
        specs = missing_variants(game069) + [kept_spec for kept_spec in specs if kept_spec != 'all']
    files = {}
    for spec in specs:
        new, _, template = spec.partition('=')
        level, variant = new.split('/')
        if read_one(game069, f'gameplay/game_modes/{level}_{variant}.options') is None:
            raise SystemExit(f'0.69 has no gameplay/game_modes/{level}_{variant}.options for {new}')
        files.update(add_map(game069, game047, new, template or None, log))
        files[f'gameplay/game_modes/{level}_{variant}.options'] = fix_mode(game069, level, variant)
    return files
