#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = ["pillow"]
# ///
"""Drives the native macOS build of Metal Arms for tools/check_macos.sh.

title  Starts the game in the `play` launch mode and waits for the title screen or the main menu.
level  Walks from there through the menus into the first campaign level with scripted pad input
       (MA_PAD_SCRIPT) and checks the game's log, the draw count and the captured frame.
pad    Reaches the level the same way, then holds the left stick of an SDL virtual gamepad
       (MA_VIRTUAL_PAD) and reads the world position of Glitch from the game's log. A second
       run with no stick input must leave the position unchanged.
csv    Starts the game with MA_CSV_DUMP and compares the table that it logs with tools/check_csv.py.

The driver needs no screen recording permission and sends no synthetic key events: the game
writes its own frames (MA_CAPTURE_DIR, MA_CAPTURE_EVERY) and its own log (MA_LOG).

What the game must do for this driver, in every build configuration:
- MA_LOG=<file>: append its log lines to the file, with the dev print "LOAD MARKER - END OF
  LOADING '<world>'" of App/ma/game.cpp among them, and flush after each line.
- "[ma] screen: title" or "[ma] screen: main menu" when that screen is first drawn.
- MA_CAPTURE_DIR and MA_CAPTURE_EVERY=<n>: write every nth frame into the folder, close the
  file, and then log "[ma] capture frame=<n> draws=<n> tris=<n> file=<name>".
- MA_PAD_SCRIPT=<file>: read "<seq> <token>" and press the token once for each new seq.
- MA_VIRTUAL_PAD=<file>: attach an SDL virtual gamepad named "Metal Arms virtual pad", log
  "[ma] input: virtual pad attached", set its state from "seq=<n> lx= ly= lt= rt= buttons=" and log
  "[ma] input: virtual pad seq=<n> ..." when SDL delivered that state to the game. The line can
  also hold rx= and ry= for the right stick, and mx=<pixels>, which moves the mouse of player 0
  that many pixels to the right in each frame. The triggers lt and rt go from 0 to 1. A key or a
  button that the game does not know gives the line "[ma] input: virtual pad seq=<n>: '<it>' is
  unknown".
- "[ma] input: gamepad opened: <name>" for each gamepad that it opens through SDL.
- MA_POS_TRACE=1: log "[ma] pos frame=<n> x= y= z= t=" with the world position of Glitch and the
  time in seconds of the performance counter.
- MA_GROUND_TRACE=1: log "[ma] ground frame=<n> dt= state= surf= trac= x= y= z=" for the bot of
  player 0 each frame, with the frame time and the result of its ground probe. Also log "[ma] stick
  release frame=<n>" at the first frame without the move stick, and "[ma] jump press frame=<n>" at
  the frame that takes a jump from the ground. tools/log_patterns.toml reads the slide and the jump
  height from them.
- MA_BOT_TRACE=1: log "[ma] bot frame=<n> t=<game seconds> name= x= y= z=" for each bot in the
  world, on the first frame in each 1/20 s of game time. The bot of a player has the name "player".
- "[ma] direct level load" when a level is loaded without the menus.
- MA_CSV_DUMP=<file>:<table>: when fgamedata_LoadFileToFMem loads <file>, log each field of every
  table named <table> as "[ma] csv dump table=<n> field=<n> type=<n> len=<n> part=<n> data=<hex>",
  then "[ma] csv dump end ...".
- "[ma] checkpoint: the largest save so far used <n> of <size> bytes" when a checkpoint save is the
  largest so far.
- "[ma] cutscene: start '<file>'" when a movie of a level starts, and "[ma] cutscene: end" when
  it ends or the player skips it.
- "[ma] letterbox: start" and "[ma] letterbox: end" around a cutscene that the level plays itself,
  with "[ma] letterbox: skip" between them when the player skips it.
- "[ma] pause screen: open" when the pause screen opens.
- MA_SOUND_PEAKS=1: log "[ma] sound peak src= name= dbfs= t=" once a second for each source that
  makes sound: src=movie, music and speech for the movie and the sound streams, sfx2d and sfx3d for
  the loudest 2D and 3D effect (before the distance gain), and on macOS mix and mix3d for the output
  mix and its 3D part (after the distance gain). t is in seconds of the performance counter.
- MA_SOUND_OUT=<file> (macOS): write the output mix to <file> as raw 32-bit float stereo samples,
  and log "[ma] sound out: <file> f32le stereo rate=<Hz>". With MA_MUTE=1 the file still gets the
  mix.
- "[ma] stream end name= why= played= written= secs= wall= eof=" when a sound stream ends, with the
  bytes that the stream played and wrote, the seconds that its play cursor advanced and the seconds
  since its play started (wall includes paused time).
- MA_LONG_FRAME=<frame>:<ms>: make that one frame longer by <ms> milliseconds and log
  "[ma] long frame <frame>: <ms> ms".
- MA_LEVEL_WIN=<frame>: complete the level at that frame, as the level script does, and log
  "[ma] level win <frame>".
- Ignore a pad file that it cannot parse. MA_MUTE=1: open no sound device.
"""

import argparse
import math
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from collections.abc import Callable
from pathlib import Path
from typing import Protocol

from PIL import Image

# The first entry that a new game loads: LEVEL_SEAL_THE_MINES_1 in App/ma/level.h, world
# resource "WEDMmines01" in Level_aInfo (App/ma/level.cpp).
FIRST_LEVEL_WORLD = "WEDMmines01"

LEVEL_MIN_DRAWS = 100  # draw calls in one frame: a movie or a menu stays far below this
TITLE_MIN_DRAWS = 1
MIN_LIT_FRACTION = 0.50  # share of pixels with luma above 24
MIN_COLOURS = 1000
TITLE_MIN_LIT_FRACTION = 0.10
TITLE_MIN_COLOURS = 200
MOVE_MIN_FEET = 5.0  # Glitch must travel at least this far while the stick is held
STILL_MAX_FEET = 0.5  # and at most this far with no input

LOAD_END_RE = re.compile(r"LOAD MARKER - END OF LOADING '([^']*)'")
SCREEN_RE = re.compile(r"^\[ma\] screen: (title|main menu)\s*$", re.MULTILINE)
CAPTURE_RE = re.compile(
    r"^\[ma\] capture frame=(\d+) draws=(\d+) tris=(\d+) file=(\S+)\s*$", re.MULTILINE
)
# MA_GROUND_TRACE=1: one line for each frame of Glitch, written after the ground probe.
GROUND_RE = re.compile(
    r"^\[ma\] ground frame=(\d+) dt=([\d.]+) state=(ground|air) surf=(-?\d+) trac=([\d.]+) "
    r"x=(-?[\d.]+) y=(-?[\d.]+) z=(-?[\d.]+)\s*$",
    re.MULTILINE,
)
# The order of App/ma/gcoll.h.
SURFACE_NAMES = [
    "NORMAL",
    "SLIPPERY",
    "LOW_HURT",
    "MEDIUM_HURT",
    "INSTANT_KILL",
    "VULNERABLE",
]
SLIDE_WALK_SECONDS = 2.0
SLIDE_STOP_SECONDS = 3.0
FLAT_MAX_RISE = 0.5  # feet of height change during the walk that still counts as flat ground
STOPPED_FEET = 0.05  # Glitch has stopped when he stays this close to his last position
# HandleCollision in App/ma/bot.cpp pulls a bot that was on the ground in the last frame down by
# 10 ft/s times the frame time (__GROUND_STICKY_HACKY). A swept foot contact leaves the bot 0.026 ft
# above the floor (0.025 + 0.001). In a frame shorter than this the pull does not reach the floor,
# the bot is in the air, and the pull stays off until gravity brings him down again.
PROBE_MIN_SECS = 0.0026
POS_RE = re.compile(
    r"^\[ma\] pos frame=(\d+) x=(-?[\d.]+) y=(-?[\d.]+) z=(-?[\d.]+)(?: t=[\d.]+)?\s*$",
    re.MULTILINE,
)
PAD_OPEN_RE = re.compile(r"^\[ma\] input: gamepad opened: (.*)$", re.MULTILINE)
VPAD_NAME = "Metal Arms virtual pad"
# The crash logger of the port writes "[ma] *** CRASH ***", and a failed start writes "FAILED"
# lines. The engine writes "Switching to Directory Mode" when it does not accept the master file,
# and then the game fails later (tools/check_mst.py says why).
CRASH_RE = re.compile(
    r"\*\*\* CRASH \*\*\*|^\[ma\] (crash|fatal)|fang_Startup FAILED|_GameInit: FAILED"
    r"|gameloop_Start returned 0|FANG ASSERT|Switching to Directory Mode",
    re.MULTILINE | re.IGNORECASE,
)
DIRECT_LOAD_RE = re.compile(r"^\[ma\] direct level load", re.MULTILINE)
# A table with string, float and wide string fields, in a file that the game loads before the title
# screen.
CSV_FILE, CSV_TABLE = "msgbox.csv", "losedatawarning"
CSV_END_RE = re.compile(r"^\[ma\] csv dump end ", re.MULTILINE)
CHECKPOINT_RE = re.compile(
    r"^\[ma\] checkpoint: the largest save so far used (\d+) of (\d+) bytes", re.MULTILINE
)
# Share of the used bytes that _CHECKPOINT_STREAM_SIZE (Lib/Fang2/FCheckPoint.cpp) must hold beyond
# them.
CHECKPOINT_MIN_ROOM = 0.25
PAUSE_MARK = "[ma] pause screen: open"
CUTSCENE_RE = re.compile(r"^\[ma\] cutscene: (start|end)", re.MULTILINE)
# Switches from the caller's shell that would press buttons or change the route or the data on their
# own.
SCRUBBED = (
    "MA_PAD_SCRIPT",
    "MA_VIRTUAL_PAD",
    "MA_LEVEL",
    "MA_POS_TRACE",
    "MA_GROUND_TRACE",
    "MA_BOT_TRACE",
    "MA_CAPTURE_DIR",
    "MA_CAPTURE_EVERY",
    "MA_LOG",
    "MA_PORT_MOD_ROOT",
)
PUT_WAIT_SECONDS = 5
ROOT = Path(__file__).resolve().parent.parent

# One ground trace line: frame, dt, in_air, surface, traction, x, y and z.
type GroundLine = tuple[int, float, bool, int, float, float, float, float]


def say(text: str) -> None:
    print(text, flush=True)


def put(path: Path, text: str) -> None:
    """Replaces a file in one step, so that the game never reads a half-written one.

    Windows refuses that while the game has the file open.
    """
    tmp = Path(str(path) + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    end = time.monotonic() + PUT_WAIT_SECONDS
    while True:
        try:
            tmp.replace(path)
            return
        except PermissionError:
            if time.monotonic() > end:
                raise
            time.sleep(0.01)


class RunningGame(Protocol):
    """What the menu walk needs of a game. tools/windows_drive.py has its own Game class."""

    def text(self) -> str: ...
    def alive(self) -> bool: ...
    def why_dead(self) -> str: ...
    def wait[T](
        self,
        want: Callable[[], T],
        timeout: float,
        press: Callable[[], None] | None = None,
        every: float = 2.0,
    ) -> T | None: ...


class Game:
    def __init__(
        self, binary: str, stage: str | Path, env: dict[str, str], video: str = ""
    ) -> None:
        self.stage = Path(stage).resolve()
        allowed = (ROOT / "build" / "check").resolve()
        if self.stage == allowed or not self.stage.is_relative_to(allowed):
            raise SystemExit(
                f"refusing to wipe a stage folder that is not inside {allowed}: {self.stage}"
            )
        if self.stage.exists():
            shutil.rmtree(self.stage)
        (self.stage / "cap").mkdir(parents=True)
        source = (ROOT / binary).resolve()
        shutil.copy2(source, self.stage / source.name)
        (self.stage / "assets").symlink_to((ROOT / "assets").resolve())
        # No [Paths] Level key: the check must take the route of a player.
        width, height = (
            int(n) for n in os.environ.get("MA_CHECK_SIZE", "1280x960").lower().split("x")
        )
        user_data = self.stage / "user-data"
        user_data.mkdir()
        (user_data / "ma_win.ini").write_text(
            f"[Video]\nWidth={width}\nHeight={height}\nColorBits=32\nFullscreen=0\n" + video
        )
        self.log = self.stage / "game.log"
        self.log.write_text("")
        full = {k: v for k, v in os.environ.items() if k not in SCRUBBED}
        full.update(
            MA_MUTE="1",
            MA_LOG=str(self.log),
            MA_CAPTURE_DIR=str(self.stage / "cap"),
            MA_CAPTURE_EVERY="30",
        )
        full.update(env)
        with (self.stage / "stdout.log").open("w", encoding="utf-8") as out:
            self.proc = subprocess.Popen(
                [str(self.stage / source.name), "play"],
                cwd=self.stage,
                env=full,
                stdout=out,
                stderr=subprocess.STDOUT,
            )

    def close(self) -> None:
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()

    def text(self) -> str:
        """The log up to its last complete line: the game can be in the middle of a line."""
        text = self.log.read_text(errors="replace")
        return text[: text.rfind("\n") + 1]

    def alive(self) -> bool:
        return self.proc.poll() is None and not CRASH_RE.search(self.text())

    def why_dead(self) -> str:
        found = CRASH_RE.search(self.text())
        if self.proc.poll() is not None:
            return f"the game exited with status {self.proc.returncode}" + (
                f", and the log holds '{found.group(0)}'" if found else ""
            )
        if found:
            return f"the log holds '{found.group(0)}'"
        return "unknown"

    def captures(self, after: int = 0) -> list[tuple[int, int, int, Path]]:
        """Returns the finished captures whose log line starts at or after the offset.

        Each one is (frame, draws, tris, path).
        """
        out = []
        for m in CAPTURE_RE.finditer(self.text(), after):
            path = self.stage / "cap" / m.group(4)
            if path.exists():
                out.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), path))
        return out

    def positions(self) -> list[tuple[int, float, float, float]]:
        return [
            (int(m.group(1)), float(m.group(2)), float(m.group(3)), float(m.group(4)))
            for m in POS_RE.finditer(self.text())
        ]

    def wait[T](
        self,
        want: Callable[[], T],
        timeout: float,
        press: Callable[[], None] | None = None,
        every: float = 2.0,
    ) -> T | None:
        """Waits until want() returns a true value and returns it.

        press() runs while it does not.
        """
        end = time.monotonic() + timeout
        last_press = 0.0
        while time.monotonic() < end:
            if not self.alive():
                return None
            if got := want():
                return got
            if press and time.monotonic() - last_press >= every:
                press()
                last_press = time.monotonic()
            time.sleep(0.25)
        return None


class ScriptPad:
    """The game's own scripted pad: one token in a file is one button press of a few frames."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.seq = 0
        put(self.path, "0 NONE\n")

    def press(self, token: str) -> None:
        self.seq += 1
        put(self.path, f"{self.seq} {token}\n")


class VirtualPad:
    """State file of the SDL virtual gamepad that the game attaches for MA_VIRTUAL_PAD."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.seq = 0
        put(self.path, "seq=0 lx=0 ly=0 buttons=\n")

    def send(
        self,
        game: RunningGame,
        lx: float = 0.0,
        ly: float = 0.0,
        buttons: str = "",
        lt: float = 0.0,
        rt: float = 0.0,
    ) -> bool:
        """Writes one state and waits until the game logs that it has every part of it."""
        self.seq += 1
        put(self.path, f"seq={self.seq} lx={lx} ly={ly} lt={lt} rt={rt} buttons={buttons}\n")
        want = f"[ma] input: virtual pad seq={self.seq}"
        if not game.wait(lambda: f"{want} " in game.text(), 5):
            return False
        line = next(s for s in game.text().splitlines() if s.startswith(f"{want} "))
        if f"{want}: " in game.text() or f" lt={lt:.3f} rt={rt:.3f} " not in line:
            say(
                f"FAIL: the game did not take the whole state of {self.path}: {line}. "
                "Add the key or the button to fpadvirtual_Read in Lib/Fang2/fpadvirtual.h"
            )
            return False
        return True


def frame_ok(src: Path, png: Path, min_lit: float, min_colours: int) -> bool:
    try:
        img = Image.open(src).convert("RGB")
    except OSError as err:
        say(f"  frame {src} cannot be read: {err}")
        return False
    img.save(png)
    small = img.resize((160, 120))
    raw = small.tobytes()
    px = [tuple(raw[i : i + 3]) for i in range(0, len(raw), 3)]
    lit = sum(1 for r, g, b in px if 0.299 * r + 0.587 * g + 0.114 * b > 24) / len(px)
    colours = len(set(px))
    say(f"  frame {png}: lit {lit:.2f}, {colours} colours")
    return lit >= min_lit and colours >= min_colours


def keep_log(game: Game, evidence: str, name: str) -> None:
    game.close()
    if Path(evidence).exists():
        shutil.copy2(game.log, Path(evidence) / name)


def drop_old(evidence: str, names: list[str]) -> None:
    """Removes the evidence of an earlier run of the mode.

    A failed run then leaves none behind.
    """
    for name in names:
        (Path(evidence) / name).unlink(missing_ok=True)


def to_title(game: RunningGame, pad: ScriptPad) -> re.Match[str] | None:
    """Skips the boot movies with START until the game reports the title screen or the main menu.

    Returns the match of that log line.
    """
    mark = game.wait(
        lambda: SCREEN_RE.search(game.text()), 120, lambda: pad.press("START"), every=3.0
    )
    if not mark:
        say(
            "FAIL: the title screen did not appear "
            f"({game.why_dead() if not game.alive() else 'timeout'})"
        )
        return None
    return mark


def to_level(game: RunningGame, pad: ScriptPad) -> int | None:
    """Walks from the title through the menus into the first campaign level.

    Returns the log offset of the load marker.
    """
    screen = to_title(game, pad)
    if not screen:
        return None
    say("PASS: title screen or main menu reached")
    if early := LOAD_END_RE.search(game.text()):
        say(f"FAIL: a level was loaded before the title screen: {early.group(0)}")
        return None
    menu = screen.end()
    # A new game: START leaves the title, then A accepts the default row of each menu.
    token = iter(["START"] + ["A"] * 1000)
    m = game.wait(
        lambda: LOAD_END_RE.search(game.text(), menu),
        300,
        lambda: pad.press(next(token)),
        every=2.0,
    )
    if not m:
        say(
            "FAIL: no level finished loading "
            f"({game.why_dead() if not game.alive() else 'timeout'})"
        )
        return None
    if DIRECT_LOAD_RE.search(game.text()):
        say("FAIL: the level was loaded directly, not through the menus")
        return None
    if m.group(1).lower() != FIRST_LEVEL_WORLD.lower():
        say(
            f"FAIL: the game loaded '{m.group(1)}', the first campaign level is "
            f"'{FIRST_LEVEL_WORLD}'"
        )
        return None
    say(f"PASS: the game's log names the loaded level: {m.group(0)}")
    return m.end()


def skip_cutscene(game: RunningGame, pad: ScriptPad) -> bool:
    """Skips the intro movie of the level with one START press. The movie runs for minutes.

    START outside a movie opens the pause menu. The last A press of the menu walk can also end the
    movie, so the pad is released first, and START is pressed only when the movie still plays after
    the game took the release.
    """

    def playing() -> bool:
        marks = CUTSCENE_RE.findall(game.text())
        return bool(marks) and marks[-1] == "start"

    game.wait(playing, 5)  # the movie starts some frames after the load marker
    if not playing():
        return True
    pad.press("NONE")
    released = f"[ma] input: pad script seq={pad.seq} token=NONE"
    if not game.wait(lambda: released in game.text(), 10):
        say("FAIL: the game did not take the release of the scripted pad during the intro movie")
        return False
    time.sleep(1)
    if playing():
        pad.press("START")
    if game.wait(lambda: not playing(), 30) is None:
        say(
            "FAIL: the intro movie of the level did not end "
            f"({game.why_dead() if not game.alive() else 'timeout'})"
        )
        return False
    return True


def paused(game: RunningGame) -> bool:
    """Says FAIL and returns True when the pause screen opened.

    A check presses no button in the level.
    """
    if PAUSE_MARK in game.text():
        say("FAIL: the pause screen opened in the level")
        return True
    return False


def title(args: argparse.Namespace) -> int:
    drop_old(args.evidence, ["title.png", "title.log"])
    pad = ScriptPad(Path(args.stage).resolve().parent / "title-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    try:
        mark = to_title(game, pad)
        if not mark:
            return 1
        say(f"PASS: the game's log reports: {mark.group(0)}")
        time.sleep(3)
        shots = game.wait(
            lambda: [c for c in game.captures(mark.end()) if c[1] >= TITLE_MIN_DRAWS][1:], 30
        )
        if not shots:
            say("FAIL: no frame with draw calls was captured on the title screen")
            return 1
        frame, draws, _, path = shots[-1]
        say(f"PASS: frame {frame} has {draws} draw calls")
        if not frame_ok(
            path, Path(args.evidence) / "title.png", TITLE_MIN_LIT_FRACTION, TITLE_MIN_COLOURS
        ):
            say("FAIL: the title frame is dark or flat")
            return 1
        say("PASS: the title frame is lit")
        return 0
    finally:
        keep_log(game, args.evidence, "title.log")


def level(args: argparse.Namespace) -> int:
    drop_old(args.evidence, ["level.png", "level.log"])
    pad = ScriptPad(Path(args.stage).resolve().parent / "level-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    try:
        loaded = to_level(game, pad)
        if loaded is None or not skip_cutscene(game, pad):
            return 1
        # The level fades in from black, and the third capture with the scene in it was still dark
        # in one run. The check waits for seven such captures and judges the newest one.
        shots = game.wait(
            lambda: [c for c in game.captures(loaded) if c[1] >= LEVEL_MIN_DRAWS][6:], 60
        )
        if not shots:
            seen = [c[1] for c in game.captures(loaded)]
            say(
                f"FAIL: no frame with at least {LEVEL_MIN_DRAWS} draw calls after the load (draw "
                f"counts seen: {seen[-8:]})"
            )
            return 1
        if paused(game):
            return 1
        frame, draws, tris, path = shots[-1]
        say(f"PASS: frame {frame} of the level has {draws} draw calls and {tris} triangles")
        if not frame_ok(path, Path(args.evidence) / "level.png", MIN_LIT_FRACTION, MIN_COLOURS):
            say("FAIL: the level frame is dark or flat")
            return 1
        say("PASS: the level frame is lit")
        saves = CHECKPOINT_RE.findall(game.text())
        if not saves:
            say("FAIL: the game logged no checkpoint save in the level")
            return 1
        used, size = (int(n) for n in saves[-1])
        room = size / used - 1
        if room < CHECKPOINT_MIN_ROOM:
            say(
                f"FAIL: the largest checkpoint save used {used} of {size} bytes, {room:.0%} room "
                f"(at least {CHECKPOINT_MIN_ROOM:.0%})"
            )
            return 1
        say(f"PASS: the largest checkpoint save used {used} of {size} bytes, {room:.0%} room")
        return 0
    finally:
        keep_log(game, args.evidence, "level.log")


def csv(args: argparse.Namespace) -> int:
    drop_old(args.evidence, ["csv.log"])
    game = Game(args.bin, args.stage, {"MA_CSV_DUMP": f"{CSV_FILE}:{CSV_TABLE}"})
    try:
        if not game.wait(lambda: CSV_END_RE.search(game.text()), 120):
            say(
                f"FAIL: the game logged no dump of {CSV_FILE} "
                f"({game.why_dead() if not game.alive() else 'timeout'})"
            )
            return 1
        return subprocess.run(
            [
                sys.executable,
                str(ROOT / "tools" / "check_csv.py"),
                str(ROOT / "assets" / "mettlearms_xb.mst"),
                CSV_FILE,
                CSV_TABLE,
                str(game.log),
            ],
            check=False,
        ).returncode
    finally:
        keep_log(game, args.evidence, "csv.log")


def travel(game: Game, seconds: float) -> float | None:
    """Distance in feet between the position of Glitch now and after the given time."""
    before = game.positions()
    if not before:
        return None
    time.sleep(seconds)
    after = game.positions()
    if len(after) <= len(before):
        return None
    return math.dist(before[-1][1:], after[-1][1:])


def pad_opened(game: Game) -> list[str]:
    return [o.strip() for o in PAD_OPEN_RE.findall(game.text())]


def pad_run(args: argparse.Namespace, name: str, hold_stick: bool) -> tuple[float, float] | None:
    """One game run.

    Returns (feet moved with no input, feet moved in the measured 3 s), or None on a failure.
    """
    stage = Path(args.stage).resolve()
    script = ScriptPad(stage.parent / f"{name}-pad.txt")
    vpad = VirtualPad(stage.parent / f"{name}-virtual-pad.txt")
    game = Game(
        args.bin,
        stage.parent / name,
        {"MA_PAD_SCRIPT": str(script.path), "MA_VIRTUAL_PAD": str(vpad.path), "MA_POS_TRACE": "1"},
    )
    try:
        if not game.wait(lambda: "[ma] input: virtual pad attached" in game.text(), 30):
            say("FAIL: SDL attached no virtual gamepad")
            return None
        # SDL reports the new device first, and the game opens it some frames later.
        if not game.wait(lambda: VPAD_NAME in pad_opened(game), 10):
            say(
                "FAIL: the game did not open the virtual gamepad through SDL (opened: "
                f"{pad_opened(game)})"
            )
            return None
        if to_level(game, script) is None or not skip_cutscene(game, script):
            return None
        script.press("NONE")
        # Glitch must stand still before the measurement: the start of the level can still move him.
        # Nothing is pressed here, because a button in the level can pause the game.
        if not game.wait(lambda: (d := travel(game, 2.0)) is not None and d <= STILL_MAX_FEET, 120):
            say("FAIL: the position of Glitch did not settle (or the game logged no position)")
            return None
        still = travel(game, 3.0)
        if still is None:
            say("FAIL: the game logged no position of Glitch")
            return None
        if hold_stick and not vpad.send(game, lx=0.0, ly=-1.0):
            say("FAIL: the game logged no stick state from the virtual gamepad")
            return None
        dist = travel(game, 3.0)
        if hold_stick:
            vpad.send(game)
        if dist is None:
            say("FAIL: the game logged no position of Glitch")
            return None
        if paused(game):
            return None
        # The game opens no real controller in a run with MA_VIRTUAL_PAD. This test fails the check
        # when that rule breaks.
        if others := [o for o in pad_opened(game) if o != VPAD_NAME]:
            say(
                f"FAIL: the game opened another controller ({others[0]}), so the stick state can "
                "come from it"
            )
            return None
        say(
            f"  {name}: Glitch moved {still:.2f} feet in 3 s with no input, then {dist:.2f} feet "
            f"in 3 s ({'stick held forward' if hold_stick else 'no input'})"
        )
        return still, dist
    finally:
        keep_log(game, args.evidence, f"pad-{name}.log")


def pad_check(args: argparse.Namespace) -> int:
    drop_old(args.evidence, ["pad-still.log", "pad-stick.log"])
    quiet = pad_run(args, "still", hold_stick=False)
    if quiet is None:
        return 1
    if max(quiet) > STILL_MAX_FEET:
        say(f"FAIL: Glitch moved {max(quiet):.2f} feet in a run with no input")
        return 1
    say(f"PASS: in a run with no input Glitch stays in place ({max(quiet):.2f} feet)")
    run = pad_run(args, "stick", hold_stick=True)
    if run is None:
        return 1
    still, moved = run
    if still > STILL_MAX_FEET:
        say(f"FAIL: Glitch moved {still:.2f} feet before the stick was held")
        return 1
    if moved < MOVE_MIN_FEET:
        say(
            f"FAIL: the stick moved Glitch only {moved:.2f} feet, expected at least {MOVE_MIN_FEET}"
        )
        return 1
    say(f"PASS: the stick of the SDL virtual gamepad moved Glitch {moved:.2f} feet")
    return 0


def ground_lines(text: str, start: int, end: int) -> list[GroundLine]:
    """Returns the ground trace lines between two log offsets."""
    return [
        (
            int(m.group(1)),
            float(m.group(2)),
            m.group(3) == "air",
            int(m.group(4)),
            float(m.group(5)),
            float(m.group(6)),
            float(m.group(7)),
            float(m.group(8)),
        )
        for m in GROUND_RE.finditer(text, start, end)
    ]


def slide_run(args: argparse.Namespace, name: str, cap: int, report: list[str]) -> bool:
    """One game run with the frame rate cap given.

    Walks Glitch forward, releases the stick and measures the frame rate, the air frames and the
    stop distance. Returns True when it could measure.
    """
    stage = Path(args.stage).resolve().parent / f"slide-{name}"
    script = ScriptPad(stage.parent / f"slide-{name}-pad.txt")
    vpad = VirtualPad(stage.parent / f"slide-{name}-virtual-pad.txt")
    game = Game(
        args.bin,
        stage,
        {
            "MA_PAD_SCRIPT": str(script.path),
            "MA_VIRTUAL_PAD": str(vpad.path),
            "MA_POS_TRACE": "1",
            "MA_GROUND_TRACE": "1",
        },
        video=f"FrameRateCap={cap}\n",
    )
    report.append(f"--- FrameRateCap={cap} ---")
    say(report[-1])

    def tell(text: str) -> None:
        say(text)
        report.append(text)

    def acked() -> int:
        """Log offset of the line in which the game took the last state of the virtual pad."""
        return game.text().find(f"[ma] input: virtual pad seq={vpad.seq} ")

    try:
        if not game.wait(lambda: "[ma] input: virtual pad attached" in game.text(), 30):
            tell("FAIL: SDL attached no virtual gamepad")
            return False
        if not game.wait(lambda: VPAD_NAME in pad_opened(game), 10):
            tell(
                "FAIL: the game did not open the virtual gamepad through SDL (opened: "
                f"{pad_opened(game)})"
            )
            return False
        if to_level(game, script) is None or not skip_cutscene(game, script):
            return False
        script.press("NONE")
        if not game.wait(lambda: (d := travel(game, 2.0)) is not None and d <= STILL_MAX_FEET, 120):
            tell("FAIL: the position of Glitch did not settle (or the game logged no position)")
            return False
        if not vpad.send(game, lx=0.0, ly=-1.0):
            tell("FAIL: the game logged no stick state from the virtual gamepad")
            return False
        walk_start = acked()
        time.sleep(SLIDE_WALK_SECONDS)
        if not vpad.send(game):
            tell("FAIL: the game logged no release of the stick")
            return False
        stop_start = acked()
        time.sleep(SLIDE_STOP_SECONDS)
        text = game.text()
        if paused(game):
            report.append("FAIL: the pause screen opened in the level")
            return False
        walk = ground_lines(text, walk_start, stop_start)
        stop = ground_lines(text, stop_start, len(text))
        if len(walk) < 10 or len(stop) < 10:
            tell(
                "FAIL: the game logged too few ground trace lines (MA_GROUND_TRACE is missing "
                "from this build, or the player does not control Glitch)"
            )
            return False

        frames = walk + stop
        secs = sum(f[1] for f in frames)
        dts = sorted(f[1] for f in frames if f[1] > 0)
        if len(dts) < len(frames) // 2:
            tell(
                "FAIL: most frames have a game time of 0, so the game was frozen and nothing can "
                "be measured"
            )
            return False
        median = dts[len(dts) // 2]
        tell(
            f"  frame rate: {len(frames) / secs:.1f} fps over {secs:.2f} s of game time, median "
            f"frame {median * 1000:.2f} ms ({1 / median:.0f} fps), shortest {dts[0] * 1000:.2f} ms"
        )

        walked = math.dist(walk[0][5:8:2], walk[-1][5:8:2])
        rise = max(f[6] for f in walk) - min(f[6] for f in walk)
        flat = rise <= FLAT_MAX_RISE
        if walked < MOVE_MIN_FEET:
            tell(f"FAIL: the stick moved Glitch only {walked:.2f} feet")
            return False
        walk_air = sum(f[2] for f in walk)
        stop_air = sum(f[2] for f in stop)
        tell(
            f"  walk: {walked:.2f} feet in {sum(f[1] for f in walk):.2f} s of game time, height "
            f"change {rise:.2f} feet ({'flat' if flat else 'not flat'}), {walk_air} of "
            f"{len(walk)} frames in the air"
        )

        end = stop[-1]
        stopped_at = next(
            (
                i
                for i in range(len(stop))
                if all(math.dist(f[5:8:2], end[5:8:2]) <= STOPPED_FEET for f in stop[i:])
            ),
            None,
        )
        slid = math.dist(stop[0][5:8:2], end[5:8:2])
        if stopped_at is None or stopped_at == len(stop) - 1:
            tell(
                f"  stop: Glitch was still moving {SLIDE_STOP_SECONDS:.0f} s after the release, "
                f"{slid:.2f} feet so far, {stop_air} of {len(stop)} frames in the air"
            )
        else:
            took = sum(f[1] for f in stop[:stopped_at])
            tell(
                f"  stop: {slid:.2f} feet in {took:.2f} s after the release, {stop_air} of "
                f"{len(stop)} frames in the air"
            )

        short = [f for f in frames if f[1] < PROBE_MIN_SECS]
        tell(
            f"  short frames (below {PROBE_MIN_SECS * 1000:.1f} ms): {len(short)}, of which "
            f"{sum(f[2] for f in short)} in the air; frames of {PROBE_MIN_SECS * 1000:.1f} ms or "
            f"more: {len(frames) - len(short)}, of which "
            f"{sum(f[2] for f in frames if f[1] >= PROBE_MIN_SECS)} in the air"
        )
        stand = stop[stopped_at:] if stopped_at is not None and stopped_at < len(stop) - 1 else []
        stand_rise = (max(f[6] for f in stand) - min(f[6] for f in stand)) if stand else 0.0
        if stand:
            tell(
                f"  standing still after the stop: {sum(f[2] for f in stand)} of {len(stand)} "
                f"frames in the air, height change {stand_rise:.2f} feet"
            )
        # The stop on a slope is not flat ground, but the time Glitch stands still after it can be.
        stop_rise = max(f[6] for f in stop) - min(f[6] for f in stop)
        flat_parts = [walk] if flat else []
        if stop_rise <= FLAT_MAX_RISE:
            flat_parts.append(stop)
        elif stand and stand_rise <= FLAT_MAX_RISE:
            flat_parts.append(stand)
        runs = short_runs = 0
        for part in flat_parts:
            for i, f in enumerate(part):
                if f[2] and (i == 0 or not part[i - 1][2]):
                    runs += 1
                    short_runs += f[1] < PROBE_MIN_SECS
        tell(
            f"  flat ground: {runs} times Glitch left the ground, {short_runs} of them in a frame "
            f"shorter than {PROBE_MIN_SECS * 1000:.1f} ms"
        )

        kinds: dict[str, int] = {}
        for f in frames:
            if not f[2]:
                kind = SURFACE_NAMES[f[3]] if 0 <= f[3] < len(SURFACE_NAMES) else str(f[3])
                kinds[kind] = kinds.get(kind, 0) + 1
        low_traction = sum(1 for f in frames if not f[2] and f[4] < 1.0)
        tell(
            "  surface on ground frames: "
            f"{', '.join(f'{k} {v}' for k, v in sorted(kinds.items()))}; traction below 1 on "
            f"{low_traction} ground frames"
        )

        slippery = kinds.get("SLIPPERY", 0)
        if short_runs:
            tell(
                "  result: the numbers support the frame-rate guess: on flat ground Glitch left "
                f"the ground {short_runs} times in a frame that was too short for the ground pull"
            )
        if runs > short_runs:
            tell(
                f"  result: on flat ground Glitch left the ground {runs - short_runs} times in a "
                "frame of normal length, which the frame-rate guess does not explain"
            )
        if slippery:
            tell(
                "  result: the numbers support the collision-data guess: the floor reads "
                f"SLIPPERY on {slippery} frames"
            )
        if not flat_parts and not slippery:
            tell(
                "  result: no part of the run was on flat ground, so the frame-rate guess cannot "
                "be judged"
            )
        elif not runs and not slippery:
            tell(
                "  result: the numbers support neither guess: Glitch stayed on the ground and the "
                "floor is not SLIPPERY"
            )
        tell(f"PASS: slide measured with FrameRateCap={cap}")
        return True
    finally:
        keep_log(game, args.evidence, f"slide-{name}.log")


def slide(args: argparse.Namespace) -> int:
    """Measures the slide twice: with the default frame rate cap of 60, and with no cap."""
    drop_old(
        args.evidence,
        ["slide.txt", "slide.log", "slide-60.log", "slide-uncapped.log"]
        + [f"slide-{kind}.log" for kind in SURFACE_NAMES],
    )
    report: list[str] = []
    try:
        for name, cap in (("60", 60), ("uncapped", 0)):
            if not slide_run(args, name, cap, report):
                return 1
        return 0
    finally:
        (Path(args.evidence) / "slide.txt").write_text("\n".join(report) + "\n")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["title", "level", "pad", "slide", "csv"])
    ap.add_argument("--bin", required=True)
    ap.add_argument("--stage", required=True)
    ap.add_argument("--evidence", required=True)
    args = ap.parse_args()
    Path(args.evidence).mkdir(parents=True, exist_ok=True)
    Path(args.stage).parent.mkdir(parents=True, exist_ok=True)
    sys.exit(
        {"title": title, "level": level, "pad": pad_check, "slide": slide, "csv": csv}[args.mode](
            args
        )
    )


if __name__ == "__main__":
    main()
