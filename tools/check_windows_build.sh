#!/usr/bin/env bash
# Proof that the 32-bit Windows build still compiles and links.
#
#   tools/check_windows_build.sh
#
# Cross-compiles ma_win.exe with i686 mingw-w64 twice: with no optimization in build/check-windows, and
# as RelWithDebInfo, the build type of a release, in build/check-windows-release. It passes only when
# `file` reports a PE32 executable for Intel 80386 for both. It proves compile and link only: the exes
# are not run (tools/check_windows_title.sh does that).
#
# MA_TOOLS names the folder that holds bin/i686-w64-mingw32-gcc and g++. When it is unset, the script
# uses the Homebrew mingw-w64 (`brew install mingw-w64`).
#
# tools/check_shaders.py must accept the compiled shader tables first.
set -uo pipefail
cd "$(dirname "$0")/.."

fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }

command -v uv >/dev/null 2>&1 || fail "uv is not installed (the Python tools run through uv)"
uv run --quiet --script tools/check_shaders.py || fail "a shader table does not match its source"

TOOLS="${MA_TOOLS:-}"
if [ -z "$TOOLS" ]; then
    command -v brew >/dev/null 2>&1 || fail "MA_TOOLS is unset and Homebrew is not installed"
    TOOLS="$(brew --prefix mingw-w64 2>/dev/null)/toolchain-i686"
fi
[ -x "$TOOLS/bin/i686-w64-mingw32-g++" ] || fail "no i686-w64-mingw32-g++ in $TOOLS/bin (set MA_TOOLS, or run: brew install mingw-w64)"
pass "compiler: $("$TOOLS/bin/i686-w64-mingw32-g++" --version | head -n 1)"

GEN=()
command -v ninja >/dev/null 2>&1 && GEN=(-G Ninja)

# A shell that exports CFLAGS with macOS include folders makes the mingw headers collide with
# the macOS ones, so the compiler flag variables are removed for this build.
run() { env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS MA_TOOLS="$TOOLS" "$@"; }

# build_exe <build folder> [cmake argument...]
build_exe() {
    local build="$1" rc exe kind
    shift
    [ ! -d "$build" ] || find "$build" -mindepth 1 -maxdepth 1 \
        ! -iname user-data ! -iname saves ! -iname 'profile-*' ! -iname ma_win.ini -exec rm -rf {} +
    mkdir -p "$build"

    echo "--- configure (log: $build/configure.log) ---"
    run cmake -S . -B "$build" ${GEN[@]+"${GEN[@]}"} -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake -DMA_WINGC=ON "$@" > "$build/configure.log" 2>&1
    rc=$?
    tail -n 4 "$build/configure.log"
    [ "$rc" -eq 0 ] || fail "cmake configure exited $rc"

    echo "--- build (log: $build/build.log) ---"
    run cmake --build "$build" -j "$(getconf _NPROCESSORS_ONLN)" > "$build/build.log" 2>&1
    rc=$?
    if [ "$rc" -ne 0 ]; then
        grep -n -E "error|FAILED|undefined reference" "$build/build.log" | head -n 40
        fail "cmake --build $build exited $rc"
    fi
    tail -n 1 "$build/build.log"

    exe="$build/ma_win.exe"
    [ -f "$exe" ] || fail "no $exe after the build"
    kind="$(file -b "$exe")"
    case "$kind" in
        # Newer releases of `file` print "Intel i386" for the same machine type.
        PE32\ executable*Intel\ 80386*|PE32\ executable*Intel\ i386*) pass "$exe: $kind" ;;
        *) fail "$exe is not a PE32 executable for Intel 80386: $kind" ;;
    esac
}

build_exe build/check-windows
build_exe build/check-windows-release -DCMAKE_BUILD_TYPE=RelWithDebInfo
pass "Windows build compiles and links, with no optimization and as RelWithDebInfo (not run)"
