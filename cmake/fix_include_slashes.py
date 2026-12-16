#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = []
# ///
r"""Convert backslashes to forward slashes in quoted #include targets.

MSVC happily resolved "ai\aicorrosive.h" and "dx\fdx8.h"; GCC treats the
backslash as part of the filename and fails to find anything. Forward slashes
work on every toolchain, and the include paths in CMake are already
slash-separated.
"""

import re
import sys
from pathlib import Path

INC = re.compile(rb'(#\s*include\s+")([^"]*)(")')


def fix(p: Path) -> bool:
    b = p.read_bytes()

    def sub(m: re.Match[bytes]) -> bytes:
        t = m.group(2)
        if b"\\" in t:
            changed_local = t.replace(b"\\", b"/")
            return m.group(1) + changed_local + m.group(3)
        return m.group(0)

    out = INC.sub(sub, b)
    if out != b:
        p.write_bytes(out)
    return out != b


files = 0
for root in filter(None, sys.argv[1:]):
    for dp, _, fns in Path(root).walk():
        for fn in sorted(fns):
            if fn.endswith((".c", ".cpp", ".h", ".inl")) and fix(dp / fn):
                files += 1
print(f"files updated: {files}")
