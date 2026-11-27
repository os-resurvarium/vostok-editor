"""Play-test modes: each baked 0.69 map that has no team match gets one, listed in game_maps.options."""

# playtest.py starts a map through a game mode that names it; a map without a team match mode gets one from its
# base mode (map.json, default a team match).

import binconfig

from mapbuild.model import MapBuild

GAME_MAPS = "gameplay/game_maps.options"
PLAY_MODE_PREFIX = "vostok_play_"
TEAM_MATCH = 1  # mode.mode value of a team match
# The settings a play test mode takes from the map's own mode.
MAP_KEYS = (
    "level_name",
    "weather",
    "ui.loading_screen",
    "ui.loading_screen_id",
    "ui.map_name",
    "ui.minimap_props",
    "ui.loading_music",
)


def map_modes(read):
    """Yields (mode name, project, map name, mode config) for every mode listed in game_maps.options."""
    listed = read(GAME_MAPS)
    if listed is None:
        return
    for entry in binconfig.load(listed).child("game_maps").value:
        config = entry.child("config_name")
        if config is None:
            continue
        descriptor = config.text()[: -len(".options")]
        data = read(f"gameplay/game_modes/{descriptor}.options")
        if data is None:
            continue
        root = binconfig.load(data)
        node = root.get("mode.match_making_params.map_name")
        named = node.text() if node is not None else ""
        yield descriptor, named if "/" in named else named + "/default", named, root


def replace_key(target, source, dotted):
    """Replaces the setting at a dotted path in target with source's copy (or removes it if source lacks it)."""
    parent_path, _, key = dotted.rpartition(".")
    target_parent = target.get(parent_path) if parent_path else target
    source_parent = source.get(parent_path) if parent_path else source
    if target_parent is None:
        return
    kept = [child for child in target_parent.value if child.name != key.encode()]
    replacement = source_parent.child(key) if source_parent is not None else None
    if replacement is not None:
        kept.append(replacement.copy())
    target_parent.value = kept


def play_mode_files(build: MapBuild, game_read, progress):
    """Returns the play test mode files for the build's 0.69 maps (and the extended map list), else {}."""
    if build.tag != "069":
        return {}

    def read(path):
        """Returns a file from the build, else from the game."""
        return build.files[path] if path in build.files else game_read(path)

    projects = [project for project, _ in build.projects()]
    if not projects or read(GAME_MAPS) is None:
        return {}
    # The map's own mode for each project, preferring the one named after the project.
    modes = {}
    for descriptor, project, named, root in map_modes(read):
        if project not in modes or descriptor == project.replace("/", "_"):
            modes[project] = (named, root)
    game_maps = binconfig.load(read(GAME_MAPS))
    listed = game_maps.child("game_maps")
    # One mode per baked map that is not a team match map already, listed in game_maps.options.
    extra = {}
    for project in projects:
        named, own = modes.get(project, (project, None))
        own_kind = own.get("mode.mode") if own is not None else None
        if own_kind is not None and own_kind.value == TEAM_MATCH:
            continue
        base_mode = build.maps[project].base_mode
        template = read(f"gameplay/game_modes/{base_mode}.options")
        if template is None:
            progress.note(f"{project}: no play-test mode (the game has no base mode {base_mode})")
            continue
        play = binconfig.load(template)
        play.get("mode.match_making_params.map_name").set_text(named)
        if own is not None:
            for key in MAP_KEYS:
                replace_key(play.child("mode"), own.child("mode"), key)
        descriptor = PLAY_MODE_PREFIX + project.replace("/", "_")
        extra[f"gameplay/game_modes/{descriptor}.options"] = binconfig.dump(play)
        entry_name = descriptor + ".options"
        if not any(
            entry.child("config_name") is not None and entry.child("config_name").text() == entry_name
            for entry in listed.value
        ):
            entry = listed.value[0].copy()
            entry.child("config_name").set_text(entry_name)
            listed.value.append(entry)
    if extra:
        extra[GAME_MAPS] = binconfig.dump(game_maps)
    return extra
