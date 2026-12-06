// The multiplayer client module's entry points (mp_client.h): it owns the connection (mp/core, through
// mp_core.h) and moves state between it and the game (game_bridge.h).
//
// With $GTASA_MP_SERVER=host:port it connects, sends the local player's state every frame, and shows the other
// players near enough as players of the game, which animates them from the commands in their state and is drawn
// to the positions the server sends. $GTASA_MP_NAME is the player's name.
// $GTASA_MP_REPORT_MS is how often the module reports to stderr (5000 by default).
//
// $GTASA_MP_SCRIPT names a test script, which plays the local player with no keyboard, window or person: lines of
// "<seconds since the player could first be played> <command>", in order, '#' starting a comment. Until then the
// module skips the cutscenes. The commands are game_bridge.h's (MpGameTestCommand), and two of the module's own:
// "report" reports now, "mark <text>" writes the text to stderr. A script runs with or without a server.
#include "mp_client.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "game_bridge.h"
#include "mp_core.h"

namespace {

using Clock = std::chrono::steady_clock;

// Others are shown this far in the past, so there are two samples to move between (mp/docs/architecture.md,
// decision 4). A start value.
const uint32_t kInterpolationDelayMs = 100;
// With no newer sample, a remote player keeps going at its last velocity for this long, then stops.
const uint32_t kMaxExtrapolationMs = 250;
// A remote player is shown when it comes within the first distance and no longer beyond the second.
const float kStreamInDistance = 150.0f;
const float kStreamOutDistance = 170.0f;
// the game's remote player slots (Core/World.h's MP_MAX_REMOTE_PLAYERS; the bridge refuses past them)
const size_t kMaxShown = 64;
const size_t kMaxSamples = 32;
const float kPi = 3.14159265f;

struct Sample {
    uint32_t time;
    MpPlayerState state;
};

struct RemoteView {
    std::deque<Sample> samples;  // oldest first
    int shown = -1;  // its handle in the game, or -1
    bool listed = false;
    // how far the game had it, the last frame, from where its own game had it at the instant shown; -1 before
    float gap = -1.0f;
};

MpCoreClient *client = nullptr;
int lastStatus = -1;
int lastPlayerId = -1;
size_t lastRemoteCount = 0;
size_t lastShownCount = 0;
// The gap between each shown player and where its own game had it, over the frames since the last report: the
// measure of how well the commands and the correction follow (mp/docs/architecture.md, the measurement plan).
double gapSum = 0.0;
size_t gapCount = 0;
float gapMax = 0.0f;
Clock::time_point lastReport;
std::vector<MpRemotePlayer> remotes(1024);
std::unordered_map<uint16_t, RemoteView> views;
std::chrono::milliseconds reportInterval(5000);
bool reportNow = false;

struct ScriptLine {
    double at;  // seconds since the player could first be played
    std::string command;
};
std::vector<ScriptLine> script;
size_t scriptNext = 0;
bool scriptPlaying = false;
bool scriptWaiting = false;  // the player can be played, and has been since scriptSince
bool scriptSawCutscene = false;
bool scriptSawPlayer = false;
Clock::time_point scriptFirstPlayable;
Clock::time_point scriptSince;
Clock::time_point scriptLastSkip;
// the player has to be playable for this long before the script starts: between two cutscenes it is for a moment
const std::chrono::milliseconds kScriptSettle(1500);
const std::chrono::milliseconds kScriptSkipEvery(500);
// A new game lets the player be played for some seconds before its opening cutscene starts: the script waits for a
// cutscene to have run, or this long for a game that has none (a loaded save).
const std::chrono::seconds kScriptNoCutscene(25);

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
        // the commands are the newer sample's, but for the heading steered to, which turns smoothly
        state.move_heading = LerpAngle(first.state.move_heading, second.state.move_heading, t);
        // the same vehicle in both: its orientation and how it turns go from one to the other as its place does
        if ((first.state.flags & second.state.flags & MP_STATE_VEHICLE) &&
            first.state.vehicle_model == second.state.vehicle_model) {
            float along = 0.0f;
            for (int i = 0; i < 4; i++)
                along += first.state.rotation[i] * second.state.rotation[i];
            float side = along < 0.0f ? -1.0f : 1.0f;  // the same orientation has two signs: the nearer one
            for (int i = 0; i < 4; i++)
                state.rotation[i] = Lerp(first.state.rotation[i], side * second.state.rotation[i], t);
            for (int axis = 0; axis < 3; axis++)
                state.turn_speed[axis] = Lerp(first.state.turn_speed[axis], second.state.turn_speed[axis], t);
        }
        return state;
    }
    // past the newest sample
    const Sample &newest = samples.back();
    uint32_t ahead = time - newest.time;
    MpPlayerState state = newest.state;
    if (ahead > kMaxExtrapolationMs) {
        ahead = kMaxExtrapolationMs;
        // nothing has come for too long: it stops there, and so do its commands
        state.move_amount = 0;
        state.flags &= ~MP_STATE_SPRINT;
        state.gas = 0;
    }
    for (int axis = 0; axis < 3; axis++)
        state.position[axis] += newest.state.velocity[axis] * ((float)ahead / 1000.0f);
    return state;
}

float Distance(const MpPlayerState &a, const MpPlayerState &b)
{
    float dx = a.position[0] - b.position[0], dy = a.position[1] - b.position[1], dz = a.position[2] - b.position[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

size_t ShownCount()
{
    size_t count = 0;
    for (const auto &entry : views)
        count += entry.second.shown >= 0;
    return count;
}

void HideRemote(RemoteView &view)
{
    if (view.shown >= 0) {
        MpGameRemoteRemove(view.shown);
        view.shown = -1;
        view.gap = -1.0f;
    }
}

// Takes in the samples that came, and shows, updates and hides the remote players.
void UpdateRemotes(size_t count, bool haveOwn, const MpPlayerState &own)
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
            HideRemote(entry->second);
            entry = views.erase(entry);
        } else {
            ++entry;
        }
    }
    if (!haveOwn)
        return;

    int64_t serverTime = mp_core_client_server_time_ms(client);
    size_t shown = ShownCount();
    for (auto &entry : views) {
        RemoteView &view = entry.second;
        if (view.samples.empty())
            continue;
        uint32_t time = serverTime >= 0 ? (uint32_t)serverTime - kInterpolationDelayMs : view.samples.back().time;
        MpPlayerState state = StateAt(view.samples, time);
        float distance = Distance(state, own);
        if (view.shown >= 0) {
            if (distance > kStreamOutDistance) {
                HideRemote(view);
                shown--;
            } else {
                // what the frame before left between where the game has it and where its own game had it
                float gap = 0.0f;
                if (MpGameRemoteGap(view.shown, &state, &gap)) {
                    view.gap = gap;
                    gapSum += gap;
                    gapCount++;
                    if (gap > gapMax)
                        gapMax = gap;
                }
                if (!MpGameRemoteUpdate(view.shown, &state)) {
                    view.shown = -1;  // the game deleted it: made again below when it can be
                    shown--;
                }
            }
        } else if (distance < kStreamInDistance && shown < kMaxShown) {
            view.shown = MpGameRemoteCreate(&state);
            shown += view.shown >= 0;
        }
    }
}

void LoadScript(const char *path)
{
    std::ifstream file(path);
    if (!file) {
        fprintf(stderr, "mp: script: can't read %s\n", path);
        return;
    }
    std::string line;
    while (std::getline(file, line)) {
        size_t comment = line.find('#');
        if (comment != std::string::npos)
            line.erase(comment);
        std::istringstream fields(line);
        ScriptLine entry;
        if (!(fields >> entry.at))
            continue;
        std::getline(fields >> std::ws, entry.command);
        while (!entry.command.empty() && isspace((unsigned char)entry.command.back()))
            entry.command.pop_back();
        if (!entry.command.empty())
            script.push_back(entry);
    }
    fprintf(stderr, "mp: script: %zu commands from %s\n", script.size(), path);
}

// Skips the cutscenes until the player can be played, then does each line when its time has come.
void RunScript()
{
    if (script.empty())
        return;
    Clock::time_point now = Clock::now();
    if (!scriptPlaying) {
        if (MpGameCutsceneRunning())
            scriptSawCutscene = true;
        if (!MpGameInPlay()) {
            scriptWaiting = false;
            if (now - scriptLastSkip >= kScriptSkipEvery) {
                scriptLastSkip = now;
                MpGameSkipCutscene();
            }
        } else if (!scriptWaiting) {
            scriptWaiting = true;
            scriptSince = now;
            if (!scriptSawPlayer) {
                scriptSawPlayer = true;
                scriptFirstPlayable = now;
            }
        } else if (now - scriptSince >= kScriptSettle &&
                   (scriptSawCutscene || now - scriptFirstPlayable >= kScriptNoCutscene)) {
            scriptPlaying = true;
            scriptSince = now;
            fprintf(stderr, "mp: script: the player is in play\n");
        }
        return;
    }
    double seconds = std::chrono::duration<double>(now - scriptSince).count();
    while (scriptNext < script.size() && script[scriptNext].at <= seconds) {
        const std::string &command = script[scriptNext++].command;
        if (command == "report")
            reportNow = true;
        else if (command.compare(0, 5, "mark ") == 0)
            fprintf(stderr, "mp: mark %s\n", command.c_str() + 5);
        else if (!MpGameTestCommand(command.c_str()))
            fprintf(stderr, "mp: script: not done: %s\n", command.c_str());
    }
}

}  // namespace

void MpClientStart(void)
{
    if (const char *path = getenv("GTASA_MP_SCRIPT"))
        LoadScript(path);
    if (const char *every = getenv("GTASA_MP_REPORT_MS"))
        reportInterval = std::chrono::milliseconds(atoi(every) > 0 ? atoi(every) : 5000);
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
    RunScript();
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
    UpdateRemotes(count, haveOwn, own);
    size_t shown = ShownCount();
    if (count != lastRemoteCount || shown != lastShownCount) {
        lastRemoteCount = count;
        lastShownCount = shown;
        fprintf(stderr, "mp: %zu other player%s, %zu shown\n", count, count == 1 ? "" : "s", shown);
    }

    Clock::time_point now = Clock::now();
    if (status == MP_STATUS_CONNECTED && haveOwn && (reportNow || now - lastReport >= reportInterval)) {
        lastReport = now;
        reportNow = false;
        fprintf(stderr,
                "mp: own (%.1f, %.1f, %.1f) stick %u flags %x; %zu others, %zu shown; round trip %.0f ms; gap mean "
                "%.2f max %.2f\n",
                own.position[0], own.position[1], own.position[2], (unsigned)own.move_amount, (unsigned)own.flags,
                count, shown, mp_core_client_round_trip_ms(client),
                gapCount > 0 ? gapSum / (double)gapCount : 0.0, gapMax);
        gapSum = 0.0;
        gapCount = 0;
        gapMax = 0.0f;
        // each shown player's gap now, and what its own game says it's doing: what the bench groups by
        for (auto &entry : views) {
            RemoteView &view = entry.second;
            float gap = 0.0f;
            if (view.shown < 0 || view.samples.empty() || view.gap < 0.0f)
                continue;
            const MpPlayerState &theirs = view.samples.back().state;
            gap = view.gap;
            fprintf(stderr, "mp: gap %u %.2f %s%s%s%s%s\n", (unsigned)entry.first, gap,
                    theirs.flags & MP_STATE_VEHICLE ? "in a vehicle" : theirs.move_amount > 0 ? "moving" : "still",
                    theirs.flags & MP_STATE_SPRINT ? ", sprinting" : "", theirs.flags & MP_STATE_DUCK ? ", ducked" : "",
                    theirs.flags & MP_STATE_JUMP ? ", jumping" : "", "");
        }
    }
}

void MpClientStop(void)
{
    if (client == nullptr)
        return;
    for (auto &entry : views)
        HideRemote(entry.second);
    views.clear();
    mp_core_client_free(client);
    client = nullptr;
    fprintf(stderr, "mp: disconnected\n");
}
