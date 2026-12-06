// What the client module reads from and does to the game. game_bridge.cpp is the one file of the module that
// includes the game's headers, and is compiled as the game's units are; the rest of the module sees only this.
#pragma once

#include "mp_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Fills state with the local player's and returns 1, or returns 0 when there is no player ped yet.
int MpGameLocalPlayer(MpPlayerState *state);

#ifdef __cplusplus
}
#endif
