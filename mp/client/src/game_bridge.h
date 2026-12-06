// What the client module reads from and does to the game. game_bridge.cpp is the one file of the module that
// includes the game's headers, and is compiled as the game's units are; the rest of the module sees only this.
#pragma once

#include "mp_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Fills state with the local player's and returns 1, or returns 0 when there is no player ped yet.
int MpGameLocalPlayer(MpPlayerState *state);

// A puppet is the ped that stands for a remote player. Its handle is the game's own for a ped, which stops being
// valid by itself if the game deletes the ped.

// Makes a puppet at state and returns its handle, or -1 if it can't be made yet (its model is still loading, which
// this asks for, or the game has no room for another ped): ask again next frame.
int MpGamePuppetCreate(const MpPlayerState *state);
// Puts the puppet where state says. Returns 0 if the game no longer has it.
int MpGamePuppetMove(int handle, const MpPlayerState *state);
void MpGamePuppetRemove(int handle);

#ifdef __cplusplus
}
#endif
