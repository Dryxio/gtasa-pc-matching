// What the client module reads from and does to the game. game_bridge.cpp is the one file of the module that
// includes the game's headers, and is compiled as the game's units are; the rest of the module sees only this.
#pragma once

#include "mp_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Fills state with the local player's, commands included, and returns 1, or returns 0 when there is no player ped
// yet. With the player sat in a vehicle or getting into one, state says so (flags, seat, the driving commands)
// but for the vehicle's id, which the game doesn't know: *vehicle is the game's handle for it, and -1 otherwise.
int MpGameLocalPlayer(MpPlayerState *state, int *vehicle);
// The seat the local player took or is getting to isn't its: out of the vehicle at once.
void MpGameLocalLeaveVehicle(void);

// A vehicle is known by the game's handle for it, which stops naming it once the game has deleted it: each of
// these returns 0 then.
// Where it is and what it is.
int MpGameVehicleRead(int vehicle, MpVehicleState *state, uint16_t *model);
// Makes a vehicle another game simulates and returns its handle, or -1 if it can't be made (a model that isn't a
// vehicle's, no room left): ask again later.
int MpGameVehicleCreate(uint16_t model, const MpVehicleState *state);
// Closes a share of the gap to state: for a vehicle another game simulates, every frame. strength scales that
// share, from 0 (its damage and details only: where it is is left to this game's physics) to 1.
int MpGameVehicleUpdate(int vehicle, const MpVehicleState *state, float strength);
// What a vehicle another game simulates ran into in this game's last step: how much the blow changed its speed, in
// metres a second (0 for none), and the vehicle it was, or -1 for anything else.
float MpGameVehicleImpact(int vehicle, int *other);
// A crash, measured: MpGameVehicleMark notes how a vehicle moves and turns now, and MpGameVehicleChange says how
// much that has changed since (push in metres a second, spin in radians a second), 0 when it wasn't noted. Noted
// at the end of a frame and asked at the start of the next, it is what the game's step did to it.
void MpGameVehicleMark(int vehicle);
int MpGameVehicleChange(int vehicle, float *push, float *spin);
// Adds to how a vehicle moves and turns (the same units), and moves it by shift (metres): a crash another game
// decided for it.
void MpGameVehicleKick(int vehicle, const float *push, const float *spin, const float *shift);
// Puts a vehicle at state's place and orientation, moving and turning as it says; nothing else of state is read.
void MpGameVehicleSet(int vehicle, const MpVehicleState *state);
// The vehicle that tows this one, or -1.
int MpGameVehicleTowedBy(int vehicle);
// A vehicle's moving parts, for the bench's traces: its engine's speed (a rotor's, a propeller's), how far its
// landing gear is up (0 to 1), its moving part (an arm, a bed, a jet's nozzles, as the game counts it), its turret's
// turn and lift in radians, whether its nitro burns, and the vehicle it tows (-1 for none).
#define MP_VEHICLE_PARTS 7
void MpGameVehicleParts(int vehicle, float *parts);
// A vehicle another game simulates goes through that vehicle of this game's without touching it, or (-1) touches
// everything again.
void MpGameVehiclePass(int vehicle, int through);
// Whether this game simulates it (1) or another does (0): nothing here damages another game's vehicle.
void MpGameVehicleSetOwned(int vehicle, int owned);
// Its doors as the server has them for this player: locked, nobody gets in (the game's own lock)
void MpGameVehicleLock(int vehicle, int locked);
// The order the game steps the world's vehicles in: as given, which is by the server's ids in every game, so that
// two that crash are stepped in the same order everywhere.
void MpGameVehicleOrder(const int *vehicles, int count);
// How far it is, on the ground, from state's position.
int MpGameVehicleGap(int vehicle, const MpVehicleState *state, float *gap);
// Takes it out of the game, whoever is in it put out first.
void MpGameVehicleRemove(int vehicle);

// A remote player is shown as a player of the game, in a player slot of its own (Core/World.h): the game animates
// and moves it from the commands in its state, and it's drawn to the state's position. Its handle is its slot.
// Makes the remote player at state and returns its handle, or -1 if it can't be made (no slot or no room for a
// ped left): ask again later.
int MpGameRemoteCreate(const MpPlayerState *state);
// Gives it this frame's commands and draws it towards state's position. vehicle is this game's handle for the
// vehicle state says it's in or getting into, or -1 when it's in none or this game doesn't have that vehicle: the
// player is sat in it, gets into it or out of it as the game plays those. Returns 0 if the game no longer has
// the player.
int MpGameRemoteUpdate(int handle, const MpPlayerState *state, int vehicle);
void MpGameRemoteRemove(int handle);
// The name shown over a remote player, and the id its colour comes from.
void MpGameRemoteName(int handle, unsigned id, const char *name);
// The world's clock (the game's hour and minute) and weather, as the server says.
void MpGameSetWorld(uint8_t hour, uint8_t minute, uint8_t weather);
// What the local player and a remote one look like: a ped's model, as the game numbers them.
void MpGameLocalSkin(uint16_t model);
void MpGameRemoteSkin(int handle, uint16_t model);
// Draws the interface (ui.h) over the frame: called by the game where it draws its own (Core/main.cpp).
// What the gamemode's display scripts ask of the game, done now: its own counters hidden or shown, its sounds, its
// big text; and what they read of the vehicle the player drives.
void MpGameScriptEffects(void);
void MpGameDrawUi(void);
// How far it is, on the ground, from state's position: what the correction has left to close. Returns 0 if the
// game no longer has it, or while it's in a vehicle or getting in or out of one.
int MpGameRemoteGap(int handle, const MpPlayerState *state, float *gap);
// Where the game has it now, whatever it's doing. Returns 0 if the game no longer has it.
int MpGameRemotePlace(int handle, float *position);
// what the local player's body and a remote player's are at, for the trace: foot, jump, air, climb, swim, down
const char *MpGameLocalBody(void);
const char *MpGameRemoteBody(int slot);

// ---- weapons, health and death ----

// A remote player holds the weapon in its state, raises its gun at the state's aim and fires while its own game
// does (MpGameRemoteUpdate); with the state's health at 0 it dies where it is, and MpGameRemoteUpdate returns 0
// when it's alive again, the player taken out of the game: it's made anew.

// Whether there is a server: with one, what a bullet does to a player is the server's to decide, and so is where
// and when the local player comes back from its death.
// The player's own folder, or NULL.
const char *MpGameUserFolder(void);
void MpGameSetOnline(int connected);
// Whether the game is in a server's world (the pause menu then doesn't pause: Frontend.cpp)
int MpGameOnline(void);
// The next hit of the local player's on a remote player in this game (a bullet, a blow, a blast): its handle and
// the weapon, and 1; or 0 when there is none left.
// and the piece of it the game says was hit (9 is the head).
int MpGameTakeHit(int *handle, uint8_t *weapon, uint8_t *part);
// The next hit of the local player's on a vehicle another game simulates (a bullet, a blast): the vehicle's handle,
// the weapon, the part (0 the body, 1 to 4 a tyre), where the bullet hit or the blast went off, and 1; or 0.
int MpGameTakeVehicleHit(int *handle, uint8_t *weapon, uint8_t *part, float *place);
// The next remote player whose fire, gas or spray hurt the local player in this game: its handle, the weapon the
// game names it by, and 1; or 0.
int MpGameTakeHurt(int *handle, uint8_t *weapon);
// The local player says this line in the chat (UTF-8).
void MpGameSay(const char *text);
// The next line the local player said, and 1; or 0 when there is none left.
int MpGameTakeSaid(char *text, int size);
// The server gives the local player a vehicle of that model there, facing heading, sat at its wheel, in place of
// the one it was last given so; model 0 takes that one away.
void MpGameLocalMount(uint16_t model, const float *position, float heading, const uint8_t *colours);
// The vehicle the local player was last given so, or -1.
int MpGameMountHandle(void);
// The local player, and the vehicle it drives, is held where it is (1) or let go (0); MpGameHoldFrame keeps it
// there, once a frame.
void MpGameLocalHold(int on);
void MpGameHoldFrame(void);
// A ghost, by the server's number for it: a vehicle of that model that nothing touches and nobody gets into, put
// at that place with that rotation (a unit quaternion) each frame; it fades when the local player is close.
void MpGameGhost(int id, uint16_t model, const float *position, const float *rotation);
void MpGameGhostRemove(int id);
// What the local player can't do for now (MP_CONTROL_*'s bits): the pad's key for it is emptied.
void MpGameControls(int off);
// What a player goes through (MP_COLLISIONS_*'s bits): the local one (slot 0) or a remote one (its handle). Two
// players' bodies, or vehicles, go through each other when either has the bit.
void MpGameCollisions(int slot, int off);
// Somebody of the gamemode's, by its number: a ped of that model standing there, facing heading, that doesn't move
// and isn't hurt (flags: MP_ACTOR_*'s bits). Model 0 takes it away; -1 as the number, all of them.
// MpGameActorsFrame makes those whose model has come, once a frame.
void MpGameActor(int id, uint16_t model, const float *position, float heading, int flags);
void MpGameActorsFrame(void);
// How vehicles drive, as the gamemode says: `count` fields (ids[i] a field of handling.cfg by mp/core's numbers, with
// MP_HANDLING_SCALE added when values[i] multiplies what the vehicle has; values[i] the value's 32 bits) for every
// vehicle of `model`, or with model 0 for the one the local player drives, on top of its model's. No fields gives
// the game's own back; model -1 forgets them all. MpGameHandlingFrame gives each vehicle its own, once a frame.
void MpGameHandling(int model, const uint8_t *ids, const uint32_t *values, int count);
void MpGameHandlingFrame(void);
// Where the local player looks from (MP_CAMERA_*): its own camera back, a fixed place looking at a point, a fixed
// place watching a player (`slot`: 0 the local one, a remote's handle, -1 nobody in sight: `lookAt` then), behind a
// player, or a shake of `fov`'s strength. `fov` 0 leaves the game's; `ms` is how long the move from where the
// camera is takes, 0 a cut. MpGameCameraTarget says who that player is in this game as it changes;
// MpGameCameraFrame keeps it up once a frame.
void MpGameCamera(int mode, const float *position, const float *lookAt, int slot, float fov, int ms);
void MpGameCameraTarget(int slot);
void MpGameCameraFrame(void);
// The screen going to a colour (out) or coming back from it, over `ms`.
void MpGameCameraFade(int out, int ms, int red, int green, int blue);
// (CPhysical's collision loops ask game_bridge.cpp's MpGameNoCollision about the two that touch.)
// Whether the game makes its own people on foot, and its own traffic and parked cars. The ones it has go when it
// no longer makes them; the players and the server's vehicles (keep: their handles, count of them) stay.
// MpGamePopulationFrame keeps it so, once a frame.
void MpGamePopulation(int peds, int vehicles, const int *keep, int count);
void MpGamePopulationFrame(void);
// A mark of the world's, by the server's number for it: kind is MP_MARK_* (NONE takes it away), toward where its
// arrow points, size how wide it is. On the map too.
void MpGameMark(int id, int kind, const float *position, const float *toward, float size);
// Makes a vehicle in front of the local player and sits it at its wheel: a model's number, or one of a few names.
// 0 when that's no vehicle or there's no player on foot to give it to.
int MpGameMakeVehicle(const char *what);
// The server says a player's weapon hit a vehicle this game simulates: it's damaged here as the game does it (the
// body, the petrol cap, a tyre), by that player if it's shown (shooter is its handle, or -1).
void MpGameVehicleHit(int handle, int shooter, uint8_t weapon, uint8_t part, uint16_t damage, const float *place);
// The next thing the local player threw or launched in this game: the weapon, where it started and how it moves
// (a second's), and 1; or 0 when there is none left. With the detonator as weapon, it set its charges off.
int MpGameTakeProjectile(uint8_t *weapon, float *position, float *velocity);
// A remote player threw or launched this in its own game: it's made here, there and moving so. With the detonator
// as weapon, the charges it laid here go off.
void MpGameRemoteProjectile(int handle, uint8_t weapon, const float *position, const float *velocity);
// The next place where something the local player threw went off in this game: the weapon, the place, and 1; or 0
// when there is none left.
int MpGameTakeBlast(uint8_t *weapon, float *position);
// What a remote player threw went off there in its own game: the one made here goes off at that place.
void MpGameRemoteBlast(int handle, uint8_t weapon, const float *position);
// The server put the local player in the world: there (or, when placed is 0, where it is), with this health and
// armour and these weapons and no others. If the player is dead it comes back there once the game has played its
// death.
void MpGameLocalSpawn(int placed, const float *position, float heading, uint8_t health, uint8_t armour,
                      const uint8_t *weapons, const uint16_t *ammunition, int count);
// The local player's health and armour are these now, as the server has them, by this weapon: at 0 it dies.
// The local player sets out for the nearest free passenger seat near it. 1 if there is one.
int MpGameEnterAsPassenger(void);

// What a player is at because the server said so (an action, an animation by name): slot 0 is the local player, the
// others a remote player's handle. Played when its serial changes; a player that has just come into view is given
// only what lasts.
void MpGamePose(int slot, const MpPose *pose);
// 1 once when the local player ended what it was at by itself (the key that gets out of a vehicle; the jetpack
// taken off).
int MpGameTakePoseEnded(void);
// The vehicle the local player stands on (its handle) and where on it, in the vehicle's axes; -1 when on none.
int MpGameLocalSurf(float *offset);
// The vehicle a remote player stands on, as this game has it (-1: none), said before its update.
void MpGameRemoteSurf(int slot, int vehicleHandle);
// 1 and the remote player (its handle) the local player takes a knife to from behind, once.
int MpGameTakeStealth(int *handle);
// The knife from behind, played on both: slot 0 is the local player.
void MpGameStealth(int killerSlot, int victimSlot);
// The other players' places on the radar and the map: all of them, each frame.
typedef struct MpBlip {
    unsigned id;
    float position[3];
} MpBlip;
void MpGameBlips(const MpBlip *blips, int count);
void MpGameLocalHealth(uint8_t health, uint8_t armour, int weapon, int bySlot, int part);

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
//   towall <x> <y> <z> <heading> <metres>    puts it that far before the first wall met from there going that way,
//                                            facing it
//   shot <name>                              the next frame drawn, to <run's folder>/<player>-<name>.ppm (nothing
//                                            with no window)
//   hydraulics                               fits the vehicle the player is in with hydraulics
//   nitro <boosts>                           fits it with that many nitro boosts (the pad's circle burns one)
//   trailer <model>                          makes that vehicle behind the one the player drives, hooked to it
//   unhitch                                  lets go of what the player's vehicle tows
//   car <model>                              makes the vehicle in front of the player and sits the player in it
//   passenger                                sits the player in the nearest vehicle's first free passenger seat
//   look <x> <y> <z>                         while aiming, turns the camera until the crosshair is on that place
//   look player                              the same, on the nearest other player, wherever it goes
//   look away                                leaves the camera alone again
//   weapon <number>                          one of the player's weapons in its hands (0 for none)
//   hurt <health>                            takes that much of the player's health, as a fall does
//   smash                                    damages the car the player is in or was last in: bonnet, a door off, bumpers,
//                                            windscreen, a headlight, a tyre, and its health to 600
//   carhealth <health>                       that vehicle's health (under 250 it burns, then blows up)
//   mend                                     that vehicle as new
//   blowup                                   blows that vehicle up
//   key <name>                               (client.cpp) a key pressed and let go, for the display scripts
//   click <x> <y>                            (client.cpp) a left click there, in the game's pixels
//   quit                                     ends the game as its window's close button does
int MpGameTestCommand(const char *line);

#ifdef __cplusplus
}
#endif
