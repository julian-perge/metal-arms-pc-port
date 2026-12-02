#!/usr/bin/env bash
# Builds the native macOS arm64 game into build/macos/metalarms.
#
#   ./build.sh
#
# Needs Apple clang, and from Homebrew: cmake ninja meson glslang sdl3 vulkan-headers
# vulkan-loader molten-vk. The first run downloads and builds DXVK (tools/macos_dxvk.sh).
# The Windows build does not use this script: see tools/check_windows_build.sh.
set -euo pipefail
cd "$(dirname "$0")"

if [ "$(uname -s)" != "Darwin" ] || [ "$(uname -m)" != "arm64" ]; then
    echo "build.sh builds the native macOS arm64 game. This host is $(uname -s) $(uname -m)." >&2
    exit 1
fi

BUILD="build/macos"
# The compiler flag variables of the shell are removed, so that the build is the same in each shell.
run() { env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS "$@"; }

./tools/macos_dxvk.sh
run cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DMA_DXVK_ROOT="${MA_DEPS_DIR:-$PWD/build/deps}/dxvk-install"
run cmake --build "$BUILD" --target metalarms
file "$BUILD/metalarms"
