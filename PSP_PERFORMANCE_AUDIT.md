| Area | Optimization suggestion | Expected benefit | Status |
| --- | --- | --- | --- |
| Video presentation | Draw gameplay directly into a GPU-readable texture with native PSP GU presentation. [Renderer](src/platform/psp/psp_renderer.c) | Removes the SDL streaming texture upload from gameplay. | PPSSPP smoke test passed. To test on PSP hardware. |
| Software PPU | Benchmark a smaller gameplay viewport with integer scaling. | Fewer pixels for the software PPU to draw. | Reverted. The original 424×240 viewport is active. |
| Co-op audio mutex | Publish an atomic music-state snapshot for the host reply. [Audio publication](src/audio.c#L139) · [Host reply](src/coop_net.c#L106) | The host sends its reply without waiting for the audio mutex. | Implemented. To test on PSP hardware. |
| Legacy SNES CPU comparison | Exclude the optional comparison core from PSP release builds if it is unused. [Emulated RAM](src/zelda_cpu_infra.c#L16) · [Frame dispatch](src/zelda_rtl.c#L749) | Frees the core’s 128 KiB emulated RAM buffer. | Pending |
