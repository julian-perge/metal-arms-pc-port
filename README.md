# Metal Arms - Windows port

A Windows build of *Metal Arms: Glitch in the System* (Swingin' Ape, 2003),
rebuilt from the original 1.19.1 source drop (`App`, `Lib`, `Exp`, `Plug`,
`Ref`, `TidBits`) and finished with the fixes the port needed: modern input,
widescreen, portable saves, and a number of gameplay/parity repairs verified
against the retail Xbox build (`default.xbe`).

Current port round: **R161** (`app/ma/win/main_win.cpp`, `MA_PORT_ROUND`).

## What this is (and is not)

- **Single-player campaign, complete.** All levels, checkpoints, saves,
  vendors/EUK upgrades, movies and credits work end to end.
- **Multiplayer works.** The versus modes were sorted out early in the port
  and stay part of it - grab extra pads. Secret chips collected in the
  campaign unlock the locked multiplayer arenas, and beating a level's
  posted time earns its Speed Chip.
- **Retail Xbox data is not included.** This tree compiles to `ma_win.exe`,
  but at runtime it needs the game data from an original Xbox disc. You must
  supply your own copy; nothing retail (`default.xbe`, master file, movies,
  sounds, textures) ships with the repo or any release zip.
- **USA Xbox data is the tested source.** The port is developed and validated
  against the USA Xbox release. PAL/European discs may extract, but their data
  and localization layout differs; they are not supported yet.
- **The source drop is copyrighted.** The code in this repository belongs to
  the game's original authors and publisher. This port exists for personal and
  research use. Do not redistribute the tree or a build that includes the
  leaked source; keep any hosting private.

## Thanks

This port borrows heavily from work other people published. In particular:

- **[Cobblecorn](https://github.com/cobblecorn/metal-arms-pc-port)** - their
  *Metal Arms* PC port was the main cross-port reference. Much of the arena
  handling, checkpoint and collectible repair, retail door/damage property
  work, and HUD/weapon fixes came from their tree, as did the
  `MA_PORT_MOD_API_V1` runtime-profile format; individual commits are named in
  the git log.
- **[RangerXT](https://github.com/RangerXT/metal-arms-pc)** - their parallel
  port supplied the retail-mode/dev gating scheme, the Quit Game row, the
  draw-list pool fix, fog and shader work, retail table layouts, and several
  XBE vocabulary checks.
- **[unbikit](https://github.com/blennies/unbikit)** by **David Hart
  (blennies)** - the MIT/Apache-2.0 Bink 1 decoder that the in-tree movie
  decoder is ported from. Its license ships as `LICENSE-unbikit.txt`.
- **[DJ's Metal Arms Tools](https://github.com/dj0wns/DJs_MA_TOOLs)** by
  **dj0wns**, including the `mst_extract` tool based on original code by
  **Romet** - MST extraction and data inspection used throughout the port.
  **Exavolt**, also by dj0wns, was the reference for the community mod-loader
  and manifest work.
- **Swingin' Ape Studios** and **Vivendi Universal Games** - created and
  published the original game. All game code, data, names and trademarks
  remain theirs.

## Running the game

The exe is portable - it creates mutable data in `user-data/` beside itself and
never writes outside its own folder:

```
MetalArmsPC/
  ma_win.exe          port build (in-tree Bink decoder)
  LICENSE-unbikit.txt  in-tree decoder license
  assets/             your own extracted Xbox disc contents
    mettlearms_xb.mst master file (auto-detected here)
    MOVIES/ ...
  user-data/          writable data (created automatically)
    ma_win.ini        settings
    saves/            profile files (saves/profile-*)
  mods/               optional runtime profiles (add-on data, not in release)
    README.txt
    macmines/         runtime.ini + resources/ + optional media/
    bloodgulch/
  ma_win_log.txt      only when debug logging is enabled
```

First run:

1. Unzip the release (or drop in a locally built `ma_win.exe`). The release
   is self-contained; there are no additional runtime files to install.
2. Launch `ma_win.exe` and use **Extract from ISO...** in the launcher to read
   the game out of your own Xbox disc image (both game-only `.xiso` images and
   full-disc `.iso` images are supported; the extraction also sets the master
   file for you). Use the USA Xbox release - that is the data set the port is
   built and tested against; PAL/European discs are not supported yet. The
   extractor reads the image's `default.xbe` certificate before copying and
   warns if it is not the tested USA release, or if no `default.xbe` is
   present. Alternatively, place your already-extracted disc contents in
   `assets/` so that `mettlearms_xb.mst` sits at its top.
3. Press play. Profiles live in `user-data/saves/profile-*`. At each start,
   the profiles of an older layout (`saves/profile-*` or a flat `profile-*`
   next to the exe) and an old `ma_win.ini` next to the exe move into
   `user-data/`. A file already in `user-data/` is never replaced. A build
   inside the source tree walks up from its exe directory and uses the first
   ancestor `assets/mettlearms_xb.mst`, so the top-level game-data symlink is
   enough.

### Mod profiles (`mods/`)

Mod loading is off by default to keep a clean retail launch. Tick **Enable mod
loading (scan mods/)** in the launcher before pressing Start to scan
`<exe>/mods/` for folders with a Cobblecorn-style `runtime.ini` (`[profile]
api=1`). Each profile can override resources (`.wld`, `.csv`, `.gt`, `.tga`) and
optionally movies/audio under `media/`, and can add multiplayer levels under
`[levels]`. Mac Mines uses the converted PAL/GameCube map and its lightmaps;
Blood Gulch uses the converted Halo BSP with three King-of-the-Hill volumes
(one at each base and one in the center). Mac Mines now carries its converted
GameCube AI graph; Blood Gulch has a generated walkable-floor AI graph. The game loads every valid profile in lexical folder order, merges
their `multi_lvl$.csv` menu rows, and appends the levels after the retail
multiplayer list. With the checkbox off, or with no profiles installed, the
launcher takes the same path as a vanilla launch.

For testing, `-mod <folder>`, `ModRoot=` under `[Paths]`, and the
`MA_PORT_MOD_ROOT` environment variable force a single profile and turn mod
loading on for that run. The checkbox remains the normal user-facing switch and
its value is stored as `[Mods] Enabled`.

`user-data/ma_win.ini` lookup order for the master file: the first ancestor
`assets/mettlearms_xb.mst`
first, then the stored `[Paths] MasterFile`, then the old flat
`<exe>/mettlearms_xb.mst` for installs made before the portable layout.

### Launch modes (command line, case-insensitive, leading `-` or `/` optional)

| Token | Behavior |
|---|---|
| *(none)* | Retail-mode launch dialog (dev rows hidden, no debug log) |
| `play` | Boot straight into the campaign in retail mode |
| `dev` | Development mode: boot-mode chooser, dev menu, dev cheats, Level jump on the launch dialog |
| `autorun` | Development mode, boot straight in (the behavior of the original PC build) |
| `mod <folder>` | Force one runtime profile and enable mod loading for this run (testing; `-mod=...` also works) |

Retail mode writes no log file unless the `MA_LOG` test switch names one (see
"Test switches" below), ignores the dev-only debug options, and starts clean. A VectoredExceptionHandler crash logger is always active and
writes a backtrace next to the exe on a hard crash.

Public releases ship a stripped `ma_win.exe` (about 7 MB; the unstripped build
is 70 MB because of DWARF). Development/test zips are deliberately left unstripped, so a crash address
can be resolved on the spot; only the release packager strips. The debug
information for each shipped build stays beside the zip in `dist/` as
`ma_win_<build>.dbg` (see [tools/release](tools/release/README.md)); binaries are not reproducible, so that file is the only way
back from a crash address:

```
addr2line -f -e ma_win_<build>.dbg 0x<address from the crash log>
```

Stripping does not move code, so addresses in the shipped exe and the `.dbg`
are identical.

### Reporting a problem

The build logs everything it might need; a report without the log usually
cannot be diagnosed. Press **Start Dev** in the launcher (development mode with
logging already on), or run `ma_win.exe dev` and tick **Debug log file** on the
launch dialog. Play until it happens again in one session if you can, then
quit and attach `ma_win_log.txt` from the game folder. Crashes write their own
backtrace next to the exe with no flags. File a GitHub issue rather than a
comment on a download page: issues allow replies and detail, page comments
cannot be replied to. Name the build id printed in the log header (e.g. R161), and
check what version you have first - fixes land continuously.

If startup stops at `_GameInit: FAILED at gameloop.cpp:779`, include the line
immediately above it. That line names the game system that failed; the generic
779 line alone does not identify the cause. A PAL/European disc is not a
supported source yet (see Known gaps).

## Run it on macOS

The same tree builds a native game for Apple Silicon: `build/macos/metalarms`,
one arm64 Mach-O program. It uses no Wine, no Rosetta and no 32-bit code.
Direct3D 8 goes through a native build of DXVK on MoltenVK. The window, the
gamepad and the sound go through SDL3. The build keeps the 32-bit data layout
of the disc files: all game memory lies in one 4 GB address range, and loaded
structures hold 4-byte pointer fields (`FPTR32` in `Lib/Fang2/fang.h`).

Build:

```
git submodule update --init
brew install cmake ninja meson glslang sdl3 vulkan-headers vulkan-loader molten-vk
./build.sh
```

The first build downloads DXVK (commit `c5a1e63`) and builds it in
`build/deps`. The game finds DXVK through an absolute path into `build/deps`,
so keep the build folder.

Run:

1. Extract your own disc so that `mettlearms_xb.mst` is at the top of a folder.
2. Put `metalarms` in a folder of its own, and name the disc folder `assets`
   beside it (a symbolic link works).
3. Start it from that folder with the `play` launch mode: `./metalarms play`.

The checks ran it in a window of 1280x960, set by `user-data/ma_win.ini` beside the
program:

```
[Video]
Width=1280
Height=960
ColorBits=32
Fullscreen=0
```

`tools/check_macos.sh` proves what works. It starts the game on `assets/` in
the repo root, sends pad input through the game's own script hook and through an
SDL virtual gamepad, and reads the frames and the log that the game writes.

`uv run tools/check_mst.py assets/mettlearms_xb.mst` checks the master file the
way the engine reads it, and the game modes of `tools/check_macos.sh` run it
first. The engine does not stop when the header is not exact: it logs
"Switching to Directory Mode" and fails later, and the game modes fail on that line.

| Mode | What it proved on an M2 Pro |
|---|---|
| `build` | `tools/check_shaders.py` passes, `./build.sh` exits 0 and the result is a Mach-O 64-bit arm64 executable. |
| `title` | The game reaches the main menu and draws it with its 3D scene: about 3500 draw calls in the judged frame. |
| `level` | A new game from the menus loads the first campaign level (`WEDMmines01`, "Seal the Mines") and draws it: about 1800 draw calls in the judged frame. |
| `pad` | The left stick of an SDL virtual gamepad moved Glitch more than 35 feet in 3 s. With no input he did not move. |
| `csv` | The 32 fields of the table `losedatawarning` in `msgbox.csv` (1 string, 29 floats, 2 wide strings), as the game holds them after its loader fixed up the pointers, agree with a parse of the same bytes from the master file. |

Not tested on macOS: a real gamepad, the keyboard and the mouse, sound (the
checks run with `MA_MUTE=1` and open no audio device), play past the first
seconds of the first level, saves, multiplayer, fullscreen, mods, and every
launch mode other than `play`.

### Test switches

The checks use these environment switches: `MA_MUTE=1`, `MA_LOG=<file>`,
`MA_CAPTURE_DIR=<folder>` with `MA_CAPTURE_EVERY=<frames>`,
`MA_PAD_SCRIPT=<file>`, `MA_VIRTUAL_PAD=<file>`, `MA_POS_TRACE=1`,
`MA_GROUND_TRACE=1`, `MA_BOT_TRACE=1`, `MA_SOUND_PEAKS=1`,
`MA_SOUND_OUT=<file>`, `MA_LONG_FRAME=<frame>:<ms>`, `MA_LEVEL_WIN=<frame>` and `MA_CSV_DUMP=<file>:<table>`.
`tools/macos_drive.py` describes each one. `MA_CHECK_SIZE=<width>x<height>` sets the picture size that `tools/check_macos.sh` writes to `user-data/ma_win.ini`. `tools/log_patterns.toml` maps the
log lines of `MA_POS_TRACE`, `MA_GROUND_TRACE` and `MA_SOUND_PEAKS` to the
frame rate, the slide and the jump height, and the sound peaks, for the
`log-measure` command.

On Windows, `MA_NO_XINPUT=1` makes DirectInput read an Xbox pad too, and with
`MA_NO_FOCUS=1` the game window takes neither the keyboard nor the mouse from the
program that you use, and what you type there does not reach the game.
`tools/windows_drive.py` sets `MA_NO_FOCUS=1` and `MA_MUTE=1`. For a test that
needs real keys, start it with `MA_NO_FOCUS=0`.

The Windows build reads the same switches except `MA_SOUND_OUT`,
so a test run on Windows can drive the game and read its frames and its log in
the same way. On Windows, `MA_SOUND_PEAKS` logs no line for the output mix.
Two differences on Windows: `MA_VIRTUAL_PAD` adds no gamepad device, because
the state in the file takes the place of the pad of port 0; and
`MA_CAPTURE_DIR` writes no picture while MSAA is on, because a multisampled
back buffer cannot be read.

`tools/check_windows_build.sh` cross-compiles `ma_win.exe` with mingw-w64, on the
Mac or in MSYS2 on the Windows PC. It builds two of them, with no optimization in
`build/check-windows` and as `RelWithDebInfo`, the build type of a release, in
`build/check-windows-release`. It fails when one of them does not compile and link.
It does not run them.

`tools/check_shaders.py` fails when a compiled pixel shader table
(`Lib/Fang2/dx/CompiledPShader*.h`) does not match its `.nvp` or `.psh` source, and
prints the numbers to use. `tools/check_windows_build.sh` and `tools/check_macos.sh build`
run it first.

`tools/check_pads.py` runs in MSYS2 bash on the Windows PC, after
`./build.sh pad_check pad_standin`. It needs no pad: a stand-in `dinput8.dll` sends
the reports of an Xbox One, a DualShock 4, a DualSense, a Switch Pro, a DragonRise
and three unknown pads, and each control has to arrive at the right game input.

`tools/check_windows_title.sh` runs in MSYS2 bash on the Windows PC, after the
build script. It starts `build/check-windows/ma_win.exe` in the `play` launch
mode, waits for the main menu, and saves one frame of at least 1500 draw calls
and the game log to `build/evidence/title-windows.png` and `title-windows.log`. It then
runs `shots-compare diff` on the box of the logo against
`tools/reference/title-windows.png`, and passes when `differing_ratio` is at or
below the limit in `tools/windows_drive.py`. It needs `uv` and `shots-compare`
on PATH.

`tools/check_windows_title.sh level` walks with each of the two exes from the menus
into the first campaign level (`WEDMmines01`), and passes when the log names the level
and a lit frame of it has at least 100 draw calls. The frames and logs go to
`build/evidence/level-check-windows.*` and `level-check-windows-release.*`. Exe paths
after `level` replace the two exes.

`tools/check_python.sh` runs the format, lint and type checks on every Python file.

`MA_BRIDGE=1` starts the bridge on macOS and Windows. It is off without the switch.
`third_party/XboxXBERecomp/tools/xbe-drive.py` can then read the status and the log
of the running game and hold buttons:

```
uv run third_party/XboxXBERecomp/tools/xbe-drive.py press start --frames 600 --until value:main_menu==1
```

The game has no guest memory, so a condition must use one of these named values:
`frame`, `level`, `title_screen`, `main_menu`, `player_x`, `player_y` and `player_z`.

`xbe-drive.py frame OUT` writes the next frame to the file `OUT` as a PNG with the size of
the back buffer. On Windows it ends with an error while MSAA is on.

## Configuration (`user-data/ma_win.ini`)

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[Video]` | `Width` / `Height` / `ColorBits` | 640 / 480 / 32 | Present backbuffer size. The desktop size works too, 4K included, and the launch dialog lists it as "(desktop)". A size that the display cannot show falls back to the desktop size, with a line in the log |
| `[Video]` | `Fullscreen` | 0 | 1 = fullscreen. On Windows only a picture with the desktop size fills the screen, in a window with no frame. A smaller picture opens in a window with a title bar in the centre of the work area, which can be moved, resized and maximized. The picture keeps its resolution and its shape, with black bars where the window has another shape. The game holds the mouse, so press Alt+Tab first to reach the frame of the window |
| `[Video]` | `Display` | 0 | Windows only. The display that the game uses: 0 = the main display of Windows, 1 = the second one, 2 = the third one, and so on. The launch dialog shows the number and the size of each display. A number that is not there uses the main display, with a line in the log |
| `[Video]` | `MovieScaling` | `fit` | Bink frame scaler: `fit` (aspect-locked, pillars where needed), `fill`, `stretch` |
| `[Video]` | `FrameRateCap` | 60 | Highest frame rate while the game does not hold its own rate. `0` = no limit. The game logic was tuned for 60 fps. `tools/check_macos.sh slide` measures how Glitch moves with the cap and without it |
| `[Video]` | `MSAA` | 0 | Multisample anti-aliasing: `0` off, or `2`/`4`/`8`/`16` samples; uses the highest level the driver reports at or below the request (also in the launcher) |
| `[Mouse]` | `Sensitivity` | 1.0 | Mouse-look scale |
| `[Pad]` | `TurnBoost` | 0.5 | How much faster Glitch turns when the right stick is pushed all the way to the side: `0` = no extra speed, `1` = the extra speed of the Xbox version. Above the middle of the look sensitivity this extra speed stays the same |
| `[KEYMAP]` | `Jump`, `SelectPrimary`, `SelectSecondary`, `Action`, `Start`, `Back`, `Fire`, `Aim`, `Black`, `White`, `Crouch`, `Melee` | default bindings | Keyboard overrides for the pad action layer; buttons only (WASD / IJKL / arrows are fixed), unknown key names fall back to the default |
| `[Paths]` | `MasterFile`, `Level`, `ScreenshotDir`, `ModRoot` | auto | Advanced; `MasterFile` is normally not needed. `ModRoot` forces one profile for testing |
| `[Mods]` | `Enabled` | 0 | Launcher checkbox; 1 scans `mods/` for runtime profiles |
| `[Debug]` | `LogFile`, `TempProbes`, `WireLightForce`, `WireCullNone` | off | Development-only diagnostics; retail mode ignores them |

Earlier builds had the `[Audio]` keys `Volume2D` and `MinDistanceFraction`. They are
gone: the volume of 2D sounds, speech and music and the distance gain of 3D sounds
are those of the Xbox build. The game ignores the old keys in an existing
`user-data/ma_win.ini`.

`MSAA` is requested, not forced: `4` uses 4x only if the driver reports it,
otherwise the highest smaller level, and `0` stays off. Default is off.

The launcher shows the same setting next to Resolution. Its **Start Dev**
button starts in development mode with the log enabled, for machines where
adding a `-dev` argument is awkward.

The 3D world renders wide; UI/letterbox content stays in the authored 4:3
canvas centred on screen.

## Controls

- **Gamepads:** XInput (Xbox-family) controllers and DirectInput controllers
  (a wheel, a virtual joystick, an older pad) are read at the same time. An Xbox
  pad attached at start gets port 0, which also reads the keyboard. Without one,
  the first DirectInput controller gets port 0. Layout matches the retail Xbox pad
  (sticks move/look, triggers fire/aim, RB or a click of the right stick for melee,
  LB for the tether, B goes back in the menus).
  DirectInput pads number their buttons in different orders, so the game has a
  table of about 870 pads (PlayStation, Switch Pro and others, from the
  [SDL game controller database](https://github.com/mdqinc/SDL_GameControllerDB)).
  A pad that is not in the table gets the most common layout. If a button is
  wrong, run `tools/pad_check.sh` (MSYS2, see [docs/building.md](docs/building.md)).
  It opens a window that asks for each button. Report what it prints.
- **Keyboard and mouse:** gameplay reads the same action layer, with mouse
  look built in - there is no separate keyboard/mouse consumer path.
- **Skip a movie or a cutscene:** A or Start on the gamepad, or Space, Enter, P or
  Escape on the keyboard, also the first time it plays. The keys that `[KEYMAP]`
  gives to `Jump` and `Start` take the place of these keys. A cutscene in a level
  then runs on at up to ten times the speed, with the picture held, until it ends.
  In the Spy vs Spy mini game you can skip only the radio talks.
- Keyboard overrides per mapping go through `[KEYMAP]` (key names like `Tab`,
  `Shift`, `Q`, `E`, ... unknown names fall back to the default binding).

## Testing

- The full single-player campaign has been completed end to end on **Linux
  under Wine** (D3D8 through WineD3D): every level, shop, movie and
  checkpoint in order.
- On **Windows**, every single-player level has been load-tested through the
  dev-menu level jump, and the versus multiplayer has been exercised over four
  Xbox One pads. The campaign has not been played through end to end on native
  Windows yet; it uses the same code through native D3D8, so it is expected to
  match the Wine run.
- The in-tree Bink decoder has been validated on both native Windows and Wine
  (loading screens, 44.1 kHz campaign intros and 22.05 kHz logos).

## Building

The tree builds as a 32-bit Windows graphical exe with mingw-w64. It refuses
64-bit at CMake time on purpose: the code was written for a 2002-era 32-bit
ABI (32-bit `long`, 4-byte pointers) and is layout-sensitive at class
granularity, so a 64-bit build would corrupt struct layouts silently. The
macOS arm64 build is the one exception (see "Run it on macOS").

On Windows, follow [docs/building.md](docs/building.md): MSYS2, one `pacman` line
and one command. With another 32-bit mingw-w64, name its folder in `MA_TOOLS`:

```
git submodule update --init
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake
cmake --build build -j8
```

- CMake >= 3.20, a 32-bit mingw-w64 toolchain (i686-w64-mingw32), C++11.
- `MA_BINK_BACKEND=internal` (the default) compiles the permissively licensed
  in-tree decoder from `Lib/Bink/internal` into the exe and removes the
  `binkw32.dll` import. `-DMA_BINK_BACKEND=external` keeps the RAD
  `binkw32.dll` fallback build. See
  `Lib/Bink/internal/README.md` for validation and known gaps.
- CMake is the only build system. The original Visual Studio project files are
  not in the repo, and `cmake/sources_*.cmake` lists the files of each target.
  The MFC debug shell (`MA_BUILD_SHELL`) is not buildable here and is excluded.
- The engine also served the GameCube/PS2 builds of the game (the PPC-era
  code paths are still in the tree under `FANG_PLATFORM_GC`/`_PS2`); the
  Windows build itself uses the Xbox layout rules - 16-byte alignment on the
  `FCLASS_ALIGN`-tagged classes, matching retail Xbox data.
- The `_FANGDEF_WINGC` switch (`MA_WINGC`) toggles the engine's GameCube
  compatibility mode on a Windows build: it disables the SSE (`__m128`) paths
  in the vector types and activates the `#if FANG_WINGC` code branches, which
  is where this port's gameplay parity fixes live. It must agree across every
  translation unit - the original Visual Studio projects built some libraries with it and
  others without, which silently mismatched struct layouts. This port builds
  with `MA_WINGC=ON`; the retail-provenance leak paths remain in the `#else`.
- The engine (`Lib/Fang2/dx`) drives D3D8 directly. On modern Windows the game
  runs fine through any D3D8-capable path; on Linux/Wine it runs WineD3D.

## Repository layout

```
App/ma        game code (bots, weapons, levels, HUD, scripts)
App/ma/win    the Windows shell: entry point, launcher, input glue, config
Lib/Fang2     Fang engine (render, D3D8 driver, audio, physics, world/coll)
Lib/Bink      Bink interface plus the in-tree decoder (`internal/`)
Exp, Plug     exporters and editor plug-ins from the original drop
Ref           reference material from the original drop
TidBits       bits and pieces from the original drop
cmake         toolchain + build scripts (mingw-w64 i686)
compat        compatibility shims added by the port
third_party   the XboxXBERecomp submodule: bridge core and xbe-drive
```

## Port notes

Heritage: this tree is the original 1.19.1 Swingin' Ape source, compiled
straight through a 32-bit mingw-w64 toolchain into a modern Windows exe.

How it was made: this is a mainly AI-written port. The work was driven
through the OpenCode agent harness in a long series of sessions using a
mixture of mimo-v2.6-flash, deepseek-v4.1-flash and glm-5.3-flash builds,
with a human steering direction and playtesting/verifying every round's
build before it shipped.

The port treats the retail Xbox build (`default.xbe`) as the source of truth:
gameplay fixes are verified against its code/data (`uv run tools/xbe.py -h`
prints both for an address) before shipping, and port-side changes are tagged under
`#if FANG_WINGC` (defined by this build) so the leak-provenance `#else` paths
stay intact. The work so far, in the order it mattered:

- **Boot, render, play.** Got the engine cross-compiling and the retail
  master file loading without the old toolchain; fixed the GCC-vs-MSVC
  anonymous-struct degeneracy that silently broke the engine's transform math
  (the first reason nothing on screen was trustworthy).
- **Renderer archaeology.** The PC paths had been hollowed out along the
  way: liquid rendering (water/lava/ooze) existed only as `#if`-guarded
  empties (three stacked faults: empty renderer bodies, a tick guard, an
  unregistered reflection render target); the cube-face water reflection pass
  and two missing pixel-shader table entries had to be re-ported; invisible
  flat geometry (fences, wires, cuttable floors) came from a stale
  prebuilt `ps.1.1` passthrough whose baked-in alpha multiply reduced every
  translucent draw to nothing; vertex-lit / lightmapped passes plus
  particle/glow/locked-on icons were re-derived from the retail image.
- **Dynamic-object lighting.** Destructible and dynamic objects (pipes,
  bridge segments, debris, bots, weapon models) rendered as if fully lit in
  correctly dark scenes, flipping between correct and over-lit as the camera
  moved. The lighting shaders compute point-light falloff as
  `1/(a0 + a1*d + a2*d^2)`; light passes that used fewer lights than slots left
  the unused attenuation rows at zero, so the division produced infinity and
  the shader's clamp turned the whole fill white. The reset now seeds every
  unused row with the neutral `(1,0,0)`.
- **Starting health.** A fresh profile started with three health batteries,
  where retail starts the first mission with one. The authored battery pickups
  are numbered 2 and 3, so both looked like already-owned repeats. New profiles
  now start with one; existing saves keep the count they carry.
- **Campaign plow through.** Level-load crash on EUK collectables beyond
  level 2, the never-appearing barter shops (retail table-name drift),
  "Unhandled Exception" load crash, the tether possession softlock, the rat
  chase's wrong-way drive (scalar XZ math), reactor cutscene hangs, arena
  wave spawns, end-of-level cutscenes and credits.
- **Combat parity.** Every difficulty setting was silently ignored (retail
  5-field CSV vs the leak's 2); debris groups, scout detonation, predator
  quad-laser spread, AA mortar rate, Sentinel cannon damage, flamer
  per-instance damage profiles (fixed possessed bots one-shotting runs),
  chip-grunt goodie acceptance, Scatter Blaster retail damage grouping (one
  representative pellet per entity, centrality x cubic-range falloff),
  washer attraction, arm-servo persistence across body spawns.
- **Audio.** Music, 3D world SFX and streamed bot dialog rebuilt end to end;
  retail weapon sound groups (the flamer was completely silent before), the
  2D attenuation ladder, stream-tail repetition, and two ini mix knobs.
- **Effects.** Retail laser colour/tracer and mining-laser grazing ricochet/wire continuation, the FPR v8 particle keyframe layout
  (impact sparks, dust and the old drifting glow blobs), jump-pad centring, the
  liquid-volume `EnableRender` suppression (the Wasteland drain plane), and the
  friendly Miner droids' authored death breakup instead of vanishing.
- **Fog.** The 52 levels that set fog (depth + height bands, per level CSV) get
  it: destination-alpha back buffer, vertex-shader fog amounts, and the
  full-screen fog blend pass, matching the retail Xbox renderer.
- **Input.** XInput pads and DirectInput controllers side by side, raw mouse
  look with per-consumer behavior (driving, turrets, site weapons), rebindable
  pad actions via `[KEYMAP]`.
- **Packaging and running.** Retail mode by default with `-dev` for the
  development shell, `user-data/ma_win.ini`, portable `assets/`, and
  `user-data/saves/`
  layout with profile migration, built-in XDVDFS extractor behind the
  launcher's "Extract from ISO..." button, Bink movies scaled to any
  resolution (`fit`/`fill`/`stretch`), F12 screenshots, crash logger.

Known gaps:

- Movie playback uses the in-tree Bink decoder; no `binkw32.dll` is needed.
  The internal path has been exercised on both Wine and native Windows
  (loading screens, 44.1 kHz campaign intros and 22.05 kHz logos); edge-case
  reports are still welcome. The build-time fallback is
  `-DMA_BINK_BACKEND=external` (RAD `binkw32.dll`).
- PAL/European Xbox data is not supported yet. The port is developed against
  the USA release; a PAL image can extract but may stop during
  `_InitGameSystems()` because its data tables and localized resources differ.
  Reports with the full console output or `ma_win_log.txt` are welcome, but
  there is no PAL compatibility work yet.
