#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.15"
# dependencies = ["pefile", "pytest"]
# ///
"""Tests of release.py. Run them with: uv run tools/release/test_release.py.

They run the real script in a small git repo whose origin is a folder, with the real 32-bit compiler
and a fake gh that only writes down its arguments. Nothing here reaches GitHub.
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile
from dataclasses import dataclass
from pathlib import Path

import pefile
import pytest

TOOLS = Path(__file__).resolve().parent
SOURCE = TOOLS.parents[1]
MINGW = Path(os.environ.get("MA_TOOLS") or "C:/msys64/mingw32") / "bin"
VERSION = "R7-jp.1"
EXE = "ma_win.exe"
PACKAGE = f"dist/MetalArmsPC-{VERSION}"
ZIP = f"{PACKAGE}/MetalArmsPC-{VERSION}.zip"
DBG = f"{PACKAGE}/ma_win_{VERSION}.dbg"
NOTES = f"tools/release/notes/{VERSION}.md"
SLUG = "test-owner/test-game"

GAME = f"""\
#include <cstdio>
#define MA_PORT_ROUND	"{VERSION}"
#ifndef __OPTIMIZE__
#error the release build must be optimized
#endif
const char *volatile file = __FILE__;
int main() {{ puts(MA_PORT_ROUND); }}
"""
CMAKE = """\
cmake_minimum_required(VERSION 3.20)
project(ma CXX)
add_link_options(-static)
add_executable(ma_win App/ma/win/main_win.cpp)
add_custom_command(TARGET ma_win POST_BUILD COMMAND ${CMAKE_COMMAND} -P during_build.cmake
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
"""
DURING_BUILD = """\
if("$ENV{DURING_BUILD}" STREQUAL "edit")
  file(APPEND CMakeLists.txt "# change\\n")
elseif("$ENV{DURING_BUILD}" STREQUAL "new file")
  file(WRITE App/new.h "")
elseif("$ENV{DURING_BUILD}" STREQUAL "commit")
  execute_process(COMMAND git commit -q --allow-empty -m change COMMAND_ERROR_IS_FATAL ANY)
endif()
"""
FAKE_GH = """\
import json, os, subprocess, sys
with open(os.environ["GH_LOG"], "a", encoding="utf-8") as log:
    log.write(json.dumps(sys.argv[1:]) + "\\n")
if sys.argv[1:3] == ["release", "view"] and not os.environ.get("GH_RELEASE_EXISTS"):
    if os.environ.get("DURING_VIEW") == "edit":
        with open("CMakeLists.txt", "a", encoding="utf-8") as file:
            file.write("# change\\n")
    if os.environ.get("DURING_VIEW") == "commit":
        subprocess.run(["git", "commit", "-q", "--allow-empty", "-m", "change"], check=True)
    sys.exit("release not found")
if sys.argv[1:3] == ["release", "create"] and os.environ.get("GH_CREATE_FAILS"):
    sys.exit("HTTP 502")
"""


def mingw(name: str) -> str:
    found = shutil.which(f"i686-w64-mingw32-{name}", path=MINGW) or shutil.which(name, path=MINGW)
    assert found, f"no {name} in {MINGW}"
    return found


@dataclass
class Repo:
    root: Path
    env: dict[str, str]

    def git(self, *arguments: str) -> str:
        return subprocess.run(
            ["git", *arguments],
            cwd=self.root,
            env=self.env,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()

    def commit(self, push: bool = True) -> None:
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", "change")
        if push:
            self.git("push", "-q", "origin", "master")

    def release(self, *arguments: str | Path, **env: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, self.root / "tools/release/release.py", *arguments],
            cwd=self.root,
            env=self.env | env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )

    def refusal(self, *arguments: str | Path, **env: str) -> str:
        result = self.release(*arguments, **env)
        assert result.returncode == 1, result.stdout
        assert "refused: " in result.stdout
        assert "Traceback" not in result.stdout
        assert not [call for call in self.gh_calls() if call[:2] != ["release", "view"]]
        return result.stdout

    def gh_calls(self) -> list[list[str]]:
        log = Path(self.env["GH_LOG"])
        return (
            [json.loads(line) for line in log.read_text("utf-8").splitlines()]
            if log.exists()
            else []
        )


def make_repo(folder: Path, root: Path) -> Repo:
    """Gives a repo in root a fake gh, and an origin in folder behind a GitHub URL."""
    programs = folder / "bin"
    programs.mkdir(parents=True)
    (programs / "fake_gh.py").write_text(FAKE_GH)
    if os.name == "nt":
        (programs / "gh.cmd").write_text(f'@"{sys.executable}" "%~dp0fake_gh.py" %*\r\n')
    else:
        (programs / "gh").write_text(f"#!{sys.executable}\n{FAKE_GH}")
        (programs / "gh").chmod(0o755)
    (folder / "gitconfig").write_text(
        "[user]\nname = Test\nemail = test@example.invalid\n"
        f'[url "{(folder / "origin").as_posix()}"]\n'
        f"insteadOf = https://github.com/{SLUG}\ninsteadOf = git@github.com:{SLUG}\n"
    )
    path = f"{programs}{os.pathsep}{os.environ['PATH']}"
    env = os.environ | {
        "PATH": path,
        "GH_LOG": str(folder / "gh.log"),
        # If the real gh ever ran, it would have no account and no GitHub.
        "GH_CONFIG_DIR": str(folder / "no-gh-config"),
        "GH_TOKEN": "none",
        "GH_HOST": "gh.invalid",
        "GIT_CONFIG_GLOBAL": str(folder / "gitconfig"),
        # git refuses every URL that is not a folder, so a wrong insteadOf cannot reach GitHub.
        "GIT_ALLOW_PROTOCOL": "file",
    }
    found = shutil.which("gh", path=path)
    assert found
    assert Path(found).parent == programs, f"{found} is not the fake gh"
    return Repo(root, env)


@pytest.fixture(scope="session")
def packaged(tmp_path_factory: pytest.TempPathFactory) -> Repo:
    """A repo in which "package" ran. Tests change only a copy of it."""
    folder = tmp_path_factory.mktemp("packaged")
    repo = make_repo(folder, folder / "repo")
    for name in ("cmake/toolchain-mingw-i686.cmake", "Lib/Bink/internal/LICENSE-unbikit.md"):
        (repo.root / name).parent.mkdir(parents=True)
        shutil.copy(SOURCE / name, repo.root / name)
    for name, text in {
        "App/ma/win/main_win.cpp": GAME,
        "CMakeLists.txt": CMAKE,
        "during_build.cmake": DURING_BUILD,
        ".gitignore": "/build/\n/dist/\n",
        NOTES: "What is new\n",
    }.items():
        (repo.root / name).parent.mkdir(parents=True, exist_ok=True)
        (repo.root / name).write_text(text)
    shutil.copy(TOOLS / "release.py", repo.root / "tools/release")
    subprocess.run(["git", "init", "-q", "--bare", folder / "origin.git"], check=True)
    repo.git("init", "-q", "-b", "master")
    repo.git("remote", "add", "origin", f"https://github.com/{SLUG}.git")
    repo.commit()
    result = repo.release("package", VERSION)
    assert result.returncode == 0, result.stdout
    return repo


@pytest.fixture
def repo(packaged: Repo, tmp_path: Path) -> Repo:
    shutil.copytree(packaged.root, tmp_path / "repo")
    shutil.copytree(packaged.root.parent / "origin.git", tmp_path / "origin.git")
    return make_repo(tmp_path, tmp_path / "repo")


def change_zip(path: Path, replace: dict[str, bytes | None], target: Path | None = None) -> Path:
    """Writes the zip again with files added, replaced, or left out where the content is None."""
    with zipfile.ZipFile(path) as zipped:
        files = {name: zipped.read(name) for name in zipped.namelist()} | replace
    with zipfile.ZipFile(target or path, "w") as zipped:
        for name, content in files.items():
            if content is not None:
                zipped.writestr(name, content)
    return target or path


def test_package_holds_the_release_files(packaged: Repo, tmp_path: Path) -> None:
    with zipfile.ZipFile(packaged.root / ZIP) as zipped:
        assert sorted(zipped.namelist()) == ["LICENSE-unbikit.txt", "README.txt", EXE]
        zipped.extractall(tmp_path)
    license_source = packaged.root / "Lib/Bink/internal/LICENSE-unbikit.md"
    assert (tmp_path / "LICENSE-unbikit.txt").read_bytes() == license_source.read_bytes()
    assert VERSION in (tmp_path / "README.txt").read_text()
    if os.name == "nt":
        started = subprocess.run([tmp_path / EXE], capture_output=True, text=True, check=True)
        assert started.stdout.strip() == VERSION


def test_unzip_over_an_old_folder_replaces_the_exe_and_keeps_the_saves(
    packaged: Repo, tmp_path: Path
) -> None:
    old = {
        EXE: b"R161",
        "README.txt": b"R161",
        "ma_win.ini": b"[Video]\r\n",
        "saves/profile-1": b"save",
        "assets/mettlearms_xb.mst": b"disc",
    }
    for name, content in old.items():
        (tmp_path / name).parent.mkdir(exist_ok=True)
        (tmp_path / name).write_bytes(content)
    with zipfile.ZipFile(packaged.root / ZIP) as zipped:
        zipped.extractall(tmp_path)
        new = {name: zipped.read(name) for name in zipped.namelist()}
    files = {
        path.relative_to(tmp_path).as_posix(): path.read_bytes()
        for path in tmp_path.rglob("*")
        if path.is_file()
    }
    assert files == old | new
    assert files[EXE].startswith(b"MZ")


def test_package_exe_holds_no_private_path(packaged: Repo) -> None:
    with zipfile.ZipFile(packaged.root / ZIP) as zipped:
        exe = zipped.read(EXE)
    assert b"\0App/ma/win/main_win.cpp\0" in exe
    assert packaged.root.as_posix().encode() not in exe
    assert str(packaged.root).encode() not in exe


@pytest.mark.parametrize("folder", ["home", "repo"])
@pytest.mark.parametrize("form", ["slash", "backslash", "wide", "msys", "lower case"])
def test_check_refuses_an_exe_with_a_private_path(
    repo: Repo, tmp_path: Path, folder: str, form: str
) -> None:
    home = tmp_path / "home" / "someone"
    source = (home if folder == "home" else repo.root) / "code" / "BotFx.cpp"
    posix = source.as_posix()
    text = {
        "slash": posix.encode(),
        "backslash": posix.replace("/", "\\").encode(),
        "wide": str(source).encode("utf-16-le"),
        "msys": f"/{posix.replace(':', '', 1)}".encode(),
        "lower case": posix.lower().encode(),
    }[form]
    with zipfile.ZipFile(repo.root / ZIP) as zipped:
        exe = zipped.read(EXE)
    change_zip(repo.root / ZIP, {EXE: exe + b"\0" + text + b"\0"})
    output = repo.refusal("check", repo.root / ZIP, USERPROFILE=str(home), HOME=str(home))
    path = (home if folder == "home" else repo.root).as_posix()
    assert [line for line in output.splitlines() if line.startswith("FAIL")] == [
        f"FAIL: ma_win.exe holds the path of your {folder} folder, {path}"
    ]


@pytest.mark.parametrize("change", ["edit", "new file", "commit"])
def test_package_refuses_a_change_during_the_build(repo: Repo, change: str) -> None:
    output = repo.refusal("package", VERSION, DURING_BUILD=change)
    assert "changed during the build" in output


def test_package_writes_the_checksum_and_the_commit(packaged: Repo) -> None:
    digest = hashlib.sha256((packaged.root / ZIP).read_bytes()).hexdigest()
    sums = (packaged.root / PACKAGE / "SHA256SUMS.txt").read_bytes()
    assert sums == f"{digest}  MetalArmsPC-{VERSION}.zip\n".encode()
    commit = (packaged.root / PACKAGE / "commit.txt").read_text().strip()
    assert commit == packaged.git("rev-parse", "HEAD")


def test_dbg_resolves_an_address_of_the_exe(packaged: Repo) -> None:
    exe = packaged.root / "build/release-windows/ma_win.exe"
    symbols = subprocess.run([mingw("nm"), exe], capture_output=True, text=True, check=True).stdout
    address = next(line.split()[0] for line in symbols.splitlines() if line.endswith(" T _main"))
    resolved = subprocess.run(
        [mingw("addr2line"), "-f", "-e", packaged.root / DBG, f"0x{address}"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    assert "main_win.cpp:" in resolved


def test_package_keeps_the_link_time_in_the_exe_and_the_dbg(repo: Repo) -> None:
    exe = shutil.copy(repo.root / "build/release-windows/ma_win.exe", repo.root / "build/given.exe")
    link_time = pefile.PE(exe, fast_load=True).FILE_HEADER.TimeDateStamp
    while int(time.time()) <= link_time:
        time.sleep(0.1)
    result = repo.release("package", VERSION, "--exe", exe)
    assert result.returncode == 0, result.stdout
    with zipfile.ZipFile(repo.root / ZIP) as zipped:
        stripped = pefile.PE(data=zipped.read(EXE), fast_load=True)
    dbg = pefile.PE(repo.root / DBG, fast_load=True)
    assert stripped.FILE_HEADER.TimeDateStamp == link_time
    assert dbg.FILE_HEADER.TimeDateStamp == link_time


def test_check_accepts_the_package_and_neither_command_calls_gh(packaged: Repo) -> None:
    result = packaged.release("check", packaged.root / ZIP)
    assert result.returncode == 0, result.stdout
    assert "FAIL" not in result.stdout
    assert packaged.gh_calls() == []


@pytest.mark.parametrize(
    "name",
    [
        "mettlearms_xb.mst",
        "default.xbe",
        "AD_03i_220$.wvs",
        "xb_loading.BIK",
        "assets/readme.txt",
        "MOVIES/",
        "user-data/ma_win.ini",
        "saves/",
        "profile-1/save.dat",
    ],
)
def test_check_refuses_a_game_file(repo: Repo, name: str) -> None:
    change_zip(repo.root / ZIP, {name: b"data"})
    assert f"FAIL: {name} is a game file" in repo.refusal("check", repo.root / ZIP)


def test_check_refuses_another_file_and_a_missing_one(repo: Repo) -> None:
    license_name = "LICENSE-unbikit.txt"
    change_zip(repo.root / ZIP, {f"ma_win_{VERSION}.dbg": b"", license_name: None})
    output = repo.refusal("check", repo.root / ZIP)
    assert f"FAIL: ma_win_{VERSION}.dbg is not part of a release" in output
    assert f"FAIL: {license_name} is missing" in output


def test_check_refuses_an_exe_that_is_not_stripped(repo: Repo) -> None:
    exe = repo.root / "build/release-windows/ma_win.exe"
    change_zip(repo.root / ZIP, {EXE: exe.read_bytes()})
    output = repo.refusal("check", repo.root / ZIP)
    assert "holds debug information (DWARF)" in output
    assert "holds a symbol table" in output

    subprocess.run([mingw("strip"), "--strip-debug", exe], check=True)
    change_zip(repo.root / ZIP, {EXE: exe.read_bytes()})
    output = repo.refusal("check", repo.root / ZIP)
    assert "holds debug information (DWARF)" not in output
    assert "holds a symbol table" in output


def test_check_refuses_a_dll_that_windows_does_not_have(repo: Repo, tmp_path: Path) -> None:
    (tmp_path / "extra.c").write_text("int extra(void) { return 1; }\n")
    (tmp_path / "main.c").write_text(
        f'int extra(void);\nconst char *volatile round = "{VERSION}";\n'
        "int main(void) { return extra() + !round; }\n"
    )
    for command in ("-shared extra.c -o extra.dll", "main.c extra.dll -s -static-libgcc -o a.exe"):
        subprocess.run([mingw("gcc"), *command.split()], cwd=tmp_path, env=mingw_env(), check=True)
    change_zip(repo.root / ZIP, {EXE: (tmp_path / "a.exe").read_bytes()})
    output = repo.refusal("check", repo.root / ZIP)
    assert [line for line in output.splitlines() if line.startswith("FAIL")] == [
        "FAIL: ma_win.exe loads extra.dll, which is not in WINDOWS_DLLS of release.py"
    ]


def mingw_env() -> dict[str, str]:
    return os.environ | {"PATH": f"{MINGW}{os.pathsep}{os.environ['PATH']}"}


def test_check_refuses_an_exe_of_another_kind(repo: Repo) -> None:
    with zipfile.ZipFile(repo.root / ZIP) as zipped:
        exe = bytearray(zipped.read(EXE))
    pe = int.from_bytes(exe[60:64], "little")
    exe[pe + 4 : pe + 6] = b"\x64\x86"
    change_zip(repo.root / ZIP, {EXE: bytes(exe)})
    assert "is not a 32-bit x86 program" in repo.refusal("check", repo.root / ZIP)
    change_zip(repo.root / ZIP, {EXE: b"text"})
    assert "is not a Windows program" in repo.refusal("check", repo.root / ZIP)


def test_check_refuses_an_exe_of_another_version(repo: Repo) -> None:
    other = change_zip(repo.root / ZIP, {}, repo.root / PACKAGE / "MetalArmsPC-R8.zip")
    assert "ma_win.exe was not built as R8" in repo.refusal("check", other)


def test_check_refuses_a_wrong_or_missing_checksum(repo: Repo) -> None:
    sums = repo.root / PACKAGE / "SHA256SUMS.txt"
    sums.write_text("0" * 64 + f"  MetalArmsPC-{VERSION}.zip\n")
    assert "SHA256SUMS.txt does not match" in repo.refusal("check", repo.root / ZIP)
    sums.unlink()
    assert "no SHA256SUMS.txt" in repo.refusal("check", repo.root / ZIP)


@pytest.mark.parametrize("command", ["package", "publish"])
def test_refuses_a_version_that_is_not_the_port_round(repo: Repo, command: str) -> None:
    assert f"is not MA_PORT_ROUND, which is {VERSION}" in repo.refusal(command, "R7")


def test_package_refuses_an_exe_without_debug_information(repo: Repo) -> None:
    exe = repo.root / "build/release-windows/ma_win.exe"
    subprocess.run([mingw("strip"), exe], check=True)
    assert "has no debug information" in repo.refusal("package", VERSION, "--exe", exe)


@pytest.mark.parametrize(
    "url", ["https://github.com/{}.git", "https://github.com/{}", "git@github.com:{}.git"]
)
def test_publish_makes_the_release_from_the_package(repo: Repo, url: str) -> None:
    repo.git("remote", "set-url", "origin", url.format(SLUG))
    result = repo.release("publish", VERSION)
    assert result.returncode == 0, result.stdout
    assert "optimized build" not in result.stdout
    view, create = repo.gh_calls()
    assert view[:3] == ["release", "view", VERSION]
    assert view[3:] == ["--repo", SLUG]
    assert create == [
        *("release", "create", VERSION, "--repo", SLUG),
        *("--target", repo.git("rev-parse", "HEAD")),
        *("--title", VERSION, "--notes-file", str(repo.root / NOTES)),
        *(str(repo.root / ZIP), str(repo.root / PACKAGE / "SHA256SUMS.txt")),
    ]
    # The .dbg in dist is the only one of the published exe.
    before = (repo.root / DBG).read_bytes()
    package = repo.release("package", VERSION)
    assert package.returncode == 1
    assert f"refused: {VERSION} is published" in package.stdout
    assert (repo.root / DBG).read_bytes() == before


def test_publish_refuses_an_origin_that_is_not_on_github(repo: Repo, tmp_path: Path) -> None:
    repo.git("remote", "set-url", "origin", str(tmp_path / "origin.git"))
    assert "not a GitHub repo" in repo.refusal("publish", VERSION)


def test_a_failed_publish_keeps_the_dbg_and_says_how_to_go_on(repo: Repo) -> None:
    before = (repo.root / DBG).read_bytes()
    failed = repo.release("publish", VERSION, GH_CREATE_FAILS="1")
    assert failed.returncode == 1
    assert f"Look at https://github.com/{SLUG}/releases first" in failed.stdout
    # The release can be public, so nothing replaces the .dbg.
    package = repo.release("package", VERSION)
    assert package.returncode == 1
    assert "delete published.txt" in package.stdout
    assert (repo.root / DBG).read_bytes() == before
    # It is not public: publish works again, and so does package without the marker.
    again = repo.release("publish", VERSION)
    assert again.returncode == 0, again.stdout
    assert "optimized build" not in again.stdout
    (repo.root / PACKAGE / "published.txt").unlink()
    package = repo.release("package", VERSION)
    assert package.returncode == 0, package.stdout


def test_publish_refuses_a_dbg_that_is_not_of_the_exe(repo: Repo) -> None:
    dbg = repo.root / DBG
    old = dbg.read_bytes()
    package = repo.release("package", VERSION)
    assert package.returncode == 0, package.stdout
    new = dbg.read_bytes()
    with zipfile.ZipFile(repo.root / ZIP) as zipped:
        exe = zipped.read(EXE)
    for content, refusal in {
        old: "is not from the same build as the exe in the zip",
        exe: "holds no debug information",
        b"": "cannot be read",
    }.items():
        dbg.write_bytes(content)
        assert refusal in repo.refusal("publish", VERSION)
    dbg.unlink()
    assert "is missing" in repo.refusal("publish", VERSION)
    dbg.write_bytes(new)
    result = repo.release("publish", VERSION)
    assert result.returncode == 0, result.stdout


def test_publish_draft_and_dry_run(repo: Repo) -> None:
    result = repo.release("publish", VERSION, "--dry-run")
    assert result.returncode == 0, result.stdout
    assert "would run: " in result.stdout
    assert [call[1] for call in repo.gh_calls()] == ["view"]
    result = repo.release("publish", VERSION, "--draft")
    assert result.returncode == 0, result.stdout
    assert repo.gh_calls()[-1][:2] == ["release", "create"]
    assert "--draft" in repo.gh_calls()[-1]


def test_publish_builds_again_for_a_new_commit_and_for_a_given_exe(repo: Repo) -> None:
    repo.commit()
    result = repo.release("publish", VERSION, "--dry-run")
    assert result.returncode == 0, result.stdout
    assert "optimized build" in result.stdout

    exe = shutil.copy(repo.root / "build/release-windows/ma_win.exe", repo.root / "build/given.exe")
    result = repo.release("package", VERSION, "--exe", exe)
    assert result.returncode == 0, result.stdout
    assert "optimized build" not in result.stdout
    result = repo.release("publish", VERSION, "--dry-run")
    assert result.returncode == 0, result.stdout
    assert "optimized build" in result.stdout


@pytest.mark.parametrize("change", ["edit", "commit"])
def test_publish_refuses_a_change_after_its_first_checks(repo: Repo, change: str) -> None:
    repo.commit()  # without a package of HEAD, publish has to build one
    refusal = repo.refusal("publish", VERSION, DURING_VIEW=change)
    assert "changed after the first checks" in refusal


def test_publish_refuses_a_work_tree_with_changes(repo: Repo) -> None:
    (repo.root / "CMakeLists.txt").write_text(CMAKE + "# change\n")
    assert "the work tree has changes" in repo.refusal("publish", VERSION)


@pytest.mark.parametrize("ignored", [False, True])
def test_publish_refuses_notes_that_are_not_committed(repo: Repo, ignored: bool) -> None:
    (repo.root / NOTES).unlink()
    repo.commit()
    (repo.root / NOTES).parent.mkdir(exist_ok=True)
    (repo.root / NOTES).write_text("Not reviewed\n")
    if ignored:
        (repo.root / ".git/info/exclude").write_text("notes/\n")
    expected = "no release notes" if ignored else "untracked files"
    assert expected in repo.refusal("publish", VERSION)


def test_publish_refuses_a_commit_that_is_not_origin_master(repo: Repo) -> None:
    repo.commit(push=False)
    assert "HEAD is not origin/master" in repo.refusal("publish", VERSION)


@pytest.mark.parametrize("only_on_origin", [False, True])
def test_publish_refuses_a_tag_that_exists(repo: Repo, only_on_origin: bool) -> None:
    repo.git("tag", VERSION)
    if only_on_origin:
        repo.git("push", "-q", "origin", VERSION)
        repo.git("tag", "-d", VERSION)
        repo.git("config", "remote.origin.tagOpt", "--no-tags")
    assert f"tag {VERSION} already exists" in repo.refusal("publish", VERSION)


def test_publish_refuses_a_release_that_exists(repo: Repo) -> None:
    output = repo.refusal("publish", VERSION, GH_RELEASE_EXISTS="1")
    assert f"a release {VERSION} exists" in output


def test_publish_refuses_a_version_without_notes(repo: Repo) -> None:
    (repo.root / NOTES).unlink()
    repo.commit()
    assert "no release notes" in repo.refusal("publish", VERSION)


def test_publish_checks_the_package_again(repo: Repo) -> None:
    change_zip(repo.root / ZIP, {"default.xbe": b"data"})
    assert "default.xbe is a game file" in repo.refusal("publish", VERSION)


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, *sys.argv[1:]]))
