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

// proto.rs's state_flags
enum {
    MP_STATE_SPRINT = 1 << 0,
    MP_STATE_DUCK = 1 << 1,
    MP_STATE_JUMP = 1 << 2,
    MP_STATE_VEHICLE = 1 << 3,    // driving a vehicle: the vehicle fields hold it
    MP_STATE_HANDBRAKE = 1 << 4,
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
    // the vehicle the player drives, with MP_STATE_VEHICLE (position and velocity are then the vehicle's)
    float rotation[4];    // a unit quaternion (x, y, z, w)
    float turn_speed[3];  // radians a second about the world's axes
    uint16_t vehicle_model;
    int8_t steer;         // -128 (left) to 127
    uint8_t gas;          // 0 to 255
    uint8_t brake;
} MpPlayerState;

typedef struct MpRemotePlayer {
    uint16_t id;
    uint16_t has_state;  // 1 when state and time_ms hold a sample
    uint32_t time_ms;    // the server's time of the sample
    MpPlayerState state;
    char name[64];       // UTF-8, always ended by a 0
} MpRemotePlayer;

// A client for the server at "host:port", or NULL if no socket could be opened. Nothing is sent until the first
// update.
MpCoreClient *mp_core_client_new(const char *address, const char *name);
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

#ifdef __cplusplus
}
#endif
