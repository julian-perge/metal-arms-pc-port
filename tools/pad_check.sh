#!/usr/bin/env bash
# Asks for each button, trigger, stick direction and d-pad direction of your pad, and prints PASS or FAIL for each.
#
#   tools/pad_check.sh [seconds]
#
# Run it in MSYS2 bash on Windows with the pad connected, after the setup in docs/building.md. It starts no game: it
# compiles the DirectInput code of the game into a small program. [seconds] is the wait for each control, 15 by default.
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p build
echo "Building the check (the first time takes a few minutes, log: build/pad-check.log) ..."
./build.sh pad_check > build/pad-check.log 2>&1 || { tail -n 30 build/pad-check.log; echo "FAIL: the build"; exit 1; }
exec build/windows/pad_check.exe "$@"
