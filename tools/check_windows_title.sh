#!/usr/bin/env bash
# Run in MSYS2 bash on the Windows PC, after tools/check_windows_build.sh.
set -uo pipefail
cd "$(dirname "$0")/.."

EXE="build/check-windows/ma_win.exe"
MST=""
dir="$PWD"
while [ "$dir" != "/" ] && [ -n "$dir" ]; do
  if [ -f "$dir/assets/mettlearms_xb.mst" ]; then MST="$dir/assets/mettlearms_xb.mst"; break; fi
  dir="$(dirname "$dir")"
done
EVIDENCE="${MA_EVIDENCE_DIR:-build/evidence}"

fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }

[ -f "$EXE" ] || fail "no built exe at $EXE (run tools/check_windows_build.sh first)"
pass "$EXE is present"
[ -n "$MST" ] || fail "assets/mettlearms_xb.mst is missing in this folder and in each parent folder (extract your own disc into assets/)"
pass "$MST is present"
command -v uv >/dev/null 2>&1 || fail "uv is not installed (the Python tools run through uv)"
uv run --quiet --script tools/check_mst.py "$MST" || fail "the engine would not accept $MST"
command -v shots-compare >/dev/null 2>&1 || fail "shots-compare is not installed"
mkdir -p "$EVIDENCE"
uv run --quiet --script tools/windows_drive.py title --bin "$EXE" --stage build/check/title-windows --evidence "$EVIDENCE"
rc=$?
[ "$rc" -eq 0 ] || fail "title (driver exited $rc)"
pass "title"
