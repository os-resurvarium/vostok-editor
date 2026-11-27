# Vostok Editor

Unofficial, non-commercial fan project: not affiliated with, endorsed by or connected to VG Entertainment (formerly
Vostok Games) in any way. "Survarium" is their trademark.

A 3D map editor for **Survarium** 0.47b2 and 0.69d. It reads the game's own archives (it never writes into the game
folder), shows a map with its models, terrain, lighting and effects, and lets you edit it. **Bake** writes your edits
into a separate, playable test copy of the game; **Bake and play** starts that copy against a small local server.
You need your own copy of the game; no game file is part of this repository.

## Requirements
- Windows 10 / 11, 64-bit, Direct3D 11.
- Visual Studio 2022 or newer with the C++ desktop tools and "C++ CMake tools for Windows" (`build.bat` finds them
  with vswhere).
- Python 3.10 or newer (standard library only) for the bake, play test and checks.
- Survarium 0.69d (found through Steam) and, for the 0.47 features, a Survarium 0.47b2 game folder.

## Build
```
build.bat                     build\dev\bin\VostokEditor.exe and vostok_live.dll (optimised, debug information)
build.bat release             build\release\bin\ (no debug information, no developer features)
build.bat check               build\check\ (warnings are errors; used by scripts\check.py)
build.bat dev -DVOSTOK_VORBIS=OFF        without sound playback
python scripts\gen_layout.py  regenerates src\live\layout.h after data\env_layout_069d.json changes
python -B scripts\package.py --out FOLDER    the release package: FOLDER\VostokEditor\ and FOLDER\VostokEditor.zip
```
`build.bat [preset] [-DOPTION=VALUE ...]` sets up Visual Studio's environment and runs `cmake --preset` and
`cmake --build --preset` (presets in CMakePresets.json).

## Run
Start `VostokEditor.exe`. In the Game folders window pick a game (Steam's Survarium is listed by itself; add any other
0.47b2 or 0.69d folder that holds `resources.00.db`), then File > Open project (Ctrl+O) or File > New project
(Ctrl+N). The editor finds its Python tools by looking for `tools\bake.py` next to the exe and in the folders above
it. Settings go to `VostokEditor.ini` next to the exe (or `%LOCALAPPDATA%\VostokEditor`); edits, caches and prefabs go
to the game folder's data folder (`work\` when run from the repository).

## Layout
```
src\editor\   the editor: app\ (window, frame loop, tasks), browser\ (asset browser data), cli\ (headless modes),
              core\ (settings, log, config files, archives), game\ (the game's formats and simulations),
              render\ (Direct3D 11 renderer), project\ (the open map, edits, prefabs, bake), tools\ (viewport
              tools, sculpt, paint, imports), ui\ (panels and windows, theme)
src\live\     vostok_live.dll, the live link that edits the environment of a running test copy
tools\        Python tools the editor runs: bake.py and mapbuild\ (the map build pipeline), build.py (0.69 bake with
              the 0.47 look), cli.py (weather variants, port map), playtest.py (local play-test server), archive
              readers and writers; shaders\ (the game's shaders, rebuilt by build.py); data\ (starter prefab catalogs)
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
- **Select and transform**: click selects, Ctrl+click adds; Space cycles move / rotate / scale; the toolbar's pivot
  switch turns about the model's centre or its origin. End drops to the ground, Ctrl+D duplicates, Delete deletes,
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
  folder you choose (use a new, empty folder).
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

## Credits
Compiled in: Dear ImGui 1.91.5, docking branch (MIT, `external\imgui\LICENSE.txt`); stb_vorbis by Sean Barrett
(public domain / MIT); the icon names of IconFontCppHeaders by Juliette Foucaut and Doug Binks (zlib,
`external\IconFontCppHeaders\licence.txt`). Fonts, shipped unmodified with their licence files: Play by Jonas
Hecksher, Russo One by Jovanny Lemonad and PT Mono by ParaType (SIL Open Font Licence 1.1, `external\fonts\*\OFL.txt`),
and the Lucide icons (ISC, Feather-derived icons MIT, `external\fonts\lucide\LICENSE`).
