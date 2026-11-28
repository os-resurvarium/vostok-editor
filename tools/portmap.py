"""Port a map project from another game version (0.47b2) to 0.69: the converter behind the editor's Tools > Port map."""

# 0.47 and 0.69 projects share their schema except for fields 0.69 added, the environment and the probes; objects keep
# their guid_path across versions. Each source object is merged into its counterpart (same guid_path) in the 0.69
# reference project, else into a typical 0.69 object of its type; probes and fill lights with a counterpart keep
# 0.69's bake. Models, materials and textures 0.69 lacks are ported too.

import argparse
import collections
import math
import os
import statistics
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import binconfig as bc
import dds
import maps
import probes
from maps import num, read_one

MATCH_M = probes.MATCH_M
PLACEMENT = (
    'position',
    'rotation',
    'scale',
    'pivot',
    'name',
    'full_name',
    'guid_path',
    'probe_side_width',
    'use_parallax_correction',
    'priority',
    'is_enabled',
    'enabled',
)
LIT = ('environment_probe', 'ambient_light')  # with a counterpart: 0.69's lighting values, source placement


class Report:
    """What a port did: counted events (`counts`) and free-text notes, printed at the end."""

    def __init__(self):
        self.counts = collections.Counter()
        self.notes = []

    def note(self, text):
        self.notes.append(text)


def vec(node):
    """The floats of a float-vector node."""
    return struct.unpack(f'<{len(node.value) // 4}f', node.value)


def merge(src, tmpl, rep, ctx):
    """tmpl's structure, src's values where src has the same field with a compatible type."""
    # `rep` collects what was dropped; `ctx` is the field path for those messages.
    # Different kinds: numbers and bools convert into the template's kind, anything else keeps the template's value.
    source_kind, template_kind = src.kind(), tmpl.kind()
    if source_kind != template_kind:
        if {source_kind, template_kind} <= {0x00, 0x10, 0x20}:
            node = tmpl.copy()
            if template_kind == 0x20:
                node.set_float(num(src) if source_kind != 0x00 else float(src.value))
            else:
                node.value = int(num(src)) & 0xFFFFFFFF if source_kind == 0x20 else src.value
            return node
        rep.counts[f'type changed, 0.69 default kept: {ctx}'] += 1
        return tmpl.copy()
    if (
        template_kind == 0x30
        and tmpl.value
        and src.value
        and not ({child.name for child in src.value} & {child.name for child in tmpl.value})
        and all(child.name.startswith(b'<') for child in src.value)
    ):
        node = tmpl.copy()  # a table keyed by guids: the source's entries, under their own guids
        node.value = [merge(child, tmpl.value[0], rep, ctx + '{}') for child in src.value]
        for entry, child in zip(node.value, src.value, strict=True):
            entry.name, entry.hash = child.name, child.hash
        node.name, node.hash = src.name, src.hash
        return node

    # A table: merge each template field with the source's field of the same name; source-only fields are dropped.
    if template_kind == 0x30:
        node = tmpl.copy()
        names = {child.name for child in tmpl.value}
        node.value = [
            merge(src.child(child.name.decode()), child, rep, f'{ctx}.{child.name.decode()}')
            if src.child(child.name.decode()) is not None
            else child.copy()
            for child in tmpl.value
        ]
        for child in src.value:
            if child.name not in names:
                rep.counts[f'0.47-only field dropped: {ctx}.{child.name.decode()}'] += 1
        return node

    # An array: the source's elements, each merged into the template's first element when their kinds match.
    if template_kind == 0x40:
        node = tmpl.copy()
        node.value = [
            merge(element, tmpl.value[0], rep, ctx + '[]')
            if tmpl.value and element.kind() == tmpl.value[0].kind()
            else element.copy()
            for element in src.value
        ]
        return node

    # A value: the source's, unless a float vector changed its length.
    if template_kind in (0x60, 0x70, 0x80) and len(src.value) != len(tmpl.value):
        return tmpl.copy()
    node = tmpl.copy()
    node.type, node.extra, node.count, node.value = src.type, src.extra, src.count, src.value
    node.name, node.hash = src.name, src.hash
    return node


def typical(objs):
    """The object whose field set is the most common one (skips optional extras such as visual_name)."""
    sets = collections.Counter(
        tuple(sorted(child.name for child in game_object.value)) for game_object in objs if game_object.kind() == 0x30
    )
    if not sets:
        return None
    best = sets.most_common(1)[0][0]
    return next(
        game_object
        for game_object in objs
        if game_object.kind() == 0x30 and tuple(sorted(child.name for child in game_object.value)) == best
    )


def type_of(game_object):
    """The object's game_object_type text, or None."""
    type_node = game_object.child('game_object_type') if game_object.kind() == 0x30 else None
    return type_node.text() if type_node is not None else None


class Templates:
    """0.69 objects to convert into: per client type, per server list, plus the reference's counterparts by guid."""

    def __init__(self, i69, ref):
        """Collects typical objects from the reference and up to 40 other 0.69 projects (`i69`: 0.69's index)."""
        self.by_type, self.server, self.guid = {}, {}, {}
        roots = [ref] + [
            bc.load(i69.read(file_path))
            for file_path in sorted(i69.list('projects/'))
            if file_path.endswith('/client_project')
        ][:40]
        for root in roots:
            client_objects = root.get('client_objects')
            groups = collections.defaultdict(list)
            for game_object in client_objects.value if client_objects is not None else []:
                if type_of(game_object):
                    groups[type_of(game_object)].append(game_object)
            for type_name, objs in groups.items():
                self.by_type.setdefault(type_name, typical(objs))
            server_objects = root.get('server_objects')
            for lst in server_objects.value if server_objects is not None else []:
                if lst.kind() == 0x40 and lst.value:
                    self.server.setdefault(lst.name.decode(), typical(lst.value))

        # The reference's objects by guid_path: the counterparts of the source's objects.
        for path in ('client_objects', 'server_objects.logic_objects'):
            arr = ref.get(path)
            for game_object in arr.value if arr is not None else []:
                guid = game_object.child('guid_path') if game_object.kind() == 0x30 else None
                if guid is not None:
                    self.guid[guid.text()] = game_object


def pack_dir(direction):
    """Packs a unit vector into 0.69's float (unpacked by g_stage_default.vs: frac(f * (1, 256, 65536)) * 2 - 1)."""
    quantized = [min(255, max(0, int(round((component + 1) * 128)))) for component in direction]
    return struct.pack('<f', (quantized[0] * 65536 + quantized[1] * 256 + quantized[2]) / 16777216.0)


def unpack_069(packed):
    """The vector in 0.69's 4-byte packed float."""
    packed_float = struct.unpack('<f', packed)[0]
    return [((packed_float * scale) % 1.0) * 2 - 1 for scale in (1, 256, 65536)]


def unpack_047(packed):
    """The unit vector in 0.47's 4 packed bytes (B, G, R order = z, y, x)."""
    direction = [packed[2] / 127.5 - 1, packed[1] / 127.5 - 1, packed[0] / 127.5 - 1]
    length = math.sqrt(sum(component * component for component in direction)) or 1.0
    return [component / length for component in direction]


def convert_mesh(mesh):
    """0.47 converted_model -> 0.69: direction vectors repacked; chunk 113 (bounds, same layout) -> 114."""
    # The file is a list of chunks "u32 type, u32 size, data". Chunk 3 = vertices: u32 count, then per vertex
    # 12 bytes of position and three packed directions (4 bytes each), then the rest.
    out, offset = bytearray(), 0
    while offset + 8 <= len(mesh):
        chunk_type, size = struct.unpack_from('<2I', mesh, offset)
        body = bytearray(mesh[offset + 8 : offset + 8 + size])
        if chunk_type == 3 and size >= 4:
            vertex_count = struct.unpack_from('<I', body, 0)[0]
            stride = (size - 4) // vertex_count if vertex_count else 0
            first = struct.unpack_from('<3f', body, 4 + 12) if vertex_count else (0, 0, 0)
            # Only directions still in 0.47's byte packing (0.69's packed floats lie in 0..1).
            if (
                vertex_count and stride >= 28 and not all(0.0 <= packed_float <= 1.0 for packed_float in first)
            ):
                for vertex in range(vertex_count):
                    direction_offset = 4 + vertex * stride + 12
                    body[direction_offset : direction_offset + 12] = b''.join(
                        pack_dir(unpack_047(body[direction_offset + 4 * axis : direction_offset + 4 * axis + 4]))
                        for axis in range(3)
                    )
        if chunk_type == 113:
            chunk_type = 114
        out += struct.pack('<2I', chunk_type, len(body)) + body
        offset += 8 + size
    return bytes(out)


def port_model(i47, name):
    """{archive path: bytes} of a 0.47 model's files, meshes converted to 0.69 (`i47`: 0.47's index)."""
    base = f'models/{name}.model/'
    files = {}
    for file_path in i47.list(base):
        rel = file_path[len(base) :]
        if rel.startswith('hq_collision/'):
            continue  # 0.47-only (0.69 dropped it)
        data = i47.read(file_path)
        files[file_path] = convert_mesh(data) if rel.endswith('/converted_model') else data
    return files


TEXTURE_KEYS = {'texture_diffuse': 't_albedo', 'texture_normal': 't_normal'}
SWITCH_KEYS = {'use_tdiffuse': 'use_t_albedo', 'use_nmap': 'use_t_normal'}


def set_param(effect, key, src_value_node):
    """Copies a value into the effect parameter `key` if that exists and has the same kind."""
    param = effect.child(key)
    value_node = param.child('value') if param is not None else None
    if value_node is None or src_value_node is None:
        return
    if value_node.kind() == src_value_node.kind():
        value_node.type, value_node.extra, value_node.count, value_node.value = (
            src_value_node.type,
            src_value_node.extra,
            src_value_node.count,
            src_value_node.value,
        )


def port_material(i47, i69, name, rep):
    """A 0.47 material as 0.69 material bytes (merged into a 0.69 material with the same stage), or None."""
    # Find the material's main stage and a 0.69 material that has it.
    src = bc.load(i47.read(f'material_instances/{name}.material'))
    stages = [
        stage_node.name.decode()
        for stage_node in src.get('material').value
        if stage_node.name not in (b'instance', b'common')
    ]
    stage = 'g_stage' if 'g_stage' in stages else (stages[0] if stages else None)
    tmpl_name = {'g_stage': 'props/cover/plywood'}.get(stage)
    tmpl = None
    if tmpl_name:
        tmpl = bc.load(i69.read(f'material_instances/{tmpl_name}.material'))
    else:
        for file_path in i69.list('material_instances/'):
            candidate = bc.load(i69.read(file_path))
            if candidate.get(f'material.{stage}') is not None:
                tmpl = candidate
                break
    if tmpl is None:
        rep.note(f'material {name}: no 0.69 material with stage {stage}')
        return None
    # Merge, then move the keys 0.69 renamed (textures, switches, colour, two-sided).
    out = merge(src, tmpl, Report(), 'material')
    e_out, e_src = out.get(f'material.{stage}.effect'), src.get(f'material.{stage}.effect')
    if stage == 'g_stage' and e_out is not None and e_src is not None:
        for k47, k69 in {**TEXTURE_KEYS, **SWITCH_KEYS}.items():
            set_param(e_out, k69, e_src.get(f'{k47}.value'))
        if e_src.get('constant_diffuse.value') is not None:
            set_param(e_out, 'albedo_color', e_src.get('constant_diffuse.value'))
        two_sided_src = e_src.get('two_sided.value')
        two_sided_out = out.get('material.g_stage.two_sided.value')
        if two_sided_src is not None and two_sided_out is not None:
            two_sided_out.value = two_sided_src.value
        use_smoothness = e_out.get('use_t_smoothness.value')
        if use_smoothness is not None:
            use_smoothness.value = 0  # 0.47 had roughness maps (inverse meaning): constant smoothness
    return bc.dump(out)


def texture_names(material_bytes):
    """The texture names a material refers to (string values of t_* / texture* parameters)."""
    out = set()
    for path, kind, _, _, leaf_value in bc.flatten(bc.load(material_bytes)):
        leaf = path.split('.')
        if (
            kind & 0xF0 == 0x50
            and leaf[-1] == 'value'
            and (leaf[-2].startswith('t_') or leaf[-2].startswith('texture'))
        ):
            texture = leaf_value.rstrip(b'\0').decode('utf-8', 'replace')
            if texture:
                out.add(texture)
    return out


def calibration(ref69, ref47, i69, i47):
    """Returns (specular, diffuse, matches): median 0.69 / 0.47 brightness factors x 2^EV over matched probes."""
    # Matched = a 0.69 probe and its 0.47 counterpart (same guid, within MATCH_M). EV: the probe's capture exposure.
    # A probe without a guid_path has no counterpart.
    d47 = {
        probe.child('guid_path').text(): probe
        for probe in probes.objects(ref47, 'environment_probe')
        if probe.child('guid_path') is not None
    }
    spec, diff = [], []
    for probe in probes.objects(ref69, 'environment_probe'):
        if probe.child('guid_path') is None:
            continue
        probe47 = d47.get(probe.child('guid_path').text())
        if probe47 is None or math.dist(vec(probe47.child('position')), vec(probe.child('position'))) > MATCH_M:
            continue
        c47 = i47.read(f'textures/{probe47.child("texture").text()}.dds')
        c69 = i69.read(f'textures/environment_probes/{probe.child("texture").text()}.dds')
        if not (c47 and c69):
            continue
        exposure = (
            num(probe.child('capture_exposure_value')) if probe.child('capture_exposure_value') is not None else 13.0
        )
        spec.append(
            probes.lum(dds.mean_radiance(c69, dds.radiance_069))
            / max(1e-9, probes.lum(dds.mean_radiance(c47, dds.radiance_047)))
            * 2**exposure
        )
        diff.append(
            probes.lum(vec(probe.child('sh_coefficient_0')))
            / max(1e-9, probes.lum(probes.sh_of(c47, dds.radiance_047)[0]))
            * 2**exposure
        )
    if not diff:
        return None
    return statistics.median(spec), statistics.median(diff), len(diff)


def reference_of(project):
    """The 0.69 project to take objects from: level_08/day_tdm_v2 -> level_08/day_tdm, rain/evn -> day."""
    level, variant = project.split('/')
    parts = variant.split('_')
    if parts[0] in maps.WEATHER:
        parts[0] = 'day'
    if len(parts) > 2 and parts[-1].startswith('v') and parts[-1][1:].isdigit():
        parts = parts[:-1]
    return f'{level}/{"_".join(parts)}'


def port(game69, game47, source, new_name=None, reference=None, log=print, weather047=False):
    """Ports the 0.47 project `source`; returns the new project's files {archive path: bytes}."""
    # The environment is the 0.69 reference's; weather047 (an explicit choice) translates it by 0.47's ratios and
    # takes 0.47's sun position.
    # Load the source and pick the 0.69 reference project (same map) to take 0.69 objects and lighting from.
    i69, i47 = maps.index('069', game69), maps.index('047', game47)
    new_name = new_name or source
    level, variant = new_name.split('/')
    config_bytes = i47.read(f'projects/{source}/client_project')
    if config_bytes is None:
        raise SystemExit(f'the source game has no projects/{source}')
    src = bc.load(config_bytes)
    reference = reference or reference_of(source)
    if i69.read(f'projects/{reference}/client_project') is None:
        cands = sorted(
            file_path
            for file_path in i69.list(f'projects/{source.split("/")[0]}/')
            if file_path.endswith('/client_project')
        )
        if not cands:
            raise SystemExit(
                f'no 0.69 project of {source.split("/")[0]} to take 0.69 objects and lighting from (--reference)'
            )
        reference = cands[0].split('/', 1)[1].rsplit('/', 1)[0]
    ref69 = bc.load(i69.read(f'projects/{reference}/client_project'))
    d47ref = i47.read(f'projects/{reference}/client_project')
    ref47 = bc.load(d47ref) if d47ref else None
    rep, templates = Report(), Templates(i69, ref69)
    files = {}

    # Start from the reference project; take the source's map bounds, camera and name.
    out = ref69.copy()
    for key in ('levelmap_max', 'levelmap_min', 'camera'):
        source_node, target_node = src.child(key), out.child(key)
        if source_node is not None and target_node is not None:
            out.value[[child.name for child in out.value].index(key.encode())] = merge(
                source_node, target_node, rep, key
            )
    if out.child('project_name') is not None and src.child('project_name') is not None:
        out.child('project_name').set_text(src.child('project_name').text())

    # meshes and collision
    rv_t = typical(ref69.get('render_visuals').value)
    out.get('render_visuals').value = [
        merge(game_object, rv_t, rep, 'render_visuals') for game_object in src.get('render_visuals').value
    ]
    co_t = {
        entry: typical(
            [
                game_object
                for game_object in ref69.get('collision_objects').value
                if game_object.child('model_name').text().endswith(entry)
            ]
            or ref69.get('collision_objects').value
        )
        for entry in ('/collision', '/walker_collision')
    }
    out.get('collision_objects').value = []
    for game_object in src.get('collision_objects').value:
        model = game_object.child('model_name').text()
        out.get('collision_objects').value.append(
            merge(
                game_object,
                co_t['/walker_collision' if model.endswith('walker_collision') else '/collision'],
                rep,
                'collision_objects',
            )
        )

    # assets 0.69 lacks: models, their materials and the materials' textures
    need = sorted(
        {game_object.child('model_name').text() for game_object in out.get('render_visuals').value}
        - {file_path.split('.model/')[0][7:] for file_path in i69.files if file_path.endswith('.model/settings')}
    )
    have_files = set(i69.files)
    for model in need:
        if f'models/{model}.model/settings' not in i47.files:
            rep.note(f'model {model}: in neither game (left as is)')
            continue
        model_files = port_model(i47, model)
        files.update(model_files)
        have_files |= set(model_files)
        if not any(file_path.startswith(f'models/{model}.model/collision/') for file_path in model_files):
            rep.note(f'model {model}: render only (0.47 collision only as hq_collision)')
        for file_path in model_files:
            if not file_path.endswith('/settings'):
                continue
            for path, kind, _, _, value in bc.flatten(bc.load(model_files[file_path])):
                if path.endswith('.material_name') and kind & 0xF0 == 0x50:
                    mat = value.rstrip(b'\0').decode()
                    material_path = f'material_instances/{mat}.material'
                    if material_path in i69.files or material_path in files or material_path not in i47.files:
                        continue
                    material_data = port_material(i47, i69, mat, rep)
                    if material_data is None:
                        continue
                    files[material_path] = material_data
                    for texture_name in texture_names(material_data):
                        for ext in ('.dds', '.options'):
                            texture_path = f'textures/{texture_name}{ext}'
                            if texture_path not in i69.files and texture_path in i47.files:
                                files[texture_path] = i47.read(texture_path)
    rep.counts['models ported from 0.47'] = len(
        [model for model in need if f'models/{model}.model/settings' in i47.files]
    )
    kept = []
    for game_object in out.get('collision_objects').value:  # references must exist in the target
        model = game_object.child('model_name').text().replace('resources/', '', 1)
        if (
            any(
                file_path.startswith(model + '/')
                for file_path in (have_files if model.split('.model/')[0][7:] in need else ())
            )
            or model.split('.model/')[0][7:] not in need
        ):
            kept.append(game_object)
        else:
            rep.counts['collision objects dropped (model has no 0.69-format collision)'] += 1
    out.get('collision_objects').value = kept

    # client objects (+ 0.47 damage zones -> server)
    # Probe brightness calibration: from the reference pair, else from the first other map that has both versions.
    cal = calibration(ref69, ref47, i69, i47) if ref47 is not None else None
    if cal is None:  # no pair for this map: the 0.47 -> 0.69 bake scale of another one
        for pair_project in ('level_01/day_tdm', 'level_08/day_tdm', 'level_03/day_tdm'):
            a69, a47 = (
                i69.read(f'projects/{pair_project}/client_project'),
                i47.read(f'projects/{pair_project}/client_project'),
            )
            if a69 and a47:
                cal = calibration(bc.load(a69), bc.load(a47), i69, i47)
                if cal:
                    rep.note(
                        f'probe calibration borrowed from {pair_project} ({cal[2]} matched probes): no 0.47 {reference}'
                    )
                    break
    # The reference's typical 0.47 probe multipliers: a converted probe is scaled by its own relative to these.
    src_env = maps.first_env(src)
    ref47_mults = (
        {
            entry: statistics.median(
                [
                    probes.mults(probe, maps.first_env(ref47), entry)
                    for probe in probes.objects(ref47, 'environment_probe')
                ]
                or [1.0]
            )
            for entry in ('diffuse', 'specular')
        }
        if ref47 is not None
        else {'diffuse': 1.0, 'specular': 1.0}
    )
    client, zones = [], []
    for game_object in src.get('client_objects').value:
        type_name = type_of(game_object)
        if type_name == 'environment':
            client.append(game_object.copy())
            continue  # replaced below
        if type_name == 'damage_zone':
            zone_template = templates.server.get('damage_zones')
            if zone_template is None:
                rep.counts['damage zones dropped (no 0.69 template)'] += 1
            else:
                zones.append(merge(game_object, zone_template, rep, 'damage_zones'))
                rep.counts['damage zones moved to server_objects'] += 1
            continue
        # With a counterpart: lit objects keep 0.69's bake and take the source's placement, others are merged.
        guid = game_object.child('guid_path').text() if game_object.child('guid_path') is not None else None
        counterpart = templates.guid.get(guid)
        if counterpart is not None and type_of(counterpart) == type_name:
            if type_name in LIT and not (
                type_name == 'environment_probe'
                and math.dist(vec(game_object.child('position')), vec(counterpart.child('position'))) > MATCH_M
            ):
                new = counterpart.copy()
                for entry in PLACEMENT:
                    source_node, target_node = game_object.child(entry), new.child(entry)
                    if source_node is not None and target_node is not None and source_node.kind() == target_node.kind():
                        target_node.type, target_node.extra, target_node.count, target_node.value = (
                            source_node.type,
                            source_node.extra,
                            source_node.count,
                            source_node.value,
                        )
                client.append(new)
                rep.counts[f'{type_name}: 0.69 bake of the same object'] += 1
                continue
            new = merge(game_object, counterpart, rep, type_name)
            rep.counts['objects with a 0.69 counterpart'] += 1
            if type_name != 'environment_probe':
                client.append(new)
                continue
        else:
            template = templates.by_type.get(type_name)
            if template is None:
                rep.counts[f'dropped, type unknown to 0.69: {type_name}'] += 1
                continue
            new = merge(game_object, template, rep, type_name)
        if type_name == 'environment_probe':  # no 0.69 bake fits: convert the 0.47 one
            if cal is None:
                rep.counts['probes without lighting (no calibration pair)'] += 1
            else:
                cube = i47.read(f'textures/{game_object.child("texture").text()}.dds')
                if cube:
                    # Write the re-encoded cube and its options file, then the SH9 from the same cube.
                    exposure = (
                        num(new.child('capture_exposure_value'))
                        if new.child('capture_exposure_value') is not None
                        else 13.0
                    )
                    m_s = probes.mults(game_object, src_env, 'specular') / ref47_mults['specular']
                    m_d = probes.mults(game_object, src_env, 'diffuse') / ref47_mults['diffuse']
                    tex = f'{level}/{variant}/047_{(guid or "probe")[-37:-1]}'
                    files[f'textures/environment_probes/{tex}.dds'] = dds.convert_047_to_069(
                        cube, cal[0] / 2**exposure * m_s
                    )
                    opts = next(
                        file_path
                        for file_path in i69.list('textures/environment_probes/')
                        if file_path.endswith('.options')
                    )
                    files[f'textures/environment_probes/{tex}.options'] = i69.read(opts)
                    new.child('texture').set_text(tex)
                    sh = probes.sh_of(cube, dds.radiance_047)
                    for entry in range(9):
                        probes.set_vec(
                            new.child(f'sh_coefficient_{entry}'),
                            [child * cal[1] / 2**exposure * m_d for child in sh[entry]],
                        )
                    rep.counts['probes converted from their 0.47 cube'] += 1
                else:
                    rep.counts['probes without a 0.47 cube'] += 1
        elif type_name == 'ambient_light':
            rep.counts['fill lights without counterpart (0.69 defaults for the new fields)'] += 1
        else:
            rep.counts['objects from a type template'] += 1
        client.append(new)
    out.get('client_objects').value = client

    # server objects
    so_out, so_src = out.get('server_objects'), src.get('server_objects')
    for lst in so_out.value:
        if lst.kind() != 0x40:
            continue
        name = lst.name.decode()
        source_node = so_src.child(name) if so_src is not None else None
        if name == 'logic_objects':
            continue  # environments: below
        template = templates.server.get(name)
        if source_node is not None and source_node.kind() == 0x40 and template is not None:
            lst.value = [merge(game_object, template, rep, name) for game_object in source_node.value]
        elif source_node is not None and source_node.kind() == 0x40:
            lst.value = [game_object.copy() for game_object in source_node.value]
        if name == 'damage_zones':
            lst.value += zones

    # environment: the reference's, with weather047 x 0.47 source / reference ratios
    ref_env = maps.first_env(ref69)
    sun_tint = maps.first_env(bc.load(read_one(game69, 'projects/login_scene/rain_default/client_project'))).child(
        'sun_tint'
    )
    for arr, slot in maps.env_slots(out):
        env = ref_env.copy()
        if weather047 and ref47 is not None:
            maps.translate_env(env, ref_env, maps.first_env(ref47), src_env, sun_tint)
        for name in maps.SUN_FROM_047 if weather047 else ():
            source_node = src_env.child(name)
            if source_node is not None and source_node.kind() in (0x10, 0x20):
                maps.set_all(env, name, num(source_node))
        arr.value[slot] = env
    rep.counts[
        'environment: 0.69 reference translated by 0.47 ratios'
        if weather047 and ref47 is not None
        else 'environment: 0.69 reference as is'
    ] += 1

    # Write the project (and load it back as a check), then report.
    files[f'projects/{new_name}/client_project'] = bc.dump(out)
    bc.load(files[f'projects/{new_name}/client_project'])
    mode = f'gameplay/game_modes/{level}_{variant}.options'
    if i69.read(mode) is not None:
        rep.note(f'mode config: 0.69 still has {mode}')
    else:
        rep.note(
            f'mode config: none in 0.69 for {level}_{variant} (not playable as a match until one is added; the editor can still open it)'
        )
    rep.note('collision: new project = new collision checksum; the server has to learn it')
    log(
        f'{source} -> {new_name}  (0.69 reference {reference}'
        + (f'; probe calibration from {cal[2]} matched probes)' if cal else ')')
    )
    for entry, value in sorted(rep.counts.items(), key=lambda pair: (-pair[1], pair[0]))[:40]:
        log(f'  {value:5d}  {entry}')
    for note in rep.notes:
        log('  ' + note)
    return files


def verify(game69, game47, log=print):
    """Tests the converters on what both versions ship, where the 0.69 answer is known."""
    # Models both versions have: convert 0.47's mesh and compare it with 0.69's, vertex by vertex.
    i69, i47 = maps.index('069', game69), maps.index('047', game47)
    shared = sorted(
        file_path.split('.model/')[0]
        for file_path in i47.files
        if file_path.endswith('.model/settings') and file_path in i69.files
    )
    ok = bad = 0
    worst = 0.0
    diffs = collections.Counter()
    for model_path in shared[:: max(1, len(shared) // 300)]:
        conv = port_model(i47, model_path[7:])
        for file_path, converted in conv.items():
            real = i69.read(file_path)
            if real is None:
                diffs['file not in 0.69: ' + file_path.split('.model/')[1].split('/')[0]] += 1
                continue
            if not file_path.endswith('/converted_model'):
                diffs['same' if converted == real else 'differs: ' + file_path.split('.model/')[1].split('/')[-1]] += 1
                continue
            if len(converted) != len(real) or converted[:12] != real[:12]:
                diffs['mesh re-exported in 0.69 (layout differs)'] += 1
                continue
            vertex_count, size = struct.unpack_from('<I', converted, 8)[0], struct.unpack_from('<I', converted, 4)[0]
            stride = (size - 4) // vertex_count if vertex_count else 0
            if stride not in (28, 32):
                diffs[f'skipped stride {stride}'] += 1
                continue
            # Positions and the rest must be equal, directions close (they are re-quantized).
            same = True
            for entry in range(vertex_count):
                ported, shipped = 12 + entry * stride, 12 + entry * stride
                if (
                    converted[ported : ported + 12] != real[shipped : shipped + 12]
                    or converted[ported + 24 : ported + stride] != real[shipped + 24 : shipped + stride]
                ):
                    same = False
                    break
                for axis in range(3):
                    ported_value, shipped_value = (
                        unpack_069(converted[ported + 12 + 4 * axis : ported + 16 + 4 * axis]),
                        unpack_069(real[shipped + 12 + 4 * axis : shipped + 16 + 4 * axis]),
                    )
                    worst = max(worst, max(abs(other - value) for other, value in zip(ported_value, shipped_value)))
            rest_same = (
                converted[8 + size : 8 + size + 8 + struct.unpack_from('<I', converted, 8 + size + 4)[0]]
                == real[8 + size : 8 + size + 8 + struct.unpack_from('<I', real, 8 + size + 4)[0]]
            )
            if same and rest_same:
                ok += 1
            else:
                bad += 1
                diffs['mesh: positions / uv / indices differ (re-exported)'] += 1
    log(
        f'models: {ok} meshes convert to 0.69 (positions, uv, indices identical; directions within {worst:.4f}), {bad} differ (re-exported in 0.69)'
    )
    for entry, value in diffs.most_common(8):
        log(f'  {value:5d}  {entry}')
    # materials both versions have: do the ported key fields match 0.69's own?
    keys = ('t_albedo', 't_normal', 'use_alpha_test', 'alpha_ref', 'use_t_albedo', 'use_t_normal')
    agree = collections.Counter()
    total = 0
    mats = sorted(file_path for file_path in i47.list('material_instances/') if file_path in i69.files)
    for file_path in mats[:: max(1, len(mats) // 200)]:
        name = file_path[len('material_instances/') : -len('.material')]
        try:
            material_data = port_material(i47, i69, name, Report())
        except Exception:
            continue
        if material_data is None:
            continue
        ported, shipped = bc.load(material_data), bc.load(i69.read(file_path))
        if ported.get('material.g_stage.effect') is None or shipped.get('material.g_stage.effect') is None:
            continue
        total += 1
        for entry in keys:
            ported_value, shipped_value = (
                ported.get(f'material.g_stage.effect.{entry}.value'),
                shipped.get(f'material.g_stage.effect.{entry}.value'),
            )
            agree[entry] += (
                ported_value is not None and shipped_value is not None and ported_value.value == shipped_value.value
            )
    log(
        f'materials: {total} g_stage materials ported and compared with 0.69\'s: '
        + ', '.join(f'{entry} {agree[entry] / max(1, total):.0%}' for entry in keys)
    )
    # a whole map with a known answer: 0.47 level_08/day_tdm -> compare with 0.69's level_08/day_tdm
    files = port(game69, game47, 'level_08/day_tdm', 'level_08/porttest', 'level_08/day_tdm', log=lambda message: None)
    ported = bc.load(files['projects/level_08/porttest/client_project'])
    shipped = bc.load(i69.read('projects/level_08/day_tdm/client_project'))
    count = lambda root: collections.Counter(type_of(game_object) for game_object in root.get('client_objects').value)
    ported_counts, shipped_counts = count(ported), count(shipped)
    log(
        f'map level_08/day_tdm from 0.47 vs 0.69\'s own: meshes {len(ported.get("render_visuals").value)} / {len(shipped.get("render_visuals").value)}, '
        f'collision {len(ported.get("collision_objects").value)} / {len(shipped.get("collision_objects").value)}'
    )
    log(
        '  client objects per type (ported / 0.69): '
        + ', '.join(
            f'{type_name} {ported_counts[type_name]}/{shipped_counts[type_name]}'
            for type_name in sorted(set(ported_counts) | set(shipped_counts))
        )
    )
    ported_probes = {
        game_object.child('guid_path').text(): game_object
        for game_object in probes.objects(ported, 'environment_probe')
    }
    same_sh = sum(
        1
        for game_object in probes.objects(shipped, 'environment_probe')
        if game_object.child('guid_path').text() in ported_probes
        and ported_probes[game_object.child('guid_path').text()].child('sh_coefficient_0').value
        == game_object.child('sh_coefficient_0').value
    )
    log(f'  probes with 0.69\'s own bake: {same_sh} of {len(probes.objects(shipped, "environment_probe"))}')


def main():
    """Command line: port one project into an overlay folder, --verify the converters, or --list portable maps."""
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--game', required=True)
    parser.add_argument('--game047', required=True)
    parser.add_argument('--source')
    parser.add_argument('--as', dest='new')
    parser.add_argument('--reference')
    parser.add_argument('--overlay')
    parser.add_argument('--cache')
    parser.add_argument('--weather047', action='store_true', help="the 0.47 map's weather instead of the 0.69 map's")
    parser.add_argument('--verify', action='store_true')
    parser.add_argument('--list', action='store_true', help='source projects the target lacks')
    options = parser.parse_args()
    if options.cache:
        maps.resindex.CACHE = options.cache
    if options.verify:
        verify(options.game, options.game047)
        return
    if options.list:
        i69, i47 = maps.index('069', options.game), maps.index('047', options.game047)
        mine = {file_path for file_path in i69.files if file_path.endswith('/client_project')}
        for file_path in sorted(
            file_path
            for file_path in i47.files
            if file_path.startswith('projects/') and file_path.endswith('/client_project') and file_path not in mine
        ):
            print('source', file_path[len('projects/') : -len('/client_project')])
        return
    if not (options.source and options.overlay):
        parser.error('--source and --overlay are needed (or --verify / --list)')
    files = port(
        options.game, options.game047, options.source, options.new, options.reference, weather047=options.weather047
    )
    for file_path, file_bytes in files.items():
        dst = os.path.join(options.overlay, *file_path.split('/'))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'wb').write(file_bytes)
    print(f'{len(files)} files into {options.overlay}')


if __name__ == '__main__':
    main()
