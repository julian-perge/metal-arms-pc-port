#!/usr/bin/env bash
# Run in MSYS2 bash on the Windows PC, after tools/check_windows_build.sh.
#
#   tools/check_windows_title.sh                 compare the main menu of the -O0 exe with the reference
#   tools/check_windows_title.sh level [exe...]  walk into the first level with each exe (default: both builds)
set -uo pipefail
cd "$(dirname "$0")/.."

fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }

MODE="${1:-title}"
EXES=(build/check-windows/ma_win.exe)
case "$MODE" in
  title) ;;
  level)
    shift
    EXES+=(build/check-windows-release/ma_win.exe)
    [ "$#" -eq 0 ] || EXES=("$@")
    ;;
  *) fail "unknown mode $MODE (title or level)" ;;
esac
MST=""
dir="$PWD"
below=""
while [ "$dir" != "$below" ]; do
  if [ -f "$dir/assets/mettlearms_xb.mst" ]; then MST="$dir/assets/mettlearms_xb.mst"; break; fi
  below="$dir"
  dir="$(dirname "$dir")"
done
EVIDENCE="${MA_EVIDENCE_DIR:-build/evidence}"

for EXE in "${EXES[@]}"; do
  [ -f "$EXE" ] || fail "no built exe at $EXE (run tools/check_windows_build.sh first)"
  pass "$EXE is present"
done
[ -n "$MST" ] || fail "assets/mettlearms_xb.mst is missing in this folder and in each parent folder (extract your own disc into assets/)"
pass "$MST is present"
command -v uv >/dev/null 2>&1 || fail "uv is not installed (the Python tools run through uv)"
uv run --quiet --script tools/check_mst.py "$MST" || fail "the engine would not accept $MST"
[ "$MODE" = level ] || command -v shots-compare >/dev/null 2>&1 || fail "shots-compare is not installed"
mkdir -p "$EVIDENCE"
for EXE in "${EXES[@]}"; do
  STAGE="build/check/title-windows"
  [ "$MODE" = title ] || STAGE="build/check/level-$(basename "$(dirname "$EXE")")"
  echo "--- $MODE: $EXE ---"
  uv run --quiet --script tools/windows_drive.py "$MODE" --bin "$EXE" --stage "$STAGE" --evidence "$EVIDENCE"
  rc=$?
  [ "$rc" -eq 0 ] || fail "$MODE of $EXE (driver exited $rc)"
  pass "$MODE of $EXE"
done
