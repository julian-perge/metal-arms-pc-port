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
WAIT_SECONDS = 2
CENTER, FULL = 32767, 65535
X, Y, Z, RX, RY, RZ = range(6)
NAMES = (
    *("A", "B", "X", "Y", "left shoulder", "right shoulder", "left trigger", "right trigger"),
    *("Back", "Start", "left stick press", "right stick press"),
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

    def report(self, pressed: Set[str] = frozenset()) -> str:
        axes = [0] * 8
        for axis in self.axes:
            axes[axis] = CENTER
        for axis, _ in self.triggers.values():
            axes[axis] = self.trigger_rest
        mask, hat = 0, -1
        for name in pressed:
            if name in HAT:
                hat = HAT[name]
            elif name.startswith(("left stick ", "right stick ")) and not name.endswith("press"):
                axis_x, axis_y = (X, Y) if name.startswith("left") else self.right_stick
                way = name.rsplit(" ", 1)[1]
                axes[axis_x if way in ("left", "right") else axis_y] = (
                    0 if way in ("left", "up") else FULL
                )
            else:
                button = self.buttons[NAMES.index(name)]
                mask |= 0 if button is None else 1 << button
        pulled = [self.triggers[name] for name in pressed if name in self.triggers]
        if len({axis for axis, _ in pulled}) == len(pulled):  # two triggers on one axis cancel out
            for axis, value in pulled:
                axes[axis] = value
        order = "".join(map(str, self.axes))
        return (
            f"{self.vendor:04x} {self.product:04x} {int(self.xinput)} {self.button_count} {order} "
            f"{' '.join(map(str, axes))} {mask:x} {hat}\n"
        )


PLAYSTATION = (1, 2, 0, 3, 4, 5, 6, 7, 8, 9, 10, 11)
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
    # SDL_hidapi_ps5.c: the simple report has the layout of the DualShock 4.
    Pad(
        name="DualSense",
        vendor=0x054C,
        product=0x0CE6,
        axes=(RZ, Z, Y, X, RY, RX),
        button_count=15,
        buttons=PLAYSTATION,
        right_stick=(Z, RZ),
        triggers={"left trigger": (RX, FULL), "right trigger": (RY, FULL)},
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
        name="unknown pad with an Rx axis between Z and Rz",
        vendor=0xFFF0,
        product=0xFFF2,
        axes=(RZ, RX, Z, Y, X),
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


def ask(pad: Pad, stage: Path, left_trigger: Set[str]) -> list[str]:
    """Runs the check with this pad and returns its output. left_trigger answers that question."""
    state = stage / "pad.txt"

    def send(pressed: Set[str] = frozenset()) -> None:
        new = state.with_suffix(".new")
        new.write_text(pad.report(pressed))
        for _ in range(100):
            try:
                new.replace(state)
            except PermissionError:  # the stand-in has the file open
                time.sleep(0.002)
            else:
                return
        raise SystemExit(f"FAIL: cannot replace {state}")

    send()
    lines: list[str] = []
    with subprocess.Popen(
        [str(stage / "pad_check.exe"), str(WAIT_SECONDS)],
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
                send(left_trigger if name == "left trigger" else {name})
            elif line.startswith(("PASS ", "FAIL ")):
                send()
    return lines


def main() -> int:
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        stage = Path(folder)
        shutil.copy2(BUILD / "pad_check.exe", stage)
        shutil.copy2(BUILD / "pad-standin" / "dinput8.dll", stage)
        for pad in PADS:
            print(f"--- {pad.name} ({pad.vendor:04x}:{pad.product:04x})", flush=True)
            lines = ask(pad, stage, {"left trigger"})
            print(
                "\n".join(
                    line for line in lines if line.startswith(("FAIL", "[ma] fpadio", "PASS:"))
                )
            )
            failed += not lines[-1].startswith("PASS:")

            # With both triggers pulled, the question for the left one must fail in the way that the
            # pad allows.
            shared = len({axis for axis, _ in pad.triggers.values()}) == 1
            want = (
                f"nothing arrived in {WAIT_SECONDS} s"
                if shared
                else "it arrived as left trigger + right trigger"
            )
            good = f"FAIL left trigger: {want}" in ask(pad, stage, BOTH)
            print(f"{'PASS' if good else 'FAIL'}: both triggers at once: {want}", flush=True)
            failed += not good
    print(f"{'FAIL' if failed else 'PASS'}: {len(PADS)} pads, {failed} failed checks")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
