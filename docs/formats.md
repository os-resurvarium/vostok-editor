# Formats

The files and protocols the editor and its tools write.

## Editor-only data in a map project
Any field whose name starts with `editor_` (at any depth), plus the top-level keys in
`tools/mapbuild/normalize.py` `EDITOR_KEYS`, is editor-only: the bake's normalize stage strips it, so the game never
sees it. The editor writes `editor_hidden`, `editor_frozen`, `editor_group`, `editor_layer`, `editor_sets`,
`editor_prefab`, `editor_prefab_instance`, `editor_prefab_key`, `editor_prefab_revision` on objects and
`editor_bookmarks` at the top. Hidden objects are still baked; a linked prefab copy bakes as plain objects.

## map.json
`projects/<map>/map.json` in the overlay, optional, never baked into the archives. Every field has a default
(`tools/mapbuild/metadata.py`, `MapInfo`); an unknown field, a wrong type or another map's id stops the bake.
```
{
 "format": 1,                      a newer format stops the bake
 "id": "level_01/day_mk1",         the project path; must match the folder
 "name": "Farmstead",              shown to players (default: the id)
 "author": "",
 "version": 1,
 "base_mode": "level_10_day_tdm",  the mode the play test copies its rules from
 "modes": ["level_10_day_tdm"],    default: the base mode
 "players": 0,                     0 = not stated
 "loading_text": ""
}
```

## Progress protocol
The bake, build and play-test tools print one line per event (`tools/mapbuild/model.py`); the editor parses them.
```
[3/120] packing projects/level_01/day/client_project     a step: its number, the steps in all, what it does
[stage 4/8] validate                                     a stage: its number, the stages in all, its name
[bytes 52428800/1468006400] resources.42.db              bytes of the step in progress (big files, every 8 MB)
[failed] write | resources.42.db | does not read back | Check the free space ...
                                                         stage | file | what went wrong | what to do
[cancelled]                                              stopped on request; nothing was changed
```
Exit code 0 done, 1 failed, 3 cancelled. Other lines go to the log. With `--stdin-control` a tool reads `cancel`
(bake) or `stop` (play test) on its standard input and stops at its next report. A bake stages everything in
`<test copy>\.vostok_bake` and only the deliver stage replaces files, so a cancel or failure before deliver leaves the
test copy byte for byte as it was. Each tool runs in a Windows job object; the editor ends that job object when a tool
has not stopped 10 s after Cancel or Stop.

## .vprefab
`<data>\prefabs\<catalog>\<name>.vprefab` (picture: `<name>.dds` beside it). Text, UTF-8, LF or CRLF; blank lines and
lines starting with `#` are skipped. The name and catalog are the file's.
```
vprefab 1                                   format; a newer one is refused
revision 2                                  counts the saves; linked copies of an older revision are out of date
author "name"
description "A brick house with its shed"
tags "village" "brick"                      zero or more
object 1 visual collision walker_collision  key (stable; linked copies find their objects by it), list (visual,
  model_name string "building/house_01"     collision, client, respawn, zone), the collision kinds a mesh gets
  position f3 4.5 0 -2.25                   relative to the pivot (the selection's ground centre)
  rotation f3 0 1.57079637 0
  scale f3 1 1 1
end
object 2 client
  game_object_type string "light"
  meshes array                              a table or array holds fields up to its "end"
    - table                                 "-": an item without a name
      position f3 0 0 0
    end
  end
  clip_angle int -90 @type=0x1f @extra=255  attributes keep what a field needs to round-trip byte for byte
end
```
A field line is `name type value...`. Types: `bool` (true / false), `int`, `float`, `string` (quoted; `\"`, `\\`,
`\n`, `\t`, `\xHH`), `f2` `f3` `f4`, `table`, `array`. A name is bare when it is letters, digits and `_`, else quoted.
Floats are written with 9 significant digits so they read back to the same bits. `@type=` (when the type byte's low
half is not 0), `@extra=`, `@count=` (when not 4) and `@hash=` (an unnamed field's hash) appear only where needed.

The starter library (`Buildings`, `Landmarks`, `Rudnya`) is made from `tools/data/prefabs/prefabs_*.json` the
first time the prefabs folder is missing.

## .vautosave
`<data>\autosave\<map>\<date-time>.vautosave`: text lines (format, map, time, file count), then each file as
`file <size> <path>` followed by its bytes. Written as `.tmp`, then renamed. Each running editor keeps a session file
in `<settings folder>\sessions` (`data <data folder>`), held open without sharing and removed on a clean exit; a file
that opens belongs to a dead editor, so its autosaves are offered for recovery.

## Settings
`VostokEditor.ini` holds the settings and key bindings (`key.<command id>=Ctrl+Shift+S`); `VostokEditor_layout.ini`
the docked layout; `theme.ini` overrides lines of `themes\rough_dark.ini` (sections `[colour]`, `[size]`, `[font]`,
`[look]`, `[imgui]`).

Each game folder is a `[workspace]` block:
```
[workspace]
name=Survarium (Steam)
game=C:\Games\Survarium\game  the game folder (holds resources.00.db); only read
reference=                    optional 0.47b2 game folder, read only by the 0.47 tools (Port map, weather variants,
                              Meshes from 0.47); opening, editing, Bake and Play never use it
install=D:\Vostok test copy   the test copy Bake writes
data=                         edits and caches (empty: <settings folder>\workspaces\<name>)
```
Bake takes no options: it builds the overlay as it is and writes each map's collision checksum to
`<data>\checksums_<047|069>.json`. Files from Vostok Editor 1.4 and older may hold `bake_args=` (options of the
removed 0.47 look bake, such as `--env min_auto_exposure_value=11`) and `checksums=` (a server's checksum table that
only that bake updated): both are ignored when read and gone from the file after the next save, as any unknown key.

## Import descriptions
Import asset > Terrain and > Vegetation read a JSON file; paths inside are relative to that file. Types: `num`,
`int`, `bool`, `str`, `[n]` an array of n numbers; "req" = required, else the default applies. All imports use the
scene import's frame (glTF: right-handed, y up, metres; columns run along +x, rows along +z) and the window's "origin
goes to" offset.

### Terrain description
Ground tiles (`tile` metres square, with collision) are baked from a heightmap and layers.

| key | type | default | meaning |
|---|---|---|---|
| `heightmap` | str | req | 16-bit PNG / TIFF, or `.raw` / `.r16` (16-bit; square when `columns` / `rows` are missing) |
| `columns`, `rows` | int | 0 | RAW size in samples (pictures give their own) |
| `big_endian` | bool | false | RAW byte order |
| `flip_rows` | bool | false | the picture's top row is the far edge |
| `transpose` | bool | false | the picture's columns run along z, its rows along x |
| `size` | [2] | [512, 512] | extent in metres (x, z); must be positive |
| `height` | [2] | [0, 100] | metres at sample value 0 and 65535 |
| `origin` | [3] | [0, 0, 0] | metres added to the terrain's corner (y is also the base of `rules.height`) |
| `tile` | num | 64 | tile size in metres |
| `spacing` | num | 1 | mesh vertex spacing in metres (at least 0.25) |
| `texels` | int | 1024 | colour texture size per tile |
| `normal_texels` | int | 0 | normal map size per tile (0 = as `texels`) |
| `near` | [4] | zeros | x0 z0 x1 z1 in metres: tiles outside it use `texels_far` and `spacing_far` |
| `texels_far`, `spacing_far` | int, num | 0 | values for far tiles (0 = as the near ones) |
| `collision_far` | bool | true | false: far tiles get no collision |
| `region` | [4] | zeros | x0 z0 x1 z1 in metres: bake only these tiles |
| `material` | str | none | `"layered"`: the game's layered terrain material (five layers per tile at most) |
| `mask_texels` | int | 256 | layered material: weight mask size per tile |
| `triplanar`, `stochastic` | bool | true | texture sampling without stretching on slopes / without visible repeats |
| `height_blend` | num | 0.15 | how sharply layers meet by their `height_texture` |
| `macro_variation` | num | 0.12 | large-scale colour variation |
| `cavity_darkening` | num | 0.25 | darkening in hollows |
| `erosion` | object | none | `droplets` (int, 0 = off) and `seed` (int, 1); feeds the `flow` and `sediment` rule inputs |
| `detail` | object | none | close-up detail: `albedo`, `normal` (str), `repeat` (2), `normal_repeat` (2.7), `lerp` (0.35), `normal_scale` (1.5) |
| `preset` | str | none | `"natural"`: five rule layers (grass, rocky, cliff, riverbed, bog) from game textures go before yours; also used when `layers` is empty (erosion then defaults to one droplet per two samples) |
| `layers` | array | none | the ground layers, below |

A layer:

| key | type | default | meaning |
|---|---|---|---|
| `name` | str | `layer_<n>` | layer name |
| `albedo`, `normal` | str | none | texture files; `game:<path>` names a game texture |
| `tile` | num | 4 | metres per texture repeat |
| `surface` | str | `ground` | the game's surface type (footsteps, impacts): `grass`, `gravel`, `stone`, `sand`, `ground`, ... |
| `tint` | [3] | [1, 1, 1] | r g b multiplier |
| `weights` | str | none | weight map picture, stretched over `size` |
| `channel` | int | 0 | weight map channel: 0 r, 1 g, 2 b, 3 a |
| `strength` | num | 1 | factor on the weight map's weight (used when there are no `rules`) |
| `rules` | object | none | grow the layer by terrain shape instead of a weight map, below |
| `height_texture` | str | none | grey picture for `height_blend` |
| `slot` | str | `name` | layered material: layers with the same slot share one texture |
| `fallback` | str | none | layered material: the layer that takes this one's weight in a tile that cannot keep it |

`rules` keys `height` (metres), `slope` (degrees), `convex`, `flow` and `sediment` are bands `[min, max, soft edge]`
(soft edge optional); a missing band accepts everything. `noise` (0.35) and `noise_scale` (40 m) shift the inputs
randomly; `strength` (1) scales the weight.

```json
{"heightmap": "height.png", "size": [1024, 1024], "height": [0, 120], "texels": 2048,
 "layers": [{"name": "grass", "albedo": "grass_a.png", "normal": "grass_n.png", "surface": "grass",
             "rules": {"slope": [0, 25, 6]}},
            {"name": "rock", "albedo": "game:terrain/rock_a", "weights": "rock_mask.png", "channel": 1}]}
```

### Vegetation description
`{"plants": [...]}`; each plant:

| key | type | default | meaning |
|---|---|---|---|
| `model` | str | req | `.obj`, `.gltf`, `.glb` or `.fbx`; a plant that fails to load is reported and skipped |
| `name` | str | `plant_<n>` | model and material name |
| `instances` | array | req | placements: `[x, y, z, yaw degrees, scale]` (yaw 0 and scale 1 when missing), or `[x, y, z, qx, qy, qz, qw, sx, sy, sz]` |
| `collision` | str | `trunk` | `trunk`: only opaque surfaces collide (cut-out leaves let players through); `full`; `none` |
| `batch` | bool | false | merge all instances into one model per 64 m cell, without collision: for grass and flowers |

Positions are in the file's frame, so the window's scale and "z is up" settings apply to them too.

```json
{"plants": [{"name": "pine", "model": "meshes/pine.obj", "instances": [[10, 0, 4, 90, 1.2], [30, 0.5, 8]]},
            {"name": "grass", "model": "meshes/tuft.obj", "batch": true, "collision": "none",
             "instances": [[1, 0, 1], [1.4, 0, 2.2]]}]}
```

### Scene import
Reads glTF 2.0 (`.gltf` / `.glb`) and binary FBX. Every mesh becomes one game model, every node a placed object with
its position, rotation and scale (a shearing node is placed approximately and reported). Set the window's scale (1 =
metres, 0.01 = centimetres) and "z is up in the file" to match the exporter. `EXT_mesh_gpu_instancing` gives one object
per instance. A mesh's glTF `extras` may hold `collision` (false: none), `lod_level` (0 to 2), `lod_switch` (screen
sizes) and `lods` (mesh indices of the lower detail levels). Models named after plants (`tree`, `bush`, `plant`, ...)
get no collision on cut-out leaves.

### Exporters
- **Unity** (2021 or newer): copy `exporters\unity\VostokExport.cs` into an `Editor` folder under `Assets`, open the
  scene, Tools > Vostok > Export map. Out: `objects.json` + `meshes\` (import on the Vegetation tab), `terrain_<n>.json`
  per terrain, `vegetation.json`, `export_report.txt`.
- **Unreal Engine 5**: enable the Python Editor Script Plugin and the glTF Exporter, open the level, Tools > Execute
  Python Script with `exporters\unreal\vostok_export.py`. Out (`Saved\vostok_export`): `scene.glb` (import with scale 1)
  and `terrain_<n>.json`; fill in each layer's textures by hand, Unreal keeps them in the landscape material.
- Import in the order terrain, scene, vegetation, all with the same origin, and look from above: buildings must stand on
  the terrain, not mirrored to it. If not, fix the z flip (Unity) or `AXES` (Unreal).
- The asset pack's licence must allow its models and textures in a released game.
