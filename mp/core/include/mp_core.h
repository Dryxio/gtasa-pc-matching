// The network core's C interface (mp/core/src/ffi.rs defines the same). The core is Rust, shared with the server;
// the game's client module calls it through this. No function blocks, and each takes a null client without harm.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MpCoreClient MpCoreClient;

enum MpStatus {
    MP_STATUS_CONNECTING = 0,
    MP_STATUS_CONNECTED = 1,
    MP_STATUS_TIMED_OUT = 2,
    MP_STATUS_REJECTED = 3,
    MP_STATUS_PROTOCOL_ERROR = 4,
};

// proto.rs's drive_keys
enum {
    MP_DRIVE_TURN_LEFT = 1 << 0,   // turns an aircraft about its mast or its fin
    MP_DRIVE_TURN_RIGHT = 1 << 1,
    MP_DRIVE_SPECIAL = 1 << 2,     // the key under the second stick: hydraulics, an aeroplane's landing gear
};

// proto.rs's state_flags
enum {
    MP_STATE_SPRINT = 1 << 0,
    MP_STATE_DUCK = 1 << 1,
    MP_STATE_JUMP = 1 << 2,
    MP_STATE_VEHICLE = 1 << 3,    // sat in a vehicle: vehicle_id and seat say where
    MP_STATE_HANDBRAKE = 1 << 4,
    MP_STATE_ENTERING = 1 << 5,   // on foot, getting into vehicle_id by seat's door
    MP_STATE_LEAVING = 1 << 6,    // with MP_STATE_VEHICLE: still in its seat, getting out of it
    MP_STATE_AIMING = 1 << 7,     // its gun is up: aim is the place it points at
    MP_STATE_FIRING = 1 << 8,     // with MP_STATE_AIMING: it's firing; with MP_STATE_VEHICLE: firing from its seat
    MP_STATE_RELOADING = 1 << 9,  // it's reloading its gun
    MP_STATE_FIGHTING = 1 << 10,  // fists or a blade are up: fight and strike say what they do
    MP_STATE_LOOK_LEFT = 1 << 11,   // with MP_STATE_VEHICLE: it looks out of its left side, where it fires from there
    MP_STATE_LOOK_RIGHT = 1 << 12,  // with MP_STATE_VEHICLE: out of its right side
    MP_STATE_BODY = 1 << 13,      // its body is at something walking doesn't cover: body and pitch say what
    MP_STATE_SURF = 1 << 15,      // on foot, standing on a vehicle: surf_vehicle, surf_offset
    MP_STATE_REACTION = 1 << 14,  // it reacted to a hit not long ago: reaction, reaction_group, reaction_count
};
#define MP_MOVE_AMOUNT_FULL 128

// proto.rs's PlayerState. Units are the game's; velocity is a second's. position, velocity and heading are where
// the player is; move_heading (the heading steered towards, in the world), move_amount (the stick, 0 to
// MP_MOVE_AMOUNT_FULL) and flags are its commands.
typedef struct MpPlayerState {
    float position[3];
    float velocity[3];
    float heading;
    float move_heading;
    uint16_t flags;
    uint16_t move_amount;
    // the vehicle the player is in (MP_STATE_VEHICLE: position and velocity are then the vehicle's) or getting
    // into (MP_STATE_ENTERING)
    uint32_t vehicle_id;  // the server's id
    uint8_t seat;         // 0 for the driver's
    int8_t steer;         // the driver's commands: -128 (left) to 127
    uint8_t gas;          // 0 to 255
    uint8_t brake;
    int8_t lean;          // -128 (forward) to 127 (back): a bike's rider's, an aircraft's nose down and up
    int8_t stick[2];      // the second stick, right and down positive: hydraulics, a turret, an arm, a jet's nozzles
    uint8_t keys;         // MP_DRIVE_*
    uint8_t weapon;       // the weapon in its hands, as the game numbers them (0 for none)
    // sent: the health the player's own game has left it. Received: its health as the server has it. 0 to
    // MP_FULL_HEALTH, 0 is dead.
    uint8_t health;
    uint8_t armour;       // as health: 0 to MP_FULL_ARMOUR
    uint8_t fight;        // with MP_STATE_FIGHTING: the fight's command, as the game numbers them
    uint8_t strike;       // with MP_STATE_FIGHTING: counts its strikes, so that each is played once
    float aim[3];         // with MP_STATE_AIMING: the place in the world its gun points at
    uint8_t body;         // with MP_STATE_BODY: one of MP_BODY_*
    int8_t pitch;         // with MP_STATE_BODY: under water, how far it leans down (-127) or up (127)
    uint16_t reaction;    // with MP_STATE_REACTION: the game's animation, MP_REACTION_FALLS set when it went down
    uint8_t reaction_group;  // the game's group of animations it is of
    uint8_t reaction_count;  // counts its reactions, so that each is played once
    uint32_t surf_vehicle;   // with MP_STATE_SURF: the vehicle it stands on
    float surf_offset[3];    // where on it, from the vehicle's middle, in the vehicle's own axes
} MpPlayerState;

// What a player is at because the server said so: one of MP_ACTION_*, and an animation of the game's by its file's
// and its own names (none: no animation) with MP_POSE_* flags. serial counts the times it was said.
typedef struct MpPose {
    uint8_t action;
    uint8_t flags;
    uint16_t serial;
    char library[24];
    char name[32];
} MpPose;
enum {
    MP_ACTION_NONE = 0, MP_ACTION_JETPACK = 1, MP_ACTION_HANDS_UP = 2, MP_ACTION_CUFFED = 3, MP_ACTION_PHONE = 4,
    MP_ACTION_SIT = 5, MP_ACTION_SMOKE = 6, MP_ACTION_DRINK_BEER = 7, MP_ACTION_DRINK_WINE = 8,
    MP_ACTION_DRINK_SPRUNK = 9, MP_ACTION_DANCE_1 = 10, MP_ACTION_DANCE_2 = 11, MP_ACTION_DANCE_3 = 12,
    MP_ACTION_DANCE_4 = 13, MP_ACTION_CARRY = 14, MP_ACTION_PISS = 15,
};
enum { MP_POSE_LOOP = 1 << 0, MP_POSE_FREEZE = 1 << 1, MP_POSE_MOVES = 1 << 2, MP_POSE_UPPER_BODY = 1 << 3 };
enum {
    MP_BODY_CLIMB = 1,
    MP_BODY_SWIM_IDLE = 2,
    MP_BODY_SWIM_BREAST = 3,
    MP_BODY_SWIM_CRAWL = 4,
    MP_BODY_SWIM_DIVE = 5,
    MP_BODY_SWIM_UNDERWATER = 6,
    MP_BODY_SWIM_JUMP = 7,
    MP_BODY_DOWN = 8,  // knocked over: on the ground or getting up from it
    MP_BODY_JETPACK = 9,  // flying a jetpack
    MP_BODY_PARACHUTE = 10,  // falling with a parachute on or under its canopy: move_amount is which animation
};
#define MP_REACTION_FALLS (1 << 15)
#define MP_FULL_HEALTH 100
#define MP_FULL_ARMOUR 100
#define MP_MAX_LOADOUT 13

typedef struct MpRemotePlayer {
    uint16_t id;
    uint16_t has_state;  // 1 when state and time_ms hold a sample
    uint32_t time_ms;    // the server's time of the sample
    MpPlayerState state;
    char name[64];       // UTF-8, always ended by a 0
    uint16_t skin;       // what it looks like: a ped's model, as the game numbers them
    MpPose pose;         // what the server last said it is at
    uint16_t has_far;    // 1 when far holds where it is on the map, said not long ago
    float far[2];
    uint16_t collisions;  // what it goes through: MP_COLLISIONS_*'s bits
} MpRemotePlayer;

// A player's line of the scores.
typedef struct MpScore {
    uint16_t id, kills, deaths, ping_ms;
    char name[64];
} MpScore;

// proto.rs's VehicleState: where a vehicle is and how it moves, as the game that simulates it has it.
typedef struct MpVehicleState {
    float position[3];
    float rotation[4];    // a unit quaternion (x, y, z, w)
    float velocity[3];    // a second's
    float turn_speed[3];  // radians a second about the world's axes
    // The state of its parts, packed as the game's damage manager packs them.
    uint32_t panels;  // seven panels, 4 bits each (an aeroplane's parts, 2 bits each)
    uint32_t doors;   // bonnet, boot and four doors, 3 bits each: 0 whole to 4 missing
    uint16_t health;  // what it has left before it burns and blows up, 1000 when new
    uint8_t engine;   // the engine's own state, 0 to 250
    uint8_t wheels;   // four wheels (a bike's two), 2 bits each: 0 whole, 1 burst, 2 missing
    uint8_t lights;   // four lights, 2 bits each: 0 whole, 1 smashed
    uint8_t flags;    // MP_VEHICLE_*
    uint8_t colours[4];  // as the game numbers a car's colours
    uint16_t open;    // how far its six doors stand open, 2 bits each: 0 shut to 3 wide open
    // Its moving parts, as its own game has them.
    uint8_t spin;     // how fast its rotor or its propeller turns, 0 to 255
    int8_t gear;      // an aeroplane's landing gear: 0 down, 127 up, between on its way up, below 0 on its way down
    uint16_t part;    // its moving part, as the game counts it: a tow truck's arm, a tipper's bed, a jet's nozzles
    int16_t gun[2];   // its turret's turn and lift, in 10000ths of a radian
    uint32_t tow;     // the vehicle it tows (the server's id), 0 for none
} MpVehicleState;

enum {
    MP_VEHICLE_WRECKED = 1 << 0,  // blown up
    MP_VEHICLE_ENGINE = 1 << 1,   // its engine runs
    MP_VEHICLE_LIGHTS = 1 << 2,   // its lights are on
    MP_VEHICLE_HORN = 1 << 3,     // its horn sounds
    MP_VEHICLE_SIREN = 1 << 4,    // its siren is on
    MP_VEHICLE_HYDRAULICS = 1 << 5,  // it's fitted with hydraulics
    MP_VEHICLE_NITRO = 1 << 6,    // its nitro burns
    MP_VEHICLE_IN_WATER = 1 << 7, // it is in water, as its own game has it
};

// A vehicle another game simulates, or nobody's.
typedef struct MpRemoteVehicle {
    uint32_t id;
    uint32_t time_ms;  // the server's time of the sample
    uint16_t model;
    uint16_t owner;    // the player whose game simulates it, 0 for nobody's
    MpVehicleState state;
} MpRemoteVehicle;

// What the server decided about vehicles.
enum {
    MP_VEHICLE_REGISTERED = 1,  // the vehicle registered as token is vehicle_id, and this game's to simulate
    MP_VEHICLE_OWNED = 2,       // this game simulates it from now on
    MP_VEHICLE_NOT_OWNED = 3,   // this game no longer simulates it
    MP_VEHICLE_GONE = 4,        // it's no longer one of the world's
    MP_SEAT_REFUSED = 5,        // the seat the player took or asked for isn't its: it gets out
    MP_VEHICLE_LOCKED = 6,      // its doors are locked for this player
    MP_VEHICLE_UNLOCKED = 7,    // and no longer
};

typedef struct MpVehicleEvent {
    int32_t kind;
    uint32_t vehicle_id;
    uint32_t token;  // with MP_VEHICLE_REGISTERED
} MpVehicleEvent;

// What the server decided about players' lives.
// What a player can't do (MP_PLAYER_CONTROLS).
enum {
    MP_CONTROL_EXIT_VEHICLE = 1,
    MP_CONTROL_ENTER_VEHICLE = 2,
    MP_CONTROL_FIRE = 4,           // fire, hit, throw, from a vehicle too
    MP_CONTROL_AIM = 8,
    MP_CONTROL_SWITCH_WEAPON = 16,
};

// What a player goes through. Two players' bodies, or vehicles, go through each other when either has the bit.
enum {
    MP_COLLISIONS_PLAYERS = 1,   // the other players on foot, when it is on foot too
    MP_COLLISIONS_VEHICLES = 2,  // the other players' vehicles, and they its own
};

// An actor's flags (MP_PLAYER_ACTOR).
enum { MP_ACTOR_SOLID = 1 };

enum {
    MP_PLAYER_SPAWN = 1,   // this game's player is put at position, facing heading, with health, armour and the weapons
    MP_PLAYER_HEALTH = 2,  // this game's player's health and armour are now these, by the player by's weapon (0: nobody's)
    MP_PLAYER_DEATH = 3,   // player_id died, by the player by's weapon (0: nobody's)
    // player_id threw or launched weapon's projectile, at position and moving at velocity; with the detonator as
    // weapon, its charges go off
    MP_PLAYER_PROJECTILE = 4,
    MP_PLAYER_BLAST = 5,   // what player_id threw (weapon) went off at position, in its game
    // player_id's bullet or blast (weapon) hit a vehicle this game simulates, at position, on part: it takes damage
    MP_PLAYER_VEHICLE_HIT = 6,
    MP_PLAYER_STEALTH = 7,  // player_id takes a knife to the player by from behind
    // this game's player is given a vehicle of that model at position, facing heading, at its wheel, in place of the
    // one it was last given so (model 0: that one is taken away, and the player is on foot)
    MP_PLAYER_MOUNT = 8,
    // this game's player, and the vehicle it drives, is held where it is (placed 1) or let go (0), from vehicle_id
    // on the server's clock (0: now)
    MP_PLAYER_HOLD = 9,
    // a mark of the world's for this game alone: part is its number, weapon its kind (MP_MARK_*), position where,
    // velocity where it points to, heading how wide it is
    MP_PLAYER_MARK = 10,
    // whether this game makes its own people on foot (placed) and its own traffic and parked cars (part)
    MP_PLAYER_POPULATION = 11,
    // what this game's player can't do for now: part is MP_CONTROL_*'s bits
    MP_PLAYER_CONTROLS = 12,
    // vehicle_id, which this game simulates, crashed with another player's vehicle other, and that player's game
    // says what the crash did to it, at time on the server's clock. part 0, its first blow: its speed changed by
    // velocity (metres a second), its turn by spin (radians a second). part 1, how the crash left it: at position,
    // turned as rotation (a unit quaternion), moving at velocity and turning at spin
    MP_PLAYER_VEHICLE_CRASH = 13,
    // somebody of the gamemode's that stands at position, facing heading, for this game alone: part is its number,
    // model its ped's model (0: taken away), placed its MP_ACTOR_*'s bits
    MP_PLAYER_ACTOR = 14,
    // where this game looks from: part is MP_CAMERA_*, position where from, velocity the place looked at, player_id
    // the player watched or followed, heading the angle in degrees (0: the game's own; with MP_CAMERA_SHAKE, how
    // hard), time how long it takes to get there in ms
    MP_PLAYER_CAMERA = 15,
    // the screen goes to a colour (placed 1) or comes back from it (0) in time ms; health, weapon, armour are the
    // colour's red, green and blue
    MP_PLAYER_CAMERA_FADE = 16,
};

enum {
    MP_CAMERA_OWN = 0,     // the game's own camera again
    MP_CAMERA_FIXED = 1,   // at position, looking at a place
    MP_CAMERA_WATCH = 2,   // at position, turning to keep a player in sight
    MP_CAMERA_FOLLOW = 3,  // behind a player, as the game follows its own
    MP_CAMERA_SHAKE = 4,
};

enum {
    MP_MARK_NONE = 0,        // taken away
    MP_MARK_CHECKPOINT = 1,  // a checkpoint with an arrow to the next
    MP_MARK_FINISH = 2,      // the last checkpoint
};

typedef struct MpPlayerEvent {
    int32_t kind;
    float position[3];
    float heading;
    float velocity[3];  // with MP_PLAYER_PROJECTILE: how it moves, a second's
    uint8_t health;
    uint8_t weapon;
    uint8_t placed;  // with MP_PLAYER_SPAWN: 1 when the server puts the player at position, 0 when it stays where it is
    uint8_t armour;  // with MP_PLAYER_SPAWN and MP_PLAYER_HEALTH
    uint16_t player_id;
    uint16_t by;
    uint16_t weapon_count;
    uint8_t weapons[MP_MAX_LOADOUT];      // the game's numbers
    uint16_t ammunition[MP_MAX_LOADOUT];
    // with MP_PLAYER_VEHICLE_HIT: the vehicle, what the hit takes from it, and the part hit
    uint32_t vehicle_id;
    uint16_t damage;
    uint8_t part;
    uint16_t model;  // with MP_PLAYER_MOUNT
    uint32_t other;  // with MP_PLAYER_VEHICLE_CRASH
    uint32_t time;
    float rotation[4];
    float spin[3];
} MpPlayerEvent;

// A client for the server at "host:port", or NULL if no socket could be opened. Nothing is sent until the first
// update.
MpCoreClient *mp_core_client_new(const char *address, const char *name);
// As mp_core_client_new, as the player whose identity is kept in that file (32 secret bytes, made there the first
// time): a server knows the player by it, whatever its name. Null, too, if the file can't be read or written.
MpCoreClient *mp_core_client_new_as(const char *address, const char *name, const char *identity_file);
void mp_core_client_free(MpCoreClient *client);
// Receives what has come and sends what is due: once a frame.
void mp_core_client_update(MpCoreClient *client);
int32_t mp_core_client_status(const MpCoreClient *client);
// This client's id on the server, or -1 before the server's welcome.
int32_t mp_core_client_player_id(const MpCoreClient *client);
// The round trip to the server in milliseconds, or -1 before it's measured.
float mp_core_client_round_trip_ms(const MpCoreClient *client);
// The server's clock now in milliseconds, or -1 before it's measured. Samples are stamped with it; it wraps as
// a uint32_t does.
int64_t mp_core_client_server_time_ms(const MpCoreClient *client);
// The local player's state, sent with the next datagram.
void mp_core_client_set_state(MpCoreClient *client, const MpPlayerState *state);
// Copies up to capacity remote players into out and returns how many there are in all.
size_t mp_core_client_remotes(const MpCoreClient *client, MpRemotePlayer *out, size_t capacity);


// Asks the server to make a vehicle of this game one of the world's; the answer is an MP_VEHICLE_REGISTERED event
// with the same token.
void mp_core_client_register_vehicle(MpCoreClient *client, uint32_t token, uint16_t model, const MpVehicleState *state);
// Where a vehicle this game simulates is now, sent with the next datagram.
void mp_core_client_set_vehicle(MpCoreClient *client, uint32_t vehicle_id, const MpVehicleState *state);
// The game no longer has a vehicle it simulated.
void mp_core_client_drop_vehicle(MpCoreClient *client, uint32_t vehicle_id);
// The driver asks for its vehicle's doors to be locked, or not: MP_VEHICLE_LOCKED and MP_VEHICLE_UNLOCKED come to
// the players it is locked for (everybody but the player that locked it).
void mp_core_client_lock_vehicle(MpCoreClient *client, uint32_t vehicle_id, int32_t locked);
// Writes the next thing the server decided about vehicles to out and returns 1, or returns 0 when there is none.
int32_t mp_core_client_poll_event(MpCoreClient *client, MpVehicleEvent *out);
// Copies up to capacity of the vehicles other games simulate into out and returns how many there are in all.
size_t mp_core_client_vehicles(const MpCoreClient *client, MpRemoteVehicle *out, size_t capacity);

// Writes the next thing the server decided about players' lives to out and returns 1, or returns 0 when there is
// none.
int32_t mp_core_client_poll_player_event(MpCoreClient *client, MpPlayerEvent *out);
// Tells the server a bullet of this game's player hit the player target in this game. What that does is the
// server's to decide.
void mp_core_client_hit(MpCoreClient *client, uint16_t target, uint8_t weapon, uint8_t part);
// A bullet or a blast of this game's player hit a vehicle another game simulates, at place, on part (the game's
// number for a vehicle's part: a wheel bursts). The server decides what it takes and tells the vehicle's game.
void mp_core_client_vehicle_hit(MpCoreClient *client, uint32_t vehicle_id, uint8_t weapon, uint8_t part,
                                const float *place);
// This game's vehicle by crashed, here, with vehicle_id that another game simulates, and changed its speed by push
// (metres a second) and its turn by spin (radians a second): the crash's first blow (part 0) at time on the
// server's clock. Or (part 1) how the crash left it: at time it was at place, turned as rotation (a unit
// quaternion), moving at push and turning at spin. The server checks it and tells the vehicle's game, which takes
// the first in place of the blow it worked out itself and puts its vehicle where the second has it.
void mp_core_client_vehicle_crash(MpCoreClient *client, uint32_t vehicle_id, uint32_t by, uint32_t time,
                                  uint8_t part, const float *place, const float *rotation, const float *push,
                                  const float *spin);
// What is hurting this game's player in its own game (fire, gas) is the player by's, with that weapon.
void mp_core_client_hurt(MpCoreClient *client, uint16_t by, uint8_t weapon);
// Says a line in the chat (UTF-8): the server cleans it and passes it on to everybody, this game included.
void mp_core_client_chat(MpCoreClient *client, const char *text);
// The next line of chat: who said it, its name and the line (UTF-8, ended by a 0, cut to the buffers' sizes), and
// 1; or 0 when there is none left.
// What the server last said the client's player is at; that it ended it by itself; that it takes a knife to victim
// from behind.
void mp_core_client_own_pose(const MpCoreClient *client, MpPose *out);
void mp_core_client_end_pose(MpCoreClient *client);
void mp_core_client_stealth(MpCoreClient *client, uint16_t victim);
// What the client's player looks like (a ped's model): asked of the server, and as the server has it.
void mp_core_client_set_skin(MpCoreClient *client, uint16_t skin);
uint16_t mp_core_client_own_skin(const MpCoreClient *client);
// The next handling the server said, and 1; or 0 when there is none: the model (0: the vehicle this client's player
// drives) and what differs from the game's own, capacity fields at most (ids[i] a field's number, mp/core/src/proto.rs's
// handling; values[i] its value's 32 bits). count is how many were written: 0 gives the game's own handling back.
// A field's number with MP_HANDLING_SCALE added: its value multiplies what the vehicle has, where a bare one replaces it.
#define MP_HANDLING_SCALE 0x80
#define MP_HANDLING_FIELDS 192
int32_t mp_core_client_poll_handling(MpCoreClient *client, uint16_t *model, uint8_t *ids, uint32_t *values,
                                     size_t capacity, size_t *count);
// What this client's player goes through, as the server says: MP_COLLISIONS_*'s bits.
uint8_t mp_core_client_own_collisions(const MpCoreClient *client);
// The world's clock (the game's hour and minute) and weather, when the server has said them since the last call:
// 1 and they are written, or 0.
int32_t mp_core_client_take_world(MpCoreClient *client, uint8_t *hour, uint8_t *minute, uint8_t *weather);
// The scores: asked of the server, and as it last sent them (the first players by kills, the client's own among
// them, and how many players are on). Returns the rows written.
void mp_core_client_ask_scores(MpCoreClient *client);
size_t mp_core_client_scores(const MpCoreClient *client, MpScore *rows, size_t capacity, uint16_t *total);
// The next thing about the gamemode's display scripts, and 1; or 0 when there is none. kind is 0 (every script is
// forgotten), 1 (a script: its name and its text) or 2 (something told to the scripts: its name and what it says,
// JSON). data is given data_size bytes at most, a 0 after them; length is how many were written.
int32_t mp_core_client_poll_script(MpCoreClient *client, int32_t *kind, char *name, size_t name_size, char *data,
                                   size_t data_size, size_t *length);
// The next ghost that came whole, and 1; or 0 when there is none: the gamemode's number for it, its model, when its
// time 0 is on the server's clock, and its frames (24 bytes each, little-endian: uint32 ms, 3 float place, 4 int16
// rotation, a unit quaternion's x, y, z, w by 32767), data_size bytes at most. length is how many bytes were
// written: 0 when the ghost of that number goes.
int32_t mp_core_client_poll_ghost(MpCoreClient *client, uint8_t *id, uint16_t *model, uint32_t *start_at,
                                  uint8_t *data, size_t data_size, size_t *length);
// Says something to the gamemode from one of its display scripts: a name (60 letters at most) and length bytes of
// JSON (1000 at most). The server passes on a few a second.
void mp_core_client_signal(MpCoreClient *client, const char *name, const uint8_t *data, size_t length);
int32_t mp_core_client_poll_chat(MpCoreClient *client, uint16_t *player_id, char *name, size_t name_size, char *text,
                                 size_t text_size);
// This game's player threw or launched this (a grenade, a rocket…): where it starts and how it moves, a second's.
// With the detonator as weapon, its charges go off. The server passes it on to the games nearby.
void mp_core_client_projectile(MpCoreClient *client, uint8_t weapon, const float *position, const float *velocity);
// What this game's player threw went off there. The games nearby set off theirs at that place.
void mp_core_client_blast(MpCoreClient *client, uint8_t weapon, const float *position);

#ifdef __cplusplus
}
#endif
