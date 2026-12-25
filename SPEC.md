# Zelda3 PSP specification

This document defines the target behavior for the first PSP release. It covers single-player play and two-player local co-op. Internet matchmaking, larger groups, and independent exploration of separate areas are outside this release.

## PSP build

- Provide a PSP build target using the PSP toolchain. Document the prerequisites, clean build command, output path, and installation under `PSP/GAME/`.
- Produce an `EBOOT.PBP` that runs on PSP hardware. Keep user-extracted `zelda3_assets.dat` separate and document where to place it. Report missing assets clearly at startup.
- Support the PSP display, audio, physical controls, and local save and load. Single-player play must work with WLAN disabled.

## Local co-op

One PSP hosts a game. A second PSP discovers and joins it over PSP Ad Hoc without an access point. Each player controls their own character. Both systems must show the same active area, both characters, and the same shared world changes. The host confirms shared state and resolves competing transitions.

## Area transitions

A transition is any event that moves play to a different room, screen, map, or world. Examples include doors, stairs, overworld boundaries, warps, and scripted transfers. Ordinary camera movement within an area does not count.

1. **Request.** Either player can trigger a transition without waiting for the other player to reach the exit. Record the current area instance, shared simulation tick, initiating player, and exit or scripted destination.
2. **Choose once.** The host validates requests against the current area and game state. Process shared ticks in order, accounting for both players' inputs before committing a tick. The earliest valid trigger wins regardless of packet arrival order. If both trigger on the same tick and no finer ordering exists, choose the host's request.
3. **Commit.** The host sends both systems one decision with a unique transition ID, initiator, destination, and arrival position. Lock further transitions while loading. Discard losing requests and ignore duplicates or delayed requests from the previous area instance, even if the party later returns there.
4. **Spawn together.** Apply the winning exit's normal arrival rules to the initiator. Place the other player at exactly the same destination coordinates and floor as the initiator, regardless of where the other player was. Allow initial overlap so both can move away.
5. **Resume.** Both systems acknowledge the same transition and resume play once both are ready. Require a fresh trigger before accepting another transition. If the connection drops while loading, end co-op with a visible error instead of waiting indefinitely.

## Acceptance tests

Use two PSP systems for co-op tests. Verify the outcome on both screens.

| Scenario | Expected result |
| --- | --- |
| Clean PSP build and offline launch | The documented build produces a bootable package. With WLAN off, start a game, move, save, and reload. |
| Ad Hoc session | The guest finds and joins the host without a router. Both players can move independently and see each other. |
| Guest enters stairs while host is across the room | Both arrive at the guest's stair landing on the same floor and coordinates. |
| Host crosses a screen boundary while guest stays behind | Both arrive together at the host's entry point. |
| Guest triggers first and host selects a different exit on the next tick | The guest's exit wins even if the host's input is available first. Only one transfer occurs. |
| Both choose different exits on an unresolved same-tick tie | The host's exit wins once. Both spawn at the host's arrival point. |
| Invalid exit followed by a valid warp | The valid warp moves both players. |
| Duplicate request during loading or delayed request after arrival | No second transfer occurs. A fresh transition works after both players resume. |
| Peer disconnects during loading | The remaining PSP reports the disconnect and leaves co-op. |
