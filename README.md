<p align="center"><img src="docs/banner.png" alt="Darkside Recomp: The Native PC Recompilation"></p>

# Darkside Recomp

An unofficial native PC version of the Wii game *Resident Evil: The Darkside Chronicles*, made by static recompilation. The game's PowerPC code is translated to C++ and compiled for x86-64, and a runtime written for this project takes the place of the Wii's hardware and system software.

> [!WARNING]
> **Experimental.** There are no ready-made builds yet, only the source code. Only the first part of the game has been tested, so expect bugs, and back up your saves.

> [!IMPORTANT]
> **No game files are included.** You need your own disc dump of the American version (`SBDE08`, revision 0). The translated game code and the finished `darkside.exe` contain parts of the game, so do not share them either.

## What it does

- **Smooth picture:** the game logic keeps its original speed (60 steps per second in menus, 30 in stages). Pictures in between are calculated, up to the FPS limit you choose.
- **Resolution** from 1× (480p) to 6× (2880p), anisotropic filtering, FXAA and sharpening.
- **Screen shapes:** 16:9, 16:10, 4:3, 21:9, 32:9 and 9:16, without stretching. The HUD can move to the screen edges.
- **Optional lighting:** ambient occlusion, ray traced shadows and reflections, volumetric light, surface relief and gloss.
- **Textures:** built-in enlargement up to 4×, and support for your own texture packs.
- **Mouse aiming**, configurable keys, and seven crosshairs.
- **Launcher** with installation from your dump, settings, data patches, save backups and a safe mode.

## Status

| Area | State |
|---|---|
| Menus, films, stage 1 | Run on Windows 11 and on Linux with Wine |
| Finishing stage 1, all other stages | Not tested |
| Water | Flicker fixed in the flooded village; other water rooms not tested |
| Two players | Not supported: only one Wii Remote is emulated |
| Sound | Works; quality not compared with the console |
| HDR | Written, but not tested on an HDR monitor |
| European and Japanese versions | Not supported |

## Requirements

- Windows 10 or 11 (64-bit; tested on Windows 11), or Linux with Wine (tested with 11.23)
- A processor with AVX2 and FMA, and a graphics card with Direct3D 11
- About 6 GB of free disk space for the installation
- Your own dump as RVZ (Zstandard), ISO or WBFS. ISO and WBFS files are encrypted and also need a file with the common key from your own Wii. RVZ needs no key. No key is included here.

## Build and install

There is no download of the launcher yet, so you build it first. The launcher then builds the game from your dump.

### Windows

1. Clone into a folder with exactly the name `Source Code`. The launcher looks for the compiler there, and the result goes into a `Game` folder beside it.

   ```powershell
   git clone https://github.com/prevenx/darkside-recomp.git "DarksideRecomp\Source Code"
   ```

2. Download `llvm-mingw-20261215-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) and extract it into `Source Code\toolchain\`.

3. Build the launcher from inside `Source Code`:

   ```powershell
   powershell -ExecutionPolicy Bypass -File build.ps1
   ```

4. Open `Game\Launcher.exe`, go to **Install game**, choose your dump and press **Install & build**. This takes a few minutes.

### Linux

Install CMake, Ninja and Wine. Clone as above, then extract `llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz` from the same page into `toolchain/`. Put your RVZ dump into the `Game` folder beside `Source Code`, and run:

```bash
./build.sh
```

`./build.sh launcher` builds only the launcher. Wine's own Direct3D is too slow for high frame rates; if Proton is installed, the launcher uses its DXVK.

## Default controls

Aiming always uses the mouse. All keys can be changed in the launcher.

| Action | Key |
|---|---|
| Shoot (B) | Left click |
| OK / action (A) | Right click or Space |
| Reload | R |
| Plus / pause | Enter or Esc |
| Minus / back | Tab |
| Z / C | Left Shift / C |
| D-pad | Arrow keys |
| Nunchuk stick | W A S D |
| Buttons 1 / 2 | 1 / 2 |
| Home | H |
| Full screen | F11 or Alt+Enter |

## If something goes wrong

- Open **Help** in the launcher and press **Start in safe mode**. It runs once with the lightest settings.
- **Copy report** on the same page copies your settings and the log, without your user name. Add it when you open an issue.
- **Install game → Back to previous build** returns to the build before the last one.

Please do not attach game files, keys or a built `darkside.exe` to an issue.

## Documentation

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) explains how the project works, where everything is, how to write patches and texture packs, and the debugging options.

## Legal

This is a fan project. It is not affiliated with or approved by Capcom or Nintendo. *Resident Evil* and its characters belong to Capcom; *Wii* is a trademark of Nintendo. The logo and the other launcher artwork are drawn by `launcher/art.py` and contain nothing from the game.

This source code and the launcher artwork are free software under the [GNU General Public License, version 3](LICENSE). They come without any warranty. If you share a changed version, you must share its source code under the same licence. The licence does not cover the game: its code, data and pictures still belong to their owners, also after translation.

Hardware addresses were checked against [WiiBrew](https://wiibrew.org) and the table of IOS versions in [Dolphin](https://dolphin-emu.org). The compiler is [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), which is not part of this repository.
