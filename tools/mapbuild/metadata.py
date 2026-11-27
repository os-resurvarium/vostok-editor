"""Map metadata: projects/<map>/map.json in the overlay, optional; every field has a default."""

# map.json is for the pipeline, never the game: Bake reads base_mode; the other fields are kept for a map pack manifest.

import dataclasses
import json

FILE_NAME = "map.json"
FORMAT = 1  # the map.json format this code reads; a file with a higher one was written by a newer editor
DEFAULT_BASE_MODE = "level_10_day_tdm"  # a team match: the play-test mode's template when map.json names none


@dataclasses.dataclass
class MapInfo:
    """One map's metadata: the fields of map.json, with their defaults."""

    id: str  # the project path, e.g. "level_01/day_farmstead"; must match the folder map.json is in
    name: str = ""  # the name players see; default: the id
    author: str = ""
    version: int = 1  # the map's own version, raised by its author with each release
    base_mode: str = DEFAULT_BASE_MODE  # the game mode (gameplay/game_modes/<name>.options) its matches copy rules from
    modes: tuple = ()  # the game modes the map is made for; default: the base mode alone
    players: int = 0  # the most players the map is made for; 0 = not stated (neither the map nor a mode holds it)
    loading_text: str = ""  # the loading screen's text
    format: int = FORMAT

    def __post_init__(self):
        """Fills the defaults that follow from other fields."""
        self.name = self.name or self.id
        self.modes = tuple(self.modes) or (self.base_mode,)


class MetadataError(ValueError):
    """A map.json that cannot be used; the message says why."""


# Each field's JSON type (a JSON list for a tuple); bool is not an int here (JSON true is no version number).
FIELD_TYPES = {field.name: list if field.type is tuple else field.type for field in dataclasses.fields(MapInfo)}


def defaults(project):
    """The metadata of a project without a map.json."""
    return MapInfo(id=project)


def parse(project, data):
    """Reads a project's map.json (bytes); raises MetadataError with the reason when it is not valid."""
    try:
        fields = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise MetadataError(f"{FILE_NAME} is not valid JSON ({error})") from error
    if not isinstance(fields, dict):
        raise MetadataError(f"{FILE_NAME} must hold one JSON object")
    for key, value in fields.items():
        if key not in FIELD_TYPES:
            raise MetadataError(f"{FILE_NAME}: unknown field {key!r}")
        wanted = FIELD_TYPES[key]
        if not isinstance(value, wanted) or isinstance(value, bool):
            raise MetadataError(f"{FILE_NAME}: {key} must be a {wanted.__name__}")
    if any(not isinstance(mode, str) for mode in fields.get("modes", [])):
        raise MetadataError(f"{FILE_NAME}: modes must be a list of mode names")
    if fields.get("format", FORMAT) > FORMAT:
        raise MetadataError(f"{FILE_NAME}: format {fields['format']} is newer than this bake reads ({FORMAT})")
    if fields.setdefault("id", project) != project:
        raise MetadataError(f"{FILE_NAME}: id {fields['id']!r} is not the project's folder {project!r}")
    if fields.get("version", 1) < 1 or fields.get("players", 0) < 0:
        raise MetadataError(f"{FILE_NAME}: version must be 1 or more, players 0 or more")
    if "/" in fields.get("base_mode", "") or not fields.get("base_mode", DEFAULT_BASE_MODE):
        raise MetadataError(f"{FILE_NAME}: base_mode must name a mode of gameplay/game_modes")
    return MapInfo(**fields)
