FrameDeck - video editor for Windows 10/11 (64-bit)
====================================================

Start
-----
1. Unzip this folder to a place where you can write files, for example Documents or Downloads.
   Do not put it in "Program Files": FrameDeck keeps its cache and settings in the "data" folder next to FrameDeck.exe.
2. Double-click FrameDeck.exe. Nothing needs to be installed.
3. The first time, Windows SmartScreen can show "Windows protected your PC", because the app is not signed.
   Click "More info", then "Run anyway".

Keys: press Shift+? in the editor for the list of shortcuts, Ctrl+Alt+K to change them.
You can also give FrameDeck.exe a project file (.fdproj): it opens it.

Remove
------
Delete the folder. FrameDeck writes nothing outside it.

Licences
--------
FrameDeck is under the MIT licence (licenses\FrameDeck-LICENSE.txt).
It uses these libraries, which are not changed and are loaded as separate DLLs, so you can replace them:
- Qt 6.12.1 (https://www.qt.io), LGPL v3: licenses\Qt-LICENSE.txt. Source: https://download.qt.io/official_releases/qt/
- FFmpeg 8.1 (https://ffmpeg.org), LGPL v3 build: licenses\FFmpeg-LICENSE.txt. Source: https://ffmpeg.org/download.html
  The FFmpeg files are the LGPL "shared" build from https://github.com/BtbN/FFmpeg-Builds.
  Qt Multimedia's playback plugin uses its own LGPL FFmpeg DLLs (avcodec-63 and the others), as shipped with Qt.
- MinGW-w64 GCC runtime (libgcc, libstdc++, winpthreads), GCC runtime library exception.
FrameDeck source code: https://github.com/Shawn-0101/FrameDeck
