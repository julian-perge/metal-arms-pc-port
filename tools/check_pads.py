#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# ///
"""Checks that each control of some known pads arrives at the right place in the game, with no pad.

    ./build.sh pad_check pad_standin && tools/check_pads.py      (MSYS2 bash on Windows)

It starts the program of tools/pad_check.sh next to the stand-in dinput8.dll of
tools/pad_standin.cpp, and it answers each question with the report that the real pad sends for that
control. The layouts of the PlayStation and Switch pads below are not from the database behind
Lib/Fang2/dx/fdx8padmap.h, so that they can show a wrong row.
"""

import os
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Mapping, Set
from dataclasses import dataclass, field
from pathlib import Path

BUILD = Path(__file__).resolve().parent.parent / "build" / "windows"
EXE = "pad_check_standin.exe"
WAIT_SECONDS = 2
CENTER, FULL = 32767, 65535
X, Y, Z, RX, RY, RZ = range(6)
OTHER_AXIS = 8  # an axis that has no place in DIJOYSTATE2
NAMES = (
    *("A", "B", "X", "Y", "left shoulder", "right shoulder", "left trigger", "right trigger"),
    *("Back", "Start", "left stick click", "right stick click"),
)
HAT = {"d-pad up": 0, "d-pad right": 9000, "d-pad down": 18000, "d-pad left": 27000}
BOTH = frozenset({"left trigger", "right trigger"})


@dataclass(frozen=True, kw_only=True)
class Pad:
    """What a pad reports through DirectInput. The button numbers start at 0, in NAMES order."""

    name: str
    vendor: int
    product: int
    axes: tuple[int, ...]  # in the order of EnumObjects
    button_count: int
    buttons: tuple[int | None, ...]
    right_stick: tuple[int, int]
    triggers: Mapping[str, tuple[int, int]] = field(default_factory=dict)  # the axis and its value
    trigger_rest: int = 0
    xinput: bool = False
    pads: int = 1  # with 2, another pad of this kind comes first and has sent no report yet

    def report(self, pressed: Set[str] | None, *, focus: bool) -> str:
        """The state with these controls pressed. None is a pad that has sent no report yet."""
        axes = [CENTER] * 8
        for axis, _ in self.triggers.values() if pressed is not None else ():
            axes[axis] = self.trigger_rest
        mask, hat = 0, -1
        for name in pressed or ():
            if name in HAT:
                hat = HAT[name]
            elif name.startswith(("left stick ", "right stick ")) and not name.endswith("click"):
                axis_x, axis_y = (X, Y) if name.startswith("left") else self.right_stick
                way = name.rsplit(" ", 1)[1]
                axes[axis_x if way in ("left", "right") else axis_y] = (
                    0 if way in ("left", "up") else FULL
                )
            else:
                button = self.buttons[NAMES.index(name)]
                mask |= 0 if button is None else 1 << button
        pulled = [self.triggers[name] for name in pressed or () if name in self.triggers]
        if len({axis for axis, _ in pulled}) == len(pulled):  # two triggers on one axis cancel out
            for axis, value in pulled:
                axes[axis] = value
        order = "".join(map(str, self.axes))
        return (
            f"{self.vendor:04x} {self.product:04x} {int(self.xinput)} {self.button_count} {order} "
            f"{' '.join(map(str, axes))} {mask:x} {hat} {int(focus)} {self.pads}\n"
        )


PLAYSTATION = (1, 2, 0, 3, 4, 5, 6, 7, 8, 9, 10, 11)
DUALSHOCK_2 = (2, 1, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11)
PADS = (
    # The axes, their order and the number of buttons are from a real pad on Windows 11. That both
    # triggers share one axis is from
    # https://learn.microsoft.com/windows/win32/xinput/xinput-and-directinput. The button order and
    # the direction of each trigger are from the database row of the Xbox 360 pad (045e:028e).
    Pad(
        name="Xbox One",
        vendor=0x045E,
        product=0x02FF,
        axes=(Y, X, RY, RX, Z),
        button_count=16,
        buttons=(0, 1, 2, 3, 4, 5, None, None, 6, 7, 8, 9),
        right_stick=(RX, RY),
        triggers={"left trigger": (Z, 65408), "right trigger": (Z, 128)},
        trigger_rest=CENTER,
        xinput=True,
    ),
    # The report descriptor is dualshock4_usb_rdesc in drivers/hid/hid-sony.c of Linux 4.10, and the
    # button bits are in HIDAPI_DriverPS4_HandleStatePacket of SDL. Each trigger is a button and an
    # axis at once.
    Pad(
        name="DualShock 4",
        vendor=0x054C,
        product=0x05C4,
        axes=(RZ, Z, Y, X, RY, RX),
        button_count=14,
        buttons=PLAYSTATION,
        right_stick=(Z, RZ),
        triggers={"left trigger": (RX, FULL), "right trigger": (RY, FULL)},
    ),
    # SDL_hidapi_ps5.c: the simple report has the layout of the DualShock 4. It is the second pad
    # here, because only the first port adds the keyboard, which hides a trigger value below 0.
    Pad(
        name="DualSense as the second pad",
        vendor=0x054C,
        product=0x0CE6,
        axes=(RZ, Z, Y, X, RY, RX),
        button_count=15,
        buttons=PLAYSTATION,
        right_stick=(Z, RZ),
        triggers={"left trigger": (RX, FULL), "right trigger": (RY, FULL)},
        pads=2,
    ),
    # HandleSimpleControllerState in SDL_hidapi_switch.c has report 0x3F, which the pad sends over
    # Bluetooth.
    Pad(
        name="Switch Pro",
        vendor=0x057E,
        product=0x2009,
        axes=(RY, RX, Y, X),
        button_count=16,
        buttons=(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11),
        right_stick=(RX, RY),
    ),
    # This chip lists its Z axis twice (https://bugs.launchpad.net/bugs/1564463). SDL counts both,
    # and so does the row in the table. The button order is from the row.
    Pad(
        name="DragonRise with two Z axes",
        vendor=0x0079,
        product=0x0006,
        axes=(RZ, Z, Z, Y, X),
        button_count=12,
        buttons=DUALSHOCK_2,
        right_stick=(Z, RZ),
    ),
    # SDL does not count an axis that has no place in DIJOYSTATE2.
    Pad(
        name="Switch Pro with an axis of another kind",
        vendor=0x057E,
        product=0x2009,
        axes=(RY, OTHER_AXIS, RX, Y, X),
        button_count=16,
        buttons=(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11),
        right_stick=(RX, RY),
    ),
    # The database does not know these ids. The layout is the most common one among pads with a Z
    # and an Rz axis.
    Pad(
        name="unknown pad",
        vendor=0xFFF0,
        product=0xFFF0,
        axes=(RZ, Z, Y, X),
        button_count=12,
        buttons=PLAYSTATION,
        right_stick=(Z, RZ),
    ),
    Pad(
        name="unknown pad with two Z axes and an Rx axis",
        vendor=0xFFF0,
        product=0xFFF2,
        axes=(RZ, RX, Z, Z, Y, X),
        button_count=12,
        buttons=PLAYSTATION,
        right_stick=(Z, RZ),
    ),
    Pad(
        name="unknown pad with the axes of an Xbox pad",
        vendor=0xFFF0,
        product=0xFFF1,
        axes=(Y, X, RY, RX, Z),
        button_count=10,
        buttons=(0, 1, 2, 3, 4, 5, None, None, 6, 7, 8, 9),
        right_stick=(RX, RY),
        triggers={"left trigger": (Z, 65408), "right trigger": (Z, 128)},
        trigger_rest=CENTER,
    ),
)


def ask(
    pad: Pad | None, stage: Path, answers: Mapping[str, Set[str]] = {}, away: str = ""
) -> list[str]:
    """Runs the check with this pad and returns its output.

    Each question gets the control that it asks for, or the controls in answers. At the question
    away the window has no focus for longer than the wait, with the control pressed.
    """
    state = stage / "pad.txt"

    def send(pressed: Set[str] | None = frozenset(), *, focus: bool = True) -> None:
        new = state.with_suffix(".new")
        new.write_text(pad.report(pressed, focus=focus) if pad else "")
        for _ in range(100):
            try:
                new.replace(state)
            except PermissionError:  # the stand-in has the file open
                time.sleep(0.002)
            else:
                return
        raise SystemExit(f"FAIL: cannot replace {state}")

    send(None)
    lines: list[str] = []
    with subprocess.Popen(
        [str(stage / EXE), str(WAIT_SECONDS)],
        cwd=stage,
        env=os.environ | {"MA_STANDIN_PAD": str(state)},
        stdout=subprocess.PIPE,
        text=True,
    ) as check:
        assert check.stdout
        for line in check.stdout:
            lines.append(line.rstrip())
            if line.startswith(">>> "):
                name = line[4:].split(":")[0]
                pressed = answers.get(name, {"A"} if name == "any button" else {name})
                if name == away:
                    send(pressed, focus=False)
                    time.sleep(WAIT_SECONDS + 1)
                send(pressed)
            elif line.startswith(("CHECKING ", "PASS ", "FAIL ")):
                send()
    return lines


def main() -> int:
    failed = 0

    def expect(what: str, lines: list[str], *wanted: str) -> None:
        """Passes when the output has these lines in this order."""
        nonlocal failed
        rest = iter(lines)
        missing = [text for text in wanted if not any(line.startswith(text) for line in rest)]
        print(f"{'FAIL' if missing else 'PASS'}: {what}", flush=True)
        if missing:
            failed += 1
            print("\n".join(f"    | {line}" for line in lines))

    with tempfile.TemporaryDirectory() as folder:
        stage = Path(folder)
        shutil.copy2(BUILD / "pad_check.exe", stage / EXE)
        shutil.copy2(BUILD / "pad-standin" / "dinput8.dll", stage)
        for pad in PADS:
            print(f"--- {pad.name} ({pad.vendor:04x}:{pad.product:04x})")
            expect("each control", ask(pad, stage), "PASS: 24 of 24 controls")
            # With both triggers pulled, the question for the left one must fail in the way that the
            # pad allows.
            shared = len({axis for axis, _ in pad.triggers.values()}) == 1
            want = (
                "NOTHING ARRIVED" if shared else "WRONG BUTTON, it arrived as left trigger + right"
            )
            lines = ask(pad, stage, {"left trigger": BOTH})
            expect("both triggers at once", lines, f"FAIL left trigger: {want}")

        print("--- messages")
        pad = PADS[0]
        lines = ask(pad, stage, {"A": {"B"}, "B": set()}, away="X")
        expect("a wrong button", lines, "FAIL A: WRONG BUTTON, it arrived as B")
        expect("no press", lines, "FAIL B: NOTHING ARRIVED")
        expect("no focus", lines, ">>> X", "PAUSED: ", "GO ON: ", "PASS X")
        lines = ask(pad, stage, {"any button": set()})
        expect("a silent pad", lines, "1 pad(s) found", "FAIL: NOTHING ARRIVED from 1 pad(s)")
        expect("no pad", ask(None, stage), "0 pad(s) found", "FAIL: NO PAD FOUND")
    print(f"{'FAIL' if failed else 'PASS'}: {failed} failed checks")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
