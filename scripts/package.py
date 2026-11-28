"""Package Vostok Editor for release: dist/VostokEditor/ and dist/VostokEditor.zip."""

# Usage: python -B scripts/package.py [--no-build] [--out FOLDER]  (--no-build: package the release exe built before)

import argparse
import ast
import datetime
import hashlib
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = os.path.join(ROOT, 'src', 'editor')
BUILD = os.path.join(ROOT, 'build', 'package')  # the package preset's folder: its exe and the stripped sources
# The Python tools that ship: bake.py with mapbuild/ and the modules they import, and playtest.py.
TOOLS = [
    'bake.py',
    'archive.py',
    'checksum.py',
    'binconfig.py',
    'resindex.py',
    'playtest.py',
] + sorted('mapbuild/' + name for name in os.listdir(os.path.join(ROOT, 'tools', 'mapbuild')) if name.endswith('.py'))
# The data files that ship as they are: the catalogs the editor's starter prefab library is made from.
DATA = [f'data/prefabs/prefabs_{name}.json' for name in ('buildings', 'landmarks', 'rudnya')]
# The look's files that ship as they are, by their place in the package: the theme, and every font with its licence.
FONTS = os.path.join(ROOT, 'external', 'fonts')
LOOK = {'themes/rough_dark.ini': os.path.join(ROOT, 'data', 'themes', 'rough_dark.ini')}
LOOK.update({
    'fonts/' + os.path.relpath(os.path.join(folder, name), FONTS).replace(os.sep, '/'): os.path.join(folder, name)
    for folder, _, names in os.walk(FONTS)
    for name in names
})
# Our licence, the notices and the library licences outside the font folders (the fonts keep theirs in LOOK).
LICENCES = {
    'LICENSE': os.path.join(ROOT, 'LICENSE'),
    'THIRD_PARTY_NOTICES.md': os.path.join(ROOT, 'THIRD_PARTY_NOTICES.md'),
    'external/imgui/LICENSE.txt': os.path.join(ROOT, 'external', 'imgui', 'LICENSE.txt'),
    'external/IconFontCppHeaders/licence.txt': os.path.join(ROOT, 'external', 'IconFontCppHeaders', 'licence.txt'),
}
AS_IS = LOOK | LICENCES  # the files copied unchanged, by their place in the package
# Functions of process tampering: a map editor needs none of them, and the release exe must not import any.
FORBIDDEN_IMPORTS = {
    'OpenProcess',
    'WriteProcessMemory',
    'ReadProcessMemory',
    'VirtualAllocEx',
    'CreateRemoteThread',
    'VirtualQueryEx',
}
# The Python that runs the bake and play tools (stdlib only): python.org's Windows embeddable package, unmodified in
# python/. Downloaded once into the package build folder and checked against this SHA-256 (python.org publishes it in
# the file's .sigstore bundle); never committed.
PYTHON_VERSION = '3.13.17'
PYTHON_URL = f'https://www.python.org/ftp/python/{PYTHON_VERSION}/python-{PYTHON_VERSION}-embed-amd64.zip'
PYTHON_SHA256 = '9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38'
PYTHON_ZIP = os.path.join(BUILD, f'python-{PYTHON_VERSION}-embed-amd64.zip')
SETTINGS = 'VostokEditor.ini'  # written by a running editor; never packaged, never deleted
# The editor's own files in a working copy: kept, never packaged.
USER_FILES = (
    SETTINGS,
    'VostokEditor_layout.ini',
    'workspaces/',
)
# The README.txt text; {version}, {date}, {imgui_licence} and {icon_names_licence} are filled in when packaging.
README = """Vostok Editor {version}
by Dunnyel and his friend Claude
A map editor for Survarium 0.69 (Steam).                          {date}

You need your own Steam copy of the game; no game file is included and your game folder is only read.

START
1. Unzip anywhere and start VostokEditor.exe (Windows 10 / 11, 64-bit, Direct3D 11). Keep the
   folders next to it (tools, python, fonts, themes): the editor needs them.
2. Steam's Survarium opens by itself. Another copy is added in File > Game folders with
   "Add game folder..." - pick the folder that holds resources.00.db.
3. File > Open map (Ctrl+O) and pick a map, or File > New map (Ctrl+N) to start one.
4. Place objects from the asset browser (View menu, or Ctrl+Space): drag a tile into the 3D view.
5. F8 saves, bakes and starts the map in the game (see PLAY TEST).

NEW MAP (Ctrl+N)
A new map lives in the folder of an existing level, whose terrain, sky, sounds and loading
screen it uses. Pick the map to start from and what to keep: everything, ground and
buildings, ground only, or nothing but the far background and a flat ground plate (with a
1 m grid, sculpt it in View > Ground). The base map's spawns and bot paths stay, so the new
map can be baked and played at once.

IMPORT ASSET (Edit menu)
- Model: OBJ (+MTL), glTF / GLB, binary FBX with their textures; becomes a game model with
  materials and collision.
- Texture: a picture (PNG, JPG, TGA, BMP, TIFF) as a new texture, or replacing one of the
  game's textures everywhere it is used.
- Skybox: a 360 x 180 panorama (2:1) as the map's sky; the computed sky can be switched off.
  Look at it in View > Game view and set brightness and turn there.
- Clouds: a picture as the map's cloud layer, lit by the sun (alpha or brightness = cover).
- Sound: an Ogg Vorbis file (export WAV / MP3 to OGG first, for example with Audacity);
  place it as an emitter or make it the map's ambience.

CONTROLS
Right mouse + move looks; W A S D fly, Q / E down / up (Shift fast, wheel = speed). Click selects,
Ctrl+click adds, Ctrl+drag selects in a box. V select, T move, R rotate, Y scale; Space cycles
move / rotate / scale. End drops to the ground, Ctrl+D duplicates, Del deletes, Ctrl+Z / Ctrl+Y
undo / redo, Ctrl+S saves, F7 saves and bakes, F8 bakes and plays. F frames the selection.
Ctrl+1 ... Ctrl+9 store a camera bookmark, 1 ... 9 go back to it. Ctrl+K finds any command;
Help > Keyboard shortcuts lists every key and changes them.
The View menu opens the panels (Asset browser, Anomalies, Sounds, Ground, Game view); Edit >
Import asset brings in your own files.

PREFABS
Edit > Prefabs > Save selection as prefab keeps objects (with their collision, lights, sounds
and anomaly parts) to place again; the asset browser's Prefabs tab places them as a copy or as
a linked copy, which follows the prefab when it is saved again (Apply changes to prefab).
The first time, the tab is filled with 47 buildings and landmarks cut from the shipped maps.

BAKE (F7)
Builds a separate, playable copy of your game with your edits; your game itself is not changed.
It runs on the Python {python_version} in the python folder next to the exe (nothing to install)
and needs a test copy folder (the first bake asks for it). The tools folder next to the exe holds
the bake tool; keep the exe, tools and python together. Preferences > Advanced can name another
Python or tools folder.
When Bake cannot start, the Bake window says why and has a button to the fix.
The first bake also shows the warnings below; read them.
The copy's survarium.exe is changed in one place so that it accepts the added archive. Run the
copy only against a local or private server.

PLAY TEST (F8)
The Bake and play button at the toolbar's right end saves and bakes, then starts the test copy
together with a small local server that runs on this PC only (127.0.0.1): the login is skipped
and the open map starts as a local match without a time limit, which the game runs by itself.
The first time, a window explains this once. The button shows each stage (baking
with its progress, starting the game); while the game runs it reads STOP, which ends that game
and its server (Shift+F8), as closing the game does. A bake can be cancelled (Shift+F7, or the
Bake window) until it delivers: the test copy then stays exactly as it was. A failed bake turns
the button red; a click shows the stage, the file and what to do. The status bar lists every
running job with a small bar; a click shows details and the last results. The game runs with
a settings profile of its own (Survarium-Vostok-playtest), so the settings of your normal game
are not touched.

WARNING
- Bake never writes into your game folder. It writes into the test copy folder you choose:
  files there are created, replaced and deleted and its survarium.exe is modified. This
  cannot be undone. Choose a new, empty folder - NEVER a folder that holds a game
  installation or anything you want to keep.
- On the same drive as the game, the big archives of the test copy are links to your game's
  own files. Never let an updater, a repair function or any other tool change files inside
  the test copy: a change to a linked archive changes your game's archive too, irreversibly.
  On another drive the archives are copied instead (full disk space needed).

LOOK
The colours, sizes, fonts and rough touches come from themes\\rough_dark.ini. To change them,
copy lines of it into theme.ini next to VostokEditor.ini; Tools > Reload theme applies them.

LICENCES
Vostok Editor is an unofficial community tool, not affiliated with VG Entertainment (formerly Vostok Games) in any
way. Survarium is a game by Vostok Games.
Vostok Editor is free software under the Mozilla Public License 2.0 (LICENSE); the notices of the code and fonts
it includes are in THIRD_PARTY_NOTICES.md.
Fonts (fonts\\, each with its licence file next to it, unmodified):
- Play by Jonas Hecksher, Russo One by Jovanny Lemonad, PT Mono by ParaType: SIL Open Font
  Licence 1.1 (fonts\\play\\OFL.txt, fonts\\russoone\\OFL.txt, fonts\\ptmono\\OFL.txt).
- Lucide icons (lucide.dev): ISC licence, parts derived from Feather (MIT)
  (fonts\\lucide\\LICENSE).
Compiled in: stb_vorbis by Sean Barrett (public domain / MIT), the icon names of
IconFontCppHeaders by Juliette Foucaut and Doug Binks (zlib licence, below), and Dear ImGui
(MIT licence, below).
Python {python_version} (python\\): python.org's Windows embeddable package, unmodified; Python Software
Foundation License Version 2 and the licences of the libraries it includes (python\\LICENSE.txt).

{icon_names_licence}

{imgui_licence}"""


def short_names(py):
    """Returns the single-letter identifiers of Python source (names, arguments, attributes, functions, imports)."""
    names = set()
    for node in ast.walk(ast.parse(py)):
        for field in ('id', 'arg', 'attr', 'name', 'asname'):
            value = getattr(node, field, None)
            if isinstance(value, str):
                names.add(value)
        if isinstance(node, (ast.Global, ast.Nonlocal)):
            names.update(node.names)
    return sorted(name for name in names if len(name) == 1 and name != '_')  # '_' = an unused value, allowed


def strip_hlsl(text):
    """Removes comments and blank lines from HLSL shader text."""
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    return '\n'.join(line.rstrip() for line in text.split('\n') if line.strip()) + '\n'


def release_sources(dst):
    """Copies src/editor/ to dst for the release build; returns how many embedded shader texts lost their comments."""
    # The tone mapping shader (a repository file) becomes a compiled-in string in embedded_shaders.h.
    if os.path.exists(dst):
        shutil.rmtree(dst)
    shutil.copytree(SOURCES, dst, ignore=shutil.ignore_patterns('*.pdb'))
    count = 0  # shader texts stripped
    sources = [os.path.join(folder, name) for folder, _, names in os.walk(dst) for name in names]
    for path in sources:
        if not path.endswith(('.cpp', '.inl', '.h')):
            continue
        source = open(path, encoding='utf-8').read()

        def fix(match):
            """Strips one raw string literal if it is a shader (has register( or SV_)."""
            nonlocal count
            body = match.group(2)
            if 'register(' not in body and 'SV_' not in body:
                return match.group(0)  # not a shader
            count += 1
            return match.group(1) + '\n' + strip_hlsl(body) + match.group(3)

        stripped_source = re.sub(r'(R"\()(.*?)(\)")', fix, source, flags=re.S)
        if stripped_source != source:
            open(path, 'w', encoding='utf-8').write(stripped_source)
    # Embed the tone mapping shader; its text must not end the raw string early.
    shader_path = os.path.join(ROOT, 'tools', 'shaders', 'tone_mapping.hlsl')
    tone_mapping = strip_hlsl(open(shader_path, encoding='utf-8').read())
    if ')TM"' in tone_mapping:
        sys.exit('tone_mapping.hlsl cannot be embedded')
    open(os.path.join(dst, 'embedded_shaders.h'), 'w', encoding='utf-8').write(
        'static const char* kEmbeddedToneMapping = R"TM(' + tone_mapping + ')TM";\n'
    )
    return count


# Text that betrays a path of the development PC: a drive-letter path with at least one folder (C:\name\), a user
# folder, a Steam library. One folder is required because random bytes of the exe can look like "X:/a".
DEV_MARKS = [
    rb'(?<![A-Za-z0-9])[A-Za-z]:\\[A-Za-z0-9_ .-]{2,}\\',
    rb'(?<![A-Za-z0-9])[A-Za-z]:/[A-Za-z0-9_ .-]{2,}/',
    rb'Users[\\/]',
    rb'SteamLibrary',
]


def dev_paths(data):
    """Returns (mark, surrounding bytes) for each development PC mark in a file's bytes (ASCII and UTF-16)."""
    # UTF-16 text of ASCII characters is every second byte, starting at an even or an odd offset.
    hits = []
    for mark in DEV_MARKS:
        for view in (data, data[0::2], data[1::2]):
            match = re.search(mark, view)
            if match:
                hits.append((mark.decode(), view[max(0, match.start() - 24) : match.start() + 40]))
    return hits


def imported_functions(exe):
    """Returns the names of the functions a 64-bit PE file imports by name (its import table)."""
    pe = struct.unpack_from('<I', exe, 0x3C)[0]
    section_count, optional_size = struct.unpack_from('<2xH12xH', exe, pe + 4)
    optional = pe + 24
    if struct.unpack_from('<H', exe, optional)[0] != 0x20B:
        sys.exit('VostokEditor.exe is not a 64-bit PE file')
    import_table = struct.unpack_from('<I', exe, optional + 120)[0]  # data directory 1
    table = optional + optional_size
    sections = [struct.unpack_from('<8xIIII', exe, table + 40 * number) for number in range(section_count)]

    def offset(rva):
        for size, start, raw_size, raw_start in sections:
            if start <= rva < start + max(size, raw_size):
                return raw_start + rva - start
        sys.exit(f'VostokEditor.exe: address {rva:#x} is in no section')

    names = set()
    descriptor = offset(import_table) if import_table else None
    while descriptor is not None:
        lookup_rva, _, _, dll_rva, address_rva = struct.unpack_from('<5I', exe, descriptor)
        if not dll_rva:
            break
        thunk = offset(lookup_rva or address_rva)
        while True:
            (entry,) = struct.unpack_from('<Q', exe, thunk)
            if not entry:
                break
            if not entry >> 63:  # the high bit marks an import by ordinal
                name_at = offset(entry) + 2  # after the 2-byte hint
                names.add(exe[name_at : exe.index(b'\0', name_at)].decode('ascii'))
            thunk += 8
        descriptor += 20
    return names


def python_package():
    """Returns the bytes of the pinned Python embeddable package: the cached copy, else downloaded; checked."""
    if not os.path.exists(PYTHON_ZIP):
        os.makedirs(BUILD, exist_ok=True)
        print(f'downloading {PYTHON_URL}')
        with urllib.request.urlopen(PYTHON_URL, timeout=120) as response:
            data = response.read()
        partial = PYTHON_ZIP + '.part'
        open(partial, 'wb').write(data)
        os.replace(partial, PYTHON_ZIP)
    data = open(PYTHON_ZIP, 'rb').read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != PYTHON_SHA256:
        os.remove(PYTHON_ZIP)
        sys.exit(f'{PYTHON_URL}: SHA-256 {digest}, expected {PYTHON_SHA256} (the cached copy was removed)')
    return data


def place_python(dst):
    """Unpacks the checked Python into dst/python; returns the package paths of its files."""
    folder = os.path.join(dst, 'python')
    shutil.rmtree(folder, ignore_errors=True)
    with zipfile.ZipFile(io.BytesIO(python_package())) as archive:  # the very bytes that were checked
        names = [name for name in archive.namelist() if not name.endswith('/')]
        if any(name.startswith(('/', '\\')) or '..' in name.split('/') for name in names):
            sys.exit('the Python package holds a path outside its folder')
        archive.extractall(folder)
    return {'python/' + name for name in names}


def bundled_python_check(dst, workdir):
    """Runs the package's own Python on its tools: every shipped module imports, and bake.py and playtest.py start."""
    python = os.path.join(dst, 'python', 'python.exe')
    tools = os.path.join(dst, 'tools')
    modules = [rel[: -len('.py')].replace('/__init__', '').replace('/', '.') for rel in TOOLS]
    check = (
        'import importlib, sys; sys.path.insert(0, r"{0}"); '
        'assert all(importlib.import_module(name).__file__.startswith(r"{0}") for name in {1!r}); '
        'print("tools import from the package with its own Python " + sys.version.split()[0])'
    ).format(tools, modules)
    result = subprocess.run([python, '-I', '-B', '-c', check], capture_output=True, text=True, cwd=workdir)
    if result.returncode:
        sys.exit('package import check failed:\n' + result.stderr[-2000:])
    print(result.stdout.strip())
    for script in ('bake.py', 'playtest.py'):
        started = subprocess.run([python, '-I', '-B', os.path.join(tools, script), '--help'], capture_output=True,
                                 text=True, cwd=workdir)
        if started.returncode or 'usage:' not in started.stdout:
            sys.exit(f'{script} does not start with the package\'s Python:\n' + started.stderr[-2000:])
    print('bake.py and playtest.py start with the package\'s Python')


def version():
    """Returns the editor version from src/editor/core/version.h."""
    header = open(os.path.join(SOURCES, 'core', 'version.h')).read()
    parts = [re.search(rf'#define VOSTOK_VERSION_{part} (\d+)', header) for part in ('MAJOR', 'MINOR', 'PATCH')]
    if not all(parts):
        sys.exit('src/editor/core/version.h: no VOSTOK_VERSION_MAJOR, _MINOR and _PATCH')
    return '.'.join(part.group(1) for part in parts)


def main():
    """Builds the release exe (unless --no-build), fills the package folder, checks it and zips it."""
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--no-build', action='store_true')
    parser.add_argument('--out', default=os.path.join(ROOT, 'dist'))
    args = parser.parse_args()
    args.out = os.path.abspath(args.out)
    editor_version = version()
    exe = os.path.join(BUILD, 'bin', 'VostokEditor.exe')
    if not args.no_build:
        stripped_count = release_sources(os.path.join(BUILD, 'src'))  # the package preset's VOSTOK_EDITOR_SRC
        result = subprocess.run(
            ['cmd', '/c', os.path.join(ROOT, 'build.bat'), 'package'],
            capture_output=True,
            text=True,
        )
        if result.returncode:
            sys.exit('build.bat failed:\n' + result.stdout[-3000:] + result.stderr[-2000:])
        print(f'release exe built from a copy of src/editor/ ({stripped_count} shader texts stripped of comments)')
    if not os.path.exists(exe):
        sys.exit(f'missing {exe}: run without --no-build')
    # The package folder is also used as a working copy: only the files the packer owns are replaced (the settings
    # file stays), and nothing is touched while an editor runs from it.
    dst = os.path.join(args.out, 'VostokEditor')
    target = os.path.join(dst, 'VostokEditor.exe')
    if os.path.exists(target):
        try:
            open(target, 'ab').close()
        except PermissionError:
            sys.exit(f'{target} is running: close that editor first, or package elsewhere with --out')
    for folder in ('tools', 'themes', 'fonts', 'external', 'python'):
        shutil.rmtree(os.path.join(dst, folder), ignore_errors=True)
    os.makedirs(dst, exist_ok=True)
    shutil.copy2(exe, os.path.join(dst, 'VostokEditor.exe'))
    for rel in TOOLS:
        out = os.path.join(dst, 'tools', rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, 'tools', rel), out)
    for rel in DATA:
        out = os.path.join(dst, 'tools', rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, 'tools', rel), out)
    for rel, source in AS_IS.items():
        out = os.path.join(dst, *rel.split('/'))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(source, out)
    python_files = place_python(dst)
    licence = open(os.path.join(ROOT, 'external', 'imgui', 'LICENSE.txt')).read().strip()
    icon_names_licence = open(os.path.join(ROOT, 'external', 'IconFontCppHeaders', 'licence.txt')).read().strip()
    readme = README.format(version=editor_version, date=datetime.date.today().isoformat(), imgui_licence=licence,
                           icon_names_licence=icon_names_licence, python_version=PYTHON_VERSION)
    open(os.path.join(dst, 'README.txt'), 'w', newline='\r\n').write(readme + '\n')

    # The package must be exactly this, and clean.
    expected = {'VostokEditor.exe', 'README.txt'} | {'tools/' + tool for tool in TOOLS + DATA} | set(AS_IS)
    expected |= python_files
    found = {
        rel
        for rel in (
            os.path.relpath(os.path.join(folder, item), dst).replace(os.sep, '/')
            for folder, _, names in os.walk(dst)
            for item in names
        )
        if not rel.startswith(USER_FILES)
    }
    if found != expected:
        sys.exit(f'package content differs: extra {sorted(found - expected)}, missing {sorted(expected - found)}')
    for rel in sorted(found - python_files):  # Python's files are python.org's, checked by their SHA-256
        data = open(os.path.join(dst, *rel.split('/')), 'rb').read()
        hits = dev_paths(data)
        if hits:
            sys.exit(f'{rel}: paths of the development PC inside: {hits[:3]}')
        if rel.endswith('.py'):
            text = data.decode('utf-8')
            if short_names(text):
                sys.exit(f'{rel}: single-letter names {short_names(text)}')
            if re.search(r'[A-Za-z]:[\\/][A-Za-z0-9_]', text):
                sys.exit(f'{rel}: a raw path inside')
    # The release exe must not hold developer features or shader comments.
    exe_data = open(os.path.join(dst, 'VostokEditor.exe'), 'rb').read()
    for mark in (b'vostok_live', b'CreateRemoteThread', b'Live link', b'ImGui demo', b'height fog: density', b'// '):
        if mark in exe_data:
            sys.exit(f'VostokEditor.exe still holds {mark!r}')
    forbidden = FORBIDDEN_IMPORTS & imported_functions(exe_data)
    if forbidden:
        sys.exit(f'VostokEditor.exe imports process-tampering functions: {sorted(forbidden)}')
    # The tools must run from the package alone, on its own Python.
    bundled_python_check(dst, args.out)
    zip_path = os.path.join(args.out, 'VostokEditor.zip')
    with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as archive:
        for rel in sorted(found):
            archive.write(os.path.join(dst, *rel.split('/')), 'VostokEditor/' + rel)
    print(
        f'Vostok Editor {editor_version}: {len(found)} files\n{dst}\n{zip_path}: {os.path.getsize(zip_path) // 1024} KB'
    )


if __name__ == '__main__':
    main()
