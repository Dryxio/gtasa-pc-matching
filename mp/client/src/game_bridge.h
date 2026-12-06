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

// ---- test scripts ($GTASA_MP_SCRIPT, client.cpp) ----

// Whether the local player is being played: it exists, no cutscene runs, its controls aren't taken away and the
// screen isn't fading.
int MpGameInPlay(void);
int MpGameCutsceneRunning(void);
// Presses the cutscene's skip button for a frame.
void MpGameSkipCutscene(void);
// Does one line of a script and returns 1, or returns 0 if it isn't a command or can't be done now:
//   pad <CControllerState's field> <value>   holds the local pad's field at the value, over the keyboard's
//   pad release                              lets every field go
//   warp <x> <y> <z> <heading>               puts the player, or the vehicle it's in, there, the camera behind it
//   shot <name>                              the next frame drawn, to <run's folder>/<player>-<name>.ppm (nothing
//                                            with no window)
//   car <model>                              makes the vehicle in front of the player and sits the player in it
//   quit                                     ends the game as its window's close button does
int MpGameTestCommand(const char *line);

#ifdef __cplusplus
}
#endif
