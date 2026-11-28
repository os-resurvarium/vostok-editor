"""The open map project behind cli.py: open, build weather variants and save into the overlay."""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import binconfig as bc
import maps

GAME069 = None  # the 0.69 game folder: cli.py's --game, else Steam's Survarium (game_folders.game_or_exit)
GAME047 = None  # the 0.47 game folder: cli.py's --game047 (no default)
OVERLAY = os.path.join(ROOT, 'work', 'overlay')

# The open project: its name, its config tree and the extra files a new variant needs.
state = {'project': None, 'root': None, 'extra': {}}


def i69():
    """Returns the file index of the 0.69 game archives."""
    return maps.index('069', GAME069)


def i47():
    """Returns the file index of the 0.47 game archives."""
    return maps.index('047', GAME047)


def open_project(project):
    """Opens a project: the overlay's edited copy, else the game's."""
    edited = os.path.join(OVERLAY, 'projects', project, 'client_project')
    file_bytes = (
        open(edited, 'rb').read() if os.path.exists(edited) else i69().read(f'projects/{project}/client_project')
    )
    if file_bytes is None:
        raise ValueError(f'no project {project}')
    state.update(project=project, root=bc.load(file_bytes), extra={})


def make_variant(project):
    """Builds a new weather variant from the day map and 0.47's weather data and opens it."""
    level, variant = project.split('/')
    files = maps.add_map(GAME069, GAME047, project, None, log=lambda message: None)
    files[f'gameplay/game_modes/{level}_{variant}.options'] = maps.fix_mode(GAME069, level, variant)
    state.update(project=project, root=bc.load(files.pop(f'projects/{project}/client_project')), extra=files)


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
