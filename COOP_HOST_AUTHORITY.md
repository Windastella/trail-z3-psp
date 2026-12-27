# Co-op: Host-Authoritative Redesign Plan

This document is the implementation plan for replacing the current **lockstep**
co-op model with a **host-authoritative thin guest**. It is grounded in the
current code (`src/coop.c`, `src/coop_net.c`, `src/zelda_rtl.c`, `src/main.c`,
`src/nmi.c`, `snes/ppu.h`). It supersedes SPEC.md "Local co-op" rules that
describe two independent simulations, per-player viewports, a shared inventory
screen, and competing transitions.

The host owns the single shared camera/viewport and starts every room, layer,
and screen transition. That is the core consistency rule: both peers render one
camera and only the host moves the party between areas, so competing cameras or
exits cannot desync the party or trigger inconsistent transition bugs. The
guest is held at the boundary when it tries to leave. SPEC.md now documents this
model, and phases through 1f below are implemented on
`feat/coop-host-authority-state`.

## 1. Target model

| Concern | Host | Guest |
|---|---|---|
| Game loop (`Module_MainRouting`) | Full, authoritative | **None** |
| World, spawns, enemy/NPC AI, physics | Owns | Not simulated |
| Transitions / cutscenes / `trigger_special_entrance` | Owns | Never initiates; follows host |
| Camera / viewport | Owns the single shared viewport | Renders host's viewport only |
| Movement | Own + **resolves guest movement** | Sends input only |
| Equipment | Own item | Own item, set in private menu |
| Inventory / story progress | Owns (SRAM) | Read-only mirror |
| Map + inventory menu | Original map and inventory pause the world | Local map and equipment menu |
| NPC interaction | Resolves for both | Sends press edge; receives result |
| Rendering | Full | Rebuilds and draws the host view from local assets and streamed scene state |
| Viewport edge | Clamps Player 2 inside the viewport and teleports Player 2 to the host if already outside | Follows the host-resolved position |

Derived invariants:

- Guest never simulates the world; it only sends input and renders state the
  host produces.
- No lockstep determinism requirement → **no desync failure mode**. A dropped
  guest simply re-syncs from the next host state frame / fresh snapshot.
- The guest can never leave the host's visible screen; the "disappearing guest
  sprite" and "guest-initiated transition" classes of bugs are structurally gone.

## 2. Current lockstep machinery being replaced

All of this exists only to keep two full simulations in lockstep and is removed
or reduced:

- `src/coop_net.c`: `ExchangeGameplay()` two-way tick exchange (request/ack of
  both inputs + `CoopParty` `memcmp` divergence abort). Lines 94-176.
- `src/coop.c`: `PlayerState` register swap (`Coop_EnterGuest` /
  `Coop_LeaveGuest`, `PlayerRegisters`), lines 16-213, 250-270.
- `src/coop.c`: `Viewport` struct + `s_viewports[2]` + `Viewport_Select/Save/
  Load/AdoptActiveAsMain`, lines 65-152.
- `src/coop.c`: `MapScroll` / `SaveMapScroll` / `LoadMapScroll`, lines 36-59.
- `src/coop.c`: `Coop_MoveGuest()` guest simulation incl. guest camera, guest
  transitions, guest map scroll and shared-menu handoff, lines 340-410.
- `src/coop.c`: `Coop_PrepareOverworldView()` guest-camera BG2 rebuild, lines
  574-609.
- `src/coop.c`: `Coop_ProjectGuestView()` guest camera projection, lines 430-481.
- `src/coop.c`: shared inventory handoff via `guest_menu` +
  `main_module_index = 14`, lines 296-307, 353-365, 533-542.
- `src/coop.c`: `PrepareGuestSprites()` / `player2Oam` private pose path, lines
  485-526 (kept only as a host-side detail; see §4/§5).
- Call sites `Coop_BeginPlayers` / `Coop_EndPlayers` in `ZeldaRunGameLoop`
  (`src/zelda_rtl.c:271-281`), `Coop_MoveGuest` in `src/dungeon.c:6528-6529`
  and `src/overworld.c` (`Module09_Overworld`), `Coop_LatchInput` in
  `src/nmi.c:147-148`, `Coop_LocalHud` in `src/nmi.c:212-213`.

(Exact line numbers may drift; symbols are authoritative.)

## 3. Protocol (`src/coop_net.c`, `src/coop.h`)

### 3.1 Guest → Host

The guest shares Player 2's last known position and requested action, including
held buttons. The host uses those inputs to resolve movement, actions, collision,
and interaction. The reported position gives the host context for the request.
The host's resolved position remains authoritative.

`kPacket_Input` carries held buttons, an input sequence, the last applied host
frame in `total`, and Player 2's last host-resolved coordinates in `features`.
The host resolves gameplay from its own player state and the requested input.

### 3.2 Host → Guest

The host sends the resolved positions and actions of both players, plus the
positions and actions of enemies visible in the host viewport. The host also
sends the camera and scene state for the same frame. An action includes its
visible pose, animation, and effects. The guest uses these updates to draw
enemies as the host sees them. The current `kPacket_State` carries `CoopPos`,
which represents player poses as positioned sprites and graphics selectors
and sends enemy poses as sprite entries.

### 3.3 Ordering & reliability

- Apply complete host frames in sequence order and discard older frames.
- Resend room context until the guest acknowledges a frame from that room.
- Refresh dynamic tile changes with their current values, including when a tile
  returns to its original value.
- End the guest session on a state timeout. The host continues solo and
  reopens the slot.

### 3.4 Join / mid-game snapshot (unchanged)

Keep the existing join handshake and chunked snapshot transfer:
`GuestJoinAndReceiveSnapshot()` / `HostSendSnapshot()` (`src/coop_net.c:178-360`)
and `ZeldaSaveSnapshot` / `ZeldaLoadSnapshot` (`src/zelda_rtl.c:933-956`). This
remains the initial sync. After join, steady state uses the delta streams above
instead of a full 200 KB snapshot.

## 4. Guest rendering proposal

The guest renders the host's view of the scene, with the host as Player 1 and
the guest as Player 2. The host owns all gameplay logic, including both
players' movement and actions, collision, enemy and NPC behavior, dynamic
background changes, and room transitions. The host also controls the shared
camera. The guest sends input and renders the scene from the state the host
resolves.

1. Exchange player positions and actions. The guest reports Player 2's last
   known position and requested action. The host sends both players' resolved
   positions and actions.
2. Receive the host's positions and actions for visible enemies.
3. Render the static background from the host player's viewpoint.
4. Render dynamic backgrounds using the host's scene state and viewpoint.
5. Render enemies and NPCs as they appear to the host player.
6. Render Player 2's resolved position and action in the same viewport.

| Scene element | Guest rendering requirement |
|---|---|
| Static background | Rebuild the host's current room or overworld screen from local assets. Use the host's camera, layer configuration, and palette. |
| Dynamic background | Match the host's visible tile changes, animation, scrolling layers, overlays, and lighting. A door, moving block, or temporary effect follows the host's state through activation and restoration. |
| Enemies and NPCs | Draw the enemies and NPCs visible to the host with the host's positions, animations, visibility, and layer priority. Apply the same rule to their visible effects. |
| Player 1 | Draw the host's resolved pose and action in the host viewport. |
| Player 2 | Draw the guest's host-resolved pose and action in the same viewport, with independent player graphics and the correct scene priority. |

### 4.1 Current `CoopPos` frame

```
u32 seq
u8  module, submodule
u16 room
u8  overlay_id                        // ambient overlay (rain 0x9f, forest, ...)
u8  tm, ts, bgmode, mosaic, inidisp, cgwsel, cgadsub
u8  coldata[3], sc[4] (BG1SC..BG4SC), anim_phase
i16 bg1h, bg1v, bg2h, bg2v            // camera scroll
u8  extra_left, extra_right, extra_bottom
CoopLinkPose host, guest              // world position, action, OAM and graphics
u8  windows[7], tmw, tsw               // window selectors, bounds and masks
u8  host_oam_base                     // host Link's OAM slot
u8  oam_count; (slot, x, y, chr, attr, ext)[116]  // other visible sprites
u8  music, sfx_ambient, sfx1, sfx2    // audio commands the host NMI consumed
u8  tile_patch_count; (u16 addr, u16 value)[24]  // dynamic background patches
u8  has_palette; u16 palette[256]      // on change and with room context
u8  has_room_ctx; CoopRoomCtx room_ctx // retried until acknowledged
```

`CoopLinkPose` carries the host-resolved world coordinates and action state
along with Link's 12 sprite entries (x, y, charnum, attr, extended
bits) plus the `link_dma_*` inputs that select Link's tile graphics
(`NMI_PreparePlayerGraphics`), so each device picks the same tiles from its own
`kLinkGraphics`. The host player's sprites go to the host's OAM slots
(`host_oam_base`); every other visible sprite (enemies, ancilla, effects) is
listed with its slot. Frames can carry all 116 slots outside the host player’s
12 slots and use multiple packets when needed. The host also sends window
registers and retries palette updates until acknowledged.

### 4.2 Room context (`CoopRoomCtx`, room change only)

`room, module, submodule, floor, palace, main_theme, quadrant_size, doorway,
flags (lights out / dark lantern), palette_swap, hud_pal, entrance,
entrance_pos (ow_entrance_value), patch_count + up to 48 (addr, value) map16
patches` (about 16 B for a dungeon room, up to ~210 B in the overworld when the
screen has memorized changes).

The host repeats this context until the guest acknowledges a frame from the
room. The patches are the host's `memorized_tile_addr/value` (opened doors, destroyed
rocks, event overlays, the dungeon-exit tile).

### 4.3 Guest renderer (`src/coop_render.c`)

- **Room change** (`CoopRoomCtx` arrives): run the game's own loader on the
  guest. Dungeons (module 7): `Dungeon_LoadAndDrawRoom()` (header + tilemap +
  the four BG1/BG2 quadrant uploads straight into the guest's VRAM),
  `DecompressAnimatedDungeonTiles`, `InitializeTilesets()` (CHR from the room's
  tileset themes), `Dungeon_LoadPalettes()` (palette into CGRAM). Overworld
  (module 9/11): `Overworld_LoadGFXAndScreenSize()`,
  `DecompressAnimatedOverworldTiles`, `InitializeTilesets()`,
  `OverworldLoadScreensPaletteSet()`, `Overworld_LoadPalettes()`,
  `Palette_SetOwBgColor()`, `Overworld_LoadPalettesInner()`,
  `Overworld_DrawQuadrantsAndOverlays()` (map16 from ROM + the entrance tile and
  overlay tweaks), then the memorized map16 patches from the room context. No
  entity spawns.
- **Overworld ring**: `BuildOverworldRing()` rebuilds the visible part of the
  BG2 64x64 ring from the screen's map16 data + palette for the streamed camera
  every frame (the host streams columns into its ring as it scrolls).
- **Overworld ambient overlay**: `LoadOverworldOverlayLocal()` rebuilds the
  streamed `overlay_id` (rain 0x9f, forest, mist, ...) into the BG1 tilemap
  (`OverworldLoad_LoadSubOverlayMap32` + `Map16ToMap8` + `NMI_UpdateSubscreenOverlay`).
  Rain is that BG1 overlay blended over BG2 (`TS`/`CGADSUB`) and scrolled by the
  streamed BG1 offsets — without it the guest blended stale BG1 data.
- **Sprites**: the host player at the host's OAM slots, the guest player in the
  `player2` buffers, and streamed visible OAM entries (enemies, NPCs,
  ancilla, effects) at their host slots.
- **Every frame** (`CoopRender_ApplyPos`): write the streamed background PPU
  registers with `zelda_ppu_write` (TM/TS/BGMODE/MOSAIC/INIDISP/CGWSEL/CGADSUB/
  COLDATA/BG1SC..BG4SC/BG1..2 HOFS/VOFS), side space, the animated-tile phase
  (copies `g_ram[0xa680 + phase*0x400]` into `animated_tile_vram_addr` like
  `NMI_DoUpdates`), the two player poses, and the audio commands. HDMA/IRQ are
  disabled in the current guest renderer. Scanline effects and per-frame
  sprite graphics updates remain gaps in host-view parity.
- **Host player**: 12 entries in `ppu->oam` starting at `host_oam_base` + Link's tiles
  uploaded into VRAM (the same copies `NMI_DoUpdates` does).
- **Guest player**: the private `ppu->player2Oam/player2Tiles/player2Sizes`
  buffers (both Links share the same OAM charnums).
- The guest frame loop is unchanged from Phase 1: no `Module_MainRouting`, no
  NMI uploads/register writes, only the audio NMI.

### 4.4 Validation (`tests/coop.c` / `tests/coop.sh`)

Both peers dump a digest of the background they render, for the dungeon and for
the overworld screen the harness walks into: BG tilemaps (`vram[0..0x2000)`),
static CHR (`vram[0x2000..0x3b00)` and `vram[0x3d00..0x4000)`, excluding the
animated-tile window), CGRAM and the BG1/BG2 layer config; for the overworld
also the map16 grid (`dung_bg2`) and the visible window of the BG2 ring.
`coop.sh` diffs the two files: with the guest rebuilding the room locally they
are identical. The harness also asserts the guest loaded the room
(`CoopRender_RoomLoaded`), that it draws a guest sprite, that the host resolved
the guest's walk, that snapshot retransmits still work, and that the guest's
SRAM stays untouched.

For render parity, compare both peers at the same host frame. Check a room
transition, a dynamic tile changing and returning to its original value, an
animated overlay or lighting effect, and a moving enemy or NPC crossing a
background layer. Move both players in opposite directions and verify their
actions and poses appear together while the camera follows Player 1.

### 4.5 Boomerang and arrow ownership

The host allocates, updates, and draws both players' projectiles. Boomerangs
and arrows store their owner in the existing ancilla slot data. The guest
receives their sprite entries with the rest of the scene.

- **Boomerang.** The game still permits one active boomerang. During a
  Player 2 boomerang update, the host temporarily loads Player 2's registers
  so windup, launch, return, catch, and action cleanup use the same player.
  Collision and projection use the host's room and camera. In co-op, the
  boomerang's direction comes from its own slot, independently of the
  hookshot's slot index. A room change or guest disconnect removes
  guest-owned projectiles.
- **Bow.** Each player can have one arrow in flight during co-op. Both use
  the same ammo and ancilla pool. A shot consumes an arrow only if allocation
  succeeds. Solo play retains the original single-arrow limit.

`bash tests/coop.sh` checks that both players can fire overlapping arrows and
that each shot consumes one shared arrow. `bash tests/coop.sh --projectiles
boomerang` checks that Player 2's boomerang moves and is caught near Player 2
while the players stand apart.

## 5. Guest movement authority + viewport clamp

In `src/coop.c` (host side only), replace the lockstep guest simulation with a
single resolver invoked from the host's normal gameplay tick:

1. Run the host player exactly as solo.
2. Run the guest player update from `coop_guest_input` using the existing
   `Coop_EnterGuest` / `Link_Main` / `Coop_LeaveGuest` player-register swap, but
   with the host's single camera/scroll (no `MapScroll`, no `Viewport_Select`).
3. **Clamp normal movement** at the edge of the host viewport, including the
   side space the PPU renders (`ZeldaGetPpuSideSpace` clamped to
   `ppu->extraLeftRight`, the same values streamed as `extra_left`/`extra_right`):
   - `x ∈ [BG2HOFS_copy2 + left, BG2HOFS_copy2 + 256 + right - 1]`
   - `y ∈ [BG2VOFS_copy2, BG2VOFS_copy2 + height - 1]`
   - Clamp the player position and zero velocity on the blocked axis.
   - Recompute bounds each tick as the host scrolls.
4. **Recover an out-of-bounds guest.** If Player 2 is already outside the
   current host viewport, including when the host camera scrolls away, the
   host teleports Player 2 to the host player's current position and streams
   the corrected position to the guest. Allow initial overlap so both players
   can move away.
5. **Never run guest transitions.** Remove from the guest path:
   - `Dungeon_TryScreenEdgeTransition()` (`src/dungeon.c:6528-6529` region)
   - `Overworld_UseEntrance()`, `OverworldHandleTransitions()`,
     `ScrollAndCheckForSOWExit()` (`src/overworld.c` `Module09_Overworld`)
   - door/stairs/edge triggers sourced from guest input.
   The guest still follows the host's transition automatically because the host
   simulates it and streams the resulting state.
6. Guest menu open: guest sends zeroed movement input; host sees the guest stand
   still. No `main_module_index = 14` handoff.

Edge cases to handle: host-initiated room change respawns the guest at the
host's arrival point (not the clamped edge); pit/fall respawn uses host logic;
guest clamp must not trap the guest in walls or doors.

## 6. Local maps and inventory

- **Host inventory.** Start opens the original inventory, pausing world
  simulation until the host closes it. The guest keeps the last gameplay view
  while network and audio updates continue. Guest movement input received during
  the pause is cleared until the controls are released.
- **Guest inventory.** Start opens the local equipment menu. Up and Down select
  a tool, and A equips it. With extra item buttons enabled, Left and Right
  select the assignment slot. The host validates each assignment against party
  inventory and applies it to Player 2.
- **Host map.** The original overworld map and dungeon map pause the world.
  The guest retains the gameplay view while the host navigates the map.
- **Guest map.** The local map leaves the world running. The overworld view
  supports zooming and panning. Inside a dungeon, the map shows the current
  floor and room. X opens the map, or Select when X is assigned an item.

B closes the local menus. While a player views one, the other player can keep
playing unless the host has paused through the original inventory or map.

## 7. Frame-loop integration

### Host — `ZeldaRunGameLoop` (`src/zelda_rtl.c:271-281`)

```
ClearOamBuffer();
Coop_BeginPlayers();      // host: latch next guest input, no viewport swap
Module_MainRouting();     // full sim + guest-player resolver (coop.c)
Coop_EndPlayers();        // prepare player2 sprites
NMI_PrepareSprites();
Interrupt_NMI();          // consumes audio commands, WritePpuRegisters
Coop_HostSendState();     // capture + send this frame's state (Phase 1)
```

Sending after the NMI means the streamed frame is exactly the frame the host
draws next, so host and guest agree on frame `tick` without prediction. The
host's `Coop_Frame` is non-blocking: it drains the guest's `kPacket_Input` /
`kPacket_Resync` packets and accepts a join at a safe point.

### Guest

```
Coop_Frame();             // send input, block for state, Coop_ApplyWorldState()
// ZeldaRunFrame: no Module_MainRouting, no NMI uploads/register writes; only
// the audio part of Interrupt_NMI runs (streamed music/SFX commands).
```

`NMI_PrepareSprites()` is not run on the guest; the streamed `ppu->oam` is
already final. The guest render path is unchanged — `DrawPpuFrameWithPerf`
(`src/main.c:150`) reads `g_zenv.ppu` and draws the identical frame. The
`ConfigurePpuSideSpace()` step of the shared traversal is skipped on the guest;
the host's side space is streamed instead.

### `src/main.c:700-752`

- `Coop_Frame(&input)` no longer rewrites the guest's input: the host uses its
  own input and the guest's arrives upstream as `kPacket_Input`. Keep
  `ZeldaRunFrame(inputs)` and the perf logging.

### `src/nmi.c:147-148, 212-213`

- `Coop_LatchInput`: host only (guest input travels on its own stream).
- `Coop_LocalHud`: guest overlays its own equipment icon from `loadout`
  (not implemented yet: until Phase 3 the guest shows the host's HUD item).

## 8. Removals summary

Remove or reduce (all referenced in §2): the `Viewport`/`MapScroll` machinery,
`Coop_MoveGuest` guest-camera/scroll/transition/menu paths,
`Coop_ProjectGuestView`, `Coop_PrepareOverworldView`, the `gameplay` lockstep
exchange and `CoopParty` divergence check, and the shared-menu handoff. Host
inventory of guest-pose data (`player2Oam`/`player2Tiles`) is retained only as
the host's own rendering detail for the guest sprite.

## 9. Tests (`tests/coop.c`, `tests/coop.sh`)

The headless Linux harness currently drives two full simulations and asserts
lockstep/party behavior (`tests/coop.c:102-136`). Rewrite for the new model:

- **Guest renders host frame**: periodically compare a rendered-frame checksum
  (or selected PPU/VRAM words) between host and guest; assert they match.
- **Guest clamped at edge**: drive guest toward the viewport edge; assert guest
  position is clamped, host position unchanged, and both agree on the guest echo.
- **Out-of-bounds recovery**: scroll the host viewport past Player 2 and verify
  that both devices show Player 2 at the host player's current position.
- **Guest cannot transition**: hold guest toward a screen edge / door / stair;
  assert the host does not change room from guest input; assert guest follows a
  host-initiated transition.
- **Private menu**: guest opens the menu; assert host `main_module_index` /
  `submodule_index` are unaffected; change guest loadout; assert the host sees
  the new `loadout` and renders the matching item.
- **Join / snapshot / save isolation**: preserve (guest never writes host save;
  `tests/coop.sh:26`).

`tests/coop.sh` links `src/*.o` (line 7), so a new `src/coop_state.c` is picked
up automatically by the wildcard build (`Makefile:2`).

## 10. SPEC.md updates

**Done.** SPEC.md now documents the host-authoritative model:

- "Local co-op" describes the render-only guest, the host's single shared
  camera/viewport, and host-controlled transitions.
- "Area transitions" is host-only: the guest's triggers are refused, the guest
  follows the host, and the host applies the exit rules.
- "Lobby and handoff" and the co-op test matrix match the self-contained host
  state stream instead of the lockstep exchange, competing transitions, or
  per-player viewports.
- Join/snapshot rules remain; "synchronized input ticks" / "disagreement"
  wording is replaced by the authoritative stream and the absence of a desync
  failure mode.
- Item warps (Magic Mirror, flute) and scripted cutscenes are noted as still on
  the legacy follow-the-guest path until they move to host control.

The host has the original pausing maps and inventory. The guest has local
maps and a local equipment menu (§6). The host applies viewport
clamping and out-of-bounds recovery (§5).

## 11. Phasing (each phase keeps the build green; testable)

- **Phase 0 — state serializer foundation.** Add `src/coop_state.c`:
  `CoopWorldState` build/apply, VRAM + SRAM delta encode/decode, and a
  round-trip unit test. Not wired into gameplay yet. `Makefile` wildcard picks
  it up.
  - **Done:** `src/coop_state.{h,c}` — VRAM + SRAM delta codec,
    `CoopWorldState` capture/apply (PPU render subset, HDMA ch6/7, the three
    g_ram scalars, OAM/CGRAM/player2), and the `CoopWorldState` wire codec
    (`CoopState_EncodeFrame`/`DecodeFrame`, `CoopStateEncoder` mirrors: 672 B
    fixed frame, CGRAM delta, optional 925 B player-2 block). Round-trip +
    rollback tests in `tests/coop_state.c` (run via `bash tests/coop_state.sh`).
    Builds clean under `-Werror` and links into `zelda3`.
  - **Remaining (validation):** confirm the field set end-to-end by diffing a
    host vs guest rendered frame in Phase 1 (§12).
- **Phase 1 — guest render-only.** Host captures + sends the state frame; guest
  applies it and skips `Module_MainRouting`. Keep host-side guest-movement
  resolution and transition authority. Validate with `tests/coop.sh`.
  - **Done:** `Coop_IsRenderOnlyGuest()` gates the guest frame loop
    (`ZeldaRunFrameInternal` / `ZeldaRunFrame`, `Interrupt_NMI`,
    `ZeldaDrawPpuFrameWithCallback`): the guest runs no simulation, no NMI
    uploads and no register writes, only the audio NMI with the host's streamed
    music/SFX commands, then renders the applied state. The lockstep exchange is
    gone: `kPacket_Input` upstream (input + sequence, resent while waiting),
    `kPacket_State` downstream (chunked payload, one per host frame),
    `kPacket_Resync` for a rebuild from zero. The host streams after its NMI, so
    guest frame `tick` == host frame `tick`. `Coop_PrepareOverworldView` is
    removed: both peers render the one camera from the host's VRAM.
    `tests/coop.c`/`coop.sh` now hash the rendered pixels of each frame on both
    peers and compare them per state tick (plus snapshot retransmit drops, the
    guest's SRAM isolation, host-side guest movement and a host-initiated
    dungeon → overworld transition).
  - **Superseded by Phase 1b (thin guest)** below: streaming the full render
    state (PPU registers, OAM, CGRAM, HDMA table, VRAM/SRAM deltas) produced
    guest artifacts (VRAM delta lag during room transitions, resync wipes) and
    cost ~700 B/frame, so the model was flipped to a guest-rendered map with a
    position-only stream.
- **Phase 1b — thin guest (map rendered by the guest).**
  - **Done:** `CoopPos` (§4.1) replaces the render-state frame: ~200 B/frame
    with camera, background PPU config, the two Link poses, audio and room
    change context. `src/coop_render.c` rebuilds the dungeon room locally on the
    guest (`Dungeon_LoadAndDrawRoom` + `InitializeTilesets` +
    `Dungeon_LoadPalettes`), applies the streamed background registers and the
    animated-tile phase each frame, and draws only the two player sprites
    (host pose in `ppu->oam` + VRAM tiles, guest pose in the `player2`
    buffers). Removed: the render-state codec, VRAM/SRAM deltas, hash and
    resync. `tests/coop.sh` compares the host's and guest's background digests
    (tilemaps, static CHR, CGRAM, BG layer config) — identical for the dungeon
    room — plus room load, guest sprite, host-resolved guest movement, snapshot
    retransmit and SRAM isolation.
  - **Not yet (next phases):** overworld/dark-world background (module 9/11) —
    done, see Phase 1c — dynamic background patches — done, see Phase 1d —
    special rooms/cutscenes, HUD rendering on the guest, and the host-side
    markers on the guest.
- **Phase 1d — dynamic background patches.**
  - **Done:** the host keeps a mirror of the background the guest built when
    the room changed (`ppu->vram[0..0x2000)` for dungeons, `dung_bg2[0..0x1000)`
    for the overworld) and streams up to 24 words per frame that differ from it
    (`CoopPos.tile_patch_*`): doors, torches, water, pushed blocks, overlays.
    Changed tiles are refreshed with absolute values, including restored tiles.
    On the overworld the guest patches `dung_bg2` before rebuilding the visible
    ring. `tests/coop.c`
    flips a tile on the host mid-session and checks the guest's digest matches.
- **Phase 1e — overworld ambient overlay + enemies.**
  - **Done:** `overlay_id` is streamed and the guest rebuilds the overlay's BG1
    tilemap locally (fixes the rain rendering: it was blending stale BG1).
    Up to 116 visible non-player OAM entries (enemies, NPCs, ancilla, effects)
    are streamed with their host slots. `tests/coop.sh` compares the
    visible-OAM digest (with a synthetic moving enemy) and the overlay's BG1
    tilemap digest for the rain screen. The Linux `Makefile` now tracks header
    dependencies (`-MMD -MP`), which had been silently leaving stale objects.
  - **Renderer:** the PSP renderer now draws these overlays natively — an
    additive BG1-subscreen blend (`GU_ADD`) over the main screen instead of the
    per-pixel software color-math path — detected from PPU state so rain,
    forest and mist all take it (see `PSP_TILE_RENDERER_SPEC.md`).
  - **Renderer (dark rooms):** the PSP renderer also draws the subtractive
    dark-room lamp cone (Hyrule Castle sewers, Palace of Darkness, Castle
    tower) natively — the main screen is drawn raw and the BG1 subscreen cone is
    subtracted with the GE's reverse-subtract blend — instead of the per-pixel
    software color-math path, detected from PPU state so every dark room takes
    it (see `PSP_TILE_RENDERER_SPEC.md`).
  - **Deferred:** per-frame sprite-CHR updates (`NMI_UpdateObjChar*`, animated
    boss/beam tiles) are not streamed yet; enemy tiles come from the room's
    `InitializeTilesets()`.
- **Phase 1f — host-only transitions + shared host camera.**
  - **Done:** the host owns the single shared camera/viewport — both peers
    render the host's camera — and only the host's player changes rooms/layers.
    Host-controlled camera and transitions provide the most consistent co-op
    gameplay and avoid the inconsistent bugs caused by competing views/exits.
    While the guest is simulated (`Coop_GuestTransitionsBlocked()`), the
    guest's transition triggers are refused and the guest player is held at the
    boundary instead
    (`Link_RejectGuestTransition`): doorway crossings (`HandleDoorTransitions`),
    in-room stairs, ledge drops and deep-water layer changes
    (`Dungeon_HandleLayerChange`), pit falls (`LinkState_Pits`), the hookshot
    layer change and the sword-cut pit, dungeon screen edges
    (`Dungeon_TryScreenEdgeTransition`), and the overworld entrances, screen
    transitions and special-overworld exit (`Overworld_UseEntrance`,
    `OverworldHandleTransitions`, `ScrollAndCheckForSOWExit`). The guest follows
    the host's transition via the existing arrival path. `tests/coop.c` walks
    the guest into the dungeon exit first and asserts the host is still in the
    room (`coop_guest_transition_rejects > 0`), then walks the host out.
  - **Still guest-initiated (follow the old adopt path):** item warps (magic
    mirror, flute) and scripted cutscenes.
- **Phase 1c — overworld background.**
  - **Done:** the guest rebuilds overworld screens locally too
    (`Overworld_LoadGFXAndScreenSize` + tilesets + palettes +
    `Overworld_DrawQuadrantsAndOverlays`) and rebuilds the visible BG2 ring from
    the screen's map16 every frame (`BuildOverworldRing`). The room context now
    carries `ow_entrance_value` and the host's memorized map16 patches (opened
    doors, destroyed rocks, event overlays, the dungeon-exit tile) — up to 48
    words, retried until the guest acknowledges the room. `tests/coop.sh` compares both the dungeon and the
    overworld digests (tilemaps/CHR/CGRAM/BG config, overworld map16 + visible
    ring).
- **Phase 2 — movement resolver + clamp.** Host resolves guest movement from
  `coop_guest_input` with the viewport clamp; remove guest transition paths
  (`dungeon.c`/`overworld.c`); delete `Coop_MoveGuest`'s camera/scroll/menu.
- **Phase 3 — local menu.** The guest has local maps and equipment. The host
  has the original maps and inventory, which pause the world (§6).
- **Phase 4 — cleanup + tests + spec + perf.** Delete viewport/`MapScroll`/menu
  dead code; extend tests (§9); update SPEC.md (§10); measure guest sim time
  (expected ~0) and render/FPS.

## 12. Risks / open items

- **VRAM delta bandwidth** on real PSP Ad Hoc: the per-frame delta budget
  (`kCoopState_DeltaBudget`, 6144 B) is a guess; verify on hardware. A room
  transition drains over several frames, so the guest briefly lags the host
  (measured as "transitional" frames in the test); raise the budget or add a
  bulk transfer if the lag is visible.
- **State-frame framing**: the fixed `CoopWorldState` frame is 690 B and the
  `GamePacket` data area is 1024 B, so steady state fits one packet. Payloads
  are chunked (`kPacket_State`, 1024 payload bytes per chunk, reassembled by
  `off`/`total`) so CGRAM/HDMA deltas, the player-2 block and VRAM/SRAM bursts
  can exceed a single packet.
- **Per-frame hash cost**: `CoopState_Hash` re-encodes the state canonically
  and hashes 64 KB VRAM + 8 KB SRAM on both peers every frame (~0.2-0.5 ms on
  PSP by estimate). It is the parity/resync signal; optimize (incremental
  hashing) or gate it behind a flag if profiling shows it matters.
- **Renderer dependencies beyond `ppu`**: the shared traversal also reads HDMA
  ch6/7 channel state, `hdma_table_dynamic` contents, `HDMAEN_copy`,
  `irq_flag`, `selectfile_var8`, the side space and the marker coordinates.
  All of these are now in the state frame (§4.2) and the host/guest pixel-hash
  comparison in `tests/coop.sh` covers them end-to-end for the Linux software
  renderer. The PSP GE renderer consumes the same `Ppu` struct, but its output
  has not been compared on hardware yet.
- **Guest menu extraction**: choose option A (extract existing menu drawing) vs
  B (lightweight local menu) in Phase 3.
- **Clamp edge cases**: dungeon doorways, stairs, pits, and moving host camera;
  ensure the guest is never trapped and respawns at the host's arrival point on
  transitions.
- **Movement latency**: host resolves movement → ~1 RTT before the guest sees
  its own move. Add client-side prediction/reconciliation over the streamed
  `guest_x/guest_y` echo if latency is perceptible.
- **Test harness rewrite**: headless Linux uses the software renderer path; the
  frame-checksum assertions should target that path.
- **FPS expectation**: per SPEC.md measurements the PPU render (~18-20 ms in
  later rooms) dominates. Removing guest simulation cuts the whole game loop
  from the guest, but the guest still renders the same scene, so worst-case FPS
  is bounded by render cost — not expected to jump to 60 in heavy rooms.

### Guest playtest findings (2026-12-27)

Observed in a two-PSP co-op session on the host-authoritative build
(TRAIL 0.6.2). Recorded with the code paths that look relevant; none of these
are fixed yet.

- **Guest has no music or sound effects.** The guest only replays the audio
  commands streamed in the state frame: `coop_render.c:297-307` latches
  `CoopPos.music/sfx_*` into `music_control`/`sound_effect_*` and
  `nmi.c:110-145` plays them. Song-bank uploads (`LoadSongBank`,
  `audio.c:560`, reached through `Sound_LoadIntroSongBank` and the per-area
  `Load*Songs` helpers) are host-only: the guest returns out of
  `ZeldaRunFrameInternal` (`zelda_rtl.c:338-347`) before
  `ZeldaInitializationCode` (`zelda_rtl.c:267-275`) and never runs gameplay
  code, so a bank switch on the host is not replayed on the guest. The join
  snapshot carries APU RAM/DSP, so audio should at least work after joining —
  check that the streamed bytes reach `Interrupt_NMI_AudioParts_Locked` and
  that `ZeldaPushApuState`/`ZeldaRenderAudio` actually feed the PSP audio
  device on the guest.
- **Guest has no dialogue.** Dialogue runs in module 14
  (`Module0E_Interface`, `misc.c:151-180`) with submodule 2 = `RenderText`
  (`messaging.c:182-192`), which is not one of the paused menus
  (`coop.c:284-286`), so the guest keeps rendering the scene. The dialogue
  border and VWF text tilemap reach VRAM through host NMI uploads:
  `RenderText_Draw_Finish` (`messaging.c:2510-2521`) sets
  `nmi_load_bg_from_vram`, and `nmi.c:239-262` copies the tilemap from
  `g_ram+0x10000` (`messaging_buf`). The guest returns before NMI uploads
  (`nmi.c:147-156`), and the streamed tile patches that would carry those
  VRAM words are gated on the room module: `CaptureBackgroundPatches`
  (`coop.c:742-783`) only mirrors `vram[0..0x2000)` for module 7 and
  `dung_bg2` for modules 9/11, and `CoopRender_ApplyPos`
  (`coop_render.c:400-413`) only applies patches when `p->module` is 7 or
  9/11, so nothing produced in module 14 is applied.
- **Corrupted screen at the Master Sword pedestal scene (guest).** The scene
  (`sprite_main.c:2067-2260`) runs the palette blinding-white filter and
  palette animation (`overworld.c:2835-2869`), spawns the light fountain/beam
  sprites (64x64 sprites) and then the item receipt. The guest forces
  `HDMAEN_copy = 0`/`irq_flag = 0` outside the world map
  (`coop_render.c:380-396`), skips every host NMI VRAM upload, and only
  receives BG1/BG2 tilemap words, `dung_bg2` map16 patches and the two Links'
  pose tiles (`coop_render.c:229-279`). Sprite CHR for those effect sprites
  and any effect-only upload are not in the stream. Capture a host/guest frame
  pair in the scene to confirm which layer is corrupt before changing the
  state frame.
- **Player 2 horizontal clamp is 4:3 sized.** Fixed 2026-12-27: the clamp and
  the out-of-viewport recovery in `Coop_MoveGuest` now use
  `GuestViewportHorizontalBounds` (`ZeldaGetPpuSideSpace` clamped to
  `ppu->extraLeftRight`), the same bounds the streamed `extra_left`/`extra_right`
  and `PpuSetExtraSideSpace` use, so Player 2 can use the full 424x240 PSP
  viewport. `tests/coop.sh` now runs at 16:9 and checks that a guest inside the
  side space is neither clamped nor teleported.
