"""Command line for the compiled map editor (Vostok Editor): the steps it leaves to the Python pipeline.

    python -I cli.py [paths] variants                  # evening / rain variants not built yet: "variant <project>"
    python -I cli.py [paths] variant level_01/rain_tdm # build one into the overlay (maps.py; needs --game047)
    python -I cli.py [paths] portlist                  # maps the 0.47 folder has and the game lacks: "source <project>"
    python -I cli.py [paths] port level_08/day_tdm_v2 [NEW_NAME]   # port one into the overlay (portmap.py)
    python -I cli.py [paths] verify                    # the converters against what both versions ship
    python -I cli.py [paths] apply-tuning FILE.json            # an in-game editor tuning file -> the map's environment
    python -I cli.py [paths] bake level_01/rain_tdm [-- build.py arguments]
                                                       # checksum note + build.py (look + map build pipeline)
paths (the editor passes all of them; --game defaults to Steam's Survarium, --overlay to map_project.py's):
    --game DIR       0.69 game folder (resources.NN.db), only read      --game047 DIR   0.47 game folder, only read
    --overlay DIR    edited files (the editor saves client_project here)  --cache DIR     archive index cache + build output
    --install DIR    the test copy bake writes                            --checksums F   test server checksum table (optional)
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game_folders
import map_project


def main(argv):
    """Runs one command; returns the process exit code."""
    # The arguments after -- go on to build.py (bake command).
    extra = argv[argv.index('--') + 1 :] if '--' in argv else []
    argv = argv[: argv.index('--')] if '--' in argv else argv
    parser = argparse.ArgumentParser(add_help=False)
    for key in ('--game', '--game047', '--overlay', '--cache', '--install', '--checksums'):
        parser.add_argument(key)
    parser.add_argument('command', nargs='?')
    parser.add_argument('project', nargs='?')
    parser.add_argument('target', nargs='?')
    args = parser.parse_args(argv)
    if args.command:
        map_project.GAME069 = game_folders.game_or_exit(args.game)
    if args.game047 is not None:
        map_project.GAME047 = args.game047 or None
    if args.overlay:
        map_project.OVERLAY = args.overlay
    if args.checksums is not None:
        map_project.CHECKSUMS = args.checksums or None
    if args.cache:
        map_project.maps.resindex.CACHE = args.cache
    need047 = lambda: (
        map_project.GAME047
        and os.path.isdir(map_project.GAME047)
        or sys.exit('this needs a 0.47 reference game folder (--game047)')
    )

    if args.command == 'variants':
        need047()
        for variant in map_project.projects()[1]:
            print('variant', variant)
        return 0
    if args.command == 'variant' and args.project:
        need047()
        map_project.make_variant(args.project)
        map_project.write_overlay()
        print('built', args.project, 'into', map_project.OVERLAY)
        return 0
    # apply-tuning: copy an in-game editor tuning file's values into every environment of the map.
    if args.command == 'apply-tuning' and args.project:
        import json
        import struct

        tuning = json.load(open(args.project))
        project = tuning['map']
        map_project.open_project(project)  # the overlay's copy, else the game's
        count = 0  # values written
        for env_array, index in map_project.maps.env_slots(map_project.state['root']):
            env = env_array.value[index]
            for name, value in tuning['environment'].items():
                node = env.child(name)
                # A key this map's environment lacks: add a node of the matching kind (saving sorts and hashes it).
                if node is None:
                    binconfig = map_project.maps.bc
                    if isinstance(value, bool):
                        node = binconfig.Node(name.encode(), 0, 0x00, 0, 4, int(value))
                    elif isinstance(value, (int, float)):
                        node = binconfig.Node(name.encode(), 0, 0x20, 0, 4, 0)
                    elif isinstance(value, list):
                        node = binconfig.Node(name.encode(), 0, 0x80, 0, 16, bytes(16))
                    elif isinstance(value, str):
                        node = binconfig.Node(name.encode(), 0, 0x50, 0, 1, b'\0')
                    else:
                        continue
                    env.value.append(node)
                # Store the value when it fits the node's kind (bool, int, float, float2-4, text).
                kind = node.kind()
                if kind == 0x00 and isinstance(value, bool):
                    node.value = int(value)
                elif kind in (0x10, 0x20) and isinstance(value, (int, float)) and not isinstance(value, bool):
                    node.set_float(float(value))
                elif kind in (0x60, 0x70, 0x80) and isinstance(value, list):
                    node.value = struct.pack(
                        f'<{len(node.value) // 4}f', *(list(value) + [1.0] * 4)[: len(node.value) // 4]
                    )
                elif kind == 0x50 and isinstance(value, str):
                    node.set_text(value)
                else:
                    continue
                count += 1
        map_project.write_overlay()
        print(
            f'{project}: {count} environment values from {args.project} written into {map_project.OVERLAY}; '
            'Bake to see them from the start of a match'
        )
        return 0
    if args.command in ('portlist', 'port', 'verify'):
        need047()
        import portmap

        if args.command == 'verify':
            portmap.verify(map_project.GAME069, map_project.GAME047)
            return 0
        # portlist: the 0.47 maps (no evening / rain variants) this game does not have yet.
        if args.command == 'portlist':
            mine = {path for path in map_project.i69().files if path.endswith('/client_project')} | {
                f'projects/{path}/client_project' for path in map_project.projects()[0]
            }
            for path in sorted(
                path
                for path in map_project.i47().files
                if path.startswith('projects/') and path.endswith('/client_project') and path not in mine
            ):
                if '/evn_' not in path and '/rain_' not in path:
                    print('source', path[len('projects/') : -len('/client_project')])
            return 0
        if not args.project:
            sys.exit('port needs a source project')
        files = portmap.port(map_project.GAME069, map_project.GAME047, args.project, args.target)
        for path, data in files.items():
            dst = os.path.join(map_project.OVERLAY, *path.split('/'))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, 'wb').write(data)
        print(f'ported {args.project} -> {args.target or args.project}: {len(files)} files into {map_project.OVERLAY}')
        return 0
    if args.command == 'bake' and args.project:
        if not args.install:
            sys.exit('bake needs the test copy folder (--install)')
        map_project.BUILD_ARGS = []  # the editor's bake options come after --
        map_project.BUILD_EXTRA = [
            '--game',
            map_project.GAME069,
            '--game047',
            map_project.GAME047 or '',
            '--install',
            args.install,
            *extra,
        ]
        if args.cache:
            map_project.BUILD_EXTRA += ['--cache', args.cache, '--out', args.cache]
        map_project.open_project(args.project)
        sys.stdout.flush()
        result = map_project.bake(stream=True)
        print(result['checksum'])
        if result['collision_changed']:
            print('collision changed: the map checksum is new')
        cancelled = result['code'] == 3  # build.py's exit code for a cancel (mapbuild/model.py)
        print('OK' if result['ok'] else 'CANCELLED' if cancelled else 'FAILED')
        return result['code']
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
