"""Regression check of the editor: build, run its headless modes, compare the outputs with golden copies."""

# Modes: compare (default), record (outputs become the golden copies in work/golden), record-missing (only new
# outputs), tests (unit tests only, no game files). VOSTOK_GAME047 names a 0.47b2 game folder for the 0.47 checks.

import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, 'build', 'check', 'bin', 'VostokEditor.exe')
TESTS_EXE = os.path.join(ROOT, 'build', 'check', 'tests', 'VostokTests.exe')
WORK = os.path.join(ROOT, 'work', 'check')
RUN = os.path.join(WORK, 'run')
GOLDEN = os.path.join(ROOT, 'work', 'golden')
GAME047 = os.environ.get('VOSTOK_GAME047', '')
BAKE_OVERLAY = os.path.join(ROOT, 'tests', 'fixtures', 'overlay')  # the fixed overlay the bake check builds
SHOT_MAPS = ['level_01/day_tdm_v1', 'level_02/day_sad', 'level_03/day_tdm', 'level_06/day_tdm', 'level_08/day_tdm']
CONTACT_MODELS = [
    'building/administrative_01',
    'flora/tree_lvl_09/tree_big_01_lvl_09',
    'generic/tower/electro_support_wooden_03',
    'level/02/school_p04_fasades_outside',
    'level/05/center_part_06_fasade',
    'level/08/train_seats/ice3_textile_seat_02',
    'level/11/landscape/segment_76_',
    'props/electric/mech_cabinet_02',
    'props/garbage/prop_tin_can',
    'props/ventilation/ulitka_open',
    'weapons/modules/frames/glock_17_olive_frame',
]
PIXEL_TOLERANCE = 8  # a channel this close counts as equal (GPU rounding)
PIXEL_SHARE = 0.001  # at most this share of the pixels may differ by more than the tolerance
# Relative tolerance of report numbers: the game view's exposure is summed on the GPU and varies in the last digits.
NUMBER_TOLERANCE = 1e-5
NUMBER = re.compile(r'(-?\d+(?:\.\d+)?(?:e[-+]?\d+)?)')
# Every interface colour comes from a theme token (ui/theme*), so a colour literal elsewhere in ui/ fails the check.
INTERFACE = os.path.join(ROOT, 'src', 'editor', 'ui')
COLOUR_LITERAL = re.compile(r'IM_COL32\w*|ImColor\s*[({]|ImVec4\s*\w*\s*[({]\s*-?[\d.]|TextColored\s*\(\s*\{|'
                            r'PushStyleColor\s*\([^,]+,\s*\{')
# Icons: the font atlas holds only the Lucide icons listed in ui/theme.cpp's kAtlasIcons; an icon used elsewhere and
# not listed would show as '?'.
ICON_NAME = re.compile(r'\bICON_LC_\w+')
THEME_SOURCE = os.path.join(INTERFACE, 'theme.cpp')
# The tests' scratch folders in RUN (not compared).
SCRATCH_FOLDERS = ('overlay_test', 'wsB', 'wsA', 'media_test_data', 'workflow_test_data', 'autosave_test_data',
                   'bake_test_data', 'window_test_data')


def build():
    """Builds the editor from the working tree with the check preset (the everyday exe in build/dev is left alone)."""
    result = subprocess.run(['cmd', '/c', os.path.join(ROOT, 'build.bat'), 'check'], capture_output=True, text=True,
                            errors='replace')
    if result.returncode != 0 or not os.path.exists(EXE):
        sys.exit('build failed:\n' + result.stdout[-3000:] + result.stderr[-2000:])


def editor(*arguments, overlay=None):
    """Runs the editor headless with the check's own settings and overlay; returns its exit code."""
    common = ['--settings', os.path.join(WORK, 'settings.ini'), '--overlay', overlay or os.path.join(WORK, 'overlay')]
    if GAME047 and os.path.isdir(GAME047):
        common += ['--game047', GAME047]
    return subprocess.run([EXE, *common, *arguments], cwd=ROOT).returncode


def write_cube(path):
    """A 1 m cube as OBJ (the import check's model: made here, so no asset is needed)."""
    corners = [(x, y, z) for x in (0, 1) for y in (0, 1) for z in (0, 1)]
    faces = [(1, 2, 4, 3), (5, 7, 8, 6), (1, 5, 6, 2), (3, 4, 8, 7), (1, 3, 7, 5), (2, 6, 8, 4)]
    with open(path, 'w', encoding='ascii') as out:
        out.write(''.join(f'v {x} {y} {z}\n' for x, y, z in corners))
        out.write('vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n')
        out.write(''.join(f'f {a}/1 {b}/2 {c}/3 {d}/4\n' for a, b, c, d in faces))


def bake_fixture():
    """Builds the fixed overlay into archives in RUN/bake (the pipeline up to write: no game, no test copy)."""
    # The archives must stay byte for byte equal (registries and launchers pin their hashes).
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    from mapbuild import checksums, collect, normalize, validate, write
    from mapbuild.model import Progress

    folder = os.path.join(RUN, 'bake')
    os.makedirs(folder)
    lines = []
    paths = collect.overlay_paths(BAKE_OVERLAY)
    progress = Progress(len(paths) + 3, out=lines.append)
    build = collect.collect(BAKE_OVERLAY, paths, '069', progress)
    normalize.normalize(build)
    lines += [f'{finding.severity}: {finding}' for finding in validate.validate(build)]
    checksums.compute(build, lambda path: None, progress)
    try:
        for number, part in enumerate(write.archive_parts(build.files), 1):
            write.write_verified(os.path.join(folder, f'resources.{number:02d}.db'), part, progress)
    except SystemExit as stop:
        print(stop)
        return 1
    with open(os.path.join(folder, 'report.txt'), 'w', encoding='utf-8', newline='\n') as report:
        report.write('\n'.join(lines) + '\n')
    return 0


def colour_literals(folder=INTERFACE):
    """Returns 'file:line: text' for every colour literal in the interface code outside the theme module."""
    found = []
    for name in sorted(os.listdir(folder)):
        if name.startswith('theme') or not name.endswith(('.cpp', '.h')):
            continue
        with open(os.path.join(folder, name), encoding='utf-8') as source:
            for number, line in enumerate(source, 1):
                if COLOUR_LITERAL.search(line):
                    found.append(f'{name}:{number}: {line.strip()}')
    return found


def unlisted_icons(sources=os.path.join(ROOT, 'src', 'editor'), theme=THEME_SOURCE):
    """Returns 'file:line: name' for every Lucide icon used in the editor's code but missing from kAtlasIcons."""
    theme_text = open(theme, encoding='utf-8').read()
    listed_part = theme_text[theme_text.index('kAtlasIcons'):]
    listed = set(ICON_NAME.findall(listed_part[: listed_part.index('};')]))
    found = []
    for folder, _, names in os.walk(sources):
        for name in sorted(names):
            path = os.path.join(folder, name)
            if not name.endswith(('.cpp', '.h')) or os.path.abspath(path) == os.path.abspath(theme):
                continue
            with open(path, encoding='utf-8') as source:
                for number, line in enumerate(source, 1):
                    found += [f'{os.path.relpath(path, sources)}:{number}: {icon}' for icon in ICON_NAME.findall(line)
                              if icon not in listed]
    return found


def unit_tests():
    """Runs the C++ and the Python unit tests (no game files needed), prints a line for each; returns their exit codes."""
    cpp = subprocess.run([TESTS_EXE], capture_output=True, text=True, errors='replace')
    print(f'C++ tests:     {cpp.stdout.strip()}')
    python = subprocess.run([sys.executable, '-m', 'unittest', 'discover', '-s', os.path.join(ROOT, 'tests')], cwd=ROOT,
                            capture_output=True, text=True, errors='replace')
    lines = python.stderr.strip().splitlines() or ['no output']
    if python.returncode != 0:
        print(python.stderr.strip()[-3000:])
    print(f'Python tests:  {lines[-3]}: {lines[-1]}' if len(lines) >= 3 else f'Python tests:  {lines[-1]}')
    literals = colour_literals()
    for line in literals:
        print(f'colour literal (use a theme token): {line}')
    print(f'Colours:       {len(literals)} literals in src/editor/ui outside the theme module')
    icons = unlisted_icons()
    for line in icons:
        print(f'icon not in the atlas (add it to kAtlasIcons in ui/theme.cpp): {line}')
    print(f'Icons:         {len(icons)} used but not loaded into the font atlas')
    return [('C++ tests', cpp.returncode), ('python tests', python.returncode), ('colour literals', len(literals)),
            ('icons', len(icons))]


def game_found():
    """True when Survarium 0.69 is installed through Steam (where the editor's headless modes look for it)."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import game_folders

    return game_folders.steam_game() is not None


def run_all():
    """Runs every check step into RUN; returns the list of (step, exit code)."""
    shutil.rmtree(RUN, ignore_errors=True)
    shutil.rmtree(os.path.join(WORK, 'overlay'), ignore_errors=True)
    os.makedirs(RUN)
    codes = []
    codes.append(('selftest', editor('--selftest', 'level_03/day_tdm', os.path.join(RUN, 'selftest.txt'))))
    codes.append(('command test', editor('--command-test', 'level_03/day_tdm', os.path.join(RUN, 'commands.txt'))))
    for project in SHOT_MAPS:
        name = project.replace('/', '_')
        codes.append((f'shot {project}', editor('--shot', project, os.path.join(RUN, f'shot_{name}.bmp'))))
        codes.append((f'game view {project}',
                      editor('--shot', project, os.path.join(RUN, f'gameview_{name}.bmp'), '--gameview')))
    codes.append(('shot with ui', editor('--shot', 'level_03/day_tdm', os.path.join(RUN, 'ui_level_03.bmp'), '--ui')))
    # The toolbar short of room (1024 x 768 at 150 %): a click on its overflow button opens the groups that moved.
    overflow_shot = os.path.join(RUN, 'ui_toolbar_overflow_level_03.bmp')
    codes.append(('toolbar overflow', editor('--shot', 'level_03/day_tdm', overflow_shot, '--ui', '--size', '1024', '768',
                                             '--ui-scale', '1.5', '--click', '818', '58')))
    browser_shot = os.path.join(RUN, 'browser_level_03.bmp')
    codes.append(('asset browser', editor('--shot', 'level_03/day_tdm', browser_shot, '--ui', '--browser', 'models',
                                          'props/garbage')))
    preview_shot = os.path.join(RUN, 'browser_preview_level_03.bmp')
    codes.append(('model preview', editor('--shot', 'level_03/day_tdm', preview_shot, '--ui', '--browser', 'models',
                                          'mech_cabinet_02', '--preview-show', 'wire,collision,bounds,human')))
    prefab_shot = os.path.join(RUN, 'browser_prefabs_level_03.bmp')
    codes.append(('prefabs tab', editor('--shot', 'level_03/day_tdm', prefab_shot, '--ui', '--browser', 'prefabs', '')))
    codes.append(('browser test', editor('--browser-test', 'level_03/day_tdm', os.path.join(RUN, 'browser_test.txt'))))
    particles_shot = os.path.join(RUN, 'browser_particles_level_03.bmp')
    codes.append(('particles tab', editor('--shot', 'level_03/day_tdm', particles_shot, '--ui', '--browser', 'particles',
                                          'anomaly')))
    codes.append(('particle test',
                  editor('--particle-test', 'level_03/day_tdm', os.path.join(RUN, 'particle_test.txt'))))
    codes.append(('particle shots', editor('--particle-shots', os.path.join(RUN, 'particle_shots'))))
    textures_shot = os.path.join(RUN, 'browser_textures_level_03.bmp')
    codes.append(('textures tab', editor('--shot', 'level_03/day_tdm', textures_shot, '--ui', '--browser', 'textures',
                                         'character/human/decal/7_38')))
    materials_shot = os.path.join(RUN, 'browser_materials_level_03.bmp')
    codes.append(('materials tab', editor('--shot', 'level_03/day_tdm', materials_shot, '--ui', '--browser',
                                          'materials', 'props/box/props_boxes_wood')))
    sounds_shot = os.path.join(RUN, 'browser_sounds_level_03.bmp')
    codes.append(('sounds tab', editor('--shot', 'level_03/day_tdm', sounds_shot, '--ui', '--browser', 'sounds',
                                       'ambient/campfire')))
    codes.append(('media test', editor('--media-test', 'level_03/day_tdm', os.path.join(RUN, 'media_test.txt'))))
    codes.append(('decal test', editor('--decal-test', 'level_03/day_tdm', os.path.join(RUN, 'decal_test.txt'))))
    codes.append(('decal shots', editor('--decal-shots', os.path.join(RUN, 'decal_shots'))))
    codes.append(('workflow test',
                  editor('--workflow-test', 'level_03/day_tdm', os.path.join(RUN, 'workflow_test.txt'))))
    # The autosave test runs the editor twice more in RUN/autosave_test_data (autosave names hold the time: not
    # compared); one of them it ends by its process handle, as a crash would.
    codes.append(('autosave test',
                  editor('--autosave-test', 'level_03/day_tdm', os.path.join(RUN, 'autosave_test.txt'))))
    # The bake test bakes a fake game into a test copy in RUN/bake_test_data and plays it with a fake game on free
    # local ports (the real game never runs); its times go to bake_test_data/times.txt (not compared).
    codes.append(('bake test', editor('--bake-test', 'level_03/day_tdm', os.path.join(RUN, 'bake_test.txt'))))
    codes.append(('window test', editor('--window-test', 'level_03/day_tdm', os.path.join(RUN, 'window_test.txt'))))
    # The Outliner test saves the map: its own overlay, so the other steps still open the shipped map.
    codes.append(('outliner test', editor('--outliner-test', 'level_03/day_tdm', os.path.join(RUN, 'outliner_test.txt'),
                                          overlay=os.path.join(RUN, 'outliner_overlay'))))
    # The prefab test saves the map with new random guids: its overlay (and the prefab library and bake beside it) stay
    # out of RUN, whose files are all compared.
    prefab_overlay = os.path.join(WORK, 'prefab_overlay')
    shutil.rmtree(prefab_overlay, ignore_errors=True)
    codes.append(('prefab test', editor('--prefab-test', 'level_03/day_tdm', os.path.join(RUN, 'prefab_test.txt'),
                                        overlay=prefab_overlay)))
    contact_list = os.path.join(RUN, 'contact.txt')
    with open(contact_list, 'w', encoding='ascii') as out:
        out.write('\n'.join(CONTACT_MODELS) + '\n')
    codes.append(('contact sheet', editor('--contact', contact_list, os.path.join(RUN, 'contact.bmp'))))
    cube = os.path.join(RUN, 'cube.obj')
    write_cube(cube)
    codes.append(('import', editor('--import', cube, 'check/cube', os.path.join(RUN, 'import.txt'),
                                   overlay=os.path.join(RUN, 'import_overlay'))))
    codes.append(('bake fixture', bake_fixture()))
    codes += unit_tests()
    return codes


def outputs(folder):
    """Every output file below a folder, by its path relative to it (the tests' scratch folders left out)."""
    found = {}
    for base, dirs, files in os.walk(folder):
        dirs[:] = [name for name in dirs if name not in SCRATCH_FOLDERS]
        for name in files:
            if name.startswith('settings_test') or name == 'unittest.txt':  # unittest.txt: older golden copies
                continue
            path = os.path.join(base, name)
            found[os.path.relpath(path, folder).replace('\\', '/')] = path
    return found


def bmp_pixels(path):
    """(width, height, pixel bytes) of a 24-bit BMP."""
    data = open(path, 'rb').read()
    width, height = struct.unpack_from('<ii', data, 18)
    return width, height, data[struct.unpack_from('<I', data, 10)[0]:]


def compare_bmp(new, old):
    """None when two pictures are equal within the tolerance, else what differs."""
    new_width, new_height, new_pixels = bmp_pixels(new)
    old_width, old_height, old_pixels = bmp_pixels(old)
    if (new_width, new_height) != (old_width, old_height):
        return f'size {new_width}x{new_height}, golden {old_width}x{old_height}'
    differing = 0
    worst = 0
    for index in range(0, min(len(new_pixels), len(old_pixels)) - 2, 3):
        step = max(abs(new_pixels[index + channel] - old_pixels[index + channel]) for channel in range(3))
        if step > PIXEL_TOLERANCE:
            differing += 1
        worst = max(worst, step)
    share = differing / (new_width * new_height)
    return None if share <= PIXEL_SHARE else f'{share:.2%} of the pixels differ (largest step {worst})'


def same_line(new_line, old_line):
    """Report lines are equal when their text is and their numbers agree within NUMBER_TOLERANCE (relative)."""
    if new_line == old_line:
        return True
    new_parts, old_parts = NUMBER.split(new_line), NUMBER.split(old_line)
    if len(new_parts) != len(old_parts) or new_parts[::2] != old_parts[::2]:
        return False
    for new_number, old_number in zip(new_parts[1::2], old_parts[1::2]):
        if '.' not in new_number + old_number:
            if new_number != old_number:
                return False  # counts and sizes are exact
            continue
        new_value, old_value = float(new_number), float(old_number)
        if abs(new_value - old_value) > NUMBER_TOLERANCE * max(abs(new_value), abs(old_value), 1.0):
            return False
    return True


def compare_file(new, old):
    """None when two outputs are equal (pictures and report numbers within their tolerance, the rest byte for byte)."""
    if new.endswith('.bmp'):
        return compare_bmp(new, old)
    if open(new, 'rb').read() == open(old, 'rb').read():
        return None
    if new.endswith('.txt'):
        new_lines = open(new, encoding='utf-8', errors='replace').read().splitlines()
        old_lines = open(old, encoding='utf-8', errors='replace').read().splitlines()
        if len(new_lines) != len(old_lines):
            return f'{len(new_lines)} lines, golden {len(old_lines)}'
        for number, (new_line, old_line) in enumerate(zip(new_lines, old_lines), 1):
            if not same_line(new_line, old_line):
                return f'line {number}: "{new_line[:100]}" (golden "{old_line[:100]}")'
        return None
    return f'content differs (sha1 {hashlib.sha1(open(new, "rb").read()).hexdigest()[:10]})'


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('mode', nargs='?', choices=['compare', 'record', 'record-missing', 'tests'], default='compare')
    parser.add_argument('--no-build', action='store_true')
    arguments = parser.parse_args()
    started = time.time()
    with_game = arguments.mode != 'tests' and game_found()
    if arguments.mode.startswith('record') and not with_game:
        sys.exit('Survarium 0.69 was not found through Steam: golden copies can only be recorded with the game')
    if not arguments.no_build:
        build()
    if not with_game:
        if arguments.mode != 'tests':
            print('Survarium 0.69 was not found through Steam: only the unit tests run (no golden comparison)')
        failed = [step for step, code in unit_tests() if code != 0]
        print(f'{"FAILED" if failed else "OK"}: unit tests without game files, {time.time() - started:.0f} s')
        sys.exit(1 if failed else 0)
    if not GAME047:
        print('VOSTOK_GAME047 is not set: the 0.47 checks are skipped (golden copies recorded with them will differ)')
    codes = run_all()
    failed = [step for step, code in codes if code != 0]
    for step in failed:
        print(f'FAILED  {step} (exit code)')
    if arguments.mode == 'record':
        if failed:
            sys.exit('not recorded: a step failed')
        shutil.rmtree(GOLDEN, ignore_errors=True)
        shutil.copytree(RUN, GOLDEN, ignore=shutil.ignore_patterns(*SCRATCH_FOLDERS))
        print(f'recorded {len(outputs(GOLDEN))} golden outputs in {time.time() - started:.0f} s')
        return
    if not os.path.isdir(GOLDEN):
        sys.exit('no golden outputs yet: run "python scripts/check.py record" on the code before the change')
    new, old = outputs(RUN), outputs(GOLDEN)
    if arguments.mode == 'record-missing':
        if failed:
            sys.exit('not recorded: a step failed')
        missing = sorted(set(new) - set(old))
        for name in missing:
            os.makedirs(os.path.dirname(os.path.join(GOLDEN, name)), exist_ok=True)
            shutil.copyfile(new[name], os.path.join(GOLDEN, name))
            print(f'recorded  {name}')
        print(f'{len(missing)} new golden outputs; the {len(old)} existing ones are unchanged')
        return
    problems = [f'missing   {name}' for name in sorted(set(old) - set(new))]
    problems += [f'new       {name}' for name in sorted(set(new) - set(old))]
    for name in sorted(set(new) & set(old)):
        difference = compare_file(new[name], old[name])
        if difference:
            problems.append(f'differs   {name}: {difference}')
    for line in problems:
        print(line)
    status = 'OK' if not problems and not failed else 'DIFFERENT'
    print(f'{status}: {len(set(new) & set(old))} outputs compared, {len(problems)} differ, {len(failed)} steps failed, '
          f'{time.time() - started:.0f} s')
    sys.exit(0 if status == 'OK' else 1)


if __name__ == '__main__':
    main()
