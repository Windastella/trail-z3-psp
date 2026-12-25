# Zelda3 PSP

[Windastella/zelda3-psp](https://github.com/Windastella/zelda3-psp) is a fork of [snesrev/zelda3](https://github.com/snesrev/zelda3), the C reimplementation of *The Legend of Zelda: A Link to the Past*. This fork aims to bring the game to PlayStation Portable and add two-player local co-op over PSP Ad Hoc.

**Current status** — Linux and PSP build targets are supported. The PSP build packages the game as `EBOOT.PBP` with PSP controls, display, audio, offline saves, first-run game data setup, and the controller-driven connection launcher (Single Player, Host Game, Join Game, and Options). Host/Join establish the Ad Hoc session and lobby; two-player shared-world gameplay is still planned.

## What this fork adds to the roadmap

The launcher, its Options screen (including the FPS counter toggles), and first-run game data setup are implemented. Two-player co-op gameplay over Ad Hoc remains planned.

| Goal | Planned behavior |
| --- | --- |
| Native PSP build | Package the game as `EBOOT.PBP` with PSP controls, display, audio, and offline saves. |
| [PlayStation button prompts](SPEC.md#playstation-button-prompts) | Show ×, ○, □, and △ in the launcher and in-game instructions. Gameplay prompts follow the player’s PSP bindings. |
| [First-run setup](SPEC.md#first-run-game-data-setup) | If game data is missing, prompt for `ms0:/roms/zelda3.sfc` on PSP and automatically convert it to `zelda3_assets.dat`. Later launches reuse the assets. |
| [Connection launcher](SPEC.md#connection-launcher) | Choose offline play, host a session, or join a nearby host from a controller-driven menu. |
| Local co-op | One PSP hosts and a second joins over Ad Hoc without a router. Each player controls their own character in the same world. |
| Shared area transitions | Either player can lead both players through doors, stairs, screen boundaries, and warps. |

The first valid transition wins. Both players appear at the initiator's exact arrival position. If the guest reaches the stairs first, the host follows even if they choose another exit moments later. The host gets priority only when the game cannot determine who went first.

See [SPEC.md](SPEC.md) for the PSP build requirements, multiplayer rules, and acceptance tests.
See [BUILDING.md](BUILDING.md) for Linux and PSP build and installation instructions.

## What comes from upstream

The playable single-player game, desktop builds, snapshots, replay tools, and optional enhancements such as widescreen, shaders, and item switching come from [snesrev/zelda3](https://github.com/snesrev/zelda3). PSP support for those optional enhancements is unconfirmed.

The upstream team adapted the PPU and DSP from [LakeSnes](https://github.com/elzo-d/LakeSnes) and drew on spannerism's Japanese Zelda 3 disassembly and other contributors' documentation of functions and variables.

## Running on Linux

Use your own US ROM to extract the game resources into `zelda3_assets.dat`. After extraction, normal play no longer requires the ROM.

See [BUILDING.md](BUILDING.md) for dependencies and build commands.

<details>
<summary>Desktop controls and replay tools</summary>

Run `./zelda3` on Linux. An optional ROM path enables frame-by-frame verification against the original game code. Snapshots include input history so you can replay a session in turbo mode.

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
| P   | Pause                |
| Shift+P   | Pause                |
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
