#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = []
# ///
"""Check that every compiled pixel shader table in Lib/Fang2/dx still matches its source.

usage: check_shaders.py

The tables (CompiledPShader*.h) hold ps.1.1 tokens from the DirectX 8 assembler, which is not in
the repo, so they are edited by hand. The source of a table is the .nvp (PC) or .psh (Xbox) file
with the same name. This script assembles each source and compares the tokens, with operands and
modifiers.
"""

import re
import struct
import sys
import zlib
from collections.abc import Iterator
from datetime import UTC, date, datetime
from difflib import SequenceMatcher
from itertools import zip_longest
from pathlib import Path
from typing import NamedTuple

REPO = Path(__file__).resolve().parent.parent
DX = REPO / "Lib/Fang2/dx"

ISSUE = "issue #121"
XBOX = "equal to the Xbox source, the .nvp is different"
CLAMP = "lacks clamps of its source, no visible change (review of PR 119)"
UNUSED = "lacks clamps of its source, no code selects it (review of PR 119)"
XBOX_ONLY = "no build compiles it, and ps.1.1 cannot clamp an operand as the .psh does"
# Table: last day, checksum of the two token lists, reason. Remove lines, never add one.
KNOWN = {
    "fdx8Intensity": ("2027-06-30", 0x3A4F5163, XBOX),
    "fdx8Molten1LayerEMBM": ("2027-06-30", 0x00BDA5B7, XBOX),
    "fdx8Molten2LayerEMBM": ("2027-06-30", 0x12921306, XBOX),
    "fdx8Molten2LayerEMBMGlow": ("2027-06-30", 0xAF09B003, XBOX),
    "fdx8oBase_Add_rbENV": ("2027-06-30", 0xF647A6B8, XBOX),
    "fdx8oBase_Add_rbENV_Detail": ("2027-06-30", 0x9F7867C4, XBOX),
    "fdx8oBase_Add_rbENV_Lit": ("2027-03-31", 0xBDB256CD, ISSUE),
    "fdx8oBase_Lerp_pLayer_ADD_rbENV": ("2027-06-30", 0x6C91955D, XBOX),
    "fdx8oBase_Lerp_pLayer_ADD_rbENV_Detail": ("2027-06-30", 0xD2169511, XBOX),
    "fdx8oBase_Lerp_tLayer": ("2027-06-30", 0x8D07C9F0, XBOX),
    "fdx8oBase_Lerp_tLayer_ADD_rbENV": ("2027-06-30", 0x50EC9987, XBOX),
    "fdx8oBase_Lerp_tLayer_ADD_rbENV_Detail": ("2027-06-30", 0x9AC73A99, XBOX),
    "fdx8oBase_Lerp_vLayer_ADD_rbENV": ("2027-06-30", 0x5CF545AD, XBOX),
    "fdx8oBase_Lerp_vLayer_ADD_rbENV_Detail": ("2027-06-30", 0x5F86AADD, XBOX),
    "fdx8PassThru_SAlpha": ("2027-06-30", 0xAB91901C, XBOX),
    "fdx8PassThru_VAMul": ("2027-06-30", 0xC284E6A5, XBOX),
    "fdx8PerPixelDirectional1_Specular_Bump": ("2027-03-31", 0x369224B0, CLAMP),
    "fdx8PerPixelSpot1_Diffuse": ("2027-03-31", 0x309AA17F, CLAMP),
    "fdx8PerPixelSpot1_Diffuse_Bump": ("2027-03-31", 0xFE1AB44B, CLAMP),
    "fdx8PerPixelSpot1_Spec_Bump": ("2027-03-31", 0xD5DBA514, UNUSED),
    "fdx8PerPixelSpot2_Diffuse": ("2027-03-31", 0x983A57DF, ISSUE),
    "fdx8PShadow1": ("2027-03-31", 0x3DDCFE3C, CLAMP),
    "fdx8PShadow2": ("2027-03-31", 0x487ECA6F, CLAMP),
    "fdx8PShadow3": ("2027-03-31", 0x8688DD91, UNUSED),
    "fdx8PShadow4": ("2027-03-31", 0x8D8FE66A, UNUSED),
    "fxboBase_Add_rbENV_LIT": ("2027-06-30", 0xC6A32E28, XBOX_ONLY),
    "fxboBase_Add_rbENV_LIT_LM": ("2027-06-30", 0xE0BB6834, XBOX_ONLY),
    "fxbPerPixelDirectional1_Specular_Bump": ("2027-06-30", 0xC435820E, XBOX_ONLY),
    "fxbPerPixelPoint1_Diffuse": ("2027-06-30", 0xC0D3563F, XBOX_ONLY),
    "fxbPerPixelPoint1_Diffuse_Bump": ("2027-06-30", 0x8CB38638, XBOX_ONLY),
    "fxbPerPixelPoint2_Diffuse": ("2027-06-30", 0x04E0A5B3, XBOX_ONLY),
    "fxbPerPixelSpot1_Diffuse": ("2027-06-30", 0x4CEE7C42, XBOX_ONLY),
    "fxbPerPixelSpot1_Diffuse_Bump": ("2027-06-30", 0x9B2FC543, XBOX_ONLY),
    "fxbPerPixelSpot2_Diffuse": ("2027-06-30", 0x02D33941, XBOX_ONLY),
    "fxbPShadow1": ("2027-06-30", 0x9288BDBA, XBOX_ONLY),
    "fxbPShadow2": ("2027-06-30", 0x29C32AFA, XBOX_ONLY),
    "fxbPShadow3": ("2027-06-30", 0xB4F77869, XBOX_ONLY),
    "fxbPShadow4": ("2027-06-30", 0x145C5128, XBOX_ONLY),
}

OPS = {
    "mov": 1, "add": 2, "sub": 3, "mad": 4, "mul": 5, "dp3": 8, "lrp": 18, "texcoord": 64,
    "tex": 66, "texbem": 67, "texm3x2pad": 71, "texm3x2tex": 72, "texm3x3pad": 73,
    "texm3x3vspec": 77, "cnd": 80, "def": 81,
}  # fmt: skip
DEF, COMMENT, END = 81, 0xFFFE, 0xFFFF
COISSUE, SATURATE = 1 << 30, 1 << 20
SHIFT = {"": 0, "_x2": 1 << 24, "_x4": 2 << 24, "_d2": 15 << 24}
MASK = {"": 15 << 16, ".rgba": 15 << 16, ".rgb": 7 << 16, ".a": 8 << 16}
SWIZZLE = {
    "": 0xE4 << 16,
    ".rgba": 0xE4 << 16,
    ".rgb": 0xE4 << 16,
    ".a": 0xFF << 16,
    ".b": 0xAA << 16,
}
MODIFIER = {"": 0, "-": 1 << 24, "_bias": 2 << 24, "_bx2": 4 << 24, "-_bx2": 5 << 24, "1-": 6 << 24}


class Instruction(NamedTuple):
    lines: tuple[int, ...]
    """The line of each token."""
    tokens: tuple[int, ...]
    text: str = ""


def register(name: str, number: str) -> int:
    return 1 << 31 | "rvct".index(name) << 28 | int(number)


def assemble(text: str) -> tuple[int, ...]:
    if version := re.fullmatch(r"x?ps\.(\d)\.(\d)", text):
        return (0xFFFF0000 | int(version[1]) << 8 | int(version[2]),)
    found = re.fullmatch(
        r"(\+?)\s*([a-z0-9]+)(_x2|_x4|_d2|)(_sat|)\s+([rvct])(\d)(\.\w+|)(.*)", text
    )
    if not found or found[2] not in OPS:
        raise ValueError("not a ps.1.1 instruction")
    plus, op, shift, saturate, name, number, mask, rest = found.groups()
    tokens = [
        OPS[op] | (COISSUE if plus else 0),
        register(name, number) | MASK[mask] | SHIFT[shift] | (SATURATE if saturate else 0),
    ]
    for operand in re.sub(r"\s", "", rest).split(",")[1:]:
        if op == "def":
            tokens += struct.unpack("<I", struct.pack("<f", float(operand.rstrip("f"))))
            continue
        source = re.fullmatch(r"(1-|-|)([rvct])(\d)(_bias|_bx2|)(\.\w+|)", operand)
        if not source:
            raise ValueError(f"ps.1.1 has no operand {operand}")
        sign, name, number, modifier, swizzle = source.groups()
        tokens.append(register(name, number) | SWIZZLE[swizzle] | MODIFIER[sign + modifier])
    return tuple(tokens)


def without_unused_defs(code: list[Instruction]) -> list[Instruction]:
    reads = {token & 0x700007FF for i in code if i.tokens[:1] != (DEF,) for token in i.tokens[2:]}
    return [i for i in code if i.tokens[:1] != (DEF,) or i.tokens[1] & 0x700007FF in reads]


def read_source(path: Path) -> list[Instruction]:
    code = []
    for number, line in enumerate(path.read_text("latin-1").splitlines(), 1):
        text = re.sub(r"(;|//).*", "", line).strip().lower()
        if not text:
            continue
        try:
            code.append(Instruction((number,), assemble(text), text))
        except (ValueError, KeyError) as e:
            code.append(Instruction((number,), (), f"{text} [cannot assemble: {e}]"))
    return without_unused_defs(code)


def read_table(path: Path) -> list[Instruction]:
    words = [
        (number, int(word, 16))
        for number, line in enumerate(path.read_text("latin-1").splitlines(), 1)
        for word in re.findall(r"0x([0-9a-fA-F]{8})", line)
    ]
    code = [Instruction(words[0][:1], words[0][1:])]
    at = 1
    while words[at][1] != END:
        head = words[at][1]
        end = at + 1
        if head & 0xFFFF == COMMENT:
            at += 1 + (head >> 16)
            continue
        if head == DEF:
            end += 5
        while words[end][1] >> 31:
            end += 1
        lines, tokens = zip(*words[at:end], strict=True)
        code.append(Instruction(lines, tokens))
        at = end
    return without_unused_defs(code)


def show(tokens: tuple[int, ...]) -> str:
    return " ".join(f"0x{token:08x}" for token in tokens)


def differences(
    table: Path, have: list[Instruction], source: Path, want: list[Instruction]
) -> Iterator[str]:
    """Yield one line for each instruction that differs."""
    matcher = SequenceMatcher(
        None, [i.tokens for i in have], [i.tokens for i in want], autojunk=False
    )
    for tag, a, a_end, b, b_end in matcher.get_opcodes():
        if tag == "equal":
            continue
        for old, new in zip_longest(have[a:a_end], want[b:b_end]):
            line = have[min(a_end, len(have) - 1)].lines[0]
            if old:
                pairs = zip(old.lines, old.tokens, new.tokens if new else (), strict=False)
                line = next((at for at, x, y in pairs if x != y), old.lines[0])
            instead = (
                f"use {show(new.tokens)} ({source.name}:{new.lines[0]}: {new.text})" if new else ""
            )
            yield (
                f"{table.relative_to(REPO).as_posix()}:{line}: "
                f"{show(old.tokens) if old else 'instruction missing'}, "
                f"{instead or f'remove it, {source.name} does not have it'}"
            )


def check(table: Path, source: Path | None) -> list[str]:
    """Return the FAIL lines of one table, and take its line out of KNOWN."""
    name = table.relative_to(REPO).as_posix()
    last_day, known, reason = KNOWN.pop(table.stem.removeprefix("CompiledPShader"), ("", None, ""))
    if not source:
        return [f"{name}:1: no source, add the .nvp or .psh file with the same name"]
    have, want = read_table(table), read_source(source)
    if [i.tokens for i in have] == [i.tokens for i in want]:
        return [f"{name}:1: matches its source, remove its line from KNOWN"] if known else []
    if zlib.crc32(repr([[i.tokens for i in code] for code in (have, want)]).encode()) != known:
        note = [f"{name}:1: changed, KNOWN has another difference: {reason}"] if known else []
        return note + list(differences(table, have, source, want))
    if datetime.now(UTC).date() > date.fromisoformat(last_day):
        return [
            f"{name}:1: its line in KNOWN ended {last_day}, fix the table or its source: {reason}"
        ]
    return []


def main() -> None:
    tables = sorted(DX.glob("CompiledPShader*.h"))
    if not tables:
        sys.exit(f"FAIL: no CompiledPShader*.h in {DX}")
    # Some names differ from the name of their table in upper and lower case.
    sources = {path.stem.lower(): path for path in DX.iterdir() if path.suffix in (".nvp", ".psh")}
    known = len(KNOWN)
    fails = []
    for table in tables:
        fails += check(table, sources.get(table.stem.removeprefix("CompiledPShader").lower()))
    fails += [
        f"tools/check_shaders.py: no table {name}, remove its line from KNOWN" for name in KNOWN
    ]
    for fail in fails:
        print(f"FAIL: {fail}")
    if fails:
        sys.exit(1)
    print(f"PASS: {len(tables)} shader tables match their sources, {known} with a known difference")


if __name__ == "__main__":
    main()
