# Building TRAIL on Linux

Run these commands from the repository root on a Linux host. PSP is the release target. The native Linux executable is for development and testing.

## Build the PSP release

Install the build and packaging tools on Ubuntu.

```sh
sudo apt update
sudo apt install build-essential zip
```

Install a Linux PSPDEV toolchain for your host architecture, including PSPSDK and the PSP SDL2 port. [PSPDEV installation guide](https://pspdev.github.io/installation.html) · [Prebuilt toolchains](https://github.com/pspdev/pspdev/releases)

Point `PSPDEV` to the extracted directory containing `bin/psp-gcc` and `psp/`. Replace `"$HOME/pspdev"` if you installed it elsewhere.

```sh
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"

psp-gcc --version
psp-config --pspsdk-path
test -f "$PSPDEV/psp/lib/libSDL2.a"
```

If the SDL2 check fails, install the PSP SDL2 port into this toolchain. Linux's `libsdl2-dev` is for the native executable.

### Build and package

```sh
make -f Makefile.psp -j"$(nproc)"
```

The executable is `build/psp/EBOOT.PBP`. The build stages the Memory Stick layout in `output/` and creates `output/TRAIL-v<version>.zip` using the version from `package.json`. The ZIP contains `INSTALL.txt`, `LICENSE.txt`, `PSP/GAME/TRAIL/EBOOT.PBP`, `PSP/GAME/TRAIL/zelda3.ini`, an empty `PSP/GAME/TRAIL/roms/` folder, and the desktop converter under `PSP/GAME/TRAIL/tools/` (the helper scripts plus the tracked `assets/` extractor sources and `other/3x5_font.png`). Generated game data is never packaged.

To stage a launch directory for PPSSPP, run

```sh
make -f Makefile.psp -j"$(nproc)" pkg
```

Open `build/psp/TRAIL/EBOOT.PBP` in PPSSPP after placing your extracted assets beside it. Both PSP targets stage the desktop converter and build from a fresh checkout without game data. See [INSTALL.txt](INSTALL.txt) for installation and save migration.

Run `make -f Makefile.psp clean` before rebuilding with a different toolchain or when you need a clean PSP build. It deletes `build/psp/`, including saves in the PPSSPP staging directory. Back those up first.

## Prepare local game data

To extract assets on Ubuntu, install the Python dependencies.

```sh
sudo apt install python3 python3-pil python3-yaml
```

Place your own supported US ROM at `zelda3.sfc` in the repository root and run

```sh
make zelda3_assets.dat
```

You can also place a compatible, previously extracted `zelda3_assets.dat` in the repository root. A subsequent PSP build copies it into the Memory Stick staging folder, and `pkg` also copies it into the PPSSPP launch directory. Release ZIPs exclude game data. For on-device conversion with a compatible `zelda3_assets.bps` patch, follow [INSTALL.txt](INSTALL.txt).

The release package also includes the one-click desktop converter (`tools/extract_assets.py` with `extract_assets.sh`, `extract_assets.bat`, and `README.txt`). It wraps the same `assets/restool.py` extractor for computers without a source checkout, finds the ROM in `tools/roms/`, `roms/`, beside `EBOOT.PBP`, or in the Memory Stick root `roms/`, and writes `zelda3_assets.dat` beside `EBOOT.PBP`. `Makefile.psp` stages only the tracked extractor sources listed in `EXTRACTOR_FILES`, plus `other/3x5_font.png`, so locally generated files in `assets/` never reach the package. Add any new tracked extractor input, such as `palette_usage.bin`, to `EXTRACTOR_FILES`; the converter creates `assets/sprites/` at runtime.

To test the packaged converter after preparing your reference `zelda3_assets.dat` above, build the ZIP and run the converter from an extraction directory:

```sh
make -f Makefile.psp
ver=$(sed -n 's/^  "version": "\([^"]*\)".*/\1/p' package.json)
tmp=$(mktemp -d)
unzip -q "output/TRAIL-v$ver.zip" -d "$tmp"
cp zelda3.sfc "$tmp/PSP/GAME/TRAIL/roms/zelda3.sfc"
"$tmp/PSP/GAME/TRAIL/tools/extract_assets.sh"
cmp "$tmp/PSP/GAME/TRAIL/zelda3_assets.dat" zelda3_assets.dat
```

The files must be identical. Confirm with `unzip -l "output/TRAIL-v$ver.zip"` that the archive contains no ROM or `zelda3_assets.dat`; the packaged `roms/` folder is an empty directory entry.

## Build the native Linux executable

On Ubuntu, install the native build dependencies and compile.

```sh
sudo apt install build-essential libsdl2-dev
make -j"$(nproc)" zelda3
```

CI uses this compile-only target and needs no game data. To run the executable, place `zelda3_assets.dat` beside it and run `./zelda3`. The default `make` target also runs asset extraction when `zelda3_assets.dat` is missing.

Use `make clean_obj` to clear native build outputs and keep assets. The broader `make clean` target also deletes generated resources, including `zelda3_assets.dat`.

Node.js is optional. `npm run build:linux`, `npm run build:psp`, and `npm run package:psp` wrap the Make targets above.

## Linux development checks

- Run `bash tests/viewport.sh` to check the full-panel 480x272 viewport geometry and render-height helpers.
- Run `bash tests/single_player.sh` with `zelda3_assets.dat` available to check single-player startup and save handling with alignment sanitization. Read unaligned values from byte buffers using `WORD()`, `DWORD()`, or `memcpy`. Misaligned loads can fault on PSP.
- Run `bash tests/coop.sh` with `zelda3_assets.dat` available to test live joins, host-controlled transitions, packet retries, save isolation, and the guest's local room rebuild. It runs two headless Linux processes over loopback UDP.
- For a manual two-process test, use separate game and save folders. Set the same `ZELDA3_COOP_PORT` on both copies, using the first port of a free consecutive pair of loopback UDP ports. Choose **Host Game** on one copy and **Join Game** on the other. The desktop launcher simulates lobby discovery.
