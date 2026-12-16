#!/usr/bin/env bash
# Builds the game for this computer: build/macos/metalarms on an Apple Silicon Mac, and
# build/windows/ma_win.exe in an MSYS2 shell on Windows (docs/building.md).
#
#   ./build.sh
#   ./build.sh <target>...    builds other targets of CMakeLists.txt on Windows, such as pad_check
#
# macOS needs Apple clang, and from Homebrew: cmake ninja meson glslang sdl3 vulkan-headers
# vulkan-loader molten-vk. The first run downloads and builds DXVK (tools/macos_dxvk.sh).
set -euo pipefail
cd "$(dirname "$0")"

# The compiler flag variables of the shell are removed, so that the build is the same in each shell.
run() { env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS "$@"; }

build_windows() {
    local build="build/windows" tool
    # GCC finds its DLLs through PATH, so /mingw32/bin comes first. /ucrt64/bin comes last, for a
    # cmake and a ninja that are installed only there.
    PATH="/mingw32/bin:$PATH:/ucrt64/bin"
    for tool in /mingw32/bin/g++ cmake ninja git; do
        command -v "$tool" >/dev/null && continue
        echo "build.sh: $tool is not installed. Run this in an MSYS2 shell:" >&2
        echo "  pacman -S --needed git mingw-w64-i686-gcc mingw-w64-i686-cmake mingw-w64-i686-ninja" >&2
        exit 1
    done
    [ -f third_party/XboxXBERecomp/runtime/bridge/CMakeLists.txt ] || git submodule update --init
    run cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake -DMA_TOOLS="$(cygpath -m /mingw32)" \
        -DCMAKE_C_FLAGS=-w -DCMAKE_CXX_FLAGS=-w  # the 2003 code gives 1 MB of warnings
    run cmake --build "$build" --target "${@:-ma_win}"
    [ "$#" -gt 0 ] || file "$build/ma_win.exe"
}

case "$(uname -s) $(uname -m)" in
    "Darwin arm64") ;;
    MINGW*|MSYS*) build_windows "$@"; exit ;;
    *)
        echo "build.sh runs on an Apple Silicon Mac and in MSYS2 on Windows. This host is $(uname -s) $(uname -m)." >&2
        exit 1
        ;;
esac

BUILD="build/macos"
./tools/macos_dxvk.sh
run cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DMA_DXVK_ROOT="${MA_DEPS_DIR:-$PWD/build/deps}/dxvk-install"
run cmake --build "$BUILD" --target metalarms
file "$BUILD/metalarms"
