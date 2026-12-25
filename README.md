# Zelda3 PSP

[Windastella/zelda3-psp](https://github.com/Windastella/zelda3-psp) is a fork of [snesrev/zelda3](https://github.com/snesrev/zelda3), the C reimplementation of *The Legend of Zelda: A Link to the Past*. This fork aims to bring the game to PlayStation Portable and add two-player local co-op over PSP Ad Hoc.

**Current status** — The repository contains the upstream game and desktop build tools. The PSP build and Ad Hoc multiplayer are planned. There is no playable PSP package yet.

## What this fork adds to the roadmap

| Goal | Planned behavior |
| --- | --- |
| Native PSP build | Package the game as `EBOOT.PBP` with PSP controls, display, audio, and offline saves. |
| Local co-op | One PSP hosts and a second joins over Ad Hoc without a router. Each player controls their own character in the same world. |
| Shared area transitions | Either player can lead both players through doors, stairs, screen boundaries, and warps. |

The first valid transition wins. Both players appear at the initiator's exact arrival position. If the guest reaches the stairs first, the host follows even if they choose another exit moments later. The host gets priority only when the game cannot determine who went first.

See [SPEC.md](SPEC.md) for the PSP build requirements, multiplayer rules, and acceptance tests.

## What comes from upstream

The playable single-player game, desktop builds, snapshots, replay tools, and optional enhancements such as widescreen, shaders, and item switching come from [snesrev/zelda3](https://github.com/snesrev/zelda3). PSP support for those optional enhancements is unconfirmed.

The upstream team adapted the PPU and DSP from [LakeSnes](https://github.com/elzo-d/LakeSnes) and drew on spannerism's Japanese Zelda 3 disassembly and other contributors' documentation of functions and variables.

## Running the desktop version

Use your own US ROM to extract the game resources into `zelda3_assets.dat`. After extraction, normal play no longer requires the ROM.

See [BUILDING.md](BUILDING.md) for Linux, macOS, and Nintendo Switch instructions.

<details>
<summary>Windows 64-bit setup</summary>

1. Install [Python](https://www.python.org/ftp/python/3.11.4/python-3.11.4-amd64.exe) with **Add to PATH** enabled.
2. Clone or download and extract this repository. Place your US ROM in the project root as `zelda3.sfc`.
3. Extract [TCC](https://github.com/FitzRoyX/tinycc/releases/download/tcc_20230519/tcc_20230519.zip) and [SDL2](https://github.com/libsdl-org/SDL/releases/download/release-2.28.2/SDL2-devel-2.28.2-VC.zip) into `third_party` so the folders are `third_party/tcc` and `third_party/SDL2-2.28.2`.
4. Run `get_python_libs.bat`, then `extract_assets.bat` to generate `zelda3_assets.dat`.
5. Run `run_with_tcc.bat` to build and launch `zelda3.exe`. Edit `zelda3.ini` to change settings.

</details>

<details>
<summary>Desktop controls and replay tools</summary>

Run `./zelda3` on Linux or macOS. An optional ROM path enables frame-by-frame verification against the original game code. Snapshots include input history so you can replay a session in turbo mode.

| Button | Key         |
| ------ | ----------- |
| Up     | Up arrow    |
| Down   | Down arrow  |
| Left   | Left arrow  |
| Right  | Right arrow |
| Start  | Enter       |
| Select | Right shift |
| A      | X           |
| B      | Z           |
| X      | S           |
| Y      | A           |
| L      | C           |
| R      | V           |

The keys can be reconfigured in `zelda3.ini`.

Additionally, the following commands are available:

| Key | Action                |
| --- | --------------------- |
| Tab | Turbo mode |
| W   | Fill health/magic     |
| Shift+W   | Fill rupees/bombs/arrows     |
| Ctrl+E | Reset            |
| P   | Pause (with dim)                |
| Shift+P   | Pause (without dim)                |
| Ctrl+Up   | Increase window size                |
| Ctrl+Down   | Decrease window size                |
| T   | Toggle replay turbo mode  |
| O   | Set dungeon key to 1  |
| K   | Clear all input history from the joypad log  |
| L   | Stop replaying a snapshot  |
| R   | Toggle between fast and slow renderer |
| F   | Display renderer performance |
| F1-F10 | Load snapshot      |
| Alt+Enter | Toggle Fullscreen     |
| Shift+F1-F10 | Save snapshot |
| Ctrl+F1-F10 | Replay the snapshot |
| 1-9 | Load a dungeon playthrough snapshot |
| Ctrl+1-9 | Run a dungeon playthrough in turbo mode |

</details>

## License

The code is distributed under the [MIT license](LICENSE.txt).
