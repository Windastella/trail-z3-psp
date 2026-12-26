#pragma once
#include "coop_state.h"

// Guest-side local map renderer for the thin-guest co-op model
// (COOP_HOST_AUTHORITY.md). The guest owns the background: it rebuilds the
// streamed room from its own copy of the game data and draws only the two
// player sprites the host positions. No VRAM/CGRAM/OAM/map state is streamed.
void CoopRender_ApplyPos(const CoopPos *p);

// True once the guest has loaded a room locally (tests/diagnostics).
bool CoopRender_RoomLoaded(void);
