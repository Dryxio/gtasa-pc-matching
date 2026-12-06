// The client module's reads of the game and what it does to it (game_bridge.h). Compiled with the game's own
// options, as it includes the game's headers; everything else of the module is plain C++17 that never sees them.
#include "game_bridge.h"

#include "Core/Camera.h"
#include "Core/General.h"
#include "Core/Pad.h"
#include "Core/Pools.h"
#include "Core/Timer.h"
#include "Core/World.h"
#include "Core/player.h"
#include "Maths/Maths.h"
#include "Peds/PedGroup.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Task/TaskPlayer.h"
#include "Task/TaskTypes.h"

// the game moves things by m_vecMoveSpeed each step of 1/50 s (CTimer's unit): a second's is 50 of them
static const float kStepsPerSecond = 50.0f;
// Further than this from where its own game has it, a remote player is put there in one go; nearer, it's drawn
// there, closing the gap at kCorrectionRate of it a second. Start values, to be set by measuring
// (mp/docs/architecture.md, the measurement plan).
static const float kJumpDistance = 3.0f;
static const float kCorrectionRate = 8.0f;
// below this the gap is left alone: the two games' animation never agrees to the centimetre
static const float kCorrectionDeadZone = 0.05f;
// a height gap is the ground's business (stairs, slopes, a jump) until it's this large
static const float kHeightDeadZone = 1.0f;
// a pad button's full value
static const int16 kButtonDown = 255;
// A command that is a key press in the game (duck, jump) is pressed again at most this often while the remote
// player's state hasn't caught up with its own game's.
static const uint32 kPressAgainMs = 400;

// a group for each remote slot (Peds/PedGroup.h's literal): the build fails here if the two drift apart
typedef char MpGroupsMatchSlots[CPedGroups::MAX_NUM_GROUPS == 8 + MP_MAX_REMOTE_PLAYERS ? 1 : -1];

static uint32 lastDuckPress[WORLD_MAX_PLAYERS];
static uint32 lastJumpPress[WORLD_MAX_PLAYERS];

static bool IsJumping(CPed *ped)
{
    return ped->GetPedIntelligence()->FindTaskByType(CTaskTypes::TASK_COMPLEX_JUMP) != NULL;
}

int MpGameLocalPlayer(MpPlayerState *state)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL)
        return 0;
    const CVector &position = ped->GetPosition();
    const CVector &speed = ped->GetMoveSpeed();
    state->position[0] = position.x;
    state->position[1] = position.y;
    state->position[2] = position.z;
    state->velocity[0] = speed.x * kStepsPerSecond;
    state->velocity[1] = speed.y * kStepsPerSecond;
    state->velocity[2] = speed.z * kStepsPerSecond;
    state->heading = ped->GetCurrentHeading();

    // The commands, as CTaskSimplePlayerOnFoot::PlayerControlZelda reads them: the stick, turned by the camera into
    // a heading in the world, and how far it's pushed (the walk key holds it to a walk).
    state->move_heading = state->heading;
    state->move_amount = 0;
    state->flags = 0;
    CPad *pad = ped->GetPadFromPlayer();
    if (pad != NULL && !ped->m_nPedFlags.bInVehicle) {
        float stickX = pad->GetPedWalkLeftRight();
        float stickY = pad->GetPedWalkUpDown();
        float amount = CMaths::Sqrt(stickX * stickX + stickY * stickY);
        if (pad->GetPedWalk() && amount > PLAYER_STICK_PER_MOVE_BLEND)
            amount = PLAYER_STICK_PER_MOVE_BLEND;
        if (amount > MP_MOVE_AMOUNT_FULL)
            amount = MP_MOVE_AMOUNT_FULL;
        if (amount > 0.0f) {
            state->move_heading = CGeneral::LimitRadianAngle(
                CGeneral::GetRadianAngleBetweenPoints(0.0f, 0.0f, -stickX, stickY) - TheCamera.Orientation);
            state->move_amount = (uint16_t)amount;
        }
        // states, not key presses: what the player's character is doing
        if (ped->GetMoveState() == PEDMOVE_SPRINT)
            state->flags |= MP_STATE_SPRINT;
        if (ped->m_nPedFlags.bIsDucking)
            state->flags |= MP_STATE_DUCK;
        if (IsJumping(ped))
            state->flags |= MP_STATE_JUMP;
    }
    return 1;
}

static CPlayerPed *RemotePed(int slot)
{
    if (slot < MP_FIRST_REMOTE_PLAYER || slot >= WORLD_MAX_PLAYERS)
        return NULL;
    return CWorld::Players[slot].pPed;
}

// Puts the remote player's commands on its slot's pad, as the keys of pad mode 0 that
// CTaskSimplePlayerOnFoot reads (Core/Pad.cpp): the left stick, cross to sprint, L3 to duck, square to jump.
static void SetCommands(int slot, CPlayerPed *ped, const MpPlayerState *state)
{
    CPad *pad = CPad::GetPad(slot);
    pad->OldState = pad->NewState;
    pad->NewState.Clear();

    // the stick that steers to move_heading with the view's orientation at 0 (CPlayerPed::GetViewOrientation):
    // PlayerControlZelda's GetRadianAngleBetweenPoints(0, 0, -x, y) is atan2(-x, -y)
    float amount = (float)state->move_amount;
    pad->NewState.LeftStickX = (int16)(-amount * CMaths::Sin(state->move_heading));
    pad->NewState.LeftStickY = (int16)(-amount * CMaths::Cos(state->move_heading));
    if (state->flags & MP_STATE_SPRINT)
        pad->NewState.ButtonCross = kButtonDown;  // held: CPlayerPed::ControlButtonSprint takes it as the decision

    // Duck and jump are key presses in the game. The key is pressed when the remote player isn't doing what its own
    // game says it is, so a lost datagram or a press the game refused is made up for.
    uint32 now = CTimer::GetTimeInMilliseconds();
    bool wantsDuck = (state->flags & MP_STATE_DUCK) != 0;
    if (wantsDuck != (ped->m_nPedFlags.bIsDucking != 0) && now - lastDuckPress[slot] > kPressAgainMs) {
        pad->OldState.ShockButtonL = 0;
        pad->NewState.ShockButtonL = kButtonDown;
        lastDuckPress[slot] = now;
    }
    if ((state->flags & MP_STATE_JUMP) && !IsJumping(ped) && !ped->m_nPedFlags.bIsInTheAir &&
        now - lastJumpPress[slot] > kPressAgainMs) {
        pad->OldState.ButtonSquare = 0;
        pad->NewState.ButtonSquare = kButtonDown;
        lastJumpPress[slot] = now;
    }

    // standing still, it faces where its own game has it facing
    if (state->move_amount == 0)
        ped->SetDesiredHeading(state->heading);
}

static void Place(CPlayerPed *ped, const MpPlayerState *state)
{
    ped->SetPosition(CVector(state->position[0], state->position[1], state->position[2]));
    ped->SetHeading(state->heading);
    ped->SetCurrentHeading(state->heading);
    ped->SetDesiredHeading(state->heading);
    ped->SetMoveSpeed(0.0f, 0.0f, 0.0f);
    ped->SetTurnSpeed(0.0f, 0.0f, 0.0f);
}

// A remote player is a player of the game: a CPlayerPed in a slot of its own, made as the script's CREATE_PLAYER
// makes one (Control/script.cpp), with the on-foot task that reads its pad.
int MpGameRemoteCreate(const MpPlayerState *state)
{
    int slot = -1;
    for (int i = MP_FIRST_REMOTE_PLAYER; i < WORLD_MAX_PLAYERS; i++) {
        if (CWorld::Players[i].pPed == NULL) {
            slot = i;
            break;
        }
    }
    if (slot < 0 || CPools::GetPedPool().GetNoOfFreeSpaces() < 8)  // room left for the game's own
        return -1;

    CPad *pad = CPad::GetPad(slot);
    pad->NewState.Clear();
    pad->OldState.Clear();
    lastDuckPress[slot] = 0;
    lastJumpPress[slot] = 0;

    CPlayerPed::SetupPlayerPed(slot);
    CPlayerPed *ped = CWorld::Players[slot].pPed;
    if (ped == NULL)
        return -1;
    ped->GetPlayerData()->m_bMpRemote = true;
    ped->SetCharCreatedBy(MISSION_CHAR);
    CPlayerPed::DeactivatePlayerPed(slot);
    Place(ped, state);
    CPlayerPed::ReactivatePlayerPed(slot);
    ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);

    // Nothing in this game hurts it: its health is the server's to decide (mp/docs/security.md), and comes with
    // its synchronisation.
    ped->m_nPhysicalFlags.bNotDamagedByBullets = true;
    ped->m_nPhysicalFlags.bNotDamagedByFlames = true;
    ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
    ped->m_nPhysicalFlags.bNotDamagedByMelee = true;
    ped->m_nPhysicalFlags.bIgnoresExplosions = true;
    return slot;
}

int MpGameRemoteUpdate(int slot, const MpPlayerState *state)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return 0;
    SetCommands(slot, ped, state);

    // The commands move it as the game moves a player; this closes what gap is left to where its own game has it.
    CVector gap = CVector(state->position[0], state->position[1], state->position[2]) - ped->GetPosition();
    if (CMaths::Abs(gap.z) < kHeightDeadZone)
        gap.z = 0.0f;
    float distance = gap.Magnitude();
    if (distance > kJumpDistance) {
        ped->Teleport(CVector(state->position[0], state->position[1], state->position[2]), false);
        Place(ped, state);
    } else if (distance > kCorrectionDeadZone) {
        float seconds = CTimer::GetTimeStep() / kStepsPerSecond;
        float share = kCorrectionRate * seconds;
        if (share > 1.0f)
            share = 1.0f;
        ped->SetPosition(ped->GetPosition() + gap * share);
    }
    return 1;
}

void MpGameRemoteRemove(int slot)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return;
    CPlayerPed::RemovePlayerPed(slot);
    CWorld::Players[slot].PlayerPedData.m_bMpRemote = false;
    CPad::GetPad(slot)->NewState.Clear();
    CPad::GetPad(slot)->OldState.Clear();
}

int MpGameRemoteGap(int slot, const MpPlayerState *state, float *gap)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return 0;
    *gap = (CVector(state->position[0], state->position[1], state->position[2]) - ped->GetPosition()).Magnitude2D();
    return 1;
}

int MpGameRemoteWhere(int slot, float position[3], int *visible)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return 0;
    position[0] = ped->GetPosition().x;
    position[1] = ped->GetPosition().y;
    position[2] = ped->GetPosition().z;
    *visible = ped->GetIsVisible() ? 1 : 0;
    return 1;
}
