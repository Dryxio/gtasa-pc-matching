// The multiplayer client module's entry points (mp_client.h): it owns the connection (mp/core, through
// mp_core.h) and moves state between it and the game (game_bridge.h).
//
// So far: with $GTASA_MP_SERVER=host:port it connects, sends the local player's state every frame, and logs who
// else is on the server and where. Showing them in the game comes next. $GTASA_MP_NAME is the player's name.
#include "mp_client.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "game_bridge.h"
#include "mp_core.h"

namespace {

using Clock = std::chrono::steady_clock;

MpCoreClient *client = nullptr;
int lastStatus = -1;
int lastPlayerId = -1;
size_t lastRemoteCount = 0;
Clock::time_point lastReport;
std::vector<MpRemotePlayer> remotes(256);

const char *StatusName(int status)
{
    switch (status) {
    case MP_STATUS_CONNECTING: return "connecting";
    case MP_STATUS_CONNECTED: return "connected";
    case MP_STATUS_TIMED_OUT: return "timed out";
    case MP_STATUS_REJECTED: return "rejected by the server";
    case MP_STATUS_PROTOCOL_ERROR: return "protocol error";
    default: return "unknown";
    }
}

}  // namespace

void MpClientStart(void)
{
    const char *server = getenv("GTASA_MP_SERVER");
    if (server == nullptr || server[0] == '\0') {
        fprintf(stderr, "mp: no server ($GTASA_MP_SERVER): single player\n");
        return;
    }
    const char *name = getenv("GTASA_MP_NAME");
    client = mp_core_client_new(server, name != nullptr ? name : "Player");
    if (client == nullptr) {
        fprintf(stderr, "mp: can't open a connection to %s\n", server);
        return;
    }
    fprintf(stderr, "mp: connecting to %s\n", server);
    lastReport = Clock::now();
}

void MpClientFrame(void)
{
    if (client == nullptr)
        return;

    MpPlayerState own;
    bool haveOwn = MpGameLocalPlayer(&own) != 0;
    if (haveOwn)
        mp_core_client_set_state(client, &own);
    mp_core_client_update(client);

    int status = mp_core_client_status(client);
    if (status != lastStatus) {
        lastStatus = status;
        fprintf(stderr, "mp: %s\n", StatusName(status));
    }
    int playerId = mp_core_client_player_id(client);
    if (playerId != lastPlayerId) {
        lastPlayerId = playerId;
        fprintf(stderr, "mp: this is player %d\n", playerId);
    }

    size_t count = mp_core_client_remotes(client, remotes.data(), remotes.size());
    if (count != lastRemoteCount) {
        lastRemoteCount = count;
        fprintf(stderr, "mp: %zu other player%s\n", count, count == 1 ? "" : "s");
    }

    // once a second while connected: where this player and the others are (until they're shown in the game)
    Clock::time_point now = Clock::now();
    if (status == MP_STATUS_CONNECTED && now - lastReport >= std::chrono::seconds(1)) {
        lastReport = now;
        if (haveOwn)
            fprintf(stderr, "mp: own (%.1f, %.1f, %.1f) heading %.2f; round trip %.0f ms\n", own.position[0],
                    own.position[1], own.position[2], own.heading, mp_core_client_round_trip_ms(client));
        for (size_t i = 0; i < count && i < remotes.size(); i++) {
            const MpRemotePlayer &remote = remotes[i];
            if (remote.has_state)
                fprintf(stderr, "mp: player %u %s (%.1f, %.1f, %.1f)\n", remote.id, remote.name,
                        remote.state.position[0], remote.state.position[1], remote.state.position[2]);
        }
    }
}

void MpClientStop(void)
{
    if (client != nullptr) {
        mp_core_client_free(client);
        client = nullptr;
        fprintf(stderr, "mp: disconnected\n");
    }
}
