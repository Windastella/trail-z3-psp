# TRAIL 0.5.0 Beta

TRAIL’s first public beta brings the [snesrev/zelda3](https://github.com/snesrev/zelda3) reimplementation to PSP with widescreen gameplay, offline single-player, and experimental two-player co-op over PSP Ad Hoc.

## Highlights

- **PSP launcher and package.** Start a solo game, host a session, or join another PSP from the controller-driven launcher. The release includes the TRAIL menu icon and title image.
- **Desktop asset converter.** The package includes a one-click converter in `PSP/GAME/TRAIL/tools/` (`extract_assets.sh` for Linux/macOS or `extract_assets.bat` for Windows) that creates `zelda3_assets.dat` from your own ROM on a computer. Put your ROM in `PSP/GAME/TRAIL/roms/` or drag it onto the script. It needs Python 3, Pillow, and PyYAML; see `tools/README.txt`.
- **Drop-in co-op.** The host can start solo while advertising a guest slot. A guest can join an ongoing game at a safe point. If the guest leaves or loses connection, the host can keep playing and the guest can rejoin.
- **Independent views and equipment.** Each player has a camera and selects their own equipment from the shared inventory. Either player can lead an area transition, and both arrive together. The host owns the save and progression.
- **Rendering and controls.** Choose native GU or SDL rendering. In-game dialogue and inventory prompts can use PlayStation, Xbox, or Nintendo symbols. Press Start or a face button to skip the opening story crawl.

## Known issues

- The opening outdoor rain scene runs slowly on PSP. Later areas tested so far appear to run well. A full playthrough is still pending.
- Use PPSSPP for multiplayer. Co-op has been tested there through the opening house exit. Full-campaign co-op and compatibility across physical PSP models are still unverified. Some scripted interactions, enemy targeting, and puzzles still focus on the host.
- Prompt actions bound only to a button chord currently show a dash.

## Installation

Extract `TRAIL-v0.5.0.zip` to your Memory Stick so the executable is at `ms0:/PSP/GAME/TRAIL/EBOOT.PBP`. TRAIL releases use the PSP EBOOT format with game data supplied separately. ISO packages and native Android builds are outside the project scope. Supply your own supported US ROM and follow [INSTALL.txt](INSTALL.txt) to prepare the assets; the package includes a desktop converter in `PSP/GAME/TRAIL/tools/` with its own `README.txt`. If upgrading from an earlier build in `PSP/GAME/Zelda3`, copy your existing `saves/` and customized `zelda3.ini` into the new `TRAIL` folder.

## Credits

Thanks to snesrev and the Zelda3 contributors, elzo_d and the LakeSnes contributors, spannerism and the reverse-engineering contributors, and Windastella and the original PSP port contributors. [Full credits](README.md#credits)
