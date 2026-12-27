# **TRAIL 0.6.3 Beta**

This patch builds on TRAIL 0.6.2 Beta and fixes co-op issues found during guest playtesting.

## **Changes**

- **Guest audio.** The guest plays music, ambience, and sound effects from local game assets using cues from the host. A guest joining mid-game starts the current track from the beginning.
- **Co-op dialogue.** The guest sees dialogue boxes, text reveal, and selection cursors. The host advances dialogue and confirms choices.
- **Master Sword pedestal.** The guest loads the correct background and sprite graphics for the pendant sequence, sword pickup, and flash.
- **Game Over.** The guest sees the closing iris, Game Over lettering, and Continue menu. The host chooses how to continue.
- **Lifting and throwing.** The player who lifts an object keeps control of it and can throw it. This fixes the guest getting stuck in the carry animation while the host takes the object.
- **Widescreen movement.** Player 2 can move across the full visible PSP viewport, including the widescreen edges.
- **Save & Quit.** The guest sees the confirmation dialog and returns to the launcher when the host confirms. The host saves and returns to the title screen.

## **Known issues**

- A few frames can differ between host and guest while entering the Master Sword area.
- The PSP build and desktop two-peer tests passed. These fixes are still unverified on physical PSPs.

## **Installation**

TRAIL requires a PSP running custom firmware (tested on ARK-5). PPSSPP runs without custom firmware.

1. Extract `TRAIL-v0.6.3.zip` to your Memory Stick.
2. Make sure the executable is at `ms0:/PSP/GAME/TRAIL/EBOOT.PBP`.
3. If this is a fresh installation, supply your own supported US ROM and follow [INSTALL.txt](INSTALL.txt) to prepare the game assets. The desktop converter is in `PSP/GAME/TRAIL/tools/`.

### **Upgrading from an earlier version**

If you install into a fresh `TRAIL` folder, copy over your existing `saves/` folder and customised `zelda3.ini`. You can reuse your existing `zelda3_assets.dat`.

**Install 0.6.3 on both devices for co-op. The network protocol changed in this release.**

## **Credits**

See the credits in the 0.6.0 release below.

---

# **TRAIL 0.6.2 Beta**

This patch builds on TRAIL 0.6.0 Beta and focuses primarily on improving co-op. The multiplayer system has been rebuilt around a host-authoritative model, while single-player remains unchanged.

TRAIL is still in beta, and the known issues listed in the 0.6.0 release still apply.

## **Changes**

\- **Reworked co-op networking.** The host now runs the entire game simulation for both players. Instead of running a separate simulation, the guest reconstructs the scene using its local game data and receives updates from the host. This replaces the previous lockstep implementation and addresses issues with competing cameras and desynchronisation. Both players share the host's camera, with Player 2 restricted to the visible area and teleported back to the host if they end up outside it.

\- **Independent projectiles.** Both players can now use their own boomerangs and arrows. Each player can have one arrow in flight, and Player 2's boomerang correctly returns to Player 2. Guest projectiles are cleared when changing rooms or disconnecting. The original single-player projectile limit remains unchanged.

\- **Separate equipment menus and maps.** Opening the inventory or map as the host pauses the game for both players. The guest has a separate equipment menu and map that can be accessed without interrupting gameplay.

- **Start:** Open equipment menu.
- **X:** Open map (or **Select** if X is assigned to an item).
- **B:** Close menu or map.

\- **Improved scene synchronisation.** The guest now correctly displays animated overworld tiles, doors, torches, movable blocks, water, event overlays, weather effects and other dynamic scenery. Changes to the host's screen sprites, world map zoom and scroll position are also synchronised.

\- **Development and testing improvements.** Added `npm run start:psp:coop` (`tools/launch_ppsspp_coop.sh`) to launch two PPSSPP instances for co-op testing. The Linux co-op test harness has also been updated to cover the new guest implementation, projectile ownership and menu behaviour.

## **Known issues**

- Co-op guest playtest (2026-12-27):
  - The guest has no music or sound effects.
  - Dialogue boxes and message text are not displayed on the guest.
  - The Master Sword pedestal scene shows a corrupted screen on the guest.

## **Installation**

TRAIL requires a PSP running custom firmware (tested on ARK-5). If you're playing through PPSSPP, custom firmware is not required.

1. Extract `TRAIL-v0.6.2.zip` to your Memory Stick.
2. Make sure the executable is located at `ms0:/PSP/GAME/TRAIL/EBOOT.PBP`.
3. Supply your own supported US ROM and follow the instructions in [INSTALL.txt](https://INSTALL.txt?utm_source=chatgpt.com) to prepare the game assets. A desktop converter is included in `PSP/GAME/TRAIL/tools/`, along with its own `README.txt`.

### **Upgrading from an earlier version**

If you're upgrading from 0.6.1 or earlier, copy your existing `saves/` folder and customised `zelda3.ini` into the new `TRAIL` folder. The package structure and game data requirements remain unchanged.

**Both devices must run the same version of TRAIL to play co-op.**

TRAIL is distributed as a native PSP EBOOT, with game data supplied separately by the player. ISO releases and native Android builds are outside the scope of this project.

## **Credits**

See the credits in the 0.6.0 release below.

---

# TRAIL 0.6.1

Patch release on top of TRAIL 0.6.0 Beta.

## Changes

- **Native dark-room rendering.** The under-the-castle dark screen effect (Hyrule Castle sewers, Palace of Darkness, Castle tower) now draws natively with the PSP graphics engine instead of the per-pixel software compositor, so dark rooms keep their speed as the lamp light cone follows the player. The approximation is recorded in [PSP_TILE_RENDERER_SPEC.md](PSP_TILE_RENDERER_SPEC.md).
- **Hardware progress.** Played on a physical PSP up to the Sanctuary at full speed; some minor, ignorable glitches remain. The rest of the campaign is still unverified on hardware.
- **Docs and housekeeping.** Note the jailbroken PSP / ARK-5 requirement, refresh the release links, and remove the unused GitHub CI configuration.

## Installation

On original PSP hardware, TRAIL requires a jailbroken PSP with custom firmware (tested on ARK-5); PPSSPP does not require custom firmware. Extract `TRAIL-v0.6.1.zip` to your Memory Stick so the executable is at `ms0:/PSP/GAME/TRAIL/EBOOT.PBP`. TRAIL releases use the PSP EBOOT format with game data supplied separately. ISO packages and native Android builds are outside the project scope. Supply your own supported US ROM and follow [INSTALL.txt](INSTALL.txt) to prepare the assets; the package includes a desktop converter in `PSP/GAME/TRAIL/tools/` with its own `README.txt`. If upgrading from 0.6.0 (or an earlier build in `PSP/GAME/Zelda3`), copy your existing `saves/` and customized `zelda3.ini` into the new `TRAIL` folder. The package layout and game data are unchanged.

## Credits

See the 0.6.0 credits below.

---

# TRAIL 0.6.0 Beta

TRAIL’s first public beta brings the [snesrev/zelda3](https://github.com/snesrev/zelda3) reimplementation to PSP with widescreen gameplay, offline single-player, and experimental two-player co-op over PSP Ad Hoc.

## Highlights

- **PSP launcher and package.** Start a solo game, host a session, or join another PSP from the controller-driven launcher. The release includes the TRAIL menu icon and title image.
- **Desktop asset converter.** The package includes a one-click converter in `PSP/GAME/TRAIL/tools/` (`extract_assets.sh` for Linux/macOS or `extract_assets.bat` for Windows) that creates `zelda3_assets.dat` from your own ROM on a computer. Put your ROM in `PSP/GAME/TRAIL/roms/` or drag it onto the script. It needs Python 3, Pillow, and PyYAML; see `tools/README.txt`.
- **Drop-in co-op.** The host can start solo while advertising a guest slot. A guest can join an ongoing game at a safe point. If the guest leaves or loses connection, the host can keep playing and the guest can rejoin.
- **Host view, host-controlled transitions, and independent equipment.** Both players render the host’s camera and viewport. Only the host starts area transitions, and both players arrive together; keeping the host in control gives the most consistent co-op play and avoids transition bugs. Each player selects their own equipment from the shared inventory. The host owns the save and progression.
- **PSP-native rendering.** The port prioritizes PSP frame rate over pixel-accurate SNES emulation. Tile layers, sprites, and compatible effects such as additive rain, forest, and mist overlays are drawn natively by the PSP graphics engine.
- **Rendering and controls.** Choose native GU or SDL rendering. In-game dialogue and inventory prompts can use PlayStation, Xbox, or Nintendo symbols. Press Start or a face button to skip the opening story crawl.

## Known issues

- Hardware playthrough progress (2026-12-27): reached the Sanctuary on a physical PSP at full speed; some minor, ignorable glitches remain. The rest of the campaign is still unverified on hardware.
- Use PPSSPP for multiplayer; original PSP Ad Hoc remains experimental. Co-op regression tests cover dungeon and overworld areas, rain overlays, enemies, and host-controlled transitions, but full-campaign co-op and compatibility across physical PSP models are still unverified. Some scripted interactions, enemy targeting, and puzzles still focus on the host.
- Prompt actions bound only to a button chord currently show a dash.
- A few guest-initiated item warps (Magic Mirror, flute) and scripted cutscenes still use the legacy follow-the-guest path until they are moved to host control.

## Installation

On original PSP hardware, TRAIL requires a jailbroken PSP with custom firmware (tested on ARK-5); PPSSPP does not require custom firmware. Extract `TRAIL-v0.6.0.zip` to your Memory Stick so the executable is at `ms0:/PSP/GAME/TRAIL/EBOOT.PBP`. TRAIL releases use the PSP EBOOT format with game data supplied separately. ISO packages and native Android builds are outside the project scope. Supply your own supported US ROM and follow [INSTALL.txt](INSTALL.txt) to prepare the assets; the package includes a desktop converter in `PSP/GAME/TRAIL/tools/` with its own `README.txt`. If upgrading from an earlier build in `PSP/GAME/Zelda3`, copy your existing `saves/` and customized `zelda3.ini` into the new `TRAIL` folder.

## Credits

Thanks to snesrev and the Zelda3 contributors, elzo_d and the LakeSnes contributors, spannerism and the reverse-engineering contributors, and Windastella and the original PSP port contributors. [Full credits](README.md#credits)
