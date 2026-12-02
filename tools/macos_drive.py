#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""Drives the native macOS build of Metal Arms for tools/check_macos.sh.

title  Starts the game in the `play` launch mode and waits for the title screen or the main menu.
level  Walks from there through the menus into the first campaign level with scripted pad input
       (MA_PAD_SCRIPT) and checks the game's log, the draw count and the captured frame.
pad    Reaches the level the same way, then holds the left stick of an SDL virtual gamepad
       (MA_VIRTUAL_PAD) and reads the world position of Glitch from the game's log. A second
       run with no stick input must leave the position unchanged.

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
  "[ma] input: virtual pad attached", set its state from "seq=<n> lx= ly= buttons=" and log
  "[ma] input: virtual pad seq=<n> ..." when SDL delivered that state to the game.
- "[ma] input: gamepad opened: <name>" for each gamepad that it opens through SDL.
- MA_POS_TRACE=1: log "[ma] pos frame=<n> x= y= z=" with the world position of Glitch.
- "[ma] direct level load" when a level is loaded without the menus.
- "[ma] cutscene: start '<file>'" when a movie of a level starts, and "[ma] cutscene: end" when
  it ends or the player skips it.
- "[ma] pause screen: open" when the pause screen opens.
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
from pathlib import Path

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
SCREEN_RE = re.compile(r"^\[ma\] screen: (title|main menu)\s*$", re.M)
CAPTURE_RE = re.compile(r"^\[ma\] capture frame=(\d+) draws=(\d+) tris=(\d+) file=(\S+)\s*$", re.M)
POS_RE = re.compile(r"^\[ma\] pos frame=(\d+) x=(-?[\d.]+) y=(-?[\d.]+) z=(-?[\d.]+)\s*$", re.M)
PAD_OPEN_RE = re.compile(r"^\[ma\] input: gamepad opened: (.*)$", re.M)
VPAD_NAME = "Metal Arms virtual pad"
# The crash logger of the port writes "[ma] *** CRASH ***", and a failed start writes "FAILED" lines.
CRASH_RE = re.compile(r"\*\*\* CRASH \*\*\*|^\[ma\] (crash|fatal)|fang_Startup FAILED|_GameInit: FAILED"
                      r"|gameloop_Start returned 0|FANG ASSERT", re.M | re.I)
DIRECT_LOAD_RE = re.compile(r"^\[ma\] direct level load", re.M)
PAUSE_MARK = "[ma] pause screen: open"
CUTSCENE_RE = re.compile(r"^\[ma\] cutscene: (start|end)", re.M)
# Switches from the caller's shell that would press buttons or change the route or the data on their own.
SCRUBBED = ("MA_PAD_SCRIPT", "MA_VIRTUAL_PAD", "MA_LEVEL", "MA_POS_TRACE", "MA_CAPTURE_DIR", "MA_CAPTURE_EVERY", "MA_LOG",
            "MA_PORT_MOD_ROOT")
ROOT = Path(__file__).resolve().parent.parent


def say(text):
    print(text, flush=True)


def put(path, text):
    """Replaces a file in one step, so that the game never reads a half-written one."""
    tmp = Path(str(path) + ".tmp")
    tmp.write_text(text)
    os.replace(tmp, path)


class Game:
    def __init__(self, binary, stage, env):
        self.stage = Path(stage).resolve()
        allowed = (ROOT / "build" / "check").resolve()
        if self.stage == allowed or not self.stage.is_relative_to(allowed):
            raise SystemExit(f"refusing to wipe a stage folder that is not inside {allowed}: {self.stage}")
        if self.stage.exists():
            shutil.rmtree(self.stage)
        (self.stage / "cap").mkdir(parents=True)
        binary = (ROOT / binary).resolve()
        shutil.copy2(binary, self.stage / binary.name)
        os.symlink((ROOT / "assets").resolve(), self.stage / "assets")
        # No [Paths] Level key: the check must take the route of a player.
        (self.stage / "ma_win.ini").write_text("[Video]\nWidth=1280\nHeight=960\nColorBits=32\nFullscreen=0\n")
        self.log = self.stage / "game.log"
        self.log.write_text("")
        full = {k: v for k, v in os.environ.items() if k not in SCRUBBED}
        full.update(MA_MUTE="1", MA_LOG=str(self.log), MA_CAPTURE_DIR=str(self.stage / "cap"), MA_CAPTURE_EVERY="30")
        full.update(env)
        self.out = open(self.stage / "stdout.log", "w")
        self.proc = subprocess.Popen([str(self.stage / binary.name), "play"], cwd=self.stage, env=full,
                                     stdout=self.out, stderr=subprocess.STDOUT)

    def close(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGTERM)
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.out.close()

    def text(self):
        """The log up to its last complete line: the game can be in the middle of a line."""
        text = self.log.read_text(errors="replace")
        return text[:text.rfind("\n") + 1]

    def alive(self):
        return self.proc.poll() is None and not CRASH_RE.search(self.text())

    def why_dead(self):
        if self.proc.poll() is not None:
            return f"the game exited with status {self.proc.returncode}"
        if m := CRASH_RE.search(self.text()):
            return f"the log holds '{m.group(0)}'"
        return "unknown"

    def captures(self, after=0):
        """(frame, draws, tris, path) of each finished capture whose log line starts at or after the offset."""
        out = []
        for m in CAPTURE_RE.finditer(self.text(), after):
            path = self.stage / "cap" / m.group(4)
            if path.exists():
                out.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), path))
        return out

    def positions(self):
        return [(int(m.group(1)), float(m.group(2)), float(m.group(3)), float(m.group(4)))
                for m in POS_RE.finditer(self.text())]

    def wait(self, want, timeout, press=None, every=2.0):
        """Waits until want() returns a true value and returns it. press() runs while it does not."""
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

    def __init__(self, path):
        self.path = Path(path)
        self.seq = 0
        put(self.path, "0 NONE\n")

    def press(self, token):
        self.seq += 1
        put(self.path, f"{self.seq} {token}\n")


class VirtualPad:
    """State file of the SDL virtual gamepad that the game attaches for MA_VIRTUAL_PAD."""

    def __init__(self, path):
        self.path = Path(path)
        self.seq = 0
        put(self.path, "seq=0 lx=0 ly=0 buttons=\n")

    def send(self, game, lx=0.0, ly=0.0, buttons=""):
        """Writes one state and waits until the game logs that SDL delivered it."""
        self.seq += 1
        put(self.path, f"seq={self.seq} lx={lx} ly={ly} buttons={buttons}\n")
        want = f"[ma] input: virtual pad seq={self.seq} "
        return game.wait(lambda: want in game.text(), 5) is not None


def frame_ok(src, png, min_lit, min_colours):
    try:
        img = Image.open(src).convert("RGB")
    except OSError as err:
        say(f"  frame {src} cannot be read: {err}")
        return False
    img.save(png)
    small = img.resize((160, 120))
    raw = small.tobytes()
    px = [tuple(raw[i:i + 3]) for i in range(0, len(raw), 3)]
    lit = sum(1 for r, g, b in px if 0.299 * r + 0.587 * g + 0.114 * b > 24) / len(px)
    colours = len(set(px))
    say(f"  frame {png}: lit {lit:.2f}, {colours} colours")
    return lit >= min_lit and colours >= min_colours


def keep_log(game, evidence, name):
    game.close()
    if Path(evidence).exists():
        shutil.copy2(game.log, Path(evidence) / name)


def drop_old(evidence, names):
    """Removes the evidence of an earlier run of the mode, so that a failed run leaves none behind."""
    for name in names:
        (Path(evidence) / name).unlink(missing_ok=True)


def to_title(game, pad):
    """Skips the boot movies with START until the game reports the title screen or the main menu."""
    if not game.wait(lambda: SCREEN_RE.search(game.text()), 120, lambda: pad.press("START"), every=3.0):
        say(f"FAIL: the title screen did not appear ({game.why_dead() if not game.alive() else 'timeout'})")
        return False
    return True


def to_level(game, pad):
    """Walks from the title through the menus into the first campaign level. Returns the log offset of the load marker."""
    if not to_title(game, pad):
        return None
    say("PASS: title screen or main menu reached")
    if early := LOAD_END_RE.search(game.text()):
        say(f"FAIL: a level was loaded before the title screen: {early.group(0)}")
        return None
    menu = SCREEN_RE.search(game.text()).end()
    # A new game: START leaves the title, then A accepts the default row of each menu.
    token = iter(["START"] + ["A"] * 1000)
    m = game.wait(lambda: LOAD_END_RE.search(game.text(), menu), 300, lambda: pad.press(next(token)), every=2.0)
    if not m:
        say(f"FAIL: no level finished loading ({game.why_dead() if not game.alive() else 'timeout'})")
        return None
    if DIRECT_LOAD_RE.search(game.text()):
        say("FAIL: the level was loaded directly, not through the menus")
        return None
    if m.group(1).lower() != FIRST_LEVEL_WORLD.lower():
        say(f"FAIL: the game loaded '{m.group(1)}', the first campaign level is '{FIRST_LEVEL_WORLD}'")
        return None
    say(f"PASS: the game's log names the loaded level: {m.group(0)}")
    return m.end()


def skip_cutscene(game, pad):
    """Skips the intro movie of the level with one START press. The movie runs for minutes.

    START outside a movie opens the pause menu. The last A press of the menu walk can also end the
    movie, so the pad is released first, and START is pressed only when the movie still plays after
    the game took the release.
    """
    def playing():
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
        say(f"FAIL: the intro movie of the level did not end ({game.why_dead() if not game.alive() else 'timeout'})")
        return False
    return True


def paused(game):
    """Says FAIL and returns True when the pause screen opened: a check presses no button in the level."""
    if PAUSE_MARK in game.text():
        say("FAIL: the pause screen opened in the level")
        return True
    return False


def title(args):
    drop_old(args.evidence, ["title.png", "title.log"])
    pad = ScriptPad(Path(args.stage).resolve().parent / "title-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    try:
        if not to_title(game, pad):
            return 1
        mark = SCREEN_RE.search(game.text())
        say(f"PASS: the game's log reports: {mark.group(0)}")
        time.sleep(3)
        shots = game.wait(lambda: [c for c in game.captures(mark.end()) if c[1] >= TITLE_MIN_DRAWS][1:], 30)
        if not shots:
            say("FAIL: no frame with draw calls was captured on the title screen")
            return 1
        frame, draws, tris, path = shots[-1]
        say(f"PASS: frame {frame} has {draws} draw calls")
        if not frame_ok(path, Path(args.evidence) / "title.png", TITLE_MIN_LIT_FRACTION, TITLE_MIN_COLOURS):
            say("FAIL: the title frame is dark or flat")
            return 1
        say("PASS: the title frame is lit")
        return 0
    finally:
        keep_log(game, args.evidence, "title.log")


def level(args):
    drop_old(args.evidence, ["level.png", "level.log"])
    pad = ScriptPad(Path(args.stage).resolve().parent / "level-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    try:
        loaded = to_level(game, pad)
        if loaded is None or not skip_cutscene(game, pad):
            return 1
        # The level fades in from black, and the third capture with the scene in it was still dark
        # in one run. The check waits for seven such captures and judges the newest one.
        shots = game.wait(lambda: [c for c in game.captures(loaded) if c[1] >= LEVEL_MIN_DRAWS][6:], 60)
        if not shots:
            seen = [c[1] for c in game.captures(loaded)]
            say(f"FAIL: no frame with at least {LEVEL_MIN_DRAWS} draw calls after the load (draw counts seen: {seen[-8:]})")
            return 1
        if paused(game):
            return 1
        frame, draws, tris, path = shots[-1]
        say(f"PASS: frame {frame} of the level has {draws} draw calls and {tris} triangles")
        if not frame_ok(path, Path(args.evidence) / "level.png", MIN_LIT_FRACTION, MIN_COLOURS):
            say("FAIL: the level frame is dark or flat")
            return 1
        say("PASS: the level frame is lit")
        return 0
    finally:
        keep_log(game, args.evidence, "level.log")


def travel(game, seconds):
    """Distance in feet between the position of Glitch now and after the given time."""
    before = game.positions()
    if not before:
        return None
    time.sleep(seconds)
    after = game.positions()
    if len(after) <= len(before):
        return None
    return math.dist(before[-1][1:], after[-1][1:])


def pad_opened(game):
    return [o.strip() for o in PAD_OPEN_RE.findall(game.text())]


def pad_run(args, name, hold_stick):
    """One game run. Returns (feet moved with no input, feet moved in the measured 3 s), or None on a failure."""
    stage = Path(args.stage).resolve()
    script = ScriptPad(stage.parent / f"{name}-pad.txt")
    vpad = VirtualPad(stage.parent / f"{name}-virtual-pad.txt")
    game = Game(args.bin, stage.parent / name, {"MA_PAD_SCRIPT": str(script.path), "MA_VIRTUAL_PAD": str(vpad.path),
                                                "MA_POS_TRACE": "1"})
    try:
        if not game.wait(lambda: "[ma] input: virtual pad attached" in game.text(), 30):
            say("FAIL: SDL attached no virtual gamepad")
            return None
        # SDL reports the new device first, and the game opens it some frames later.
        if not game.wait(lambda: VPAD_NAME in pad_opened(game), 10):
            say(f"FAIL: the game did not open the virtual gamepad through SDL (opened: {pad_opened(game)})")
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
            say(f"FAIL: the game opened another controller ({others[0]}), so the stick state can come from it")
            return None
        say(f"  {name}: Glitch moved {still:.2f} feet in 3 s with no input, then {dist:.2f} feet in 3 s "
            f"({'stick held forward' if hold_stick else 'no input'})")
        return still, dist
    finally:
        keep_log(game, args.evidence, f"pad-{name}.log")


def pad(args):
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
        say(f"FAIL: the stick moved Glitch only {moved:.2f} feet, expected at least {MOVE_MIN_FEET}")
        return 1
    say(f"PASS: the stick of the SDL virtual gamepad moved Glitch {moved:.2f} feet")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["title", "level", "pad"])
    ap.add_argument("--bin", required=True)
    ap.add_argument("--stage", required=True)
    ap.add_argument("--evidence", required=True)
    args = ap.parse_args()
    Path(args.evidence).mkdir(parents=True, exist_ok=True)
    Path(args.stage).parent.mkdir(parents=True, exist_ok=True)
    sys.exit({"title": title, "level": level, "pad": pad}[args.mode](args))


if __name__ == "__main__":
    main()
