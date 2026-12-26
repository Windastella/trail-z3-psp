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
| Map + inventory menu | Own (pauses only host's screen) | **Private, non-interrupting** |
| NPC interaction | Resolves for both | Sends press edge; receives result |
| Rendering | Full | Full render of host-streamed PPU state |
| Viewport edge | — | Guest is clamped to host viewport (acts as wall) |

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

Replace the two-way `ExchangeGameplay` with two independent one-way streams.

Implemented packet kinds: `kPacket_Input` (guest → host: held buttons + input
sequence, resent every ~16 ms while the guest waits) and `kPacket_State`
(host → guest: one chunk of a `CoopPos` frame, `sequence` = frame seq, `total`
= payload length, `features` = chunk offset). The host drains its queue
non-blockingly every tick and streams one frame after its NMI; the guest blocks
for at least one complete frame per tick and then drains whatever else is
queued so it never misses a room change. The frame is self-contained
(latest-wins): no mirrors, no resync, no hashes — a lost packet costs one frame
of staleness and the next frame repairs it.

### 3.1 Guest → Host (upstream, ~60 Hz, ~12 B payload)

```c
typedef struct CoopGuestInput {
  uint16 buttons;   // held
  uint16 pressed;   // just-pressed edges (for interact / item use / menu)
  uint8  loadout[6];// y, x, l, r, bottle, current
  uint8  seq;       // ack / sequence
} CoopGuestInput;
```

- No position, no camera, no transition request.
- Host derives the guest's movement from `buttons` in its own tick.
- `loadout` is the guest's local equipment selection (see §6).
- Phase 1 carries only `input` (held buttons) + `sequence` in `GamePacket`;
  pressed edges and `loadout` arrive with the guest menu in Phase 3.

### 3.2 Host → Guest (downstream)

Tiered by update rate (see §4 for contents):

- **Per-frame state frame** (~60 Hz): PPU register subset, OAM, CGRAM delta,
  `player2*` sprite arrays, HUD/health deltas, guest position echo.
- **VRAM delta** (changed runs; bursts on transitions).
- **SRAM delta** (8 KB mirror deltas; feeds guest menu).
- **Events** (on trigger, reliable): dialogue text, cutscene/transition commit,
  pickup/damage result, NPC-interaction result, music/area change.

### 3.3 Ordering & reliability

- Add a monotonic `sequence` + `tick` to both streams.
- Per-frame state: unreliable, latest-wins; the guest applies the newest frame.
- Transitions and events: reliable/ordered via a small resend cache (reuse the
  existing `last_reply` retransmit idea in `coop_net.c:144-146`).
- On sequence gap or timeout, the guest requests a fresh full state frame
  (VRAM full + snapshot-equivalent). Host can resend.

### 3.4 Join / mid-game snapshot (unchanged)

Keep the existing join handshake and chunked snapshot transfer:
`GuestJoinAndReceiveSnapshot()` / `HostSendSnapshot()` (`src/coop_net.c:178-360`)
and `ZeldaSaveSnapshot` / `ZeldaLoadSnapshot` (`src/zelda_rtl.c:933-956`). This
remains the initial sync. After join, steady state uses the delta streams above
instead of a full 200 KB snapshot.

## 4. Thin-guest stream (`src/coop_state.{h,c}`, `src/coop_render.{h,c}`)

The first cut streamed the full render state (PPU registers, OAM, CGRAM,
HDMA table, VRAM/SRAM deltas). Testing showed that approach produces guest
artifacts: VRAM deltas are budgeted so the guest trails during room
transitions, and any resync wipes the screen. It also cost ~700 B/frame.

The model was therefore flipped to a **thin guest**:

- The guest **renders the map itself** from its own copy of the game data. No
  VRAM, CGRAM, OAM or map state is streamed.
- The host streams **only positions/config**, ~200 B/frame (was ~700 B).
- The guest renders **only the two player sprites**. No enemies, NPCs,
  ancilla or overlays are drawn on the guest.

### 4.1 `CoopPos` (every frame, ~200 B)

```
u32 seq
u8  module, submodule
u16 room
u8  overlay_id                        // ambient overlay (rain 0x9f, forest, ...)
u8  tm, ts, bgmode, mosaic, inidisp, cgwsel, cgadsub
u8  coldata[3], sc[4] (BG1SC..BG4SC), anim_phase
i16 bg1h, bg1v, bg2h, bg2v            // camera scroll
u8  extra_left, extra_right, extra_bottom
CoopLinkPose host, guest              // 12 OAM entries + Link gfx selector
u8  host_oam_base                     // host Link's OAM slot
u8  oam_count; (slot, x, y, chr, attr, ext)[40]  // other visible sprites
u8  music, sfx_ambient, sfx1, sfx2    // audio commands the host NMI consumed
u8  tile_patch_count; (u16 addr, u16 value)[24]  // dynamic background patches
u8  has_room_ctx; CoopRoomCtx room_ctx // only when the room changed
```

`CoopLinkPose` carries Link's 12 sprite entries (x, y, charnum, attr, extended
bits) plus the `link_dma_*` inputs that select Link's tile graphics
(`NMI_PreparePlayerGraphics`), so each device picks the same tiles from its own
`kLinkGraphics`. The host player's sprites go to the host's OAM slots
(`host_oam_base`); every other visible sprite (enemies, ancilla, effects) is
listed with its slot so the guest's OAM is an exact copy of the host's.

### 4.2 Room context (`CoopRoomCtx`, room change only)

`room, module, submodule, floor, palace, main_theme, quadrant_size, doorway,
flags (lights out / dark lantern), palette_swap, hud_pal, entrance,
entrance_pos (ow_entrance_value), patch_count + up to 48 (addr, value) map16
patches` (about 16 B for a dungeon room, up to ~210 B in the overworld when the
screen has memorized changes).

Sent once per room so the guest can rebuild that room locally; it is the only
"map state" on the wire and it is far smaller than the room's tile data. The
patches are the host's `memorized_tile_addr/value` (opened doors, destroyed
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
  `player2` buffers, and every other visible OAM entry (enemies, ancilla,
  effects) at its host slot, so the guest draws what the host draws.
- **Every frame** (`CoopRender_ApplyPos`): write the streamed background PPU
  registers with `zelda_ppu_write` (TM/TS/BGMODE/MOSAIC/INIDISP/CGWSEL/CGADSUB/
  COLDATA/BG1SC..BG4SC/BG1..2 HOFS/VOFS), side space, the animated-tile phase
  (copies `g_ram[0xa680 + phase*0x400]` into `animated_tile_vram_addr` like
  `NMI_DoUpdates`), the two player poses, and the audio commands. HDMA/IRQ are
  forced off (no HDMA effects on the guest).
- **Host player**: 12 entries in `ppu->oam` at slots 0..11 + Link's tiles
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

## 5. Guest movement authority + viewport clamp

In `src/coop.c` (host side only), replace the lockstep guest simulation with a
single resolver invoked from the host's normal gameplay tick:

1. Run the host player exactly as solo.
2. Run the guest player update from `coop_guest_input` using the existing
   `Coop_EnterGuest` / `Link_Main` / `Coop_LeaveGuest` player-register swap, but
   with the host's single camera/scroll (no `MapScroll`, no `Viewport_Select`).
3. **Clamp** the guest to the host viewport after movement:
   - `x ∈ [BG2HOFS_copy2 + inset, BG2HOFS_copy2 + 256 - inset]`
   - `y ∈ [BG2VOFS_copy2 + inset, BG2VOFS_copy2 + height - inset]`
   - `inset` ≈ sprite half-size; clamp position and zero the blocked velocity.
   - Clamp bounds recomputed each tick as the host scrolls.
4. **Never run guest transitions.** Remove from the guest path:
   - `Dungeon_TryScreenEdgeTransition()` (`src/dungeon.c:6528-6529` region)
   - `Overworld_UseEntrance()`, `OverworldHandleTransitions()`,
     `ScrollAndCheckForSOWExit()` (`src/overworld.c` `Module09_Overworld`)
   - door/stairs/edge triggers sourced from guest input.
   The guest still follows the host's transition automatically because the host
   simulates it and streams the resulting state.
5. Guest menu open: guest sends zeroed movement input; host sees the guest stand
   still. No `main_module_index = 14` handoff.

Edge cases to handle: host-initiated room change respawns the guest at the
host's arrival point (not the clamped edge); pit/fall respawn uses host logic;
guest clamp must not trap the guest in walls or doors.

## 6. Guest local menu (map + inventory)

- Guest-owned UI rendered on the guest device only, reading `g_zenv.sram`
  mirror + `loadout`. Opening it never changes host state.
- Guest can view map + inventory (read-only) and change its own equipment; the
  new `loadout` is sent upstream (§3.1) so the host renders the guest's item.
- Consumable *use* still flows to the host as an input edge.
- Implementation options (discovery item — pick one in Phase 3):
  - **A.** Extract the existing inventory/map drawing (menu module 14 code) into
    a render-only helper the guest calls.
  - **B.** A lightweight local menu state machine that reuses the same assets.
- Remove the shared-menu handoff (`guest_menu`, `main_module_index = 14`,
  `saved_module_for_menu` use) from `src/coop.c`.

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

**Still open from the plan:** the guest menu (map + inventory) is not yet
private/non-interrupting (§6), and the host viewport clamp (§5) still needs the
final movement-resolver pass, though the guest is already render-clipped to the
host viewport and cannot start transitions.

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
    The patches are absolute (against the room-entry background), so a dropped
    frame is repaired by the next one — no acks, no resync. On the overworld the
    guest patches `dung_bg2` before rebuilding the visible ring. `tests/coop.c`
    flips a tile on the host mid-session and checks the guest's digest matches.
- **Phase 1e — overworld ambient overlay + enemies.**
  - **Done:** `overlay_id` is streamed and the guest rebuilds the overlay's BG1
    tilemap locally (fixes the rain rendering: it was blending stale BG1).
    Every visible non-player OAM entry (enemies, ancilla, effects) is streamed
    with its OAM slot and the host player is drawn at the host's slot, so the
    guest's OAM is an exact copy of the host's. `tests/coop.sh` compares the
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
    words, sent once per room. `tests/coop.sh` compares both the dungeon and the
    overworld digests (tilemaps/CHR/CGRAM/BG config, overworld map16 + visible
    ring).
- **Phase 2 — movement resolver + clamp.** Host resolves guest movement from
  `coop_guest_input` with the viewport clamp; remove guest transition paths
  (`dungeon.c`/`overworld.c`); delete `Coop_MoveGuest`'s camera/scroll/menu.
- **Phase 3 — local menu.** Implement the guest private map + inventory menu;
  remove the shared-menu handoff.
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
