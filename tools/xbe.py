# /// script
# requires-python = ">=3.15"
# dependencies = ["capstone"]
# ///
"""Reads the retail Xbox build (assets/default.xbe), to check what a comment says about it.

    uv run tools/xbe.py dis 0x142d10       the function, or BYTES of code from any address
    uv run tools/xbe.py callers 0x142d10   each direct call and jump to the address
    uv run tools/xbe.py refs 0x3440f0      each instruction and each data word that holds it
    uv run tools/xbe.py refs 0x2b4         the same for a struct offset of 0x80 or more
    uv run tools/xbe.py refs LaserL1       the same for a string
    uv run tools/xbe.py float 0x3440f0
    uv run tools/xbe.py vocab 0x353f18     a game data vocabulary: CSV column, struct offset, range

Addresses are virtual addresses, here and in the comments of the port, not offsets in the file. The
output is what the file holds, and it says where that is not the whole answer. What a function or a
field means is your reading of it, so the comment says that it is one.
"""

import argparse
import hashlib
import re
import struct
import sys
from collections.abc import Iterator
from functools import cached_property
from itertools import pairwise
from pathlib import Path
from typing import NamedTuple

from capstone import CS_ARCH_X86, CS_MODE_32, Cs, CsInsn

XBE = Path(__file__).resolve().parent.parent / "assets" / "default.xbe"
USA_SHA256 = "26611fb69f189e2d22b8051b40773e7c9d37f07fa9fff8364fd70b54fe25931d"
# What stands before a function: a return, a jump, a call that does not return or a jump table, then
# int3 up to a multiple of 16. Three int3 in a row are proof enough, a float such as 0.4 has two.
FUNCTION_GAP = re.compile(
    rb"(?s)(?:\xcc\xcc|\xc3|\xc2.\0|\xeb.|[\xe8\xe9]....|\xff[\xe0-\xe7]|\xff[\x60-\x67]."
    rb"|\xff[\xa0-\xa7]....|..[\x01-\x2e]\0)(\xcc*)\Z"
)
# FGameData_TableEntry_t. The names of its flags come from the header.
FGAMEDATA = XBE.parent.parent / "Lib" / "Fang2" / "fgamedata.h"
VOCAB_TYPES = ("string", "float", "wide string")
VOCAB_END = len(VOCAB_TYPES)
RANGE_VALUES = struct.pack("<5f", 0.0, 0.0000001, 0.00001, 0.0001, 0.001)  # afDataTable starts so


class Section(NamedTuple):
    va: int
    size: int
    raw: int
    raw_size: int


class Xbe:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.x86 = Cs(CS_ARCH_X86, CS_MODE_32)
        (base,) = struct.unpack_from("<I", data, 0x104)
        count, headers = struct.unpack_from("<II", data, 0x11C)
        self.sections: dict[str, Section] = {}
        for i in range(count):
            _, *fields, name_va = struct.unpack_from("<6I", data, headers - base + i * 0x38)
            name = data[name_va - base :].split(b"\0", 1)[0].decode()
            self.sections[f"{name}@{i}" if name in self.sections else name] = Section(*fields)
        # The code sections come first, then .rdata, .data and the data of the libraries.
        self.code_end = self.sections[".rdata"].va

    def section(self, va: int) -> str | None:
        return next((n for n, s in self.sections.items() if s.va <= va < s.va + s.size), None)

    def read(self, va: int, size: int) -> bytes:
        """Returns the bytes at va, or fewer where the file has no more."""
        name = self.section(va)
        if name is None:
            sys.exit(f"FAIL: {va:#x} is not an address in {XBE.name}. Is it an offset in the file?")
        s = self.sections[name]
        return self.data[s.raw + va - s.va : s.raw + min(va - s.va + size, s.raw_size)]

    def word(self, va: int) -> int | None:
        raw = self.read(va, 4)
        return struct.unpack("<I", raw)[0] if len(raw) == 4 else None

    def find(self, pattern: bytes) -> Iterator[int]:
        for s in self.sections.values():
            for m in re.finditer(b"(?=" + re.escape(pattern) + b")", self.section_bytes(s)):
                yield s.va + m.start()

    def section_bytes(self, s: Section) -> bytes:
        return self.data[s.raw : s.raw + s.raw_size]

    @cached_property
    def jumps(self) -> list[tuple[int, int]]:
        """Address and target of every place whose bytes look like a direct call or a long jump."""
        found = []
        for s in self.sections.values():
            if s.va < self.code_end:
                for m in re.finditer(
                    rb"(?s)(?=(?:[\xe8\xe9]|\x0f[\x80-\x8f])(....))", self.section_bytes(s)
                ):
                    (distance,) = struct.unpack("<i", m[1])
                    found.append((s.va + m.start(), s.va + m.end(1) + distance))
        return found

    @cached_property
    def entries(self) -> set[int]:
        """Addresses that a call, a push or a data word points to."""
        words = (
            w
            for name in (".rdata", ".data")
            for (w,) in struct.iter_unpack("<I", self.section_bytes(self.sections[name]))
        )
        pushes = (
            struct.unpack("<I", m[1])[0]
            for m in re.finditer(rb"(?s)(?=\x68(....))", self.section_bytes(self.sections[".text"]))
        )
        return {target for _, target in self.jumps} | {*words} | {*pushes}

    def function(self, va: int) -> int:
        """Returns the start of the function around va. Functions start at a multiple of 16."""
        name = self.section(va)
        first = self.sections[name].va if name else va
        for start in range(va & ~15, first, -16):
            gap = FUNCTION_GAP.search(self.read(max(first, start - 24), min(start - first, 24)))
            if gap and (gap[1] or start in self.entries):
                return start
        return first

    def function_end(self, va: int) -> int:
        end = (va & ~15) + 16
        while self.section(end) and self.function(end) != end:
            end += 16
        return end

    def instructions(self, va: int, end: int) -> tuple[list[CsInsn], list[int]]:
        """Returns the instructions up to end or to the first jump table, and the jump tables."""
        code, tables = [], []
        while va < min([end, *tables]):
            instruction = next(self.x86.disasm(self.read(va, 16), va, 1), None)
            if instruction is None:
                va += 1
                continue
            code.append(instruction)
            va += instruction.size
            text = f"{instruction.mnemonic} {instruction.op_str}"
            m = re.fullmatch(r"jmp dword ptr \[\w+\*4 \+ (0x\w+)\]", text)
            if m and int(m[1], 16) >= va:
                tables.append(int(m[1], 16))
        return code, sorted(set(tables))

    def instruction_at(self, va: int) -> CsInsn | None:
        """Returns the instruction around the byte at va, read from the start of its function."""
        code, _ = self.instructions(self.function(va), va + 1)
        return code[-1] if code and va < code[-1].address + code[-1].size else None

    def string(self, va: int) -> str | None:
        text = self.read(va, 80).split(b"\0", 1)[0]
        return text.decode() if len(text) > 3 and re.fullmatch(rb"[\n\t -~]+", text) else None

    def note(self, i: CsInsn) -> str:
        """Returns the strings and the floats that the operands of an instruction stand for."""
        notes = []
        for value in numbers(i):
            name = self.section(value)
            if name in (".rdata", ".data"):
                size, form = (8, "<d") if "qword" in i.op_str else (4, "<f")
                raw = self.read(value, size)
                if text := self.string(value):
                    notes.append(repr(text))
                elif "[" in i.op_str and len(raw) == size and (name == ".rdata" or is_float(i)):
                    number = struct.unpack(form, raw)[0]
                    if 0 < abs(number) < 1e-30:
                        continue
                    start = "" if name == ".rdata" else "at the start "
                    notes.append(f"{start}{number:g}")
            elif 0x30000000 < value < 0x50000000 or 0xB0000000 < value < 0xD0000000:
                notes.append(f"{struct.unpack('<f', struct.pack('<I', value))[0]:g}")
        return f"   ; {', '.join(notes)}" if notes else ""

    def line(self, i: CsInsn) -> str:
        return f"{i.address:#x}  {i.mnemonic} {i.op_str}{self.note(i)}"


def numbers(i: CsInsn) -> list[int]:
    return [int(n, 16) for n in re.findall(r"0x[0-9a-f]+", i.op_str)]


def is_float(i: CsInsn) -> bool:
    return i.mnemonic.startswith("f") or i.mnemonic.endswith("ss")


def dis(xbe: Xbe, va: int, size: int | None) -> None:
    if va >= xbe.code_end:
        sys.exit(f"FAIL: {va:#x} is data in {xbe.section(va)}, see float, vocab and refs")
    start = xbe.function(va)
    if va != start:
        print(f"{va:#x} is inside the function {start:#x}")
    if (hit := xbe.instruction_at(va)) and hit.address != va:
        print(f"{va:#x} is inside the instruction at {hit.address:#x}")
        va = hit.address
    code, tables = xbe.instructions(va, va + size if size else xbe.function_end(va))
    while code[-1].mnemonic == "int3":
        code.pop()
    for i in code:
        print(xbe.line(i))
    for table, end in pairwise([*tables, 0]):
        print(f"jump table {table:#x}")
        entry = table
        while entry != end and (target := xbe.word(entry)) and start <= target < tables[0]:
            print(f"  {(entry - table) // 4}: {target:#x}")
            entry += 4


def callers(xbe: Xbe, va: int) -> None:
    places = [address for address, target in xbe.jumps if target == va]
    for place in places:
        i = xbe.instruction_at(place)
        if i and i.address == place:
            print(f"{xbe.line(i)}   in {xbe.function(place):#x}")
        else:
            print(f"{place:#x}  UNSURE: the bytes are a call, the code around it is not")
    print(f"{len(places)} places. Short jumps and calls through a pointer are missing, see refs")


def refs(xbe: Xbe, target: str) -> None:
    if target.startswith("0x"):
        values = [int(target, 16)]
    else:
        text = xbe.find(target.encode() + b"\0")
        values = [va for va in text if va % 4 == 0 or xbe.read(va - 1, 1) == b"\0"]
    if not values:
        sys.exit(f"FAIL: no string {target!r} in {XBE.name}")
    for value in values:
        if value < 0x80:
            sys.exit("FAIL: an offset below 0x80 is one byte in the code, so refs cannot find it")
        print(f"{value:#x}")
        places = 0
        for place in xbe.find(struct.pack("<I", value)):
            i = xbe.instruction_at(place) if place < xbe.code_end else None
            if i and value in numbers(i):
                print(f"  {xbe.line(i)}   in {xbe.function(place):#x}")
            elif xbe.section(value) and place % 4 == 0:
                print(f"  {place:#x}  data in {xbe.section(place)}")
            else:
                continue
            places += 1
        print(f"  {places} places. Code that counts from another address is not in this list")


def show_float(xbe: Xbe, va: int) -> None:
    raw = xbe.read(va, 4)
    if len(raw) < 4:
        sys.exit(f"FAIL: {va:#x} has no value in the file, the game fills it")
    name = xbe.section(va)
    sure = "a constant" if name == ".rdata" else "only the value at the start, see refs for writes"
    print(f"{va:#x} = {struct.unpack('<f', raw)[0]:g} ({raw[::-1].hex()}) in {name}, {sure}")


def vocab(xbe: Xbe, va: int) -> None:
    ranges = next(xbe.find(RANGE_VALUES))
    names = re.findall(
        r"FGAMEDATA_FLAGS_(STRING|FLOAT|CONVERT)_(\w+)\s*=\s*(0x\w+),",
        FGAMEDATA.read_text(encoding="latin-1"),
    )
    offset = column = 0
    while True:
        flags, size, low, high = struct.unpack("<IHBB", xbe.read(va + 8 * column, 8))
        kind = flags & 0xFF
        if kind == VOCAB_END:
            break
        if kind > VOCAB_END or not size:
            sys.exit(
                f"FAIL: {va + 8 * column:#x} is not an entry, so no vocabulary starts at {va:#x}"
            )
        wanted = [
            name
            for group, name, bit in names
            if flags & int(bit, 16) & ~0xFF and (group == "STRING") == (kind != 1)
        ]
        limits = ""
        if {"CLAMP_AND_GO", "CHECK_RANGE_AND_FAIL", "UNIT_FLOAT"} & {*wanted}:
            values = (struct.unpack("<f", xbe.read(ranges + 4 * n, 4))[0] for n in (low, high))
            limits = "  {:g} to {:g}".format(*values)
        print(f"column {column:2}  +{offset:#05x}  {VOCAB_TYPES[kind]} {' '.join(wanted)}{limits}")
        offset += size
        column += 1
    print(f"{column} columns, {offset:#x} bytes")


def main() -> None:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("command", choices=("dis", "callers", "refs", "float", "vocab"))
    parser.add_argument("address", help="hexadecimal, or for refs also a string")
    parser.add_argument("bytes", nargs="?", type=lambda n: int(n, 0), help="only for dis")
    args = parser.parse_args()
    if not XBE.is_file():
        sys.exit(f"FAIL: {XBE} is missing. Copy default.xbe from your own USA Xbox disc to assets/")
    data = XBE.read_bytes()
    if hashlib.sha256(data).hexdigest() != USA_SHA256:
        sys.exit(f"FAIL: {XBE} is not the retail USA build, so its addresses are different ones")
    xbe = Xbe(data)
    if args.command == "refs":
        refs(xbe, args.address)
        return
    va = int(args.address, 16)
    if args.command == "dis":
        dis(xbe, va, args.bytes)
    else:
        {"callers": callers, "float": show_float, "vocab": vocab}[args.command](xbe, va)


if __name__ == "__main__":
    main()
