# Development notes

## From disc to program

The launcher does all of this on the player's computer (`launcher/build.cpp`):

1. Check the disc ID and the SHA-256 of `main.dol`.
2. Extract the game data to `Game/game/DATA`.
3. Translate the PowerPC code to C++ (`launcher/recomp.cpp`).
4. Compile it together with the runtime, whose source is stored inside `Launcher.exe`.
5. Start the result in a hidden window for 120 pictures.
6. Only if that works, replace `darkside.exe`. The previous one becomes `darkside.old.exe`.

Finished parts stay in `Game/build`, so an interrupted installation goes on from there.

Each guest function becomes `u32 f_XXXXXXXX(Ctx* c, u32 pc)`. It returns the next guest address to run. If a call comes back somewhere unexpected (context switch, interrupt, `longjmp`), the host stack unwinds to the dispatcher in `runtime/core.cpp`, which goes on from that address.

## Folders

```
DarksideRecomp/
├─ Source Code/     this repository
│  ├─ launcher/     launcher, disc reader, translator, installation
│  ├─ runtime/      replacement for the Wii's hardware and system
│  ├─ tools/        reference translator, function hooks, analysis scripts
│  ├─ toolchain/    llvm-mingw, not in Git
│  └─ build/        temporary, not in Git; contains translated game code
└─ Game/            the result, with your dump, game data, saves and settings; never publish it
```

## Source files

| File | Purpose |
|---|---|
| `launcher/ui.cpp` | Pages and settings |
| `launcher/draw.cpp` | Drawing with Direct2D |
| `launcher/build.cpp` | Installation, download of the compiler and of the upscaler libraries |
| `launcher/disc.cpp` | ISO, WBFS and RVZ, including Zstandard and AES decoding |
| `launcher/recomp.cpp` | PowerPC to C++ translator |
| `launcher/art.py` | Draws the files in `launcher/assets/` (needs NumPy, Pillow and Liberation Serif) |
| `runtime/core.cpp` | Memory, dispatcher, exceptions, boot |
| `runtime/hw.cpp` | Hardware registers |
| `runtime/ios.cpp` | Disc, saves and other IOS services |
| `runtime/dsp.cpp` | Sound mixer |
| `runtime/window.cpp` | Window and sound output |
| `runtime/hooks.cpp` | Native replacements for guest functions, including the Wii Remote |
| `runtime/gx.cpp` | Records GPU commands as frames, recognises the HUD, matches objects between frames |
| `runtime/gx_tev.cpp` | Material shaders |
| `runtime/render.cpp` | Draws on its own thread, in between two game frames; opens DirectX 11 or, through D3D11On12, DirectX 12 |
| `runtime/upscale.cpp`, `upscale.h` | FSR, XeSS and DLSS: loads the libraries, upscaling, frame generation |
| `runtime/fx.cpp`, `fx_shaders.h`, `bvh.cpp` | Ambient occlusion, ray tracing, volumetric light |
| `runtime/prompts.cpp` | Shows mouse and keys instead of Wii buttons, in the pictures and the English sentences |
| `runtime/hdtex.cpp` | Texture enlargement, texture packs and texture export |
| `runtime/patches.cpp` | Data patches |
| `runtime/settings.cpp` | Reads `settings.ini` |
| `tools/recomp.py` | Reference translator in Python |
| `tools/hooks.txt` | Guest functions that are replaced |

## Things to know before changing code

- The two translators must give the same output, byte for byte. `tools/dev/check_launcher.sh` compares them. It also tests ISO, WBFS and split WBFS with a small disc made with an invented key. It needs Linux, Wine, Python, `openssl` and extracted game data.
- The keys and limits in `runtime/settings.cpp` must match `g_opt` and `KEYS` in `launcher/ui.cpp`.
- After a change in `runtime/` or `tools/hooks.txt`, build the launcher again, because it carries these files. Then use **Install game → Only build again**, or run `Launcher.exe --install` without a dump.
- Known simplifications are marked `shortcut:` in the code.

## Frame rate

The game logic always runs at the speed of the Wii. Pictures in between are calculated from the positions before and after, so a high frame rate does not speed anything up. The price is a delay of one game frame. The crosshair does not have this delay, because it is drawn from the latest mouse position.

Matching the objects of two frames and sorting triangles for ray tracing can take 20 ms. This runs in `seal_thread()` in `runtime/gx.cpp`, so the game does not wait for it.

## Wide menus

`group_hud()` in `runtime/gx.cpp` decides what happens to each flat drawing. `wide_art()` lists the backgrounds, frames and scan lines by the hash of their picture; these are stretched. Everything else forms groups of parts that touch, and each group moves away from the middle without changing its shape. The game still tests the old places, so `pointer_to_game()` moves the pointer back by as much as the part under it was moved. Films are recognised by their 640 wide pictures, stills by 853. The marks and the flash of a shot and the trail of the laser belong to the crosshair (`d.cross = 5`) and are not moved as a group.

## Upscaling and frame generation

`runtime/upscale.cpp` loads the libraries from `upscalers\` when the game starts. It declares the few structures it needs itself, so no SDK is needed to build. A missing or unsupported library is written to the log and the game runs on without it.

The launcher downloads them from their makers (`LIBRARIES` in `launcher/build.cpp`): address, size and SHA-256 of each file, and which parts are needed. To move to a new version, change all of these together and test the game with it. Never add the files themselves to this repository.

- Only in DirectX 12 mode: the D3D11 pictures are lent to D3D12 through D3D11On12.
- `draw_motion()` in `render.cpp` writes the motion of every point, `enlarge()` calls the upscaler after the last drawing of the scene. The lighting comes before that; the HUD and effects over the whole screen come afterwards, in full size. The projection is shifted by less than a pixel each picture (Halton 2, 3).
- With frame generation the library creates the swap chain. `draw_bare()` keeps a copy of the picture without the HUD.
- DLSS was written from the Streamline documentation and never ran on an NVIDIA card.

## Texture packs

1. Turn on **Save original textures** (`tex_dump=1`) and play. The textures you meet are written to `textures\original\NAME.png`.
2. Edit them, and save them under the same name in `textures\hd`.
3. Turn on **HD textures** (`tex_hd=1`). Your pictures are used first; all other textures are enlarged automatically.

The original textures belong to Capcom. Do not publish them.

**Texture HD+**, an improved texture option, is planned and will be available at a later date.

## Patches

Put `NAME.ini` into the `patches` folder beside the launcher. It then appears on the **Patches** page.

```ini
[patch]
name=Name of the patch
info=What it does
author=Who made it

[start]
80512340=3F800000

[always]
80512344=0000270F
```

Addresses and values are hexadecimal. `[start]` is written once before the game starts, `[always]` on every frame. The addresses above are only examples.

Only data can be changed this way. A change to game code belongs in `tools/hooks.txt` and `runtime/hooks.cpp`, followed by a new build.

## Launcher commands

| Command | Purpose |
|---|---|
| `--install [DUMP] [--key FILE]` | Installation without a window; without a dump it only builds again |
| `--translate MAIN.DOL FOLDER` | Writes only the translated C++ |
| `--extract DUMP FOLDER KEYFILE` | Extracts only the data |
| `--library fsr` (or `xess`, `dlss`) | Downloads that library without a window; the licence of its maker applies |
| `--shot FILE.png PAGE WIDTH HEIGHT [X Y [SCROLL [click]]]` | Saves a picture of a launcher page; page -1 is the menu, 9 to 13 the steps of the guide. `-3 WIDTH HEIGHT SECONDS` is the splash screen |

## Environment variables for debugging

| Variable | Effect |
|---|---|
| `DC_SPEED=n[:t]` | Game clock runs n times as fast, until second t |
| `DC_AUTO="button:start:period[:x:y[:end]],..."` | Automatic input. 800 = A, 400 = B, 10000 = shake, 20000 = sweep the aim |
| `DC_MARK=file1,file2,...` | Times in `DC_AUTO` may be `1000*n+s`: s seconds after file n was opened |
| `DC_SHOTS=n` | Saves a picture every n fields |
| `DC_BURST=second:n` | Saves n pictures in a row |
| `DC_CAP=field` | Records every drawing of one frame |
| `DC_LOOKS=step`, `DC_SHAPES=step` | Pictures of each effect, or of each screen shape |
| `DC_COST=1` | GPU time of each effect |
| `DC_PROF=t` | CPU profile from second t, in `profile.txt` |
| `DC_PCM=file` | Saves the sound instead of playing it |
| `DC_AX=t`, `DC_IOS` | Traces sound, or IOS requests |
| `DC_NAND=folder`, `DC_INI=file` | Other save folder, or other settings file |
| `DC_STATE=second` | Prints the state of the system |
| `DC_RAM=file`, `DC_RAMS`, `DC_PEEK`, `DC_POKE` | Saves, reads and changes memory |
| `DC_WATCH=address` | Logs every write that changes a word |
| `DC_CROSS=1` | Records new square textures, to find other crosshairs |
| `DC_SMOKE=n` | Hidden window, ends after n pictures |

When you measure speed, first make sure that no other program is using the graphics card.
