# Building ma_win.exe on Windows

Everything here runs in a normal Windows account. No step needs an administrator.
The macOS build is in the README section "Run it on macOS".

## What you need

| | |
|---|---|
| **MSYS2** | [msys2.org](https://www.msys2.org/), installed in `C:\msys64`. For another folder, set the environment variable `MSYS2_ROOT` to it. |
| **Packages** | `git`, and the 32-bit GCC, CMake and Ninja of MSYS2 (the `pacman` line below). |
| **The game** | Your own USA Xbox disc. You need it to play, not to build. |

Open an MSYS2 shell from the Start menu and run:

```bash
pacman -S --needed git mingw-w64-i686-gcc mingw-w64-i686-cmake mingw-w64-i686-ninja
cd "$USERPROFILE"
git clone https://github.com/julian-perge/metal-arms-pc-port.git
```

If `pacman` cannot find a file on the server (error 404), the package list of an older MSYS2 is out of
date. Run `pacman -Syu`, open the shell again, and repeat the line.

## One command

Open PowerShell or the Command Prompt. It starts in your user folder, where the clone is:

```bat
cd metal-arms-pc-port
powershell -ExecutionPolicy Bypass -File build.ps1
```

`-ExecutionPolicy Bypass` is there because Windows does not run script files by default. It counts for
this one command only.

In an MSYS2 shell, `./build.sh` in the repo folder does the same.

The result is `build/windows/ma_win.exe`. The script does three things:

1. It gets the submodule `third_party/XboxXBERecomp` with `git submodule update --init`, if its folder is empty.
2. It configures an optimized 32-bit build with debug information (`cmake -G Ninja`, `RelWithDebInfo`).
3. It compiles and links `ma_win.exe`. The exe needs no DLL of MSYS2. GCC prints a warning about
   `-Wno-pointer-to-int-cast` for each file. It is harmless.

Run it again after you pull changes: it compiles only what changed. After each pull, run
`git submodule update` in an MSYS2 shell in the repo folder. The script does not update a submodule that is already there.

## Start the game

Start `build/windows/ma_win.exe`. The README section "Running the game" says how to add the files of your
disc. The exe also finds `assets/mettlearms_xb.mst` in the repo folder.
