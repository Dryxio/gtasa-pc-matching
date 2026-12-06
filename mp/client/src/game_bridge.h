// What the client module reads from and does to the game. game_bridge.cpp is the one file of the module that
// includes the game's headers, and is compiled as the game's units are; the rest of the module sees only this.
#pragma once

#include "mp_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Fills state with the local player's, commands included, and returns 1, or returns 0 when there is no player ped
// yet.
int MpGameLocalPlayer(MpPlayerState *state);

// A remote player is shown as a player of the game, in a player slot of its own (Core/World.h): the game animates
// and moves it from the commands in its state, and it's drawn to the state's position. Its handle is its slot.

// Makes the remote player at state and returns its handle, or -1 if it can't be made (no slot or no room for a
// ped left): ask again later.
int MpGameRemoteCreate(const MpPlayerState *state);
// Gives it this frame's commands and draws it towards state's position. Returns 0 if the game no longer has it.
int MpGameRemoteUpdate(int handle, const MpPlayerState *state);
void MpGameRemoteRemove(int handle);
// How far it is, on the ground, from state's position: what the correction has left to close. Returns 0 if the
// game no longer has it.
int MpGameRemoteGap(int handle, const MpPlayerState *state, float *gap);
// Where the game has it and whether the game draws it, for the module's report. Returns 0 if the game no longer
// has it.
int MpGameRemoteWhere(int handle, float position[3], int *visible);

#ifdef __cplusplus
}
#endif
