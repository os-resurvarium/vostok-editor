"""Package Vostok Editor for release: dist/VostokEditor/ and dist/VostokEditor.zip."""

# Usage: python -B scripts/package.py [--no-build] [--out FOLDER]  (--no-build: package the release exe built before)

import argparse
import ast
import datetime
import io
import os
import re
import shutil
import subprocess
import sys
import tokenize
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
A map editor for Survarium 0.47b2 and 0.69d.                      {date}

You need your own copy of the game; no game file is included and your game folder is only read.

START
1. Unzip anywhere and start VostokEditor.exe (Windows 10 / 11, 64-bit, Direct3D 11).
2. In the Game folders window open your game: Steam's Survarium is listed by itself, any other
   copy (0.47b2 or 0.69d) is added with "Add game folder..." - pick the folder that holds
   resources.00.db.
3. File > Open project (Ctrl+O) and pick a map, or File > New project (Ctrl+N) to start one.

NEW PROJECT (Ctrl+N)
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
Right mouse + move looks, WASD / QE fly (Shift fast, wheel = speed). Click selects, Ctrl+click
adds. 1 / 2 / 3 = move / rotate / scale, End drops to the ground, Ctrl+D duplicates, Del deletes,
Ctrl+Z / Ctrl+Y undo / redo, Ctrl+S saves, F7 saves and bakes, F8 bakes and plays.
The View and Edit menus open the panels: Anomalies, Sounds, Ground, Import asset, Game view.

PREFABS
Edit > Prefabs > Save selection as prefab keeps objects (with their collision, lights, sounds
and anomaly parts) to place again; the asset browser's Prefabs tab places them as a copy or as
a linked copy, which follows the prefab when it is saved again (Apply changes to prefab).
The first time, the tab is filled with 47 buildings and landmarks cut from the shipped maps.

BAKE (F7)
Builds a separate, playable copy of your game with your edits; your game itself is not changed.
It needs Python 3.10 or newer (set the command in the Game folders window if "python" is not it)
and a test copy folder (Settings of the game folder). The tools folder next to the exe holds the
bake tool; keep the two together, or name the folder that holds it in the Game folders window.
The first bake asks for the test copy folder and shows the warnings below; read them.
The copy's survarium.exe is changed in one place so that it accepts the added archive. Run the
copy only against a local or private server. The log shows the collision checksum a server has
to send for each baked map; for a 0.69 edit of a full stock map whose collision changed, use
the value the game logs instead.

PLAY TEST (F8, 0.47b2 and 0.69 game folders)
The Bake and play button at the toolbar's right end saves and bakes, then starts the test copy
together with a small local server that runs on this PC only (127.0.0.1): the login is skipped
and the open map starts as a match without a time limit (0.69: a local match that the game runs
by itself). The first time, a window explains this once. The button shows each stage (baking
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
Fonts (fonts\\, each with its licence file next to it, unmodified):
- Play by Jonas Hecksher, Russo One by Jovanny Lemonad, PT Mono by ParaType: SIL Open Font
  Licence 1.1 (fonts\\play\\OFL.txt, fonts\\russoone\\OFL.txt, fonts\\ptmono\\OFL.txt).
- Lucide icons (lucide.dev): ISC licence, parts derived from Feather (MIT)
  (fonts\\lucide\\LICENSE).
Compiled in: stb_vorbis by Sean Barrett (public domain / MIT), the icon names of
IconFontCppHeaders by Juliette Foucaut and Doug Binks (zlib licence, below), and Dear ImGui
(MIT licence, below).

{icon_names_licence}

{imgui_licence}"""


def _docstrings(tree):
    """Returns every module, class and function node whose body starts with a docstring."""
    out = []
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)) and node.body:
            first = node.body[0]
            if (
                isinstance(first, ast.Expr)
                and isinstance(first.value, ast.Constant)
                and isinstance(first.value.value, str)
            ):
                out.append(node)
    return out


def strip_python(py):
    """Returns Python source without its comments and docstrings; the code itself stays the same."""
    # ast.unparse writes the code back from the syntax tree, which holds no comments.
    tree = ast.parse(py)
    for node in _docstrings(tree):
        node.body = node.body[1:] or [ast.Pass()]
    return ast.unparse(tree) + '\n'


def has_comments(py):
    """True when Python source holds a comment, a docstring or uses __doc__."""
    return bool(
        [token for token in tokenize.generate_tokens(io.StringIO(py).readline) if token.type == tokenize.COMMENT]
        or _docstrings(ast.parse(py))
        or '__doc__' in py
    )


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


def version():
    """Returns the editor version from src/editor/core/version.h."""
    match = re.search(r'#define VOSTOK_VERSION "([^"]+)"', open(os.path.join(SOURCES, 'core', 'version.h')).read())
    if not match:
        sys.exit('src/editor/core/version.h: no VOSTOK_VERSION')
    return match.group(1)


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
    for folder in ('tools', 'themes', 'fonts'):
        shutil.rmtree(os.path.join(dst, folder), ignore_errors=True)
    os.makedirs(dst, exist_ok=True)
    shutil.copy2(exe, os.path.join(dst, 'VostokEditor.exe'))
    for rel in TOOLS:
        out = os.path.join(dst, 'tools', rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        open(out, 'w', encoding='utf-8', newline='\n').write(
            strip_python(open(os.path.join(ROOT, 'tools', rel), encoding='utf-8-sig').read())
        )
    for rel in DATA:
        out = os.path.join(dst, 'tools', rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, 'tools', rel), out)
    for rel, source in LOOK.items():
        out = os.path.join(dst, *rel.split('/'))
        os.makedirs(os.path.dirname(out), exist_ok=True)
        shutil.copyfile(source, out)
    licence = open(os.path.join(ROOT, 'external', 'imgui', 'LICENSE.txt')).read().strip()
    icon_names_licence = open(os.path.join(ROOT, 'external', 'IconFontCppHeaders', 'licence.txt')).read().strip()
    readme = README.format(version=editor_version, date=datetime.date.today().isoformat(), imgui_licence=licence,
                           icon_names_licence=icon_names_licence)
    open(os.path.join(dst, 'README.txt'), 'w', newline='\r\n').write(readme + '\n')

    # The package must be exactly this, and clean.
    expected = {'VostokEditor.exe', 'README.txt'} | {'tools/' + tool for tool in TOOLS + DATA} | set(LOOK)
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
    for rel in sorted(found):
        data = open(os.path.join(dst, *rel.split('/')), 'rb').read()
        hits = dev_paths(data)
        if hits:
            sys.exit(f'{rel}: paths of the development PC inside: {hits[:3]}')
        if rel.endswith('.py'):
            text = data.decode('utf-8')
            if has_comments(text):
                sys.exit(f'{rel}: comments or descriptions left')
            if short_names(text):
                sys.exit(f'{rel}: single-letter names {short_names(text)}')
            if re.search(r'[A-Za-z]:[\\/][A-Za-z0-9_]', text):
                sys.exit(f'{rel}: a raw path inside')
    # The release exe must not hold developer features or shader comments.
    exe_data = open(os.path.join(dst, 'VostokEditor.exe'), 'rb').read()
    for mark in (b'vostok_live', b'CreateRemoteThread', b'Live link', b'ImGui demo', b'height fog: density', b'// '):
        if mark in exe_data:
            sys.exit(f'VostokEditor.exe still holds {mark!r}')
    # The tools must import from the package alone.
    modules = [rel[: -len('.py')].replace('/__init__', '').replace('/', '.') for rel in TOOLS]
    check = (
        'import importlib, sys; sys.path.insert(0, r"{0}"); '
        'assert all(importlib.import_module(name).__file__.startswith(r"{0}") for name in {1!r}); '
        'print("tools import from the package")'
    ).format(os.path.join(dst, 'tools'), modules)
    result = subprocess.run([sys.executable, '-I', '-B', '-c', check], capture_output=True, text=True, cwd=args.out)
    if result.returncode:
        sys.exit('package import check failed:\n' + result.stderr[-2000:])
    print(result.stdout.strip())
    zip_path = os.path.join(args.out, 'VostokEditor.zip')
    with zipfile.ZipFile(zip_path, 'w', zipfile.ZIP_DEFLATED) as archive:
        for rel in sorted(found):
            archive.write(os.path.join(dst, *rel.split('/')), 'VostokEditor/' + rel)
    print(
        f'Vostok Editor {editor_version}: {len(found)} files\n{dst}\n{zip_path}: {os.path.getsize(zip_path) // 1024} KB'
    )


if __name__ == '__main__':
    main()
