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
# Runs a command with every tracked Python file as an argument.
on_files() { git ls-files -z '*.py' | xargs -0 "$@"; }

# The line length is the one of the user-level config, so that the check also works without it.
on_files uvx ruff format --check --line-length 100 --target-version py315 || fail "ruff format"
on_files uvx ruff check --line-length 100 --target-version py315 --extend-select ANN || fail "ruff check"
# A pytest fixture triggers redefined-outer-name in each test that uses it.
git ls-files -z '*.py' ':!*test_*.py' |
  xargs -0 uvx pylint --disable=all --enable=redefined-outer-name || fail "pylint"
# tools/windows_drive.py uses the Windows part of ctypes, so each computer checks for win32. It also
# imports macos_drive from its own folder.
on_files env -u VIRTUAL_ENV uvx --with pillow --with capstone --with pefile --with pytest ty check --python-version 3.15 --python-platform win32 \
  --extra-search-path tools || fail "ty check"
pass "python"
