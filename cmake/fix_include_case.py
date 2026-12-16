#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = []
# ///
"""Rewrite #include "..." targets to the on-disk spelling.

Visual Studio and the CodeWarrior-era build were case-insensitive; GCC is
not, so 'fcamshake.h' does not resolve when the file is FCamShake.h. This
walks each include path and rewrites the quoted target to the real filename,
preserving the original relative form.
"""

import os
import re
import sys
from pathlib import Path

INC = re.compile(rb'#\s*include\s+"([^"]+)"')


def resolve(name: str, incdirs: list[Path]) -> Path | None:
    """Try name, then name.lower(), then case-insensitive search."""
    if Path(name).is_file():
        return Path(name)
    for d in incdirs:
        cand = d / name
        if cand.is_file():
            return cand
    return None


def resolve_ci(target: str, searchdirs: list[Path]) -> tuple[str, Path] | None:
    """Case-insensitively resolve a quoted include target.

    Every path component is matched case-insensitively, not just the basename,
    because the tree also gets *directory* names wrong: the real path is
    App/ma/Ai/AIMain.h but sources write "AI/aimain.h".
    """
    parts = [p for p in target.replace("\\", "/").split("/") if p and p != "."]
    if not parts:
        return None
    for sd in searchdirs:
        cur = sd
        ok = True
        for part in parts:
            cand = cur / part
            if cand.is_dir() or cand.is_file():
                cur = cand
                continue
            low = part.lower()
            match = None
            if cur.is_dir():
                for entry in cur.iterdir():
                    if entry.name.lower() == low:
                        match = entry.name
                        break
            if match is None:
                ok = False
                break
            cur /= match
        if ok and (cur.is_file() or cur.is_dir()):
            # Report the corrected target with the same relative shape. relpath folds a ".." part,
            # Path.relative_to does not.
            fixed = os.path.relpath(cur, sd)
            return fixed.replace(os.sep, "/"), cur
    return None


def process(path: Path, incdirs: list[Path]) -> list[tuple[str, Path | None]]:
    b = path.read_bytes()
    hits: list[tuple[str, Path | None]] = []

    def sub(m: re.Match[bytes]) -> bytes:
        target = m.group(1).decode()
        if resolve(target, incdirs):
            return m.group(0)  # already correct
        r = resolve_ci(target, [path.parent, *incdirs])
        if r and r[0] != target:
            newtarget, realpath = r
            hits.append((target, realpath))
            return b'#include "' + newtarget.encode() + b'"'
        hits.append((target, None))  # genuinely absent
        return m.group(0)

    out = INC.sub(sub, b)
    if out != b:
        path.write_bytes(out)
    return hits


def main(roots: list[Path]) -> None:
    # Every argument is scanned AND searched, so one invocation covers the whole
    # project. An earlier version walked only argv[1] and treated the rest as
    # include dirs, which silently skipped every other tree.
    incdirs = [r for r in roots if r.is_dir()]
    fixed = missing = 0
    for root in roots:
        if not root.is_dir():
            continue
        for dp, _, fns in root.walk():
            for fn in sorted(fns):
                if not fn.endswith((".c", ".cpp", ".h", ".inl")):
                    continue
                p = dp / fn
                for target, real in process(p, incdirs):
                    if real:
                        print(f"  {target}  ->  {real}   ({p})")
                        fixed += 1
                    else:
                        print(f"  MISSING (not a case issue): {target}   ({p})")
                        missing += 1
    print(f"case-fixed: {fixed}   missing: {missing}")


if __name__ == "__main__":
    main([Path(arg) for arg in sys.argv[1:] if arg])
