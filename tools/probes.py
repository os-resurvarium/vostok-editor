"""Ports 0.47's baked evening / rain light probes onto 0.69 maps for a weather variant built from the day project."""

# Matched probes (a 0.69 day probe within MATCH_M of a 0.47 day probe that the weather has too) get the 0.47 weather
# cube and its SH, calibrated per probe on the day bake (diffuse and specular apart, as 0.47 scaled them apart).
# Unmatched 0.47 weather probes can be added, calibrated by the map's median factor; 0.69-only probes go to maps.relight.
# 0.69's stored SH = the projection of its own cube with axes (-x, -y, +z) and SH_BAND_SCALE (fitted on level_01).

import math
import os
import statistics
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import binconfig as bc
import dds

MATCH_M = 2.0  # metres: a 0.69 probe this close to a 0.47 probe is the same probe
# 0.47's composition shader with use_rain scales diffuse light (sun + probes + lights, not specular) by 0.5 where
# rain falls (ordinary materials: 5 x (0.1 + 0.9 x 0)), and by rain_shadow_diffuse_multiplier (0.35 on level_01)
# under cover (the rain shadow map).
RAIN_EXPOSED = 0.5
RAIN_COVERED_DEFAULT = 0.35
# How 0.69 projects a cube into SH: axis order, axis signs and the scale per coefficient (bands 0, 1, 2).
SH_AXES, SH_SIGNS = (0, 1, 2), (-1, -1, 1)
SH_BAND_SCALE = (1.011, 0.796, 0.796, 0.796, 0.41, 0.41, 0.41, 0.41, 0.41)
LUM = (0.2126, 0.7152, 0.0722)  # RGB weights of perceived brightness (luminance)


def num(node):
    """Returns a float or int config node's value as a float, else None."""
    if node is None:
        return None
    if node.kind() == 0x20:
        return struct.unpack('<f', struct.pack('<I', node.value))[0]
    if node.kind() == 0x10:
        return float(struct.unpack('<i', struct.pack('<I', node.value))[0])
    return None


def vec(node):
    """Returns the floats stored in a config node."""
    return struct.unpack(f'<{len(node.value) // 4}f', node.value)


def set_vec(node, values):
    """Stores a list of floats in a config node."""
    node.value = struct.pack(f'<{len(values)}f', *values)


def lum(color):
    """Returns the luminance of an RGB colour."""
    return sum(amount * weight for amount, weight in zip(color, LUM))


def is_type(game_object, type_name):
    """True when the object is a game object of that type."""
    # Only a table node (kind 0x30: named children) can be a game object.
    type_node = game_object.child('game_object_type') if game_object.kind() == 0x30 else None
    return type_node is not None and type_node.text() == type_name


def objects(root, type_name):
    """Returns the project's objects of one type."""
    return [game_object for game_object in root.get('client_objects').value if is_type(game_object, type_name)]


def env(root):
    """Returns the project's environment object (sun, sky, fog and multiplier settings)."""
    return next(game_object for game_object in root.get('client_objects').value if is_type(game_object, 'environment'))


def sh_of(cube, decode):
    """Returns the 9 SH coefficients (RGB each) of a cube texture, scaled the way 0.69 stores them."""
    projected = dds.project_sh(cube, decode, mip_size=16, axes=SH_AXES, signs=SH_SIGNS)
    return [[channel * SH_BAND_SCALE[coefficient] for channel in projected[coefficient]] for coefficient in range(9)]


def mults(probe, environment, kind):
    """Returns 0.47's effective multiplier (probe x environment) for kind 'diffuse' or 'specular'."""
    probe_multiplier = num(probe.child(f'{kind}_multiplier')) or 1.0
    env_multiplier = num(environment.child(f'environment_probes_{kind}_intensity_multiplier')) or 1.0
    return probe_multiplier * env_multiplier


class Port:
    """Ports the probes of one map and weather; collects the new cube files in self.files."""

    def __init__(self, idx69, idx47, level, weather, rest, log=print):
        # idx69 / idx47: archive indexes of the 0.69 and 0.47 game content.
        self.i69, self.i47, self.log = idx69, idx47, log
        self.level, self.weather = level, weather
        self.day47 = self.project47(level, 'day', rest)
        self.w47 = self.project47(level, weather, rest)
        self.files = {}

    def project47(self, level, weather, rest):
        """Returns 0.47's project of the map in this weather, or None."""
        # The variant folder: e.g. evn_tdm_v1, else evn_tdm.
        for variant in (f'{weather}_{rest}', f'{weather}_{rest.split("_")[0]}'):
            data = self.i47.read(f'projects/{level}/{variant}/client_project')
            if data:
                return bc.load(data)
        return None

    def cube47(self, probe):
        """Returns the cube texture (DDS bytes) of a 0.47 probe."""
        return self.i47.read(f'textures/{probe.child("texture").text()}.dds')

    def cube69(self, tex):
        """Returns a 0.69 probe cube texture (DDS bytes) by its texture name."""
        return self.i69.read(f'textures/environment_probes/{tex}.dds')

    def run(self, root):
        """Rewrites the probes of root (a copy of the 0.69 day project); returns (rgb, flatten, ported ids) or None."""
        # rgb and flatten: the median weather / day ratios, for maps.relight of the rest; ported ids: the probes done.
        # None when 0.47 has no such map or no probe matched.
        if self.day47 is None or self.w47 is None:
            self.log(f'  probes: 0.47 has no {self.level} day / {self.weather} project, estimated transfer only')
            return None
        env_d, env_w = env(self.day47), env(self.w47)
        rain = env_w.child('use_rain') is not None and bool(env_w.child('use_rain').value)
        covered = num(env_w.child('rain_shadow_diffuse_multiplier')) or RAIN_COVERED_DEFAULT
        # The rain composition factor of a 0.69 probe: covered = in an interior layer (layer >= 1).
        self.comp = lambda probe: (
            1.0
            if not rain
            else (covered if (probe.child('layer') is not None and probe.child('layer').value >= 1) else RAIN_EXPOSED)
        )
        # 0.47's probes by guid, day and weather.
        d47 = {probe.child('guid_path').text(): probe for probe in objects(self.day47, 'environment_probe')}
        w47 = {probe.child('guid_path').text(): probe for probe in objects(self.w47, 'environment_probe')}
        used, ratios, flat, absolute = set(), [], [], []
        probes69 = objects(root, 'environment_probe')
        # Matched probes: the 0.47 day probe at the same place, which must exist in the weather too.
        for probe in probes69:
            pos = vec(probe.child('position'))
            near = min(d47.values(), key=lambda probe47: math.dist(vec(probe47.child('position')), pos), default=None)
            if near is None or math.dist(vec(near.child('position')), pos) > MATCH_M:
                continue
            guid = near.child('guid_path').text()
            if guid not in w47:
                continue
            day_cube47, w_cube47 = self.cube47(near), self.cube47(w47[guid])
            tex69 = probe.child('texture').text()
            day_cube69 = self.cube69(tex69)
            if not (day_cube47 and w_cube47 and day_cube69):
                continue
            used.add(guid)
            # Specular factor: 0.69 day (encoded units) / 0.47 day, times 0.47's weather / day specular multipliers.
            r_spec = lum(dds.mean_radiance(day_cube69, dds.radiance_069)) / max(
                1e-9, lum(dds.mean_radiance(day_cube47, dds.radiance_047))
            )
            r_spec *= mults(w47[guid], env_w, 'specular') / mults(near, env_d, 'specular')
            # Diffuse factor: 0.69's stored day SH band 0 / the 0.47 day cube's, times weather / day multipliers.
            sh_day69 = [vec(probe.child(f'sh_coefficient_{coefficient}')) for coefficient in range(9)]
            sh_day47 = sh_of(day_cube47, dds.radiance_047)
            r_diff = lum(sh_day69[0]) / max(1e-9, lum(sh_day47[0]))
            r_diff *= mults(w47[guid], env_w, 'diffuse') / mults(near, env_d, 'diffuse') * self.comp(probe)
            sh_w = [[channel * r_diff for channel in coefficient] for coefficient in sh_of(w_cube47, dds.radiance_047)]
            # Store the weather cube and SH in the probe.
            new_tex = f'{self.level}/{self.weather}/{tex69.split("/")[-1]}'
            self.write_cube(new_tex, w_cube47, r_spec, tex69)
            probe.child('texture').set_text(new_tex)
            for coefficient in range(9):
                set_vec(probe.child(f'sh_coefficient_{coefficient}'), sh_w[coefficient])
            # Collect the colour ratio and the directional strength (band 1 / band 0) for the map's medians.
            ratios.append(
                [weather_value / max(1e-9, day_value) for weather_value, day_value in zip(sh_w[0], sh_day69[0])]
            )
            band1 = lambda sh: (
                sum(math.sqrt(sum(channel * channel for channel in sh[coefficient])) for coefficient in (1, 2, 3))
                / max(1e-9, math.sqrt(sum(channel * channel for channel in sh[0])))
            )
            flat.append(band1(sh_w) / max(1e-9, band1(sh_day69)))
            ev = num(probe.child('capture_exposure_value')) or 13.0
            absolute.append((r_spec * 2**ev, r_diff / self.comp(probe) * 2**ev))  # without the composition factor
        # Added probes (only when the caller set self.add).
        added = (
            self.add_probes(root, probes69, w47, used, env_d, env_w, d47, absolute)
            if getattr(self, 'add', False)
            else 0
        )
        if not ratios:
            self.log('  probes: no matched probes')
            return None
        rgb = [statistics.median(ratio[channel] for ratio in ratios) for channel in range(3)]
        self.log(
            f'  probes: {len(ratios)} of {len(probes69)} from 0.47 {self.weather}, {added} added; median weather/day '
            f'{[round(channel_ratio, 2) for channel_ratio in rgb]}, directional x{statistics.median(flat):.2f}'
        )
        return (
            rgb,
            statistics.median(flat),
            {
                id(probe)
                for probe in probes69
                if probe.child('texture').text().startswith(f'{self.level}/{self.weather}/')
            },
        )

    def add_probes(self, root, probes69, w47, used, env_d, env_w, d47, absolute):
        """Appends a new 0.69 probe for each 0.47 weather probe that was not matched; returns how many."""
        if not absolute:
            return 0
        client_objects = root.get('client_objects')
        med_spec = statistics.median(factors[0] for factors in absolute)
        med_diff = statistics.median(factors[1] for factors in absolute)
        added = 0
        for guid, probe47 in w47.items():
            if guid in used or not self.cube47(probe47):
                continue
            pos = vec(probe47.child('position'))
            # Copy the nearest 0.69 probe, then take place, size and name from the 0.47 probe.
            template = min(probes69, key=lambda probe: math.dist(vec(probe.child('position')), pos))
            new = template.copy()
            for key in (
                'position',
                'rotation',
                'scale',
                'name',
                'guid_path',
                'use_parallax_correction',
                'probe_side_width',
            ):
                src, dst = probe47.child(key), new.child(key)
                if src is not None and dst is not None and src.kind() == dst.kind():
                    dst.value, dst.count = src.value, src.count
            # Calibrate with the map's median absolute factors and this probe's weather / day multipliers.
            ev = num(new.child('capture_exposure_value')) or 13.0
            day_q = d47.get(guid)
            m_spec = mults(probe47, env_w, 'specular') / (
                mults(day_q, env_d, 'specular') if day_q is not None else mults(probe47, env_w, 'specular')
            )
            m_diff = mults(probe47, env_w, 'diffuse') / (
                mults(day_q, env_d, 'diffuse') if day_q is not None else mults(probe47, env_w, 'diffuse')
            )
            cube = self.cube47(probe47)
            new_tex = f'{self.level}/{self.weather}/047_{guid[-37:-1]}'
            self.write_cube(new_tex, cube, med_spec / 2**ev * m_spec, template.child('texture').text())
            new.child('texture').set_text(new_tex)
            sh = sh_of(cube, dds.radiance_047)
            for coefficient in range(9):
                set_vec(
                    new.child(f'sh_coefficient_{coefficient}'),
                    [channel * med_diff / 2**ev * m_diff * self.comp(new) for channel in sh[coefficient]],
                )
            client_objects.value.append(new)
            added += 1
        return added

    def write_cube(self, tex, cube47, scale, options_from):
        """Converts a 0.47 cube to 0.69's encoding and stores it with its .options file (once per name)."""
        path = f'textures/environment_probes/{tex}'
        if path + '.dds' in self.files:
            return
        self.files[path + '.dds'] = dds.convert_047_to_069(cube47, scale)
        opts = self.i69.read(f'textures/environment_probes/{options_from}.options')
        if opts is None:  # the same for every probe cube (DXT5, mips, not sRGB): any probe's options will do
            any_opts = next(
                file_name
                for file_name in self.i69.list('textures/environment_probes/')
                if file_name.endswith('.options')
            )
            opts = self.i69.read(any_opts)
        self.files[path + '.options'] = opts
