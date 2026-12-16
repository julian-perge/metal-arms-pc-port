#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = ["pefile"]
# ///
"""Check, package and publish a Windows release of this port: one zip and SHA256SUMS.txt.

    release.py check <zip>
    release.py package <version> [--exe <exe>]
    release.py publish <version> [--dry-run] [--draft]

Run it with uv. One release is one command:

    uv run tools/release/release.py publish R161-jp.1

<version> is the text of MA_PORT_ROUND in App/ma/win/main_win.cpp. It is also the tag.

check    Checks a zip that exists, and SHA256SUMS.txt beside it.
package  Builds the optimized ma_win.exe in build/release-windows, or takes --exe, and writes
         dist/MetalArmsPC-<version>/:
           MetalArmsPC-<version>.zip  the stripped ma_win.exe, LICENSE-unbikit.txt and README.txt
           SHA256SUMS.txt             the checksum of the zip
           ma_win_<version>.dbg       the debug information of that exe. It is not published. Keep
                                      it: no later build can resolve a crash address of this one.
           commit.txt                 the commit that the exe was built from
         It checks the zip and publishes nothing.
publish  Refuses a work tree with changes, a HEAD that is not origin/master, a tag or a release
         that exists, and a version without release notes in tools/release/notes/<version>.md. Then
         it runs package, unless dist/ holds the package that package built from HEAD. It checks
         the zip again and makes the GitHub release of HEAD with the zip and SHA256SUMS.txt. GitHub
         makes the tag. --dry-run does all of that except the last step: it prints the gh command.
         --draft leaves the release a draft, to be published on GitHub after a review.

Refused in a zip: a file that is not one of the three above, one of them missing, a game file, and
an exe that is not a 32-bit Windows program, holds debug information or a symbol table, loads a DLL
that Windows does not have, or was built as another version.

The build needs cmake, ninja and the 32-bit mingw-w64 compiler. MA_TOOLS names the folder that holds
bin/i686-w64-mingw32-gcc. The default is C:/msys64/mingw32.
"""

import argparse
import hashlib
import io
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import zipfile
import zlib
from collections import Counter
from pathlib import Path
from typing import NoReturn

import pefile

ROOT = Path(__file__).resolve().parents[2]
DIST = ROOT / "dist"
BUILD = ROOT / "build" / "release-windows"
NOTES = ROOT / "tools" / "release" / "notes"
VERSION_SOURCE = ROOT / "App" / "ma" / "win" / "main_win.cpp"
LICENSE_SOURCE = ROOT / "Lib" / "Bink" / "internal" / "LICENSE-unbikit.md"

NAME = "MetalArmsPC"
EXE = f"{NAME}/ma_win.exe"
LICENSE = f"{NAME}/LICENSE-unbikit.txt"
README = f"{NAME}/README.txt"
SUMS = "SHA256SUMS.txt"

GAME_FILE = re.compile(
    r"\.(mst|xbe|wvs|bik|iso|xiso)$|(^|/)(assets|movies|user-data|saves|profile-[^/]*)(/|$)",
    re.IGNORECASE,
)

# The DLLs that ma_win.exe loads. Each one is a part of Windows. The release has no other DLL, so
# an exe that asks for one, such as libstdc++-6.dll, does not start on a player's PC.
WINDOWS_DLLS = {
    "comdlg32.dll",
    "d3d8.dll",
    "dinput8.dll",
    "dsound.dll",
    "gdi32.dll",
    "kernel32.dll",
    "msvcrt.dll",
    "ole32.dll",
    "shell32.dll",
    "user32.dll",
    "winmm.dll",
    "ws2_32.dll",
}

PLAYER_README = """\
Metal Arms: Glitch in the System - PC port, {version}

You need your own Xbox disc of the game, USA release, as a disc image (.iso or .xiso).
This package holds no game data.

Start
  1. Unzip the MetalArmsPC folder to a place where you can write, not Program Files.
  2. Start ma_win.exe and press "Extract from ISO..." to read the game out of your disc image.
     If you have the disc contents already, put them in a folder named assets beside
     ma_win.exe, so that assets\\mettlearms_xb.mst exists.
  3. Press Start.

Update from an older version
  Unzip over the old folder. Your settings and saves stay. Profiles and an ma_win.ini that an
  older version kept beside ma_win.exe move into user-data at the first start.

Settings and saves
  user-data\\ma_win.ini   settings
  user-data\\saves        profiles

Report a problem
  1. Press "Start Dev" in the launcher and play until it happens again.
  2. Quit, and attach ma_win_log.txt from this folder to an issue at
     https://github.com/julian-perge/metal-arms-pc-port/issues
  3. Name the version: {version}.

PAL and European discs are not supported yet.
The movie decoder is ported from unbikit, see LICENSE-unbikit.txt.
"""


def refuse(why: str) -> NoReturn:
    sys.exit(f"refused: {why}")


def tool(name: str) -> str:
    """Returns the full path of a program on PATH."""
    return shutil.which(name) or refuse(f"{name} is not installed")


def mingw_folder() -> Path:
    return Path(os.environ.get("MA_TOOLS") or "C:/msys64/mingw32")


def mingw_tool(name: str) -> str:
    """Returns a tool of the 32-bit compiler. MSYS2 has some of them without the prefix."""
    folder = mingw_folder() / "bin"
    for candidate in (f"i686-w64-mingw32-{name}", name):
        if found := shutil.which(candidate, path=folder):
            return found
    refuse(f"no 32-bit mingw-w64 {name} in {folder}: install it, or set MA_TOOLS")


def run(*command: str | Path, env: dict[str, str] | None = None) -> None:
    """Runs a command in the repo root and refuses when it fails."""
    if subprocess.run(command, cwd=ROOT, env=env, check=False).returncode != 0:
        refuse(f"{shlex.join(map(str, command))} failed")


def git(*arguments: str) -> str:
    result = subprocess.run(
        [tool("git"), *arguments], cwd=ROOT, capture_output=True, text=True, check=False
    )
    if result.returncode != 0:
        refuse(f"git {shlex.join(arguments)} failed: {result.stderr.strip()}")
    return result.stdout.strip()


def has_changes() -> bool:
    return bool(git("status", "--porcelain", "--untracked-files=no"))


def check_version(version: str) -> None:
    source = VERSION_SOURCE.read_text(encoding="utf-8", errors="replace")
    found = re.search(r'^#define\s+MA_PORT_ROUND\s+"([^"]+)"', source, re.MULTILINE)
    port_round = found.group(1) if found else "missing"
    if version != port_round:
        refuse(f"version {version} is not MA_PORT_ROUND, which is {port_round} in main_win.cpp")


def package_folder(version: str) -> Path:
    return DIST / f"{NAME}-{version}"


def package_zip(version: str) -> Path:
    return package_folder(version) / f"{NAME}-{version}.zip"


# Each function named *_refusals returns its refusals, one line each.


def file_refusals(names: list[str]) -> list[str]:
    got, want = Counter(names), Counter([EXE, LICENSE, README])
    refusals = [
        f"{name} is a game file" if GAME_FILE.search(name) else f"{name} is not part of a release"
        for name in sorted(got - want)
    ]
    return refusals + [f"{name} is missing" for name in sorted(want - got)]


def has_debug_information(pe: pefile.PE, exe: bytes) -> bool:
    """Looks for DWARF sections. A name of more than 8 characters is /<offset in a string table>."""
    table = pe.FILE_HEADER.PointerToSymbolTable + 18 * pe.FILE_HEADER.NumberOfSymbols
    for section in pe.sections:
        name = section.Name.rstrip(b"\0")
        if name.startswith(b"/"):
            name = exe[table + int(name[1:]) :].split(b"\0", 1)[0]
        if name.startswith((b".debug", b".zdebug")):
            return True
    return False


def exe_refusals(exe: bytes, version: str) -> list[str]:
    try:
        pe = pefile.PE(data=exe, fast_load=True)
    except pefile.PEFormatError as error:
        return [f"ma_win.exe is not a Windows program: {error}"]
    if pe.FILE_HEADER.Machine != pefile.MACHINE_TYPE["IMAGE_FILE_MACHINE_I386"]:
        return ["ma_win.exe is not a 32-bit x86 program"]
    pe.parse_data_directories(
        directories=[
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
            pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"],
        ]
    )
    refusals = []
    if has_debug_information(pe, exe):
        refusals.append("ma_win.exe holds debug information (DWARF): it is not stripped")
    if pe.FILE_HEADER.NumberOfSymbols:
        refusals.append("ma_win.exe holds a symbol table: it is not stripped")
    imports = [
        *getattr(pe, "DIRECTORY_ENTRY_IMPORT", []),
        *getattr(pe, "DIRECTORY_ENTRY_DELAY_IMPORT", []),
    ]
    refusals += [
        f"ma_win.exe loads {dll}, which is not in WINDOWS_DLLS of release.py"
        for dll in sorted({entry.dll.decode() for entry in imports})
        if dll.lower() not in WINDOWS_DLLS
    ]
    if f"{version}\0".encode() not in exe:
        refusals.append(f"ma_win.exe was not built as {version}")
    return refusals


def verdict(passed: str, refusals: list[str]) -> list[str]:
    """Prints PASS for a check that refused nothing, or a FAIL line for each refusal."""
    for refusal in refusals:
        print(f"FAIL: {refusal}")
    if not refusals:
        print(f"PASS: {passed}")
    return refusals


def check_zip(zip_path: Path) -> None:
    version = re.fullmatch(rf"{NAME}-(.+)\.zip", zip_path.name)
    if not version:
        refuse(f"{zip_path} is not named {NAME}-<version>.zip")
    print(f"== {zip_path.name}")
    try:
        with zipfile.ZipFile(zip_path) as zipped:
            names = zipped.namelist()
            exe = zipped.read(EXE) if EXE in names else None
    except (OSError, zipfile.BadZipFile, zlib.error) as error:
        refuse(f"{zip_path} cannot be read: {error}")
    failed = verdict("the zip holds the files of a release and no other", file_refusals(names))
    if exe is not None:
        passed = f"ma_win.exe is {version[1]}, 32-bit, stripped, and loads only DLLs of Windows"
        failed += verdict(passed, exe_refusals(exe, version[1]))
    if failed:
        refuse("see the FAIL lines above")


def sha256sums(zip_path: Path) -> str:
    """Returns the text of SHA256SUMS.txt, which "sha256sum -c" reads."""
    with zip_path.open("rb") as file:
        return f"{hashlib.file_digest(file, 'sha256').hexdigest()}  {zip_path.name}\n"


def check_sums(zip_path: Path) -> None:
    sums = zip_path.parent / SUMS
    if not sums.is_file():
        refuse(f"no {SUMS} beside {zip_path.name}")
    if sums.read_text(encoding="utf-8") != sha256sums(zip_path):
        refuse(f"{SUMS} does not match {zip_path.name}")
    print(f"PASS: {SUMS} matches the zip")


def build_exe() -> Path:
    """Builds ma_win.exe from scratch, optimized and with debug information."""
    print("== optimized build in build/release-windows")
    cmake = tool("cmake")
    tool("ninja")
    mingw_tool("g++")
    # The compiler flag variables of the shell are removed, so that each release is built the same.
    flags = ("CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS")
    env = {name: value for name, value in os.environ.items() if name not in flags}
    env["MA_TOOLS"] = mingw_folder().as_posix()
    env["PATH"] = os.pathsep.join([str(mingw_folder() / "bin"), os.environ["PATH"]])
    configure = ["-DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake", "-DMA_WINGC=ON"]
    # RelWithDebInfo is -O2 -g -DNDEBUG.
    configure += ["-DCMAKE_BUILD_TYPE=RelWithDebInfo"]
    run(cmake, "--fresh", "-S", ROOT, "-B", BUILD, "-G", "Ninja", *configure, env=env)
    run(cmake, "--build", BUILD, "--clean-first", "--target", "ma_win", env=env)
    return BUILD / "ma_win.exe"


def package(version: str, given_exe: Path | None) -> None:
    check_version(version)
    folder, zip_path = package_folder(version), package_zip(version)
    if (folder / "published.txt").is_file():
        refuse(
            f"{version} is published, and {folder.relative_to(ROOT)}/ holds the only .dbg of it: "
            "raise MA_PORT_ROUND"
        )
    if given_exe:
        commit = f"unknown, the exe was given: {given_exe}"
    else:
        commit = git("rev-parse", "HEAD") + (" with changes" if has_changes() else "")
    exe = given_exe or build_exe()
    try:
        content = exe.read_bytes()
        debug = has_debug_information(pefile.PE(data=content, fast_load=True), content)
    except (OSError, pefile.PEFormatError) as error:
        refuse(f"{exe} is not a Windows program: {error}")
    if not debug:
        refuse(f"{exe} has no debug information, so the release would have no .dbg: build with -g")

    folder.mkdir(parents=True, exist_ok=True)
    # publish trusts commit.txt, so it goes first and comes back last.
    for stale in (folder / "commit.txt", folder / SUMS, zip_path):
        stale.unlink(missing_ok=True)
    run(mingw_tool("objcopy"), "--only-keep-debug", exe, folder / f"ma_win_{version}.dbg")
    with tempfile.TemporaryDirectory() as temporary:
        stripped = Path(temporary) / "ma_win.exe"
        run(mingw_tool("strip"), "--strip-all", "-o", stripped, exe)
        with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zipped:
            zipped.write(stripped, EXE)
            zipped.write(LICENSE_SOURCE, LICENSE)
            readme = PLAYER_README.format(version=version).replace("\n", "\r\n")
            zipped.writestr(README, readme)
    check_zip(zip_path)
    (folder / SUMS).write_text(sha256sums(zip_path), encoding="utf-8", newline="\n")
    (folder / "commit.txt").write_text(f"{commit}\n", encoding="utf-8")
    print(f"wrote {folder.relative_to(ROOT)}/ from commit {commit}")


def release_commit(version: str) -> str:
    """Returns HEAD, after the checks that it is the commit to release."""
    check_version(version)
    if has_changes():
        refuse("the work tree has changes")
    git("fetch", "-q", "origin")
    head = git("rev-parse", "HEAD")
    if head != git("rev-parse", "origin/master"):
        refuse("HEAD is not origin/master")
    # A clone without every tag of origin can miss the tag, so origin is asked too.
    if git("tag", "--list", version) or git(
        "ls-remote", "--tags", "origin", f"refs/tags/{version}"
    ):
        refuse(f"tag {version} already exists")
    return head


def publish(version: str, dry_run: bool, draft: bool) -> None:
    head = release_commit(version)
    notes = NOTES / f"{version}.md"
    if not notes.is_file():
        refuse(f"no release notes in {notes.relative_to(ROOT)}")
    gh = tool("gh")
    origin = git("remote", "get-url", "origin")
    repo = re.sub(r"^(git@github\.com:|https://github\.com/)|\.git$", "", origin)
    # A draft release has no tag yet, so the tag check of release_commit does not see it.
    found = subprocess.run(
        [gh, "release", "view", version, "--repo", repo],
        capture_output=True,
        text=True,
        check=False,
    )
    if found.returncode == 0:
        refuse(f"a release {version} exists, maybe a draft: delete it on GitHub or raise the round")
    if "not found" not in found.stderr:
        refuse(f"gh release view {version} failed: {found.stderr.strip()}")

    folder, zip_path = package_folder(version), package_zip(version)
    made_from = folder / "commit.txt"
    if made_from.is_file() and made_from.read_text(encoding="utf-8").strip() == head:
        print(f"== {folder.relative_to(ROOT)}/ was built from HEAD, so nothing is built")
        check_zip(zip_path)
    else:
        package(version, None)
    check_sums(zip_path)

    create = [gh, "release", "create", version, "--repo", repo, "--target", head]
    create += ["--title", version, "--notes-file", str(notes), str(zip_path), str(folder / SUMS)]
    if draft:
        create.append("--draft")
    print(("would run: " if dry_run else "$ ") + shlex.join(create))
    if dry_run:
        print("dry run: no release and no tag")
        return
    run(*create)
    (folder / "published.txt").write_text(f"{head}\n", encoding="utf-8")
    print(f"{'draft' if draft else 'published'}: https://github.com/{repo}/releases")
    print(f"keep {folder.relative_to(ROOT)}/ma_win_{version}.dbg: crash addresses need it")


def main() -> None:
    # The output of cmake and gh goes to the same place, so the lines of this script must not wait.
    if isinstance(sys.stdout, io.TextIOWrapper):
        sys.stdout.reconfigure(line_buffering=True)
    if len(sys.argv) == 1:
        sys.exit(__doc__)
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    commands = parser.add_subparsers(dest="command", required=True)
    check = commands.add_parser("check")
    check.add_argument("zip", type=Path)
    pack = commands.add_parser("package")
    pack.add_argument("version")
    pack.add_argument("--exe", type=Path)
    pub = commands.add_parser("publish")
    pub.add_argument("version")
    pub.add_argument("--dry-run", action="store_true")
    pub.add_argument("--draft", action="store_true")
    arguments = parser.parse_args()
    match arguments.command:
        case "check":
            check_zip(arguments.zip)
            check_sums(arguments.zip)
        case "package":
            package(arguments.version, arguments.exe and arguments.exe.resolve())
        case "publish":
            publish(arguments.version, arguments.dry_run, arguments.draft)


if __name__ == "__main__":
    main()
