# Building on Linux

Linux and PSP are the supported build targets. The following commands use Ubuntu.

## Dependencies

```sh
sudo apt update
sudo apt install build-essential libsdl2-dev python3 python3-pil python3-yaml
```

The Python packages are only needed to extract assets. On other distributions, install a C compiler, GNU Make, SDL2 development files (including `sdl2-config`), Python 3, Pillow, and PyYAML.

## Build and run

From the repository root, place your US ROM at `zelda3.sfc` or supply a previously extracted `zelda3_assets.dat`. Then run

```sh
make -j"$(nproc)"
./zelda3
```

The default build extracts assets only when `zelda3_assets.dat` is missing. Normal play uses the extracted file.

When started, the launcher checks for `zelda3_assets.dat` first. If it is missing and `roms/zelda3.sfc` (or `zelda3.sfc`) is present, the launcher runs `assets/restool.py` with `--output` to write a temporary file, validates it, and renames it into place. The launcher also provides Single Player, Host Game, Join Game, and Options; on Linux, Host/Join use a simulated peer so the lobby UI can be exercised without PSP hardware (set `ZELDA3_SIM_NO_HOSTS=1` to test the empty scan state). The Options screen toggles the in-game FPS counter (also `DisplayPerf` in `zelda3.ini`) and the window-title FPS counter (`DisplayPerfInTitle`).

## Development

- `make -j"$(nproc)" zelda3` compiles the executable without a ROM or assets. CI uses this target.
- `make clean_obj` removes the executable and object files while keeping assets.
- `make clean` also deletes generated resources, including `zelda3_assets.dat`. Keep a backup if you cannot regenerate it.

# Building for PSP

The PSP build cross-compiles the game with a [pspdev](https://github.com/pspdev/pspdev) toolchain and packages it as `EBOOT.PBP`. The PSP build uses SDL2 (bundled with pspdev) and the SDL2 PSP GE renderer; desktop OpenGL output and the enhanced 4x4 mode7 renderer are disabled on PSP.

## Prerequisites

- A pspdev toolchain that includes PSPSDK and the SDL2 port. Prebuilt toolchains are published at <https://github.com/pspdev/pspdev/releases>.
- Python 3 with Pillow and PyYAML on the host machine to extract `zelda3_assets.dat`. The launcher checks for `zelda3_assets.dat` next to the EBOOT and looks for a ROM at `ms0:/roms/zelda3.sfc` when it is missing. On-device conversion uses a compatible `zelda3_assets.bps` next to the EBOOT via `ApplyBps`; if no patch is present, extract `zelda3_assets.dat` on the host and copy it next to `EBOOT.PBP`.

Point `PSPDEV` at the toolchain and put its `bin` directory on your `PATH`:

```sh
export PSPDEV=/path/to/pspdev
export PATH="$PSPDEV/bin:$PATH"
psp-config --pspsdk-path   # sanity check
```

## Clean build

```sh
make -f Makefile.psp clean
make -f Makefile.psp -j"$(nproc)"
```

`make psp`, `make psp_clean`, and `make psp_pkg` are shortcuts for the same commands.

`package.json` tracks the project version and provides npm script shortcuts (Node.js is optional; the Makefiles do not depend on it):

```sh
npm run build          # Linux build (alias: npm run build:linux)
npm run build:psp      # PSP build
npm run package:psp    # PSP build + staged build/psp/Zelda3/
npm run clean          # Linux object/executable cleanup (alias: npm run clean:linux)
npm run clean:psp      # remove build/psp
npm run version        # print the version from package.json
```

The version in `package.json` is written to `APP_VER` in the PSP `PARAM.SFO`. Use `npm version patch|minor|major` to bump it.

## Output

- `build/psp/EBOOT.PBP` — bootable PSP package (the ELF is also at `build/psp/zelda3_psp.elf`).
- `make -f Makefile.psp pkg` stages an install directory at `build/psp/Zelda3/` containing `EBOOT.PBP`, `zelda3.ini`, and `zelda3_assets.dat` if it already exists in the repository root.

## Installation under `PSP/GAME/`

1. On Linux, extract the game resources from your US ROM first (if you have not already):

   ```sh
   make zelda3_assets.dat
   ```

2. Copy the package to the memory stick. The folder name can be anything; this example uses `Zelda3`:

   ```text
   ms0:/PSP/GAME/Zelda3/EBOOT.PBP
   ms0:/PSP/GAME/Zelda3/zelda3_assets.dat
   ms0:/PSP/GAME/Zelda3/zelda3.ini          (optional; defaults are used otherwise)
   ```

   The game reads `zelda3_assets.dat`, `zelda3.ini`, and stores saves in `saves/` relative to the directory containing `EBOOT.PBP`. If `zelda3_assets.dat` is missing, the launcher shows the expected ROM path (`ms0:/roms/zelda3.sfc`) with **Check Again** and **Quit**. Place a supported US ROM there to convert it on-device (with `zelda3_assets.bps` beside the EBOOT), or copy `zelda3_assets.dat` next to `EBOOT.PBP`.

3. Launch **Zelda 3 PSP** from the PSP XMB (**Game → Memory Stick**). Press **HOME** to exit to the XMB.

## PSP controls

| PSP button | Game control |
| --- | --- |
| D-pad / Analog stick | Move |
| Cross | B |
| Circle | A |
| Square | Y |
| Triangle | X |
| L | L |
| R | R |
| Start | Start |
| Select | Select |

The gamepad bindings can be changed with the `[GamepadMap]` section of `zelda3.ini`.

## PSP notes

- The launcher opens before gameplay with **Single Player**, **Host Game**, **Join Game**, **Options**, and **Quit**. Single-player play works without WLAN; Host Game and Join Game use PSP Ad Hoc and require WLAN enabled. See [Playing together](README.md#playing-together) for the co-op controls and save rules.
- **Options** toggles the in-game FPS counter and, on desktop builds, the window-title FPS counter. The same defaults can be set with `DisplayPerf` and `DisplayPerfInTitle` in `zelda3.ini`.
- `EnhancedMode7 = 1` in `zelda3.ini` is ignored on PSP because the 4x4 mode7 texture exceeds the PSP renderer's 512x512 texture limit.
- `OutputMethod` is always SDL on PSP; `Shader` only applies to desktop OpenGL builds.
- Saves are written to `ms0:/PSP/GAME/<folder>/saves/` next to the EBOOT.

## Testing co-op on Linux

Run `tests/coop.sh` from the repository root with `zelda3_assets.dat` available. It starts two headless Linux processes using the gameplay packet protocol over loopback. The test uses temporary save directories and a Chapter 1 replay. It checks host SRAM transfer, guest save isolation, independent controls and item selection, packet retries, guest-led travel, and movement after arrival.

The normal Linux lobby uses a simulated peer. Choose **Host Game** to try both players on one keyboard. Player one uses the configured controls. Player two uses keypad 8/2/4/6 for movement, J/K for B/Y, L/O for A/X, U/I for Select/Start, and Q/E for the shoulders.

For a two-process test, set the same `ZELDA3_COOP_PORT` in both processes. Use an available pair of consecutive loopback UDP ports. Run separate copies of the game with separate save folders. Choose Host on one and Join on the other. The Linux lobbies are simulated until the game starts, so coordinate starting them within six seconds of each other.
