#!/usr/bin/env bash
# Proof that the native macOS build exists, runs the owner's disc data and reads a gamepad.
#
#   tools/check_macos.sh [build|title|level|pad|csv|all|slide]     (default: all)
#
# build  tools/check_shaders.py accepts the compiled shader tables, ./build.sh exits 0, and
#        build/macos/metalarms is a Mach-O 64-bit arm64 executable with no other architecture
#        in it.
# title  The built game starts in the `play` launch mode on assets/ and reaches the title
#        screen or the main menu. The frame goes to <evidence>/title.png.
#        tools/check_mst.py must accept assets/mettlearms_xb.mst first. The modes title, level
#        and pad fail when the game's log has "Switching to Directory Mode".
# level  The game is walked with scripted pad input from the `play` launch mode through the
#        menus into the first campaign level. The game's own log must name the loaded level,
#        the frame must have the draw calls of a 3D scene, and it must be lit. The frame goes
#        to <evidence>/level.png. A direct level load does not count. The largest checkpoint save
#        must leave at least 25 percent room in the checkpoint stream.
# pad    A stick state sent through an SDL virtual gamepad must move Glitch in the level: his
#        world position from the game's log changes while the stick is held, and stays the
#        same in a second run with no input.
# csv    The game loads msgbox.csv at startup, logs its table losedatawarning as the engine sees it
#        after the pointer fix-up (MA_CSV_DUMP), and tools/check_csv.py must find that every field
#        agrees with a parse of the same bytes from the master file.
# slide  A measurement, not part of all. Glitch walks forward for 2 s with the virtual
#        gamepad, the stick is released, and the mode reports the frame rate, the frames in
#        which Glitch was in the air, the stop distance and the surface types under him. It
#        runs the game twice: with FrameRateCap=60 in user-data/ma_win.ini, and with no cap. It fails
#        only when it cannot measure. The numbers go to <evidence>/slide.txt.
#
# MA_CHECK_SIZE=<width>x<height> sets the picture size in user-data/ma_win.ini (default 1280x960).
#
# Evidence goes to $MA_EVIDENCE_DIR, or build/evidence when that is unset. Each mode prints
# PASS or FAIL lines and exits 0 only when every criterion of the mode passed. The checks
# play no sound (MA_MUTE=1). The modes title, level and pad test the binary that is there:
# run the build mode first after a source change.
set -uo pipefail
SELF="$(cd "$(dirname "$0")" >/dev/null && pwd)/$(basename "$0")"
cd "$(dirname "$0")/.."

MODE="${1:-all}"
BIN="build/macos/metalarms"
MST="assets/mettlearms_xb.mst"
EVIDENCE="${MA_EVIDENCE_DIR:-build/evidence}"

fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }

need_macos() {
    [ "$(uname -s)" = "Darwin" ] || fail "host is $(uname -s), this check is for macOS"
    [ "$(uname -m)" = "arm64" ] || fail "host is $(uname -m), this check is for Apple Silicon"
    # A process that Rosetta translates has this kernel value set to 1.
    [ "$(sysctl -n sysctl.proc_translated 2>/dev/null || echo 0)" = "0" ] || fail "this shell runs under Rosetta"
}

need_binary() {
    [ -f "$BIN" ] || fail "no built binary at $BIN"
    local kind archs
    kind="$(file -b "$BIN")"
    case "$kind" in
        "Mach-O 64-bit executable arm64"*) pass "$BIN: $kind" ;;
        *) fail "$BIN is not a Mach-O 64-bit arm64 executable: $kind" ;;
    esac
    [ -x "$BIN" ] || fail "$BIN is not executable"
    archs="$(lipo -archs "$BIN" 2>/dev/null)"
    [ "$archs" = "arm64" ] || fail "$BIN holds the architectures '$archs', expected arm64 only"
    pass "$BIN holds arm64 code only"
}

need_data() {
    [ -f "$MST" ] || fail "$MST is missing (extract your own disc into assets/)"
    pass "$MST is present"
    uv run --quiet --script tools/check_mst.py "$MST" || fail "the engine would not accept $MST"
}

check_build() {
    need_macos
    command -v uv >/dev/null 2>&1 || fail "uv is not installed (the Python tools run through uv)"
    uv run --quiet --script tools/check_shaders.py || fail "a shader table does not match its source"
    mkdir -p build/check
    echo "--- ./build.sh (log: build/check/build.log) ---"
    ./build.sh > build/check/build.log 2>&1
    local rc=$?
    tail -n 12 build/check/build.log
    [ "$rc" -eq 0 ] || fail "./build.sh exited $rc"
    pass "./build.sh exited 0"
    need_binary
    pass "build"
}

run_driver() {
    local mode="$1"
    need_macos
    need_binary
    command -v uv >/dev/null 2>&1 || fail "uv is not installed (the Python tools run through uv)"
    need_data
    mkdir -p "$EVIDENCE"
    uv run --quiet --script tools/macos_drive.py "$mode" --bin "$BIN" --stage "build/check/$mode" --evidence "$EVIDENCE"
    local rc=$?
    [ "$rc" -eq 0 ] || fail "$mode (driver exited $rc)"
    pass "$mode"
}

case "$MODE" in
    build) check_build ;;
    title|level|pad|csv|slide) run_driver "$MODE" ;;
    all)
        rc=0
        for m in build title level pad csv; do
            echo "=== tools/check_macos.sh $m ==="
            ( "$SELF" "$m" ) || rc=1
            echo
        done
        if [ "$rc" -eq 0 ]; then echo "ALL PASS"; else echo "SOME CHECKS FAILED"; fi
        exit "$rc"
        ;;
    *) echo "usage: tools/check_macos.sh [build|title|level|pad|csv|all|slide]" >&2; exit 2 ;;
esac
