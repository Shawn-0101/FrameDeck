# Building from source

Requirements:
- **Qt 6** with the **MinGW** kit and **Qt Multimedia** (tested with Qt 6.12.1, MinGW 15.1; the Qt installer also provides CMake and Ninja)
- **FFmpeg 8.x "shared" dev build** (include, lib and bin folders, with `ffmpeg.exe`); an LGPL build is enough
- Python 3 (only to make the test clips)

Folder layout the build script expects (all paths can be changed):

```
<data>\FrameDeck\         this repository
<data>\tools\Qt\          Qt installation
<data>\deps\ffmpeg-8.1\   FFmpeg dev build
<data>\cache\  <data>\tmp\  <data>\build\     created by the app and the build
```

```powershell
scripts\build.ps1                       # builds the app and all tests into <data>\build (low priority)
scripts\build.ps1 -QtDir D:\Qt          # Qt somewhere else
python scripts\make_test_clips.py <data>\deps\ffmpeg-8.1\bin\ffmpeg.exe <data>\testmedia\clips
. scripts\build.ps1 -Env                # PATH for running the built exes in this shell
```

The data folder can also be set with CMake: `-DFD_DATA_DIR=<path> -DFFMPEG_DIR=<path>`.

## Make the download zip

```powershell
scripts\package.ps1        # <data>\release\FrameDeck-<version>-win64.zip
```

The version is the one in `CMakeLists.txt`. The packaged program keeps its data in a `data` folder next to it.

## Tests

Plain test programs without a framework. Each one prints `<name> OK` and ends with exit code 0:

| Program | What it checks |
| --- | --- |
| `model_test`, `project_test`, `keymap_test` | Edit operations, project files, subtitles, shortcuts |
| `timeline_test`, `inspector_test`, `app_test` | The window's parts, with real mouse and key events |
| `qa_test` | Edge cases of every command (`--edit`) and of playback (`--play`) |
| `audio_test`, `library_test`, `compositor_test` | Sound, preview copies, drawing, effects and export |
| `perf_test` | Speed and memory, as `name value unit` |

Run them with `QT_QPA_PLATFORM=offscreen`. They need the test clips from `scripts\make_test_clips.py`.

## Without a window

```
FrameDeck.exe <project.fdproj>                                       opens the project
FrameDeck.exe --render <project.fdproj> <seconds> <out.png> [width height]
FrameDeck.exe --export <project.fdproj> <out.mp4 | .gif | .mp3 | .wav>
```

`--export` ends with 0 when the film is complete, 1 after an error, and 2 when the film was made but a source file is
damaged.

## Code map

| File | Role |
|---|---|
| `src/model.*` | The project data (clips, tracks, canvas) and edit operations |
| `src/compositor.*` | Draws one frame of the timeline; used by both the preview and the export |
| `src/media.*` | FFmpeg video decoding (GPU when possible) |
| `src/audio.*` | Audio decoding, mixing, playback and WAV rendering |
| `src/library.*` | Imported media: thumbnails, waveforms, proxy queue |
| `src/playback.*` | Background preview renderer |
| `src/exporter.*` | Full-quality export through ffmpeg |
| `src/project.*` | `.fdproj` load / save |
| `src/timeline.*`, `src/inspector.*`, `src/dialogs.*`, `src/main.cpp` | The user interface |
| `src/meters.*`, `src/preview.*`, `src/keypanel.*`, `src/prefs.*` | Sound meter and scopes, the player, the keyframe panel, preferences |
| `src/subtitles.*` | SRT files |
