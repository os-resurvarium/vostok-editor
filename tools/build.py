"""Build the "0.47 look" for the Survarium 0.69d client into a separate install (the Steam install is only read)."""

import argparse
import os
import re
import shutil
import struct
import sys
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import game_folders
import hlsl
import resindex
from game_archives import list_files, read_newest
from mapbuild import pipeline, testcopy
from mapbuild.archivefolder import ArchiveFolderTarget
from mapbuild.collect import read_file
from mapbuild import model
from mapbuild.model import Progress

# Set by main: the 0.69 install (the folder above its game folder) and the 0.47 game folder.
GAME069 = None
GAME047 = None
BITS = ('', 'COLOR_GRADING', 'DEBUG_CURVE', 'LENS_DIRT', 'BLOOM')  # variant name digits 0..4


def read_text(path):
    with open(path) as text_file:
        return text_file.read()


def shipped_variants(game_dir):
    """{variant name: file bytes} of the newest shaders/tone_mapping.ps/* in the 0.69 archives."""
    names = [file_path for file_path in list_files(game_dir, 'shaders/') if file_path.startswith('tone_mapping.ps/')]
    data = read_newest(game_dir, ['shaders/' + shader_name for shader_name in names], quiet=True)
    return {shader_name.split('/')[1]: data['shaders/' + shader_name] for shader_name in names}


def split(file):
    """Splits a shipped shader file into (engine header, DXBC bytecode)."""
    index = file.find(b'DXBC')
    return file[:index], file[index:]


def distinct(shipped):
    """{variant name: file} with each distinct shipped file once (under its first name), to check it once."""
    first_names = {}
    for variant_name, file in shipped.items():
        first_names.setdefault(file, variant_name)
    return {variant_name: file for file, variant_name in first_names.items()}


def defines(variant):
    """The #defines of a tone_mapping variant: its name's digits 1..4 switch the BITS features on."""
    return {BITS[index]: 1 for index in range(1, 5) if variant[index] == '1'}


COMPONENTWISE = {
    'add',
    'mul',
    'mad',
    'div',
    'max',
    'min',
    'mov',
    'movc',
    'exp',
    'log',
    'sqrt',
    'rsq',
    'frc',
    'round_ni',
    'round_z',
    'lt',
    'ge',
    'eq',
    'ne',
    'and',
    'or',
    'itof',
    'ftoi',
    'ftou',
    'utof',
    'ult',
    'uge',
    'ieq',
    'ine',
    'iadd',
}


def ops(dxbc):
    """A shader's instructions as a multiset with register allocation erased, for comparing two builds."""
    # Builds differ in register numbers, swizzles and how scalar ops pack into vector ops: those are erased, and
    # component-wise ops and texture reads count once per written component.

    def norm(line):
        """One instruction with registers replaced by R and its arguments sorted."""
        line = re.sub(r'\b[rvo]\d+(\.[xyzw]+)?', 'R', line.strip())
        line = re.sub(
            r'\b(cb\d+\[\d+\])\.([xyzw]+)', lambda match: match[1] + '.' + ''.join(sorted(set(match[2]))), line
        )  # components used
        line = re.sub(
            r'l\(([^)]*)\)',
            lambda match: 'l(' + ','.join(sorted(set(match[1].replace(' ', '').split(',')) - {'0.000000', '0'})) + ')',
            line,
        )
        op, _, args = line.partition(' ')
        return op + ' ' + ' '.join(sorted(args.split(', ')))

    def lane(swizzle, component):
        """The component a 4-wide source swizzle feeds into destination component `component`."""
        return swizzle['xyzw'.index(component)] if len(swizzle) == 4 else swizzle[0] if len(swizzle) == 1 else swizzle

    def literal(text, component):
        """The literal l(...) with only the lane that feeds destination component `component`."""
        literals = text.replace(' ', '').split(',')
        return 'l(' + literals['xyzw'.index(component) if len(literals) == 4 else 0] + ')'

    def per_component(line):
        """Normalized instruction(s): one per written component for component-wise ops and texture reads."""
        line = line.strip()
        op = line.split(' ', 1)[0]
        base = op.split('_sat')[0].split('(')[0]
        match = re.match(r'\S+ [ro]\d+\.([xyzw]+),', line)
        if not match or not (base in COMPONENTWISE or base.startswith(('sample', 'ld'))):
            return [norm(line)]
        out = []
        for component in match[1]:
            instruction = re.sub(
                r'\b(cb\d+\[\d+\]|t\d+)\.([xyzw]+)',
                lambda lane_match, component=component: lane_match[1] + '.' + lane(lane_match[2], component),
                line,
            )
            instruction = re.sub(
                r'l\(([^)]*)\)',
                lambda literal_match, component=component: literal(literal_match[1], component),
                instruction,
            )
            out.append(norm(instruction))
        return out

    return Counter(
        normalized
        for listing_line in hlsl.instructions(dxbc)
        if not listing_line.startswith('dcl_temps')
        for normalized in per_component(listing_line)
    )


def check_reconstruction(src, shipped, defs=None, name='tone_mapping.ps', target=lambda variant_name: 'ps_4_0'):
    """Compiles every shipped variant from `src` and exits unless each has the shipped one's operations."""
    defs = defs or defines
    exact = 0
    for variant_name, file in sorted(shipped.items()):
        mine = hlsl.compile_shader(src, defs(variant_name), target=target(variant_name))
        if set(ops(mine)) != set(ops(split(file)[1])):  # set: the compiler may merge two scalar ops into one vector op
            sys.exit(f'{name}: the reconstruction does not match shipped variant {variant_name}: fix it first')
        exact += hlsl.instructions(mine) == hlsl.instructions(split(file)[1])
    print(
        f'{name} reconstruction: all {len(shipped)} shipped variants have the same operations ({exact} also in the same order)'
    )


# 0.69 shaders rebuilt from source with a STYLE_047 path (0.47's math), each proven against the shipped bytecode first
EXTRA_SHADERS = {  # shader name: (HLSL file, variant name -> defines)
    'shadow_mask.ps': (
        'shadow_mask.hlsl',
        lambda variant_name: {
            'FILTER': variant_name[3],
            'DISCARD': variant_name[4],
            'BIAS': variant_name[5],
            'FOREGROUND': variant_name[6],
        },
    ),
    'sun_lighting.ps': (
        'sun_lighting.hlsl',
        lambda variant_name: {'SM5': variant_name[3], 'FOG': variant_name[6]},
    ),  # STYLE_047: 0.47's fog when fog_density < 0
}
TARGETS = {'sun_lighting.ps': lambda variant_name: 'ps_5_0' if variant_name[3] == '1' else 'ps_4_0'}


def extra_shaders(check_only=False, only=None):
    """{archive path: shader file} of the EXTRA_SHADERS (or those in `only`) rebuilt with STYLE_047=1."""
    resource_index = resindex.Index(os.path.join(GAME069, 'game'), '069')
    files = {}
    for name, (hlsl_file, defs) in EXTRA_SHADERS.items():
        if only is not None and name not in only:
            continue
        src = read_text(os.path.join(HERE, 'shaders', hlsl_file))
        shipped = {
            file_path.split('/')[-1]: resource_index.read(file_path)
            for file_path in resource_index.list(f'shaders/{name}/')
        }
        # Check each distinct shipped file once, then build every variant name.
        target = TARGETS.get(name, lambda variant_name: 'ps_4_0')
        check_reconstruction(src, distinct(shipped), defs, name, target)
        if check_only:
            continue
        for variant_name, file in sorted(shipped.items()):
            files[f'shaders/{name}/{variant_name}'] = split(file)[0] + hlsl.compile_shader(
                src, dict(defs(variant_name), STYLE_047=1), target=target(variant_name)
            )
    return files


def load_lut(dds):
    """A 16^3 0.47 colour grading LUT (DDS volume, BGRA8) as [(r, g, b) bytes], red changing fastest."""
    height, width = struct.unpack_from('<II', dds, 12)
    assert dds[:4] == b'DDS ' and (width, height, struct.unpack_from('<I', dds, 24)[0]) == (16, 16, 16), (
        'not a 16^3 LUT'
    )
    assert struct.unpack_from('<IIII', dds, 0x58) == (32, 0xFF0000, 0xFF00, 0xFF), 'not BGRA8'
    pixels = dds[128 : 128 + 16**3 * 4]
    return [(pixels[index + 2], pixels[index + 1], pixels[index]) for index in range(0, len(pixels), 4)]


def lut_for(name):
    """Returns (LUT, file names used): one 0.47 LUT by name, or 'average' = the mean of all l_* level LUTs."""
    if not GAME047 or not os.path.isdir(GAME047):
        sys.exit(f'the 0.47 colour grading LUTs come from a 0.47 game folder: none at {GAME047!r} (--game047)')
    names = sorted(
        file_path[:-4] for file_path in list_files(GAME047, 'textures/color_grading/') if file_path.endswith('.dds')
    )
    want = [lut_name for lut_name in names if lut_name.startswith('l_')] if name == 'average' else [name]
    if not set(want) <= set(names):
        sys.exit(f'no LUT {name}; have: average, {", ".join(names)}')
    data = read_newest(GAME047, [f'textures/color_grading/{lut_name}.dds' for lut_name in want], quiet=True)
    luts = [load_lut(lut_file) for lut_file in data.values()]
    return [
        tuple(round(sum(lut[index][component] for lut in luts) / len(luts)) for component in range(3))
        for index in range(16**3)
    ], want


def params_header(options, lut):
    """The generated bake_params.h: the command-line settings and the LUT (4 packed RGB8 colours per row)."""
    packed = [red | green << 8 | blue << 16 for red, green, blue in lut]
    rows = ',\n'.join(
        '\t{' + ', '.join(str(value) for value in packed[index : index + 4]) + '}' for index in range(0, len(packed), 4)
    )
    return f'''// generated by build.py
#define STYLE_047_VIGNETTE {int(options.vignette > 0.1)}
#define STYLE_047_DROP_069_GRADING {int(options.drop_069_grading)}
#define STYLE_047_CURVE {int(options.curve047)}
static const float style_047_blueshift = {options.blueshift};
static const float style_047_vignette_power = {options.vignette};
static const float style_047_exposure = {options.exposure};
static const float style_047_scene_lum = {options.scene_lum};
static const uint4 style_047_lut_rgb8[1024] = {{
{rows}
}};

float3 style_047_lut_at(uint i) {{ uint v = style_047_lut_rgb8[i >> 2][i & 3]; return float3(v & 255, (v >> 8) & 255, v >> 16) / 255; }}

// 0.47: exposure (key / L)^0.2 with key = 1.03 - 0.1 / (log10(L + 1) + 2), then 1 - 2^(-w c^1.2), w = 6 / (10 L + 1).
// 0.47 measured L (average scene luminance) each frame; 0.69's input is already exposed, so L is a constant here.
float3 style_047_curve(float3 c)
{{
	float l1 = max(style_047_scene_lum, 0.001), l2 = min(max(style_047_scene_lum, 0.05), 2);
	float exposure = pow(max((1.03 - 0.1 / (log10(l1 + 1) + 2)) / l1, 0.0001), 0.2) * style_047_exposure;
	return 1 - exp2(-6 / (l2 * 10 + 1.000001) * pow(abs(c * exposure), 1.2));
}}

// 0.47 blueshift: dark pixels go grey-blue (complex_post_process_blend.ps, before the LUT).
float3 style_047_display(float3 c, float2 uv)
{{
	float lum = dot(c, float3(0.3, 0.7, 0.2));
	float3 tint = lum * float3(0.8, 0.8, 1.4);
	return lerp(tint, c, saturate(lum * style_047_blueshift + 0.21));
}}

// 0.47 colour grading LUT (sRGB in, sRGB out; trilinear like its 16^3 volume texture), then its vignette in linear.
float3 style_047_lut(float3 c, float2 uv)
{{
	float3 p = saturate(c) * 15;
	uint3 i = (uint3)min(floor(p), 14);
	float3 f = p - i;
	uint b = i.x + i.y * 16 + i.z * 256;
	float3 y0 = lerp(lerp(style_047_lut_at(b), style_047_lut_at(b + 1), f.x), lerp(style_047_lut_at(b + 16), style_047_lut_at(b + 17), f.x), f.y);
	float3 y1 = lerp(lerp(style_047_lut_at(b + 256), style_047_lut_at(b + 257), f.x), lerp(style_047_lut_at(b + 272), style_047_lut_at(b + 273), f.x), f.y);
	c = lerp(y0, y1, f.z);
#if STYLE_047_VIGNETTE
	float2 d = uv - 0.5;     // uv: texcoord is in pixels, uv = texcoord * 1/resolution
	float v = min(pow(abs(1 - dot(d, d)), style_047_vignette_power + 1), 1);
	c = pow(pow((abs(c) + 0.055) * 0.947867, 2.4) * v, 0.416667) * 1.055 - 0.055;
#endif
	return c;
}}
'''


def patch_config(data, values):
    """Sets every number node named in `values` to that float; returns (config bytes, nodes set)."""
    # The config keeps its size, so it is patched in place (the header 'signature' is a format magic, not a hash).
    # Node, 16 bytes: u32 value | u8 | u8 type (high nibble: 0x00 bool, 0x10 int, 0x20 float, 0x30 table,
    # 0x40 array) | u16 count | u32 name offset | u32 hash.
    config, count, seen = bytearray(data), 0, set()

    def walk(offset):
        """Visits the node at `offset` and its children; patches it if its name is in `values`."""
        nonlocal count
        if offset in seen:
            return
        seen.add(offset)
        node_value, node_type, child_count, name_offset = struct.unpack_from('<I x B H I', config, offset)
        if node_type & 0xF0 in (0x30, 0x40):
            for index in range(child_count):
                walk(node_value + 16 * index)
        elif node_type & 0xF0 in (0x10, 0x20) and name_offset:
            name = config[name_offset : config.index(b'\0', name_offset)].decode('utf-8', 'replace')
            if name in values:
                struct.pack_into('<f', config, offset, values[name])
                config[offset + 4] = 0
                config[offset + 5] = 0x20
                count += 1

    walk(0)
    return bytes(config), count


def compile_cached(out_dir, src, defs):
    """hlsl.compile_shader, remembered by (source, defines) in out_dir/shader_cache."""
    import hashlib

    key = hashlib.sha1((src + repr(sorted(defs.items()))).encode()).hexdigest()
    cache_path = os.path.join(out_dir, 'shader_cache', key + '.dxbc')
    if os.path.exists(cache_path):
        return read_file(cache_path)
    dxbc = hlsl.compile_shader(src, defs)
    os.makedirs(os.path.dirname(cache_path), exist_ok=True)
    with open(cache_path, 'wb') as cache_file:
        cache_file.write(dxbc)
    return dxbc


class Look:
    """The 0.47 look as the base of a map build: shaders, lighting values and weather maps."""

    def __init__(self, options, shipped, env_projects):
        """Takes the command line, the shipped tone mapping variants and the projects the --env values go into."""
        self.options = options
        self.shipped = shipped
        self.env_projects = env_projects
        self.wanted = ['shadow_mask.ps'] * options.shadows047 + ['sun_lighting.ps'] * options.fog047

    def step_count(self):
        """Proof (unless --quick), extra shaders, colour grading, each tone mapping variant, lighting, weather maps."""
        options = self.options
        proof_steps = 0 if options.quick else 1
        extra_steps = 1 if self.wanted else 0
        map_steps = len(self.env_projects) + (1 if options.add_map else 0)
        return proof_steps + extra_steps + 1 + len(self.shipped) + map_steps

    def files(self, progress):
        """Builds the look's files: {archive path: bytes}."""
        options = self.options
        src = read_text(os.path.join(HERE, 'shaders', 'tone_mapping.hlsl'))
        # Prove the reconstruction (each distinct shipped file once), then the extra shaders.
        if not options.quick:
            progress.step('checking the shader reconstruction')
            check_reconstruction(src, distinct(self.shipped))
        files = {}
        if self.wanted:
            progress.step('generating ' + ', '.join(self.wanted))
            files.update(extra_shaders(only=self.wanted))
        progress.step('preparing the colour grading')

        # Build the tone mapping variants with the LUT and settings inlined.
        lut, used = lut_for(options.lut)
        src = hlsl.inline_includes(src, {'bake_params.h': params_header(options, lut)})
        os.makedirs(options.out, exist_ok=True)
        with open(os.path.join(options.out, 'tone_mapping_baked.hlsl'), 'w') as file:
            file.write(src)  # the map editor's game view uses this exact pass
        progress.note(
            f'LUT {options.lut} ({len(used)} file(s)), blueshift {options.blueshift}, vignette {options.vignette}, '
            f'0.69 grading {"dropped" if options.drop_069_grading else "kept"}, '
            f'curve {"0.47" if options.curve047 else "0.69"}'
        )
        for variant_name, file in sorted(self.shipped.items()):  # every name the engine may ask for, even duplicates
            progress.step(f'generating shaders/tone_mapping.ps/{variant_name}')
            files[f'shaders/tone_mapping.ps/{variant_name}'] = split(file)[0] + compile_cached(
                options.out, src, dict(defines(variant_name), STYLE_047=1)
            )

        # Map configs: --env values (NAME=VALUE), then new weather variants.
        game = os.path.join(GAME069, 'game')
        if options.env:
            values = {
                setting: float(value_text)
                for setting, value_text in (assignment.split('=', 1) for assignment in options.env)
            }
            env_paths = ['projects/' + file_path for file_path in self.env_projects]
            for file_path, config in read_newest(game, env_paths, quiet=True).items():
                progress.step(f'setting the lighting of {file_path}')
                files[file_path], _ = patch_config(config, values)
        if options.add_map:
            import maps

            maps.ADD_PROBES = options.add_probes
            progress.step('generating ' + ', '.join(spec.split('=')[0] for spec in options.add_map))
            files.update(maps.add_maps(game, GAME047, options.add_map, log=lambda *args, **kwargs: None))
        return files


class LookCopyTarget(testcopy.TestCopyTarget):
    """The test copy, started with play_047look.bat (its own settings profile, the game's language)."""

    def prepare(self, progress):
        """Stages the test copy, the game's launcher settings and the start script."""
        super().prepare(progress)
        launcher_settings = os.path.join(os.path.dirname(self.game_folder), 'launcher.cfg')
        if os.path.exists(launcher_settings):
            shutil.copy2(launcher_settings, self.staging.path('launcher.cfg'))
        script = read_text(os.path.join(HERE, 'data', 'play_047look.bat'))
        with open(self.staging.path('play_047look.bat'), 'w') as script_file:
            script_file.write(script)

    def start_note(self):
        return f'{self.copy_folder}: start with play_047look.bat'


def main():
    """Reads the command line, then builds the look and the overlay into the test copy (or only the archives)."""
    global GAME069, GAME047
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument(
        '--lut',
        default='average',
        help='0.47 LUT name (textures/color_grading/<name>.dds) or "average" of the l_* level LUTs',
    )
    parser.add_argument('--blueshift', type=float, default=40.0, help='0.47 blueshift (levels: 20..80, most 40)')
    parser.add_argument(
        '--vignette', type=float, default=0.8, help='0.47 vignette_effect_power (levels: 0..2.56; <= 0.1 = off)'
    )
    parser.add_argument(
        '--drop-069-grading', action='store_true', help="skip 0.69's white balance / colour grading (0.47 had none)"
    )
    parser.add_argument(
        '--curve047', action='store_true', help="0.47's exponential tone curve instead of 0.69's filmic one"
    )
    parser.add_argument('--exposure', type=float, default=1.0, help='with --curve047: extra exposure factor')
    parser.add_argument(
        '--scene-lum', type=float, default=0.18, help='with --curve047: assumed average scene luminance L'
    )
    parser.add_argument(
        '--env',
        action='append',
        default=[],
        metavar='NAME=VALUE',
        help='set a value in the maps\' environment objects, e.g. min_auto_exposure_value=11 (repeatable)',
    )
    parser.add_argument(
        '--projects', default=r'^lobby_scene/', help='regex over projects/<...>/client_project the --env values go into'
    )
    parser.add_argument(
        '--add-map',
        action='append',
        default=[],
        metavar='NEW=TEMPLATE',
        help='new evening/rain variant of a 0.69 day map, e.g. level_01/evn_tdm=login_scene/evn_default (maps.py)',
    )
    parser.add_argument(
        '--overlay', help="folder of edited game files (archive paths below it), added last: the map editor's bakes"
    )
    parser.add_argument(
        '--shadows047',
        action='store_true',
        help="0.47's soft sun shadow filter (shadow_mask.hlsl; per-map radius channel not verified yet)",
    )
    parser.add_argument(
        '--fog047',
        action='store_true',
        help="0.47's distance fog in sun_lighting.ps for maps whose fog_density is negative (sun_lighting.hlsl)",
    )
    parser.add_argument(
        '--add-probes', action='store_true', help='also add 0.47 probes that 0.69 lacks (probes.py; under test)'
    )
    parser.add_argument(
        '--game', help="the 0.69 game folder (holds resources.NN.db; default: Steam's Survarium); only read"
    )
    parser.add_argument('--game047', help='the 0.47 game folder: colour grading LUTs, weather data; only read')
    parser.add_argument('--cache', default=os.path.join(ROOT, 'work'), help='archive index cache folder')
    parser.add_argument('--install', help='where the separate game copy goes (needed unless --no-install)')
    parser.add_argument('--out', default=os.path.join(ROOT, 'work'), help='build output (archive, shaders)')
    parser.add_argument('--check-only', action='store_true')
    parser.add_argument(
        '--quick',
        action='store_true',
        help='iteration bake: no reconstruction re-proof, cached shader compiles, '
        'only the archive is rewritten when the copy exists',
    )
    parser.add_argument('--no-install', action='store_true')
    parser.add_argument(
        '--stdin-control', action='store_true', help='a line "cancel" on standard input cancels (the editor: Cancel)'
    )
    parser.add_argument(
        '--existing', action='store_true', help='--install may overwrite a folder not marked as a test copy'
    )
    options = parser.parse_args()
    options.game = game_folders.game_or_exit(options.game)
    if not options.install:
        if not (options.no_install or options.check_only):
            sys.exit('give the folder for the game copy with --install FOLDER (or --no-install)')
        options.no_install = True  # no copy folder: nothing to install
    GAME069, GAME047 = os.path.dirname(os.path.abspath(options.game)), options.game047
    if not os.path.isdir(options.game):
        sys.exit(f'no game folder {options.game}')
    resindex.CACHE = options.cache
    game = os.path.join(GAME069, 'game')
    shipped = shipped_variants(game)
    if options.check_only:
        Progress(1).step('checking the shader reconstruction')
        check_reconstruction(read_text(os.path.join(HERE, 'shaders', 'tone_mapping.hlsl')), distinct(shipped))
        extra_shaders(check_only=True)
        return

    # The look is the base of the map build; the overlay's files override it.
    env_projects = [
        file_path
        for file_path in (list_files(game, 'projects/') if options.env else [])
        if file_path.endswith('/client_project') and re.search(options.projects, file_path)
    ]
    look = Look(options, shipped, env_projects)
    if options.no_install:
        target = ArchiveFolderTarget(game, options.out)
    else:
        copy_folder = os.path.abspath(options.install)
        target = LookCopyTarget(game, copy_folder, options.cache, options.existing, options.quick)
    cancel = model.cancel_from_stdin() if options.stdin_control else None
    pipeline.run(options.overlay or '', game, target, options.cache, look, cancel)


if __name__ == '__main__':
    main()
