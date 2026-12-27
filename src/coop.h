#pragma once
#include "session.h"
#include "coop_state.h"

extern SessionRole coop_role;
extern bool coop_music_playing;
extern bool coop_guest_active;
extern uint16 coop_guest_input;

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
bool Coop_IsGameplayDialogue(uint8 module, uint8 submodule);
bool Coop_IsPausedMenu(uint8 module, uint8 submodule);
bool Coop_HostMenuPaused(void);
void Coop_BeginPlayers(void);
void Coop_MoveGuest(void);
bool Coop_IsSimulatingGuest(void);
// True while the guest player is simulated: the guest cannot start room, layer
// or module transitions (doors, stairs, ledges, pit falls, screen edges,
// entrances). Only the host's player moves the party to another room.
bool Coop_GuestTransitionsBlocked(void);
// Diagnostics: transitions the guest tried to start (host side).
extern uint32 coop_guest_transition_rejects;
void Coop_EndPlayers(void);
bool Coop_EnterGuest(void);
void Coop_LeaveGuest(void);
bool Coop_EnterGuestCarry(void);
bool Coop_GuestOwnsSprite(int k);
bool Coop_GuestLiftingAncilla(int k);
void Coop_RejectGuestAncillaLift(void);
void Coop_ClaimCarriedSprite(int k);
void Coop_ClearGuestSpriteTarget(void);
void Coop_LocalHud(uint16 *dst);

// Host-authoritative co-op (COOP_HOST_AUTHORITY.md): the guest is a thin
// client. It sends input upstream, rebuilds the map locally, and draws the
// players and scene sprites supplied by the host.
bool Coop_IsRenderOnlyGuest(void);
// Host: capture the per-frame position/config packet of the frame that is
// about to be drawn (camera, background PPU config, the two player poses,
// audio, and the room context when the room changed).
void Coop_CapturePos(CoopPos *out);
// Host: fill the room context (sent when the room changes).
void Coop_FillRoomCtx(CoopRoomCtx *c);
// Host: encode + send the captured packet (called after the NMI of each frame).
void Coop_HostSendState(void);
// Diagnostics (tests / bug reports).
uint32 Coop_StateTick(void);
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
