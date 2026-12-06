// The client module's reads of the game and what it does to it (game_bridge.h). Compiled with the game's own
// options, as it includes the game's headers; everything else of the module is plain C++17 that never sees them.
#include "game_bridge.h"

#include "Control/script.h"
#include "Core/Pools.h"
#include "Core/World.h"
#include "Core/player.h"
#include "Peds/CivilianPed.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PlayerPed.h"
#include "Peds/copped.h"
#include "Peds/population.h"
#include "Renderer/Streaming.h"
#include "Task/TaskBasic.h"

// the game moves things by m_vecMoveSpeed each step of 1/50 s (CTimer's unit): a second's is 50 of them
static const float kStepsPerSecond = 50.0f;
// What a puppet looks like for now: a Grove Street member (fam1). A remote player's own model comes with the
// player's State (mp/docs/sync-inventory.md, 2).
static const int kPuppetModel = 105;
// further than this from where it should be, a puppet is put there in one go
static const float kPuppetJump = 5.0f;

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
    state->flags = 0;
    return 1;
}

static void PlacePuppet(CPed *ped, const MpPlayerState *state)
{
    ped->SetPosition(CVector(state->position[0], state->position[1], state->position[2]));
    ped->SetHeading(state->heading);
    ped->SetCurrentHeading(state->heading);
    ped->SetDesiredHeading(state->heading);
    // it goes where it's told, not where the game's physics would take it
    ped->SetMoveSpeed(0.0f, 0.0f, 0.0f);
    ped->SetTurnSpeed(0.0f, 0.0f, 0.0f);
}

// As the script's CREATE_CHAR makes a ped (Control/script.cpp): a civilian that stands still for ever, kept by the
// game as a mission ped, so the population never removes it.
int MpGamePuppetCreate(const MpPlayerState *state)
{
    if (!CStreaming::HasModelLoaded(kPuppetModel)) {
        CStreaming::RequestModel(kPuppetModel, STRFLAG_DONTDELETE);
        return -1;
    }
    if (CPools::GetPedPool().GetNoOfFreeSpaces() < 8)  // room left for the game's own
        return -1;

    CPed *ped = new CCivilianPed(PEDTYPE_CIVMALE, kPuppetModel);
    if (ped == NULL)
        return -1;
    ped->GetPedIntelligence()->AddTaskDefault(
        new CTaskSimpleStandStill(SCRIPT_STAND_STILL_FOREVER, true, false, 8.0f), false);
    ped->SetCharCreatedBy(MISSION_CHAR);
    ped->m_nPedFlags.bAllowMedicsToReviveMe = false;
    PlacePuppet(ped, state);
    CWorld::Add(ped);
    CPopulation::ms_nTotalMissionPeds++;
    return CPools::GetPedPool().GetIndex(ped);
}

int MpGamePuppetMove(int handle, const MpPlayerState *state)
{
    CPed *ped = CPools::GetPedPool().GetAt(handle);
    if (ped == NULL)
        return 0;
    CVector target(state->position[0], state->position[1], state->position[2]);
    if ((target - ped->GetPosition()).Magnitude() > kPuppetJump) {
        ped->Teleport(target, false);
        PlacePuppet(ped, state);
    } else {
        PlacePuppet(ped, state);
        ped->RemoveAndAdd();  // the world's sectors follow the new place
    }
    return 1;
}

// As the script's DELETE_CHAR (CTheScripts::RemoveThisPed), which also takes it out of a vehicle and counts it out
// of the mission peds.
void MpGamePuppetRemove(int handle)
{
    CPed *ped = CPools::GetPedPool().GetAt(handle);
    if (ped != NULL)
        CTheScripts::RemoveThisPed(ped);
}
