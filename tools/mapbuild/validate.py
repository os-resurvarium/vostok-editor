"""Validate: the rules a build must pass, as functions that return findings (an error stops the bake)."""

# A build rule looks at the whole build, a project rule at one loaded map project (each project is loaded once).

import math
import struct

from mapbuild.model import ERROR, WARNING, Finding, MapBuild, load_config

MIN_TEAM_DISTANCE = 40  # metres between the two teams' nearest spawns


def team_spawns(root):
    """Returns [((x, y, z), team)] of a map project's respawn points ([] without them)."""
    points = root.get("server_objects.respawn_points")
    if points is None:
        return []
    spawns = []
    for point in points.value:
        position, team = point.child("position"), point.child("team")
        if position is not None and team is not None:
            spawns.append((struct.unpack_from("<3f", position.value), team.value))
    return spawns


def teams_too_close(spawns):
    """Returns the problem when team 0's and team 1's nearest spawns are under MIN_TEAM_DISTANCE apart, else None."""
    first_team = [position for position, team in spawns if team == 0]
    second_team = [position for position, team in spawns if team == 1]
    if not first_team or not second_team:
        return None
    distance = min(
        math.dist((first[0], first[2]), (second[0], second[2])) for first in first_team for second in second_team
    )
    return f"the teams spawn only {distance:.0f} m apart" if distance < MIN_TEAM_DISTANCE else None


def has_files(build):
    """An empty overlay has nothing to bake (unless the build changes game files of its own)."""
    if not build.files and not build.base:
        yield Finding(ERROR, "nothing to bake (Save a map in the editor first)", build.source, "Save a map first")


def spawns_apart(project, root):
    """The teams' spawns are far enough apart."""
    problem = teams_too_close(team_spawns(root))
    if problem:
        yield Finding(WARNING, problem, project)


BUILD_RULES = (has_files,)
PROJECT_RULES = (spawns_apart,)


def validate(build: MapBuild):
    """Runs every rule; adds their findings to the build's and returns all of them."""
    for rule in BUILD_RULES:
        build.findings.extend(rule(build))
    for project, path in build.projects():
        root = load_config(build.files[path])
        if root is None:
            damaged = "the map project is not a binary config file (damaged?)"
            fix = "Open the map in the editor and save it again, or delete this file from the overlay folder"
            build.findings.append(Finding(ERROR, damaged, path, fix))
            continue
        for rule in PROJECT_RULES:
            build.findings.extend(rule(project, root))
    return build.findings


def errors(findings):
    """The findings that stop a bake."""
    return [finding for finding in findings if finding.severity == ERROR]
