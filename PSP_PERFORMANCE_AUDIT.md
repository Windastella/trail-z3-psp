| Area | Optimization suggestion | Expected benefit |
| --- | --- | --- |
| Video presentation | Benchmark a native PSP graphics path that draws into a GPU-readable buffer if texture upload or GPU synchronization is expensive. [Presentation code](src/main.c#L278) | Lower texture upload or presentation overhead. |
| Software PPU | Benchmark a 256×224 viewport against the current 424×240 viewport. Check framing and sprite visibility. [PSP graphics settings](src/main.c#L337) | About 44% fewer output pixels, with a smaller reduction in total frame time. |
| Co-op audio mutex | If mutex contention delays host replies, publish the music-playing state so the host can read it without waiting for audio generation. [Audio callback](src/main.c#L187) · [Host reply](src/coop_net.c#L108) | Shorter co-op stalls when the audio thread holds the mutex. |
| Legacy SNES CPU comparison | Exclude the optional comparison core from PSP release builds if it is unused. [Emulated RAM](src/zelda_cpu_infra.c#L16) · [Frame dispatch](src/zelda_rtl.c#L749) | Frees the core’s 128 KiB emulated RAM buffer. |
