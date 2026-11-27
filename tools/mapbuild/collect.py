"""Collect: reads the overlay's files into a build, and each map's metadata (map.json or its defaults)."""

import os
import re

from mapbuild import metadata
from mapbuild.model import ERROR, Finding, MapBuild

METADATA_FILE = re.compile(r"projects/(.+)/" + re.escape(metadata.FILE_NAME))


def read_file(path):
    with open(path, "rb") as opened:
        return opened.read()


def overlay_paths(overlay_folder):
    """Returns {archive path: file path} of every file in the overlay, sorted."""
    paths = {}
    for folder, _, names in os.walk(overlay_folder):
        for name in names:
            full_path = os.path.join(folder, name)
            paths[os.path.relpath(full_path, overlay_folder).replace(os.sep, "/")] = full_path
    return dict(sorted(paths.items()))


def collect(overlay_folder, paths, tag, progress):
    """Reads the overlay's files (paths from overlay_paths) into a new build for game version `tag`."""
    # map.json is the pipeline's, not the game's: it becomes the map's metadata and stays out of the archives.
    build = MapBuild(source=overlay_folder, tag=tag)
    metadata_files = {}
    for relative_path, full_path in paths.items():
        described = METADATA_FILE.fullmatch(relative_path)
        progress.step(f"{'reading' if described else 'packing'} {relative_path}")
        if described:
            metadata_files[described.group(1)] = read_file(full_path)
        else:
            build.files[relative_path] = read_file(full_path)
    for project, _ in build.projects():
        build.maps[project] = metadata.defaults(project)
    for project, data in metadata_files.items():
        try:
            build.maps[project] = metadata.parse(project, data)
        except metadata.MetadataError as error:
            fix = f"Correct or delete projects/{project}/{metadata.FILE_NAME}"
            build.findings.append(Finding(ERROR, str(error), project, fix))
    return build
