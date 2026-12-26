#pragma once
#include "session.h"
#include "coop_state.h"

extern SessionRole coop_role;
extern bool coop_music_playing;
extern bool coop_guest_active;
extern uint16 coop_guest_input;
// Audio commands the host NMI consumed this frame, mirrored to the guest.
extern uint8 coop_audio_music, coop_audio_ambient, coop_audio_sfx1, coop_audio_sfx2;

typedef struct CoopParty {
  uint16 x, y, guest_x, guest_y, room;
  uint8 module, submodule, floor, host_item, guest_item, health;
} CoopParty;
CoopParty Coop_Party(void);

// The launcher owns the peer connection. A game uses it until shutdown.
bool Coop_Start(SessionRole role);
bool Coop_Frame(uint16 *input);
void Coop_Stop(void);
void Coop_LatchInput(void);
void Coop_ResetPlayers(void);
void Coop_DisconnectGuest(void);
bool Coop_CanJoin(void);
void Coop_BeginPlayers(void);
void Coop_MoveGuest(void);
bool Coop_IsSimulatingGuest(void);
void Coop_EndPlayers(void);
bool Coop_EnterGuest(void);
void Coop_LeaveGuest(void);
void Coop_LocalHud(uint16 *dst);

// Host-authoritative co-op (COOP_HOST_AUTHORITY.md): the guest never
// simulates the world. It streams input upstream and renders the render state
// the host sends every frame.
bool Coop_IsRenderOnlyGuest(void);
// Host: capture the render state of the frame that is about to be drawn.
void Coop_CaptureWorldState(CoopWorldState *out);
// Guest: push a streamed frame into ppu/dma, g_ram and the local overlays.
void Coop_ApplyWorldState(const CoopWorldState *ws);
// Host: encode + send the captured frame (called after the NMI of each frame).
void Coop_HostSendState(void);
// Diagnostics (tests / bug reports).
uint32 Coop_StateTick(void);
int Coop_StateMismatches(void);
// Guest: true when the applied render state hashes to the host's and no
// resync is pending.
bool Coop_StateSynced(void);
typedef struct CoopMarker {
  int x, y;
  uint32 color;
} CoopMarker;

// Returns the on-screen co-op marker positions/colors for the current frame.
int Coop_GetMarkers(CoopMarker out[2], int width, int height);
void Coop_DrawMarkers(uint8 *pixels, int pitch, int width, int height);

#ifdef PSP
uint32 Adhoc_GameId(void);
void Adhoc_ConfirmGameStarted(void);
void Adhoc_SendGame(const void *data, int size);
int Adhoc_ReceiveGame(void *data, int capacity);
int Adhoc_ReceiveGameTimeout(void *data, int capacity, int timeout_us);
#endif
