# Vostok Editor

Unofficial, non-commercial fan project: not affiliated with, endorsed by or connected to VG Entertainment (formerly
Vostok Games) in any way. "Survarium" is their trademark.

A 3D map editor for **Survarium 0.69 (Steam)**: edit the maps or make new ones, then try them in the game. It reads
the game's own archives (it never writes into the game folder), shows a map with its models, terrain, lighting and
effects, and lets you edit it. **Bake** writes exactly what you edited into a separate, playable test copy of the game;
**Bake and play** starts that copy against a small local server. You need your own Steam copy of the game; no game file
is part of this repository or the download.

## Download
Get `VostokEditor.zip` from the [GitHub Releases](https://github.com/os-resurvarium/vostok-editor/releases) page, unzip
it anywhere and start `VostokEditor.exe` (Windows 10 / 11, 64-bit). It brings everything it needs, its own Python
included; Steam's Survarium opens by itself. The `README.txt` inside is the short guide (Help > Getting started).

## Features
**Works with the real game**
- Reads the original archives directly (no unpacking), and never writes into your game folder.
- Survarium 0.69 from Steam is found by itself; any other copy is added as a game folder.
- Bake builds your edits, and nothing else, into a separate, playable test copy; a cancelled or failed bake leaves the
  earlier copy as it was. Bake and play (F8) starts the copy against a small local server, straight into your map.
  When Bake or Play cannot start, the Bake window says why and has a button to the fix.
- Developer builds only: tools that read a 0.47b2 folder (port maps that only 0.47 has, evening / rain versions of
  0.69 day maps, meshes from a map's 0.47 version). The release package has none of them.

**Viewport and editing**
- Game-like lighting in the 3D view: the map's own environment, atmosphere and fog. The Game view runs the game's
  own tone mapping and colour grading with the map's settings.
- Fly camera with camera bookmarks; move, rotate and scale gizmos with a centre or origin pivot; drop to ground,
  duplicate, copy and paste; a measure tool.
- Undo and redo with a history list to jump to a step (the last 40 steps, 20 of them with ground edits).
- The interface scales with the screen (1440p, 4K) or by a step you choose.

**Asset browser**
- Tabs for models, particles, textures, materials, sounds and prefabs, with live previews and sound waveforms.
- Drag a tile into the 3D view to place it. Search with words, `!exclude`, `"phrases"`, wildcards and filters such as
  `t:model`, `tri<5000`, `tex>=2048`, `used:no`, `ver:047`, `fav:yes`; favourites, tags, "used in this map".

**Scene organisation**
- Outliner with hide, freeze, groups, editor layers, selection sets and isolation.
- Inspector for any field, on several objects at once, with copy and paste of values and reset to the shipped value.
- Prefabs: save a selection, place it as a plain or a linked copy; linked copies follow the prefab when it is saved
  again.

**World building**
- Terrain: sculpt, smooth, flatten and paint; import heightmaps (16-bit PNG / TIFF, RAW, R16). Ground layers can be
  grown by rules from the terrain's shape (height, slope, convexity, erosion flow) instead of a painted weight map.
- Lights, environment probes (the editor bakes probes for imported geometry), the map's environment settings and a
  lighting check.
- Sound emitters, projected decals, particle effects and anomalies.
- Collision merging, so big maps stay within the game's collision limit.

**Import**
- Models (OBJ, glTF / GLB, FBX) become game models; textures, skyboxes, clouds, sounds, terrain, plant sets and whole
  scenes (glTF, FBX) have their own import steps. Unity and Unreal exporters are in `exporters\`.

**Workflow**
- Command palette (Ctrl+K) for every action, with rebindable shortcuts.
- Autosave every 3 minutes while there are unsaved changes, and recovery after a crash.
- The colours come from a plain theme file that reloads without a restart.
- Headless modes for screenshots, self-tests and benchmarks (`scripts\check.py` runs them).

**Open**
- File formats are documented in `docs\formats.md`; plain C++17 and Direct3D 11, with Dear ImGui for the interface.

## Requirements
- Windows 10 / 11, 64-bit, Direct3D 11.
- Visual Studio 2022 or newer with the C++ desktop tools and "C++ CMake tools for Windows" (`build.bat` finds them
  with vswhere).
- For a build from source: Python 3.10 or newer (standard library only) for the bake, play test and checks; the editor
  finds it as `py -3` or `python` (Preferences > Advanced can name it). The release package ships its own Python
  (python.org's embeddable 3.13), which `scripts\package.py` downloads and checks by its SHA-256.
- Survarium 0.69 (Steam). Opening, editing, baking and playing need nothing else.

## Build
```
build.bat                     build\dev\bin\VostokEditor.exe and vostok_live.dll (optimised, debug information, live link)
build.bat release             build\release\bin\ (no debug information, no developer features, no live link)
build.bat check               build\check\ (warnings are errors; used by scripts\check.py)
build.bat dev -DVOSTOK_VORBIS=OFF        without sound playback
python scripts\gen_layout.py  regenerates src\live\layout.h after data\env_layout_069d.json changes
python -B scripts\package.py --out FOLDER    the release package: FOLDER\VostokEditor\ and FOLDER\VostokEditor.zip
```
`build.bat [preset] [-DOPTION=VALUE ...]` sets up Visual Studio's environment and runs `cmake --preset` and
`cmake --build --preset` (presets in CMakePresets.json).

## Run
Start `VostokEditor.exe`. Steam's Survarium opens by itself; with several game folders (File > Game folders; add any
other copy that holds `resources.00.db`) the Game folders window asks which one. Then File > Open map (Ctrl+O) or
File > New map (Ctrl+N). The editor finds its Python tools by looking for `tools\bake.py` next to the exe and in the
folders above it. Settings go to `VostokEditor.ini` next to the exe (or `%LOCALAPPDATA%\VostokEditor` when that folder
cannot be written); each game folder's edits, caches and prefabs go to `workspaces\<name>` next to
`VostokEditor.ini`, unless its Settings name another data folder (a developer build run from the repository uses
`work\`).

## Layout
```
src\editor\   the editor: app\ (window, frame loop, tasks), browser\ (asset browser data), cli\ (headless modes),
              core\ (settings, log, config files, archives), game\ (the game's formats and simulations),
              render\ (Direct3D 11 renderer), project\ (the open map, edits, prefabs, bake), tools\ (viewport
              tools, sculpt, paint, imports), ui\ (panels and windows, theme)
src\live\     vostok_live.dll, the live link that edits the environment of a running test copy (developer builds only)
tools\        Python tools the editor runs: bake.py and mapbuild\ (the map build pipeline), cli.py (the 0.47 tools
              of developer builds: port map, weather variants), playtest.py (local play-test server), archive readers and
              writers; shaders\ (the game's tone mapping pass, for the Game view); data\ (starter prefab catalogs)
              prefabs.py regenerates the starter prefab catalogs from the shipped maps
exporters\   Unity and Unreal scripts that export a map for the Import asset window (see docs\formats.md)
scripts\      check.py (tests and regression check), package.py (release package), gen_layout.py
data\         env_layout_069d.json (live link field table), themes\rough_dark.ini (the shipped theme)
external\     third-party code and fonts, unchanged (versions and sources in external\CMakeLists.txt)
tests\        unit tests without game files: Python (test_*.py), C++ (cpp\), fixtures\
docs\         formats.md: the files and protocols the editor and its tools write
```

## Using it
- **Camera**: hold the right mouse button to look, W A S D Q E to fly (Shift faster, the wheel sets the speed).
- **Select and transform**: click selects, Ctrl+click adds; V select, T move, R rotate, Y scale, Space cycles move /
  rotate / scale; the toolbar's pivot switch turns about the model's centre or its origin. End drops to the ground, Ctrl+D duplicates, Delete deletes,
  Ctrl+C / Ctrl+V copy and paste, Ctrl+Z / Ctrl+Y undo and redo (Edit > Undo history jumps to any step).
- **Asset browser** (View menu; Ctrl+Space opens it as a drawer): tabs for models, particles, textures, materials,
  sounds and prefabs with live previews. Drag a tile into the 3D view to place it. The search box takes words,
  `!word`, `"phrase"`, `wall*01`, `t:model`, `k:props`, `in:props/garbage`, `tag:x`, `col:x`, `fav:yes`, `used:no`,
  `tri<5000`, `size>10`, `tex>=2048`, `len<2`, `ver:047`, `stage:decal`.
- **Outliner and Inspector**: the map as a tree with hide, freeze, groups, editor layers, selection sets and
  isolation; the Inspector edits any field, on several objects at once, with Copy / Paste values (Ctrl+Shift+C / V)
  and Reset to shipped value.
- **Prefabs** (Edit > Prefabs): save a selection as a prefab, place it as a plain or linked copy; linked copies follow
  when the prefab is saved again.
- **Ground, lighting, sound, decals, anomalies**: sculpt and paint terrain, edit lights, probes and the environment,
  place sound emitters, projected decals and particle effects; Import asset brings in models (OBJ, glTF, FBX),
  textures, skyboxes, clouds, sounds, terrain and whole scenes.
- **Bake and play**: F7 bakes, F8 bakes and plays, Shift+F7 cancels the bake, Shift+F8 stops the play test; the
  toolbar's right-end button shows the progress. Bake never writes into the game folder, only into the test copy
  folder you choose (use a new, empty folder). When Bake or Play cannot start (no map open, Python or the tools not
  found, no test copy folder yet, a folder that cannot be written), the Bake window opens with the reason and a button
  that leads to the fix.
- **Other keys**: Ctrl+N / Ctrl+O / Ctrl+S new, open, save; Ctrl+K command palette; F frame the selection; M measure;
  G foliage; Ctrl+1..9 store and 1..9 recall camera bookmarks. Help > Keyboard shortcuts rebinds any key.
- **Look**: `themes\rough_dark.ini` next to the exe; copy lines into `theme.ini` next to `VostokEditor.ini` to change
  them, Tools > Reload theme applies them. Interface code takes its colours from theme tokens only, and every Lucide
  icon it uses must be listed in `kAtlasIcons` (`src\editor\ui\theme.cpp`); `check.py` enforces both.
- **Autosave**: every 3 minutes while a map has unsaved changes; after a crash the editor offers to recover.
- **Headless modes** (for checks and scripts; no window): `--shot`, `--selftest`, `--command-test` and the other
  `--*-test`, `--*-bench` and `--*-shots` modes run by `scripts\check.py`; `--game`, `--game047`, `--overlay`,
  `--tools`, `--settings` override the defaults.

## Checks
```
python scripts\check.py tests     unit tests (C++ and Python), colour literal and icon checks; no game files needed
python scripts\check.py           also runs the headless modes and compares the outputs with work\golden
python scripts\check.py record    records new golden copies (on the code before a change)
python scripts\check.py record-missing    adds golden copies only for new outputs
```
The golden copies show the game's maps, so they stay in `work\golden` (ignored by git) and are recorded per PC. Set
`VOSTOK_GAME047` to a 0.47b2 game folder for the 0.47 checks; without it they are skipped. Without Survarium 0.69 the
check runs the unit tests only. A change meant to keep behaviour must leave the check `OK`.

## Licence and credits
Vostok Editor is free software under the Mozilla Public License 2.0 (`LICENSE`). Third-party code and fonts, shipped
unmodified with their licences, are listed in `THIRD_PARTY_NOTICES.md`: Dear ImGui (MIT), stb (public domain / MIT),
IconFontCppHeaders (zlib), Lucide icons (ISC), the fonts Play, PT Mono and Russo One (SIL Open Font Licence 1.1) and,
in the release package, Python (PSF licence).
