<p align="center"><img src="docs/banner.png" alt="Darkside Recomp: The Native PC Recompilation"></p>

# Darkside Recomp

An unofficial native PC version of the Wii game *Resident Evil: The Darkside Chronicles*, made by static recompilation. The game's PowerPC code is translated to C++ and compiled for x86-64, and a runtime written for this project takes the place of the Wii's hardware and system software.

> [!WARNING]
> **Experimental.** There are no ready-made builds yet, only the source code. Only the first part of the game has been tested, so expect bugs, and back up your saves.

> [!IMPORTANT]
> **No game files are included.** You need your own disc dump of the American version (`SBDE08`, revision 0). The translated game code and the finished `darkside.exe` contain parts of the game, so do not share them either.

## Features

| Feature | Available now |
|---|---|
| **Interactive launcher** | Installation from your own dump, settings with live previews, patches and save backups |
| **Widescreen and ultrawide** | 16:9, 16:10, 21:9, 32:9, 4:3 and 9:16, without stretching |
| **Ray tracing** (experimental) | Shadows and reflections, each with its own strength. Needs a strong graphics card, see [System requirements](#system-requirements) |
| **HD textures** | Automatic enlargement up to 4×, and support for your own texture packs |
| **High frame rate** | 60 to 360 fps or unlimited, at the original game speed |
| **High resolution** | 1× (480p) to 6× (2880p) |
| **Mouse and keyboard** | Mouse aiming, 20 configurable keys, seven crosshairs. The prompts in the game show your own keys instead of the Wii buttons |
| **DirectX 11, DirectX 12 or Vulkan** | Choose in the launcher under Display & HUD |
| **Upscaling** (experimental) | AMD FSR 4 and 3, Intel XeSS, NVIDIA DLSS (DLSS not tested). DirectX 12 only, and you add the libraries yourself, see [Upscaling and frame generation](#upscaling-and-frame-generation) |
| **Frame generation** (experimental) | AMD FSR, Intel XeSS, NVIDIA DLSS (DLSS not tested), under the same conditions |

### In development

This is **not part of the current version yet**:

| Feature | Plan |
|---|---|
| **Texture HD+** | An improved texture option, available at a later date |

### Interactive launcher

<p align="center">
  <img src="docs/launcher-graphics.png" width="49%" alt="Graphics page with the Low, Medium, High and Ultra presets">
  <img src="docs/launcher-crosshair.png" width="49%" alt="Crosshair page with seven styles and a preview">
</p>

- Choose your dump or drop it onto the window; the launcher extracts, translates, compiles and tests the game.
- Four graphics presets (Low, Medium, High, Ultra), and every option can be changed on its own, from lists with plain names.
- Previews show the screen shape, the colors and the crosshair before you start the game.
- Works with mouse or keyboard, in a window or in full screen.
- Save backups, data patches, a safe mode and a report for bug reports.

### Keyboard and mouse prompts

The game shows the keys and mouse buttons you really press, in the menus and during play. The dark parts of this picture were added to point out the prompts:

<p align="center">
  <img src="docs/prompts-ingame.png" width="80%" alt="Prompts in the game: arrow keys select, mouse or Shift OK, Tab or C Back, right click to go left or right, key 1 to enter the game">
</p>

When the Wii version asks you to shake the remote, you see the reload key with shaking marks on both sides: press it instead.

Change a key in the launcher and the prompts change with it. Above are the default keys, below an example with other keys:

<p align="center">
  <img src="docs/prompts-keys.png" width="80%" alt="The same prompts with the default keys and with Backspace, E, Space, right click and Ctrl">
</p>

### Widescreen and ultrawide

- Wider screens show more of the scene at the sides, and taller screens show more above and below. Nothing is stretched.
- **Match window** fits any monitor.
- The HUD can stay in the middle or move to the edges of the screen.
- Menus fill the whole screen: the background and frames grow with it, buttons and writing keep their shape and spread out.
- Films fill the screen too and lose a little at the edges. With **Films: Original shape** they are shown whole, with dark, blurred sides.

### Ray tracing and lighting

> [!WARNING]
> **Ray tracing is experimental and still has many bugs.** The worst flicker and the oddly dark areas are fixed in the tested stage, but others can still look wrong. If something looks wrong, turn off ray traced reflections first, then ray traced shadows.

- **Ray traced shadows** of characters, which replace the coarse original shadows.
- **Ray traced reflections** on dark and wet floors. This is the most demanding effect.
- **Ambient occlusion** and **volumetric light**.
- **Detail of the lighting** sets how finely all of these are calculated, from fast to finest.
- **Surface relief and gloss** for skin, cloth, wood and stone.

> [!NOTE]
> Ray tracing also needs a capable computer. It runs in ordinary shaders, so a card without ray tracing hardware can use it too, but that hardware does not make it faster. All of these effects are off by default.

### Textures

- **HD textures** enlarges the original textures up to 4× while you play and keeps their edges sharp.
- **Texture packs:** save the original textures, edit them, and put them back as PNG files. See [Texture packs](docs/DEVELOPMENT.md#texture-packs).

### Picture

- Pictures between two game steps are calculated, so the game looks smooth but keeps the speed of the Wii (60 steps per second in menus, 30 in stages).
- Anisotropic and trilinear filtering, FXAA, sharpening, and a retro mode with sharp pixels.
- Brightness, contrast, gamma, saturation, color temperature and HDR output.
- Film look: dark corners and film grain. Texture sharpness from softer to sharper.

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

## System requirements

| | Minimum | Recommended | Ray tracing, minimum | Ray tracing, recommended |
|---|---|---|---|---|
| **Processor** | Core i5-4570 or Ryzen 3 1200 | Core i5-8400 or Ryzen 5 2600 | Core i5-10400 or Ryzen 5 3600 | Core i5-12400 or Ryzen 5 5600 |
| **Graphics card** | GTX 750 Ti or RX 460 | GTX 1060 6 GB or RX 580 | RTX 2060 or RX 6600 | RTX 3060 Ti or RX 6700 XT |
| **Video memory** | 2 GB | 6 GB | 6 GB | 8 GB |
| **Memory** | 8 GB | 16 GB | 16 GB | 16 GB |
| **Preset** | Low | Medium | High (ray traced shadows) | Ultra (shadows and reflections) |
| **Screen** | 1280×720 | 1920×1080 | 1920×1080 | 2560×1440 |

**These are estimates.** Only one computer has been measured: a Ryzen 5 5600 with an RX 6700 XT and 16 GB of memory. With all ray tracing effects on, 4× resolution and a 2560×1440 window, it reached about 185 to 210 fps in the tested stage (Windows 11), with little difference between DirectX 11, DirectX 12 and Vulkan. If your computer is slower, turn off ray traced reflections first, then lower the render resolution.

Every computer also needs:

- Windows 10 or 11 (64-bit; tested on Windows 11), or Linux with Wine (tested with 11.23)
- A processor with AVX2 and FMA, and a graphics card with Direct3D 11 (feature level 11_0)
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

Prompts in French and Spanish show the right keys as pictures, but their sentences can still mention the Wii Remote.

## DirectX 11, DirectX 12 and Vulkan

The game is drawn with DirectX 11 calls. **DirectX 12** passes them through D3D11On12, which is part of Windows. **Vulkan** passes them through [DXVK](https://github.com/doitsujin/dxvk) (zlib licence), which is not part of this repository: put its 64-bit `d3d11.dll` and `dxgi.dll` next to `Launcher.exe`. If DirectX 12 cannot start, the game uses DirectX 11.

## Upscaling and frame generation

**Upscaling** draws the scene at a lower resolution and calculates the full picture from it and the pictures before. **Frame generation** puts a calculated picture between two drawn ones: movement looks smoother, but the aim does not react faster. Both need **DirectX 12** and Windows. Generated pictures switch HDR off.

The libraries belong to AMD, Intel and NVIDIA, are under their own licences and are **not part of this project**. The game runs without them; the options then stay off. To use one, download it from its maker, read its licence, and put these files into a folder `upscalers` next to `Launcher.exe`:

| | From | Files |
|---|---|---|
| **AMD FSR** | [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) (tested with 2.4.0) | `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`, `amd_fidelityfx_framegeneration_dx12.dll` |
| **Intel XeSS** | [XeSS SDK](https://github.com/intel/xess) (tested with 3.0.2) | `libxess.dll`, `libxess_fg.dll`, `libxell.dll` |
| **NVIDIA DLSS** | [Streamline](https://github.com/NVIDIA-RTX/Streamline) (written for 2.14.16) | `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `nvngx_dlss.dll`, `nvngx_dlssg.dll` |

NVIDIA's licence does not allow its files to be placed under an open source licence, so do not add any of these files to a copy of this repository.

Then choose DirectX 12 under **Display & HUD** and the upscaler under **Graphics**. Upscaling only gains speed if the render resolution is lower than your window: 2× is right for a 1440p window. The launcher tells you when a file is missing.

Measured in one scene (RX 6700 XT, 2560×1440, all effects on): 114 fps at 4× without upscaling, 121 with FSR 4, 138 with FSR 3 and 135 with XeSS, each from 2×. With FSR frame generation about 195 pictures per second were shown.

## If something goes wrong

- Open **Help** in the launcher and press **Start in safe mode**. It runs once with the lightest settings.
- **Copy report** on the same page copies your settings and the log, without your user name. Add it when you open an issue.
- **Install game → Back to previous build** returns to the build before the last one.

Please do not attach game files, keys or a built `darkside.exe` to an issue.

## Documentation

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) explains how the project works, where everything is, how to write patches and texture packs, and the debugging options.

## Legal

This is a fan project. It is not affiliated with or approved by Capcom or Nintendo. *Resident Evil* and its characters belong to Capcom; *Wii* is a trademark of Nintendo. The logo and the other launcher artwork are drawn by `launcher/art.py` and contain nothing from the game. The pictures of the prompts show small parts of the game, which belong to Capcom.

This source code and the launcher artwork are free software under the [GNU General Public License, version 3](LICENSE). They come without any warranty. If you share a changed version, you must share its source code under the same licence. The licence does not cover the game: its code, data and pictures still belong to their owners, also after translation.

Hardware addresses were checked against [WiiBrew](https://wiibrew.org) and the table of IOS versions in [Dolphin](https://dolphin-emu.org). The compiler is [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), which is not part of this repository.
