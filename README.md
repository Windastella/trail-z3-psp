# <img src="other/trail-logo.png" alt="TRAIL" width="360">

*Two-player Reimplementation with an Ad Hoc Input Link*

TRAIL brings the [snesrev/zelda3](https://github.com/snesrev/zelda3) reimplementation of *The Legend of Zelda: A Link to the Past* to PSP, with widescreen solo play and experimental two-player Ad Hoc co-op.

TRAIL prioritizes PSP gameplay speed over pixel-accurate SNES emulation: tile layers, sprites, and compatible overlays are drawn natively by the PSP graphics engine, and some effects deliberately differ from the software reference.

**Pre-release beta.** Play solo on PSP or in PPSSPP. Use PPSSPP for multiplayer. [Latest release](https://github.com/Windastella/trail-z3-psp/releases) · [TRAIL 0.6.0 Beta release notes](RELEASE_NOTES.md)

## Install and play

1. On original PSP hardware, TRAIL requires a jailbroken PSP with custom firmware (tested on ARK-5). Extract the release ZIP and copy `PSP/GAME/TRAIL/` to the Memory Stick’s `PSP/GAME/` folder, or open the extracted `EBOOT.PBP` in PPSSPP without custom firmware.
2. Prepare `zelda3_assets.dat` from your own supported US ROM and place it next to `EBOOT.PBP`. The release ZIP contains the executable, configuration, installation instructions, and a one-click desktop converter under `PSP/GAME/TRAIL/tools/`. Put your ROM in `PSP/GAME/TRAIL/roms/` (or drag it onto `extract_assets.sh` or `extract_assets.bat`) and run the converter on a computer with Python 3, Pillow, and PyYAML. [Game data setup and save migration](INSTALL.txt)
3. Launch **TRAIL** and choose **Single Player**, **Host Game**, or **Join Game**. **Options** offers native GU or SDL rendering, weather settings, and PlayStation, Xbox, or Nintendo button prompts. GU uses software compositing for effects that need it.

### PSP controls

Use the D-pad or analog stick to move. The default face-button mapping is **× A**, **○ B**, **□ X**, and **△ Y**. Start, Select, and L/R map to the corresponding game controls. Change bindings under `[GamepadMap]` in `zelda3.ini`.

**Options → Button Layout** selects the dialogue and inventory prompt style. To set a startup default, use `ButtonLayout` under `[Graphics]` in `zelda3.ini`.

## Playing together

1. Run the same TRAIL build and game data in PPSSPP on both devices. Enable Ad Hoc networking, then select **Host Game** on the instance whose save you want to use. The host can start playing immediately.
2. On the second instance, choose **Join Game**, select the host, and choose **Ready**. Player 2 joins at the next safe point. The host controls file selection and shared story prompts.
3. The pale marker identifies the host and the green marker identifies the guest. The host controls the shared camera and area transitions: both players render the host’s viewport, only the host can start room, layer, or screen transitions, and the guest follows with the host. Keeping the host in control provides the most consistent co-op gameplay and avoids the bugs caused by competing cameras or exits.
4. Press **Start** to choose your equipment. Use unassigned **L/R** buttons to cycle items. Each player’s HUD shows their own selection.

The host owns the save, story progression, upgrades, and unlocked items. The party shares health, magic, and consumables. Guests keep their equipment selections for the session, and their local save stays untouched.

If Player 2 leaves or loses connection, the host continues solo and reopens the guest slot. Player 2 can rejoin with a fresh snapshot. Co-op uses normal in-game saves and disables desktop snapshots, turbo, and cheats.

### Multiplayer performance settings

- In TRAIL, start with **Options → Tile Renderer → GU** on both copies. **Options → Weather Effects** defaults to **Reduced**; choose **Full** for the complete storm or **Off** for the lightest effect load.
- In PPSSPP, set **Graphics → Rendering resolution → 1× PSP** if either device struggles to maintain speed. Leave the emulated CPU clock at **Auto (0)** so TRAIL can request its own clock. [Graphics settings](https://www.ppsspp.org/docs/settings/graphics/) · [System settings](https://www.ppsspp.org/docs/settings/system/)

## Known issues

- A full playthrough on physical PSP hardware is still pending.
- Co-op performance on physical PSP hardware has not been re-measured since the host-authoritative redesign. Original PSP Ad Hoc remains experimental; PPSSPP is recommended for multiplayer.
- Full-campaign co-op and compatibility across PSP models are still unverified. Some scripted interactions, enemy targeting, and puzzles still focus on the host.
- A few guest-initiated item warps (Magic Mirror, flute) and scripted cutscenes still use the legacy follow-the-guest path until they are moved to host control.

## Full-screen 480×272 (parked branch)

The `feature/psp-fullscreen-480x272` branch contains an experimental implementation that fills the full 480×272 PSP panel instead of the shipped centered 424×240 viewport. The branch is parked as a stub for now: the implementation is kept in case it is revisited, but it is not merged or shipped, and the default build stays on the 424×240 viewport. The approach runs into SNES sprite-hardware and content limits:

- **Per-scene content bounds.** The widescreen side/bottom extension is limited by the loaded room and camera (`ComputePpuSideSpace`). Many rooms and camera positions expose far less than the full 112px per side or 48 bottom rows, so the image shows asymmetric black bars instead of filling the panel.
- **OAM X is 9 bits.** Sprite positions wrap in a 512px horizontal window. A 480px viewport leaves only about 32px for sprite overhang, so large sprites near the edges cannot be represented without wrapping; widening the game's culling/encoding only partially compensates.
- **OAM Y is 8 bits and `0xF0–0xFF` is the reserved hidden range.** Sprite tops can only occupy rows 0–239, so rows 240–271 of a 272-line viewport cannot contain enemy or NPC sprites (background only), and hidden or tall sprites wrap vertically unless specifically filtered.

Reliable full-height, full-width rendering would need a different strategy — for example a smaller target such as 480×240 that stays inside the OAM limits, or accepting non-integer scaling. Until then the shipped build keeps the centered 424×240 viewport at 1:1 scale.

## Project scope

- **PSP-native rendering, not emulation accuracy.** The port targets PSP frame rate rather than pixel- or cycle-accurate SNES output. Tile layers, sprites, and compatible effects (including additive rain, forest, and mist overlays) are drawn natively by the PSP graphics engine; intentional differences from the reference renderer are recorded in [PSP_TILE_RENDERER_SPEC.md](PSP_TILE_RENDERER_SPEC.md).
- **PSP releases.** TRAIL ships as a PSP homebrew `EBOOT.PBP`. The Linux build supports development, testing, and asset extraction. The package includes a desktop-only converter in `PSP/GAME/TRAIL/tools/` (`extract_assets.sh` for Linux/macOS, `extract_assets.bat` for Windows); it creates `zelda3_assets.dat` on a computer and does not run on the PSP.
- **PPSSPP for multiplayer.** On Android, run the PSP build in PPSSPP. A native Android port is outside the project scope.
- **Game data supplied separately.** ISO releases are outside scope because packaging an ISO for TRAIL would bundle the required game data.

See [BUILDING.md](BUILDING.md) for the PSP and Linux build instructions and [SPEC.md](SPEC.md) for multiplayer rules and acceptance tests.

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

## Credits

- **snesrev and the Zelda3 contributors** developed the upstream C reimplementation, including the single-player game, desktop builds, snapshots, replay tools, and enhancements such as widescreen, shaders, and item switching. [snesrev/zelda3](https://github.com/snesrev/zelda3)
- **elzo_d and the LakeSnes contributors** developed the emulator code that the Zelda3 team adapted for its PPU and DSP. [LakeSnes](https://github.com/elzo-d/LakeSnes)
- **spannerism and the Zelda 3 reverse-engineering contributors** provided the Japanese disassembly and documentation that informed the upstream project.
- **Windastella and the PSP port contributors** brought the reimplementation to PSP and added Ad Hoc co-op. TRAIL continues that work under a new name. [Original PSP fork](https://github.com/Windastella/zelda3-psp)

See [LICENSE.txt](LICENSE.txt) for the original copyright notices and license terms.

## License

The code is distributed under the [MIT license](LICENSE.txt).
