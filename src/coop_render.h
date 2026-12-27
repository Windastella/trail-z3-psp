#pragma once
#include "coop_state.h"

// Guest-side local map renderer for the thin-guest co-op model
// (COOP_HOST_AUTHORITY.md). Invalidate the cached room after loading a new
// session snapshot.
void CoopRender_ResetRoom(void);

void CoopRender_ApplyPos(const CoopPos *p);

// True once the guest has loaded a room locally (tests/diagnostics).
bool CoopRender_RoomLoaded(void);
