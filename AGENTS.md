# For agents that work on this repo

Build and checks are in [README.md](README.md) and [docs/building.md](docs/building.md). A pull request
merges with the commit status `recomp-build/windows`, which runs `tools/check_windows_build.sh`. There is
no other CI, so a check that has to stop a merge runs in that script.

Each rule here stands for a mistake that happened at least twice. When one happens again, or a new one
comes back, fix it and change this table in the same pull request. Prefer code that cannot be written
wrong, then a check that fails, then a rule. Delete a rule when its mistake cannot happen any more.

| Rule | Enforced by |
|---|---|
| A test game takes neither the keyboard nor the sound from the user. | `tools/windows_drive.py` sets `MA_NO_FOCUS=1` and `MA_MUTE=1` and fails when the game got the focus. A script that starts the game itself sets both. |
| Drive the game with the test switches, not with a patched exe. `MA_VIRTUAL_PAD` has the sticks, the buttons and the triggers (`lt=`, `rt=`). A missing input goes into `Lib/Fang2/fpadvirtual.h`. | `VirtualPad.send` in `tools/macos_drive.py` fails on an input that the game does not know. |
| A CSV column has a name, and feeds one field. | The compiler, for each field map that uses `FGAMEDATA_CHECK_FIELD_MAP`. It does not see a wrong column that no other field uses, or two entries in the wrong order. |
| A compiled pixel shader table matches its source. Nothing compares the vertex shader tables. | `tools/check_shaders.py`, in both build checks. `KNOWN` only gets shorter. A new line needs the approval of the repo owner. |
| Only `_SetMusicStreamVolume` in `App/ma/level.cpp` sets the volume of the music. Its stream can be gone while its index stays. | Nothing. A level end, a checkpoint and a shop each drop the stream. |
| What a script, a talk or a cutscene switches on ends with the level and survives no checkpoint by accident. | Nothing. Read `level_Unload`, `level_CheckpointSave` and `level_CheckpointRestore` before you add state. |
| A number from `ma_win.ini` comes through `ReadCustomFloat` or `ReadCustomInt`. | `ReadCustomFloat` gives the default for text that is not a number, `ReadCustomInt` gives 0. |
| "As on the Xbox" needs the address, and the code there read with `uv run tools/xbe.py`. The original source in this repo is older than the game on the disc and is no proof. Say that it is a reading. | Nothing. |
| One button can mean several things. Before you send, move or reuse a press, look at every map in `App/ma/gamepad.cpp`: B is also Back, A also skips and jumps. | Nothing. Try it in a menu, in a level and in the pause menu. |
| Change `Lib/Fang2/dx/fdx8padio.cpp` and `Lib/Fang2/macos/fmacpadio.cpp` together, and the loops in `Lib/Fang2/dx/fdx8loop.cpp` too. | Nothing, unless the code is shared as in `fpadvirtual.h`. Prefer that. |
