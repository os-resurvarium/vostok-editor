"""Normalize: removes the editor-only data from the build's map projects; the game never sees it."""

# The editor-only namespace: fields named editor_* at any depth (written by project/editor_data.h) and EDITOR_KEYS at
# the top. Hidden objects stay (hiding is a view state); linked prefab copies bake as the plain objects they are.

import binconfig

from mapbuild.model import MapBuild, load_config

EDITOR_PREFIX = b"editor_"
EDITOR_KEYS = ()  # top-level key names (bytes); none yet


def is_editor_only(node, top_level):
    """True when a config node belongs to the editor-only namespace."""
    return node.name.startswith(EDITOR_PREFIX) or (top_level and node.name in EDITOR_KEYS)


def strip_node(node, top_level=False):
    """Removes the editor-only children below a container node; returns how many nodes it removed."""
    if node.kind() not in binconfig.CONTAINERS:
        return 0
    kept = [child for child in node.value if not is_editor_only(child, top_level)]
    removed = len(node.value) - len(kept)
    node.value = kept
    return removed + sum(strip_node(child) for child in kept)


def normalize(build: MapBuild):
    """Strips the editor-only data from every map project of the build, in place."""
    # A project without editor data keeps its exact bytes (it is not written again); one that does not load is left
    # for validate to report.
    for _, path in build.projects():
        root = load_config(build.files[path])
        if root is not None and strip_node(root, top_level=True):
            build.files[path] = binconfig.dump(root)
