<p align="center"><img src="docs/banner.png" alt="Darkside Recomp: The Native PC Recompilation"></p>

# Darkside Recomp

An unofficial native PC version of the Wii game *Resident Evil: The Darkside Chronicles*, made by static recompilation. The game's PowerPC code is translated to C++ and compiled for x86-64, and a runtime written for this project takes the place of the Wii's hardware and system software.

> [!WARNING]
> **Experimental.** Version v.1.a is the first release. Only the first part of the game has been tested, so expect bugs, and back up your saves.

> [!IMPORTANT]
> **No game files are included.** You need your own disc dump of the American version (`SBDE08`, revision 0). The translated game code and the finished `darkside.exe` contain parts of the game, so do not share them either.

## Comparison

Zoomed in on the parts that change.

### Resolution: Wii and 6×

<p align="center"><img src="docs/compare-resolution.jpg" width="85%" alt="A thatched roof and a power pole: coarse blocks at the Wii's 480p, clean lines at 2880p"></p>

### Textures: original and HD

<p align="center"><img src="docs/compare-textures.jpg" width="85%" alt="The slide of a pistol and a thatched roof: softer with the original textures, clearer edges with HD textures"></p>

HD textures are the originals, enlarged up to 4× with sharper edges. The difference is small and shows most up close.

### Ray tracing: off and on

<p align="center"><img src="docs/compare-raytracing.jpg" width="85%" alt="Flooded village: plain yellow water without ray tracing, sky and posts reflected in the water with ray tracing"></p>

Ray tracing is **experimental**, off by default and needs a strong graphics card.

## Features

| | |
|---|---|
| **Launcher** | Installs the game from your own dump. Settings, crosshairs, patches and save backups |
| **Picture** | Up to 6× resolution, 60 to 360 fps or unlimited at the original game speed, HD textures and texture packs |
| **Screen shapes** | 16:9, 16:10, 21:9, 32:9, 4:3 and 9:16, without stretching |
| **Mouse and keyboard** | 20 keys of your choice, and the prompts in the game show them |
| **Ray tracing** (experimental) | Shadows and reflections |
| **Upscaling and frame generation** (experimental) | FSR, XeSS and DLSS. DLSS has never been run. DirectX 12 only. The launcher downloads the libraries from their makers if you want them: [how to](docs/GUIDE.md#upscaling-and-frame-generation) |
| **Graphics interface** | DirectX 11, DirectX 12 or Vulkan |

**Texture HD+**, an improved texture option, is planned for a later date.

<p align="center">
  <img src="docs/launcher-graphics.png" width="49%" alt="Graphics page of the launcher">
  <img src="docs/launcher-crosshair.png" width="49%" alt="Crosshair page of the launcher">
</p>
<p align="center"><img src="docs/prompts-ingame.png" width="70%" alt="Prompts in the game show mouse buttons and keys"></p>

## Status

| Area | State |
|---|---|
| Menus, films, stage 1 | Run on Windows 11 and on Linux with Wine |
| Finishing stage 1, all other stages | Not tested |
| Water | Flicker fixed in the flooded village; other water rooms not tested |
| Two players | Not supported: only one Wii Remote is emulated |
| Sound | Works; quality not compared with the console |
| HDR | Written, but not tested on an HDR monitor |
| Ray tracing | Experimental; checked in one stage only |
| FSR and XeSS, with frame generation | Work on one computer (RX 6700 XT, Windows 11) in one stage |
| DLSS and DLSS Frame Generation | Written, but never run: no NVIDIA card was available |
| Texture HD+ | Planned for a later date |
| European and Japanese versions | Not supported |

## Requirements

- Windows 10 or 11 (64-bit), or Linux with Wine
- A processor with AVX2 and FMA, and a graphics card with Direct3D 11
- About 6 GB of free disk space
- Your own dump as RVZ (Zstandard), ISO or WBFS. ISO and WBFS also need the common key from your own Wii. No key is included here.

| Estimated | Processor | Graphics card | Memory |
|---|---|---|---|
| **Minimum** | Core i5-4570 or Ryzen 3 1200 | GTX 750 Ti or RX 460 | 8 GB |
| **Recommended** | Core i5-8400 or Ryzen 5 2600 | GTX 1060 6 GB or RX 580 | 16 GB |
| **Ray tracing, minimum** | Core i5-10400 or Ryzen 5 3600 | RTX 2060 or RX 6600 | 16 GB |
| **Ray tracing, recommended** | Core i5-12400 or Ryzen 5 5600 | RTX 3060 Ti or RX 6700 XT | 16 GB |

Only one computer has been measured, see the [guide](docs/GUIDE.md#system-requirements).

## Download and play

For Windows 10 or 11 (64-bit). You need no programming tools; the launcher gets what it needs.

1. Download the ZIP file from the [releases page](https://github.com/prevenx/darkside-recomp/releases).
2. Extract it into a folder of your own, such as `C:\Games\Darkside`. Do not start the launcher from inside the ZIP, and do not use `Program Files`.
3. Open `Launcher.exe`. The launcher is not signed, so Windows may show "Windows protected your PC". If you got the file from the page above, choose **More info → Run anyway**.
4. Follow the guide: choose your own dump, press **Install & build**, wait a few minutes, and play.

The download contains only the launcher. It builds the game on your computer from your dump.

<p align="center"><img src="docs/launcher-guide.png" width="70%" alt="First page of the installation guide, with its five steps on the left"></p>

## Build it yourself

You build the launcher, and the launcher builds the game from your dump. These steps are for Windows; [Linux is in the guide](docs/GUIDE.md#linux).

1. Clone into a folder with exactly the name `Source Code`. The launcher looks for the compiler there, and the result goes into a `Game` folder beside it.

   ```powershell
   git clone https://github.com/prevenx/darkside-recomp.git "DarksideRecomp\Source Code"
   ```

2. Download `llvm-mingw-20261215-ucrt-x86_64.zip` from the [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261215) and extract it into `Source Code\toolchain\`.

3. Build the launcher from inside `Source Code`:

   ```powershell
   powershell -ExecutionPolicy Bypass -File build.ps1
   ```

4. Open `Game\Launcher.exe` and follow the guide.

## If something goes wrong

- Open **Help** in the launcher and press **Start in safe mode**. It runs once with the lightest settings.
- **Copy report** on the same page copies your settings and the log, without your user name. Add it when you open an issue.
- **Install game → Back to previous build** returns to the build before the last one.

Please do not attach game files, keys or a built `darkside.exe` to an issue.

## More

- [Guide](docs/GUIDE.md): all settings, default controls, requirements, upscaling, Linux
- [Development](docs/DEVELOPMENT.md): how the project works, patches, texture packs, debugging

## Legal

This is a fan project. It is not affiliated with or approved by Capcom or Nintendo. *Resident Evil* and its characters belong to Capcom; *Wii* is a trademark of Nintendo. The logo and the other launcher artwork are drawn by `launcher/art.py` and contain nothing from the game. The comparison and prompt pictures show small parts of the game, which belong to Capcom.

This source code and the launcher artwork are free software under the [GNU General Public License, version 3](LICENSE). They come without any warranty. If you share a changed version, you must share its source code under the same licence. The licence does not cover the game: its code, data and pictures still belong to their owners, also after translation.

Hardware addresses were checked against [WiiBrew](https://wiibrew.org) and the table of IOS versions in [Dolphin](https://dolphin-emu.org). The compiler is [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), which is not part of this repository.
