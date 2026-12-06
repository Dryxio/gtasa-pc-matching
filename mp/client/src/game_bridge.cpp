// The client module's reads of the game (game_bridge.h). Compiled with the game's own options, as it includes the
// game's headers; everything else of the module is plain C++17 that never sees them.
#include "game_bridge.h"

#include "Core/player.h"
#include "Peds/PlayerPed.h"

// the game moves things by m_vecMoveSpeed each step of 1/50 s (CTimer's unit): a second's is 50 of them
static const float kStepsPerSecond = 50.0f;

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
    state->heading = ped->GetHeading();
    state->flags = 0;
    return 1;
}
