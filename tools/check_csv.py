#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = []
# ///
"""Compares one CSV table that the game has loaded with a parse of the same file bytes.

    uv run tools/check_csv.py <master file> <file> <table> <game log>

The game logs the table when MA_CSV_DUMP=<file>:<table> is set (_DumpTablesIfAsked in
Lib/Fang2/fgamedata.cpp), read through the pointers that its loader fixed up. This script reads
<file> out of the master file and parses FDataGamFile_Header_t (16 bytes), FDataGamFile_Table_t (16
bytes) and FDataGamFile_Field_t (12 bytes) of Lib/Fang2/fdata.h. The two must agree field by field.
Prints PASS or FAIL lines and exits 0 only when they agree.
"""

import re
import struct
import sys
from pathlib import Path

FIELD_RE = re.compile(
    r"^\[ma\] csv dump table=(\d+) field=(\d+) type=(\d+) len=(\d+) part=(\d+) "
    r"data=([0-9a-f]*)\s*$",
    re.MULTILINE,
)
END_RE = re.compile(r"^\[ma\] csv dump end file=\S+ table=\S+ tables=(\d+)", re.MULTILINE)
TYPES = {0: "string", 1: "float", 2: "wide string"}

# {(table index, field index): (type, string length, data hex)}
type Fields = dict[tuple[int, int], tuple[int, int, str]]


def from_file(mst: bytes, name: str, table: str) -> Fields:
    """Map each field of every table with that key string to its type, length and data."""
    for i in range(struct.unpack_from("<I", mst, 12)[0]):  # FDataPrjFile_Header_t::nNumEntries
        raw, _, _, start, length = struct.unpack_from("<16sHHII", mst, 108 + 36 * i)
        if raw.split(b"\0")[0].decode("latin-1") == name.lower():
            data = mst[start : start + length]
            break
    else:
        raise SystemExit(f"FAIL: the master file has no entry '{name}'")
    fields: Fields = {}
    num_tables, tables = struct.unpack_from("<II", data, 4)
    for t in range(num_tables):
        key, _, num_fields, _, first = struct.unpack_from("<IIHHI", data, tables + 16 * t)
        if data[key : data.index(b"\0", key)].decode("latin-1").lower() != table.lower():
            continue
        for f in range(num_fields):
            kind, value, strlen = struct.unpack_from("<III", data, first + 12 * f)
            raw = (
                struct.pack("<I", value)
                if kind == 1
                else data[value : value + strlen * (2 if kind == 2 else 1)]
            )
            fields[(t, f)] = (kind, strlen, raw.hex())
    return fields


def from_log(text: str) -> Fields:
    fields: Fields = {}
    for m in FIELD_RE.finditer(text):
        key = (int(m.group(1)), int(m.group(2)))
        kind, strlen, _ = fields.get(key, (int(m.group(3)), int(m.group(4)), ""))
        fields[key] = (kind, strlen, fields.get(key, (0, 0, ""))[2] + m.group(6))
    return fields


def main(mst_path: str, name: str, table: str, log_path: str) -> int:
    text = Path(log_path).read_text(encoding="utf-8", errors="replace")
    if not END_RE.search(text):
        print(f"FAIL: the game log has no end line of the dump of {name}")
        return 1
    want, got = from_file(Path(mst_path).read_bytes(), name, table), from_log(text)
    if not want:
        print(f"FAIL: {name} has no table '{table}'")
        return 1
    bad = [key for key in sorted(set(want) | set(got)) if want.get(key) != got.get(key)]
    for t, f in bad[:10]:
        print(
            f"FAIL: table {t} field {f}: the file has {want.get((t, f))}, "
            f"the game has {got.get((t, f))}"
        )
    if bad:
        return 1
    kinds = ", ".join(f"{sum(1 for k, _, _ in want.values() if k == n)} {TYPES[n]}" for n in TYPES)
    print(
        f"PASS: {name} table '{table}': the {len(want)} fields that the game loaded "
        f"agree with the file ({kinds})"
    )
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 5:
        raise SystemExit(__doc__)
    sys.exit(main(*sys.argv[1:]))
