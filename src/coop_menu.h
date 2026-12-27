#pragma once
#include "coop_state.h"

void CoopMenu_Reset(void);
uint16 CoopMenu_FilterInput(uint16 input);
bool CoopMenu_IsOpen(void);
void CoopMenu_Draw(uint8 *pixels, int pitch, int width, int height);
void CoopMenu_ReceiveScene(const CoopPos *pos);
uint8 CoopMenu_GetRequest(uint8 slots[4]);
void CoopMenu_ReceiveRequest(uint8 revision, const uint8 slots[4]);
void CoopMenu_ApplyGuestLoadout(void);
void CoopMenu_Capture(CoopPos *pos, const uint8 slots[4]);
