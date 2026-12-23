# FrameDeck

**A fast desktop video editor for Windows that stays smooth with hundreds of clips — even 8K phone footage — on modest hardware.**

Qt 6 + FFmpeg, C++17. No AI features, no account, no cloud: everything runs locally.

![FrameDeck with 40 clips on the timeline](docs/screenshot.png)

**Project page:** https://shawn-0101.github.io/FrameDeck/

## Features

**Editing**
- Multi-track timeline: overlay video tracks above the main track, audio tracks below; per-track mute, hide and lock
- Move, trim, split (S), ripple delete (Shift+Del), copy / paste / duplicate, multi-select (Ctrl+click, box select, Ctrl+A)
- Snapping (N), coloured markers (M, Alt+M), undo / redo for every edit; Ctrl+wheel zooms, the wheel scrolls the tracks, Alt+wheel scrolls in time
- Linkage (` key): titles, overlays and short sounds move with the Main clip they are on
- Copy / paste attributes (Ctrl+Shift+C / V), with a choice of what to paste
- Freeze frame, detach audio, text clips (T), images, music and sound files with waveforms

**Inspector**
- Position, scale, rotation, opacity, crop
- Speed 0.1x - 4x (audio pitch follows), volume, mute, fade in / out
- Colour: brightness, contrast, saturation, temperature, presets (B&W, Warm, Cool, Vivid, Faded)
- Effects: blur, sharpen, vignette, green screen (chroma key), `.cube` LUT colour presets with strength
- Transitions: crossfade, fade through black, wipe, slide
- Text: font, size, colour, bold, outline, background box
- Canvas presets: 16:9, 9:16, 1:1, 4:5, 4:3, 21:9; 24-60 fps; background colour

**Projects and export**
- `.fdproj` project files (JSON), autosave every 60 s with crash recovery
- Export to MP4 (H.264 + AAC) from 480p to 2160p with progress, time left and cancel
- What you see is what you export: the preview and the export use the same renderer, and the export always reads the original files at full quality

## How it stays smooth

| Technique | Effect |
|---|---|
| Background **proxies**: large clips (taller than 540 px) are converted to small all-intra MJPEG copies; HEVC decodes on the GPU (D3D11VA) | Every frame of a proxy is a keyframe, so seeking anywhere costs one small decode |
| Proxy queue ordered by the clips nearest the playhead, with a progress bar, per-clip badges and a time-left estimate | The clips you are about to play are ready first, and you always see what is happening |
| **Latest-request-wins** preview thread | Scrubbing never builds a queue of stale frames |
| Preview rendered at the panel's real pixel size, with a Full / Half / Quarter quality switch and a fast-decode mode for clips without a proxy | Less work per frame; smoother playback with many layers |
| Audio clock drives playback | Picture and sound stay in sync; the video drops frames instead of drifting |
| Thumbnails, clip facts and waveforms cached on disk | Re-importing a folder is instant |
| Timeline draws only visible clips; the media bin is a batched list | Thousands of clips cost about the same as twenty |

Measured on an Intel i5-9500T with UHD 630: a folder of 164 phone videos (89.7 GB, 95 of them 8K) imports and plays at about 45 preview fps while proxies build in the background; a random seek takes about 4 ms on a proxy against 37 ms on a 1080p original.

## Build (Windows)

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

## Tests

Plain test programs, no framework; each prints `<name> OK`:
`model_test`, `project_test`, `audio_test`, `compositor_test` (renderer, effects, export), `library_test` (proxies, waveforms),
`inspector_test`, `timeline_test`, `app_test` (dialogs, export, keyboard), `pipeline_test <clips> <proxies>` (stage speeds).

Headless modes of the app, for scripts and tests:

```
FrameDeck.exe --render <project.fdproj> <seconds> <out.png> [width height]
FrameDeck.exe --export <project.fdproj> <out.mp4>
FrameDeck.exe --demo <folder> 1 --snapshot <out.png> <seconds>     (runs minimized, saves its own window)
```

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

`AGENTS.md` holds the working rules for the AI agents that helped build FrameDeck.

## Credits

Written by Shawn-0101 together with Claude (Anthropic), which designed and wrote most of the code with sub-agents.

FrameDeck uses [Qt](https://www.qt.io/) (LGPL v3) and [FFmpeg](https://ffmpeg.org/) (LGPL v2.1+ build) as dynamically linked libraries; they are not part of this repository.

## License

MIT — see [LICENSE](LICENSE).
