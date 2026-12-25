# Building on Linux

Linux is the only supported build target. The following commands use Ubuntu.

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
