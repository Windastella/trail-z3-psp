#pragma once
#include "session.h"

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
void Coop_BeginPlayers(void);
void Coop_MoveGuest(void);
bool Coop_IsSimulatingGuest(void);
uint16 *Coop_PrepareOverworldView(uint16 saved[4096], uint32 render_flags);
void Coop_EndPlayers(void);
bool Coop_EnterGuest(void);
void Coop_LeaveGuest(void);
void Coop_LocalHud(uint16 *dst);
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
