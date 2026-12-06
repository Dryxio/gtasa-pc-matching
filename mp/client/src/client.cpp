// The multiplayer client module's entry points (mp_client.h): it owns the connection (mp/core, through
// mp_core.h) and moves state between it and the game (game_bridge.h).
//
// With $GTASA_MP_SERVER=host:port it connects, sends the local player's state every frame, and shows the other
// players near enough as puppets, moved smoothly between the samples the server sends. $GTASA_MP_NAME is the
// player's name.
#include "mp_client.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <unordered_map>
#include <vector>

#include "game_bridge.h"
#include "mp_core.h"

namespace {

using Clock = std::chrono::steady_clock;

// Others are shown this far in the past, so there are two samples to move between (mp/docs/architecture.md,
// decision 4). A start value.
const uint32_t kInterpolationDelayMs = 100;
// With no newer sample, a puppet keeps going at its last velocity for this long, then stops.
const uint32_t kMaxExtrapolationMs = 250;
// A puppet is made when its player comes within the first distance and removed beyond the second.
const float kStreamInDistance = 150.0f;
const float kStreamOutDistance = 170.0f;
const size_t kMaxPuppets = 64;
const size_t kMaxSamples = 32;
const float kPi = 3.14159265f;

struct Sample {
    uint32_t time;
    MpPlayerState state;
};

struct RemoteView {
    std::deque<Sample> samples;  // oldest first
    int puppet = -1;
    bool listed = false;
};

MpCoreClient *client = nullptr;
int lastStatus = -1;
int lastPlayerId = -1;
size_t lastRemoteCount = 0;
size_t lastPuppetCount = 0;
Clock::time_point lastReport;
std::vector<MpRemotePlayer> remotes(1024);
std::unordered_map<uint16_t, RemoteView> views;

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

// a is after b, on a clock that wraps
bool After(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

float Lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

// from a to b the short way round
float LerpAngle(float a, float b, float t)
{
    float difference = std::fmod(b - a, 2.0f * kPi);
    if (difference > kPi)
        difference -= 2.0f * kPi;
    else if (difference < -kPi)
        difference += 2.0f * kPi;
    return a + difference * t;
}

// Where a remote player is at `time` on the server's clock: between the two samples around it, or past the newest
// one at its velocity for a short while.
MpPlayerState StateAt(std::deque<Sample> &samples, uint32_t time)
{
    // the samples before the pair around `time` are done with
    while (samples.size() > 2 && !After(samples[1].time, time))
        samples.pop_front();

    const Sample &first = samples.front();
    if (!After(time, first.time))  // at or before the oldest
        return first.state;
    if (samples.size() > 1 && After(samples[1].time, time)) {
        const Sample &second = samples[1];
        float t = (float)(time - first.time) / (float)(second.time - first.time);
        MpPlayerState state = second.state;
        for (int axis = 0; axis < 3; axis++) {
            state.position[axis] = Lerp(first.state.position[axis], second.state.position[axis], t);
            state.velocity[axis] = Lerp(first.state.velocity[axis], second.state.velocity[axis], t);
        }
        state.heading = LerpAngle(first.state.heading, second.state.heading, t);
        return state;
    }
    // past the newest sample
    const Sample &newest = samples.back();
    uint32_t ahead = time - newest.time;
    if (ahead > kMaxExtrapolationMs)
        ahead = kMaxExtrapolationMs;
    MpPlayerState state = newest.state;
    for (int axis = 0; axis < 3; axis++)
        state.position[axis] += newest.state.velocity[axis] * ((float)ahead / 1000.0f);
    return state;
}

float Distance(const MpPlayerState &a, const MpPlayerState &b)
{
    float dx = a.position[0] - b.position[0], dy = a.position[1] - b.position[1], dz = a.position[2] - b.position[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

size_t PuppetCount()
{
    size_t count = 0;
    for (const auto &entry : views)
        count += entry.second.puppet >= 0;
    return count;
}

void RemovePuppet(RemoteView &view)
{
    if (view.puppet >= 0) {
        MpGamePuppetRemove(view.puppet);
        view.puppet = -1;
    }
}

// Takes in the samples that came, and makes, moves and removes the puppets.
void UpdatePuppets(size_t count, bool haveOwn, const MpPlayerState &own)
{
    for (auto &entry : views)
        entry.second.listed = false;
    for (size_t i = 0; i < count && i < remotes.size(); i++) {
        const MpRemotePlayer &remote = remotes[i];
        RemoteView &view = views[remote.id];
        view.listed = true;
        if (remote.has_state && (view.samples.empty() || After(remote.time_ms, view.samples.back().time))) {
            view.samples.push_back({remote.time_ms, remote.state});
            if (view.samples.size() > kMaxSamples)
                view.samples.pop_front();
        }
    }
    for (auto entry = views.begin(); entry != views.end();) {
        if (!entry->second.listed) {  // the player left the server
            RemovePuppet(entry->second);
            entry = views.erase(entry);
        } else {
            ++entry;
        }
    }
    if (!haveOwn)
        return;

    int64_t serverTime = mp_core_client_server_time_ms(client);
    size_t puppets = PuppetCount();
    for (auto &entry : views) {
        RemoteView &view = entry.second;
        if (view.samples.empty())
            continue;
        uint32_t time = serverTime >= 0 ? (uint32_t)serverTime - kInterpolationDelayMs : view.samples.back().time;
        MpPlayerState state = StateAt(view.samples, time);
        float distance = Distance(state, own);
        if (view.puppet >= 0) {
            if (distance > kStreamOutDistance) {
                RemovePuppet(view);
                puppets--;
            } else if (!MpGamePuppetMove(view.puppet, &state)) {
                view.puppet = -1;  // the game deleted it: made again below when it can be
                puppets--;
            }
        } else if (distance < kStreamInDistance && puppets < kMaxPuppets) {
            view.puppet = MpGamePuppetCreate(&state);
            puppets += view.puppet >= 0;
        }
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

    MpPlayerState own = {};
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
    UpdatePuppets(count, haveOwn, own);
    size_t puppets = PuppetCount();
    if (count != lastRemoteCount || puppets != lastPuppetCount) {
        lastRemoteCount = count;
        lastPuppetCount = puppets;
        fprintf(stderr, "mp: %zu other player%s, %zu shown\n", count, count == 1 ? "" : "s", puppets);
    }

    Clock::time_point now = Clock::now();
    if (status == MP_STATUS_CONNECTED && haveOwn && now - lastReport >= std::chrono::seconds(5)) {
        lastReport = now;
        fprintf(stderr, "mp: own (%.1f, %.1f, %.1f); %zu others, %zu shown; round trip %.0f ms\n", own.position[0],
                own.position[1], own.position[2], count, puppets, mp_core_client_round_trip_ms(client));
    }
}

void MpClientStop(void)
{
    if (client == nullptr)
        return;
    for (auto &entry : views)
        RemovePuppet(entry.second);
    views.clear();
    mp_core_client_free(client);
    client = nullptr;
    fprintf(stderr, "mp: disconnected\n");
}
