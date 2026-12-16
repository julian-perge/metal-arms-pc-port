# Releases

`release.py` builds, checks and publishes a Windows release: one zip and `SHA256SUMS.txt`. Run it
with no argument for its usage text. Only its `publish` command talks to GitHub.

It needs `uv`, `git`, `gh`, `cmake`, `ninja` and the 32-bit mingw-w64 compiler of MSYS2
(`mingw-w64-i686-gcc`). `MA_TOOLS` names another compiler folder than `C:/msys64/mingw32`.

## One release

1. Set `MA_PORT_ROUND` in `App/ma/win/main_win.cpp` and the "Current port round" line of the main
   README to the new version. Write the release notes for players in
   `tools/release/notes/<version>.md`. Merge both into `master`.
2. Check out `master` at `origin/master`, with no changes in the work tree and with the submodule
   (`git submodule update --init`).
3. Build and check the package. This publishes nothing:

   ```
   uv run tools/release/release.py package R161-jp.1
   ```

   Unzip `dist/MetalArmsPC-R161-jp.1/MetalArmsPC-R161-jp.1.zip` into a new folder outside the repo
   and play it.
4. Publish:

   ```
   uv run tools/release/release.py publish R161-jp.1
   ```

   This is the one command of a release. It publishes the package of step 3, or builds and checks
   one if step 3 did not run for this commit. The tag is the version, and GitHub makes it at HEAD.
   `--dry-run` prints the `gh` command and does not run it. `--draft` leaves a draft that you
   publish on GitHub.
5. Keep `dist/MetalArmsPC-<version>/ma_win_<version>.dbg`. Two builds of the same commit are not the
   same, so this file is the only way back from a crash address of the published exe. It is not in
   the zip and is not uploaded.

## Crash addresses

A crash log names a module base and an offset. Add the offset to `0x400000`, the address that the
`.dbg` uses:

```
/c/msys64/mingw32/bin/addr2line -f -C -e dist/MetalArmsPC-<version>/ma_win_<version>.dbg 0x<address>
```

## What a refusal means

| Refusal | What to do |
|---|---|
| `... is a game file` | The zip holds disc data, settings or saves. Make the zip again with `package`. |
| `... is not part of a release`, `... is missing` | A release holds `ma_win.exe`, `LICENSE-unbikit.txt` and `README.txt`, no more and no less. |
| `holds debug information`, `holds a symbol table` | The exe is not stripped. `package` strips it. |
| `loads X.dll, which is not in WINDOWS_DLLS` | The exe needs a DLL that the release does not have. If every Windows has it, add it to the list in `release.py`. If not, link it statically. |
| `was not built as ...` | The exe is of another version than the name of the zip. Build it again. |
| `is not MA_PORT_ROUND` | The version on the command line and the one in `main_win.cpp` differ. |
| `has no debug information` | The exe of `--exe` was stripped or built without `-g`, so there would be no `.dbg`. |
| `is published` | `package` would replace the `.dbg` of a published exe. Take the next version. If you deleted the draft on GitHub, delete `published.txt` in that folder. |
| `the work tree has changes`, `HEAD is not origin/master` | A release is of a commit that everyone can see. Commit, merge and pull first. |
| `tag ... already exists`, `a release ... exists` | Take the next version, or delete the draft on GitHub. |
| `no release notes` | Write `tools/release/notes/<version>.md` and merge it. |
| `SHA256SUMS.txt does not match` | The zip changed after `package` made it. Run `package` again. |

A package made with `--exe` is for tests: `publish` does not use it and builds its own.

## Tests

```
uv run tools/release/test_release.py
```

They build a small program with the real compiler and use a fake `gh`, so they publish nothing.
