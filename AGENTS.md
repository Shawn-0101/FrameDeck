# Rules for AI agents working on FrameDeck

FrameDeck is a Qt 6 + FFmpeg desktop video editor (C++17, Windows, MinGW). Read `src/model.h` first:
it is the data contract. Headers named in your task are contracts too: implement them, do not
change their public API. If the contract is wrong, stop and report why instead of changing it.

## Layout and build

`<data>` is the folder above this repository (CMake `FD_DATA_DIR`): `tools\Qt` (Qt 6 MinGW kit with CMake
and Ninja), `deps\ffmpeg-8.1` (FFmpeg dev build + ffmpeg.exe), `testmedia\clips` (made by
`scripts\make_test_clips.py`), `cache\` (proxies/thumbnails, used by the app), `tmp\` (all temp files).

```powershell
scripts\build.ps1 -Target <target> -BuildDir <your build folder>   # build
. scripts\build.ps1 -Env                                           # PATH/TMP to run exes
```

- Use ONLY the build folder named in your task (other agents may build at the same time); it is created
  under `<data>`. ffmpeg.exe and the FFmpeg DLLs are copied next to the exes.
- `ffmpeg.exe` for tools/tests: `<data>\deps\ffmpeg-8.1\bin\ffmpeg.exe` (in code: `dataDir() + "/deps/ffmpeg-8.1/bin/ffmpeg.exe"`).
- Test media: `<data>\testmedia\clips\clip01.mp4` .. `clip40.mp4` (1080p30 H.264 + AAC sine tone, 3-8 s).
  Make extra test media under `<data>\tmp` with ffmpeg lavfi if needed.
- Every exe (app and tests) calls `useDataTemp()` (media.h) first, so temp files go to `<data>\tmp`.
  Never write outside `<data>` (no system %TEMP%, no %LOCALAPPDATA%, no QStandardPaths).

## Rules

- The user works on the same PC. Always build and run tests through `scripts\build.ps1`
  (low priority, 2 compile jobs). Run test exes after `. scripts\build.ps1 -Env` in the same shell, so they
  also run at low priority. Use the small test clips; never run long jobs on real footage.
- Never capture the screen. To see the app: `FrameDeck.exe --demo <folder> 1 --snapshot <png> <seconds>`.
- Edit only the files your task lists. Other agents edit other files at the same time.
  If the build fails in a file you do not own, wait 60 s and retry; never edit it.
- The user's own footage is read only.
- No git commands, no installs, no downloads.
- Smallest complete code. No speculative options. Comment only the why.
- Delete code that your change makes unused (old helpers, debug output, stubs you replaced).
- Tests: plain `main()` with a CHECK macro (see `tests/model_test.cpp`); print `<name> OK` and return 0
  only when everything passed. Tests must not need a display or user input.
- Your final message: what you built, test output (pasted), known limits, files changed. Short.
