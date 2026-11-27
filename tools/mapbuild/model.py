"""The data the pipeline's stages share: the build, its findings, and the progress lines the editor reads."""

# Progress protocol: one line per event on standard output, read by the editor (docs/formats.md).

import contextlib
import dataclasses
import os
import re
import struct
import sys
import threading

import binconfig

PROJECT_FILE = re.compile(r"projects/(.+)/client_project")
ERROR = "error"
WARNING = "warning"
# What binconfig.load raises on a damaged file: no config header, offsets or counts past the end, no name end.
CONFIG_ERRORS = (AssertionError, struct.error, IndexError, ValueError, RecursionError)
EXIT_FAILED = 1
EXIT_CANCELLED = 3
BYTES_STEP = 8 << 20  # a bytes line at most every 8 MB; smaller files print none
FIELD_SEPARATOR = " | "
# Test hook: the run waits at the start of the stage named here until it is cancelled (or PAUSE_SECONDS pass), so a
# test can cancel at a known point. Never set in normal use.
PAUSE_VARIABLE = "VOSTOK_BAKE_TEST_PAUSE"
PAUSE_SECONDS = 30


def load_config(data):
    """Returns the root node of a binary config, or None when the bytes are not one."""
    try:
        return binconfig.load(data)
    except CONFIG_ERRORS:
        return None


@dataclasses.dataclass
class Finding:
    """One result of a validation rule: an error stops the bake, a warning is printed."""

    severity: str
    message: str
    path: str = ""  # the project or archive path the finding is about; empty for the whole build
    fix: str = dataclasses.field(default="", compare=False)  # what to do about it (empty: the stage's advice)

    def __str__(self):
        """The finding as one line of text."""
        return f"{self.path}: {self.message}" if self.path else self.message


@dataclasses.dataclass
class MapBuild:
    """A map build: the files that go into the archives, each map's metadata, and what the stages found."""

    source: str  # the overlay folder the files come from
    tag: str  # the game version the build is for: "047" or "069"
    files: dict = dataclasses.field(default_factory=dict)  # archive path -> bytes
    maps: dict = dataclasses.field(default_factory=dict)  # project -> metadata.MapInfo
    findings: list = dataclasses.field(default_factory=list)  # Finding, in the order the stages found them
    checksums: dict = dataclasses.field(default_factory=dict)  # project -> collision checksum (int)
    # Game files the build changes besides its maps (build.py's 0.47 look). The build's own files override them; only
    # write packs them, the other stages see them as part of the game the maps are baked onto.
    base: dict = dataclasses.field(default_factory=dict)  # archive path -> bytes

    def archive_files(self):
        """Everything that goes into the archives: the base, overridden by the build's own files."""
        return {**self.base, **self.files}

    def projects(self):
        """The map projects (client_project files) among the files, sorted: [(project, archive path)]."""
        matches = (PROJECT_FILE.fullmatch(path) for path in sorted(self.files))
        return [(match.group(1), match.group(0)) for match in matches if match]


class Cancelled(Exception):
    """The run was cancelled on request (the editor sent "cancel")."""


class BakeError(Exception):
    """A failure the user can act on: what went wrong, the file it is about, and what to do."""

    def __init__(self, message, file="", fix=""):
        """Keeps the message (also the exception's text), the file and the advice."""
        super().__init__(message)
        self.message = message
        self.file = file
        self.fix = fix


def print_line(text):
    """Prints a line at once (the editor shows the bake's output while it runs)."""
    print(text, flush=True)


def clean_field(text):
    """A failure line's field: one line, without the field separator."""
    return " ".join(str(text).split()).replace(FIELD_SEPARATOR.strip(), "/")


def cancel_from_stdin(words=("cancel",)):
    """Returns an event that is set when standard input brings one of the words (a line of its own)."""
    # A daemon thread: it never keeps the tool running, and the end of the input (no editor) just ends it.
    event = threading.Event()

    def listen():
        """Reads lines until one is a cancel word or the input ends."""
        for line in sys.stdin:
            if line.strip() in words:
                event.set()
                return

    threading.Thread(target=listen, daemon=True).start()
    return event


class Progress:
    """Prints the progress lines and stops the run when it is cancelled."""

    def __init__(self, total, out=print_line, stages=(), cancel=None):
        """Counts towards `total` steps through the named stages; `out` takes each line; `cancel` is an event."""
        self.total = total
        self.done = 0
        self.out = out
        self.stages = list(stages)
        self.stage_name = ""
        self.cancel = cancel or threading.Event()
        self.shielded = False
        self.bytes_shown = 0

    def check_cancel(self):
        """Stops the run (Cancelled) when it was cancelled, unless inside shield()."""
        if self.cancel.is_set() and not self.shielded:
            raise Cancelled()

    @contextlib.contextmanager
    def shield(self):
        """Work inside this block is never cancelled (a commit that must not stop half-way)."""
        self.shielded = True
        try:
            yield
        finally:
            self.shielded = False

    def stage(self, name):
        """Begins a stage of `stages` and prints its line."""
        self.check_cancel()
        self.stage_name = name
        number = self.stages.index(name) + 1 if name in self.stages else 0
        self.out(f"[stage {number}/{len(self.stages)}] {name}")
        if os.environ.get(PAUSE_VARIABLE) == name:
            self.cancel.wait(PAUSE_SECONDS)
            self.check_cancel()

    def step(self, text):
        """Counts and prints one step."""
        self.check_cancel()
        self.done = min(self.done + 1, self.total)
        self.bytes_shown = 0
        self.out(f"[{self.done}/{self.total}] {text}")

    def bytes(self, done, total, label=""):
        """Reports bytes of the step in progress; prints a line every BYTES_STEP and at the end of big files."""
        self.check_cancel()
        if total < BYTES_STEP:
            return
        if done - self.bytes_shown >= BYTES_STEP or (done == total and self.bytes_shown < total):
            self.bytes_shown = done
            self.out(f"[bytes {done}/{total}] {label}".rstrip())

    def note(self, text):
        """Prints a line that is not a step."""
        self.out(text)

    def failed(self, message, file="", fix=""):
        """Prints the failure line for the stage in progress."""
        fields = (self.stage_name, file, message, fix)
        self.out("[failed] " + FIELD_SEPARATOR.join(clean_field(field) for field in fields))

    def cancelled(self):
        """Prints the cancelled line."""
        self.out("[cancelled]")
