// The multiplayer client module's entry points (mp_client.h): it owns the connection (mp/core, through
// mp_core.h) and moves state between it and the game (game_bridge.h).
//
// With $GTASA_MP_SERVER=host:port it connects, sends the local player's state every frame, and shows the other
// players near enough as players of the game, which animates them from the commands in their state and is drawn
// to the positions the server sends. $GTASA_MP_NAME is the player's name.
//
// Vehicles are the world's: one the local player gets into is registered with the server, which gives it an id
// and says whose game simulates it. The ones this game simulates are sent every frame; the others are made here
// when near, drawn to where their own games have them, and the players in them sat in them.
// $GTASA_MP_REPORT_MS is how often the module reports to stderr (5000 by default).
//
// $GTASA_MP_SCRIPT names a test script, which plays the local player with no keyboard, window or person: lines of
// "<seconds since the player could first be played> <command>", in order, '#' starting a comment. Until then the
// module skips the cutscenes. The commands are game_bridge.h's (MpGameTestCommand), and two of the module's own:
// "report" reports now, "mark <text>" writes the text to stderr, "film <rate>" writes that many frames a second to
// the run's folder until "film 0" (the window build). A script runs with or without a server.
#include "mp_client.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "game_bridge.h"
#include "ui.h"
#include "script.h"
#include "mp_core.h"

namespace {

using Clock = std::chrono::steady_clock;

// Others are shown this far in the past, so there are two samples to move between (mp/docs/architecture.md,
// decision 4). A start value.
const uint32_t kInterpolationDelayMs = 100;
// With no newer sample, a remote player keeps going at its last velocity for this long, then stops.
const uint32_t kMaxExtrapolationMs = 250;
// A vehicle is shown this long before now on the server's clock ($GTASA_MP_VEHICLE_DELAY_MS, for the bench): less
// than the samples take to come, so it's always shown past its newest sample, where it should be by now.
uint32_t vehicleDelayMs = 0;
// A vehicle goes on as it was going for this long past its newest sample, and then stays there.
const uint32_t kMaxVehicleExtrapolationMs = 500;
// The most a vehicle is taken to gain or lose speed, in metres a second, a second: what a crash measures isn't
// what it goes on doing.
const float kMaxGain = 15.0f;
// A remote player is shown when it comes within the first distance and no longer beyond the second.
const float kStreamInDistance = 150.0f;
const float kStreamOutDistance = 170.0f;
// the game's remote player slots (Core/World.h's MP_MAX_REMOTE_PLAYERS; the bridge refuses past them)
const size_t kMaxShown = 64;
const size_t kMaxSamples = 32;
// A vehicle another game simulates is made here within the first distance and removed beyond the second: further
// than the server's owner_distance, so that a vehicle handed to this game is one it has.
const float kVehicleInDistance = 250.0f;
const float kVehicleOutDistance = 270.0f;
// Two samples of a vehicle further apart than this are a vehicle that stood still and then moved: it's moved
// between them over this long, not over the whole time it stood.
const uint32_t kMaxSampleSpanMs = 150;
// A crash. A vehicle another game simulates is pulled to where that game says it is, which for a moment after a
// crash is where it would have been without it: the news of the crash takes the way up and the way down to come.
// Pulled there, it goes through this game's car, or shoves it a second time. So from a blow with a vehicle this
// game simulates (its first touch, or a change of speed of kImpactSpeed metres a second) it is left to this
// game's physics, which has just crashed it as its own game is doing with the same two cars, until its own
// game's samples show the blow (its speed changed by kBlowShown of what it changed here) or are dated
// kHoldMarginMs after it, and kMaxHold at most; then the pull comes back over kEaseIn. A blow
// with anything else isn't one its own game is sure to have had (a post it missed by a hand there): the pull
// stays.
const float kImpactSpeed = 1.5f;
const uint32_t kHoldMarginMs = 250;
const float kBlowShown = 0.3f;
const auto kMaxHold = std::chrono::milliseconds(1000);
const auto kEaseIn = std::chrono::milliseconds(300);
const auto kTouchAgain = std::chrono::milliseconds(400);
// A crash doesn't always go the same way in two games, and a bad network shows a vehicle off its place: further
// than kTrustGap from where its own game has it, a vehicle touching this game's car is this game's guess alone,
// and a shove the other player never gave. Until it is back within kNearGap it goes through this game's car.
const float kTrustGap = 1.5f;
const float kNearGap = 0.5f;
// One crash for both. Two games work the same crash out a little differently (each has the other's car a little
// off its place), and each keeps its own answer for its own car: the two cars then leave the crash in ways that
// don't go together. So one game decides it for both: the one that simulates the vehicle with the lower id. From
// a blow of kImpactSpeed or more between its car and the other's, it says what its step did to the other's car
// (the change of its speed and of its turn) at once, and kCrashSpan later, the crash over, how it left it: where
// it is, turned how, moving and turning how. The server checks that both can be so. The other's game takes the
// first in place of what its own step did to its car in the same blow (the one it had within kCrashApartMs of
// it on the server's clock, of kOwnCrash or more: it mustn't miss one the first had), where the car is
// included, as it has moved since on the wrong answer; and puts its car where the second has it, moved on by
// the time the news took. A blow that game is told of before it has had it (the other's car shown late) is taken
// as told, and what its own step then does of it, within kCrashAhead, is taken back.
// The deciding game leaves the other's car to its own physics until that car's game has put it where the crash
// left it here: until its samples are of after it was told (a round trip and kDecidedMarginMs after).
const uint32_t kDecidedMarginMs = 60;
// It decides only a crash it can be trusted with: the other's car within kDecideGap of where its own game has it
// when they hit. Further off, what happened here isn't what happened there, and each game keeps its own.
// $GTASA_MP_OWN_CRASHES=1 has a game decide none, for the bench to compare with.
const float kDecideGap = 1.0f;
const bool ownCrashes = getenv("GTASA_MP_OWN_CRASHES") != nullptr;
const float kOwnCrash = 1.0f;
const float kOwnBlow = 0.5f;
const auto kCrashSpan = std::chrono::milliseconds(200);
const uint32_t kCrashApartMs = 500;
const auto kCrashAhead = std::chrono::milliseconds(400);
const auto kCrashKept = std::chrono::milliseconds(2000);
const uint32_t kCrashLeftMaxMs = 800;
const float kMaxCrashLeft = 5.0f;
const float kMaxCrashShift = 2.0f;
// the vehicle the local player is in, as the game names it, or -1
int ownVehicleHandle = -1;
bool ownDriving = false;  // the local player is at its wheel
void ToggleLock();
const float kPi = 3.14159265f;

struct Sample {
    uint32_t time;
    MpPlayerState state;
};

struct RemoteView {
    std::deque<Sample> samples;  // oldest first
    int shown = -1;  // its handle in the game, or -1
    int skin = 0;       // what it looks like, as the server says
    int skinShown = 0;  // and as the game shows it
    int collisions = 0;  // what it goes through (MP_COLLISIONS_*'s bits), as the server says
    MpPose pose = {};   // what the server says it is at
    bool hasFar = false;  // where it is on the map, for one too far to be sent as it moves
    float far[2] = {0.0f, 0.0f};
    bool listed = false;
    // how far the game had it, the last frame, from where its own game had it at the instant shown; -1 before
    float gap = -1.0f;
    int health = -1;  // as last said to stderr
    int armour = 0;
    bool reloading = false;
    bool firesFromVehicle = false;
};

struct VehicleSample {
    uint32_t time;
    MpVehicleState state;
};

// A vehicle of the world, by the server's id.
struct VehicleView {
    int handle = -1;     // the game's handle for it, or -1 when this game doesn't have it
    bool owned = false;  // this game simulates it
    uint16_t model = 0;
    std::deque<VehicleSample> samples;  // another game's, oldest first
    float gap = -1.0f;   // as RemoteView's
    bool driven = false; // a remote player is at its wheel
    bool locked = false;      // its doors are locked for this player (the server's word)
    bool lockedHere = false;  // this player locked it
    MpVehicleState said = {};  // its health and parts as last said to stderr
    bool saidAny = false;
    // A crash seen here (kImpactSpeed): until its own game's samples are of after it, it's this game's physics
    bool held = false;
    uint32_t heldPast = 0;              // the server's clock a sample has to be past
    Clock::time_point heldUntil;        // and no longer than this
    Clock::time_point freed;            // when the last hold ended: the pull comes back over kEaseIn
    Clock::time_point touched;          // the last frame it touched a vehicle this game simulates
    int partner = -1;                   // and which
    float heldBlow = 0.0f;              // the blow that began the hold, and how it was moving by its last sample then
    float heldSpeed[3] = {0.0f, 0.0f, 0.0f};
    bool passing = false;               // too far from where its own game has it to touch this game's (kTrustGap)
    // The crash this game is deciding for it (it's another game's, of a higher id than this game's it hit): until
    // when, the first blow's time on the server's clock, and what the steps after the first did to it so far
    Clock::time_point crashUntil;
    uint32_t crashWith = 0;
    uint32_t crashTime = 0;
    bool crashOpen = false;
    bool heldDecided = false;  // the hold is of a crash this game decided: it ends when its own game has taken it
    // One this game simulates: the crashes it had with vehicles whose games decide them, as its own steps worked
    // them out. Each part (0 the first blow, 1 the rest) is what they changed of its speed and turn, and the
    // same times how long before `when` each was (for where it has got to since); told once the deciding game
    // has said that part, and what this game's steps do of it from then on is taken back.
    struct OwnCrash {
        uint32_t with;
        uint32_t time;
        Clock::time_point when;
        float did[2][6];
        float lever[2][3];
        bool told[2];
    };
    std::deque<OwnCrash> crashes;
};

// Says a vehicle's health and parts when they change (the health, by 50 or to nothing): what the bench compares
// between the game that simulates it and the games that show it.
void SayDamage(uint32_t id, VehicleView &view, const MpVehicleState &state)
{
    // what it is beyond its damage, when that changes: its colours, engine, lights, horn, siren and doors open
    if (!view.saidAny || state.flags != view.said.flags || state.open != view.said.open ||
        memcmp(state.colours, view.said.colours, sizeof(state.colours)) != 0)
        fprintf(stderr, "mp: vehicle %u %s as: colours %u %u %u %u,%s%s%s%s open %03x\n", id,
                view.owned ? "is" : "shown", (unsigned)state.colours[0], (unsigned)state.colours[1],
                (unsigned)state.colours[2], (unsigned)state.colours[3], state.flags & MP_VEHICLE_ENGINE ? " engine" : "",
                state.flags & MP_VEHICLE_LIGHTS ? " lights" : "", state.flags & MP_VEHICLE_HORN ? " horn" : "",
                state.flags & MP_VEHICLE_SIREN ? " siren" : "", (unsigned)state.open);
    int step = (int)state.health - (int)view.said.health;
    bool health = step >= 50 || step <= -50 || ((state.health == 0) != (view.said.health == 0));
    if (view.saidAny && !health && state.panels == view.said.panels && state.doors == view.said.doors &&
        state.wheels == view.said.wheels && state.lights == view.said.lights &&
        ((state.flags ^ view.said.flags) & MP_VEHICLE_WRECKED) == 0) {
        MpVehicleState now = view.said;
        now.flags = state.flags;
        now.open = state.open;
        memcpy(now.colours, state.colours, sizeof(now.colours));
        view.said = now;
        return;
    }
    view.said = state;
    view.saidAny = true;
    fprintf(stderr, "mp: vehicle %u %s: health %u, panels %07x, doors %06o, wheels %02x, lights %02x%s\n", id,
            view.owned ? "has" : "shows", (unsigned)state.health, state.panels, state.doors, (unsigned)state.wheels,
            (unsigned)state.lights, state.flags & MP_VEHICLE_WRECKED ? ", a wreck" : "");
}

MpCoreClient *client = nullptr;
int lastStatus = -1;
int lastPlayerId = -1;
// the players' names by id, this game's included: a player that left keeps its name for the kill feed
std::unordered_map<uint16_t, std::string> names;
Clock::time_point knownSince;  // when this game got its id: the players listed just after were there before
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
// The player the gamemode has the camera watch or follow, or -1; and who that is in this game: 0 the local one,
// a remote's handle, -1 when it isn't in sight.
int cameraTarget = -1;
int CameraSlot()
{
    if (cameraTarget < 0 || client == nullptr)
        return -1;
    if (cameraTarget == mp_core_client_player_id(client))
        return 0;
    auto found = views.find((uint16_t)cameraTarget);
    return found != views.end() ? found->second.shown : -1;
}
std::vector<MpRemoteVehicle> remoteVehicles(1024);
std::unordered_map<uint32_t, VehicleView> vehicles;
std::unordered_map<int, uint32_t> vehicleIdByHandle;
unsigned controlsOff = 0;

// The ghosts the server gave: a recorded drive each, shown at the moment of the server's clock it is at.
struct GhostFrame {
    uint32_t at;  // ms from the recording's start
    float position[3];
    float rotation[4];
};
struct Ghost {
    uint16_t model;
    uint32_t startAt;  // the recording's time 0, on the server's clock
    std::vector<GhostFrame> frames;
    size_t cursor;
};
std::map<int, Ghost> ghosts;

// Takes the ghosts that came and puts each where its recording says it is now.
void ShowGhosts()
{
    static std::vector<uint8_t> data(18000 * 24);
    uint8_t id = 0;
    uint16_t model = 0;
    uint32_t startAt = 0;
    size_t length = 0;
    while (mp_core_client_poll_ghost(client, &id, &model, &startAt, data.data(), data.size(), &length)) {
        MpGameGhostRemove(id);
        ghosts.erase(id);
        if (length < 24)
            continue;
        Ghost &ghost = ghosts[id];
        ghost.model = model;
        ghost.startAt = startAt;
        ghost.cursor = 0;
        for (size_t at = 0; at + 24 <= length; at += 24) {
            GhostFrame frame;
            int16_t packed[4];
            memcpy(&frame.at, &data[at], 4);
            memcpy(frame.position, &data[at + 4], 12);
            memcpy(packed, &data[at + 16], 8);
            for (int i = 0; i < 4; i++)
                frame.rotation[i] = packed[i] / 32767.0f;
            ghost.frames.push_back(frame);
        }
        fprintf(stderr, "mp: ghost %u: %u frames, %.1f s\n", (unsigned)id, (unsigned)ghost.frames.size(),
                ghost.frames.back().at / 1000.0);
    }
    int64_t clock = mp_core_client_server_time_ms(client);
    if (clock < 0)
        return;
    for (auto &entry : ghosts) {
        Ghost &ghost = entry.second;
        const std::vector<GhostFrame> &frames = ghost.frames;
        int64_t elapsed = (int32_t)((uint32_t)clock - ghost.startAt);
        if (elapsed < 0)
            elapsed = 0;  // waits on its line
        while (ghost.cursor > 0 && frames[ghost.cursor].at > elapsed)
            ghost.cursor--;
        while (ghost.cursor + 1 < frames.size() && frames[ghost.cursor + 1].at <= elapsed)
            ghost.cursor++;
        const GhostFrame &from = frames[ghost.cursor];
        const GhostFrame &to = frames[ghost.cursor + 1 < frames.size() ? ghost.cursor + 1 : ghost.cursor];
        float amount = to.at > from.at ? (float)(elapsed - from.at) / (float)(to.at - from.at) : 0.0f;
        amount = amount < 0.0f ? 0.0f : amount > 1.0f ? 1.0f : amount;
        float position[3], rotation[4];
        for (int i = 0; i < 3; i++)
            position[i] = from.position[i] + (to.position[i] - from.position[i]) * amount;
        // the shorter way round between the two rotations
        float dot = 0.0f;
        for (int i = 0; i < 4; i++)
            dot += from.rotation[i] * to.rotation[i];
        float length2 = 0.0f;
        for (int i = 0; i < 4; i++) {
            rotation[i] = from.rotation[i] + ((dot < 0.0f ? -to.rotation[i] : to.rotation[i]) - from.rotation[i]) * amount;
            length2 += rotation[i] * rotation[i];
        }
        float scale = length2 > 0.0f ? 1.0f / std::sqrt(length2) : 1.0f;
        for (int i = 0; i < 4; i++)
            rotation[i] *= scale;
        MpGameGhost(entry.first, ghost.model, position, rotation);
    }
}  // what the server says the player can't do: MP_CONTROL_*
// vehicles asked to be registered, until the server answers: the token by handle, and back
struct Asked {
    uint32_t token;
    Clock::time_point when;
};
std::unordered_map<int, Asked> tokenByHandle;
// A registration the server didn't answer (it refuses one too far from where it believes the player is, as after
// a jump of the player's place it hasn't caught up with) is asked again after this long.
const std::chrono::milliseconds kRegisterAgain(1000);
std::unordered_map<uint32_t, int> handleByToken;
uint32_t nextToken = 1;
std::chrono::milliseconds reportInterval(5000);
bool reportNow = false;
bool trace = false;
int filmRate = 0;  // a script's "film <frames a second>", 0 to stop
long long filmed = 0;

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

// v turned about the axis `turn` (its length the radians a second) for `seconds`.
void Turned(float *v, const float *turn, float seconds)
{
    float rate = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2]);
    float angle = rate * seconds;
    if (angle < 1e-5f)
        return;
    float k[3] = {turn[0] / rate, turn[1] / rate, turn[2] / rate};
    float c = std::cos(angle), sn = std::sin(angle);
    float dot = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    float cross[3] = {k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
    for (int axis = 0; axis < 3; axis++)
        v[axis] = v[axis] * c + cross[axis] * sn + k[axis] * dot * (1.0f - c);
}

// Where a vehicle another game simulates is at `time`, as StateAt.
MpVehicleState VehicleStateAt(std::deque<VehicleSample> &samples, uint32_t time)
{
    while (samples.size() > 2 && !After(samples[1].time, time))
        samples.pop_front();

    const VehicleSample &first = samples.front();
    if (!After(time, first.time))
        return first.state;
    if (samples.size() > 1 && After(samples[1].time, time)) {
        const VehicleSample &second = samples[1];
        uint32_t span = second.time - first.time;
        if (span > kMaxSampleSpanMs)
            span = kMaxSampleSpanMs;
        uint32_t left = second.time - time;
        float t = left >= span ? 0.0f : 1.0f - (float)left / (float)span;
        MpVehicleState state = second.state;
        for (int axis = 0; axis < 3; axis++) {
            state.position[axis] = Lerp(first.state.position[axis], second.state.position[axis], t);
            state.velocity[axis] = Lerp(first.state.velocity[axis], second.state.velocity[axis], t);
            state.turn_speed[axis] = Lerp(first.state.turn_speed[axis], second.state.turn_speed[axis], t);
        }
        float along = 0.0f;
        for (int i = 0; i < 4; i++)
            along += first.state.rotation[i] * second.state.rotation[i];
        float side = along < 0.0f ? -1.0f : 1.0f;  // the same orientation has two signs: the nearer one
        for (int i = 0; i < 4; i++)
            state.rotation[i] = Lerp(first.state.rotation[i], side * second.state.rotation[i], t);
        return state;
    }
    // Past the newest sample: where the vehicle should be by now if it went on as it was going, which is turning
    // at its turn speed and gaining or losing speed as between its last two samples. That is what lets it be
    // shown where it is rather than where it was when the sample left its game.
    const VehicleSample &newest = samples.back();
    float ahead = (float)std::min<uint32_t>(time - newest.time, kMaxVehicleExtrapolationMs) / 1000.0f;
    MpVehicleState state = newest.state;
    const float *speed = newest.state.velocity;
    float gain[3] = {0.0f, 0.0f, 0.0f};  // metres a second, a second
    if (samples.size() > 1) {
        const VehicleSample &before = samples[samples.size() - 2];
        uint32_t span = newest.time - before.time;
        if (span >= 20 && span <= kMaxSampleSpanMs) {
            for (int axis = 0; axis < 3; axis++)
                gain[axis] = (speed[axis] - before.state.velocity[axis]) * 1000.0f / (float)span;
            float size = std::sqrt(gain[0] * gain[0] + gain[1] * gain[1] + gain[2] * gain[2]);
            if (size > kMaxGain) {
                for (int axis = 0; axis < 3; axis++)
                    gain[axis] *= kMaxGain / size;
            }
        }
    }
    // it slows to a stop, not through it and back
    float along = speed[0] * gain[0] + speed[1] * gain[1] + speed[2] * gain[2];
    float fast = speed[0] * speed[0] + speed[1] * speed[1] + speed[2] * speed[2];
    float moving = ahead;
    if (along < 0.0f && fast > 0.0f && -fast / along < moving)
        moving = -fast / along;
    // the way it has gone: its speed halfway, turned by half the turn (the chord of the arc)
    float travel[3], after[3];
    for (int axis = 0; axis < 3; axis++) {
        travel[axis] = (speed[axis] + 0.5f * gain[axis] * moving) * moving;
        after[axis] = moving < ahead ? 0.0f : speed[axis] + gain[axis] * moving;
    }
    const float *turn = newest.state.turn_speed;  // radians a second, about the world's axes
    // its way bends with its turn as far as tyres hold a car to its heading (kMaxGain sideways): a car spinning
    // after a crash turns faster than that, and goes on straight
    float bend[3] = {turn[0], turn[1], turn[2]};
    float spin = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2]);
    if (spin * std::sqrt(fast) > kMaxGain) {
        float held = kMaxGain / (spin * std::sqrt(fast));
        for (int axis = 0; axis < 3; axis++)
            bend[axis] *= held;
    }
    Turned(travel, bend, 0.5f * ahead);
    Turned(after, bend, ahead);
    for (int axis = 0; axis < 3; axis++) {
        state.position[axis] += travel[axis];
        state.velocity[axis] = after[axis];
    }
    // the orientation, turned by the whole turn: q' = turn * q
    float angle = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2]) * ahead;
    if (angle > 1e-5f) {
        float scale = std::sin(angle * 0.5f) * ahead / angle;
        float r[4] = {turn[0] * scale, turn[1] * scale, turn[2] * scale, std::cos(angle * 0.5f)};
        const float *q = newest.state.rotation;
        state.rotation[0] = r[3] * q[0] + r[0] * q[3] + r[1] * q[2] - r[2] * q[1];
        state.rotation[1] = r[3] * q[1] - r[0] * q[2] + r[1] * q[3] + r[2] * q[0];
        state.rotation[2] = r[3] * q[2] + r[0] * q[1] - r[1] * q[0] + r[2] * q[3];
        state.rotation[3] = r[3] * q[3] - r[0] * q[0] - r[1] * q[1] - r[2] * q[2];
    }
    return state;
}

float Distance(const float *a, const float *b)
{
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void ForgetVehicle(uint32_t id)
{
    auto found = vehicles.find(id);
    if (found == vehicles.end())
        return;
    if (found->second.handle >= 0)
        vehicleIdByHandle.erase(found->second.handle);
    vehicles.erase(found);
}

// Asks the server to make a vehicle of this game's the world's.
void AskForVehicle(int handle)
{
    // asked again after a while, as the server refuses a vehicle too far from where it has the player: with the
    // same token, so that an answer that was only late doesn't make the server name the vehicle twice
    auto asked = tokenByHandle.find(handle);
    Clock::time_point now = Clock::now();
    if (asked == tokenByHandle.end() || now - asked->second.when >= kRegisterAgain) {
        MpVehicleState state = {};
        uint16_t model = 0;
        if (MpGameVehicleRead(handle, &state, &model)) {
            state.tow = 0;
            uint32_t token = asked == tokenByHandle.end() ? nextToken++ : asked->second.token;
            tokenByHandle[handle] = {token, now};
            handleByToken[token] = handle;
            mp_core_client_register_vehicle(client, token, model, &state);
        }
    }
}

// The local player's vehicle, for its state: the server's id for it, asked for if the server doesn't know the
// vehicle yet. Until the answer the player is sent as on foot.
void NameOwnVehicle(MpPlayerState &own, int handle)
{
    if (handle < 0)
        return;
    auto known = vehicleIdByHandle.find(handle);
    if (known != vehicleIdByHandle.end()) {
        own.vehicle_id = known->second;
        return;
    }
    AskForVehicle(handle);
    own.flags &= ~(MP_STATE_VEHICLE | MP_STATE_ENTERING | MP_STATE_HANDBRAKE);
}

// What a vehicle tows is, to the game, the towed vehicle's handle plus one (game_bridge.cpp's ReadParts), and to
// the server its id: 0 for none, or for one that isn't the world's.
uint32_t TowedId(uint32_t handlePlusOne)
{
    auto found = vehicleIdByHandle.find((int)handlePlusOne - 1);
    return handlePlusOne != 0 && found != vehicleIdByHandle.end() ? found->second : 0;
}

// Whether a vehicle another game simulates is towed by one this game simulates: until the server hands it over
// (it goes with the one that tows it), it's this game's physics', not pulled back to where it was left.
bool TowedHere(int handle)
{
    auto tractor = vehicleIdByHandle.find(MpGameVehicleTowedBy(handle));
    if (tractor == vehicleIdByHandle.end())
        return false;
    auto found = vehicles.find(tractor->second);
    return found != vehicles.end() && found->second.owned;
}

uint32_t TowedHandle(uint32_t id)
{
    auto found = id != 0 ? vehicles.find(id) : vehicles.end();
    return found != vehicles.end() && found->second.handle >= 0 ? (uint32_t)found->second.handle + 1 : 0;
}

// What the game's last step did to a vehicle this game simulates, in a blow with one whose game decides their
// crashes (the lower id): noted as a part of the crash it is, until that game says what that part was; taken back
// at once if it already has.
void NoteOwnBlow(uint32_t id, VehicleView &view)
{
    Clock::time_point now = Clock::now();
    while (!view.crashes.empty() && now - view.crashes.front().when > kCrashKept)
        view.crashes.pop_front();
    int64_t serverTime = mp_core_client_server_time_ms(client);
    int other = -1;
    float blow = MpGameVehicleImpact(view.handle, &other);
    auto known = vehicleIdByHandle.find(other);
    float change[6];
    if (serverTime >= 0 && other >= 0 && known != vehicleIdByHandle.end() && known->second < id &&
        !vehicles[known->second].owned && blow >= kOwnBlow && MpGameVehicleChange(view.handle, change, change + 3)) {
        // the crash it is a step of: the one with that vehicle that began less than kCrashSpan ago, or a new one
        VehicleView::OwnCrash *crash = nullptr;
        for (auto &had : view.crashes)
            if (had.with == known->second && now - had.when <= kCrashSpan)
                crash = &had;
        int part = 1;
        if (crash == nullptr && blow >= kOwnCrash) {
            VehicleView::OwnCrash begun = {};
            begun.with = known->second;
            begun.time = (uint32_t)serverTime;
            begun.when = now;
            // told before it was had: the ones just told (TakeCrash) are kept as crashes with nothing of their own
            for (auto &had : view.crashes)
                if (had.with == begun.with && had.time == 0 && now - had.when <= kCrashAhead) {
                    begun.told[0] = begun.told[0] || had.told[0];
                    begun.told[1] = begun.told[1] || had.told[1];
                    had.with = 0;
                }
            view.crashes.push_back(begun);
            crash = &view.crashes.back();
            part = 0;
        }
        if (crash != nullptr && crash->told[part]) {
            float back[6], none[3] = {0.0f, 0.0f, 0.0f};
            for (int i = 0; i < 6; i++)
                back[i] = -change[i];
            MpGameVehicleKick(view.handle, back, back + 3, none);
            fprintf(stderr, "mp: vehicle %u had the crash it was told of: %+.1f %+.1f %+.1f m/s taken back\n", id,
                    change[0], change[1], change[2]);
        } else if (crash != nullptr) {
            float before = std::chrono::duration<float>(now - crash->when).count();
            for (int i = 0; i < 6; i++)
                crash->did[part][i] += change[i];
            for (int axis = 0; axis < 3; axis++)
                crash->lever[part][axis] += change[axis] * before;
        }
    }
    MpGameVehicleMark(view.handle);
}

// The game that decides this vehicle's crashes with `with` says what a part of one did to it (0 its first blow,
// at `time` on the server's clock; 1 the rest): that replaces what this game's own steps did to it in that part.
void TakeCrash(uint32_t id, VehicleView &view, uint32_t with, uint32_t time, int part, const float *push,
               const float *spin)
{
    Clock::time_point now = Clock::now();
    if (part != 0)
        return;
    // the crash this game had itself that it is: the nearest in time
    VehicleView::OwnCrash *crash = nullptr;
    uint32_t nearest = kCrashApartMs;
    for (auto &had : view.crashes) {
        uint32_t apart = After(had.time, time) ? had.time - time : time - had.time;
        if (had.with == with && had.time != 0 && !had.told[part] && apart <= nearest) {
            crash = &had;
            nearest = apart;
        }
    }
    float kick[3] = {push[0], push[1], push[2]};
    float turn[3] = {spin[0], spin[1], spin[2]};
    float shift[3] = {0.0f, 0.0f, 0.0f};
    if (crash != nullptr) {
        // since that crash began it moved as its own steps had it: by now it would be elsewhere
        float since = std::chrono::duration<float>(now - crash->when).count();
        float late = part == 0 ? 0.0f : std::min(since, std::chrono::duration<float>(kCrashSpan).count() / 2.0f);
        for (int axis = 0; axis < 3; axis++) {
            kick[axis] -= crash->did[part][axis];
            turn[axis] -= crash->did[part][3 + axis];
            shift[axis] = push[axis] * (since - late) - (crash->did[part][axis] * since - crash->lever[part][axis]);
        }
        float far = std::sqrt(shift[0] * shift[0] + shift[1] * shift[1] + shift[2] * shift[2]);
        if (far > kMaxCrashShift)
            for (int axis = 0; axis < 3; axis++)
                shift[axis] *= kMaxCrashShift / far;
        crash->told[part] = true;
    } else {
        // not had here yet: noted as told, for when it is (NoteOwnBlow)
        VehicleView::OwnCrash ahead = {};
        ahead.with = with;
        ahead.when = now;
        ahead.told[part] = true;
        view.crashes.push_back(ahead);
    }
    MpGameVehicleKick(view.handle, kick, turn, shift);
    MpGameVehicleMark(view.handle);
    fprintf(stderr, "mp: vehicle %u takes the crash with %u as decided, part %d (%s): speed %+.1f %+.1f %+.1f m/s of %+.1f %+.1f %+.1f, moved %.2f m\n",
            id, with, part, crash != nullptr ? "its own replaced" : "not had here", kick[0], kick[1], kick[2], push[0],
            push[1], push[2], std::sqrt(shift[0] * shift[0] + shift[1] * shift[1] + shift[2] * shift[2]));
}

// The game that decides this vehicle's crashes says how one left it: it is put there, moved on by the time the
// news took as a vehicle shown past its newest sample is (VehicleStateAt).
void TakeCrashLeft(uint32_t id, VehicleView &view, const MpPlayerEvent &event)
{
    int64_t serverTime = mp_core_client_server_time_ms(client);
    MpVehicleState own = {};
    uint16_t model = 0;
    if (serverTime < 0 || !MpGameVehicleRead(view.handle, &own, &model))
        return;
    uint32_t late = After((uint32_t)serverTime, event.time) ? (uint32_t)serverTime - event.time : 0;
    if (late > kCrashLeftMaxMs)
        return;  // too old to be where it is
    MpVehicleState left = own;
    for (int axis = 0; axis < 3; axis++) {
        left.position[axis] = event.position[axis];
        left.velocity[axis] = event.velocity[axis];
        left.turn_speed[axis] = event.spin[axis];
    }
    for (int i = 0; i < 4; i++)
        left.rotation[i] = event.rotation[i];
    std::deque<VehicleSample> one;
    one.push_back({event.time, left});
    MpVehicleState now = VehicleStateAt(one, (uint32_t)serverTime);
    // further than a crash moves a car in that time, the deciding game had it somewhere it wasn't (a car shown
    // over a bad network at speed): how it moves and turns is taken, where it is isn't
    if (Distance(now.position, own.position) > kMaxCrashLeft)
        for (int axis = 0; axis < 3; axis++)
            now.position[axis] = own.position[axis];
    MpGameVehicleSet(view.handle, &now);
    MpGameVehicleMark(view.handle);
    fprintf(stderr, "mp: vehicle %u is put where its crash with %u left it, %u ms ago: moved %.2f m, speed %+.1f %+.1f %+.1f m/s of %+.1f %+.1f %+.1f\n",
            id, event.other, late, Distance(now.position, own.position), now.velocity[0], now.velocity[1],
            now.velocity[2], own.velocity[0], own.velocity[1], own.velocity[2]);
}

// Tells the core where the vehicles this game simulates are; one the game has deleted is no longer the world's.
void SendOwnVehicles()
{
    for (auto entry = vehicles.begin(); entry != vehicles.end();) {
        VehicleView &view = entry->second;
        if (!view.owned || view.handle < 0) {
            ++entry;
            continue;
        }
        MpVehicleState state = {};
        uint16_t model = 0;
        if (MpGameVehicleRead(view.handle, &state, &model)) {
            NoteOwnBlow(entry->first, view);
            // what it tows becomes the world's too, if it isn't yet (a trailer nobody ever sat in)
            if (state.tow != 0 && vehicleIdByHandle.find((int)state.tow - 1) == vehicleIdByHandle.end())
                AskForVehicle((int)state.tow - 1);
            state.tow = TowedId(state.tow);
            mp_core_client_set_vehicle(client, entry->first, &state);
            SayDamage(entry->first, view, state);
            ++entry;
        } else {
            mp_core_client_drop_vehicle(client, entry->first);
            vehicleIdByHandle.erase(view.handle);
            entry = vehicles.erase(entry);
        }
    }
}

// What the server decided about vehicles since the last frame.
void TakeVehicleEvents()
{
    MpVehicleEvent event;
    while (mp_core_client_poll_event(client, &event)) {
        switch (event.kind) {
        case MP_VEHICLE_REGISTERED: {
            auto asked = handleByToken.find(event.token);
            if (asked == handleByToken.end())
                break;
            int handle = asked->second;
            handleByToken.erase(asked);
            tokenByHandle.erase(handle);
            MpVehicleState state = {};
            uint16_t model = 0;
            if (!MpGameVehicleRead(handle, &state, &model)) {
                mp_core_client_drop_vehicle(client, event.vehicle_id);  // deleted while the server answered
                break;
            }
            VehicleView &view = vehicles[event.vehicle_id];
            view.handle = handle;
            view.owned = true;
            view.model = model;
            vehicleIdByHandle[handle] = event.vehicle_id;
            fprintf(stderr, "mp: vehicle %u is the world's (model %u), simulated here\n", event.vehicle_id,
                    (unsigned)model);
            break;
        }
        case MP_VEHICLE_OWNED:
        case MP_VEHICLE_NOT_OWNED: {
            VehicleView &view = vehicles[event.vehicle_id];
            view.owned = event.kind == MP_VEHICLE_OWNED;
            fprintf(stderr, "mp: vehicle %u is %s\n", event.vehicle_id,
                    view.owned ? "simulated here from now on" : "no longer simulated here");
            if (view.owned) {
                view.gap = -1.0f;
                // handed a vehicle this game doesn't have yet: made where it was last heard to be
                if (view.handle < 0 && !view.samples.empty()) {
                    MpVehicleState last = view.samples.back().state;
                    last.tow = 0;
                    view.handle = MpGameVehicleCreate(view.model, &last);
                    if (view.handle >= 0)
                        vehicleIdByHandle[view.handle] = event.vehicle_id;
                }
            }
            view.samples.clear();  // what follows is its new owner's
            MpGameVehicleSetOwned(view.handle, view.owned);
            break;
        }
        case MP_VEHICLE_GONE: {
            auto found = vehicles.find(event.vehicle_id);
            // one this game made for the world goes; one of the game's own (it was registered here) stays the
            // game's
            if (found != vehicles.end() && found->second.handle >= 0 && !found->second.owned)
                MpGameVehicleRemove(found->second.handle);
            ForgetVehicle(event.vehicle_id);
            fprintf(stderr, "mp: vehicle %u is gone\n", event.vehicle_id);
            break;
        }
        case MP_VEHICLE_LOCKED:
        case MP_VEHICLE_UNLOCKED: {
            VehicleView &view = vehicles[event.vehicle_id];
            view.locked = event.kind == MP_VEHICLE_LOCKED;
            fprintf(stderr, "mp: vehicle %u is %s\n", event.vehicle_id, view.locked ? "locked" : "not locked");
            break;
        }
        case MP_SEAT_REFUSED:
            fprintf(stderr, "mp: the seat in vehicle %u isn't ours\n", event.vehicle_id);
            MpGameLocalLeaveVehicle();
            break;
        }
    }
}

// When the held player is let go, on the server's clock; -1 when it isn't about to be.
int64_t letGoAt = -1;

// What the server decided about the players' lives since the last frame, and what this game's bullets hit.
void TakePlayerEvents(int playerId)
{
    MpPlayerEvent event;
    while (mp_core_client_poll_player_event(client, &event)) {
        switch (event.kind) {
        case MP_PLAYER_SPAWN:
            fprintf(stderr, "mp: put in the world %s (%.1f, %.1f, %.1f), health %u, %u weapons\n",
                    event.placed ? "at" : "where it is, near", event.position[0], event.position[1],
                    event.position[2], (unsigned)event.health, (unsigned)event.weapon_count);
            MpGameLocalSpawn(event.placed, event.position, event.heading, event.health, event.armour,
                             event.weapons, event.ammunition, event.weapon_count);
            break;
        case MP_PLAYER_HEALTH:
            fprintf(stderr, "mp: health %u, by player %u's weapon %u\n", (unsigned)event.health, (unsigned)event.by,
                    (unsigned)event.weapon);
            {
                // the player that did it, if this game shows it: the way the hit came from
                auto found = views.find(event.by);
                MpGameLocalHealth(event.health, event.armour, event.weapon,
                                  event.by != 0 && found != views.end() ? found->second.shown : -1, event.part);
            }
            break;
        case MP_PLAYER_PROJECTILE: {
            // shown if the player that threw it is
            auto found = views.find(event.player_id);
            bool shown = found != views.end() && found->second.shown >= 0;
            fprintf(stderr, "mp: player %u threw weapon %u%s\n", (unsigned)event.player_id, (unsigned)event.weapon,
                    shown ? "" : ", not shown");
            if (shown)
                MpGameRemoteProjectile(found->second.shown, event.weapon, event.position, event.velocity);
            break;
        }
        case MP_PLAYER_BLAST: {
            auto found = views.find(event.player_id);
            if (found != views.end() && found->second.shown >= 0)
                MpGameRemoteBlast(found->second.shown, event.weapon, event.position);
            break;
        }
        case MP_PLAYER_VEHICLE_HIT: {
            // a vehicle this game simulates: damaged here, and the others see it with its next samples
            auto vehicle = vehicles.find(event.vehicle_id);
            if (vehicle == vehicles.end() || !vehicle->second.owned)
                break;
            auto found = views.find(event.player_id);
            int shooter = found != views.end() ? found->second.shown : -1;
            fprintf(stderr, "mp: vehicle %u hit by player %u's weapon %u, part %u, for %u\n",
                    (unsigned)event.vehicle_id, (unsigned)event.player_id, (unsigned)event.weapon,
                    (unsigned)event.part, (unsigned)event.damage);
            MpGameVehicleHit(vehicle->second.handle, shooter, event.weapon, event.part, event.damage, event.position);
            break;
        }
        case MP_PLAYER_VEHICLE_CRASH: {
            auto vehicle = vehicles.find(event.vehicle_id);
            if (vehicle != vehicles.end() && vehicle->second.owned && vehicle->second.handle >= 0)
                TakeCrash(event.vehicle_id, vehicle->second, event.other, event.time, event.part, event.velocity,
                          event.spin);
            if (vehicle != vehicles.end() && vehicle->second.owned && vehicle->second.handle >= 0 && event.part == 1)
                TakeCrashLeft(event.vehicle_id, vehicle->second, event);
            break;
        }
        case MP_PLAYER_MOUNT:
            fprintf(stderr, "mp: given vehicle %u at (%.1f, %.1f, %.1f)\n", (unsigned)event.model, event.position[0],
                    event.position[1], event.position[2]);
            // the one it was given before goes: no longer the world's, and nothing is remembered of its handle, which
            // the game may give to the new one
            {
                int old = MpGameMountHandle();
                auto known = vehicleIdByHandle.find(old);
                if (old >= 0 && known != vehicleIdByHandle.end()) {
                    mp_core_client_drop_vehicle(client, known->second);
                    vehicles.erase(known->second);
                    vehicleIdByHandle.erase(known);
                }
                auto asked = tokenByHandle.find(old);
                if (old >= 0 && asked != tokenByHandle.end()) {
                    handleByToken.erase(asked->second.token);
                    tokenByHandle.erase(asked);
                }
            }
            {
                uint8_t colours[2] = {event.weapon, event.part};
                MpGameLocalMount(event.model, event.position, event.heading, colours);
            }
            break;
        case MP_PLAYER_HOLD:
            if (event.placed) {
                fprintf(stderr, "mp: held\n");
                MpGameLocalHold(1);
                letGoAt = -1;
            } else {
                letGoAt = event.vehicle_id;  // on the server's clock; 0 for now
                fprintf(stderr, "mp: let go at %lld\n", (long long)letGoAt);
            }
            break;
        case MP_PLAYER_CONTROLS:
            fprintf(stderr, "mp: controls off: %u\n", (unsigned)event.part);
            controlsOff = event.part;
            MpGameControls(event.part);
            break;
        case MP_PLAYER_POPULATION:
            fprintf(stderr, "mp: population: peds %u, vehicles %u\n", (unsigned)event.placed, (unsigned)event.part);
            {
                // the vehicles the server knows, or is being told of, aren't the game's own to take away
                std::vector<int> keep;
                for (const auto &known : vehicleIdByHandle)
                    keep.push_back(known.first);
                for (const auto &asked : tokenByHandle)
                    keep.push_back(asked.first);
                MpGamePopulation(event.placed, event.part, keep.data(), (int)keep.size());
            }
            break;
        case MP_PLAYER_ACTOR:
            MpGameActor(event.part, event.model, event.position, event.heading, event.placed);
            break;
        case MP_PLAYER_CAMERA:
            fprintf(stderr, "mp: camera mode %u, at (%.1f, %.1f, %.1f), player %u, fov %.0f, over %u ms\n",
                    (unsigned)event.part, event.position[0], event.position[1], event.position[2],
                    (unsigned)event.player_id, event.heading, (unsigned)event.time);
            cameraTarget = event.part == MP_CAMERA_WATCH || event.part == MP_CAMERA_FOLLOW ? (int)event.player_id : -1;
            MpGameCamera(event.part, event.position, event.velocity, CameraSlot(), event.heading, (int)event.time);
            break;
        case MP_PLAYER_CAMERA_FADE:
            fprintf(stderr, "mp: screen fades %s over %u ms\n", event.placed ? "out" : "in", (unsigned)event.time);
            MpGameCameraFade(event.placed, (int)event.time, event.health, event.weapon, event.armour);
            break;
        case MP_PLAYER_MARK:
            fprintf(stderr, "mp: mark %u, kind %u, at (%.1f, %.1f, %.1f)\n", (unsigned)event.part,
                    (unsigned)event.weapon, event.position[0], event.position[1], event.position[2]);
            MpGameMark(event.part, event.weapon, event.position, event.velocity, event.heading);
            break;
        case MP_PLAYER_STEALTH: {
            // both are played, where this game shows them
            int slots[2] = {-1, -1};
            unsigned ids[2] = {event.player_id, event.by};
            for (int i = 0; i < 2; i++) {
                if ((int)ids[i] == playerId)
                    slots[i] = 0;
                else if (views.count(ids[i]) && views[ids[i]].shown >= 0)
                    slots[i] = views[ids[i]].shown;
            }
            fprintf(stderr, "mp: player %u knifes player %u from behind\n", ids[0], ids[1]);
            if (slots[0] >= 0 && slots[1] >= 0)
                MpGameStealth(slots[0], slots[1]);
            break;
        }
        case MP_PLAYER_DEATH:
            fprintf(stderr, "mp: player %u died, by player %u's weapon %u\n", (unsigned)event.player_id,
                    (unsigned)event.by, (unsigned)event.weapon);
            if ((int)event.player_id == playerId)
                MpGameLocalHealth(0, 0, event.weapon, -1, 0);
            MpUiKill(event.by, event.by != 0 ? names[event.by].c_str() : "", event.weapon, event.player_id,
                     names[event.player_id].c_str());
            break;
        }
    }
    // what was thrown, then where it went off, then what it hit: the server measures a blast from where it was
    int handle = -1;
    uint8_t weapon = 0, part = 0;
    float position[3], velocity[3];
    while (MpGameTakeProjectile(&weapon, position, velocity)) {
        mp_core_client_projectile(client, weapon, position, velocity);
        fprintf(stderr, "mp: threw weapon %u\n", (unsigned)weapon);
        fprintf(stderr, "mp: thrown from (%.1f, %.1f, %.1f) at (%.1f, %.1f, %.1f) a second\n", position[0],
                position[1], position[2], velocity[0], velocity[1], velocity[2]);
    }
    while (MpGameTakeBlast(&weapon, position)) {
        mp_core_client_blast(client, weapon, position);
        fprintf(stderr, "mp: weapon %u went off at (%.1f, %.1f, %.1f)\n", (unsigned)weapon, position[0], position[1],
                position[2]);
    }
    while (MpGameTakeStealth(&handle)) {
        for (auto &entry : views) {
            if (entry.second.shown == handle) {
                mp_core_client_stealth(client, entry.first);
                fprintf(stderr, "mp: knife from behind on player %u\n", (unsigned)entry.first);
            }
        }
    }
    while (MpGameTakeHit(&handle, &weapon, &part)) {
        for (auto &entry : views) {
            if (entry.second.shown == handle) {
                mp_core_client_hit(client, entry.first, weapon, part);
                fprintf(stderr, "mp: hit player %u with weapon %u\n", (unsigned)entry.first, (unsigned)weapon);
                if (part == 9)
                    fprintf(stderr, "mp: in the head\n");
                break;
            }
        }
    }
    while (MpGameTakeVehicleHit(&handle, &weapon, &part, position)) {
        auto known = vehicleIdByHandle.find(handle);
        if (known == vehicleIdByHandle.end())
            continue;
        mp_core_client_vehicle_hit(client, known->second, weapon, part, position);
        fprintf(stderr, "mp: hit vehicle %u with weapon %u, part %u\n", (unsigned)known->second, (unsigned)weapon,
                (unsigned)part);
    }
    char line[512], name[64];
    while (MpGameTakeSaid(line, sizeof(line)))
        mp_core_client_chat(client, line);
    while (MpUiTakeSent(line, sizeof(line))) {
        // a line that starts with a slash is a command, not said
        int skin = 0;
        char vehicle[32];
        if (sscanf(line, "/skin %d", &skin) == 1 && skin >= 0 && skin < 65536)
            mp_core_client_set_skin(client, (uint16_t)skin);
        else if (strncmp(line, "/skin", 5) == 0)
            MpUiSystemLine("/skin <0-299>");
        else if (sscanf(line, "/veh %31s", vehicle) == 1 || sscanf(line, "/v %31s", vehicle) == 1 ||
                 sscanf(line, "/car %31s", vehicle) == 1) {
            // a vehicle is made by the game that will simulate it, then registered with the server as any other
            if (!MpGameMakeVehicle(vehicle))
                MpUiSystemLine("/veh <400-611>, or infernus, sultan, nrg, bmx, sanchez, maverick, hydra, jetmax, "
                               "taxi, police, bus, rhino, monster, quad");
        } else  // the other commands are the server's, and so are its answers
            mp_core_client_chat(client, line);
    }
    uint16_t speaker = 0;
    while (mp_core_client_poll_chat(client, &speaker, name, sizeof(name), line, sizeof(line)))
    {
        fprintf(stderr, "mp: chat %u %s: %s\n", (unsigned)speaker, name, line);
        if (speaker == 0)  // nobody's: the server's answer to a command
            MpUiSystemLine(line);
        else
            MpUiChatLine(speaker, name, line);
    }
    while (MpGameTakeHurt(&handle, &weapon)) {
        for (auto &entry : views) {
            if (entry.second.shown == handle) {
                mp_core_client_hurt(client, entry.first, weapon);
                fprintf(stderr, "mp: hurt by player %u's weapon %u\n", (unsigned)entry.first, (unsigned)weapon);
                break;
            }
        }
    }
}

// How much of the usual pull to where its own game has it a vehicle gets this frame: none from a crash seen here
// until that game's samples are of after it (kImpactSpeed), all of it otherwise. gap is how far it is from there.
float PullStrength(uint32_t id, VehicleView &view, int64_t serverTime, float gap)
{
    Clock::time_point now = Clock::now();
    int other = -1;
    float blow = MpGameVehicleImpact(view.handle, &other);
    // a vehicle of the world's that this game simulates: the one crash both games have
    auto known = vehicleIdByHandle.find(other);
    bool withOwn = other >= 0 && known != vehicleIdByHandle.end() && vehicles[known->second].owned;
    bool first = withOwn && now - view.touched > kTouchAgain;
    if (withOwn) {
        view.touched = now;
        view.partner = other;
    }
    // this game decides the crashes of its vehicles with the ones of a higher id: what its step did to this one
    // at the first blow, and where the crash has left it kCrashSpan later
    if (view.crashOpen && now >= view.crashUntil && serverTime >= 0) {
        view.crashOpen = false;
        MpVehicleState left = {};
        uint16_t model = 0;
        if (MpGameVehicleRead(view.handle, &left, &model)) {
            view.crashTime = (uint32_t)serverTime;
            mp_core_client_vehicle_crash(client, id, view.crashWith, view.crashTime, 1, left.position, left.rotation,
                                         left.velocity, left.turn_speed);
            fprintf(stderr, "mp: crash decided for vehicle %u with %u, how it left it: at %.1f %.1f %.1f, speed %+.1f %+.1f %+.1f m/s\n",
                    id, view.crashWith, left.position[0], left.position[1], left.position[2], left.velocity[0],
                    left.velocity[1], left.velocity[2]);
        }
    }
    float change[6];
    if (serverTime >= 0 && withOwn && known->second < id && blow >= kImpactSpeed && !view.crashOpen && !ownCrashes &&
        MpGameVehicleChange(view.handle, change, change + 3)) {
        if (gap > kDecideGap) {
            fprintf(stderr, "mp: crash of vehicle %u with %u not decided here: shown %.2f m from its place\n", id,
                    known->second, gap);
        } else {
            const float none[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            view.crashOpen = true;
            view.crashUntil = now + kCrashSpan;
            view.crashWith = known->second;
            view.crashTime = (uint32_t)serverTime;
            view.heldDecided = true;
            mp_core_client_vehicle_crash(client, id, known->second, view.crashTime, 0, none, none, change, change + 3);
            fprintf(stderr, "mp: crash decided for vehicle %u with %u: speed %+.1f %+.1f %+.1f m/s, turn %+.2f %+.2f %+.2f\n",
                    id, known->second, change[0], change[1], change[2], change[3], change[4], change[5]);
        }
    }
    if (serverTime >= 0 && withOwn && (blow >= kImpactSpeed || first)) {
        if (!view.held)
            fprintf(stderr, "mp: vehicle %u crashed here (%.1f m/s): left to this game\n", id, blow);
        if (!view.held || blow > view.heldBlow) {
            view.heldBlow = blow;
            for (int axis = 0; axis < 3; axis++)
                view.heldSpeed[axis] = view.samples.back().state.velocity[axis];
        }
        view.held = true;
        view.heldPast = (uint32_t)serverTime + kHoldMarginMs;
        view.heldUntil = now + kMaxHold;
    }
    float strength = 1.0f;
    if (view.held) {
        // its own game's samples show the blow once its speed has changed by a good part of what it changed here
        const float *speed = view.samples.back().state.velocity;
        float changed = std::sqrt((speed[0] - view.heldSpeed[0]) * (speed[0] - view.heldSpeed[0]) +
                                  (speed[1] - view.heldSpeed[1]) * (speed[1] - view.heldSpeed[1]) +
                                  (speed[2] - view.heldSpeed[2]) * (speed[2] - view.heldSpeed[2]));
        bool told = changed >= std::max(kBlowShown * view.heldBlow, 0.3f);
        bool past = After(view.samples.back().time, view.heldPast);
        if (view.heldDecided) {
            // a crash this game decided: its own game first shows what it worked out itself, then is put where
            // this game says the crash left it, and only its samples of after that are where it is. The way
            // there is this game's way up and that game's way down, taken as long as this game's own two ways.
            int32_t trip = (int32_t)mp_core_client_round_trip_ms(client);
            told = false;
            past = !view.crashOpen &&
                   After(view.samples.back().time, view.crashTime + (uint32_t)std::max(trip, 0) + kDecidedMarginMs);
        }
        if (now < view.heldUntil && !told && !past) {
            strength = 0.0f;
        } else {
            view.held = false;
            view.heldDecided = false;
            view.freed = now;
            fprintf(stderr, "mp: vehicle %u is its own game's again, %.2f m from there\n", id, gap);
        }
    }
    if (!view.held && now - view.freed < kEaseIn)
        strength = std::chrono::duration<float>(now - view.freed).count() /
                   std::chrono::duration<float>(kEaseIn).count();
    // Far from where its own game has it, what it touches here isn't what it touches there: on its way back it
    // goes through this game's car instead of shoving it (kTrustGap).
    bool passing = !view.held && (gap > kTrustGap || (view.passing && gap > kNearGap));
    if (passing || view.passing) {
        int through = view.partner >= 0 ? view.partner : ownVehicleHandle;
        MpGameVehiclePass(view.handle, passing ? through : -1);
        if (passing != view.passing)
            fprintf(stderr, "mp: vehicle %u %s\n", id, passing ? "goes through this game's on its way back" : "touches again");
        view.passing = passing;
    }
    return strength;
}

// Takes in the vehicles' samples, and makes, moves and removes the ones other games simulate.
void UpdateVehicles(bool haveOwn, const MpPlayerState &own)
{
    size_t count = mp_core_client_vehicles(client, remoteVehicles.data(), remoteVehicles.size());
    for (size_t i = 0; i < count && i < remoteVehicles.size(); i++) {
        const MpRemoteVehicle &remote = remoteVehicles[i];
        VehicleView &view = vehicles[remote.id];
        if (view.owned)
            continue;
        view.model = remote.model;
        if (view.samples.empty() || After(remote.time_ms, view.samples.back().time)) {
            view.samples.push_back({remote.time_ms, remote.state});
            if (view.samples.size() > kMaxSamples)
                view.samples.pop_front();
        }
    }
    if (!haveOwn)
        return;

    int64_t serverTime = mp_core_client_server_time_ms(client);
    for (auto &entry : vehicles) {
        VehicleView &view = entry.second;
        if (view.owned || view.samples.empty())
            continue;
        uint32_t time = serverTime >= 0 ? (uint32_t)serverTime - vehicleDelayMs : view.samples.back().time;
        MpVehicleState state = VehicleStateAt(view.samples, time);
        state.tow = TowedHandle(state.tow);
        float distance = Distance(state.position, own.position);
        if (view.handle >= 0) {
            float gap = 0.0f;
            if (distance > kVehicleOutDistance) {
                MpGameVehicleRemove(view.handle);
                vehicleIdByHandle.erase(view.handle);
                view.handle = -1;
                view.gap = -1.0f;
            } else if (MpGameVehicleGap(view.handle, &state, &gap) &&
                       MpGameVehicleUpdate(view.handle, &state,
                                           TowedHere(view.handle) ? 0.0f
                                                                  : PullStrength(entry.first, view, serverTime, gap))) {
                view.gap = gap;
                MpGameVehicleMark(view.handle);
                SayDamage(entry.first, view, state);
            } else {
                vehicleIdByHandle.erase(view.handle);  // the game deleted it: made again when it can be
                view.handle = -1;
                view.gap = -1.0f;
            }
        } else if (distance < kVehicleInDistance) {
            view.handle = MpGameVehicleCreate(view.model, &state);
            if (view.handle >= 0)
                vehicleIdByHandle[view.handle] = entry.first;
        }
    }
    // stepped in the same order in every game (MpGameVehicleOrder)
    static std::vector<std::pair<uint32_t, int>> order;
    static std::vector<int> handles;
    order.clear();
    handles.clear();
    for (auto &entry : vehicles)
        if (entry.second.handle >= 0)
            order.push_back({entry.first, entry.second.handle});
    std::sort(order.begin(), order.end());
    for (auto &entry : order)
        handles.push_back(entry.second);
    MpGameVehicleOrder(handles.data(), (int)handles.size());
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
        if (views.find(remote.id) == views.end()) {
            names[remote.id] = remote.name;
            if (lastPlayerId >= 0 && Clock::now() - knownSince > std::chrono::seconds(2))
                MpUiPresence(remote.name, 1);
        }
        RemoteView &view = views[remote.id];
        view.listed = true;
        view.skin = remote.skin;
        view.collisions = remote.collisions;
        view.pose = remote.pose;
        view.hasFar = remote.has_far != 0;
        view.far[0] = remote.far[0];
        view.far[1] = remote.far[1];
        if (remote.has_state && (view.samples.empty() || After(remote.time_ms, view.samples.back().time))) {
            if (remote.state.health != view.health) {
                view.health = remote.state.health;
                fprintf(stderr, "mp: player %u has health %u\n", (unsigned)remote.id, (unsigned)remote.state.health);
            }
            bool remoteReloads = (remote.state.flags & MP_STATE_RELOADING) != 0;
            if (remoteReloads != view.reloading) {
                view.reloading = remoteReloads;
                if (remoteReloads)
                    fprintf(stderr, "mp: player %u reloads\n", (unsigned)remote.id);
            }
            uint16_t fromVehicle = MP_STATE_VEHICLE | MP_STATE_FIRING;
            bool remoteFires = (remote.state.flags & fromVehicle) == fromVehicle;
            if (remoteFires != view.firesFromVehicle) {
                view.firesFromVehicle = remoteFires;
                if (remoteFires)
                    fprintf(stderr, "mp: player %u fires from a vehicle\n", (unsigned)remote.id);
            }
            if (remote.state.armour != view.armour) {
                view.armour = remote.state.armour;
                fprintf(stderr, "mp: player %u has armour %u\n", (unsigned)remote.id, (unsigned)remote.state.armour);
            }
            view.samples.push_back({remote.time_ms, remote.state});
            if (view.samples.size() > kMaxSamples)
                view.samples.pop_front();
        }
    }
    for (auto entry = views.begin(); entry != views.end();) {
        if (!entry->second.listed) {  // the player left the server
            MpUiPresence(names[entry->first].c_str(), 0);
            HideRemote(entry->second);
            entry = views.erase(entry);
        } else {
            ++entry;
        }
    }
    if (!haveOwn)
        return;

    for (auto &entry : vehicles)
        entry.second.driven = false;
    int64_t serverTime = mp_core_client_server_time_ms(client);
    size_t shown = ShownCount();
    for (auto &entry : views) {
        RemoteView &view = entry.second;
        if (view.samples.empty())
            continue;
        uint32_t time = serverTime >= 0 ? (uint32_t)serverTime - kInterpolationDelayMs : view.samples.back().time;
        MpPlayerState state = StateAt(view.samples, time);
        float distance = Distance(state.position, own.position);
        // the vehicle it stands on, as this game has it
        if (view.shown >= 0) {
            auto under = (state.flags & MP_STATE_SURF) ? vehicles.find(state.surf_vehicle) : vehicles.end();
            MpGameRemoteSurf(view.shown, under != vehicles.end() ? under->second.handle : -1);
        }
        // the vehicle it's in or getting into, as this game has it
        int vehicle = -1;
        if (state.flags & (MP_STATE_VEHICLE | MP_STATE_ENTERING)) {
            auto found = vehicles.find(state.vehicle_id);
            if (found != vehicles.end()) {
                vehicle = found->second.handle;
                if ((state.flags & MP_STATE_VEHICLE) && state.seat == 0)
                    found->second.driven = true;
            }
        }
        // a player in a vehicle this game shows is shown as far as the vehicle is: a car seen driving with nobody
        // at its wheel has no commands either, and trails its real place
        bool seated = (state.flags & MP_STATE_VEHICLE) && vehicle >= 0;
        float streamIn = seated ? kVehicleInDistance : kStreamInDistance;
        float streamOut = seated ? kVehicleOutDistance : kStreamOutDistance;
        if (view.shown >= 0) {
            if (distance > streamOut) {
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
                } else {
                    view.gap = -1.0f;
                }
                if (!MpGameRemoteUpdate(view.shown, &state, vehicle)) {
                    view.shown = -1;  // the game deleted it: made again below when it can be
                    shown--;
                }
            }
        } else if (distance < streamIn && shown < kMaxShown) {
            view.shown = MpGameRemoteCreate(&state);
            shown += view.shown >= 0;
            if (view.shown >= 0)
                MpGameRemoteName(view.shown, entry.first, names[entry.first].c_str());
            view.skinShown = 0;  // made as the story's player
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
        else if (command == "lock")  // locks the doors of the vehicle the player drives, or unlocks them
            ToggleLock();
        else if (command.compare(0, 5, "mark ") == 0)
            fprintf(stderr, "mp: mark %s\n", command.c_str() + 5);
        else if (command.compare(0, 5, "film ") == 0)
            filmRate = atoi(command.c_str() + 5);
        else if (command.compare(0, 4, "key ") == 0) {
            // a key pressed and let go, as the window says it to the display scripts
            MpClientKey(command.c_str() + 4, 1, 0);
            MpClientKey(command.c_str() + 4, 0, 0);
        } else if (command.compare(0, 6, "click ") == 0) {
            // a left click there, in the game's pixels
            int x = 0, y = 0;
            if (sscanf(command.c_str() + 6, "%d %d", &x, &y) == 2) {
                MpClientMouse(x, y);
                MpClientMouseButton(0, 1);
                MpClientMouseButton(0, 0);
            }
        }
        else if (!MpGameTestCommand(command.c_str()))
            fprintf(stderr, "mp: script: not done: %s\n", command.c_str());
    }
    // filming: a "shot" for each of the computer clock's <rate> moments a second, named by the moment, so that two
    // games' films can be set side by side frame for frame
    if (filmRate > 0) {
        long long moment = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count() *
                           filmRate / 1000;
        if (moment != filmed) {
            filmed = moment;
            MpGameTestCommand(("shot f" + std::to_string(moment)).c_str());
        }
    }
}

}  // namespace

void MpClientStart(void)
{
    if (const char *path = getenv("GTASA_MP_SCRIPT"))
        LoadScript(path);
    if (const char *every = getenv("GTASA_MP_REPORT_MS"))
        reportInterval = std::chrono::milliseconds(atoi(every) > 0 ? atoi(every) : 5000);
    trace = getenv("GTASA_MP_TRACE") != nullptr;
    if (const char *delay = getenv("GTASA_MP_VEHICLE_DELAY_MS"))
        vehicleDelayMs = (uint32_t)atoi(delay);
    // $GTASA_MP_LOG: a file for what the module says (a Windows game has no console to say it in)
    if (const char *log = getenv("GTASA_MP_LOG")) {
        if (freopen(log, "w", stderr) != nullptr)
            setvbuf(stderr, nullptr, _IONBF, 0);
    }
    const char *server = getenv("GTASA_MP_SERVER");
    if (server == nullptr || server[0] == '\0') {
        fprintf(stderr, "mp: no server ($GTASA_MP_SERVER): single player\n");
        return;
    }
    const char *name = getenv("GTASA_MP_NAME");
    // who the player is to a server: a key kept in its own folder, or where $GTASA_MP_IDENTITY says (a launcher's)
    std::string identity;
    if (const char *given = getenv("GTASA_MP_IDENTITY"))
        identity = given;
    else if (const char *folder = MpGameUserFolder())
        identity = std::string(folder) + "/sao-identity.key";
    client = identity.empty() ? mp_core_client_new(server, name != nullptr ? name : "Player")
                              : mp_core_client_new_as(server, name != nullptr ? name : "Player", identity.c_str());
    if (client == nullptr) {
        fprintf(stderr, "mp: can't open a connection to %s\n", server);
        return;
    }
    fprintf(stderr, "mp: connecting to %s\n", server);
    lastReport = Clock::now();
    // the interface's fonts: beside the sources, or where $GTASA_MP_ASSETS says
    const char *assets = getenv("GTASA_MP_ASSETS");
    if (!MpUiStart(assets != nullptr ? assets : MP_ASSETS_DIR))
        fprintf(stderr, "mp: no fonts in %s: no chat on the screen\n", assets != nullptr ? assets : MP_ASSETS_DIR);
}

// Asks the server to lock the vehicle the local player drives for everybody else, or to unlock it. No key does
// this: who locks what, and how, is a gamemode's to say; this is a test script's `lock`, on a server that lets a
// driver's game ask ($SAO_DRIVER_LOCKS).
namespace {
void ToggleLock()
{
    if (!ownDriving)
        return;
    for (auto &entry : vehicles) {
        VehicleView &view = entry.second;
        if (view.handle != ownVehicleHandle || view.handle < 0)
            continue;
        view.lockedHere = !view.lockedHere;
        mp_core_client_lock_vehicle(client, entry.first, view.lockedHere ? 1 : 0);
        fprintf(stderr, "mp: asks for vehicle %u to be %s\n", (unsigned)entry.first,
                view.lockedHere ? "locked" : "unlocked");
    }
}
}  // namespace

int MpClientKeyDown(int key)
{
    if (client == nullptr)
        return 0;
    if (key == MP_KEY_PASSENGER) {
        // a letter like the others while a line is typed; otherwise the game keeps the key too
        if (MpUiTyping())
            return MpUiKeyDown(MP_KEY_OTHER);
        if (!(controlsOff & MP_CONTROL_ENTER_VEHICLE))
            MpGameEnterAsPassenger();
        return 0;
    }
    return MpUiKeyDown(key);
}

void MpClientKeyUp(int key)
{
    MpUiKeyUp(key);
}

void MpClientTyped(const char *text)
{
    if (!MpUiTyping() && MpScriptFocused())
        MpScriptTyped(text);  // a script's menu has the keyboard: its own field of text
    else
        MpUiTyped(text);
}

// The keyboard and the mouse aren't the game's: a line is typed in the chat, or a script's menu is open.
int MpClientTyping(void)
{
    return MpUiTyping() || MpScriptFocused();
}

int MpClientKey(const char *name, int down, int repeat)
{
    // what is typed in the chat is the chat's alone: a script doesn't read a line being written
    if (client == nullptr || MpUiTyping())
        return 0;
    int had = MpScriptFocused();
    MpScriptKey(name, down, repeat);
    // the key that closes a menu isn't the game's either
    return had || MpScriptFocused();
}

void MpClientMouse(int x, int y)
{
    MpScriptMouse(x, y);
}

void MpClientMouseButton(int button, int down)
{
    if (client != nullptr && MpScriptFocused())
        MpScriptClick(button, down);
}

void MpClientWheel(int notches)
{
    if (client != nullptr && MpScriptFocused())
        MpScriptWheel(notches);
}

int MpClientPointing(void)
{
    return client != nullptr && MpScriptFocused();
}

// $GTASA_MP_TRACE: every frame, where this game has what it simulates ("has") and where it shows what the other
// games simulate ("shows"), with the computer's clock: the bench sets one game's "shows" against the other's "has"
// (mp/bench/bench.py), which is the gap a player would see, the network's delay included.
void Trace(int playerId, const MpPlayerState &own)
{
    long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
    const char *in = own.flags & MP_STATE_VEHICLE ? "car" : own.flags & MP_STATE_ENTERING ? "door" : MpGameLocalBody();
    static std::string ownBody;
    if (ownBody != in) {
        ownBody = in;
        fprintf(stderr, "mp: body has p%d %lld %s\n", playerId, ms, in);
    }
    fprintf(stderr, "mp: has p%d %lld %.3f %.3f %.3f %s\n", playerId, ms, own.position[0], own.position[1],
            own.position[2], in);
    if (own.flags & MP_STATE_AIMING)
        fprintf(stderr, "mp: aims p%d %lld %.2f %.2f %.2f %s\n", playerId, ms, own.aim[0], own.aim[1], own.aim[2],
                own.flags & MP_STATE_FIRING ? "firing" : "held");
    for (auto &entry : views) {
        float place[3];
        if (entry.second.shown >= 0 && MpGameRemotePlace(entry.second.shown, place)) {
            fprintf(stderr, "mp: shows p%u %lld %.3f %.3f %.3f\n", (unsigned)entry.first, ms, place[0], place[1],
                    place[2]);
            static std::map<uint32_t, std::string> bodies;
            const char *body = MpGameRemoteBody(entry.second.shown);
            if (bodies[entry.first] != body) {
                bodies[entry.first] = body;
                fprintf(stderr, "mp: body shows p%u %lld %s\n", (unsigned)entry.first, ms, body);
            }
        }
    }
    for (auto &entry : vehicles) {
        MpVehicleState state = {};
        uint16_t model = 0;
        if (entry.second.handle < 0 || !MpGameVehicleRead(entry.second.handle, &state, &model))
            continue;
        fprintf(stderr, "mp: %s v%u %lld %.3f %.3f %.3f %s\n", entry.second.owned ? "has" : "shows",
                (unsigned)entry.first, ms, state.position[0], state.position[1], state.position[2],
                entry.second.driven || entry.second.owned ? "car" : "empty");
        // and which way it points, on the ground, in degrees
        const float *q = state.rotation;
        fprintf(stderr, "mp: yaw %s v%u %lld %.2f\n", entry.second.owned ? "has" : "shows", (unsigned)entry.first, ms,
                std::atan2(2.0f * (q[3] * q[2] + q[0] * q[1]), 1.0f - 2.0f * (q[1] * q[1] + q[2] * q[2])) * 57.29578f);
        // and how it is tilted: its nose up (a wheelie) and leant to its right (a bike in a bend), in degrees
        float noseUp = 2.0f * (q[1] * q[2] + q[3] * q[0]), rightUp = 2.0f * (q[0] * q[2] - q[3] * q[1]);
        fprintf(stderr, "mp: tilt %s v%u %lld %.2f %.2f\n", entry.second.owned ? "has" : "shows", (unsigned)entry.first,
                ms, std::asin(std::max(-1.0f, std::min(1.0f, noseUp))) * 57.29578f,
                -std::asin(std::max(-1.0f, std::min(1.0f, rightUp))) * 57.29578f);
        // and its moving parts (MpGameVehicleParts), the vehicle it tows by the server's id
        float parts[MP_VEHICLE_PARTS];
        MpGameVehicleParts(entry.second.handle, parts);
        int towed = (int)parts[6];
        auto found = towed >= 0 ? vehicleIdByHandle.find(towed) : vehicleIdByHandle.end();
        fprintf(stderr, "mp: parts %s v%u %lld %.3f %.3f %.0f %.3f %.3f %.0f %u\n", entry.second.owned ? "has" : "shows",
                (unsigned)entry.first, ms, parts[0], parts[1], parts[2], parts[3], parts[4], parts[5],
                found != vehicleIdByHandle.end() ? (unsigned)found->second : 0u);
    }
}

void MpClientFrame(void)
{
    static bool saidFirst = false;
    if (!saidFirst) {
        saidFirst = true;
        fprintf(stderr, "mp: the game's first frame\n");
    }
    RunScript();
    if (client == nullptr)
        return;

    // The player joins the world once its game is being played: the server puts it in the world at its first
    // state, and a game still in its opening would take it away again.
    static bool joined = false;
    if (!joined)
        joined = script.empty() ? MpGameInPlay() != 0 : scriptPlaying;
    MpPlayerState own = {};
    int ownVehicle = -1;
    bool haveOwn = joined && MpGameLocalPlayer(&own, &ownVehicle) != 0;
    ownVehicleHandle = haveOwn ? ownVehicle : -1;
    ownDriving = haveOwn && (own.flags & MP_STATE_VEHICLE) && own.seat == 0;
    // the doors of the vehicles this game has, as the server has them for this player
    for (auto &entry : vehicles) {
        if (entry.second.handle >= 0)
            MpGameVehicleLock(entry.second.handle, entry.second.locked);
    }
    if (haveOwn) {
        NameOwnVehicle(own, ownVehicle);
        // stood on a vehicle of the world: which, and where on it
        float onIt[3];
        int under = MpGameLocalSurf(onIt);
        if (under >= 0 && !(own.flags & MP_STATE_VEHICLE)) {
            for (auto &entry : vehicles) {
                if (entry.second.handle == under) {
                    own.flags |= MP_STATE_SURF;
                    static uint32_t saidUnder = 0;
                    if (saidUnder != entry.first) {
                        saidUnder = entry.first;
                        fprintf(stderr, "mp: stands on vehicle %u\n", (unsigned)entry.first);
                    }
                    own.surf_vehicle = entry.first;
                    memcpy(own.surf_offset, onIt, sizeof(onIt));
                }
            }
        }
        mp_core_client_set_state(client, &own);
    }
    // what the local player is to vehicles, said when it changes
    static uint32_t saidVehicle = 0;
    static unsigned saidFlags = 0, saidSeat = 0;
    unsigned vehicleFlags = own.flags & (MP_STATE_VEHICLE | MP_STATE_ENTERING);
    if (haveOwn && (vehicleFlags != saidFlags || (vehicleFlags && (own.vehicle_id != saidVehicle || own.seat != saidSeat)))) {
        saidFlags = vehicleFlags;
        saidVehicle = own.vehicle_id;
        saidSeat = own.seat;
        if (vehicleFlags == 0)
            fprintf(stderr, "mp: own player on foot\n");
        else
            fprintf(stderr, "mp: own player %s vehicle %u, seat %u\n",
                    vehicleFlags & MP_STATE_VEHICLE ? "sat in" : "getting into", own.vehicle_id, (unsigned)own.seat);
    }
    SendOwnVehicles();
    mp_core_client_update(client);
    TakeVehicleEvents();

    int status = mp_core_client_status(client);
    MpGameSetOnline(status == MP_STATUS_CONNECTED);
    TakePlayerEvents(mp_core_client_player_id(client));
    // held, until the moment the server said: the same for every game, whatever its ping
    if (letGoAt >= 0) {
        int64_t clock = mp_core_client_server_time_ms(client);
        if (letGoAt == 0 || (clock >= 0 && (uint32_t)((uint32_t)clock - (uint32_t)letGoAt) < 0x80000000u)) {
            fprintf(stderr, "mp: let go, the server's clock at %lld\n", (long long)clock);
            MpGameLocalHold(0);
            letGoAt = -1;
        }
    }
    MpGameHoldFrame();
    MpGamePopulationFrame();
    MpGameActorsFrame();
    // how vehicles drive and where the player looks from, as the gamemode says
    {
        uint16_t model = 0;
        uint8_t ids[MP_HANDLING_FIELDS];
        uint32_t values[MP_HANDLING_FIELDS];
        size_t count = 0;
        while (mp_core_client_poll_handling(client, &model, ids, values, MP_HANDLING_FIELDS, &count)) {
            fprintf(stderr, "mp: handling of %u: %u fields\n", (unsigned)model, (unsigned)count);
            MpGameHandling(model, ids, values, (int)count);
        }
    }
    MpGameHandlingFrame();
    if (cameraTarget >= 0)
        MpGameCameraTarget(CameraSlot());
    MpGameCameraFrame();
    // the gamemode's display scripts: what the server sent of them, and what they may read
    {
        static char data[300 * 1024];
        char name[64];
        int32_t kind = 0;
        size_t length = 0;
        while (mp_core_client_poll_script(client, &kind, name, sizeof(name), data, sizeof(data), &length)) {
            if (kind == 0) {
                MpScriptReset();
                MpUiImagesClear();
            } else if (kind == 1 && length >= 8 && memcmp(data, "SAOI", 4) == 0) {
                // an image, not a script: its width and height, then its pixels
                const unsigned char *bytes = (const unsigned char *)data;
                int width = bytes[4] | bytes[5] << 8, height = bytes[6] | bytes[7] << 8;
                if ((size_t)width * height * 4 + 8 == length)
                    MpUiImage(name, bytes + 8, width, height);
            } else if (kind == 1)
                MpScriptLoad(name, data, length);
            else
                MpScriptTell(name, data, length);
        }
        ShowGhosts();
        // what the scripts say to the gamemode
        char said[1024];
        while (MpScriptTakeSent(name, sizeof(name), said, sizeof(said)))
            mp_core_client_signal(client, name, (const uint8_t *)said, strlen(said));
        if (haveOwn)
            MpScriptSetPlayer(own.position, own.velocity, own.heading, (own.flags & MP_STATE_VEHICLE) != 0,
                              own.health, own.armour);
        MpScriptSetClock((double)mp_core_client_server_time_ms(client));
        MpGameScriptEffects();
    }
    // the local player's health and weapon, said when they change
    static int saidHealth = -1, saidWeapon = -1;
    if (haveOwn && status == MP_STATUS_CONNECTED && (own.health != saidHealth || own.weapon != saidWeapon)) {
        saidHealth = own.health;
        saidWeapon = own.weapon;
        fprintf(stderr, "mp: own health %u, weapon %u\n", (unsigned)own.health, (unsigned)own.weapon);
    }
    static int saidArmour = -1, saidFight = 0;
    if (haveOwn && status == MP_STATUS_CONNECTED && own.armour != saidArmour) {
        saidArmour = own.armour;
        fprintf(stderr, "mp: own armour %u\n", (unsigned)own.armour);
    }
    static bool saidReloading = false;
    bool reloading = haveOwn && (own.flags & MP_STATE_RELOADING) != 0;
    if (status == MP_STATUS_CONNECTED && reloading != saidReloading) {
        saidReloading = reloading;
        if (reloading)
            fprintf(stderr, "mp: own reload\n");
    }
    static bool saidFiresFromVehicle = false;
    uint16_t fromVehicle = MP_STATE_VEHICLE | MP_STATE_FIRING;
    bool firesFromVehicle = haveOwn && (own.flags & fromVehicle) == fromVehicle;
    if (status == MP_STATUS_CONNECTED && firesFromVehicle != saidFiresFromVehicle) {
        saidFiresFromVehicle = firesFromVehicle;
        if (firesFromVehicle)
            fprintf(stderr, "mp: own fire from a vehicle\n");
    }
    int fight = haveOwn && (own.flags & MP_STATE_FIGHTING) ? 1 + own.strike : 0;
    if (status == MP_STATUS_CONNECTED && fight != saidFight) {
        saidFight = fight;
        if (fight != 0)
            fprintf(stderr, "mp: own fight command %u, strike %u\n", (unsigned)own.fight, (unsigned)own.strike);
    }
    if (status != lastStatus) {
        lastStatus = status;
        fprintf(stderr, "mp: %s\n", StatusName(status));
    }
    int playerId = mp_core_client_player_id(client);
    if (playerId != lastPlayerId) {
        lastPlayerId = playerId;
        fprintf(stderr, "mp: this is player %d\n", playerId);
        if (playerId >= 0) {
            const char *name = getenv("GTASA_MP_NAME");
            names[(uint16_t)playerId] = name != nullptr ? name : "Player";
            knownSince = Clock::now();
            if (const char *skin = getenv("GTASA_MP_SKIN"))
                mp_core_client_set_skin(client, (uint16_t)atoi(skin));
        }
    }

    // the vehicles before the players, which are sat in them
    UpdateVehicles(haveOwn, own);
    size_t count = mp_core_client_remotes(client, remotes.data(), remotes.size());
    UpdateRemotes(count, haveOwn, own);
    size_t shown = ShownCount();
    if (count != lastRemoteCount || shown != lastShownCount) {
        lastRemoteCount = count;
        lastShownCount = shown;
        fprintf(stderr, "mp: %zu other player%s, %zu shown\n", count, count == 1 ? "" : "s", shown);
    }

    // the world's clock and weather, as the server says
    uint8_t hour = 0, minute = 0, weather = 0;
    if (mp_core_client_take_world(client, &hour, &minute, &weather)) {
        static int said = -1;
        if (said != weather) {
            said = weather;
            fprintf(stderr, "mp: the world is at %02u:%02u, weather %u\n", (unsigned)hour, (unsigned)minute,
                    (unsigned)weather);
        }
        MpGameSetWorld(hour, minute, weather);
    }
    // what the players are at, as the server says; and what the local one ended by itself
    if (haveOwn) {
        MpPose pose;
        mp_core_client_own_pose(client, &pose);
        MpGamePose(0, &pose);
        if (MpGameTakePoseEnded())
            mp_core_client_end_pose(client);
    }
    // the other players on the radar: where the game shows them, or where the server last said
    static std::vector<MpBlip> blips;
    blips.clear();
    for (auto &entry : views) {
        RemoteView &view = entry.second;
        MpBlip blip = {entry.first, {0.0f, 0.0f, own.position[2]}};
        if (view.shown >= 0) {
            MpGamePose(view.shown, &view.pose);
            if (!MpGameRemotePlace(view.shown, blip.position))
                continue;
        } else if (!view.samples.empty()) {
            memcpy(blip.position, view.samples.back().state.position, sizeof(blip.position));
        } else if (view.hasFar) {
            blip.position[0] = view.far[0];
            blip.position[1] = view.far[1];
        } else {
            continue;
        }
        blips.push_back(blip);
    }
    if (haveOwn)
        MpGameBlips(blips.data(), (int)blips.size());
    // what the players look like, as the server says
    static int ownSkin = 0;
    int skin = mp_core_client_own_skin(client);
    if (haveOwn && skin != ownSkin) {
        ownSkin = skin;
        MpGameLocalSkin((uint16_t)skin);
        fprintf(stderr, "mp: looks like model %d\n", skin);
    }
    // what they go through, as the server says: the same pairs in every game
    if (haveOwn)
        MpGameCollisions(0, mp_core_client_own_collisions(client));
    for (auto &entry : views)
        if (entry.second.shown >= 0)
            MpGameCollisions(entry.second.shown, entry.second.collisions);
    for (auto &entry : views) {
        RemoteView &view = entry.second;
        if (view.shown >= 0 && view.skin != view.skinShown) {
            view.skinShown = view.skin;
            MpGameRemoteSkin(view.shown, (uint16_t)view.skin);
            fprintf(stderr, "mp: player %u looks like model %d\n", (unsigned)entry.first, view.skin);
        }
    }
    // the scores, asked for each second while they're shown
    if (MpUiScoresShown() && playerId >= 0) {
        static Clock::time_point asked;
        static std::vector<MpScore> rows(64);
        static std::vector<MpUiScore> lines(64);
        if (Clock::now() - asked >= std::chrono::seconds(1)) {
            asked = Clock::now();
            mp_core_client_ask_scores(client);
        }
        uint16_t total = 0;
        size_t written = mp_core_client_scores(client, rows.data(), rows.size(), &total);
        for (size_t i = 0; i < written; i++)
            lines[i] = {rows[i].id, rows[i].name, rows[i].kills, rows[i].deaths, rows[i].ping_ms};
        MpUiSetScores(lines.data(), (int)written, total, (unsigned)playerId);
        static uint16_t said = 0xffff;
        if (written > 0 && total != said) {
            said = total;
            fprintf(stderr, "mp: scores: %u on, first %s with %u kills\n", (unsigned)total, rows[0].name,
                    (unsigned)rows[0].kills);
        }
    }

    if (trace && status == MP_STATUS_CONNECTED && haveOwn && playerId >= 0)
        Trace(playerId, own);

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
                    theirs.move_amount > 0 ? "moving" : "still",
                    theirs.flags & MP_STATE_SPRINT ? ", sprinting" : "", theirs.flags & MP_STATE_DUCK ? ", ducked" : "",
                    theirs.flags & MP_STATE_JUMP ? ", jumping" : "", theirs.flags & MP_STATE_BODY ? ", body" : "");
        }
        // and each vehicle another game simulates
        size_t owned = 0, here = 0;
        for (auto &entry : vehicles) {
            const VehicleView &view = entry.second;
            owned += view.owned;
            here += view.handle >= 0;
            if (view.owned || view.handle < 0 || view.gap < 0.0f)
                continue;
            fprintf(stderr, "mp: gap %u %.2f vehicle, %s\n", (unsigned)entry.first, view.gap,
                    view.driven ? "driven" : "nobody at the wheel");
        }
        fprintf(stderr, "mp: %zu vehicles known, %zu in this game, %zu simulated here\n", vehicles.size(), here, owned);
    }
}

void MpClientStop(void)
{
    if (client == nullptr)
        return;
    for (auto &entry : views)
        HideRemote(entry.second);
    views.clear();
    MpGameSetOnline(0);
    for (auto &entry : ghosts)
        MpGameGhostRemove(entry.first);
    ghosts.clear();
    const float nowhere[3] = {0.0f, 0.0f, 0.0f};
    MpGameActor(-1, 0, nowhere, 0.0f, 0);
    MpGameCollisions(0, 0);
    MpGameHandling(-1, NULL, NULL, 0);
    MpGameHandlingFrame();
    cameraTarget = -1;
    MpGameCamera(MP_CAMERA_OWN, nowhere, nowhere, -1, 0.0f, 0);
    MpGameCameraFade(0, 0, 0, 0, 0);
    // the vehicles made here for the world go with the connection; the game's own stay
    for (auto &entry : vehicles) {
        if (entry.second.handle >= 0 && !entry.second.owned)
            MpGameVehicleRemove(entry.second.handle);
    }
    vehicles.clear();
    vehicleIdByHandle.clear();
    tokenByHandle.clear();
    handleByToken.clear();
    mp_core_client_free(client);
    client = nullptr;
    fprintf(stderr, "mp: disconnected\n");
}
