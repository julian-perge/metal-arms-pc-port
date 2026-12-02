#!/usr/bin/env bash
# Builds the Direct3D 8 library of the macOS port: DXVK native at a pinned commit, with
# compat/macos/dxvk/macos.patch, for arm64. The result goes to build/deps/dxvk-install
# (or $MA_DEPS_DIR/dxvk-install). The script does nothing when that folder is current.
#
# Needs from Homebrew: meson ninja glslang sdl3 vulkan-headers vulkan-loader molten-vk
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DEPS="${MA_DEPS_DIR:-$ROOT/build/deps}"
PATCH="$ROOT/compat/macos/dxvk/macos.patch"
URL="https://github.com/doitsujin/dxvk.git"
COMMIT="c5a1e6355114b03cea7782f9eb14abd129e218e3"

SRC="$DEPS/dxvk-src"
BLD="$DEPS/dxvk-build"
OUT="$DEPS/dxvk-install"
STAMP="$OUT/.ma-stamp"
WANT="$COMMIT $(shasum -a 256 "$PATCH" | cut -d' ' -f1)"

if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$WANT" ] && [ -f "$OUT/lib/libdxvk_d3d8.dylib" ]; then
  echo "macos_dxvk: $OUT is current"
  exit 0
fi

for tool in git meson ninja glslangValidator patch; do
  command -v "$tool" >/dev/null || { echo "macos_dxvk: $tool is missing (brew install meson ninja glslang)" >&2; exit 1; }
done

rm -rf "$SRC" "$BLD" "$OUT"
mkdir -p "$SRC"
git -C "$SRC" init -q
git -C "$SRC" remote add origin "$URL"
git -C "$SRC" fetch -q --depth 1 origin "$COMMIT"
git -C "$SRC" checkout -q FETCH_HEAD
git -C "$SRC" submodule update -q --init --recursive --depth 1
(cd "$SRC" && patch -s -p1 < "$PATCH")

# A shell that exports CFLAGS with the SDK include folder breaks the build, so these are removed.
env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS meson setup "$BLD" "$SRC" --buildtype=release \
  -Denable_dxgi=false -Denable_d3d10=false -Denable_d3d11=false \
  -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled \
  -Dnative_xcb=disabled -Dnative_wayland=disabled \
  --prefix="$OUT"
env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS ninja -C "$BLD"
env -u CFLAGS -u CXXFLAGS -u CPPFLAGS -u LDFLAGS meson install -C "$BLD" >/dev/null

printf '%s\n' "$WANT" > "$STAMP"
echo "macos_dxvk: built $OUT"
