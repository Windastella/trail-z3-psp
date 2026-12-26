# Co-op: Host-Authoritative Redesign Plan

This document is the implementation plan for replacing the current **lockstep**
co-op model with a **host-authoritative thin guest**. It is grounded in the
current code (`src/coop.c`, `src/coop_net.c`, `src/zelda_rtl.c`, `src/main.c`,
`src/nmi.c`, `snes/ppu.h`). It supersedes SPEC.md "Local co-op" rules that
describe two independent simulations, per-player viewports, a shared inventory
screen, and competing transitions.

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

## 4. Render-state transfer (new `src/coop_state.c`)

Because the guest shows the host's exact viewport, the guest reproduces the
host's frame from streamed PPU state. This is the main new engineering piece.

### 4.1 What the guest renderer actually reads

From `ZeldaDrawPpuFrameWithCallback` (`src/zelda_rtl.c:183-226`) and
`PspRenderer_RenderFrame` (`src/platform/psp/psp_renderer.c:1092-1141`):

- `g_zenv.ppu` fields (see `snes/ppu.h:72-174`): `screenEnabled`,
  `screenWindowed`, `mosaic*`, `objTileAdr1/2`, `objSize`, `window1/2*`,
  `windowsel`, color-math fields, `forcedBlank`, `brightness`, `mode`,
  `bgLayer[].hScroll/vScroll` + `tilemapWider/Higher/tilemapAdr/tileAdr`,
  `m7*`, `oam[0x110]`, `cgram[0x100]`, `vram[0x8000]`, `extraLeftRight`,
  `renderFlags`, `player2*`.
- HDMA/Mode7/IRQ scalars used by the shared traversal: `HDMAEN_copy`,
  `g_zenv.dma` channel 6/7 tables (`kMapModeHdma0/1`, `kAttractIndirectHdmaTab`,
  `hdma_table_dynamic`), `irq_flag`, `selectfile_var8` (BG3 IRQ scroll).
- `g_ppu_render_flags`, `g_snes_width`, `g_snes_height` (set locally from
  config; not streamed).

The guest does **not** need `g_ram` simulation state for rendering, except the
small HUD item overlay (kept local) and the HDMA/IRQ scalars above.

### 4.2 State frame struct (proposed)

```c
typedef struct CoopWorldState {
  uint32 tick, seq;
  // PPU register subset (snes/ppu.h) — ~96 B
  uint8  screenEnabled[2], screenWindowed[2], mosaicEnabled, mosaicSize;
  uint16 objTileAdr1, objTileAdr2; uint8 objSize;
  uint8  window1left, window1right, window2left, window2right; uint32 windowsel;
  uint8  clipMode, preventMathMode; bool addSubscreen, subtractColor, halfColor;
  uint8  mathEnabled; uint8 fixedColorR, fixedColorG, fixedColorB;
  bool   forcedBlank; uint8 brightness, mode;
  BgLayer bgLayer[4];       // scroll + tilemap flags
  int16  m7matrix[8]; bool m7largeField, m7charFill, m7xFlip, m7yFlip;
  uint8  extraLeftRight, renderFlags;
  uint8  irq_flag, selectfile_var8, hdma_en_copy;
  // dynamic render buffers
  uint16 oam[0x110];        // 544 B
  uint16 cgram[0x100];      // delta-coded; 512 B raw
  uint8  player2Count; uint16 player2Oam[24], player2Tiles[0x1b0];
  uint8  player2Sizes[12];
  // echo for prediction/reconciliation
  int16  guest_x, guest_y; uint8 guest_anim, guest_dir;
} CoopWorldState;
```

Implemented in `src/coop_state.h` as `CoopWorldState` with
`CoopState_Capture` / `CoopState_Apply` (`src/coop_state.c`). Decisions baked
in:

- HDMA channel 6/7 state is reduced to the fields `SimpleHdma_Init` reads
  (`aAdr, aBank, bAdr, mode, indBank, indirect`); `hdmaActive` is not carried
  because `dma_startDma(HDMAEN_copy, true)` derives it on the guest from
  `hdma_en_copy`.
- The three g_ram scalars (`irq_flag`, `selectfile_var8`, `hdma_en_copy`) are
  carried in the struct; the guest frame loop writes them into g_ram before
  rendering (`CoopState_Apply` does not touch g_ram).
- `CoopState_Apply` bumps `ppu->paletteVersion` only when `cgram` changed, so
  `PpuBeginDrawing` rebuilds its color/blend caches. Tile caches are per-frame
  (keyed by `tileCacheGen`), so VRAM deltas need no extra invalidation.
- `brightness` changes are handled by `PpuBeginDrawing` itself.
- `tick`/`seq` and the `guest_*` echo fields are caller-owned; capture leaves
  them untouched.

### 4.3 VRAM delta

- Host keeps `uint16 vram_mirror[0x8000]` (what the guest last received).
- Each frame diff `ppu->vram` against the mirror; emit runs
  `{ uint16 offset, uint16 len, uint16 data[len] }` up to a per-frame byte cap.
- On transition / join / cap overflow, send a full-VRAM burst (chunked through
  the existing `kChunk` framing).
- Reuse the renderer's existing dirty-atlas notion
  (`PSP_TILE_RENDERER_SPEC` / `PspEnsure*Tile` stamps) as a guide, but the
  authoritative diff lives in `coop_state.c`.

### 4.4 SRAM delta

- Host keeps `sram_mirror[8192]`, sends changed 32-byte blocks.
- Guest applies to `g_zenv.sram`; the guest menu reads this mirror (§6).

### 4.5 Bandwidth budget (steady state, 60 Hz)

`CoopState_EncodeFrame`/`CoopState_DecodeFrame` (`CoopStateEncoder` holds the
host mirrors) pack the per-frame `CoopWorldState` part:

- Fixed part (scalars + `oam[0x110]` + empty CGRAM delta + player-2 flag):
  **672 B**.
- CGRAM: changed-word delta stream (6 B per changed run word).
- Player-2 pose: 1-byte flag; when changed adds **925 B** (count + OAM +
  tiles + sizes).
- VRAM delta: 0 in steady state, bounded bursts (separate codec).
- SRAM delta: 0 in steady state (separate codec).

Steady state ≈ 672 B/frame (~40 KB/s). Still under the 1024 B `GamePacket`
data area with ~350 B headroom for small CGRAM/VRAM/SRAM deltas; larger bursts
(initial full VRAM, room transitions, full CGRAM) need chunking or a larger
state-frame packet in Phase 1 (§12).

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
Coop_EndPlayers();        // prepare player2 sprites, capture CoopWorldState + deltas
NMI_PrepareSprites();
```

### Guest

```
// No Module_MainRouting.
Coop_ApplyWorldState();   // copy streamed PPU regs/OAM/CGRAM + VRAM/SRAM deltas
                          // into g_zenv.ppu and g_zenv.sram
```

`NMI_PrepareSprites()` is not run on the guest; the streamed `ppu->oam` is
already final. The guest render path is unchanged — `DrawPpuFrameWithPerf`
(`src/main.c:150`) reads `g_zenv.ppu` and draws the identical frame.

### `src/main.c:700-752`

- Replace `Coop_Frame(&synced)` with `Coop_NetFrame(&input)`: guest sends
  `CoopGuestInput`, host sends `CoopWorldState` + deltas. Drop the lockstep
  `inputs = synced` override. Keep `ZeldaRunFrame(inputs)` and the perf logging.

### `src/nmi.c:147-148, 212-213`

- `Coop_LatchInput`: host only (guest input travels on its own stream).
- `Coop_LocalHud`: guest overlays its own equipment icon from `loadout`.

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

- Rewrite "Local co-op" (lines 131-150): host-authoritative; single host
  viewport; guest clamped to the viewport edge (acts as wall); guest never
  initiates transitions or cutscenes; guest menu (map + inventory) is private
  and non-interrupting; guest does not simulate; guest follows host transitions.
- Update the co-op test matrix (lines 178-184) that assumes guest-initiated /
  competing transitions and per-player viewports.
- Keep join/snapshot rules (lines 118-120); adjust "synchronized input ticks" /
  "disagreement" wording to the new authoritative stream.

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
- **Phase 2 — movement resolver + clamp.** Host resolves guest movement from
  `coop_guest_input` with the viewport clamp; remove guest transition paths
  (`dungeon.c`/`overworld.c`); delete `Coop_MoveGuest`'s camera/scroll/menu.
- **Phase 3 — local menu.** Implement the guest private map + inventory menu;
  remove the shared-menu handoff.
- **Phase 4 — cleanup + tests + spec + perf.** Delete viewport/`MapScroll`/menu
  dead code; extend tests (§9); update SPEC.md (§10); measure guest sim time
  (expected ~0) and render/FPS.

## 12. Risks / open items

- **VRAM delta bandwidth** on real PSP Ad Hoc: cap bytes/frame, fall back to a
  full burst on overflow; verify on hardware.
- **State-frame framing**: the fixed `CoopWorldState` frame is 672 B and the
  `GamePacket` data area is 1024 B, so steady state fits. Full-VRAM bursts,
  room transitions and full-CGRAM updates exceed one packet — Phase 1 must
  chunk the frame or give state frames a larger packet kind (reusing the
  `kChunk`/sequence scaffolding from the snapshot transfer).
- **Renderer dependencies beyond `ppu`**: the shared traversal also needs HDMA
  ch6/7 tables, `HDMAEN_copy`, `irq_flag`, `selectfile_var8`. These are now
  captured in `CoopWorldState` (§4.2); still confirm the set end-to-end by
  diffing a host vs guest rendered frame in Phase 1.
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
