// The client module's reads of the game and what it does to it (game_bridge.h). Compiled with the game's own
// options, as it includes the game's headers; everything else of the module is plain C++17 that never sees them.
#include "game_bridge.h"

#include "Animation/CutsceneMgr.h"
#include "Control/cheat.h"
#include "Core/Camera.h"
#include "Core/General.h"
#include "Core/Pad.h"
#include "Core/Pools.h"
#include "Core/Timer.h"
#include "Core/World.h"
#include "Core/player.h"
#include "Maths/Maths.h"
#include "ModelInfo/ModelInfo.h"
#include "ModelInfo/VehicleModelInfo.h"
#include "Peds/PedGroup.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Renderer/Streaming.h"
#include "Task/TaskCar.h"
#include "Task/TaskCarAccessories.h"
#include "Task/TaskCarUtils.h"
#include "Task/TaskPlayer.h"
#include "Task/TaskTypes.h"
#include "Vehicles/Automobile.h"
#include "Vehicles/Bike.h"
#include "Vehicles/Bmx.h"
#include "Vehicles/Boat.h"
#include "Vehicles/Heli.h"
#include "Vehicles/MonsterTruck.h"
#include "Vehicles/Planes.h"
#include "Vehicles/QuadBike.h"
#include "Vehicles/Vehicle.h"
#include "skeleton/skeleton.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

// A remote player and vehicles, by the player's slot: on foot, getting into one (the game's own task plays it),
// sat in one, or getting out.
enum RemoteStage { STAGE_FOOT, STAGE_ENTERING, STAGE_SEATED, STAGE_LEAVING };
static RemoteStage remoteStage[WORLD_MAX_PLAYERS];
static int remoteVehicle[WORLD_MAX_PLAYERS];  // the vehicle's handle, or -1
static int remoteSeat[WORLD_MAX_PLAYERS];
static uint32 remoteStageSince[WORLD_MAX_PLAYERS];
// getting in or out that takes longer than this is cut short: the player is put where its own game has it
static const uint32 kEnterMs = 6000;
static const uint32 kLeaveMs = 3000;
// a vehicle further than this from where its own game has it is put there
static const float kVehicleJumpDistance = 8.0f;
static const float kStickFull = 128.0f;
static const float kSteerFull = 127.0f;

// Whether a vehicle of this class is one the world has. A train runs on its track and a trailer is towed: they
// need more than a place and an orientation, and aren't synchronised yet.
static bool IsDrivableClass(int32 vehicleClass)
{
    switch (vehicleClass) {
    case VEHICLE_TYPE_CAR:
    case VEHICLE_TYPE_MONSTERTRUCK:
    case VEHICLE_TYPE_QUADBIKE:
    case VEHICLE_TYPE_HELI:
    case VEHICLE_TYPE_PLANE:
    case VEHICLE_TYPE_BIKE:
    case VEHICLE_TYPE_BMX:
    case VEHICLE_TYPE_BOAT:
        return true;
    }
    return false;
}

// An orientation as (x, y, z, w), from a matrix's right, forward and up and back: the two are each other's
// inverse, which is all the wire needs.
static void RotationOf(const CMatrix &matrix, float *rotation)
{
    const CVector &right = matrix.GetRight();
    const CVector &forward = matrix.GetForward();
    const CVector &up = matrix.GetUp();
    float trace = right.x + forward.y + up.z;
    float x, y, z, w;
    if (trace > 0.0f) {
        float scale = CMaths::Sqrt(trace + 1.0f) * 2.0f;
        w = 0.25f * scale;
        x = (forward.z - up.y) / scale;
        y = (up.x - right.z) / scale;
        z = (right.y - forward.x) / scale;
    } else if (right.x > forward.y && right.x > up.z) {
        float scale = CMaths::Sqrt(1.0f + right.x - forward.y - up.z) * 2.0f;
        w = (forward.z - up.y) / scale;
        x = 0.25f * scale;
        y = (forward.x + right.y) / scale;
        z = (up.x + right.z) / scale;
    } else if (forward.y > up.z) {
        float scale = CMaths::Sqrt(1.0f + forward.y - right.x - up.z) * 2.0f;
        w = (up.x - right.z) / scale;
        x = (forward.x + right.y) / scale;
        y = 0.25f * scale;
        z = (up.y + forward.z) / scale;
    } else {
        float scale = CMaths::Sqrt(1.0f + up.z - right.x - forward.y) * 2.0f;
        w = (right.y - forward.x) / scale;
        x = (up.x + right.z) / scale;
        y = (up.y + forward.z) / scale;
        z = 0.25f * scale;
    }
    rotation[0] = x;
    rotation[1] = y;
    rotation[2] = z;
    rotation[3] = w;
}

static void SetRotation(CMatrix &matrix, const float *rotation)
{
    float x = rotation[0], y = rotation[1], z = rotation[2], w = rotation[3];
    float length = CMaths::Sqrt(x * x + y * y + z * z + w * w);
    if (length < 0.001f)
        return;
    x /= length;
    y /= length;
    z /= length;
    w /= length;
    matrix.GetRight() = CVector(1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + z * w), 2.0f * (x * z - y * w));
    matrix.GetForward() = CVector(2.0f * (x * y - z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + x * w));
    matrix.GetUp() = CVector(2.0f * (x * z + y * w), 2.0f * (y * z - x * w), 1.0f - 2.0f * (x * x + y * y));
}

static bool IsJumping(CPed *ped)
{
    return ped->GetPedIntelligence()->FindTaskByType(CTaskTypes::TASK_COMPLEX_JUMP) != NULL;
}

// A vehicle's handle is the pool's: it stops naming the vehicle when the game deletes it.
static CVehicle *VehicleAt(int handle)
{
    return handle < 0 ? NULL : CPools::GetVehiclePool().GetAt(handle);
}

// 0 for the driver's, 1 and up for the passengers', -1 if the ped isn't sat in it
static int SeatOf(CVehicle *vehicle, CPed *ped)
{
    if (vehicle->pDriver == ped)
        return 0;
    for (int i = 0; i < vehicle->m_nMaxPassengers; i++) {
        if (vehicle->pPassengers[i] == ped)
            return i + 1;
    }
    return -1;
}

int MpGameLocalPlayer(MpPlayerState *state, int *vehicleHandle)
{
    *vehicleHandle = -1;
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
    // Sat in a vehicle: which seat, and where the vehicle is (the vehicle itself is sent apart, by the game that
    // simulates it). At the wheel, the driving commands.
    CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
    int seat = vehicle != NULL && IsDrivableClass(vehicle->GetVehicleType()) ? SeatOf(vehicle, ped) : -1;
    if (seat >= 0) {
        const CVector &place = vehicle->GetPosition();
        const CVector &moving = vehicle->GetMoveSpeed();
        state->position[0] = place.x;
        state->position[1] = place.y;
        state->position[2] = place.z;
        state->velocity[0] = moving.x * kStepsPerSecond;
        state->velocity[1] = moving.y * kStepsPerSecond;
        state->velocity[2] = moving.z * kStepsPerSecond;
        state->seat = (uint8_t)seat;
        if (seat == 0) {
            // the steering as the vehicle has it, smoothed from the stick or the mouse; the pedals as the pad has
            // them
            float steer = CMaths::Max(-1.0f, CMaths::Min(1.0f, vehicle->GetSteer()));
            state->steer = (int8_t)(steer * kSteerFull);
            if (pad != NULL) {
                int accelerate = pad->GetAccelerate();
                int brake = pad->GetBrake();
                state->gas = (uint8_t)(accelerate < 0 ? 0 : accelerate > 255 ? 255 : accelerate);
                state->brake = (uint8_t)(brake < 0 ? 0 : brake > 255 ? 255 : brake);
                if (pad->GetHandBrake())
                    state->flags |= MP_STATE_HANDBRAKE;
            }
        }
        state->flags |= MP_STATE_VEHICLE;
        // getting out: said from the moment it starts, as the game only has the player out of the vehicle when
        // it's done, and the others play it as it happens
        if (ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_LEAVE_CAR) != NULL) {
            state->flags |= MP_STATE_LEAVING;
            state->flags &= ~MP_STATE_HANDBRAKE;
            state->gas = 0;
            state->brake = 0;
        }
        *vehicleHandle = CPools::GetVehiclePool().GetIndex(vehicle);
    } else if (!ped->m_nPedFlags.bInVehicle) {
        // Getting into one, from the walk to its door on: the seat is asked for from here.
        CTask *task = ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_ENTER_CAR_AS_DRIVER);
        CVehicle *target = task != NULL ? ((CTaskComplexEnterCar *)task)->GetTargetVehicle() : NULL;
        if (target != NULL && IsDrivableClass(target->GetVehicleType())) {
            state->seat = 0;
            state->flags |= MP_STATE_ENTERING;
            *vehicleHandle = CPools::GetVehiclePool().GetIndex(target);
        }
    }
    return 1;
}

void MpGameLocalLeaveVehicle(void)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL)
        return;
    CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
    ped->GetPedIntelligence()->FlushImmediately(false);  // an entering under way stops there
    if (vehicle != NULL && ped->m_nPedFlags.bInVehicle) {
        CTaskSimpleCarSetPedOut task(vehicle, CCarEnterExit::ComputeTargetDoorToExit(*vehicle, *ped), false);
        task.SetIsWarpingPedOutOfCar();
        task.ProcessPed(ped);
    }
    ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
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

// The driving commands on the slot's pad, as the keys of pad mode 0 that CVehicle::ProcessControlInputs reads:
// the left stick, cross to accelerate, square to brake, R1 for the handbrake.
static void SetDrivingCommands(int slot, CVehicle *vehicle, const MpPlayerState *state)
{
    CPad *pad = CPad::GetPad(slot);
    pad->OldState = pad->NewState;
    pad->NewState.Clear();
    float steer = state->steer / kSteerFull;
    // the vehicle smooths its steering towards the stick: given both, it has its own game's steering at once
    vehicle->SetSteer(steer);
    pad->NewState.LeftStickX = (int16)(-steer * kStickFull);
    pad->NewState.ButtonCross = state->gas;
    pad->NewState.ButtonSquare = state->brake;
    if (state->flags & MP_STATE_HANDBRAKE)
        pad->NewState.RightShoulder1 = kButtonDown;
}

static void Place(CPlayerPed *ped, const MpPlayerState *state);

static void PlaceVehicle(CVehicle *vehicle, const MpVehicleState *state)
{
    SetRotation(vehicle->GetMatrix(), state->rotation);
    vehicle->SetPosition(CVector(state->position[0], state->position[1], state->position[2]));
    vehicle->SetMoveSpeed(CVector(state->velocity[0], state->velocity[1], state->velocity[2]) / kStepsPerSecond);
    vehicle->SetTurnSpeed(CVector(state->turn_speed[0], state->turn_speed[1], state->turn_speed[2]) / kStepsPerSecond);
}

int MpGameVehicleRead(int handle, MpVehicleState *state, uint16_t *model)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return 0;
    const CVector &place = vehicle->GetPosition();
    const CVector &moving = vehicle->GetMoveSpeed();
    const CVector &turning = vehicle->GetTurnSpeed();
    state->position[0] = place.x;
    state->position[1] = place.y;
    state->position[2] = place.z;
    state->velocity[0] = moving.x * kStepsPerSecond;
    state->velocity[1] = moving.y * kStepsPerSecond;
    state->velocity[2] = moving.z * kStepsPerSecond;
    state->turn_speed[0] = turning.x * kStepsPerSecond;
    state->turn_speed[1] = turning.y * kStepsPerSecond;
    state->turn_speed[2] = turning.z * kStepsPerSecond;
    RotationOf(vehicle->GetMatrix(), state->rotation);
    *model = (uint16_t)vehicle->GetModelIndex();
    return 1;
}

void MpGameVehicleSetOwned(int handle, int owned)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    // Nothing in this game damages a vehicle another game simulates: its damage is that game's to report, and
    // comes with its synchronisation.
    bool proof = !owned;
    vehicle->m_nPhysicalFlags.bNotDamagedByBullets = proof;
    vehicle->m_nPhysicalFlags.bNotDamagedByFlames = proof;
    vehicle->m_nPhysicalFlags.bNotDamagedByCollisions = proof;
    vehicle->m_nPhysicalFlags.bNotDamagedByMelee = proof;
    vehicle->m_nPhysicalFlags.bIgnoresExplosions = proof;
}

// Made as the vehicle cheats make one (Control/cheat.cpp).
int MpGameVehicleCreate(uint16_t modelNumber, const MpVehicleState *state)
{
    int32 model = modelNumber;
    CBaseModelInfo *info = CModelInfo::GetModelInfo(model);
    if (info == NULL || info->GetModelType() != MI_TYPE_VEHICLE)
        return -1;
    int32 vehicleClass = ((CVehicleModelInfo *)info)->GetVehicleClass();
    if (!IsDrivableClass(vehicleClass) || CPools::GetVehiclePool().GetNoOfFreeSpaces() < 8)  // room left for the game's own
        return -1;

    uint32 flags = CStreaming::GetModelFlags(model);
    CStreaming::RequestModel(model, STRFLAG_DONTDELETE);
    CStreaming::LoadAllRequestedModels(false);
    if (!CStreaming::HasModelLoaded(model))
        return -1;
    if (!(flags & STRFLAG_DONTDELETE)) {
        CStreaming::SetModelIsDeletable(model);
        CStreaming::SetModelTxdIsDeletable(model);
    }

    CVehicle *vehicle = NULL;
    switch (vehicleClass) {
    case VEHICLE_TYPE_MONSTERTRUCK:
        vehicle = new CMonsterTruck(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_QUADBIKE:
        vehicle = new CQuadBike(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_HELI:
        vehicle = new CHeli(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_PLANE:
        vehicle = new CPlane(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_BIKE:
        vehicle = new CBike(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_BMX:
        vehicle = new CBmx(model, MISSION_VEHICLE);
        break;
    case VEHICLE_TYPE_BOAT:
        vehicle = new CBoat(model, MISSION_VEHICLE);
        break;
    default:
        vehicle = new CAutomobile(model, MISSION_VEHICLE, true);
        break;
    }
    if (vehicle == NULL)
        return -1;

    PlaceVehicle(vehicle, state);
    vehicle->SetStatus(STATUS_ABANDONED);
    vehicle->SetCarDoorLocks(CARLOCK_UNLOCKED);
    vehicle->m_nVehicleFlags.bHasBeenOwnedByPlayer = true;  // or sitting a player in it is a car theft
    CWorld::Add(vehicle);
    int handle = CPools::GetVehiclePool().GetIndex(vehicle);
    MpGameVehicleSetOwned(handle, 0);
    return handle;
}

// Closes a share of the gap to where its own game has it: its place and its orientation, and how it moves and
// turns, so that what's left to close doesn't grow back.
int MpGameVehicleUpdate(int handle, const MpVehicleState *state)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return 0;
    CVector target(state->position[0], state->position[1], state->position[2]);
    CVector gap = target - vehicle->GetPosition();
    if (gap.Magnitude() > kVehicleJumpDistance) {
        PlaceVehicle(vehicle, state);
        return 1;
    }
    float share = kCorrectionRate * CTimer::GetTimeStep() / kStepsPerSecond;
    if (share > 1.0f)
        share = 1.0f;

    float rotation[4];
    RotationOf(vehicle->GetMatrix(), rotation);
    float along = rotation[0] * state->rotation[0] + rotation[1] * state->rotation[1] +
                  rotation[2] * state->rotation[2] + rotation[3] * state->rotation[3];
    float side = along < 0.0f ? -1.0f : 1.0f;  // the same orientation has two signs: the nearer one
    for (int i = 0; i < 4; i++)
        rotation[i] += (side * state->rotation[i] - rotation[i]) * share;
    CVector place = vehicle->GetPosition() + gap * share;
    SetRotation(vehicle->GetMatrix(), rotation);
    vehicle->SetPosition(place);

    CVector moving = CVector(state->velocity[0], state->velocity[1], state->velocity[2]) / kStepsPerSecond;
    CVector turning = CVector(state->turn_speed[0], state->turn_speed[1], state->turn_speed[2]) / kStepsPerSecond;
    vehicle->SetMoveSpeed(vehicle->GetMoveSpeed() + (moving - vehicle->GetMoveSpeed()) * share);
    vehicle->SetTurnSpeed(vehicle->GetTurnSpeed() + (turning - vehicle->GetTurnSpeed()) * share);
    return 1;
}

int MpGameVehicleGap(int handle, const MpVehicleState *state, float *gap)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return 0;
    *gap = (CVector(state->position[0], state->position[1], state->position[2]) - vehicle->GetPosition()).Magnitude2D();
    return 1;
}

// Out of the vehicle at once, as the script's warps do, and on foot again.
static void WarpOut(CPed *ped, CVehicle *vehicle)
{
    ped->GetPedIntelligence()->FlushImmediately(false);
    if (ped->m_nPedFlags.bInVehicle) {
        CTaskSimpleCarSetPedOut task(vehicle, CCarEnterExit::ComputeTargetDoorToExit(*vehicle, *ped), false);
        task.SetIsWarpingPedOutOfCar();
        task.ProcessPed(ped);
    }
    if (ped->IsPlayer())
        ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
}

void MpGameVehicleRemove(int handle)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    // whoever is in it is put out first: the players, this game's or the others'
    if (vehicle->pDriver != NULL)
        WarpOut(vehicle->pDriver, vehicle);
    for (int i = 0; i < vehicle->m_nMaxPassengers; i++) {
        if (vehicle->pPassengers[i] != NULL)
            WarpOut(vehicle->pPassengers[i], vehicle);
    }
    for (int slot = MP_FIRST_REMOTE_PLAYER; slot < WORLD_MAX_PLAYERS; slot++) {
        if (remoteVehicle[slot] == handle) {
            if (remoteStage[slot] == STAGE_ENTERING && CWorld::Players[slot].pPed != NULL)
                WarpOut(CWorld::Players[slot].pPed, vehicle);
            remoteStage[slot] = STAGE_FOOT;
            remoteVehicle[slot] = -1;
        }
    }
    CWorld::Remove(vehicle);
    CWorld::RemoveReferencesToDeletedObject(vehicle);
    delete vehicle;
}

// Sits the remote player in the seat at once, as the script's WARP_CHAR_INTO_CAR and its passenger form do
// (Control/script4.cpp, script6.cpp).
static void WarpIn(CPlayerPed *ped, CVehicle *vehicle, int seat)
{
    if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL)
        WarpOut(ped, ped->m_pMyVehicle);
    ped->GetPedIntelligence()->FlushImmediately(false);
    if (seat == 0) {
        CTaskSimpleCarSetPedInAsDriver task(vehicle, NULL);
        task.SetIsWarpingPedIntoCar();
        task.ProcessPed(ped);
    } else {
        int door = CCarEnterExit::ComputeTargetDoorToEnterAsPassenger(*vehicle, seat - 1);
        CTaskSimpleCarSetPedInAsPassenger task(vehicle, door, NULL);
        task.SetIsWarpingPedIntoCar();
        task.ProcessPed(ped);
    }
}

static void SetStage(int slot, RemoteStage stage, int vehicleHandle, int seat)
{
    remoteStage[slot] = stage;
    remoteVehicle[slot] = vehicleHandle;
    remoteSeat[slot] = seat;
    remoteStageSince[slot] = CTimer::GetTimeInMilliseconds();
}

// Keeps the remote player where its state says it is about vehicles: sat in one, getting into one or on foot.
// Getting in and out are the game's own tasks, so they're animated as the local player's are; one that takes too
// long, or that the game can't play (the seat is taken here, the door is blocked), is cut short. Says whether the
// player is on foot and to be moved as such.
static bool UpdateSeat(int slot, CPlayerPed *ped, const MpPlayerState *state, int vehicleHandle)
{
    uint32 now = CTimer::GetTimeInMilliseconds();
    CVehicle *vehicle = VehicleAt(vehicleHandle);
    bool sat = ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL;
    CPad *pad = CPad::GetPad(slot);

    // the vehicle it was in or getting into is gone from this game
    if (remoteStage[slot] != STAGE_FOOT && VehicleAt(remoteVehicle[slot]) == NULL) {
        if (!sat)
            ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
        SetStage(slot, STAGE_FOOT, -1, 0);
    }

    // getting out, in its own game: played here from now, not when it's done there
    if ((state->flags & MP_STATE_VEHICLE) && (state->flags & MP_STATE_LEAVING) && vehicle != NULL &&
        (remoteStage[slot] == STAGE_SEATED || remoteStage[slot] == STAGE_LEAVING)) {
        if (remoteStage[slot] == STAGE_SEATED && sat) {
            CVehicle *leaving = ped->m_pMyVehicle;
            if (leaving->pDriver == ped)
                leaving->SetCarDoorLocks(CARLOCK_UNLOCKED);
            ped->GetPedIntelligence()->AddTaskPrimaryMaybeInGroup(new CTaskComplexLeaveCar(leaving, 0, 0, true, false),
                                                                  false);
            SetStage(slot, STAGE_LEAVING, CPools::GetVehiclePool().GetIndex(leaving), 0);
        }
        pad->OldState = pad->NewState;
        pad->NewState.Clear();
        return false;
    }

    if ((state->flags & MP_STATE_VEHICLE) && vehicle != NULL) {
        int seat = state->seat;
        if (seat > vehicle->m_nMaxPassengers)
            seat = vehicle->m_nMaxPassengers;  // a seat this model doesn't have here
        bool there = sat && ped->m_pMyVehicle == vehicle && SeatOf(vehicle, ped) == seat;
        if (!there) {
            // still getting in by the game's task: let it finish
            if (remoteStage[slot] == STAGE_ENTERING && remoteVehicle[slot] == vehicleHandle &&
                now - remoteStageSince[slot] < kEnterMs) {
                pad->OldState = pad->NewState;
                pad->NewState.Clear();
                return false;
            }
            WarpIn(ped, vehicle, seat);
        }
        if (remoteStage[slot] != STAGE_SEATED || remoteVehicle[slot] != vehicleHandle)
            SetStage(slot, STAGE_SEATED, vehicleHandle, seat);
        if (seat == 0) {
            SetDrivingCommands(slot, vehicle, state);
            // nobody in this game takes the wheel from it: the seat is the server's to give
            vehicle->SetCarDoorLocks(CARLOCK_LOCKED);
        } else {
            pad->OldState = pad->NewState;
            pad->NewState.Clear();
        }
        return false;
    }

    if ((state->flags & MP_STATE_ENTERING) && vehicle != NULL && !sat) {
        if (remoteStage[slot] != STAGE_ENTERING || remoteVehicle[slot] != vehicleHandle) {
            ped->GetPedIntelligence()->FlushImmediately(false);
            ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
            CTask *task = state->seat == 0
                              ? (CTask *)new CTaskComplexEnterCarAsDriver(vehicle)
                              : (CTask *)new CTaskComplexEnterCarAsPassenger(vehicle, state->seat - 1, false);
            ped->GetPedIntelligence()->AddTaskPrimaryMaybeInGroup(task, false);
            SetStage(slot, STAGE_ENTERING, vehicleHandle, state->seat);
        }
        pad->OldState = pad->NewState;
        pad->NewState.Clear();
        return false;
    }

    // on foot, in its own game
    if (sat) {
        CVehicle *leaving = ped->m_pMyVehicle;
        if (remoteStage[slot] != STAGE_LEAVING) {
            if (leaving->pDriver == ped)
                leaving->SetCarDoorLocks(CARLOCK_UNLOCKED);
            ped->GetPedIntelligence()->AddTaskPrimaryMaybeInGroup(new CTaskComplexLeaveCar(leaving, 0, 0, true, false),
                                                                  false);
            SetStage(slot, STAGE_LEAVING, CPools::GetVehiclePool().GetIndex(leaving), 0);
        } else if (now - remoteStageSince[slot] > kLeaveMs) {
            WarpOut(ped, leaving);
            Place(ped, state);
            SetStage(slot, STAGE_FOOT, -1, 0);
            return true;
        }
        pad->OldState = pad->NewState;
        pad->NewState.Clear();
        return false;
    }
    if (remoteStage[slot] == STAGE_ENTERING) {
        // it gave up getting in
        ped->GetPedIntelligence()->FlushImmediately(false);
        ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
        SetStage(slot, STAGE_FOOT, -1, 0);
    } else if (remoteStage[slot] == STAGE_LEAVING) {
        // out of the seat: the rest of getting out (closing the door) plays before it's moved again
        if (ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_LEAVE_CAR) != NULL &&
            now - remoteStageSince[slot] < kLeaveMs) {
            pad->OldState = pad->NewState;
            pad->NewState.Clear();
            return false;
        }
        SetStage(slot, STAGE_FOOT, -1, 0);
    } else if (remoteStage[slot] == STAGE_SEATED) {
        SetStage(slot, STAGE_FOOT, -1, 0);
    }
    return true;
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
    remoteStage[slot] = STAGE_FOOT;
    remoteVehicle[slot] = -1;
    remoteSeat[slot] = 0;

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

int MpGameRemoteUpdate(int slot, const MpPlayerState *state, int vehicleHandle)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return 0;
    if (!UpdateSeat(slot, ped, state, vehicleHandle))
        return 1;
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
    if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL) {
        if (ped->m_pMyVehicle->pDriver == ped)
            ped->m_pMyVehicle->SetCarDoorLocks(CARLOCK_UNLOCKED);
        WarpOut(ped, ped->m_pMyVehicle);
    } else {
        ped->GetPedIntelligence()->FlushImmediately(false);
    }
    remoteStage[slot] = STAGE_FOOT;
    remoteVehicle[slot] = -1;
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
    if (remoteStage[slot] != STAGE_FOOT)
        return 0;  // in a vehicle or between the two: the vehicle's gap is the measure
    *gap = (CVector(state->position[0], state->position[1], state->position[2]) - ped->GetPosition()).Magnitude2D();
    return 1;
}

int MpGameRemotePlace(int slot, float *position)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return 0;
    const CVector &place = ped->GetPosition();
    position[0] = place.x;
    position[1] = place.y;
    position[2] = place.z;
    return 1;
}

// ---- test scripts ($GTASA_MP_SCRIPT, client.cpp): what a script does to the game ----

#if defined(MP_SCREENSHOTS)
void PortRequestScreenshot(const char *path);  // port/linux/platform/platform.h
#endif

struct PadField {
    const char *name;
    int16 CControllerState::*field;
};
static const PadField padFields[] = {
    {"LeftStickX", &CControllerState::LeftStickX},       {"LeftStickY", &CControllerState::LeftStickY},
    {"RightStickX", &CControllerState::RightStickX},     {"RightStickY", &CControllerState::RightStickY},
    {"LeftShoulder1", &CControllerState::LeftShoulder1}, {"LeftShoulder2", &CControllerState::LeftShoulder2},
    {"RightShoulder1", &CControllerState::RightShoulder1}, {"RightShoulder2", &CControllerState::RightShoulder2},
    {"ButtonSquare", &CControllerState::ButtonSquare},   {"ButtonTriangle", &CControllerState::ButtonTriangle},
    {"ButtonCross", &CControllerState::ButtonCross},     {"ButtonCircle", &CControllerState::ButtonCircle},
    {"ShockButtonL", &CControllerState::ShockButtonL},   {"ShockButtonR", &CControllerState::ShockButtonR},
};
static const int kPadFields = sizeof(padFields) / sizeof(padFields[0]);
static bool padHeld[kPadFields];
static int16 padValue[kPadFields];
static bool padPressCross;

extern "C" void MpGamePadHook(CControllerState *state);

// Called by CPad::UpdatePads once the local pad has its frame's state: a script's held values take the place of the
// keyboard's and the controller's.
void MpGamePadHook(CControllerState *state)
{
    for (int i = 0; i < kPadFields; i++)
        if (padHeld[i])
            state->*(padFields[i].field) = padValue[i];
    if (padPressCross) {
        state->ButtonCross = kButtonDown;
        padPressCross = false;
    }
}

int MpGameInPlay(void)
{
    return FindPlayerPed() != NULL && !CCutsceneMgr::IsCutsceneRunning() &&
           CPad::GetPad(0)->DisablePlayerControls == 0 && !TheCamera.GetFading();
}

int MpGameCutsceneRunning(void)
{
    return CCutsceneMgr::IsCutsceneRunning() ? 1 : 0;
}

void MpGameSkipCutscene(void)
{
    padPressCross = true;  // the cutscene's skip button, for one frame (CCutsceneMgr::IsCutsceneSkipButtonBeingPressed)
}

int MpGameTestCommand(const char *line)
{
    char name[32];
    int value;
    float x, y, z, heading;
    CPlayerPed *ped = FindPlayerPed();

    if (sscanf(line, "pad %31s %d", name, &value) == 2) {
        for (int i = 0; i < kPadFields; i++) {
            if (strcmp(name, padFields[i].name) == 0) {
                padHeld[i] = true;
                padValue[i] = (int16)value;
                return 1;
            }
        }
        return 0;
    }
    if (strncmp(line, "pad release", 11) == 0) {  // back to the keyboard's and the controller's
        for (int i = 0; i < kPadFields; i++)
            padHeld[i] = false;
        return 1;
    }
    if (sscanf(line, "shot %31s", name) == 1) {
#if defined(MP_SCREENSHOTS)
        // <the run's folder>/<the player's name>-<name>.ppm, the next frame drawn
        const char *run = getenv("GTASA_MP_RUN");
        const char *player = getenv("GTASA_MP_NAME");
        char path[512];
        snprintf(path, sizeof(path), "%s/%s-%s.ppm", run ? run : ".", player ? player : "player", name);
        PortRequestScreenshot(path);
#endif
        return 1;  // with no window there is nothing to draw: not an error
    }
    if (strncmp(line, "quit", 4) == 0) {
        RsGlobal.quit = TRUE;
        return 1;
    }
    if (ped == NULL)
        return 0;
    if (sscanf(line, "warp %f %f %f %f", &x, &y, &z, &heading) == 4) {
        CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
        if (vehicle != NULL) {
            vehicle->Teleport(CVector(x, y, z), false);
            vehicle->SetHeading(heading);
        } else {
            ped->Teleport(CVector(x, y, z), false);
            ped->SetHeading(heading);
            ped->SetCurrentHeading(heading);
            ped->SetDesiredHeading(heading);
        }
        TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
        return 1;
    }
    if (strncmp(line, "passenger", 9) == 0) {
        // into the nearest vehicle's first free passenger seat, as the script's WARP_CHAR_INTO_CAR_AS_PASSENGER
        CVehicle *nearest = NULL;
        float nearestDistance = 30.0f;
        for (int i = 0; i < CPools::GetVehiclePool().GetSize(); i++) {
            CVehicle *vehicle = CPools::GetVehiclePool().GetSlot(i);
            if (vehicle == NULL || vehicle == ped->m_pMyVehicle)
                continue;
            float distance = (vehicle->GetPosition() - ped->GetPosition()).Magnitude();
            if (distance < nearestDistance) {
                nearestDistance = distance;
                nearest = vehicle;
            }
        }
        if (nearest == NULL)
            return 0;
        for (int seat = 0; seat < nearest->m_nMaxPassengers; seat++) {
            if (nearest->pPassengers[seat] == NULL) {
                ped->GetPedIntelligence()->FlushImmediately(false);
                CTaskSimpleCarSetPedInAsPassenger task(
                    nearest, CCarEnterExit::ComputeTargetDoorToEnterAsPassenger(*nearest, seat), NULL);
                task.SetIsWarpingPedIntoCar();
                task.ProcessPed(ped);
                return 1;
            }
        }
        return 0;
    }
    if (sscanf(line, "car %d", &value) == 1) {
        // a vehicle in front of the player, as the vehicle cheats make one, and the player sat in it as the script's
        // WARP_CHAR_INTO_CAR does (Control/script4.cpp)
        CVehicle *vehicle = CCheat::VehicleCheat(value);
        if (vehicle == NULL)
            return 0;
        ped->GetPedIntelligence()->FlushImmediately(false);
        CTaskSimpleCarSetPedInAsDriver task(vehicle, NULL);
        task.SetIsWarpingPedIntoCar();
        task.ProcessPed(ped);
        return 1;
    }
    return 0;
}
