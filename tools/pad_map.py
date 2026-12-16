#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# ///
"""Writes Lib/Fang2/dx/fdx8padmap.h, the table of which DirectInput input is which control of a pad.

    tools/pad_map.py            write the table
    tools/pad_map.py --check    fail when the file in the repo is not what this script writes

The source is one commit of the SDL game controller database. To take a newer one, change COMMIT and
SHA256.
"""

import argparse
import hashlib
import re
import sys
import urllib.request
from pathlib import Path

COMMIT = "060d36025027e37b56bf84bb7d98c3cda66c1bdf"
SHA256 = "d486c62b3a502ee7ba58ab0dddde4020f9d247182883f694352c8bf93cd536cd"
REPO = "https://github.com/mdqinc/SDL_GameControllerDB"
RAW = "https://raw.githubusercontent.com/mdqinc/SDL_GameControllerDB"
HEADER = Path(__file__).resolve().parent.parent / "Lib" / "Fang2" / "dx" / "fdx8padmap.h"

BUTTON, HAT, AXIS = 0x40, 0x80, 0xC0  # the kind of an input, in the two highest bits
MIRROR, HALF = 0x08, 0x10  # only for an axis

# The order of _aoPadControls in fdx8padio.cpp. A stick direction is a control of its own.
CONTROLS = (
    *("a", "b", "x", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger"),
    *("back", "start", "leftstick", "rightstick"),
    *("-lefty", "+lefty", "-leftx", "+leftx", "-righty", "+righty", "-rightx", "+rightx"),
    *("dpup", "dpdown", "dpleft", "dpright"),
)
STICKS = ("leftx", "lefty", "rightx", "righty")

# The layouts for a pad that is not in the table, in the notation of the database. Here the number
# of an axis is its place in DIJOYSTATE2: a0 X, a1 Y, a2 Z, a3 Rx, a4 Ry, a5 Rz.
_HAT = "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,leftx:a0,lefty:a1"
_XBOX = (
    "a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,leftstick:b8,"
    "rightstick:b9,lefttrigger:+a2,righttrigger:-a2,rightx:a3,righty:a4"
)
_COMMON = (
    "a:b1,b:b2,x:b0,y:b3,leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,"
    "back:b8,start:b9,leftstick:b10,rightstick:b11"
)
LAYOUTS = {
    "PadMap_auXbox": f"{_HAT},{_XBOX}",
    "PadMap_auCommon": f"{_HAT},{_COMMON},rightx:a2,righty:a5",
    "PadMap_auRotation": f"{_HAT},{_COMMON},rightx:a3,righty:a4",
}

# Many brands sell a pad with this chip, and the database has no Windows row for it. Source:
# https://github.com/libsdl-org/SDL/blob/release-3.4.22/src/joystick/SDL_gamepad_db.h
EXTRA = (
    "03000000790000000600000000000000,SPEEDLINK STRIKE Gamepad,a:b2,b:b1,x:b3,y:b0,back:b8,"
    "start:b9,leftshoulder:b4,rightshoulder:b5,lefttrigger:b6,righttrigger:b7,leftstick:b10,"
    "rightstick:b11,"
    f"{_HAT},rightx:a2,righty:a4,platform:Windows,"
)

TOP = f"""// Written by tools/pad_map.py. Do not edit.
//
// Which DirectInput input is which control of a pad, for each pad that the SDL game controller
// database (and one row of SDL itself) has on Windows. Both have the zlib licence,
// Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>:
// {REPO}/blob/{COMMIT}
//
// Each row has one byte for each control, in the order of _aoPadControls in fdx8padio.cpp. 0 means
// that the pad does not have the control. In a row of the table an axis number counts the axes that
// the pad lists, in the order of DIJOYSTATE2. In the layouts before the table it is the place in
// DIJOYSTATE2.

#ifndef _FDX8PADMAP_H_
#define _FDX8PADMAP_H_ 1

#define PADMAP_KIND				0xC0
#define PADMAP_BUTTON			0x{BUTTON:02X}	// | the number of the button
#define PADMAP_HAT				0x{HAT:02X}	// | 1 up, 2 right, 4 down, 8 left
#define PADMAP_AXIS				0x{AXIS:02X}	// | the axis number, from lowest to highest value
#define PADMAP_AXIS_MIRROR		0x{MIRROR:02X}	// | from the highest value to the lowest
#define PADMAP_AXIS_HALF		0x{HALF:02X}	// | from the center to the end

#define PADMAP_CONTROLS			{len(CONTROLS)}

typedef struct {{
	u16 uVendor, uProduct;
	u8 auInput[ PADMAP_CONTROLS ];
}} PadMap_Row_t;
"""


def source(text: str) -> int:
    """The byte for one input in the notation of the database, such as b3, h0.4, a2, a2~ or -a2."""
    if m := re.fullmatch(r"b(\d+)", text):
        number = int(m[1])
        if number < BUTTON:
            return BUTTON | number
    elif m := re.fullmatch(r"h0\.([1248])", text):
        return HAT | int(m[1])
    elif m := re.fullmatch(r"([+-]?)a([0-7])(~?)", text):
        half = HALF if m[1] else 0
        if not (half and m[3]):
            return AXIS | half | (MIRROR if m[1] == "-" or m[3] else 0) | int(m[2])
    raise ValueError(f"unknown input {text}")


def layout(mapping: str) -> list[int]:
    """The bytes of one row, in the order of CONTROLS."""
    inputs = dict(part.split(":", 1) for part in mapping.strip(",").split(","))
    found: dict[str, int] = {}
    for stick in STICKS:
        if axis := inputs.get(stick):
            low = MIRROR if not axis.endswith("~") else 0
            number = source(axis.rstrip("~")) | HALF
            found[f"-{stick}"], found[f"+{stick}"] = number | low, number | (low ^ MIRROR)
    found |= {name: source(inputs[name]) for name in CONTROLS if name in inputs}
    return [found.get(name, 0) for name in CONTROLS]


def rows(database: str) -> dict[tuple[int, int], tuple[list[int], str]]:
    """The pads of the database that have a vendor and a product id, with their bytes and name."""
    found: dict[tuple[int, int], tuple[list[int], str]] = {}
    for line in [*database.splitlines(), EXTRA]:
        if line.startswith("#") or "platform:Windows" not in line:
            continue
        guid, name, mapping = line.split(",", 2)
        if not (m := re.fullmatch(r"03000000(....)0000(....)000000000000", guid)):
            print(f"left out: {guid} {name}")
            continue
        vendor, product = (int.from_bytes(bytes.fromhex(half), "little") for half in m.groups())
        if (vendor, product) in found:
            raise SystemExit(f"FAIL: two rows for {vendor:04x}:{product:04x}")
        clean = name.encode("ascii", "ignore").decode().replace("\\", "")
        found[vendor, product] = (layout(mapping), clean)
    return found


def render(database: str) -> str:
    def join(values: list[int]) -> str:
        return ", ".join(f"0x{value:02X}" for value in values)

    parts = [TOP]
    for name, mapping in LAYOUTS.items():
        parts.append(f"static const u8 {name}[ PADMAP_CONTROLS ] = {{ {join(layout(mapping))} }};")
    parts.append("\nstatic const PadMap_Row_t PadMap_aoRows[] = {")
    for (vendor, product), (values, name) in sorted(rows(database).items()):
        parts.append(f"\t{{ 0x{vendor:04X}, 0x{product:04X}, {{ {join(values)} }} }},\t// {name}")
    return "\n".join(parts) + "\n};\n\n#endif // _FDX8PADMAP_H_\n"


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()

    with urllib.request.urlopen(f"{RAW}/{COMMIT}/gamecontrollerdb.txt", timeout=60) as reply:
        database = reply.read()
    if hashlib.sha256(database).hexdigest() != SHA256:
        raise SystemExit("FAIL: the database does not have the expected SHA-256")

    text = render(database.decode("utf-8"))
    if args.check:
        same = HEADER.read_text(encoding="ascii") == text
        print(f"{'PASS' if same else 'FAIL'}: {HEADER.name}")
        return 0 if same else 1
    HEADER.write_text(text, encoding="ascii", newline="\n")
    print(f"{HEADER}: {text.count('},\t// ')} pads, {len(text)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
