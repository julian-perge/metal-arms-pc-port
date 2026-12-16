#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = []
# ///
"""Checks a Metal Arms master file (mettlearms_xb.mst) the way the engine reads it at startup.

    uv run tools/check_mst.py [assets/mettlearms_xb.mst]

_ReadMasterDir in Lib/Fang2/ffile.cpp logs "Switching to Directory Mode" and goes on with no error
when the header is not exact, and the game then fails later. The layout is FDataPrjFile_Header_t
and FDataPrjFile_Entry_t in Lib/Fang2/fdata.h. Prints PASS or FAIL lines and exits 0 only when
all pass.
"""

import struct
import sys
import zlib
from pathlib import Path

# FDataPrjFile_Header_t: FVersionHeader_t, 6 counts and offsets, 10 compiler versions, 36 reserved
HEADER = 108
ENTRY = 36  # FDataPrjFile_Entry_t
SUPPORT_ENTRY = 20  # FDataPrjFile_SupportEntry_t
SIGNATURE = b"FANG"  # FVERSION_FILE_SIGNATURE
VERSION = 0x09010800  # FDATA_PRJFILE_XB_VERSION: Xbox and tools flags, 1.8.0
COMPILERS = [
    ("TGA", 0x10),
    ("APE", 0x45),
    ("MTX", 0x15),
    ("CSV", 0x0C),
    ("FNT", 0x0B),
    ("SMA", 0x04),
    ("GT", 0x0C),
    ("WVB", 0x04),
    ("FPR", 0x04),
    ("CAM", 0x01),
]  # header order
ALIGNMENT = 2048  # FDATA_PRJFILE_FILE_ALIGNMENT for Xbox


def main(path: str) -> int:
    data = Path(path).read_bytes()
    bad = []
    if len(data) < HEADER:
        print(f"FAIL: {path} has {len(data)} bytes, less than the {HEADER}-byte header")
        return 1
    if data[:4] != SIGNATURE:
        bad.append(f"signature {data[:4]!r}, expected {SIGNATURE!r}")
    version, size, used, free, support, free_support, data_offset = struct.unpack_from(
        "<7I", data, 4
    )
    if version != VERSION:
        bad.append(f"version 0x{version:08X}, expected 0x{VERSION:08X}")
    for (name, want), got in zip(COMPILERS, struct.unpack_from("<10I", data, 32), strict=True):
        if got != want:
            bad.append(f"{name} compiler version 0x{got:X}, expected 0x{want:X}")
    if size != len(data):
        bad.append(f"the header says {size} bytes, the file has {len(data)}")
    directory_end = HEADER + ENTRY * (used + free) + SUPPORT_ENTRY * (support + free_support)
    if not directory_end <= data_offset <= len(data):
        bad.append(f"data offset {data_offset} is outside {directory_end} to {len(data)}")
        used = 0
    crcs, unaligned = {}, []
    for i in range(used):
        raw, _, _, start, length = struct.unpack_from("<16sHHII", data, HEADER + ENTRY * i)
        name = raw.split(b"\0")[0].decode("latin-1")
        if not name or name != name.lower():
            bad.append(f"entry {i} has the name '{name}', not a lowercase name")
        if start < data_offset or start + length > len(data):
            bad.append(
                f"entry '{name}' spans {start} to {start + length}, "
                f"outside {data_offset} to {len(data)}"
            )
        if start % ALIGNMENT:
            unaligned.append(name)
        crc = zlib.crc32(raw)  # fmath_Crc32( 0, szFilename, 16 ) in _ReadMasterDir
        if crc in crcs:
            bad.append(f"entries '{crcs[crc]}' and '{name}' have the same name CRC 0x{crc:08X}")
        crcs[crc] = name
    for line in bad[:20]:
        print(f"FAIL: {line}")
    if bad:
        return 1
    print(
        f"PASS: {path}: signature, version 0x{VERSION:08X}, "
        f"the {len(COMPILERS)} compiler versions and the size match"
    )
    print(f"PASS: {used} entries lie inside the data, with lowercase names and unique name CRCs")
    if unaligned:
        print(
            f"NOTE: {len(unaligned)} entries do not start on a multiple of {ALIGNMENT}, "
            f"for example {', '.join(unaligned[:5])}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "assets/mettlearms_xb.mst"))
