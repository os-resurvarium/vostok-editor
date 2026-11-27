"""The open map project behind cli.py: open, build weather variants, save into the overlay and bake."""

import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import binconfig as bc
import maps

GAME069 = None  # the 0.69 game folder: cli.py's --game, else Steam's Survarium (game_folders.game_or_exit)
GAME047 = None  # the 0.47 game folder: cli.py's --game047 (no default)
OVERLAY = os.path.join(ROOT, 'work', 'overlay')
# The test server's map checksum table (None: no table; cli.py's --checksums sets one).
CHECKSUMS = None
BUILD_EXTRA = []  # more build.py arguments (cli.py: game folders, install, cache)
# What a bake rebuilds besides the overlay: the look (lobby exposure) and the weather variants built so far.
BUILD_ARGS = [
    '--env',
    'min_auto_exposure_value=11',
    '--env',
    'max_auto_exposure_value=11',
    '--add-map',
    'level_01/rain_tdm',
    '--add-map',
    'level_01/evn_tdm',
]

# The open project: its name, its config tree, the extra files a new variant needs and the collision of the map it
# is based on (to tell whether collision changed).
state = {'project': None, 'root': None, 'extra': {}, 'base_collision': None}


def i69():
    """Returns the file index of the 0.69 game archives."""
    return maps.index('069', GAME069)


def i47():
    """Returns the file index of the 0.47 game archives."""
    return maps.index('047', GAME047)


def collision_signature(root):
    """Returns what decides the collision world: the collision objects and the client objects' geometry."""
    parts = [bc.flatten(root.get('collision_objects'))]
    for game_object in root.get('client_objects').value:
        geometries = game_object.child('collision_geometries') if game_object.kind() == 0x30 else None
        if geometries is not None:
            parts.append(bc.flatten(geometries))
    return parts


def open_project(project):
    """Opens a project: the overlay's edited copy, else the game's."""
    edited = os.path.join(OVERLAY, 'projects', project, 'client_project')
    file_bytes = (
        open(edited, 'rb').read() if os.path.exists(edited) else i69().read(f'projects/{project}/client_project')
    )
    if file_bytes is None:
        raise ValueError(f'no project {project}')
    state.update(project=project, root=bc.load(file_bytes), extra={})
    base = maps.read_one(GAME069, f'projects/{base_of(project)}/client_project')
    state['base_collision'] = collision_signature(bc.load(base)) if base else None


def base_of(project):
    """Returns the day project a weather variant is built from (evn_tdm -> day_tdm), else the project."""
    level, variant = project.split('/')
    weather, _, rest = variant.partition('_')
    return f'{level}/day_{rest}' if weather in maps.WEATHER and rest else project


def make_variant(project):
    """Builds a new weather variant from the day map and 0.47's weather data and opens it."""
    level, variant = project.split('/')
    files = maps.add_map(GAME069, GAME047, project, None, log=lambda message: None)
    files[f'gameplay/game_modes/{level}_{variant}.options'] = maps.fix_mode(GAME069, level, variant)
    state.update(project=project, root=bc.load(files.pop(f'projects/{project}/client_project')), extra=files)
    state['base_collision'] = collision_signature(
        bc.load(maps.read_one(GAME069, f'projects/{base_of(project)}/client_project'))
    )


def collision_changed():
    """True when the open project's collision differs from the map it is based on."""
    return state['base_collision'] is not None and collision_signature(state['root']) != state['base_collision']


def projects():
    """Returns (every project of the game and the overlay, the weather variants not built yet)."""
    have = {
        path.split('/')[1] + '/' + path.split('/')[2]
        for path in i69().list('projects/')
        if path.endswith('/client_project')
    }
    edited = {
        os.path.relpath(folder, os.path.join(OVERLAY, 'projects')).replace(os.sep, '/')
        for folder, _, names in os.walk(os.path.join(OVERLAY, 'projects'))
        if 'client_project' in names
    }
    return sorted(have | edited), [variant for variant in maps.missing_variants(GAME069) if variant not in edited]


def write_overlay():
    """Writes the open project (and the files a new variant needs) into the overlay."""
    if state['root'] is None:
        raise ValueError('nothing open')
    path = os.path.join(OVERLAY, 'projects', state['project'], 'client_project')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    data = bc.dump(state['root'])
    bc.load(data)  # it must load back before it replaces the file
    open(path, 'wb').write(data)
    for item_path, file_bytes in state['extra'].items():
        if item_path.endswith('/client_project'):
            continue
        dst = os.path.join(OVERLAY, *item_path.split('/'))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'wb').write(file_bytes)


def bake(stream=False):
    """Saves the project, registers its checksum and runs build.py; returns the result for cli.py."""
    # stream=True lets build.py print straight to the console; else its last output goes into 'log'.
    write_overlay()
    project = state['project']
    note = register_checksum(project)
    command = [
        sys.executable,
        '-u',
        '-I',
        os.path.join(HERE, 'build.py'),
        *BUILD_ARGS,
        '--overlay',
        OVERLAY,
        *BUILD_EXTRA,
    ]
    if stream:
        # build.py gets this process's own input and output: the editor's progress lines and its cancel reach it.
        result = subprocess.run(command, cwd=ROOT, stdin=sys.stdin, stdout=sys.stdout, stderr=sys.stderr)
        return {
            'ok': result.returncode == 0,
            'code': result.returncode,
            'log': '',
            'collision_changed': collision_changed(),
            'checksum': note,
        }
    result = subprocess.run(command, capture_output=True, text=True, cwd=ROOT)
    out = (result.stdout + result.stderr)[-3000:]
    return {'ok': result.returncode == 0, 'log': out, 'collision_changed': collision_changed(), 'checksum': note}


def register_checksum(project):
    """Writes the map's collision checksum (computed by checksum.py) into the test server's table; returns a note."""
    # The computed value is trusted for this map only if it reproduces the game's own value for the shipped copy of
    # the same map (it does for 0.47 and for maps built from structures; a full stock 0.69 map still differs).
    if not CHECKSUMS:
        return 'no test server checksum table set'
    import checksum

    try:
        table = json.load(open(CHECKSUMS))
    except OSError:
        table = {}

    def read(path):
        """Returns a file from the overlay, else from the game."""
        overlay_path = os.path.join(OVERLAY, *path.split('/'))
        return open(overlay_path, 'rb').read() if os.path.exists(overlay_path) else i69().read(path)

    try:
        mine = '%x' % checksum.collision_checksum(state['root'], read)[0]
    except Exception as error:
        return f'checksum not computed: {error}'
    base = base_of(project)
    stock = i69().read(f'projects/{base}/client_project')
    # Can the method be trusted for this kind of map? Compare with the game's value for the shipped map.
    if stock is not None and base in table:
        ref = '%x' % checksum.collision_checksum(bc.load(stock), i69().read)[0]
        if ref != table[base]:
            if collision_changed():
                return (
                    f'collision changed, and the computed checksum is not reliable for maps based on {base} yet '
                    f'(computed {ref} for the shipped map, the game says {table[base]}): '
                    'load the map once and take the value from the game log'
                )
            if table.get(project) != table[base]:
                table[project] = table[base]
                json.dump(table, open(CHECKSUMS, 'w'), indent=1)
            return f'test server: {project} uses {base} checksum {table[base]} (collision unchanged)'
    # Trusted (or nothing to compare with): store the computed value.
    changed = table.get(project) != mine
    table[project] = mine
    json.dump(table, open(CHECKSUMS, 'w'), indent=1)
    return f'test server: {project} collision checksum {mine} computed' + (' (new value)' if changed else '')
