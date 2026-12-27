# TRAIL specification

PSP is the release platform. TRAIL supports offline single-player and targets PPSSPP for multiplayer using the PSP build. Original PSP Ad Hoc remains experimental. The Linux build supports development, testing, and asset extraction. The port prioritizes PSP frame rate over pixel-accurate SNES emulation; scenes drawn natively by the PSP graphics engine may intentionally differ from the software reference (see [PSP_TILE_RENDERER_SPEC.md](PSP_TILE_RENDERER_SPEC.md)).

Native Android builds, ISO packages, internet matchmaking, larger groups, and independent exploration of separate areas are outside the release scope. PSP release ZIPs contain an `EBOOT.PBP`, configuration, installation instructions, an empty `roms/` folder, and a desktop-only asset converter under `PSP/GAME/TRAIL/tools/`. Players supply their game data separately.

## PSP build

- Provide a PSP build target using the PSP toolchain. Document the prerequisites, clean build command, output path, and installation under `PSP/GAME/`.
- Produce an `EBOOT.PBP` that runs on PSP hardware. Keep game data separate from the executable. Support first-run conversion on the PSP without a PC.
- Support the PSP display, audio, physical controls, and local save and load. Single-player play must work with WLAN disabled.

## PSP gameplay performance

The [data-driven PSP gameplay renderer specification](PSP_TILE_RENDERER_SPEC.md) defines the implementation and acceptance criteria for native tile rendering across all scenes.

Target **60 gameplay updates and 60 presented frames per second** during normal play, including the opening storm. At 60 FPS the total frame budget is about 16.67 ms. The following observations are player reports pending measurement on a recorded device and build.

| Scene | Reported FPS | Implied average frame interval |
| --- | ---: | ---: |
| Opening gameplay inside the house | ~30 | 33.3 ms |
| First outdoor area in the rain | ~24 | 41.7 ms |

### Reproduce and measure

1. Use the same release build, save state, input sequence, and default graphics settings for each comparison. Enable audio and disable turbo and frame skipping. Record the commit, PSP model and clock settings, or PPSSPP version, backend, speed percentage, and emulated CPU clock. Report emulator and hardware results separately.
2. Start a new single-player game. Once control begins, measure 30 seconds inside the house. Exit and measure 30 seconds outside in the rain, including walking, scrolling, and lightning. Record the doorway transition separately. Repeat three times per build. Compare with the same outdoor route after the storm where possible.
3. Count completed simulation updates and presentations separately over elapsed wall time. Report both rates, median and 95th-percentile frame intervals, and the slowest one-second window for each scene and run. Do not combine indoor and outdoor results.
4. Collect timing samples in memory and write summaries after each run. Verify results with detailed profiling disabled. The gameplay counter in `DrawPpuFrameWithPerf` counts completed presentations over one-second intervals. Record simulation and renderer timings separately for diagnosis.

### Later-game regression checkpoints

A Linux scan sampled every 120th frame across all 13 reference replays. The table shows follow-up PPSSPP measurements for 48 updates after each checkpoint, with audio emulation enabled and the default graphics settings. FPS is estimated from emulated frame intervals. These short samples identify candidates for longer tests. Repeat the 30-second protocol on hardware before treating them as sustained rates.

| Location (decimal ID) | Replay chapter / frame | PPU ms per frame | Estimated FPS |
| --- | ---: | ---: | ---: |
| Ganon's Tower, room 13 | 13 / 66840 | 20.11 | 47.9 |
| Palace of Darkness, room 106 | 6 / 69120 | 20.17 | 48.1 |
| Skull Woods boss room 89 | 8 / 34320 | 19.90 | 48.3 |
| Turtle Rock exterior, area 7 | 12 / 30480 | 19.47 | 49.0 |
| Fairy cave, room 277 | 7 / 67560 | 19.66 | 49.0 |
| Mad Batter, room 227 | 7 / 47760 | 19.62 | 49.4 |
| Turtle Rock, room 20 | 12 / 50160 | 19.44 | 49.7 |
| Eastern Palace, room 185 | 2 / 66120 | 19.23 | 50.0 |
| Skull Woods NW, area 64 | 9 / 2520 | 18.89 | 51.2 |
| Skull Woods, room 57 | 8 / 42360 | 18.35 | 51.9 |
| Castle tower, room 208 | 5 / 36600 | 18.47 | 51.9 |
| Sewers, room 65 | 1 / 27840 | 17.91 | 53.2 |

Prioritize three renderer cases. Compare output with the reference replay across lighting and camera changes.

- **Backdrop-only blending** — Rooms 89, 185, 227, 20, and 57 and area 7 use color math mask `0x20`. Test bypassing per-channel math on non-backdrop pixels while preserving color-window clipping.
- **Dark rooms** — Rooms 106, 208, and 65 use subtractive lighting. Profile fixed-color subtraction and window boundaries as the light moves.
- **Layered effects** — Test the flashing background in room 13 and the overlay in area 64. Measure how often a single cached overlay color covers the scene.

Use chapter 10 frame 10800 (Mode 7 map), chapter 6 frame 73920 (sprite-heavy room 90), and chapter 1 frame 18840 (room 128) as comparison cases. All three stayed near refresh rate in the short test.

### Current rendering path

The PSP gameplay renderer draws Mode 1 tile layers and sprite slivers directly with the Graphics Engine from live PPU VRAM, CGRAM, OAM, and scanline state. Persistent T8 background and sprite atlases are validated against source tiles, and per-layer CLUTs bake brightness and fixed-color math into palette uploads. Mode 7, mosaic, windows, color-window clipping, and remaining color-math spans with a rendered subscreen are composited by the shared reference line renderer into a bounded 512x256 software strip texture and drawn as contiguous quads. The CPU still traverses scanlines once for IRQ, HDMA, and palette/tile preparation, and the PSP build requests a 333 MHz CPU clock, which can increase battery use. Recheck output against the reference replay when changing those paths. The port does not target pixel-accurate SNES output: tile layers, sprites, additive BG1 subscreen overlays (rain, forest, mist), and subtractive dark-room BG1 light cones draw natively through the GE, and approved differences are recorded in [PSP_TILE_RENDERER_SPEC.md](PSP_TILE_RENDERER_SPEC.md).

### Optimization priorities

- **Check frame pacing first.** In `src/main.c`, time input, audio mutex wait, `ZeldaRunFrame`, texture lock, PPU drawing, texture upload/copy, and `SDL_RenderPresent`. Compare time spent working with time waiting for vertical blank. PSP already disables the manual frame delay. Check for missed refreshes before changing synchronization.
- **Isolate the storm cost.** In `src/overworld.c`, `OverworldOverlay_HandleRain` changes background offsets and color math. In `snes/ppu.c`, `PpuDrawWholeLine` can draw a second set of backgrounds before blending. Compare the number of affected scanlines and the time spent drawing backgrounds, sprites, and blending in each scene. Check lightning frames separately. These are candidates for profiling, not confirmed causes.
- **Optimize the measured bottleneck.** If rendering dominates, test skipping redundant layer work or simplifying common blend paths with equivalent output. If blocking dominates, investigate presentation timing and audio contention. Compare one change at a time against the same route.
- **Preserve behavior.** Keep rain, lightning, sprites, input response, audio continuity, and game speed intact. Do not count disabled effects, emulator speed overrides, or skipped frames as a fix. Repeat the route in co-op once available and check both players for drift.

## PlayStation button prompts

On PSP, show the physical PlayStation button glyph for each action throughout first-run setup, the launcher, lobby, file selection, HUD, inventory, dialogue, tutorials, and error screens. Replace SNES button references in both text and embedded artwork. Preserve ordinary letters and the underlying game controls.

| Game input | Default PSP prompt |
| --- | --- |
| A | × Cross |
| B | ○ Circle |
| X | □ Square |
| Y | △ Triangle |
| L / R | L / R shoulder icons |
| Start / Select | START / SELECT |
| Direction | Corresponding D-pad arrow |

- Resolve gameplay prompts from the active [PSP controls](README.md#psp-controls), including `[GamepadMap]` overrides. Use each player's local bindings in co-op.
- Use **× Confirm** and **○ Back** in the launcher. In gameplay, display the button that actually performs the action in that context.
- Bundle legible bitmap glyphs with the executable so setup can display them before ROM conversion. Keep Linux keyboard prompts and the source ROM unchanged.

## Connection launcher

Open a controller-driven launcher in the game window before the first gameplay frame. Keep the launcher and game in one executable so the connection stays open when play begins.

### First-run game data setup

Run setup before loading game graphics, initializing gameplay, or starting networking. The setup screen must work without any game assets. Each console prepares its own data.

1. Check for `zelda3_assets.dat` beside the executable. Validate its signature, asset count, and entry bounds using the game loader's checks. If valid, open the main menu immediately, even when the ROM is absent.
2. Otherwise look for the player's US ROM at `ms0:/roms/zelda3.sfc` on PSP. Create the `roms` folder at the Memory Stick root if missing. On both PSP and Linux development, also accept `roms/zelda3.sfc` beside the executable and then `zelda3.sfc` beside the executable as fallbacks.
3. If no ROM is found, display the full expected path and offer **Check Again** and **Quit**. Check Again rescans without restarting. On PSP show this prompt:

   > Game data is missing. Place your US ROM at `ms0:/roms/zelda3.sfc`, then select **Check Again**.

4. When the ROM is present, verify the supported US version and automatically convert it. Show **Preparing game data…** while keeping the UI responsive. Write to a temporary file beside the executable, validate the result, then rename it to `zelda3_assets.dat`. Leave the ROM untouched.
5. On success, open the main menu in the same session. On an unsupported ROM, insufficient space, write error, or conversion failure, explain how to correct the problem and offer **Retry** and **Quit**. Never load partial output or enable play before validation succeeds.

The current `LoadAssets()` exits on failure before SDL startup. Split validation from game initialization so the launcher can recover. Linux can use the existing Python extractor with a configurable output path. The release package ships that extractor as a desktop-only helper under `PSP/GAME/TRAIL/tools/`: `extract_assets.py`, `extract_assets.sh`, `extract_assets.bat`, `README.txt`, the tracked extractor sources and data in `tools/assets/`, and `tools/other/3x5_font.png`. It never runs on the PSP. The helper searches for a ROM in `tools/roms/`, `roms/` beside `EBOOT.PBP`, beside `EBOOT.PBP` itself, and, when the folder is installed at `PSP/GAME/TRAIL`, the Memory Stick root `roms/`, accepting `zelda3.sfc` or `zelda3.smc`. It writes `zelda3_assets.dat` beside `EBOOT.PBP` through a temporary file and validates the result before replacing an existing file. Release ZIPs exclude the ROM and extracted game data and package `roms/` as an empty folder. PSP needs a native conversion path. The existing `ApplyBps` code is a candidate if a compatible patch is available and its output matches the Linux extractor.

### Main menu

| Menu option | Behavior |
| --- | --- |
| Single Player | Default selection. Go directly to the normal game startup without initializing networking. |
| Host Game | Start the game immediately and advertise one open slot. Keep the slot open until a guest connects. |
| Join Game | Discover nearby sessions, list hosts by name, and let the player select one. Show an empty state and a refresh action when no hosts are available. |
| Quit | Close any active session and exit. |

### Lobby and handoff

1. Show connection progress and allow cancellation throughout discovery and setup. Reject a second guest or incompatible protocol version with a clear message.
2. The host plays while advertising. The guest selects **Ready**. When the host is in a controllable area, queue the join through menus, cutscenes, and room transitions; then pause briefly and send the guest a snapshot of the live game state. The snapshot includes the current room, world state, and shared progress, not just saved SRAM.
3. Once the guest confirms it loaded the snapshot, spawn Player 2 beside the host and start the host-authoritative stream: the guest sends input upstream and the host streams the frame state downstream. Use a fresh game ID for each join so delayed packets from a previous connection are ignored. If the join fails, resume the host's solo game from the same point.
4. If Player 2 leaves or times out, clear Player 2's input and sprites, return control of any guest-owned menu to the host, continue solo, and reopen the slot. Send the guest back to the launcher; rejoining uses a fresh snapshot of the host's current game. There is no desync failure mode because the guest does not simulate the world.

### UI integration

Use a small C menu with SDL2 input and bitmap text. The existing game already polls SDL2 keyboard and controller events and presents pixel buffers through `RendererFuncs`. These menus need only a focused list, status text, and actions. Reusing that interface keeps both Linux rendering paths available without adding a widget toolkit or font runtime.

- In `src/main.c`, route events to the launcher after renderer and controller setup. Skip gameplay input, simulation, and game audio while the launcher is active.
- Draw into the existing `BeginDraw` / `EndDraw` buffer at its configured dimensions. Use a standalone bitmap alphabet for names, labels, and errors. Keep the selected row visible and mark it with a cursor as well as color.
- Map D-pad or arrow keys to navigation, Cross or Enter to confirm, and Circle or Escape to go back. Show the active platform's button hints.
- Keep the menu state independent of networking. Poll discovery, connection, readiness, and disconnect events without blocking rendering or input. Use a simulated session provider for Linux tests and a PSP Ad Hoc provider on hardware.

## Local co-op

One PSP hosts a game and starts in the game immediately. A second PSP discovers and joins it over PSP Ad Hoc without an access point at a safe point in the host's current game. Each player controls their own character. Both systems must show the same active area, both characters, and the same shared world changes. The host is authoritative for the shared camera/viewport and for area transitions, which keeps co-op consistent and avoids transition bugs. Player 2 can leave and rejoin while the host keeps the current game and progress.

### Progress and equipment

- Both devices use the host's SRAM and file selection. Only the host writes progress to disk. A guest never imports their own progression, writes the host's save to their device, or changes their local save.
- Acquisitions, permanent upgrades, health, magic, and consumables belong to the party. Each player independently selects tools, bottle slots, and optional button assignments from the shared inventory. Local HUDs show their own selected tool. Changing rooms preserves the selections.
- The host owns all gameplay logic for both players and the world. The guest sends Player 2 input and renders the positions, actions, and scene state resolved by the host, including positions and actions for visible enemies. The guest uses the host's viewpoint for static and dynamic backgrounds, enemies, and NPCs, and draws both players in that viewport. Room setup is retried until acknowledged, and dynamic tile updates include tiles that return to their original values. See the [guest rendering proposal](COOP_HOST_AUTHORITY.md#4-guest-rendering-proposal).
- The host owns the single shared camera/viewport; both systems render the host's viewport. Player 2’s movement is clamped at its edges. If Player 2 ends up outside the viewport, the host teleports Player 2 to the host player’s current position. The guest cannot start room, layer, or screen transitions and follows the host instead. The host opens the original inventory, overworld map, or dungeon map and pauses gameplay until it closes. The guest's local inventory and maps consume only the guest's controls and let gameplay continue. The host handles file selection and story prompts. Full campaign coverage remains a test goal.

## Area transitions

A transition is any event that moves play to a different room, screen, map, or world. Examples include doors, stairs, overworld boundaries, warps, and scripted transfers. Ordinary camera movement within an area does not count.

1. **Host initiative.** Only the host's player can start an area transition. The guest's triggers are refused and the guest player is held at the boundary instead. Host-controlled transitions provide the most consistent co-op gameplay: both players always share the host's room, layer, and timing instead of competing over exits.
2. **Commit.** The host applies the transition through the normal game rules, including the destination, arrival position, and loading handoff, and locks further transitions while loading. Duplicate or delayed requests from the previous area are ignored.
3. **Spawn together.** Apply the winning exit's normal arrival rules to the host. Place the guest at the same destination coordinates and floor as the host, regardless of where the guest was. Allow initial overlap so both can move away.
4. **Resume.** Both systems resume play in the destination area; the guest follows the host's transition through the same arrival path. Require a fresh host trigger before accepting another transition. If the connection drops while loading, send the guest back to the launcher and let the host continue solo with the slot reopened instead of waiting indefinitely.

Item warps (Magic Mirror, flute) and scripted cutscenes still use a legacy follow-the-guest path pending migration to host control (see [COOP_HOST_AUTHORITY.md](COOP_HOST_AUTHORITY.md)).

## Acceptance tests

Exercise launcher states on Linux with simulated peers. Verify the multiplayer outcome on both PPSSPP instances. Test original PSP Ad Hoc separately as experimental hardware coverage.

| Scenario | Expected result |
| --- | --- |
| Opening house and rainy exterior | In each 30-second run, average at least 59 presented FPS and 59 gameplay updates per second, with 95th-percentile frame intervals at or below 18 ms. No full second falls below 55 presented frames. |
| Storm rendering and sound | Compare matched frames with the reference build. Rain scrolls, lightning blends correctly, sprites remain visible, and audio runs without dropouts. |
| No assets or ROM | The launcher shows the expected ROM path. Play and networking remain unavailable. |
| First run with a valid ROM or insertion followed by Check Again | Conversion runs automatically and opens the menu without restarting. The generated file matches the Linux reference output. |
| Subsequent launch without the ROM | Valid assets open the menu without conversion or a ROM prompt. |
| Corrupt assets or interrupted conversion | Ignore partial output. Rebuild from a valid ROM or prompt for one. |
| Wrong ROM or insufficient space | Show the cause, allow retry after correction, and preserve the source file. |
| Clean PSP build and offline launch | The documented build produces a bootable package. With WLAN off, start a game, move, save, and reload. |
| Release package contents | The release ZIP contains `EBOOT.PBP`, `zelda3.ini`, `INSTALL.txt`, `LICENSE.txt`, an empty `roms/` folder, and `PSP/GAME/TRAIL/tools/`. It contains no ROM, `zelda3_assets.dat`, or generated extractor files. |
| Desktop converter | On a computer with Python 3, Pillow, and PyYAML, run `tools/extract_assets.sh` or `tools/extract_assets.bat` with a supported ROM in `roms/`. It writes a validated `zelda3_assets.dat` beside `EBOOT.PBP` that matches the Linux reference output; a failed run leaves an existing `zelda3_assets.dat` unchanged. |
| PSP prompts with default controls | Check setup without assets, the lobby, HUD, inventory, and a dialogue instruction. Each glyph matches the physical button and no SNES face-button prompt remains. |
| Remapped co-op controls | Swap Cross and Circle on one PSP. Verify gameplay prompts follow that player's bindings while the other PSP retains its defaults. |
| Launcher navigation | Complete every menu action with a controller alone and again with a keyboard on Linux. |
| Scan with no hosts | Cancel or refresh during discovery. Return to Single Player without restarting. |
| Guest joins and leaves | The host starts solo and advertises. The guest joins at a safe point, leaves, and rejoins; the host keeps its current game and progress and reopens the slot. |
| Mid-game join | The host starts solo. The guest joins during play from a live snapshot and both enter the same state. If the join fails, the host resumes solo from the same point. |
| Connection failure | Simulate a timeout or incompatible peer. Verify the error, retry, and return to offline play. |
| Save ownership and loadouts | Start with different local saves. Select the host’s file. Equip a bow and a boomerang independently, change areas, and verify both selections persist. Check that the guest save is unchanged after leaving. |
| Packet loss | Drop a snapshot chunk and a state frame, then duplicate an input. The join retries the snapshot; the next self-contained state frame repairs the gap, and no input is applied twice. |
| Ad Hoc session | The guest finds and joins the host without a router. Both players can move independently and see each other. |
| Opposite movement on one screen | Both systems render the host's camera and viewport; the guest remains on the host's screen and cannot pull the camera away. |
| Host camera scrolls past Player 2 | The host teleports Player 2 to the host player’s current position, and both devices show the corrected position. |
| Guest holds toward stairs or a door while host is across the room | The guest is held at the boundary and does not change room or layer; the host stays in the current room. |
| Host crosses a screen boundary while guest stays behind | Both arrive together at the host's entry point. |
| Guest holds toward an exit while host takes a different exit | The host's exit wins once; both arrive at the host's destination. |
| Host and guest reach different exits on the same tick | Only the host's transition occurs; both spawn at the host's arrival point. |
| Guest attempts an invalid exit, then host uses a valid warp | The host's valid warp moves both players. |
| Duplicate input during loading or delayed transition packet after arrival | No second transfer occurs. A fresh host transition works after both players resume. |
| Peer disconnects during loading | The host continues solo and reopens the slot; the guest returns to the launcher. |
