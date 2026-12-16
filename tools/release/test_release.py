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
import zipfile
from dataclasses import dataclass
from pathlib import Path

import pytest

TOOLS = Path(__file__).resolve().parent
SOURCE = TOOLS.parents[1]
MINGW = Path(os.environ.get("MA_TOOLS") or "C:/msys64/mingw32") / "bin"
VERSION = "R7-jp.1"
EXE = "MetalArmsPC/ma_win.exe"
PACKAGE = f"dist/MetalArmsPC-{VERSION}"
ZIP = f"{PACKAGE}/MetalArmsPC-{VERSION}.zip"
DBG = f"{PACKAGE}/ma_win_{VERSION}.dbg"
NOTES = f"tools/release/notes/{VERSION}.md"

GAME = f"""\
#include <cstdio>
#define MA_PORT_ROUND	"{VERSION}"
#ifndef __OPTIMIZE__
#error the release build must be optimized
#endif
int main() {{ puts(MA_PORT_ROUND); }}
"""
CMAKE = """\
cmake_minimum_required(VERSION 3.20)
project(ma CXX)
add_link_options(-static)
add_executable(ma_win App/ma/win/main_win.cpp)
"""
FAKE_GH = """\
import json, os, sys
with open(os.environ["GH_LOG"], "a", encoding="utf-8") as log:
    log.write(json.dumps(sys.argv[1:]) + "\\n")
if sys.argv[1:3] == ["release", "view"] and not os.environ.get("GH_RELEASE_EXISTS"):
    sys.exit("release not found")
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
    """Gives a repo in root a fake gh, and an origin in folder that is not on GitHub."""
    programs = folder / "bin"
    programs.mkdir(parents=True)
    (programs / "fake_gh.py").write_text(FAKE_GH)
    if os.name == "nt":
        (programs / "gh.cmd").write_text(f'@"{sys.executable}" "%~dp0fake_gh.py" %*\r\n')
    else:
        (programs / "gh").write_text(f"#!{sys.executable}\n{FAKE_GH}")
        (programs / "gh").chmod(0o755)
    (folder / "gitconfig").write_text("[user]\nname = Test\nemail = test@example.invalid\n")
    path = f"{programs}{os.pathsep}{os.environ['PATH']}"
    env = os.environ | {
        "PATH": path,
        "GH_LOG": str(folder / "gh.log"),
        # If the real gh ever ran, it would have no account and no GitHub.
        "GH_CONFIG_DIR": str(folder / "no-gh-config"),
        "GH_TOKEN": "none",
        "GH_HOST": "gh.invalid",
        "GIT_CONFIG_GLOBAL": str(folder / "gitconfig"),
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
        ".gitignore": "/build/\n/dist/\n",
        NOTES: "What is new\n",
    }.items():
        (repo.root / name).parent.mkdir(parents=True, exist_ok=True)
        (repo.root / name).write_text(text)
    shutil.copy(TOOLS / "release.py", repo.root / "tools/release")
    subprocess.run(["git", "init", "-q", "--bare", folder / "origin.git"], check=True)
    repo.git("init", "-q", "-b", "master")
    repo.git("remote", "add", "origin", str(folder / "origin.git"))
    repo.commit()
    result = repo.release("package", VERSION)
    assert result.returncode == 0, result.stdout
    return repo


@pytest.fixture
def repo(packaged: Repo, tmp_path: Path) -> Repo:
    shutil.copytree(packaged.root, tmp_path / "repo")
    shutil.copytree(packaged.root.parent / "origin.git", tmp_path / "origin.git")
    copy = make_repo(tmp_path, tmp_path / "repo")
    copy.git("remote", "set-url", "origin", str(tmp_path / "origin.git"))
    return copy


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
        assert sorted(zipped.namelist()) == [
            "MetalArmsPC/LICENSE-unbikit.txt",
            "MetalArmsPC/README.txt",
            EXE,
        ]
        zipped.extractall(tmp_path)
    folder = tmp_path / "MetalArmsPC"
    license_source = packaged.root / "Lib/Bink/internal/LICENSE-unbikit.md"
    assert (folder / "LICENSE-unbikit.txt").read_bytes() == license_source.read_bytes()
    assert VERSION in (folder / "README.txt").read_text()
    if os.name == "nt":
        started = subprocess.run([tmp_path / EXE], capture_output=True, text=True, check=True)
        assert started.stdout.strip() == VERSION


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


def test_check_accepts_the_package_and_neither_command_calls_gh(packaged: Repo) -> None:
    result = packaged.release("check", packaged.root / ZIP)
    assert result.returncode == 0, result.stdout
    assert "FAIL" not in result.stdout
    assert packaged.gh_calls() == []


@pytest.mark.parametrize(
    "name",
    [
        "MetalArmsPC/mettlearms_xb.mst",
        "MetalArmsPC/default.xbe",
        "MetalArmsPC/AD_03i_220$.wvs",
        "MetalArmsPC/xb_loading.BIK",
        "MetalArmsPC/assets/readme.txt",
        "MetalArmsPC/MOVIES/",
        "MetalArmsPC/user-data/ma_win.ini",
        "MetalArmsPC/saves/",
        "MetalArmsPC/profile-1/save.dat",
    ],
)
def test_check_refuses_a_game_file(repo: Repo, name: str) -> None:
    change_zip(repo.root / ZIP, {name: b"data"})
    assert f"FAIL: {name} is a game file" in repo.refusal("check", repo.root / ZIP)


def test_check_refuses_another_file_and_a_missing_one(repo: Repo) -> None:
    license_name = "MetalArmsPC/LICENSE-unbikit.txt"
    change_zip(repo.root / ZIP, {f"MetalArmsPC/ma_win_{VERSION}.dbg": b"", license_name: None})
    output = repo.refusal("check", repo.root / ZIP)
    assert f"FAIL: MetalArmsPC/ma_win_{VERSION}.dbg is not part of a release" in output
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


def test_publish_makes_the_release_from_the_package(repo: Repo) -> None:
    result = repo.release("publish", VERSION)
    assert result.returncode == 0, result.stdout
    assert "optimized build" not in result.stdout
    view, create = repo.gh_calls()
    assert view[:3] == ["release", "view", VERSION]
    slug = create[4]
    assert create == [
        *("release", "create", VERSION, "--repo", slug),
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


def test_publish_refuses_a_work_tree_with_changes(repo: Repo) -> None:
    (repo.root / "CMakeLists.txt").write_text(CMAKE + "# change\n")
    assert "the work tree has changes" in repo.refusal("publish", VERSION)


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
    change_zip(repo.root / ZIP, {"MetalArmsPC/default.xbe": b"data"})
    assert "default.xbe is a game file" in repo.refusal("publish", VERSION)


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, *sys.argv[1:]]))
