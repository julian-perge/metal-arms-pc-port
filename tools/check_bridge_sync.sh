#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

REPO="julian-perge/XboxXBERecomp"
DIR="third_party/bridge"
FILES=(runtime/bridge/bridge.h runtime/bridge/bridge.cpp runtime/bridge/CMakeLists.txt tools/xbe-drive.py)

fail() { echo "FAIL: $*"; exit 1; }
fetch() { gh api -H "Accept: application/vnd.github.raw+json" "repos/$REPO/contents/$1?ref=$2"; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

case "${1:-}" in
    "") ref="$(cat "$DIR/SOURCE")" ;;
    --update) ref="$(gh api "repos/$REPO/commits/${2:?--update needs a ref}" --jq .sha)" ;;
    *) echo "usage: tools/check_bridge_sync.sh [--update <ref>]" >&2; exit 2 ;;
esac

for path in "${FILES[@]}"; do
    fetch "$path" "$ref" > "$tmp/$(basename "$path")" || fail "cannot read $path at $ref"
done

status=0
for path in "${FILES[@]}"; do
    name="$(basename "$path")"
    if [ "${1:-}" = "--update" ]; then
        cp "$tmp/$name" "$DIR/$name"
    elif ! cmp -s "$tmp/$name" "$DIR/$name"; then
        echo "differs: $DIR/$name"
        status=1
    fi
done

if [ "${1:-}" = "--update" ]; then
    echo "$ref" > "$DIR/SOURCE"
    echo "PASS: copied $ref"
    exit 0
fi
[ "$status" -eq 0 ] || fail "third_party/bridge differs from $REPO at $ref"
echo "PASS: third_party/bridge equals $REPO at $ref"
