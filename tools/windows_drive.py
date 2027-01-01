#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = ["pillow"]
# ///
"""Drives the Windows build of Metal Arms for tools/check_windows_title.sh.

title  Starts ma_win.exe in the `play` launch mode, waits for the main menu,
       and compares one captured frame with tools/reference/title-windows.png.
level  Walks through the menus into the first campaign level with the menu walk of
       tools/macos_drive.py, and checks the log, the draw count and one captured frame.
ratio  Prints differing_ratio for two frames, with the crop box and threshold of this driver.
       Use it to measure CROP_BOX, DIFF_THRESHOLD and MAX_DIFFERING_RATIO.

The game runs with MA_NO_FOCUS=1 and MA_MUTE=1, so it takes neither the keyboard nor the sound from
the user. For a test that needs real keys, set MA_NO_FOCUS=0 in the environment of this driver.
"""

import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import time
from collections.abc import Callable
from contextlib import ExitStack
from pathlib import Path
from types import TracebackType
from typing import Any, Self

import macos_drive
from PIL import Image

CROP_BOX = "290,65,1000,155"
DIFF_THRESHOLD = 64
MAX_DIFFERING_RATIO = 0.15
TITLE_MIN_DRAWS = 1500
WAIT_TITLE_SECONDS = 120
PRESS_EVERY_SECONDS = 3.0
SETTLE_SECONDS = 8
CAPTURE_WAIT_SECONDS = 30

LOG_FILE = "title-windows.log"
FRAME_FILE = "title-windows.png"
HEAT_FILE = "title-windows-diff.png"

SCREEN_RE = re.compile(r"^\[ma\] screen: main menu\s*$", re.MULTILINE)
CAPTURE_RE = re.compile(
    r"^\[ma\] capture frame=(\d+) draws=(\d+) tris=(\d+) file=(\S+)\s*$", re.MULTILINE
)
CRASH_RE = re.compile(
    r"\*\*\* CRASH \*\*\*|^\[ma\] (crash|fatal)|fang_Startup FAILED|_GameInit: FAILED"
    r"|gameloop_Start returned 0|FANG ASSERT|Switching to Directory Mode",
    re.MULTILINE | re.IGNORECASE,
)
FOCUS_RE = re.compile(r"^\[ma\] video: focus gained(?!.* foreground=0)", re.MULTILINE)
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


def say(text: str) -> None:
    print(text, flush=True)


JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS = 9
PROCESS_SET_QUOTA_AND_TERMINATE = 0x0100 | 0x0001
LAUNCH_LIMIT_SECONDS = 300
LEVEL_LIMIT_SECONDS = 600  # more than the sum of the waits of the level mode
START_WAIT_SECONDS = 90
STOP_WAIT_SECONDS = 20
GONE_WAIT_SECONDS = 10


def pid_alive(pid: int) -> bool:
    """Tests one PID with tasklist. Exits with a FAIL line when the lookup fails."""
    run = subprocess.run(
        ["tasklist", "/FO", "CSV", "/NH", "/FI", f"PID eq {pid}"],
        capture_output=True,
        text=True,
        check=False,
    )
    lines = [line.strip() for line in run.stdout.splitlines() if line.strip()]
    if run.returncode != 0 or not lines:
        raise SystemExit(
            f"FAIL: tasklist failed (exit {run.returncode}): {run.stdout} {run.stderr}"
        )
    for line in lines:
        if re.match(rf'^"[^"]+","{pid}"', line):
            return True
        if not line.startswith("INFO: No tasks are running"):
            raise SystemExit(f"FAIL: tasklist printed an unreadable line: {line}")
    return False


def read_json(path: Path) -> dict[str, Any] | None:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except OSError, ValueError:
        return None


def make_kill_on_close_job() -> int:
    """Returns a job object handle whose close ends every process in it, or raises OSError."""

    class BasicLimits(ctypes.Structure):
        _fields_ = (
            ("PerProcessUserTimeLimit", ctypes.c_int64),
            ("PerJobUserTimeLimit", ctypes.c_int64),
            ("LimitFlags", ctypes.c_uint32),
            ("MinimumWorkingSetSize", ctypes.c_size_t),
            ("MaximumWorkingSetSize", ctypes.c_size_t),
            ("ActiveProcessLimit", ctypes.c_uint32),
            ("Affinity", ctypes.c_size_t),
            ("PriorityClass", ctypes.c_uint32),
            ("SchedulingClass", ctypes.c_uint32),
        )

    class IoCounters(ctypes.Structure):
        _fields_ = tuple((name, ctypes.c_uint64) for name in ("a", "b", "c", "d", "e", "f"))

    class ExtendedLimits(ctypes.Structure):
        _fields_ = (
            ("BasicLimitInformation", BasicLimits),
            ("IoInfo", IoCounters),
            ("ProcessMemoryLimit", ctypes.c_size_t),
            ("JobMemoryLimit", ctypes.c_size_t),
            ("PeakProcessMemoryUsed", ctypes.c_size_t),
            ("PeakJobMemoryUsed", ctypes.c_size_t),
        )

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateJobObjectW.restype = ctypes.c_void_p
    kernel32.CreateJobObjectW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p]
    kernel32.SetInformationJobObject.argtypes = [
        ctypes.c_void_p,
        ctypes.c_int,
        ctypes.c_void_p,
        ctypes.c_uint32,
    ]
    job = kernel32.CreateJobObjectW(None, None)
    if not job:
        raise ctypes.WinError(ctypes.get_last_error())
    limits = ExtendedLimits()
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not kernel32.SetInformationJobObject(
        job,
        JOB_OBJECT_EXTENDED_LIMIT_INFORMATION_CLASS,
        ctypes.byref(limits),
        ctypes.sizeof(limits),
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    return job


def assign_to_job(job: int, pid: int) -> None:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel32.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel32.OpenProcess(PROCESS_SET_QUOTA_AND_TERMINATE, 0, pid)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if not kernel32.AssignProcessToJobObject(job, handle):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        kernel32.CloseHandle(handle)


def launcher(args: argparse.Namespace) -> int:
    """Hidden mode: runs in the desktop session and owns the game process."""
    stage = Path(args.stage)

    def note(text: str) -> None:
        with (stage / "launcher.log").open("a", encoding="utf-8") as out:
            out.write(f"{text}\n")

    macos_drive.put(stage / "launcher-pid.txt", str(os.getpid()))
    env = {**os.environ, **json.loads((stage / "launch-env.json").read_text(encoding="utf-8"))}
    job = None
    try:
        job = make_kill_on_close_job()
    except OSError as err:
        note(f"job object create failed: {err}")
    outcome = {"reason": "launcher error"}
    with ExitStack() as cleanup:
        proc = subprocess.Popen(
            [str(stage / args.exe), "play"],
            cwd=stage,
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.STDOUT,
        )
        cleanup.callback(
            lambda: macos_drive.put(
                stage / "exit.json",
                json.dumps({"pid": proc.pid, "returncode": proc.returncode, **outcome}),
            )
        )
        cleanup.callback(lambda: proc.wait(timeout=GONE_WAIT_SECONDS))
        cleanup.callback(proc.kill)
        if job is not None:
            try:
                assign_to_job(job, proc.pid)
                note("job object assign: ok")
            except OSError as err:
                note(f"job object assign failed: {err}")
        macos_drive.put(stage / "pid.txt", str(proc.pid))
        outcome["reason"] = "game ended"
        end = time.monotonic() + args.limit
        while proc.poll() is None:
            if (stage / "stop.txt").exists():
                outcome["reason"] = "stop file"
                break
            if time.monotonic() > end:
                outcome["reason"] = "time limit"
                break
            time.sleep(0.2)
    return 0


class DesktopTask:
    """Runs the game in the desktop session through a scheduled task, so it also works from ssh.

    The game cannot create a Direct3D device in session 0, where ssh runs. The task starts this
    script in launcher mode. The launcher starts the game, so the PID is exact, and it ends the game
    through its own process handle. A job object ends the game if the launcher dies.

    Use it as a context manager. Leaving the block runs every cleanup step, whatever failed before.
    """

    def __init__(self, binary: Path, stage: Path, env: dict[str, str], limit: int) -> None:
        self.stage = stage
        self.may_take_focus = env["MA_NO_FOCUS"] != "1"
        self.name = f"ma-title-check-{os.getpid()}-{int(time.time())}"
        self.pid: int | None = None
        self.exit: dict[str, Any] | None = None
        self.cleanup = ExitStack()
        (stage / "launch-env.json").write_text(json.dumps(env), encoding="utf-8")
        self.script = stage / "start-launcher.cmd"
        self.script.write_text(
            "@echo off\r\n"
            f'"{shutil.which("uv.exe") or "uv"}" run --quiet --script "{Path(__file__).resolve()}" '
            f'launch --stage "{stage}" --exe "{binary.name}" --limit {limit}\r\n',
            encoding="utf-8",
        )

    def __enter__(self) -> Self:
        for step in (
            self.delete_task,
            self.verify_gone,
            self.end_task,
            self.kill_game,
            self.ask_launcher_to_stop,
        ):
            self.cleanup.callback(step)
        return self

    def __exit__(
        self,
        kind: type[BaseException] | None,
        error: BaseException | None,
        trace: TracebackType | None,
    ) -> bool | None:
        return self.cleanup.__exit__(kind, error, trace)

    def schtasks(self, *action: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            ["schtasks.exe", "/TN", self.name, *action],
            capture_output=True,
            text=True,
            check=False,
        )

    def start(self) -> None:
        action = f'cmd.exe /c "{self.script}"'
        if not self.may_take_focus:
            # The console window of the script would take the keyboard for the whole run.
            action = f"conhost.exe --headless {action}"
        created = self.schtasks(
            "/Create", "/TR", action, "/IT", "/SC", "ONCE", "/ST", "00:00", "/F"
        )
        if created.returncode != 0:
            raise SystemExit(f"FAIL: schtasks /Create failed: {created.stdout} {created.stderr}")
        run = self.schtasks("/Run")
        if run.returncode != 0:
            raise SystemExit(f"FAIL: schtasks /Run failed: {run.stdout} {run.stderr}")
        end = time.monotonic() + START_WAIT_SECONDS
        while self.pid is None and time.monotonic() < end:
            try:
                self.pid = int((self.stage / "pid.txt").read_text(encoding="utf-8"))
            except OSError, ValueError:
                time.sleep(0.25)
        if self.pid is None:
            raise SystemExit(
                f"FAIL: no PID file after {START_WAIT_SECONDS} s, see {self.stage / 'launcher.log'}"
            )

    @property
    def returncode(self) -> int | None:
        return self.exit.get("returncode") if self.exit else None

    def poll(self) -> int | None:
        if self.exit is None:
            self.exit = read_json(self.stage / "exit.json")
        return None if self.exit is None else self.returncode

    def running_now(self) -> bool:
        return self.poll() is None and self.pid is not None and pid_alive(self.pid)

    def known_pid(self) -> int | None:
        self.poll()
        return self.pid or (self.exit or {}).get("pid")

    def ask_launcher_to_stop(self) -> None:
        macos_drive.put(self.stage / "stop.txt", "stop")
        end = time.monotonic() + STOP_WAIT_SECONDS
        while self.poll() is None and time.monotonic() < end:
            time.sleep(0.2)

    def kill_game(self) -> None:
        if pid := self.known_pid():
            subprocess.run(
                ["taskkill", "/F", "/T", "/PID", str(pid)], capture_output=True, check=False
            )

    def end_task(self) -> None:
        self.schtasks("/End")

    def verify_gone(self) -> None:
        pid = self.known_pid()
        end = time.monotonic() + GONE_WAIT_SECONDS
        while pid and pid_alive(pid):
            if time.monotonic() > end:
                raise SystemExit(f"FAIL: the game process still runs after the stop, PID {pid}")
            time.sleep(0.25)

    def delete_task(self) -> None:
        self.schtasks("/Delete", "/F")


class Game:
    def __init__(
        self,
        binary: str,
        stage: str | Path,
        env: dict[str, str],
        limit: int = LAUNCH_LIMIT_SECONDS,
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
        full.setdefault("MA_NO_FOCUS", "1")
        full.setdefault("MA_MUTE", "1")
        full.update(
            MA_LOG=str(self.log),
            MA_CAPTURE_DIR=str(self.stage / "cap"),
            MA_CAPTURE_EVERY="30",
        )
        full.update(env)
        self.proc = DesktopTask(
            self.stage / source.name,
            self.stage,
            {k: v for k, v in full.items() if k.startswith("MA_")},
            limit,
        )

    def running_now(self) -> bool:
        return self.proc.running_now()

    def text(self) -> str:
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
        out = []
        for m in CAPTURE_RE.finditer(self.text(), after):
            path = self.stage / "cap" / m.group(4)
            if path.exists():
                out.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), path))
        return out

    def wait[T](
        self,
        want: Callable[[], T],
        timeout: float,
        press: Callable[[], None] | None = None,
        every: float = 2.0,
    ) -> T | None:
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


def compare(frame: str | Path, reference: str | Path, heat: str | Path | None) -> float | None:
    """Returns differing_ratio of the crop box of two pictures, or None when shots-compare fails."""
    tool = shutil.which("shots-compare") or next(
        (
            str(p / "shots-compare")
            for p in map(Path, os.get_exec_path())
            if (p / "shots-compare").is_file()
        ),
        "shots-compare",
    )
    runner = ["uv", "run", "--quiet", "--script", tool] if os.name == "nt" else [tool]
    cmd = [
        *runner,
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


def settings() -> str:
    return f"crop {CROP_BOX}, threshold {DIFF_THRESHOLD}, limit {MAX_DIFFERING_RATIO}"


def judge(frame: Path, heat: Path) -> bool:
    found = compare(frame, REFERENCE, heat)
    if found is None:
        return False
    say(f"  differing_ratio {found:.4f}, limit {MAX_DIFFERING_RATIO} ({settings()})")
    if found > MAX_DIFFERING_RATIO:
        say(
            f"FAIL: the logo box differs from {REFERENCE.name}: {found:.4f} > {MAX_DIFFERING_RATIO}"
        )
        return False
    say("PASS: the logo box matches the reference picture")
    return True


def title(args: argparse.Namespace) -> int:
    evidence = Path(args.evidence)
    for name in (LOG_FILE, FRAME_FILE, HEAT_FILE):
        (evidence / name).unlink(missing_ok=True)
    if not REFERENCE.is_file():
        say(f"FAIL: the reference picture {REFERENCE} is missing")
        return 1
    pad = macos_drive.ScriptPad(Path(args.stage).resolve().parent / "title-windows-pad.txt")
    game = Game(args.bin, args.stage, {"MA_PAD_SCRIPT": str(pad.path)})
    with game.proc:
        result = run_title(game, pad, evidence)
    return max(result, scan_log(game, evidence))


def level(args: argparse.Namespace) -> int:
    evidence, stage = Path(args.evidence), Path(args.stage).resolve()
    log_name, frame_name = f"{stage.name}.log", f"{stage.name}.png"
    macos_drive.drop_old(args.evidence, [log_name, frame_name])
    pad = macos_drive.ScriptPad(stage.parent / f"{stage.name}-pad.txt")
    # A virtual pad at rest takes the place of a real pad on port 0, so only the script gives input.
    rest = macos_drive.VirtualPad(stage.parent / f"{stage.name}-virtual-pad.txt")
    env = {"MA_PAD_SCRIPT": str(pad.path), "MA_VIRTUAL_PAD": str(rest.path)}
    game = Game(args.bin, stage, env, LEVEL_LIMIT_SECONDS)
    with game.proc:
        result = run_level(game, pad, evidence / frame_name)
    return max(result, scan_log(game, evidence, log_name))


def run_level(game: Game, pad: macos_drive.ScriptPad, png: Path) -> int:
    game.proc.start()
    loaded = macos_drive.to_level(game, pad)
    if loaded is None or not macos_drive.skip_cutscene(game, pad):
        return 1
    # The level fades in from black, so the check judges the seventh frame with the scene in it.
    shots = game.wait(
        lambda: [c for c in game.captures(loaded) if c[1] >= macos_drive.LEVEL_MIN_DRAWS][6:], 60
    )
    if not shots:
        why = game.why_dead() if not game.alive() else "timeout"
        say(f"FAIL: no frame with {macos_drive.LEVEL_MIN_DRAWS} draw calls in the level ({why})")
        return 1
    if macos_drive.paused(game):
        return 1
    frame, draws, tris, path = shots[-1]
    say(f"PASS: frame {frame} of the level has {draws} draw calls and {tris} triangles")
    if not macos_drive.frame_ok(path, png, macos_drive.MIN_LIT_FRACTION, macos_drive.MIN_COLOURS):
        say("FAIL: the level frame is dark or flat")
        return 1
    say("PASS: the level frame is lit")
    if not game.running_now():
        say(f"FAIL: the game ended before the check ended ({game.why_dead()})")
        return 1
    return 0


def scan_log(game: Game, evidence: Path, name: str = LOG_FILE) -> int:
    """Saves the log of the stopped game and scans it for a crash and for the keyboard focus."""
    saved = game.log
    if evidence.exists():
        saved = evidence / name
        shutil.copy2(game.log, saved)
    text = saved.read_text(errors="replace")
    if found := CRASH_RE.search(text):
        say(f"FAIL: the final log holds '{found.group(0)}'")
        return 1
    if not game.proc.may_take_focus and (found := FOCUS_RE.search(text)):
        line = text.count("\n", 0, found.start()) + 1
        say(
            f"FAIL: {saved}:{line}: the test game got the keyboard focus, so the keys of the user "
            "go to it. Create its window with nWindowExStyle in _CreateWindow of "
            "Lib/Fang2/dx/fdx8vid.cpp, and call no SetForegroundWindow when _bNoFocus is set"
        )
        return 1
    return 0


def run_title(game: Game, pad: macos_drive.ScriptPad, evidence: Path) -> int:
    game.proc.start()
    mark = game.wait(
        lambda: SCREEN_RE.search(game.text()),
        WAIT_TITLE_SECONDS,
        lambda: pad.press("START"),
        every=PRESS_EVERY_SECONDS,
    )
    if not mark:
        why = game.why_dead() if not game.alive() else "timeout"
        say(f"FAIL: the main menu did not appear ({why})")
        return 1
    say(f"PASS: the game's log reports: {mark.group(0)}")
    time.sleep(SETTLE_SECONDS)
    shots = game.wait(
        lambda: [c for c in game.captures(mark.end()) if c[1] >= TITLE_MIN_DRAWS][1:],
        CAPTURE_WAIT_SECONDS,
    )
    if not shots:
        say(f"FAIL: no main menu frame with at least {TITLE_MIN_DRAWS} draw calls was captured")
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


def show_ratio(args: argparse.Namespace) -> int:
    value = compare(args.frame_b, args.frame_a, args.heat)
    if value is None:
        return 1
    say(f"differing_ratio {value:.4f} ({settings()})")
    return 0


def main() -> None:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="mode", required=True)
    t = sub.add_parser("title", help="start the game and compare the title frame")
    t.add_argument("--bin", required=True)
    t.add_argument("--stage", required=True)
    t.add_argument("--evidence", required=True)
    lv = sub.add_parser("level", help="start the game and walk into the first level")
    lv.add_argument("--bin", required=True)
    lv.add_argument("--stage", required=True)
    lv.add_argument("--evidence", required=True)
    launch = sub.add_parser("launch", help="hidden: start the game for the title and level modes")
    launch.add_argument("--stage", required=True)
    launch.add_argument("--exe", required=True)
    launch.add_argument("--limit", type=int, default=LAUNCH_LIMIT_SECONDS)
    r = sub.add_parser("ratio", help="print differing_ratio for two frames")
    r.add_argument("frame_a")
    r.add_argument("frame_b")
    r.add_argument("--heat", help="write a heat map here")
    args = ap.parse_args()
    if args.mode in ("title", "level"):
        Path(args.evidence).mkdir(parents=True, exist_ok=True)
        Path(args.stage).parent.mkdir(parents=True, exist_ok=True)
        sys.exit(title(args) if args.mode == "title" else level(args))
    if args.mode == "launch":
        sys.exit(launcher(args))
    sys.exit(show_ratio(args))


if __name__ == "__main__":
    main()
