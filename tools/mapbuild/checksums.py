"""Checksum: each baked map's collision checksum, which a game server must send for that map."""

import binconfig
import checksum

from mapbuild.model import MapBuild

FULL_MAP_OBJECT_COUNT = 200  # a shipped map with more client objects counts as a full stock map


def compute(build: MapBuild, game_read, progress):
    """Computes and prints the checksum of every map project of the build into build.checksums."""
    # game_read(path) returns a file of the game itself (None if it has none); the build's own files come first.

    def read(path):
        """Returns a file from the build, else from the game."""
        return build.files[path] if path in build.files else game_read(path)

    for project_name, path in build.projects():
        progress.step(f"computing the collision of {project_name}")
        try:
            value, object_count = checksum.collision_checksum(binconfig.load(build.files[path]), read)
        except Exception as error:  # noqa: BLE001 - any map the method cannot handle yet is reported, not fatal
            progress.note(f"{project_name}: collision checksum not computed ({error})")
            continue
        note = ""
        if build.tag == "069":
            shipped = game_read(path)
            if (
                shipped is not None
                and len(binconfig.load(shipped).child("client_objects").value) > FULL_MAP_OBJECT_COUNT
            ):
                note = (
                    "  (0.69 edit of a full stock map: if its collision changed, take the value the game logs instead)"
                )
        build.checksums[project_name] = value
        progress.note(f"{project_name}: collision checksum {value:x} ({object_count} collision objects){note}")
