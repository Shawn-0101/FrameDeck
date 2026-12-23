<p align="center"><img src="docs/images/logo.webp" width="88" alt="FrameDeck logo, a deck of film frames with a play mark"></p>

<h1 align="center">FrameDeck</h1>

<p align="center"><b>A video editor that stays smooth, even with hundreds of clips and 8K phone footage.</b><br>
For Windows, works offline, with no account, no watermark and no AI.</p>

<p align="center">
  <a href="https://github.com/Shawn-0101/FrameDeck/releases"><img src="https://img.shields.io/github/v/release/Shawn-0101/FrameDeck?include_prereleases&label=version&color=2f4858" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/Windows-10%20and%2011-2f4858" alt="Windows 10 and 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-2f4858" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/built%20with-Qt%206%20and%20FFmpeg-2f4858" alt="Built with Qt 6 and FFmpeg">
</p>

<p align="center"><img src="docs/images/hero.webp" alt="FrameDeck with a film of six evening scenes: media on the left, the picture in the middle, settings on the right and the timeline below"></p>

<div align="center">

### Download

**[Get the zip from the latest release](https://github.com/Shawn-0101/FrameDeck/releases)**

[Install](#install) · [Features](#features) · [Shortcuts](#shortcuts) · [Questions](#questions) · [Build it yourself](docs/building.md)

</div>

## What makes it different

- **Smooth on modest hardware.** Large clips get small preview copies in the background. You can start to edit
  at once, and the export always uses your original files.
- **Keys that you may already know.** The shortcuts follow CapCut's desktop editor, and you can change every one of them.
- **A magnetic main track.** Clips close their gaps by themselves, and titles and overlays move along with the clip
  that they are on.
- **What you see is what you export.** The preview and the export use the same code to draw each frame.
- **Everything stays on your PC.** FrameDeck has no account and makes no connection to the internet.
- **No installation.** Unzip it and start it. Delete the folder and it is gone.

## Features

<table>
  <tr>
    <td width="33%" valign="top"><img src="docs/images/compound.webp" alt="A compound clip on the timeline"><br><b>Compound clips</b><br>Turn many clips into one. Double-click it to edit what is inside.</td>
    <td width="33%" valign="top"><img src="docs/images/speed-curve.webp" alt="The speed curve of a clip, fast, slow and fast again"><br><b>Speed curves</b><br>Six ready curves, or drag your own. Sound follows the curve.</td>
    <td width="33%" valign="top"><img src="docs/images/adjustment.webp" alt="A picture with an adjustment layer on its right half"><br><b>Adjustment layers</b><br>Colour, effects and a mask for everything below.</td>
  </tr>
  <tr>
    <td width="33%" valign="top"><img src="docs/images/scopes.webp" alt="Four colour scopes"><br><b>Colour scopes</b><br>Brightness, red / green / blue, colour circle and histogram.</td>
    <td width="33%" valign="top"><img src="docs/images/shortcuts.webp" alt="The shortcut editor"><br><b>Your own keys</b><br>Search a command, press a key, done. Conflicts are shown.</td>
    <td width="33%" valign="top"><img src="docs/images/export.webp" alt="The export window"><br><b>Export</b><br>MP4 up to 4K, GIF, MP3 or WAV, with one-click targets.</td>
  </tr>
</table>

<p align="center"><img src="docs/images/keyframes.webp" width="800" alt="The keyframe panel with a scale curve and four keyframes"><br><sub>The keyframe panel: drag a diamond to change its time and its value</sub></p>

<p align="center"><img src="docs/images/timeline.webp" alt="The timeline with titles, an overlay, six clips and two sound tracks"><br><sub>The timeline: titles, overlays, the magnetic main track, sound and coloured markers</sub></p>

- **Cut**: split, trim, ripple delete, groups, linkage, snapping, copy and paste of clips or only of their look
- **Picture**: position, crop, blend modes, masks, keyframes, transitions, in and out animations, slow zoom on photos
- **Colour and effects**: colour controls and looks, `.cube` LUTs, blur, sharpen, vignette, green screen
- **Sound**: volume, fades, noise reduction, waveforms, a level meter, and sound also when you play backwards or fast
- **Text**: titles with outline and box, text animations, import and export of SRT subtitles
- **Player**: zoom, rulers, guides, full screen, and a quick look at any moment under the mouse
- **Safe**: undo for every edit, automatic saving, recovery after a crash, and a search for files that you moved

## Install

You need Windows 10 or 11 (64-bit).

1. Open [Releases](https://github.com/Shawn-0101/FrameDeck/releases) and download the zip.
2. Unzip it to a folder where you can write files, for example Documents. Do not use "Program Files".
3. Start `FrameDeck.exe`.
4. Drag your videos, photos and music into the window.

FrameDeck keeps its preview copies and settings in the `data` folder next to the program. To remove FrameDeck, delete
the folder.

## Shortcuts

| Key | What it does | Key | What it does |
| --- | --- | --- | --- |
| `Space` | Play or pause | `J` `K` `L` | Play backwards, stop, play (again: faster) |
| `Ctrl` `B` | Split at the playhead | `Q` / `W` | Delete left / right of the playhead |
| `Alt` `G` | Compound clip | `Shift` `B` | Speed curve |
| `Alt` `Shift` `K` | Keyframe | `Alt` `K` | Keyframe panel |
| `Ctrl` `Shift` `C` / `V` | Copy / paste the look of a clip | `M` / `Alt` `M` | Marker / marker with a new colour |
| `Alt` `Z` | Slow zoom | `S` | Preview under the mouse |

Press `Shift` `?` in FrameDeck for the full list, and `Ctrl` `Alt` `K` to change the keys.

## Questions

<details>
<summary><b>Why does Windows warn me when I start it?</b></summary>

Windows SmartScreen shows this message for programs without a paid signature. Download FrameDeck only from this
repository, then choose **More info** and **Run anyway**. You can also [build it from source](docs/building.md).

</details>

<details>
<summary><b>Where does my data go?</b></summary>

Nowhere. FrameDeck makes no connection to the internet. It reads your files, and writes only its own `data` folder and
the files that you save or export.

</details>

<details>
<summary><b>How fast is it?</b></summary>

Measured on a small office PC (Intel i5-9500T, no separate graphics card):

- 164 phone videos (89.7 GB, 95 of them in 8K) play at about 45 pictures a second while the preview copies are made.
- A jump to any place takes about 4 ms in a preview copy.
- The first picture after a cut to another file takes about 5 ms.

[How it stays smooth](docs/how-it-stays-smooth.md) explains the methods.

</details>

<details>
<summary><b>Can it open CapCut projects?</b></summary>

No. FrameDeck has its own project files (`.fdproj`). It is not affiliated with CapCut. Only the shortcuts and the way
of working are similar.

</details>

<details>
<summary><b>Does it have AI features?</b></summary>

No, and none are planned.

</details>

<details>
<summary><b>Was AI used to make this?</b></summary>

Yes. Claude (Anthropic) wrote most of the code, together with Shawn-0101.

</details>

## For developers

- [Build from source](docs/building.md)
- [How it stays smooth](docs/how-it-stays-smooth.md)
- [Report a bug or suggest a feature](https://github.com/Shawn-0101/FrameDeck/issues)
- [Report a security problem](SECURITY.md)

[`AGENTS.md`](AGENTS.md) holds the rules for AI agents that work on the code.

## Credits

- **[Qt](https://www.qt.io)** for the window and the drawing.
- **[FFmpeg](https://ffmpeg.org)** for reading and writing video and sound, in the builds by
  [BtbN](https://github.com/BtbN/FFmpeg-Builds).
- **Logo and demo pictures** were drawn for this project.

## License

[MIT](LICENSE). Qt and FFmpeg keep their own license (LGPL). They are separate files that you can replace, and their
license texts are in the `licenses` folder of the download.
