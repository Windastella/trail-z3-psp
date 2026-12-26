# <img src="other/trail-logo.png" alt="TRAIL" width="360">

*Two-player Reimplementation with an Ad Hoc Input Link*

TRAIL is a fork of [snesrev/zelda3](https://github.com/snesrev/zelda3), the C reimplementation of *The Legend of Zelda: A Link to the Past*. This fork aims to bring the game to PlayStation Portable and add two-player local co-op over PSP Ad Hoc.

**Current status** — Linux and PSP build targets are supported. The PSP build packages the game as `EBOOT.PBP` with PSP controls, display, audio, offline saves, and the controller-driven connection launcher (Single Player, Host Game, Join Game, and Options). Two-player Ad Hoc gameplay is experimental.

## Known issues

- The opening outdoor rain scene runs slowly on PSP.
- Later areas tested so far appear to run well. A full playthrough has yet to be completed.

## Playing together

1. Use the same build and game data on both systems. Enable WLAN and choose **Host Game** on the PSP whose save you want to play. The host starts the game immediately and keeps one Ad Hoc slot open.
2. On the second PSP choose **Join Game**, select the host, and choose **Ready**. Player 2 joins at the next safe point in the host's game. The host controls file selection and shared story prompts.
3. Once Player 2 joins, the pale marker identifies the host and the green marker identifies the guest. Each player has their own viewport, and each PSP renders its own player's view. Either player can lead an area transition.
4. Press **Start** to choose an item for your own character. Use unassigned **L/R** buttons to cycle items. Each PSP displays its local item in the HUD.

The host owns the save, story progression, upgrades, and unlocked items. Health, magic, and consumables are shared. Players can equip different tools from that inventory. The guest's selections last for the session and their local save stays untouched.

Co-op has been tested in PPSSPP through the opening house exit. Physical PSP play and full campaign compatibility are unverified. Some scripted interactions, enemy targeting, and puzzles still focus on the host. If Player 2 leaves or the connection drops, the host continues solo from the current game and reopens the slot; Player 2 returns to the launcher and can rejoin with a fresh snapshot. Use the normal in-game save system. Co-op disables desktop snapshots, turbo, and cheats.

## Major changes from upstream

| Change | What TRAIL adds |
| --- | --- |
| Native PSP build | Package the game as `EBOOT.PBP` with PSP controls, audio, offline saves, and a Memory Stick installer layout. |
| PSP rendering | Choose native GU rendering or SDL presentation with the software PPU. GU uses software compositing for effects that need it. |
| [Connection launcher](SPEC.md#connection-launcher) | Choose offline play, host a session, or join a nearby host from a controller-driven menu. |
| Local co-op | Two PSPs connect over Ad Hoc. Each player has their own camera and equipment selections in the shared world. |
| Drop-in and drop-out | A guest can join an ongoing game from a live snapshot. If the guest leaves or disconnects, the host can keep playing and accept another join. |
| Shared area transitions | Either player can lead both players through doors, stairs, screen boundaries, and warps. |

The first valid transition wins. Both players appear at the initiator's exact arrival position. If the guest reaches the stairs first, the host follows even if they choose another exit moments later. The host gets priority only when the game cannot determine who went first.

See [SPEC.md](SPEC.md) for the PSP build requirements, multiplayer rules, and acceptance tests.
See [BUILDING.md](BUILDING.md) for Linux and PSP build and installation instructions.

## Credits

- **snesrev and the Zelda3 contributors** developed the upstream C reimplementation, including the single-player game, desktop builds, snapshots, replay tools, and enhancements such as widescreen, shaders, and item switching. [snesrev/zelda3](https://github.com/snesrev/zelda3)
- **elzo_d and the LakeSnes contributors** developed the emulator code that the Zelda3 team adapted for its PPU and DSP. [LakeSnes](https://github.com/elzo-d/LakeSnes)
- **spannerism and the Zelda 3 reverse-engineering contributors** provided the Japanese disassembly and documentation that informed the upstream project.
- **Windastella and the PSP port contributors** brought the reimplementation to PSP and added Ad Hoc co-op. TRAIL continues that work under a new name. [Original PSP fork](https://github.com/Windastella/zelda3-psp)

See [LICENSE.txt](LICENSE.txt) for the original copyright notices and license terms.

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
