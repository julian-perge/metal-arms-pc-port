#!/usr/bin/env bash
# Checks every tracked Python file: format, lint, shadowed names and types.
#
#   tools/check_python.sh
#
# The repo has no ruff config on purpose: it would replace the user-level one
# (~/.config/ruff/ruff.toml), which holds the rules. This script adds the Python version and the rule
# that every function has type hints (ANN).
set -uo pipefail
cd "$(dirname "$0")/.."

fail() { echo "FAIL: $*"; exit 1; }
pass() { echo "PASS: $*"; }

command -v uv >/dev/null 2>&1 || fail "uv is not installed"
files="$(git ls-files '*.py')"
# A pytest fixture triggers redefined-outer-name in each test that uses it.
no_tests="$(git ls-files '*.py' ':!*test_*.py')"

uvx ruff format --check --target-version py315 $files || fail "ruff format"
uvx ruff check --target-version py315 --extend-select ANN $files || fail "ruff check"
uvx pylint --disable=all --enable=redefined-outer-name $no_tests || fail "pylint"
# tools/windows_drive.py uses the Windows part of ctypes, so each computer checks for win32.
uvx --with pillow ty check --python-version 3.15 --python-platform win32 $files || fail "ty check"
pass "python"
