DARKSIDE RECOMP  v.1.a  (experimental)
======================================
An unofficial PC version of the Wii game Resident Evil: The Darkside
Chronicles, made from your own disc. First release: only the first part of
the game has been tested. Expect bugs and back up your saves.

THIS DOWNLOAD CONTAINS NO GAME. It is only the launcher. You need your own
dump of the American disc (SBDE08, revision 0). The European and Japanese
versions do not work.

What you need
-------------
- Windows 10 or 11, 64-bit
- A processor with AVX2 and FMA, and a DirectX 11 graphics card
- 6 GB of free disk space and an internet connection
- Your dump as RVZ, ISO or WBFS. RVZ is easiest. ISO and WBFS also need the
  key file from your own Wii; Dolphin can convert them to RVZ.

How to install
--------------
1. Extract the whole ZIP into a folder of your own, for example
   C:\Games\Darkside. Do not use Program Files, and do not start the
   launcher from inside the ZIP.
2. Open Launcher.exe. The launcher is not signed, so Windows may say
   "Windows protected your PC". If you downloaded it from
   github.com/prevenx/darkside-recomp, choose More info > Run anyway.
3. Follow the guide: choose your dump, add FSR, XeSS or DLSS if you like,
   and press Install & build. This takes several minutes. The launcher
   downloads the free compiler llvm-mingw (190 MB) by itself.
4. Press Play.

Default keys
------------
Mouse        aim              Left click   shoot
Right click  OK / action      R            reload, shake the remote
Enter        pause            F11          full screen
All keys can be changed under Controls.

If something goes wrong
-----------------------
- Slow: Graphics > preset Low.
- The game does not start: Help > Start in safe mode.
- Report a bug: Help > Copy report, then paste it into an issue at
  github.com/prevenx/darkside-recomp/issues
  Never attach game files, keys or darkside.exe.

Do not share the finished game: darkside.exe and the folders "game" and
"build" contain parts of your disc.

Licence
-------
GNU GPL version 3, see LICENSE.txt. Source code:
github.com/prevenx/darkside-recomp, tag v.1.a. No warranty.
Built with llvm-mingw (LLVM, Apache 2.0 with LLVM exceptions; mingw-w64
runtime). Not affiliated with or approved by Capcom or Nintendo.
