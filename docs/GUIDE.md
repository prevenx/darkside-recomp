# Guide

Everything that did not fit on the [front page](../README.md): settings, controls, requirements and upscaling.

- [Settings](#settings)
- [Controls and prompts](#controls-and-prompts)
- [System requirements](#system-requirements)
- [DirectX 11, DirectX 12 and Vulkan](#directx-11-directx-12-and-vulkan)
- [Upscaling and frame generation](#upscaling-and-frame-generation)
- [Linux](#linux)

## Settings

### Launcher

- At the first start a guide leads you through the installation in five steps.
- Choose your dump or drop it onto the window; the launcher extracts, translates, compiles and tests the game.
- Four graphics presets (Low, Medium, High, Ultra), and every option can be changed on its own, from lists with plain names.
- Previews show the screen shape, the colors and the crosshair before you start the game.
- Works with mouse or keyboard, in a window or in full screen.
- Save backups, data patches, a safe mode and a report for bug reports.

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
- **Texture packs:** save the original textures, edit them, and put them back as PNG files. See [Texture packs](DEVELOPMENT.md#texture-packs).

### Picture

- Pictures between two game steps are calculated, so the game looks smooth but keeps the speed of the Wii (60 steps per second in menus, 30 in stages).
- Anisotropic and trilinear filtering, FXAA, sharpening, and a retro mode with sharp pixels.
- Brightness, contrast, gamma, saturation, color temperature and HDR output.
- Film look: dark corners and film grain. Texture sharpness from softer to sharper.

## Controls and prompts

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

### Prompts in the game

The game shows the keys and mouse buttons you really press, in the menus and during play. The dark parts of this picture were added to point out the prompts:

<p align="center">
  <img src="prompts-ingame.png" width="80%" alt="Prompts in the game: arrow keys select, mouse or Shift OK, Tab or C Back, right click to go left or right, key 1 to enter the game">
</p>

When the Wii version asks you to shake the remote, you see the reload key with shaking marks on both sides: press it instead.

Change a key in the launcher and the prompts change with it. Above are the default keys, below an example with other keys:

<p align="center">
  <img src="prompts-keys.png" width="80%" alt="The same prompts with the default keys and with Backspace, E, Space, right click and Ctrl">
</p>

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

## DirectX 11, DirectX 12 and Vulkan

The game is drawn with DirectX 11 calls. **DirectX 12** passes them through D3D11On12, which is part of Windows. **Vulkan** passes them through [DXVK](https://github.com/doitsujin/dxvk) (zlib licence), which is not part of this repository: put its 64-bit `d3d11.dll` and `dxgi.dll` next to `Launcher.exe`. If DirectX 12 cannot start, the game uses DirectX 11.

## Upscaling and frame generation

**Upscaling** draws the scene at a lower resolution and calculates the full picture from it and the pictures before. **Frame generation** puts a calculated picture between two drawn ones: movement looks smoother, but the aim does not react faster. Both need **DirectX 12** and Windows. Generated pictures switch HDR off.

The libraries belong to AMD, Intel and NVIDIA, are under their own licences and are **not part of this project**. The game runs without them; the options then stay off.

**With the launcher:** choose them in the guide or on the page **Install game**, accept the licence and let the launcher download them (AMD 87 MB, Intel 77 MB, NVIDIA 276 MB). They come straight from the addresses below, in exactly the versions named there, and are only used if their checksum is right.

**By hand:** download a library from its maker, read its licence, and put these files into a folder `upscalers` next to `Launcher.exe`:

| | From | Files |
|---|---|---|
| **AMD FSR** | [FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) (tested with 2.4.0) | `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll`, `amd_fidelityfx_framegeneration_dx12.dll` |
| **Intel XeSS** | [XeSS SDK](https://github.com/intel/xess) (tested with 3.0.2) | `libxess.dll`, `libxess_fg.dll`, `libxell.dll` |
| **NVIDIA DLSS** | [Streamline](https://github.com/NVIDIA-RTX/Streamline) (written for 2.14.16) | `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll`, `nvngx_dlss.dll`, `nvngx_dlssg.dll` |

NVIDIA's licence does not allow its files to be placed under an open source licence, so do not add any of these files to a copy of this repository.

Then choose DirectX 12 under **Display & HUD** and the upscaler under **Graphics**. Upscaling only gains speed if the render resolution is lower than your window: 2× is right for a 1440p window. The launcher tells you when a file is missing.

Measured in one scene (RX 6700 XT, 2560×1440, all effects on): 114 fps at 4× without upscaling, 121 with FSR 4, 138 with FSR 3 and 135 with XeSS, each from 2×. With FSR frame generation about 195 pictures per second were shown.

## Linux

Install CMake, Ninja and Wine. Clone as above, then extract `llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64.tar.xz` from the same page into `toolchain/`. Put your RVZ dump into the `Game` folder beside `Source Code`, and run:

```bash
./build.sh
```

`./build.sh launcher` builds only the launcher. Wine's own Direct3D is too slow for high frame rates; if Proton is installed, the launcher uses its DXVK.
