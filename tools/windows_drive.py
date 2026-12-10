#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = ["pillow"]
# ///
"""Drives the Windows build of Metal Arms for tools/check_windows_title.sh.

title  Starts ma_win.exe in the `play` launch mode, waits for the title screen or the main menu,
       and compares one captured frame with tools/reference/title-windows.png.
ratio  Prints differing_ratio for two frames, with the crop box and threshold of this driver.
       Use it to measure CROP_BOX, DIFF_THRESHOLD and MAX_DIFFERING_RATIO.
"""

import argparse
import ctypes
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

from PIL import Image

CROP_BOX = "290,65,1000,155"
DIFF_THRESHOLD = 64
MAX_DIFFERING_RATIO = 0.15
TITLE_MIN_DRAWS = 1
WAIT_TITLE_SECONDS = 120
PRESS_EVERY_SECONDS = 3.0
SETTLE_SECONDS = 8
CAPTURE_WAIT_SECONDS = 30

LOG_FILE = "title-windows.log"
FRAME_FILE = "title-windows.png"
HEAT_FILE = "title-windows-diff.png"

SCREEN_RE = re.compile(r"^\[ma\] screen: (title|main menu)\s*$", re.MULTILINE)
CAPTURE_RE = re.compile(
    r"^\[ma\] capture frame=(\d+) draws=(\d+) tris=(\d+) file=(\S+)\s*$", re.MULTILINE
)
CRASH_RE = re.compile(
    r"\*\*\* CRASH \*\*\*|^\[ma\] (crash|fatal)|fang_Startup FAILED|_GameInit: FAILED"
    r"|gameloop_Start returned 0|FANG ASSERT|Switching to Directory Mode",
    re.MULTILINE | re.IGNORECASE,
)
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
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
ROOT = Path(__file__).resolve().parent.parent
REFERENCE = ROOT / "tools" / "reference" / "title-windows.png"


def say(text):
    print(text, flush=True)


def put(path, text):
    tmp = Path(str(path) + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    tmp.replace(path)


def process_path(pid):
    """Returns the full path of the exe of a process, or None when it cannot be read."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel32.QueryFullProcessImageNameW.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_wchar_p,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid)
    if not handle:
        return None
    try:
        size = ctypes.c_uint32(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        if not kernel32.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size)):
            return None
        return buffer.value
    finally:
        kernel32.CloseHandle(handle)


class ProbeError(RuntimeError):
    pass


TASKLIST_ROW_RE = re.compile(r'^"[^"]+","(\d+)"')


def exe_pids(exe):
    """Returns the PIDs of the processes that run exactly this exe file, whatever their session.

    Raises ProbeError when tasklist fails or prints something that is not a process list.
    """
    run = subprocess.run(
        ["tasklist", "/FO", "CSV", "/NH", "/FI", f"IMAGENAME eq {exe.name}"],
        capture_output=True,
        text=True,
        check=False,
    )
    lines = [line.strip() for line in run.stdout.splitlines() if line.strip()]
    if run.returncode != 0 or not lines:
        raise ProbeError(f"tasklist failed (exit {run.returncode}): {run.stdout} {run.stderr}")
    want = os.path.normcase(Path(exe).resolve())
    found = set()
    for line in lines:
        row = TASKLIST_ROW_RE.match(line)
        if not row and not line.startswith("INFO: No tasks are running"):
            raise ProbeError(f"tasklist printed an unreadable line: {line}")
        if row:
            path = process_path(int(row.group(1)))
            if path and os.path.normcase(Path(path).resolve()) == want:
                found.add(int(row.group(1)))
    return found


class DesktopTask:
    """Runs the game in the desktop session through a scheduled task, so it also works from ssh.

    The game cannot create a Direct3D device in session 0, where ssh runs. The game process is
    the one whose exe path is the copy in the stage folder, which only this run uses.
    """

    def __init__(self, binary, stage, env):
        self.exe = binary
        self.name = f"ma-title-check-{os.getpid()}"
        self.returncode = None
        self.checked = 0.0
        self.running = True
        self.pids = set()
        lines = ["@echo off", f'cd /d "{stage}"']
        lines += [f'set "{k}={v}"' for k, v in env.items()]
        lines.append(f'"{binary}" play >nul 2>&1')
        script = stage / "start-game.cmd"
        script.write_text("\r\n".join(lines) + "\r\n")
        schtasks = ["schtasks.exe", "/TN", self.name]
        created = subprocess.run(
            [
                *schtasks,
                "/Create",
                "/TR",
                f'"{script}"',
                "/IT",
                "/SC",
                "ONCE",
                "/ST",
                "23:59",
                "/F",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if created.returncode != 0:
            raise SystemExit(f"FAIL: schtasks /Create failed: {created.stdout} {created.stderr}")
        subprocess.run([*schtasks, "/Run"], capture_output=True, check=False)
        end = time.monotonic() + 30
        try:
            while time.monotonic() < end and not self.pids:
                self.pids = exe_pids(self.exe)
                if not self.pids:
                    time.sleep(0.25)
        except ProbeError as err:
            self.stop_quietly()
            raise SystemExit(f"FAIL: {err}") from err
        if len(self.pids) != 1:
            found = sorted(self.pids)
            self.stop_quietly()
            raise SystemExit(f"FAIL: cannot identify one game process, PIDs {found} run {self.exe}")
        (self.pid,) = self.pids

    def poll(self):
        if self.running and time.monotonic() - self.checked >= 1.5:
            self.checked = time.monotonic()
            if self.pid not in exe_pids(self.exe):
                self.running = False
                self.returncode = "unknown (the game ended)"
        return None if self.running else self.returncode

    def running_now(self):
        return self.pid in exe_pids(self.exe)

    def stop_quietly(self):
        try:
            left = self.stop()
        except ProbeError:
            left = {"unknown"}
        if left:
            say(f"FAIL: the game process still runs after the stop, PID {sorted(left, key=str)}")

    def stop(self):
        """Stops the game and deletes the task. Returns the PIDs of the game that still run."""
        try:
            for pid in self.pids:
                subprocess.run(
                    ["taskkill", "/F", "/T", "/PID", str(pid)], capture_output=True, check=False
                )
            end = time.monotonic() + 15
            left = exe_pids(self.exe)
            while left and time.monotonic() < end:
                for pid in left:
                    subprocess.run(
                        ["taskkill", "/F", "/T", "/PID", str(pid)], capture_output=True, check=False
                    )
                time.sleep(0.5)
                left = exe_pids(self.exe)
            return left
        finally:
            subprocess.run(
                ["schtasks.exe", "/TN", self.name, "/Delete", "/F"],
                capture_output=True,
                check=False,
            )
            self.running = False


def stop_process(proc):
    """Stops the game. Returns the PIDs that still run."""
    if isinstance(proc, DesktopTask):
        return proc.stop()
    if proc.poll() is None:
        proc.send_signal(signal.SIGTERM)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=10)
    return set() if proc.poll() is not None else {proc.pid}


class Game:
    def __init__(self, binary, stage, env):
        self.stage = Path(stage).resolve()
        allowed = (ROOT / "build" / "check").resolve()
        if self.stage == allowed or not self.stage.is_relative_to(allowed):
            raise SystemExit(
                f"refusing to wipe a stage folder that is not inside {allowed}: {self.stage}"
            )
        if self.stage.exists():
            shutil.rmtree(self.stage)
        (self.stage / "cap").mkdir(parents=True)
        binary = (ROOT / binary).resolve()
        shutil.copy2(binary, self.stage / binary.name)
        width, height = (
            int(n) for n in os.environ.get("MA_CHECK_SIZE", "1280x960").lower().split("x")
        )
        user_data = self.stage / "user-data"
        user_data.mkdir()
        (user_data / "ma_win.ini").write_text(
            f"[Video]\nWidth={width}\nHeight={height}\nColorBits=32\nFullscreen=0\nMSAA=0\n"
        )
        self.log = self.stage / "game.log"
        self.log.write_text("")
        full = {k: v for k, v in os.environ.items() if k not in SCRUBBED}
        full.update(
            MA_LOG=str(self.log),
            MA_CAPTURE_DIR=str(self.stage / "cap"),
            MA_CAPTURE_EVERY="30",
            MA_CUTSCENE_SKIP="1",
        )
        full.update(env)
        if os.name == "nt":
            self.proc = DesktopTask(
                self.stage / binary.name,
                self.stage,
                {k: v for k, v in full.items() if k.startswith("MA_")},
            )
        else:
            self.proc = subprocess.Popen(
                [str(self.stage / binary.name), "play"],
                cwd=self.stage,
                env=full,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.STDOUT,
            )

    def close(self):
        return stop_process(self.proc)

    def running_now(self):
        if isinstance(self.proc, DesktopTask):
            return self.proc.running_now()
        return self.proc.poll() is None

    def text(self):
        text = self.log.read_text(errors="replace")
        return text[: text.rfind("\n") + 1]

    def alive(self):
        return self.proc.poll() is None and not CRASH_RE.search(self.text())

    def why_dead(self):
        found = CRASH_RE.search(self.text())
        if self.proc.poll() is not None:
            return f"the game exited with status {self.proc.returncode}" + (
                f", and the log holds '{found.group(0)}'" if found else ""
            )
        if found:
            return f"the log holds '{found.group(0)}'"
        return "unknown"

    def captures(self, after=0):
        out = []
        for m in CAPTURE_RE.finditer(self.text(), after):
            path = self.stage / "cap" / m.group(4)
            if path.exists():
                out.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), path))
        return out

    def wait(self, want, timeout, press=None, every=2.0):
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
    def __init__(self, path):
        self.path = Path(path)
        self.seq = 0
        put(self.path, "0 NONE\n")

    def press(self, token):
        self.seq += 1
        put(self.path, f"{self.seq} {token}\n")


def compare(frame, reference, heat):
    """Returns differing_ratio of the crop box of two pictures, or None when shots-compare fails."""
    tool = shutil.which("shots-compare") or next(
        (
            str(p / "shots-compare")
            for p in map(Path, os.get_exec_path())
            if (p / "shots-compare").is_file()
        ),
        "shots-compare",
    )
    launcher = ["uv", "run", "--quiet", "--script", tool] if os.name == "nt" else [tool]
    cmd = [
        *launcher,
        "diff",
        "--json",
        "--crop",
        CROP_BOX,
        "--threshold",
        str(DIFF_THRESHOLD),
    ]
    if heat:
        cmd += ["--out", str(heat)]
    run = subprocess.run(
        [*cmd, str(reference), str(frame)], capture_output=True, text=True, check=False
    )
    try:
        return float(json.loads(run.stdout)["differing_ratio"])
    except ValueError, KeyError, TypeError:
        detail = f"{run.stdout.strip()} {run.stderr.strip()}"
        say(f"FAIL: shots-compare gave no differing_ratio (exit {run.returncode}): {detail}")
        return None


def settings():
    return f"crop {CROP_BOX}, threshold {DIFF_THRESHOLD}, limit {MAX_DIFFERING_RATIO}"


def judge(frame, heat):
    found = compare(frame, REFERENCE, heat)
    if found is None:
        return False
    say(f"  differing_ratio {found:.4f}, limit {MAX_DIFFERING_RATIO} ({settings()})")
    if found > MAX_DIFFERING_RATIO:
        say(
            f"FAIL: the logo box differs from {REFERENCE.name}: {found:.4f} > {MAX_DIFFERING_RATIO}"
        )
        return False
    say("PASS: the frame matches the reference picture")
    return True


def title(args):
    evidence = Path(args.evidence)
    for name in (LOG_FILE, FRAME_FILE, HEAT_FILE):
        (evidence / name).unlink(missing_ok=True)
    if not REFERENCE.is_file():
        say(f"FAIL: the reference picture {REFERENCE} is missing")
        return 1
    pad = ScriptPad(Path(args.stage).resolve().parent / "title-windows-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    result = 1
    try:
        result = run_title(game, pad, evidence)
    except ProbeError as err:
        say(f"FAIL: {err}")
    finally:
        result = max(result, finish(game, evidence))
    return result


def finish(game, evidence):
    """Stops the game, checks that it is gone, saves the log and scans the saved log for a crash."""
    try:
        left = game.close()
    except ProbeError as err:
        say(f"FAIL: cannot test whether the game stopped: {err}")
        return 1
    if left:
        say(f"FAIL: the game process still runs after the stop, PID {sorted(left)}")
        return 1
    saved = game.log
    if evidence.exists():
        saved = evidence / LOG_FILE
        shutil.copy2(game.log, saved)
    if found := CRASH_RE.search(saved.read_text(errors="replace")):
        say(f"FAIL: the final log holds '{found.group(0)}'")
        return 1
    return 0


def run_title(game, pad, evidence):
    if not game.wait(
        lambda: SCREEN_RE.search(game.text()),
        WAIT_TITLE_SECONDS,
        lambda: pad.press("START"),
        every=PRESS_EVERY_SECONDS,
    ):
        why = game.why_dead() if not game.alive() else "timeout"
        say(f"FAIL: the title screen did not appear ({why})")
        return 1
    mark = SCREEN_RE.search(game.text())
    say(f"PASS: the game's log reports: {mark.group(0)}")
    time.sleep(SETTLE_SECONDS)
    shots = game.wait(
        lambda: [c for c in game.captures(mark.end()) if c[1] >= TITLE_MIN_DRAWS][1:],
        CAPTURE_WAIT_SECONDS,
    )
    if not shots:
        say("FAIL: no frame with draw calls was captured on the title screen")
        return 1
    frame, draws, _, path = shots[-1]
    say(f"PASS: frame {frame} has {draws} draw calls")
    png = evidence / FRAME_FILE
    try:
        Image.open(path).convert("RGB").save(png)
    except OSError as err:
        say(f"FAIL: frame {path} cannot be read: {err}")
        return 1
    if not judge(png, evidence / HEAT_FILE):
        return 1
    if not game.running_now():
        say(f"FAIL: the game ended before the check ended ({game.why_dead()})")
        return 1
    return 0


def show_ratio(args):
    value = compare(args.frame_b, args.frame_a, args.heat)
    if value is None:
        return 1
    say(f"differing_ratio {value:.4f} ({settings()})")
    return 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="mode", required=True)
    t = sub.add_parser("title", help="start the game and compare the title frame")
    t.add_argument("--bin", required=True)
    t.add_argument("--stage", required=True)
    t.add_argument("--evidence", required=True)
    r = sub.add_parser("ratio", help="print differing_ratio for two frames")
    r.add_argument("frame_a")
    r.add_argument("frame_b")
    r.add_argument("--heat", help="write a heat map here")
    args = ap.parse_args()
    if args.mode == "title":
        Path(args.evidence).mkdir(parents=True, exist_ok=True)
        Path(args.stage).parent.mkdir(parents=True, exist_ok=True)
        sys.exit(title(args))
    sys.exit(show_ratio(args))


if __name__ == "__main__":
    main()
