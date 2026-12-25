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

## Development

- `make -j"$(nproc)" zelda3` compiles the executable without a ROM or assets. CI uses this target.
- `make clean_obj` removes the executable and object files while keeping assets.
- `make clean` also deletes generated resources, including `zelda3_assets.dat`. Keep a backup if you cannot regenerate it.

# Building for PSP

The PSP build cross-compiles the game with a [pspdev](https://github.com/pspdev/pspdev) toolchain and packages it as `EBOOT.PBP`. The PSP build uses SDL2 (bundled with pspdev) and the SDL2 PSP GE renderer; desktop OpenGL output and the enhanced 4x4 mode7 renderer are disabled on PSP.

## Prerequisites

- A pspdev toolchain that includes PSPSDK and the SDL2 port. Prebuilt toolchains are published at <https://github.com/pspdev/pspdev/releases>.
- Python 3 with Pillow and PyYAML on the host machine to extract `zelda3_assets.dat`. The current PSP build loads an already extracted `zelda3_assets.dat` placed next to the EBOOT; on-PSP first-run conversion from `ms0:/roms/zelda3.sfc` is specified in [SPEC.md](SPEC.md) but is not implemented yet.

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

   The game reads `zelda3_assets.dat`, `zelda3.ini`, and stores saves in `saves/` relative to the directory containing `EBOOT.PBP`. If `zelda3_assets.dat` is missing, the game shows an error on the PSP screen instead of starting (first-run conversion from `ms0:/roms/zelda3.sfc` is still on the roadmap in [SPEC.md](SPEC.md)).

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

- Single-player play works without WLAN; Ad Hoc co-op is not implemented yet.
- `EnhancedMode7 = 1` in `zelda3.ini` is ignored on PSP because the 4x4 mode7 texture exceeds the PSP renderer's 512x512 texture limit.
- `OutputMethod` is always SDL on PSP; `Shader` only applies to desktop OpenGL builds.
- Saves are written to `ms0:/PSP/GAME/<folder>/saves/` next to the EBOOT.
