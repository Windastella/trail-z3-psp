# Data-driven PSP gameplay renderer

Replace the PSP gameplay path that rasterizes a complete software frame with a renderer that draws from live tile, palette, sprite, and raster data. The PSP graphics engine (GE) draws ordinary tile scenes directly to the backbuffer. The renderer must cover the full game, including scenes that require exact software compositing for specific regions.

This port prioritizes PSP gameplay frame rate over pixel-accurate SNES emulation. The GE may draw tile layers, sprites, and compatible effects natively even where the result differs slightly from the software reference; intentional differences are recorded in this document.

The visible output remains a **424×240 viewport centered at 1:1 integer scale on the 480×272 display**. Preserve existing widescreen culling and visual fixes, sprite limits, the launcher, input sampling, save and replay formats, and multiplayer simulation and packet behavior. Desktop builds continue to use their existing renderer.

## Frame data and ownership

1. Start the frame after the engine's existing tile, character, palette, and sprite updates. Use the live PPU VRAM, CGRAM, OAM, and register state. The game already populates this data for scrolling, room changes, animated tiles, and custom player graphics. [Tilemap uploads](src/nmi.c#L245) · [PPU state](snes/ppu.h#L122)
2. Extract the existing frame traversal from [ZeldaDrawPpuFrame](src/zelda_rtl.c#L178) so both renderers share its timing. Preserve the order of the line-128 IRQ writes, the state used to draw each line, and the HDMA updates that follow that line. Preserve the terminal PPU, DMA, and IRQ state observable by the next simulation tick. Process those side effects exactly once per presented frame.
3. Record effective drawing state as runs of adjacent rows with matching state. Include layer enables, tilemap and character bases, scroll and wrapping, sprite configuration, Mode 7 parameters, windows, mosaic, brightness, forced blank, and color-math controls. Include the active side and bottom extents. Represent per-line Mode 7 transforms directly when they vary every line. If a raster event changes tile, palette, or sprite data, retain the relevant version for the affected rows.
4. Treat the frame data as read-only during drawing. Keep transient render state and caches outside the game and save-state structures. Route debug overlays and the co-op markers through a final drawing pass using the same viewport coordinates.

## Native drawing

| Coverage | Implementation requirements |
| --- | --- |
| Mode 1 backgrounds | Enumerate visible tilemap cells using the current layer bases, scroll and wrap rules. Decode 2-bit and 4-bit tiles into a persistent atlas. Draw visible tiles or clipped tile pieces as textured rectangles. Preserve both axes of tile flip, transparent index zero, palette selection, BG priority bits, and the BG3 priority override. |
| Actors, effects, and co-op sprites | Consume the engine's final sprite data, including its second-player representation. Reuse or extract the reference sprite selection rules so line limits and overflow behavior match. Preserve size, wrapping, sprite order, tile flips, and occlusion by scenery. Batch only draws that can be reordered without changing the winning pixel. [Sprite evaluation](snes/ppu.c#L1566) |
| HUD, inventory, dialogue, file select, and credits | Draw the live tile and sprite layers with the same priority and clipping rules. Apply split scrolling and layer changes to their active bands, including the line-128 file-select split. |
| Mode 7 and world map | Use textured strips or equivalent GE geometry with coordinates derived from each line's transform. Match the reference's fixed-point coordinate rounding, wrap and outside-fill modes, transparency, and sprite ordering. Use exact software spans for mappings that the GE cannot sample equivalently. |
| Windows, mosaic, forced blank, and raster effects | Convert layer and color windows to clipped spans and group adjacent rows with identical state. Preserve window combination rules, mosaic origin and sample phase, blacked-out regions, and per-line enable or scroll changes. |
| Darkness, rain, flashes, fades, and transitions | Preserve main/subscreen priority resolution, per-layer math eligibility, fixed-color or subscreen operands, saturation, half-add and half-subtract, brightness, and color-window behavior in the reference's order. Use GE passes only where their RGB555 result matches. Composite incompatible spans in software and upload their results as a bounded region or strip. [Reference composition](snes/ppu.c#L1127) |

**Approved approximation — additive subscreen overlays (rain, forest canopy, mist).**
Approved because the exact per-pixel color math puts the whole overworld through
the software compositor every frame. Spans whose color math is a BG1-only
additive subscreen over the main screen (`CGADSUB` add mode, BG1 subscreen,
BG2+OBJ math-enabled, BG1/BG3/BG4 out of the math) now draw natively: the main
screen is drawn as usual and BG1 is composited with the GE's additive blend
(`GU_ADD`, 5551 saturation; the half-color variant uses 0.5 blend factors), drawn
before BG3's high-priority tiles so the HUD stays out of the blend as on the
SNES. Differences from the reference: brightness is applied per layer instead of
after the sum, and the fixed color comes from the main layers' CLUT bake. Every
other color-math shape keeps the exact software compositor.

**Approved approximation — dark-room lamp-cone subtraction (Hyrule Castle sewers, Palace of Darkness, Castle tower).**
Approved because the exact per-pixel color math puts the whole dark room through
the software compositor every frame (the light cone follows the player, so every
scanline is affected). Spans whose color math is a BG1-only subtractive subscreen
over the main screen (`CGADSUB` subtract mode, no half color, BG1 subscreen,
BG2+OBJ+backdrop math-enabled, BG3/BG4 out of the math, main = BG2 (+BG3 HUD) and
OBJ) now draw natively: the main layers are drawn with brightness only (no
fixed-color bake), then BG1 is subtracted with the GE's reverse-subtract blend
(`GU_REVERSE_SUBTRACT`, 5551 saturation at zero) with the cone CLUT mapping
transparent tile pixels to the fixed color and opaque pixels to their palette
color, drawn before BG3's high-priority tiles so the HUD stays out of the
subtract as on the SNES. Rows carrying a first-half sprite palette (0-3, never
color-mathed on the SNES) stay on the exact software compositor. Differences from
the reference: brightness is applied to the main layers before the subtraction
instead of after it (identical at full brightness, which the dark rooms use), and
BG3's low-priority tiles (transparent in these rooms) are subject to the
subtract pass. Every other color-math shape keeps the exact software compositor.

## Cache, memory, and submission

- Cache tile graphics by live character address, bit depth, and source version. If atlas entries contain expanded colors, also key them by the relevant palette version and any baked brightness state. Compare the source words and palette entries on first use each frame so direct writes and loads cannot leave the cache stale. Add write-range tracking only if profiling shows that validation is expensive and every relevant writer is covered.
- Keep atlas storage, command buffers, and software scratch allocations bounded and reusable. Document the allocation sizes and verify the backbuffers, textures, and scratch surfaces fit the PSP VRAM and RAM budgets. Keep ownership explicit across frames. Flush modified cached CPU data before GE reads and wait or use separate storage before overwriting data still in use.
- Batch by compatible draw state and atlas page within the required composition order. On atlas or command-list pressure, submit in bounded chunks with the same ordering. A cold cache, complex frame, or room change must still draw correctly.
- Ordinary tile frames must draw directly to the backbuffer. Complex frames use the same renderer with region-specific software work. The existing full-frame renderer is a development and regression reference. A normal shipped scene must not depend on an alternate scene-specific renderer.

## Implementation order

1. **Frame traversal and reference checks.** Share raster traversal and add a development renderer selector. Compare output and end-of-frame state from the same starting state without applying engine side effects twice. Keep the existing renderer as the default.
2. **Native tile and sprite composition.** Implement the atlas and GE draw path, including priorities, scrolling, sprite limits, and HUD. Exercise outdoor and indoor scenes, menus, and both co-op players from the start.
3. **Raster coverage.** Implement windows, mosaic, Mode 7, and color math. Add exact software spans where needed. Confirm that no scene requires the development full-frame fallback for correctness.
4. **Hardware qualification.** Verify reference parity and performance across the full scene matrix before making the new path the PSP default.

## Acceptance

- Compare rendered pixels against the existing 16-bit PSP renderer using identical input and frame state. Compare game-visible PPU, DMA, and IRQ state after presentation and verify save, replay, and co-op synchronization. Any intentional visual difference requires explicit approval and must be recorded in this document.
- Run the bundled reference replays and verify the scene matrix includes the opening storm and dry overworld, light and dark dungeons, room transitions, Mode 7 scenes, menus and dialogue, bosses, credits, and co-op overlap or occlusion. Use targeted captures for effects that the replays do not exercise.
- Build the EBOOT, smoke-test in PPSSPP, and measure on physical PSP hardware using the [performance protocol](SPEC.md#reproduce-and-measure). Compare runs with the same clock, viewport, audio, saves, and inputs. Report update and presentation rates, median and 95th-percentile frame intervals, and worst one-second windows. Keep gameplay presentation timing as a single measurement.
- Demonstrate improved sustained outdoor frame time and fewer outdoor stalls compared with the existing renderer, including co-op. Check expensive indoor and special-effect scenes for regressions. The existing 60 FPS gameplay target remains the target, with emulator and hardware results reported separately.
