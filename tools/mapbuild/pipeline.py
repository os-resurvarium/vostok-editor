"""Runs the map build pipeline: the overlay through every stage into a delivery target (bake.py, build.py)."""

# A base (optional, e.g. build.py's 0.47 look) has step_count() and files(progress); its files become MapBuild.base,
# which the overlay's files override.

import os
import sys

import resindex

from mapbuild import checksums, collect, normalize, validate
from mapbuild.model import (
    EXIT_CANCELLED,
    PROJECT_FILE,
    WARNING,
    BakeError,
    Cancelled,
    Progress,
    print_line,
)

STAGES = ("check", "base", "collect", "normalize", "validate", "prepare", "checksums", "write", "deliver")
# What to do when a stage fails without advice of its own.
STAGE_FIXES = {
    "check": "Check the game folder (File > Game folders) and the test copy folder (Bake window)",
    "base": "Read the log: the step before the error names the shader or setting that failed",
    "collect": "Check that every file of the overlay folder can be read (not open in another program)",
    "normalize": "Open the map in the editor and save it again",
    "validate": "Open the map in the editor and save it again",
    "prepare": "Check the free space on the test copy's drive, and close a game started from the test copy",
    "checksums": "Read the log: the map named in the last step could not be measured",
    "write": "Check the free space on the test copy's drive, then bake again",
    "deliver": "Close a game started from the test copy, then bake again",
}


def run(overlay_folder, game_folder, target, cache_folder, base=None, cancel=None, out=print_line):
    """Builds the overlay (plus the base's files) and delivers it into the target; stops on a refusal, an error or a
    cancel (the event `cancel`), leaving the target as it was."""
    stages = [stage for stage in STAGES if base or stage != "base"]
    progress = Progress(0, out=out, stages=stages, cancel=cancel)
    try:
        build_and_deliver(overlay_folder, game_folder, target, cache_folder, base, progress)
    except Cancelled:
        target.discard()
        progress.cancelled()
        sys.exit(EXIT_CANCELLED)
    except BakeError as error:
        target.discard()
        progress.failed(error.message, error.file, error.fix or STAGE_FIXES.get(progress.stage_name, ""))
        sys.exit(error.message)
    except SystemExit as stop:
        if isinstance(stop.code, str):  # a refusal with its reason (sys.exit in a stage)
            target.discard()
            progress.failed(stop.code, "", STAGE_FIXES.get(progress.stage_name, ""))
        raise
    except Exception as error:
        target.discard()
        progress.failed(f"{type(error).__name__}: {error}", "", "Read the log for the error's details")
        raise


def build_and_deliver(overlay_folder, game_folder, target, cache_folder, base, progress):
    """The stages in order (see STAGES); raises on a refusal, an error or a cancel."""
    # Check the target before anything is read or written.
    progress.stage("check")
    target.check()
    paths = collect.overlay_paths(overlay_folder)
    projects = [path for path in paths if PROJECT_FILE.fullmatch(path)]
    base_steps = base.step_count() if base else 0
    progress.total = base_steps + len(paths) + len(projects) + target.step_count()
    progress.note(f"baking {len(paths)} edited files into {target.description}")

    # Build: the base, the overlay, the editor's data stripped, validated (an error stops here, nothing written yet).
    base_files = {}
    if base:
        progress.stage("base")
        base_files = base.files(progress)
    progress.stage("collect")
    build = collect.collect(overlay_folder, paths, target.tag, progress)
    build.base = base_files
    progress.stage("normalize")
    normalize.normalize(build)
    progress.stage("validate")
    check_findings(validate.validate(build), progress)

    # Deliver: stage the target's own files, the checksums and extra files, the archives; then make them live.
    progress.stage("prepare")
    target.prepare(progress)
    progress.stage("checksums")
    resindex.CACHE = cache_folder
    os.makedirs(cache_folder, exist_ok=True)
    game_index = resindex.Index(game_folder, target.tag)

    def game_read(path):
        """Returns a file of the game the maps are baked onto: the base's, else the game's own (None if neither)."""
        return build.base[path] if path in build.base else game_index.read(path)

    checksums.compute(build, game_read, progress)
    build.files.update(target.extra_files(build, game_read, progress))
    progress.stage("write")
    target.write(build, progress)
    progress.stage("deliver")
    with progress.shield():  # from here on the bake finishes: a cancel arriving now is too late
        target.commit(progress)


def check_findings(findings, progress):
    """Prints the warnings; raises BakeError (every error, the first one's file and advice) when there are errors."""
    for finding in findings:
        if finding.severity == WARNING:
            progress.note(f"warning: {finding}")
    problems = validate.errors(findings)
    if problems:
        message = "\n".join(str(finding) for finding in problems)
        raise BakeError(message, problems[0].path, problems[0].fix)
