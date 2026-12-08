// The client module's reads of the game and what it does to it (game_bridge.h). Compiled with the game's own
// options, as it includes the game's headers; everything else of the module is plain C++17 that never sees them.
#include "game_bridge.h"
#include "mp_client.h"
#include "ui.h"
#include "script.h"
#include "Renderer/font.h"
#include "Text/messages.h"
#include "Audio/AudioEngine.h"
#include "Audio/PC/GameAudioEvents.h"

#include "Animation/CutsceneMgr.h"
#include "Animation/RpAnimBlend.h"
#include "Clothes/clothes.h"
#include "Control/carctrl.h"
#include "Control/cheat.h"
#include "Core/Camera.h"
#include "Core/clock.h"
#include "Core/General.h"
#include "Core/Pad.h"
#include "Core/Pools.h"
#include "Frontend/Frontend.h"
#include "FrontEnd/Radar.h"
#include "Animation/AnimManager.h"
#include "Renderer/Streaming.h"
#include "Task/TaskAnims.h"
#include "Task/TaskSecondary.h"
#include "Core/Timer.h"
#include "Core/World.h"
#include "Core/Wanted.h"
#include "Core/player.h"
#include "Event/Events.h"
#include "Control/script.h"
#include "FrontEnd/hud.h"
#include "Maths/Maths.h"
#include "ModelInfo/ModelInfo.h"
#include "ModelInfo/VehicleModelInfo.h"
#include "Peds/PedGroup.h"
#include "Peds/PedIntelligence.h"
#include "Peds/PlayerPed.h"
#include "Peds/population.h"
#include "Peds/copped.h"
#include "Peds/CivilianPed.h"
#include "Renderer/Sprite.h"
#include "RwStuff/handy.h"
#include "Renderer/sprite2d.h"
#include "Renderer/Streaming.h"
#include "Renderer/weather.h"
#include "Task/TaskAttack.h"
#include "Task/TaskBasic.h"
#include "Task/TaskCar.h"
#include "Task/TaskCarAccessories.h"
#include "Task/TaskCarUtils.h"
#include "Task/TaskJumpFall.h"
#include "Task/TaskPlayer.h"
#include "Task/TaskTypes.h"
#include "Core/ModelIndices.h"
#include "Vehicles/Automobile.h"
#include "Vehicles/Bike.h"
#include "Vehicles/Bmx.h"
#include "Vehicles/Boat.h"
#include "Vehicles/Heli.h"
#include "Vehicles/MonsterTruck.h"
#include "Vehicles/Planes.h"
#include "Vehicles/Trailer.h"
#include "Vehicles/QuadBike.h"
#include "Vehicles/Vehicle.h"
#include "Core/ModelIds.h"
#include "Objects/CutsceneObject.h"
#include "Objects/Projectile.h"
#include "Weapons/ProjectileInfo.h"
#include "Weapons/Weapon.h"
#include "Weapons/explosion.h"
#include "Weapons/WeaponInfo.h"
#include "skeleton/skeleton.h"
#include "win/osw.h"

#include <stdio.h>
#include <map>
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
// the jump its own game says it is in has been played here: it is not played again when it lands first here
static bool jumpPlayed[WORLD_MAX_PLAYERS];
// the seat the local player set out for as a passenger (1 and up), and from how far it can
static int passengerSeat = 1;
static const float kPassengerReach = 12.0f;
// what its own game last said of each remote player: read where the game asks for it (its swim)
static MpPlayerState remoteState[WORLD_MAX_PLAYERS];
// the last of its reactions played here (-1: none seen yet), and whether its throw is being played
static int remoteReaction[WORLD_MAX_PLAYERS];
static bool remoteThrowing[WORLD_MAX_PLAYERS];
// The local player's last reaction to a hit, for the others to play: the game's animation (MP_REACTION_FALLS set
// when it went down with it), its group, how many there have been, and when
static uint16 reactionAnim = 0;
static uint8 reactionGroup = 0;
static uint8 reactionCount = 0;
static uint32 reactionTime = 0;
static bool wasDown = false;
static const uint32 kReactionSaidMs = 1000;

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

// ---- weapons, health and death (mp/docs/architecture.md) ----

// there is a server: what happens between players is its to decide
static bool online;
// The local player's health as the server has it: the game can lower it (a fall, a fire), never raise it.
static float serverHealth = MP_FULL_HEALTH;
// its armour, likewise
static float serverArmour;
// the server killed the local player, or its own game did: said dead until it's put back in the world
static bool localDead;
// where the server puts the local player back, kept until the game has played its death (CGameLogic::Update)
static bool spawnPending;
static CVector spawnPlace;
static float spawnHeading;
// the weapons the server gave, given once the player is back
static bool loadoutPending;
static int loadoutCount;
static uint8_t loadoutWeapons[MP_MAX_LOADOUT];
static uint16_t loadoutAmmunition[MP_MAX_LOADOUT];
// the local player's bullets that hit remote players in this game, until the client module takes them
struct Hit {
    int slot;
    uint8_t weapon;
    uint8_t part;  // the piece of the ped the game says was hit (PED_SPHERE_*)
};
static Hit hits[64];
static int hitCount;
// the local player's bullets and blasts on vehicles other games simulate, until the client module takes them
struct VehicleHit {
    int handle;
    uint8_t weapon;
    uint8_t part;  // 0 for the body, 1 to 4 for a tyre
    float place[3];
};
static VehicleHit vehicleHits[64];
static int vehicleHitCount;
// when the local player's blast last reached each of them
static std::map<int, uint32> lastVehicleBlast;
// the remote players whose fire, gas or spray is hurting the local player, until the client module takes them
static Hit hurts[8];
static int hurtCount;
static uint32 lastHurt[WORLD_MAX_PLAYERS];
// a hit the server sent is being put on a vehicle this game simulates
static bool applyingVehicleHit;
// when the local player's blast last hit each remote player: one blast is told once
static uint32 lastBlast[WORLD_MAX_PLAYERS];
static const uint32 kBlastAgainMs = 500;
// what the local player threw or launched in this game, until the client module takes it
struct Thrown {
    uint8_t weapon;
    float position[3];
    float velocity[3];
};
static Thrown thrown[16];
static int thrownCount;
// where the local player's went off (the velocity isn't used)
static Thrown blasts[16];
static int blastCount;
// the weapon it last threw or launched: what its blasts are told as
static int lastThrown;
// a remote player's, being made here as its own game said (MpGameRemoteProjectile)
static bool makingProjectile;
static CVector makingPosition;
static CVector makingSpeed;
// the local player's fight: the last command it gave it, and how many it has given
static uint8_t fightCommand;
static uint8_t fightStrike;
// each remote player's count of commands as last played here
static uint8_t remoteStrike[WORLD_MAX_PLAYERS];
static bool remoteFighting[WORLD_MAX_PLAYERS];
// a remote player's weapon was put in its reloading state for the reload its own game is in
static bool remoteReloading[WORLD_MAX_PLAYERS];
// a remote player this game has shown dying
static bool remoteDead[WORLD_MAX_PLAYERS];
// a remote player never runs out: its own game decides when it fires
static const uint32 kRemoteAmmunition = 30000;
static const int32 kRemoteClip = 50;

// A gun as the game fires one: a bullet that hits at once.
static bool IsGun(int weapon)
{
    if (weapon <= WEAPONTYPE_UNARMED || weapon >= WEAPONTYPE_LAST_WEAPONTYPE)
        return false;
    return CWeaponInfo::GetWeaponInfo((eWeaponType)weapon, WEAPONSKILL_STD)->GetWeaponFireType() == FIRETYPE_INSTANT_HIT;
}

// Fists, or what's held in them.
static bool IsMelee(int weapon)
{
    return weapon >= WEAPONTYPE_UNARMED && weapon <= WEAPONTYPE_CANE;
}

// A weapon the game's gun task holds up and aims: guns, launchers, and what sprays.
static bool IsAimed(int weapon)
{
    return (weapon >= WEAPONTYPE_PISTOL && weapon <= WEAPONTYPE_MINIGUN) ||
           (weapon >= WEAPONTYPE_SPRAYCAN && weapon <= WEAPONTYPE_CAMERA);
}

// What is thrown or launched: the projectile's type, which for a launcher isn't the weapon's.
static bool IsThrown(int weapon)
{
    return weapon == WEAPONTYPE_GRENADE || weapon == WEAPONTYPE_TEARGAS || weapon == WEAPONTYPE_MOLOTOV ||
           weapon == WEAPONTYPE_ROCKET || weapon == WEAPONTYPE_ROCKET_HS || weapon == WEAPONTYPE_REMOTE_SATCHEL_CHARGE;
}

// The weapon a projectile comes from, which is what the server knows it by.
static int WeaponOfProjectile(int projectile)
{
    if (projectile == WEAPONTYPE_ROCKET)
        return WEAPONTYPE_ROCKETLAUNCHER;
    if (projectile == WEAPONTYPE_ROCKET_HS)
        return WEAPONTYPE_ROCKETLAUNCHER_HS;
    return projectile;
}

static int ProjectileOfWeapon(int weapon)
{
    if (weapon == WEAPONTYPE_ROCKETLAUNCHER)
        return WEAPONTYPE_ROCKET;
    if (weapon == WEAPONTYPE_ROCKETLAUNCHER_HS)
        return WEAPONTYPE_ROCKET_HS;
    return weapon;
}

static bool IsRemotePlayer(CEntity *entity)
{
    return entity != NULL && entity->GetIsTypePed() && ((CPed *)entity)->IsPlayer() &&
           ((CPlayerPed *)entity)->IsRemote();
}

static void QueueHit(CPed *remote, int weapon, int part)
{
    if (hitCount >= (int)(sizeof(hits) / sizeof(hits[0])))
        return;
    hits[hitCount].slot = ((CPlayerPed *)remote)->GetPadNumber();
    hits[hitCount].weapon = (uint8_t)weapon;
    hits[hitCount].part = (uint8_t)part;
    hitCount++;
}

static void QueueVehicleHit(CVehicle *vehicle, int weapon, int part, const CVector &place)
{
    if (vehicleHitCount >= (int)(sizeof(vehicleHits) / sizeof(vehicleHits[0])))
        return;
    VehicleHit &entry = vehicleHits[vehicleHitCount++];
    entry.handle = CPools::GetVehiclePool().GetIndex(vehicle);
    entry.weapon = (uint8_t)weapon;
    entry.part = (uint8_t)part;
    entry.place[0] = place.x;
    entry.place[1] = place.y;
    entry.place[2] = place.z;
}

// Harm that lingers, which each game takes for its own player: fire (a molotov's, the flamethrower's), gas, spray.
static bool IsLingering(int weapon)
{
    return weapon == WEAPONTYPE_TEARGAS || weapon == WEAPONTYPE_MOLOTOV || weapon == WEAPONTYPE_FLAMETHROWER ||
           weapon == WEAPONTYPE_SPRAYCAN || weapon == WEAPONTYPE_EXTINGUISHER;
}

// A remote player's fire, gas or spray is hurting the local player: kept for the server, now and then.
static void QueueHurt(CEntity *by, int weapon)
{
    int slot = ((CPlayerPed *)by)->GetPadNumber();
    uint32 now = CTimer::GetTimeInMilliseconds();
    if ((lastHurt[slot] != 0 && now - lastHurt[slot] < kBlastAgainMs) ||
        hurtCount >= (int)(sizeof(hurts) / sizeof(hurts[0])))
        return;
    lastHurt[slot] = now != 0 ? now : 1;
    hurts[hurtCount].slot = slot;
    hurts[hurtCount].weapon = (uint8_t)weapon;
    hurtCount++;
}

// Whether another game simulates the vehicle: nothing here damages it (MpGameVehicleSetOwned).
static bool IsSimulatedElsewhere(CVehicle *vehicle)
{
    return vehicle->m_nPhysicalFlags.bIgnoresExplosions && vehicle->m_nPhysicalFlags.bNotDamagedByCollisions &&
           vehicle->m_nPhysicalFlags.bNotDamagedByBullets;
}

static void QueueThrown(int weapon, const CVector &position, const CVector &speed)
{
    if (thrownCount >= (int)(sizeof(thrown) / sizeof(thrown[0])))
        return;
    Thrown &entry = thrown[thrownCount++];
    entry.weapon = (uint8_t)weapon;
    entry.position[0] = position.x;
    entry.position[1] = position.y;
    entry.position[2] = position.z;
    entry.velocity[0] = speed.x * kStepsPerSecond;
    entry.velocity[1] = speed.y * kStepsPerSecond;
    entry.velocity[2] = speed.z * kStepsPerSecond;
}

// Has the weapon's models in memory, and keeps them there.
static bool LoadWeapon(int weapon)
{
    CWeaponInfo *info = CWeaponInfo::GetWeaponInfo((eWeaponType)weapon, WEAPONSKILL_STD);
    int32 models[2] = {info->GetModelId(), info->GetModelId2()};
    bool asked = false;
    for (int i = 0; i < 2; i++) {
        if (models[i] > 0 && !CStreaming::HasModelLoaded(models[i])) {
            CStreaming::RequestModel(models[i], STRFLAG_DONTDELETE);
            asked = true;
        }
    }
    if (asked)
        CStreaming::LoadAllRequestedModels(false);
    for (int i = 0; i < 2; i++) {
        if (models[i] > 0 && !CStreaming::HasModelLoaded(models[i]))
            return false;
    }
    return true;
}

// Dies as the script's SET_CHAR_HEALTH 0 has a character die (Control/script3.cpp).
static void Die(CPed *ped, int weapon)
{
    CTask *task = new CTaskComplexDie((eWeaponType)weapon, ANIM_STD_PED, ANIM_STD_KO_FRONT, 4.0f, 0.0f, false, false, 0,
                                      false);
    CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
    ped->GetPedIntelligence()->AddEvent(event, false);
}

static bool IsDying(CPed *ped)
{
    return ped->GetPedState() == PED_DIE || ped->GetPedState() == PED_DEAD;
}

// Called by CWeapon::GenerateDamageEvent, with a weapon's hit on a ped. Between players the server decides: a hit
// of the local player's on a remote player (a bullet, a blow) is kept for the server, a remote player's on the
// local player is the other game's to report, and neither does anything in this game but show. Gas and what
// sprays are each game's own to take, as fire is. Says whether the hit was taken in.
bool MpGameDamageHook(CPed *hit, CEntity *by, int weapon, int piece)
{
    if (!online)
        return false;
    CPlayerPed *local = FindPlayerPed();
    bool told = IsGun(weapon) || IsMelee(weapon);
    if (IsRemotePlayer(hit)) {
        if (by == local && told)
            QueueHit(hit, weapon, piece);
        return true;
    }
    if (hit != local || !IsRemotePlayer(by))
        return false;
    if (IsLingering(weapon)) {
        // taken here, and the server is told whose it is: a death of it is that player's doing
        QueueHurt(by, weapon);
        return false;
    }
    return told || weapon == WEAPONTYPE_EXPLOSION;
}

// Called by CTaskComplexOnFire::ComputeFireDamage for a burning ped, with who lit the fire: the local player burns
// here, and the server is told whose fire it is.
void MpGameFireHook(CPed *ped, CEntity *by)
{
    if (online && ped == FindPlayerPed() && IsRemotePlayer(by))
        QueueHurt(by, WEAPONTYPE_FLAMETHROWER);
}

// Called by CVehicle::InflictDamage and where a bullet bursts a tyre (CWeapon). The game that simulates a vehicle
// is the one that damages it: the local player's bullet on another game's vehicle is kept for the server, which
// sends it to that game; there, a remote player's shown bullet does nothing, as the server's word is what counts
// (MpGameVehicleHit). Says whether the damage was taken in.
bool MpGameVehicleDamageHook(CVehicle *vehicle, CEntity *by, int weapon, const CVector &place, int tyre, bool tell)
{
    if (!online || applyingVehicleHit)
        return false;
    bool told = IsGun(weapon) || weapon == WEAPONTYPE_EXPLOSION;
    if (!IsSimulatedElsewhere(vehicle))
        return told && IsRemotePlayer(by);
    if (tell && by != NULL && by == FindPlayerPed() && IsGun(weapon))
        QueueVehicleHit(vehicle, weapon, tyre != 0 ? tyre - COLPOINT_PIECETYPE_FRONTLEFTWHEEL + 1 : 0, place);
    return true;
}

// Called by CWorld::TriggerExplosionSectorList for each ped a blast reaches: the local player's on a remote player
// is kept for the server, as the weapon it last threw.
void MpGameExplosionHook(CPed *ped, CEntity *owner)
{
    if (!online || owner == NULL || owner != FindPlayerPed() || lastThrown == 0 || !IsRemotePlayer(ped))
        return;
    // sat in a vehicle a ped is spared by the game's blast: the vehicle takes it
    if (ped->m_nPedFlags.bInVehicle)
        return;
    int slot = ((CPlayerPed *)ped)->GetPadNumber();
    uint32 now = CTimer::GetTimeInMilliseconds();
    if (lastBlast[slot] != 0 && now - lastBlast[slot] < kBlastAgainMs)
        return;
    lastBlast[slot] = now != 0 ? now : 1;
    QueueHit(ped, lastThrown, 0);
}

// Called by CWorld::TriggerExplosionSectorList for each vehicle a blast reaches: the local player's on a vehicle
// another game simulates is kept for the server, as the weapon it last threw and where it went off.
void MpGameExplosionVehicleHook(CVehicle *vehicle, CEntity *owner, const CVector &position)
{
    if (!online || owner == NULL || owner != FindPlayerPed() || lastThrown == 0 || !IsSimulatedElsewhere(vehicle))
        return;
    int handle = CPools::GetVehiclePool().GetIndex(vehicle);
    uint32 now = CTimer::GetTimeInMilliseconds();
    std::map<int, uint32>::iterator last = lastVehicleBlast.find(handle);
    if (last != lastVehicleBlast.end() && now - last->second < kBlastAgainMs)
        return;
    lastVehicleBlast[handle] = now;
    QueueVehicleHit(vehicle, lastThrown, 0, position);
}

// Called by CExplosion::AddExplosion. Where the local player's thing went off (a grenade, a charge, a rocket, a
// molotov) is kept for the server: it measures the blast from there, and for a grenade, which no two games bounce
// quite alike, the other games make theirs go off there.
void MpGameExplosionAdded(CEntity *owner, int type, const CVector &position)
{
    if (!online || owner == NULL || owner != FindPlayerPed() || lastThrown == 0)
        return;
    if (type != EXP_TYPE_GRENADE && type != EXP_TYPE_MOLOTOV && type != EXP_TYPE_ROCKET &&
        type != EXP_TYPE_ROCKET_WEAK)
        return;
    if (blastCount >= (int)(sizeof(blasts) / sizeof(blasts[0])))
        return;
    Thrown &entry = blasts[blastCount++];
    entry.weapon = (uint8_t)lastThrown;
    entry.position[0] = position.x;
    entry.position[1] = position.y;
    entry.position[2] = position.z;
}

// Whether a blast throws the ped without hurting it here: a remote player's on the local player, which the other
// game reports.
bool MpGameExplosionSpares(CPed *ped, CEntity *owner)
{
    return online && ped == FindPlayerPed() && IsRemotePlayer(owner);
}

// Called by CProjectileInfo::AddProjectile with what it's about to make. The local player's is kept for the
// server; a remote player's is made only as its own game said, there and moving so. Says whether it's made.
bool MpGameProjectileHook(CEntity *owner, int weapon, CMatrix *matrix, CVector *speed)
{
    if (!online || owner == NULL || !owner->GetIsTypePed() || !((CPed *)owner)->IsPlayer())
        return true;
    if (((CPlayerPed *)owner)->IsRemote()) {
        if (!makingProjectile)
            return false;
        if (weapon == WEAPONTYPE_ROCKET || weapon == WEAPONTYPE_ROCKET_HS) {
            // it points the way it goes
            CVector forward = makingSpeed;
            if (forward.Magnitude() > 0.0001f) {
                forward.Normalise();
                CVector right = CrossProduct(forward, CVector(0.0f, 0.0f, 1.0f));
                if (right.Magnitude() < 0.001f)
                    right = CVector(1.0f, 0.0f, 0.0f);
                right.Normalise();
                matrix->GetRight() = right;
                matrix->GetForward() = forward;
                matrix->GetUp() = CrossProduct(right, forward);
            }
        }
        matrix->GetTranslate() = makingPosition;
        *speed = makingSpeed;
        return true;
    }
    if (IsThrown(weapon)) {
        lastThrown = WeaponOfProjectile(weapon);
        QueueThrown(lastThrown, matrix->GetTranslate(), *speed);
    }
    return true;
}

// How long a remote player's grenade waits, past its time, to be told where it went off in its own game.
static const uint32 kBlastWait = 1500;
static bool blasting;

// Called by CProjectileInfo::Update when a thrown thing's time is up. A grenade bounces, and no two games bounce
// it quite alike: the thrower's game says where it went off (MpGameExplosionAdded), and a remote player's waits
// here to be told, for a while. Says whether it goes off now.
bool MpGameFuseHook(CEntity *owner, int weapon, const CVector &position, uint32 expires)
{
    if (!online || blasting || weapon != WEAPONTYPE_GRENADE || owner == NULL || !owner->GetIsTypePed() ||
        !((CPed *)owner)->IsPlayer())
        return true;
    if (((CPlayerPed *)owner)->IsRemote())
        return CTimer::GetTimeInMilliseconds() > expires + kBlastWait;
    return true;
}

static CPlayerPed *RemotePed(int slot);
// the names shown over the remote players, and the ids their colours come from
static char remoteNames[WORLD_MAX_PLAYERS][64];
static unsigned remoteIds[WORLD_MAX_PLAYERS];

void MpGameRemoteBlast(int slot, uint8_t weapon, const float *position)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL || weapon != WEAPONTYPE_GRENADE)
        return;
    // the one it threw first
    int first = -1;
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        CProjectileInfo *info = &gaProjectileInfo[i];
        if (!info->m_bProjectileActive || CProjectileInfo::ms_apProjectile[i] == NULL ||
            info->m_eProjectileType != WEAPONTYPE_GRENADE || info->m_pEntProjectileOwner != ped)
            continue;
        if (first < 0 || info->m_fTimeExpires < gaProjectileInfo[first].m_fTimeExpires)
            first = i;
    }
    if (first < 0)
        return;
    CProjectile *projectile = CProjectileInfo::ms_apProjectile[first];
    projectile->SetPosition(CVector(position[0], position[1], position[2]));
    blasting = true;
    CProjectileInfo::RemoveProjectile(&gaProjectileInfo[first], projectile);
    blasting = false;
}

// The local player's shooting from the wheel, as CVehicle::DoDriveByShootings last had it, and the frame it did.
static bool driveByLeft, driveByRight, driveByFire;
static uint32 driveByFrame;
// each remote player's, as its own game said (MP_STATE_LOOK_LEFT, MP_STATE_LOOK_RIGHT, MP_STATE_FIRING)
static uint16_t remoteDriveBy[WORLD_MAX_PLAYERS];

// Called by CVehicle::DoDriveByShootings with the side the driver looks to and whether it fires. The local
// player's are kept for the other games; a remote player's are what its own game said, not this game's camera's.
void MpGameDriveByHook(CPlayerPed *ped, bool *left, bool *right, bool *fire)
{
    if (!online || ped == NULL)
        return;
    if (ped->IsRemote()) {
        uint16_t flags = remoteDriveBy[ped->GetPadNumber()];
        *left = (flags & MP_STATE_LOOK_LEFT) != 0;
        *right = (flags & MP_STATE_LOOK_RIGHT) != 0;
        *fire = (flags & MP_STATE_FIRING) != 0;
    } else if (ped == FindPlayerPed()) {
        driveByLeft = *left;
        driveByRight = *right;
        driveByFire = *fire;
        driveByFrame = CTimer::m_FrameCounter;
    }
}

// The guns fired from a passenger's seat, leaning out: held in one hand (the server's Config::seat_weapons).
static bool IsLeanWeapon(int weapon)
{
    return weapon == WEAPONTYPE_PISTOL || weapon == WEAPONTYPE_PISTOL_SILENCED ||
           weapon == WEAPONTYPE_DESERT_EAGLE || weapon == WEAPONTYPE_MICRO_UZI || weapon == WEAPONTYPE_MP5 ||
           weapon == WEAPONTYPE_TEC9;
}

// each remote player leaning out of its seat to shoot, and the place it aims at, as its own game said
static bool remoteLean[WORLD_MAX_PLAYERS];
static CVector remoteLeanTarget[WORLD_MAX_PLAYERS];
// when each player's leaning out was last asked for, as the game takes a frame or two to start it
static uint32 leanAsked[WORLD_MAX_PLAYERS];

static bool Leans(CPlayerPed *ped)
{
    if (ped->IsRemote())
        return remoteLean[ped->GetPadNumber()];
    CPad *pad = ped->GetPadFromPlayer();
    return ped == FindPlayerPed() && pad != NULL && pad->GetTarget() &&
           IsLeanWeapon(ped->GetWeapon()->GetWeaponType()) && ped->GetWeapon()->m_nAmmoTotal > 0;
}

// In a seat a player's gun is put away, unless it's the one fired from the wheel (CPed::
// RemoveWeaponWhenEnteringVehicle); leaning out brings it out, and here it's put away again.
static void PutSeatedGunAway(CPlayerPed *ped)
{
    if (ped->m_pWeaponClump == NULL)
        return;
    CWeaponInfo *info = CWeaponInfo::GetWeaponInfo(ped->GetWeapon()->GetWeaponType(), WEAPONSKILL_STD);
    if (info->m_nWeaponSlot == WEAPONSLOT_TYPE_SMG ||
        ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_GANG_DRIVEBY) != NULL)
        return;
    ped->RemoveWeaponModel(info->GetModelId());
}

// Called by CTaskSimpleCarDrive::ProcessPed for a player in a passenger's seat: whether it starts leaning out to
// shoot (the game's CTaskSimpleGangDriveBy). The local player does when it aims, a remote player when its own
// game says it does.
bool MpGameLeanStarts(CPed *ped)
{
    if (!online || !ped->IsPlayer() || ped->m_pMyVehicle == NULL || ped->m_pMyVehicle->pDriver == ped ||
        !ped->m_pMyVehicle->CanPedLeanOut(ped) || IsDying(ped))
        return false;
    CPlayerPed *player = (CPlayerPed *)ped;
    int slot = player->GetPadNumber();
    if (!Leans(player) || ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_GANG_DRIVEBY) != NULL)
        return false;
    uint32 now = CTimer::GetTimeInMilliseconds();
    if (leanAsked[slot] != 0 && now - leanAsked[slot] < 300)
        return false;
    leanAsked[slot] = now != 0 ? now : 1;
    return true;
}

// Called by CTaskSimpleGangDriveBy::ProcessPed for a player: whether it leans back in.
bool MpGameLeanEnds(CPed *ped)
{
    return online && ped->IsPlayer() && !Leans((CPlayerPed *)ped);
}

// Called by CTaskSimpleGangDriveBy for a player: a remote player's aims at the place its own game says.
bool MpGameLeanAim(CPed *ped, CVector *target)
{
    if (!online || !ped->IsPlayer() || !((CPlayerPed *)ped)->IsRemote())
        return false;
    *target = remoteLeanTarget[((CPlayerPed *)ped)->GetPadNumber()];
    return true;
}

// Sets off the satchel charges this player laid, as CProjectileInfo::RemoveDetonatorProjectiles does everybody's.
static void Detonate(CEntity *owner)
{
    for (int i = 0; i < MAX_PROJECTILES; i++) {
        CProjectileInfo *info = &gaProjectileInfo[i];
        CProjectile *projectile = CProjectileInfo::ms_apProjectile[i];
        if (!info->m_bProjectileActive || projectile == NULL ||
            info->m_eProjectileType != WEAPONTYPE_REMOTE_SATCHEL_CHARGE || info->m_pEntProjectileOwner != owner)
            continue;
        CExplosion::AddExplosion(NULL, owner, EXP_TYPE_GRENADE, projectile->GetPosition(), 0, true, -1.0f, false);
        info->m_bProjectileActive = false;
        info->RemoveFXSystem(false);
        projectile->m_nFlags.bRemoveFromWorld = true;
    }
}

// Called by CWorld::UseDetonator: on a server a player's detonator sets off its own charges, and the local
// player's is told to the others. Says whether it was taken in.
bool MpGameDetonatorHook(CEntity *user)
{
    if (!online)
        return false;
    if (user != NULL && user == FindPlayerPed())
        lastThrown = WEAPONTYPE_REMOTE_SATCHEL_CHARGE;
    Detonate(user);
    if (user != NULL && user == FindPlayerPed()) {
        QueueThrown(WEAPONTYPE_DETONATOR, user->GetPosition(), CVector(0.0f, 0.0f, 0.0f));
    }
    return true;
}

// Called by CTaskSimplePlayerOnFoot::ProcessPlayerWeapon with the command the local player gives its fight this
// frame (0 for none): kept for the other games, which play it. Another player isn't killed by stealth: what a blow
// does to it is the server's to decide. Returns the command to give.
static int stealthTarget = -1;  // the remote player the local one takes a knife to from behind, until told

int MpGameFightHook(CPlayerPed *ped, CPed *target, int command)
{
    if (!online || command == 0 || ped != FindPlayerPed())
        return command;
    // a knife from behind on another player is asked of the server, which has everybody play it
    if (command == MCOMMAND_STEALTH_KILL && target != NULL && target->IsPlayer()) {
        for (int i = MP_FIRST_REMOTE_PLAYER; i < WORLD_MAX_PLAYERS; i++) {
            if (CWorld::Players[i].pPed == target)
                stealthTarget = i;
        }
        return 0;
    }
    fightCommand = (uint8_t)command;
    fightStrike++;
    return command;
}

// Called by CGameLogic::Update when the dead local player is to be put back in the world: -1 with no server (the
// game's own hospital), 0 while the server hasn't said where, 1 with the place.
int MpGameRespawnHook(CVector *place, float *heading)
{
    if (!online)
        return -1;
    if (!spawnPending)
        return 0;
    *place = spawnPlace;
    *heading = spawnHeading;
    spawnPending = false;
    loadoutPending = true;
    localDead = false;
    return 1;
}

// The player's own folder (its settings and saves), where its identity is kept; NULL if the game has none.
const char *MpGameUserFolder(void)
{
    const char *folder = InitUserDirectories();
    return folder != NULL && folder[0] != '\0' ? folder : NULL;
}

// Called by CGameLogic::Update for the dead local player: 1 when the server has said where it comes back, which is
// then now (the server keeps the time a death takes, and a gamemode's spawn doesn't wait).
int MpGameRespawnPending()
{
    return online && spawnPending;
}

static void GiveLoadout(CPlayerPed *ped)
{
    ped->ClearWeapons();
    for (int i = 0; i < loadoutCount; i++) {
        int weapon = loadoutWeapons[i];
        if (weapon > WEAPONTYPE_UNARMED && weapon < WEAPONTYPE_LAST_WEAPONTYPE && LoadWeapon(weapon))
            ped->GiveWeapon((eWeaponType)weapon, loadoutAmmunition[i], false);
    }
    ped->SetCurrentWeapon(WEAPONTYPE_UNARMED);
    ped->m_nHealth = serverHealth;
    ped->m_nArmour = serverArmour;
    loadoutPending = false;
}

// The story's player has no body until it's given clothes and built from them, which the story's script does
// first: the same ones here (its vest, jeans and trainers).
static void Dress(CPlayerPed *ped, bool build)
{
    CPedClothesDesc *clothes = ped->GetPlayerData()->m_pClothes;
    clothes->SetTextureAndModel("VEST", "VEST", 0);
    clothes->SetTextureAndModel("PLAYER_FACE", "HEAD", 1);
    clothes->SetTextureAndModel("JEANSDENIM", "JEANS", 2);
    clothes->SetTextureAndModel("SNEAKERBINCBLK", "SNEAKER", 3);
    if (build)
        CClothes::RebuildPlayer(ped, false);
}

// Called by the game where it would run the story's script (CTheScripts::Process): true when this game was given a
// server, and the script doesn't run then. What the script's first lines did that a game can't do without is done
// here: the player is made, at a place it stands on until the server puts it somewhere.
bool MpGameWorldIsServers()
{
    static int served = -1;
    if (served < 0) {
        const char *server = getenv("GTASA_MP_SERVER");
        served = server != NULL && server[0] != '\0' && getenv("GTASA_MP_STORY") == NULL;
    }
    if (!served)
        return false;
    if (CWorld::Players[0].pPed == NULL) {
        if (!CStreaming::HasModelLoaded(0)) {
            CStreaming::RequestSpecialModel(0, "player", STRFLAG_DONTDELETE | STRFLAG_FORCE_LOAD | STRFLAG_PRIORITY_LOAD);
            CStreaming::LoadAllRequestedModels(true);
        }
        CVector place(2495.3f, -1687.0f, 13.5f);  // Grove Street
        CTimer::Stop();
        CStreaming::LoadScene(place);
        CTimer::Update();
        CPlayerPed::SetupPlayerPed(0);
        CPlayerPed *ped = CWorld::Players[0].pPed;
        ped->SetCharCreatedBy(MISSION_CHAR);
        CPlayerPed::DeactivatePlayerPed(0);
        place.z += ped->GetDistanceFromCentreOfMassToBaseOfModel();
        ped->SetPosition(place.x, place.y, place.z);
        CPlayerPed::ReactivatePlayerPed(0);
        ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
        ped->SetHeading(0.0f);
        Dress(ped, true);
        TheCamera.Fade(1.0f, CCamera::FADE_IN);
    }
    return true;
}

// the help box a display script asked for (MpGameScriptEffects), which the game keeps a pointer to
static char scriptHelp[200];

void MpGameSetOnline(int connected)
{
    // Crimes and the police are the server's to decide, and it has none yet. Said again whenever the story's script
    // has raised it.
    if (connected && CWanted::MaximumWantedLevel != WANTED_CLEAN)
        CWanted::SetMaximumWantedLevel(0);
    // What the story tells its player isn't for a server. (The story's script still runs under it: that goes when
    // gamemodes come.)
    // (a help box the gamemode's display script asked for stays)
    if (connected && CHud::m_HelpMessage[0] != '\0' && strcmp((const char *)CHud::m_HelpMessage, scriptHelp) != 0)
        CHud::SetHelpMessage(NULL, true, false, false);
    online = connected != 0;
}

void MpGameLocalSpawn(int placed, const float *position, float heading, uint8_t health, uint8_t armour,
                      const uint8_t *weapons, const uint16_t *ammunition, int count)
{
    CPlayerPed *ped = FindPlayerPed();
    serverHealth = health;
    serverArmour = armour;
    lastThrown = 0;
    loadoutCount = count > MP_MAX_LOADOUT ? MP_MAX_LOADOUT : count;
    for (int i = 0; i < loadoutCount; i++) {
        loadoutWeapons[i] = weapons[i];
        loadoutAmmunition[i] = ammunition[i];
    }
    spawnPlace = CVector(position[0], position[1], position[2]);
    spawnHeading = heading;
    // dead, or dying: the game puts it there when it has played its death
    if (ped == NULL || localDead || IsDying(ped) ||
        CWorld::Players[0].PlayerState != CPlayerInfo::PLAYERSTATE_PLAYING) {
        spawnPending = true;
        return;
    }
    // in play: there now, unless that's where it is or the server has no place for it
    if (placed && (ped->GetPosition() - spawnPlace).Magnitude() > 2.0f) {
        if (ped->m_nPedFlags.bInVehicle)
            MpGameLocalLeaveVehicle();
        ped->Teleport(spawnPlace + CVector(0.0f, 0.0f, 1.0f), false);
        ped->SetHeading(heading);
        ped->SetCurrentHeading(heading);
        ped->SetDesiredHeading(heading);
        ped->SetMoveSpeed(0.0f, 0.0f, 0.0f);
        TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
    }
    // alive and moved, not born again: the weapon it held is still in its hand, if it still has it
    int held = ped->GetWeapon()->GetWeaponType();
    GiveLoadout(ped);
    for (int i = 0; i < loadoutCount; i++) {
        if (held != WEAPONTYPE_UNARMED && loadoutWeapons[i] == held && LoadWeapon(held))
            ped->SetCurrentWeapon((eWeaponType)held);
    }
}

static CPlayerPed *RemotePed(int slot);

void MpGameLocalHealth(uint8_t health, uint8_t armour, int weapon, int bySlot, int part)
{
    CPlayerPed *ped = FindPlayerPed();
    serverHealth = health;
    serverArmour = armour;
    if (ped == NULL || localDead)
        return;
    // Hit by a player and still standing: the server took the hit in, and the game is asked what a body does of it
    // (flinch, stagger, go down) with nothing left for it to take, as CWeapon::GenerateDamageEvent would have
    if (health > 0 && bySlot >= 0 && (IsGun(weapon) || IsMelee(weapon)) && !IsDying(ped)) {
        CPlayerPed *by = RemotePed(bySlot);
        int direction = 0;
        if (by != NULL) {
            CVector from = by->GetPosition() - ped->GetPosition();
            direction = ped->GetLocalDirection(CVector2D(from.x, from.y));
        }
        if (part < PED_SPHERE_CHEST || part > PED_SPHERE_HEAD)
            part = PED_SPHERE_CHEST;
        // (CWeapon::GenerateDamageEvent without its damage: the game's own sums can kill with none to take)
        CEventDamage event(by, CTimer::GetTimeInMilliseconds(), (eWeaponType)weapon, (ePedPieceTypes)part,
                           (uint8)direction, false, false);
        if (event.AffectsPed(ped)) {
            event.GetDamageResponseData().m_bDamageCalculated = true;
            event.GetDamageResponseData().m_bAffectsPed = true;
            if (IsMelee(weapon)) {
                event.ComputeDamageAnim(ped, true);
                int anim = event.GetAnimId();
                if (anim != ANIM_STD_NUM && anim != ANIM_DOOR_OPENLEFT) {
                    CAnimBlendAssociation *played = CAnimManager::BlendAnimation(
                        (RpClump *)ped->m_pRwObject, event.GetAnimGroup(), event.GetAnimId(), event.GetAnimBlend());
                    played->SetSpeed(event.GetAnimSpeed());
                    event.SetAnimAdded();
                }
            }
            ped->GetPedIntelligence()->AddEvent(event, false);
        }
    }
    if (ped->m_nArmour > (float)armour)
        ped->m_nArmour = armour;
    if (health == 0) {
        localDead = true;
        if (!IsDying(ped))
            Die(ped, weapon);
    } else if (ped->m_nHealth > (float)health) {
        ped->m_nHealth = health;
    }
}

int MpGameTakeBlast(uint8_t *weapon, float *position)
{
    if (blastCount == 0)
        return 0;
    *weapon = blasts[0].weapon;
    for (int i = 0; i < 3; i++)
        position[i] = blasts[0].position[i];
    blastCount--;
    for (int i = 0; i < blastCount; i++)
        blasts[i] = blasts[i + 1];
    return 1;
}

int MpGameTakeProjectile(uint8_t *weapon, float *position, float *velocity)
{
    if (thrownCount == 0)
        return 0;
    // oldest first: a charge is laid before it's set off
    *weapon = thrown[0].weapon;
    for (int i = 0; i < 3; i++) {
        position[i] = thrown[0].position[i];
        velocity[i] = thrown[0].velocity[i];
    }
    thrownCount--;
    for (int i = 0; i < thrownCount; i++)
        thrown[i] = thrown[i + 1];
    return 1;
}

int MpGameTakeHit(int *handle, uint8_t *weapon, uint8_t *part)
{
    if (hitCount == 0)
        return 0;
    hitCount--;
    *handle = hits[hitCount].slot;
    *weapon = hits[hitCount].weapon;
    *part = hits[hitCount].part;
    return 1;
}

int MpGameTakeVehicleHit(int *handle, uint8_t *weapon, uint8_t *part, float *place)
{
    if (vehicleHitCount == 0)
        return 0;
    vehicleHitCount--;
    const VehicleHit &entry = vehicleHits[vehicleHitCount];
    *handle = entry.handle;
    *weapon = entry.weapon;
    *part = entry.part;
    for (int i = 0; i < 3; i++)
        place[i] = entry.place[i];
    return 1;
}

// the lines the local player said in the chat, until the client module takes them
static char saidLines[8][512];
static int saidCount;

void MpGameSay(const char *text)
{
    if (saidCount >= (int)(sizeof(saidLines) / sizeof(saidLines[0])))
        return;
    snprintf(saidLines[saidCount], sizeof(saidLines[saidCount]), "%s", text);
    saidCount++;
}

int MpGameTakeSaid(char *text, int size)
{
    if (saidCount == 0)
        return 0;
    snprintf(text, size, "%s", saidLines[0]);
    saidCount--;
    for (int i = 0; i < saidCount; i++)
        memcpy(saidLines[i], saidLines[i + 1], sizeof(saidLines[i]));
    return 1;
}

int MpGameTakeHurt(int *handle, uint8_t *weapon)
{
    if (hurtCount == 0)
        return 0;
    hurtCount--;
    *handle = hurts[hurtCount].slot;
    *weapon = hurts[hurtCount].weapon;
    return 1;
}

// Whether a vehicle of this class is one a player sits in. A train runs on its track: it needs more than a place
// and an orientation, and isn't synchronised yet. (A trailer is the world's when it's towed: MpGameVehicleCreate.)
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

static void SayReaction(int group, int anim, bool falls)
{
    reactionAnim = (uint16)(anim | (falls ? MP_REACTION_FALLS : 0));
    reactionGroup = (uint8)group;
    reactionCount++;
    reactionTime = CTimer::GetTimeInMilliseconds();
    fprintf(stderr, "mp: own reaction %d of group %d%s\n", anim, group, falls ? ", down" : "");
}

// The game has a ped flinch or stagger at a hit (CEventHandler::ComputeDamageResponse): the local player's is said
// to the others, whose games play the same on their player of it.
void MpGameReactionHook(CPed *ped, int group, int anim)
{
    if (online && ped == FindPlayerPed() && anim >= 0 && anim < MP_REACTION_FALLS && group >= 0 && group < 256)
        SayReaction(group, anim, false);
}

// What a player's body is at beyond walking, as the bench's trace names it.
// The animations the game's parachute script plays on its player, as `MP_BODY_PARACHUTE` numbers them (from 1), and
// whether each goes round. From the sixth on the canopy is out: it plays the animation of the same name with _O.
static const struct { const char *name; bool loops; } kParachute[] = {
    {NULL, false},
    {"FALL_SKYDIVE", true}, {"FALL_SKYDIVE_L", true}, {"FALL_SKYDIVE_R", true}, {"FALL_SKYDIVE_ACCEL", true},
    {"FALL_SKYDIVE_DIE", false},
    {"PARA_OPEN", false}, {"PARA_FLOAT", true}, {"PARA_DECEL", true}, {"PARA_STEERL", true}, {"PARA_STEERR", true},
    {"PARA_LAND", false}, {"PARA_LAND_WATER", false},
};
static const int kParachuteAnims = (int)(sizeof(kParachute) / sizeof(kParachute[0]));
static const int kParachuteOpen = 6;

// Which of them the body plays most, 0 for none.
static int ParachuteOf(CPed *ped)
{
    if (ped == NULL || ped->m_pRwObject == NULL)
        return 0;
    int most = 0;
    float amount = 0.0f;
    for (int i = 1; i < kParachuteAnims; i++) {
        CAnimBlendAssociation *playing = RpAnimBlendClumpGetAssociation((RpClump *)ped->m_pRwObject, kParachute[i].name);
        if (playing != NULL && playing->GetBlendAmount() > amount) {
            amount = playing->GetBlendAmount();
            most = i;
        }
    }
    return most;
}

static const char *BodyOf(CPed *ped)
{
    if (ParachuteOf(ped) != 0)
        return "chute";
    CTask *task = ped->GetPedIntelligence()->GetTaskActiveSimplest();
    int type = task != NULL ? task->GetTaskType() : -1;
    if (ped->GetPedIntelligence()->GetTaskJetPack() != NULL)
        return "jet";
    if (type == CTaskTypes::TASK_SIMPLE_CLIMB)
        return "climb";
    if (type == CTaskTypes::TASK_SIMPLE_SWIM)
        return "swim";
    if (type == CTaskTypes::TASK_SIMPLE_FALL || type == CTaskTypes::TASK_SIMPLE_GET_UP)
        return "down";
    if (IsJumping(ped))
        return "jump";
    if (type == CTaskTypes::TASK_SIMPLE_IN_AIR || type == CTaskTypes::TASK_SIMPLE_LAND)
        return "air";
    return "foot";
}

const char *MpGameLocalBody(void)
{
    CPlayerPed *ped = FindPlayerPed();
    return ped != NULL ? BodyOf(ped) : "foot";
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

static void TurnCamera(CPlayerPed *ped);

// a stick as the pad has it (-128 to 128) as the wire has it
static int8_t StickToWire(int value)
{
    return (int8_t)(value < -128 ? -128 : value > 127 ? 127 : value);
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
    TurnCamera(ped);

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
                // the rest of what a vehicle reads off its driver's pad: the lean (a bike's rider, an aircraft's
                // nose), the second stick (hydraulics, a turret, an arm, a jet's nozzles), the keys that turn an
                // aircraft and the one under the second stick
                state->lean = StickToWire(pad->GetSteeringUpDown());
                state->stick[0] = StickToWire(pad->GetCarGunLeftRight());
                state->stick[1] = StickToWire(pad->GetCarGunUpDown());
                if (pad->NewState.LeftShoulder2)
                    state->keys |= MP_DRIVE_TURN_LEFT;
                if (pad->NewState.RightShoulder2)
                    state->keys |= MP_DRIVE_TURN_RIGHT;
                if (pad->NewState.ShockButtonR)
                    state->keys |= MP_DRIVE_SPECIAL;
            }
        }
        state->flags |= MP_STATE_VEHICLE;
        // shooting from the wheel: the side it looks to, and whether it fires
        if (vehicle->pDriver == ped && CTimer::m_FrameCounter - driveByFrame <= 1) {
            if (driveByLeft)
                state->flags |= MP_STATE_LOOK_LEFT;
            if (driveByRight)
                state->flags |= MP_STATE_LOOK_RIGHT;
            if (driveByFire && ped->GetWeapon()->m_nAmmoTotal > 0)
                state->flags |= MP_STATE_FIRING;
        }
        PutSeatedGunAway(ped);
        // leaning out of a passenger's seat to shoot: where it aims, and whether it fires
        if (vehicle->pDriver != ped && Leans(ped) &&
            ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_GANG_DRIVEBY) != NULL) {
            CVector start, target;
            float range = CWeaponInfo::GetWeaponInfo(ped->GetWeapon()->GetWeaponType(), WEAPONSKILL_STD)
                              ->GetWeaponRange();
            TheCamera.Find3rdPersonCamTargetVector(range, ped->GetPosition() + CVector(0.0f, 0.0f, ATTACK_GUN_HEIGHT),
                                                   start, target);
            state->flags |= MP_STATE_AIMING;
            state->aim[0] = target.x;
            state->aim[1] = target.y;
            state->aim[2] = target.z;
            CPad *pad = ped->GetPadFromPlayer();
            if (pad != NULL && pad->GetWeapon(ped))
                state->flags |= MP_STATE_FIRING;
        }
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
        int asked = 0;
        if (task == NULL) {
            // as a passenger (MpGameEnterAsPassenger): the seat it set out for
            task = ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_ENTER_CAR_AS_PASSENGER);
            asked = passengerSeat;
        }
        CVehicle *target = task != NULL ? ((CTaskComplexEnterCar *)task)->GetTargetVehicle() : NULL;
        if (target != NULL && IsDrivableClass(target->GetVehicleType())) {
            state->seat = (uint8_t)asked;
            state->flags |= MP_STATE_ENTERING;
            *vehicleHandle = CPools::GetVehiclePool().GetIndex(target);
        }
    }

    // What its body is at beyond a walk: a swim (how it swims, how far its stroke is pushed, how it leans under
    // water), a climb, or down on the ground. A fall is a reaction: the others play the same one.
    if (!ped->m_nPedFlags.bInVehicle) {
        CTask *simplest = ped->GetPedIntelligence()->GetTaskActiveSimplest();
        int type = simplest != NULL ? simplest->GetTaskType() : -1;
        if (int parachute = ParachuteOf(ped)) {
            // the parachute's script has it: the animation it plays says where it's at
            state->flags |= MP_STATE_BODY;
            state->flags &= ~(MP_STATE_SPRINT | MP_STATE_DUCK | MP_STATE_JUMP);
            state->body = MP_BODY_PARACHUTE;
            state->move_amount = (uint16_t)parachute;
            static int said = 0;
            if (said != parachute) {
                said = parachute;
                fprintf(stderr, "mp: own parachute %s\n", kParachute[parachute].name);
            }
        } else if (type == CTaskTypes::TASK_SIMPLE_SWIM) {
            CTaskSimpleSwim *swim = (CTaskSimpleSwim *)simplest;
            int swimming = swim->m_nSwimState >= SWIM_IDLE && swim->m_nSwimState <= SWIM_JUMP ? swim->m_nSwimState : SWIM_IDLE;
            state->flags |= MP_STATE_BODY;
            state->flags &= ~(MP_STATE_SPRINT | MP_STATE_DUCK | MP_STATE_JUMP);
            state->body = (uint8_t)(MP_BODY_SWIM_IDLE + swimming);
            float lean = CMaths::Max(-1.0f, CMaths::Min(1.0f, swim->m_fDiveAngle / HALFPI));
            state->pitch = (int8_t)(lean * 127.0f);
            float stroke = CMaths::Max(0.0f, CMaths::Min(1.0f, ped->GetPlayerData()->m_moveBlendRatio));
            state->move_amount = (uint16_t)(stroke * MP_MOVE_AMOUNT_FULL);
        } else if (CTaskSimpleJetPack *jetpack = ped->GetPedIntelligence()->GetTaskJetPack()) {
            // the jetpack: its thrust as the commands left it, for the other games' copy
            int8 stop = 0, forward = 0;
            float strafe = 0.0f, lean = 0.0f;
            jetpack->MpGetThrust(&stop, &forward, &strafe, &lean);
            state->flags |= MP_STATE_BODY;
            state->flags &= ~(MP_STATE_SPRINT | MP_STATE_DUCK | MP_STATE_JUMP);
            state->body = MP_BODY_JETPACK;
            state->pitch = (int8_t)(CMaths::Max(-1.0f, CMaths::Min(1.0f, lean)) * 127.0f);
            int side = (int)(CMaths::Max(-1.0f, CMaths::Min(1.0f, strafe)) * 10.0f + 10.5f);
            state->move_amount = (uint16_t)((forward ? 1 : 0) | (stop ? 2 : 0) | (side << 2));
        } else if (type == CTaskTypes::TASK_SIMPLE_CLIMB) {
            state->flags |= MP_STATE_BODY;
            state->body = MP_BODY_CLIMB;
        } else if (type == CTaskTypes::TASK_SIMPLE_FALL || type == CTaskTypes::TASK_SIMPLE_GET_UP) {
            state->flags |= MP_STATE_BODY;
            state->body = MP_BODY_DOWN;
        }
        bool down = type == CTaskTypes::TASK_SIMPLE_FALL;
        if (down && !wasDown && online) {
            CTaskSimpleFall *fall = (CTaskSimpleFall *)simplest;
            if ((int)fall->MpAnimId() >= 0 && (int)fall->MpAnimId() < MP_REACTION_FALLS && (int)fall->MpAnimGroup() >= 0 &&
                (int)fall->MpAnimGroup() < 256)
                SayReaction((int)fall->MpAnimGroup(), (int)fall->MpAnimId(), true);
        }
        wasDown = down;
    } else {
        wasDown = false;
    }
    if (reactionCount != 0 && CTimer::GetTimeInMilliseconds() - reactionTime < kReactionSaidMs) {
        state->flags |= MP_STATE_REACTION;
        state->reaction = reactionAnim;
        state->reaction_group = reactionGroup;
        state->reaction_count = reactionCount;
    }

    // Its health: what its own game has left it of what the server gave it. Dead from the moment it starts dying
    // until the server has put it back.
    bool dying = IsDying(ped) || ped->m_nHealth <= 0.0f ||
                 CWorld::Players[0].PlayerState != CPlayerInfo::PLAYERSTATE_PLAYING;
    if (online) {
        if (dying) {
            localDead = true;
            if (ped->m_nHealth > 0.0f && IsDying(ped))
                ped->m_nHealth = 0.0f;
        } else if (loadoutPending) {
            GiveLoadout(ped);
        } else if (!localDead) {
            if (ped->m_nHealth > serverHealth)
                ped->m_nHealth = serverHealth;  // only the server heals
            else
                serverHealth = ped->m_nHealth;
            if (ped->m_nArmour > serverArmour)
                ped->m_nArmour = serverArmour;
            else
                serverArmour = ped->m_nArmour;
        }
    }
    float armour = localDead || dying ? 0.0f : CMaths::Min((float)MP_FULL_ARMOUR, ped->m_nArmour);
    state->armour = (uint8_t)(armour + 0.999f);
    float health = localDead || dying ? 0.0f : CMaths::Min((float)MP_FULL_HEALTH, ped->m_nHealth);
    state->health = (uint8_t)(health + 0.999f);  // rounded up: a breath of health isn't death

    // The weapon in its hands, and with a gun up, the place it points at.
    int weapon = ped->GetWeapon()->GetWeaponType();
    state->weapon = (uint8_t)(weapon > WEAPONTYPE_UNARMED && weapon < WEAPONTYPE_LAST_WEAPONTYPE ? weapon : 0);
    CTaskSimpleUseGun *gun = ped->GetPedIntelligence()->GetTaskUseGun();
    if (gun != NULL && !gun->GetIsFinished() && gun->GetWeaponInfo() != NULL && !ped->m_nPedFlags.bInVehicle &&
        !dying && IsAimed(weapon)) {
        int command = gun->GetCurrentCommand();
        if (command == GCOMMAND_AIM || command == GCOMMAND_FIRE || command == GCOMMAND_FIREBURST ||
            command == GCOMMAND_RELOAD) {
            float range = gun->GetWeaponInfo()->GetWeaponRange();
            CVector from = ped->GetPosition() + CVector(0.0f, 0.0f, ATTACK_GUN_HEIGHT);
            CVector start, target;
            CEntity *locked = ped->GetWeaponLockOnTarget();
            if (TheCamera.Using1stPersonWeaponMode())
                // through a scope or a sight: where the camera looks
                target = TheCamera.Cams[TheCamera.ActiveCam].Source + TheCamera.Cams[TheCamera.ActiveCam].Front * range;
            else if (locked != NULL)
                target = locked->GetPosition();
            else if (TheCamera.Cams[0].Mode == CCam::MODE_AIMWEAPON)
                TheCamera.Find3rdPersonCamTargetVector(range, from, start, target);
            else
                target = from + ped->GetMatrix().GetForward() * range;
            state->aim[0] = target.x;
            state->aim[1] = target.y;
            state->aim[2] = target.z;
            state->flags |= MP_STATE_AIMING;
            if (gun->GetIsFiring())
                state->flags |= MP_STATE_FIRING;
        }
    }
    // Throwing what it holds, from the wind-up on: the others play the gesture (what is thrown is said apart, when
    // it leaves the hand).
    CTask *attack = ped->GetPedIntelligence()->GetTaskSecondaryAttack();
    if (attack != NULL && attack->GetTaskType() == CTaskTypes::TASK_SIMPLE_THROW && !ped->m_nPedFlags.bInVehicle &&
        !dying && !(state->flags & MP_STATE_AIMING)) {
        CVector ahead = ped->GetPosition() + ped->GetMatrix().GetForward() * 10.0f;
        state->aim[0] = ahead.x;
        state->aim[1] = ahead.y;
        state->aim[2] = ahead.z;
        state->flags |= MP_STATE_AIMING | MP_STATE_FIRING;
    }
    // Reloading is the weapon's own state: its clip is empty, and it's filled when the time is up.
    if (IsAimed(weapon) && !ped->m_nPedFlags.bInVehicle && !dying &&
        ped->GetWeapon()->GetWeaponState() == WEAPONSTATE_RELOADING)
        state->flags |= MP_STATE_RELOADING;
    // Its fight, with its fists or what's in them: the last command it gave it, and how many it has given.
    if (ped->GetPedIntelligence()->GetTaskFighting() != NULL && !ped->m_nPedFlags.bInVehicle && !dying) {
        state->flags |= MP_STATE_FIGHTING;
        state->fight = fightCommand;
        state->strike = fightStrike;
    }
    return 1;
}

// The local player sets out for a passenger's seat of the nearest vehicle: the free one whose door is nearest, by
// the game's own task (the story has no key for it: its player only drives). Says whether it found one.
int MpGameEnterAsPassenger(void)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL || ped->m_nPedFlags.bInVehicle || IsDying(ped) || localDead ||
        ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_ENTER_CAR_AS_PASSENGER) != NULL ||
        ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_ENTER_CAR_AS_DRIVER) != NULL)
        return 0;
    CVehicle *nearest = NULL;
    int seat = -1;
    float nearestDistance = kPassengerReach * 2.0f;
    for (int i = 0; i < CPools::GetVehiclePool().GetSize(); i++) {
        CVehicle *vehicle = CPools::GetVehiclePool().GetSlot(i);
        if (vehicle == NULL || !IsDrivableClass(vehicle->GetVehicleType()) || vehicle->GetStatus() == STATUS_WRECKED)
            continue;
        if ((vehicle->GetPosition() - ped->GetPosition()).Magnitude() > kPassengerReach + 5.0f)
            continue;
        if (vehicle->m_eDoorLockState == CARLOCK_LOCKED)
            continue;
        for (int passenger = 0; passenger < vehicle->m_nMaxPassengers; passenger++) {
            // A free seat first. With none, the seat of the nearest door though a player is in it: the game's
            // own task then pulls that player out before it sits (CTaskComplexEnterCar drags out whoever is in
            // the seat it goes for, a passenger as it does a driver), and the server settles whose the seat is.
            CPed *holder = vehicle->pPassengers[passenger];
            if (holder != NULL && !holder->IsPlayer())
                continue;
            int door = CCarEnterExit::ComputeTargetDoorToEnterAsPassenger(*vehicle, passenger);
            float distance = (CCarEnterExit::GetPositionToOpenCarDoor(*vehicle, door) - ped->GetPosition()).Magnitude();
            if (holder != NULL)
                distance += kPassengerReach;  // any free seat in reach comes before a taken one
            if (distance < nearestDistance) {
                nearestDistance = distance;
                nearest = vehicle;
                seat = passenger;
            }
        }
    }
    if (nearest == NULL)
        return 0;
    passengerSeat = seat + 1;
    // (the task's "seat" is a door: 0 is "the nearest free one", which a taken seat isn't)
    CTask *task = new CTaskComplexEnterCarAsPassenger(
        nearest, CCarEnterExit::ComputeTargetDoorToEnterAsPassenger(*nearest, seat), false);
    CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
    ped->GetPedIntelligence()->AddEvent(event, false);
    return 1;
}

// Being pulled out of a vehicle by whoever takes its seat, as the game plays it.
static bool IsBeingPulledOut(CPed *ped)
{
    CPedIntelligence *intelligence = ped->GetPedIntelligence();
    return intelligence->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_CAR_SLOW_BE_DRAGGED_OUT) != NULL ||
           intelligence->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_CAR_SLOW_BE_DRAGGED_OUT_AND_STAND_UP) != NULL ||
           intelligence->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_CAR_QUICK_BE_DRAGGED_OUT) != NULL ||
           intelligence->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_CAR_SLOW_BE_DRAGGED_OUT) != NULL ||
           intelligence->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_CAR_QUICK_BE_DRAGGED_OUT) != NULL;
}

static void PutLocalOut(void);

// The server says the seat the local player has or goes for isn't its own. When a player is taking it from it (it
// is being pulled out, or that player is at its door here), the game plays that to its end; otherwise it's put
// on foot there and then.
void MpGameLocalLeaveVehicle(void)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL)
        return;
    CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
    if (vehicle != NULL && vehicle->pDriver == ped) {
        if (IsBeingPulledOut(ped))
            return;
        uint32 now = CTimer::GetTimeInMilliseconds();
        for (int slot = MP_FIRST_REMOTE_PLAYER; slot < WORLD_MAX_PLAYERS; slot++) {
            if (remoteStage[slot] == STAGE_ENTERING && remoteSeat[slot] == 0 &&
                VehicleAt(remoteVehicle[slot]) == vehicle && now - remoteStageSince[slot] < kEnterMs)
                return;
        }
    }
    PutLocalOut();
}

static void PutLocalOut(void)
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
    bool gunUp = (state->flags & MP_STATE_AIMING) && IsAimed(state->weapon);
    if (gunUp) {
        // Its gun is up: it steps sideways and backwards, facing where it aims. The target button has
        // PlayerControlZelda do that with a gun held in one hand; with one held in both,
        // PlayerControlZeldaWeapon reads the stick in the player's own frame
        pad->NewState.RightShoulder1 = kButtonDown;
        CTaskSimpleUseGun *gun = ped->GetPedIntelligence()->GetTaskUseGun();
        if (gun != NULL && gun->GetWeaponInfo() != NULL && !gun->GetWeaponInfo()->IsWeaponFlagSet(WEAPONINFO_AIMWITHARM)) {
            CVector steered(-CMaths::Sin(state->move_heading), CMaths::Cos(state->move_heading), 0.0f);
            pad->NewState.LeftStickX = (int16)(amount * DotProduct(steered, ped->GetMatrix().GetRight()));
            pad->NewState.LeftStickY = (int16)(-amount * DotProduct(steered, ped->GetMatrix().GetForward()));
        }
    }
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
    if (!(state->flags & MP_STATE_JUMP))
        jumpPlayed[slot] = false;
    else if (IsJumping(ped))
        jumpPlayed[slot] = true;
    else if (!jumpPlayed[slot] && !ped->m_nPedFlags.bIsInTheAir && now - lastJumpPress[slot] > kPressAgainMs) {
        pad->OldState.ButtonSquare = 0;
        pad->NewState.ButtonSquare = kButtonDown;
        lastJumpPress[slot] = now;
    }

    // standing still or aiming, it faces where its own game has it facing
    if (state->move_amount == 0 || gunUp)
        ped->SetDesiredHeading(state->heading);
}

// Puts in the remote player's hands the weapon its own game says it holds.
static void SetWeapon(CPlayerPed *ped, const MpPlayerState *state)
{
    int weapon = state->weapon;
    if (weapon >= WEAPONTYPE_LAST_WEAPONTYPE)
        weapon = WEAPONTYPE_UNARMED;
    if (ped->GetWeapon()->GetWeaponType() != weapon) {
        if (weapon == WEAPONTYPE_UNARMED) {
            ped->SetCurrentWeapon(WEAPONTYPE_UNARMED);
        } else if (LoadWeapon(weapon)) {
            ped->GiveWeapon((eWeaponType)weapon, kRemoteAmmunition, false);
            ped->SetCurrentWeapon((eWeaponType)weapon);
        }
    }
    if (weapon != WEAPONTYPE_UNARMED && ped->GetWeapon()->GetWeaponType() == weapon) {
        CWeapon *held = ped->GetWeapon();
        held->m_nAmmoTotal = kRemoteAmmunition;
        if (held->m_nAmmoInClip < kRemoteClip)
            held->m_nAmmoInClip = kRemoteClip;
    }
}

// Has the remote player raise its gun at the place its own game aims at, and fire while that game fires: the
// game's own gun task, told every frame as CTaskSimplePlayerOnFoot::ProcessPlayerWeapon tells the local player's.
// What its bullets hit here is its own game's to report.
static void SetGun(int slot, CPlayerPed *ped, const MpPlayerState *state)
{
    CPedIntelligence *intelligence = ped->GetPedIntelligence();
    CTaskSimpleUseGun *gun = intelligence->GetTaskUseGun();
    int weapon = ped->GetWeapon()->GetWeaponType();
    // Reloading, as its own game has it: the weapon here is put in the same state, which the game plays (and
    // ends) by itself, and its gun task is told as CTaskSimplePlayerOnFoot::ProcessPlayerWeapon tells it.
    CWeapon *held = ped->GetWeapon();
    bool reloading = (state->flags & MP_STATE_RELOADING) && weapon == state->weapon && IsAimed(weapon);
    if (reloading && !remoteReloading[slot]) {
        held->m_eState = WEAPONSTATE_RELOADING;
        held->m_nTimer = CTimer::GetTimeInMilliseconds() +
                         CWeaponInfo::GetWeaponInfo((eWeaponType)weapon, WEAPONSKILL_STD)->GetWeaponReloadTime();
    }
    remoteReloading[slot] = reloading;
    // (a weapon reloaded with no animation, a rocket launcher, has none for its task to play)
    reloading = reloading && held->GetWeaponState() == WEAPONSTATE_RELOADING &&
                CWeaponInfo::GetWeaponInfo((eWeaponType)weapon, WEAPONSKILL_STD)->IsWeaponFlagSet(WEAPONINFO_RELOAD);
    if (reloading && gun != NULL)
        gun->ControlGun(ped, NULL, GCOMMAND_RELOAD);
    // Throwing: the game's own gesture, begun when its own game begins it. What it would throw at the end of it
    // isn't made (MpGameProjectileHook): the thing thrown comes from the server, as its own game threw it.
    bool throwing = (state->flags & MP_STATE_AIMING) && (state->flags & MP_STATE_FIRING) && weapon == state->weapon &&
                    weapon != WEAPONTYPE_UNARMED &&
                    CWeaponInfo::GetWeaponInfo((eWeaponType)weapon, WEAPONSKILL_STD)->IsWeaponFlagSet(WEAPONINFO_THROW);
    if (throwing && !remoteThrowing[slot] && intelligence->GetTaskSecondaryAttack() == NULL) {
        CTaskSimpleThrowProjectile *task = new CTaskSimpleThrowProjectile(NULL, CVector(0.0f, 0.0f, 0.0f));
        intelligence->AddTaskSecondaryAttack(task);
        task->ControlThrow(true, NULL, NULL);
        fprintf(stderr, "mp: player in slot %d throws\n", slot);
    }
    remoteThrowing[slot] = throwing;
    bool aiming = (state->flags & MP_STATE_AIMING) && weapon == state->weapon && IsAimed(weapon);
    if (!aiming) {
        if (gun != NULL)
            gun->PlayerPassiveControlGun();
        return;
    }
    CVector target(state->aim[0], state->aim[1], state->aim[2]);
    int8 command = reloading ? GCOMMAND_RELOAD : state->flags & MP_STATE_FIRING ? GCOMMAND_FIRE : GCOMMAND_AIM;
    if (intelligence->GetTaskSecondaryAttack() == NULL) {
        intelligence->AddTaskSecondaryAttack(new CTaskSimpleUseGun(NULL, target, command, 1, false));
    } else if (gun != NULL) {
        gun->MpSetTarget(target);
        gun->ControlGun(ped, NULL, command);
    }
}

// Has the remote player fight as its own game has it fight: the game's own fight task, given the commands that
// game gave its own, each once. What its blows hit here is its own game's to report.
static void SetFight(int slot, CPlayerPed *ped, const MpPlayerState *state)
{
    CPedIntelligence *intelligence = ped->GetPedIntelligence();
    CTaskSimpleFight *fight = intelligence->GetTaskFighting();
    if (!(state->flags & MP_STATE_FIGHTING) || !IsMelee(ped->GetWeapon()->GetWeaponType())) {
        if (fight != NULL && remoteFighting[slot])
            fight->ControlFight(NULL, MCOMMAND_END_SLOW);
        remoteFighting[slot] = false;
        return;
    }
    // its first sample of a fight is of the command that started it
    bool given = !remoteFighting[slot] || state->strike != remoteStrike[slot];
    remoteFighting[slot] = true;
    remoteStrike[slot] = state->strike;
    int8 command = MCOMMAND_IDLE;
    if (given && state->fight >= MCOMMAND_BLOCK && state->fight < MCOMMAND_STEALTH_KILL)
        command = (int8)state->fight;
    if (fight != NULL)
        fight->ControlFight(NULL, command);
    else if (command != MCOMMAND_IDLE && intelligence->GetTaskSecondaryAttack() == NULL)
        intelligence->AddTaskSecondaryAttack(new CTaskSimpleFight(NULL, command, PLAYER_FIGHT_IDLE_PERIOD));
}

void MpGameRemoteProjectile(int slot, uint8_t weapon, const float *position, const float *velocity)
{
    CPlayerPed *ped = RemotePed(slot);
    if (ped == NULL)
        return;
    if (weapon == WEAPONTYPE_DETONATOR) {
        Detonate(ped);
        return;
    }
    int projectile = ProjectileOfWeapon(weapon);
    if (!IsThrown(projectile) || !LoadWeapon(weapon))
        return;
    makingPosition = CVector(position[0], position[1], position[2]);
    makingSpeed = CVector(velocity[0], velocity[1], velocity[2]) * (1.0f / kStepsPerSecond);
    CVector direction = makingSpeed;
    if (direction.Magnitude() > 0.0001f)
        direction.Normalise();
    else
        direction = ped->GetMatrix().GetForward();
    makingProjectile = true;
    CProjectileInfo::AddProjectile(ped, (eWeaponType)projectile, makingPosition, 0.0f, &direction, NULL);
    makingProjectile = false;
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
    pad->NewState.LeftStickY = state->lean;
    pad->NewState.RightStickX = state->stick[0];
    pad->NewState.RightStickY = state->stick[1];
    if (state->keys & MP_DRIVE_TURN_LEFT)
        pad->NewState.LeftShoulder2 = kButtonDown;
    if (state->keys & MP_DRIVE_TURN_RIGHT)
        pad->NewState.RightShoulder2 = kButtonDown;
    // (an aeroplane's landing gear is put where its own game has it, not moved again by the key)
    if ((state->keys & MP_DRIVE_SPECIAL) && vehicle->GetVehicleType() != VEHICLE_TYPE_PLANE)
        pad->NewState.ShockButtonR = kButtonDown;
}

static void Place(CPlayerPed *ped, const MpPlayerState *state);

static void PlaceVehicle(CVehicle *vehicle, const MpVehicleState *state)
{
    SetRotation(vehicle->GetMatrix(), state->rotation);
    vehicle->SetPosition(CVector(state->position[0], state->position[1], state->position[2]));
    vehicle->SetMoveSpeed(CVector(state->velocity[0], state->velocity[1], state->velocity[2]) / kStepsPerSecond);
    vehicle->SetTurnSpeed(CVector(state->turn_speed[0], state->turn_speed[1], state->turn_speed[2]) / kStepsPerSecond);
}

// What a vehicle's parts are, packed as the wire has them (mp_core.h). A car's are its damage manager's; a bike
// has two wheels; the others have their health only.
static void ReadDamage(CVehicle *vehicle, MpVehicleState *state)
{
    float health = vehicle->m_nHealth;
    state->health = (uint16_t)(health < 0.0f ? 0.0f : health > 10000.0f ? 10000.0f : health);
    state->flags = vehicle->GetStatus() == STATUS_WRECKED ? MP_VEHICLE_WRECKED : 0;
    if (vehicle->m_nPhysicalFlags.bIsInWater)
        state->flags |= MP_VEHICLE_IN_WATER;  // for the gamemode: a car in the water is out of a race
    state->panels = state->doors = 0;
    state->engine = state->wheels = state->lights = 0;
    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
        const CDamageManager &damage = ((CAutomobile *)vehicle)->Damage;
        state->panels = damage.m_Panels & 0x0fffffff;
        for (int door = 0; door < MAX_DOORS; door++) {
            uint32 status = damage.GetDoorStatus((eDoors)door);
            state->doors |= (status > DT_DOOR_MISSING ? DT_DOOR_MISSING : status) << (door * 3);
        }
        for (int wheel = 0; wheel < MAX_WHEELS; wheel++) {
            uint32 status = damage.GetWheelStatus(wheel);
            state->wheels |= (status > DT_WHEEL_MISSING ? DT_WHEEL_MISSING : status) << (wheel * 2);
        }
        for (int light = 0; light < MAX_LIGHTS; light++)
            state->lights |= (damage.GetLightStatus((eLights)light) != DT_LIGHT_OK ? DT_LIGHT_SMASHED : DT_LIGHT_OK)
                             << (light * 2);
        uint32 engine = damage.GetEngineStatus();
        state->engine = (uint8_t)(engine > DT_ENGINE_MAX ? DT_ENGINE_MAX : engine);
    } else if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_BIKE) {
        CBike *bike = (CBike *)vehicle;
        for (int wheel = 0; wheel < NUM_BIKE_WHEELS; wheel++) {
            uint32 status = bike->m_nWheelStatus[wheel];
            state->wheels |= (status > DT_WHEEL_MISSING ? DT_WHEEL_MISSING : status) << (wheel * 2);
        }
    }
}

// how fast a rotor or a propeller turns (a step's turn, in radians) when the wire's spin is full
static const float kSpinFull = 0.5f;
// the wire's turret angles to a radian
static const float kGunScale = 10000.0f;

// A helicopter's rotor turns as the game's second "wheel" does (CHeli::ProcessControl).
static float *SpinOf(CVehicle *vehicle)
{
    if (vehicle->GetVehicleType() == VEHICLE_TYPE_HELI)
        return &((CHeli *)vehicle)->m_aWheelAngularVelocity[1];
    if (vehicle->GetVehicleType() == VEHICLE_TYPE_PLANE)
        return &((CPlane *)vehicle)->m_fEngineSpeed;
    return NULL;
}

// A vehicle's moving parts, as the wire has them (mp_core.h). tow is the towed vehicle's handle plus one here: the
// client makes it the server's id.
static void ReadParts(CVehicle *vehicle, MpVehicleState *state)
{
    state->spin = 0;
    state->gear = 0;
    state->part = 0;
    state->gun[0] = state->gun[1] = 0;
    state->tow = 0;
    if (float *spin = SpinOf(vehicle)) {
        float turns = CMaths::Abs(*spin) / kSpinFull * 255.0f + 0.5f;
        state->spin = (uint8_t)(turns > 255.0f ? 255.0f : turns);
    }
    if (vehicle->GetVehicleType() == VEHICLE_TYPE_PLANE) {
        float gear = CMaths::Max(-1.0f, CMaths::Min(1.0f, ((CPlane *)vehicle)->m_fLGearAngle));
        // on its way, it never reads as down or up
        int wire = (int)(gear * 127.0f);
        if (wire == 0 && gear != 0.0f)
            wire = gear > 0.0f ? 1 : -1;
        if (wire == 127 && gear != 1.0f)
            wire = 126;
        state->gear = (int8_t)wire;
    }
    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
        CAutomobile *car = (CAutomobile *)vehicle;
        state->part = car->m_nSuspensionHydraulics;
        state->gun[0] = (int16_t)(CMaths::Max(-3.2f, CMaths::Min(3.2f, car->GunOrientation)) * kGunScale);
        state->gun[1] = (int16_t)(CMaths::Max(-3.2f, CMaths::Min(3.2f, car->GunElevation)) * kGunScale);
        if (vehicle->hFlagsLocal & HF_HYDRAULICS_INSTALLED)
            state->flags |= MP_VEHICLE_HYDRAULICS;
        if ((vehicle->hFlagsLocal & HF_NOS_INSTALLED) && car->m_fTyreTemp < 0.0f)
            state->flags |= MP_VEHICLE_NITRO;
    }
    if (vehicle->m_pVehicleBeingTowed != NULL)
        state->tow = (uint32_t)CPools::GetVehiclePool().GetIndex(vehicle->m_pVehicleBeingTowed) + 1;
}

// Gives a vehicle another game simulates the moving parts that game says it has. Its rotor, its gear, its arm and
// its turret are put where they are there; hydraulics are fitted as the garage fits them; its nitro burns as the
// game burns it; and what it tows (tow: the handle plus one) is hooked up or let go by the game's own tow link.
static void ShowParts(CVehicle *vehicle, const MpVehicleState *state)
{
    if (float *spin = SpinOf(vehicle))
        *spin = (*spin < 0.0f ? -1.0f : 1.0f) * state->spin / 255.0f * kSpinFull;
    if (vehicle->GetVehicleType() == VEHICLE_TYPE_PLANE) {
        CPlane *plane = (CPlane *)vehicle;
        float gear = state->gear / 127.0f;
        if (gear == 0.0f) {
            if (plane->m_fLGearAngle != 0.0f)
                plane->SetGearDown();
        } else {
            if (plane->m_fLGearAngle == 0.0f)
                plane->SetGearUp();  // its wheels are away from the moment it starts
            plane->m_fLGearAngle = gear;
        }
    }
    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
        CAutomobile *car = (CAutomobile *)vehicle;
        car->m_nSuspensionHydraulics = state->part;
        car->GunOrientation = state->gun[0] / kGunScale;
        car->GunElevation = state->gun[1] / kGunScale;
        bool fitted = (vehicle->hFlagsLocal & HF_HYDRAULICS_INSTALLED) != 0;
        if (((state->flags & MP_VEHICLE_HYDRAULICS) != 0) != fitted) {
            if (fitted) {
                vehicle->RemoveVehicleUpgrade(MI_HYDRAULICS);
            } else {
                if (!CStreaming::HasModelLoaded(MI_HYDRAULICS)) {
                    CStreaming::RequestModel(MI_HYDRAULICS, STRFLAG_FORCE_LOAD | STRFLAG_PRIORITY_LOAD);
                    CStreaming::LoadAllRequestedModels(true);
                }
                if (CStreaming::HasModelLoaded(MI_HYDRAULICS))
                    vehicle->AddVehicleUpgrade(MI_HYDRAULICS);
            }
        }
        if (state->flags & MP_VEHICLE_NITRO) {
            if (!(vehicle->hFlagsLocal & HF_NOS_INSTALLED))
                car->NitrousControl(1);
            if (car->m_fTyreTemp >= 0.0f)
                car->m_fTyreTemp = -0.000001f;  // as CAutomobile::NitrousControl lights it
        } else if ((vehicle->hFlagsLocal & HF_NOS_INSTALLED) && car->m_fTyreTemp < 0.0f) {
            car->m_fTyreTemp = 0.000001f;  // as it leaves it burnt out
        }
    }
    CVehicle *towed = state->tow != 0 ? VehicleAt((int)state->tow - 1) : NULL;
    if (vehicle->m_pVehicleBeingTowed != towed) {
        if (vehicle->m_pVehicleBeingTowed != NULL)
            vehicle->m_pVehicleBeingTowed->BreakTowLink();
        if (towed != NULL && towed != vehicle) {
            if (towed->m_pTowingVehicle != NULL)
                towed->BreakTowLink();
            towed->SetTowLink(vehicle, true);
        }
    }
}

// What a vehicle is beyond its place and its damage: its colours, whether its engine runs, its lights, its horn
// and its siren, and how far its doors stand open.
static void ReadDetails(CVehicle *vehicle, MpVehicleState *state)
{
    state->colours[0] = vehicle->m_colour1;
    state->colours[1] = vehicle->m_colour2;
    state->colours[2] = vehicle->m_colour3;
    state->colours[3] = vehicle->m_colour4;
    if (vehicle->m_nVehicleFlags.bEngineOn)
        state->flags |= MP_VEHICLE_ENGINE;
    if (vehicle->m_nVehicleFlags.bLightsOn)
        state->flags |= MP_VEHICLE_LIGHTS;
    if (vehicle->m_cHorn != 0)
        state->flags |= MP_VEHICLE_HORN;
    if (vehicle->m_nVehicleFlags.bSirenOrAlarm)
        state->flags |= MP_VEHICLE_SIREN;
    state->open = 0;
    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
        CAutomobile *car = (CAutomobile *)vehicle;
        for (int door = 0; door < MAX_DOORS; door++) {
            if (vehicle->IsDoorMissing((eDoors)door))
                continue;
            float ratio = car->Door[door].GetAngleOpenRatio();
            int open = (int)(ratio * 3.0f + 0.5f);
            state->open |= (uint16_t)((open < 0 ? 0 : open > 3 ? 3 : open) << (door * 2));
        }
    }
    ReadParts(vehicle, state);
}

// What ShowDetails last did to each vehicle another game simulates, by its handle: its doors as last put, and its
// horn and siren, which the game asks for when a remote player drives it (MpGameVehicleHornHook).
static std::map<int, uint16_t> shownOpen;
static std::map<int, uint8_t> shownFlags;

// Makes a vehicle another game simulates look and sound as that game says.
static void ShowDetails(int handle, CVehicle *vehicle, const MpVehicleState *state)
{
    if ((state->flags & MP_VEHICLE_WRECKED) || vehicle->GetStatus() == STATUS_WRECKED)
        return;
    vehicle->m_colour1 = state->colours[0];
    vehicle->m_colour2 = state->colours[1];
    vehicle->m_colour3 = state->colours[2];
    vehicle->m_colour4 = state->colours[3];
    vehicle->m_nVehicleFlags.bEngineOn = (state->flags & MP_VEHICLE_ENGINE) != 0;
    // its lights are its own game's to decide, not this game's clock's
    vehicle->OverrideLights = state->flags & MP_VEHICLE_LIGHTS ? FORCE_CAR_LIGHTS_ON : FORCE_CAR_LIGHTS_OFF;
    vehicle->m_nVehicleFlags.bLightsOn = (state->flags & MP_VEHICLE_LIGHTS) != 0;
    vehicle->m_nVehicleFlags.bSirenOrAlarm = (state->flags & MP_VEHICLE_SIREN) != 0;
    if (vehicle->pDriver == NULL || !vehicle->pDriver->IsPlayer())
        vehicle->m_cHorn = state->flags & MP_VEHICLE_HORN ? 1 : 0;
    shownFlags[handle] = state->flags;
    ShowParts(vehicle, state);

    if (vehicle->GetBaseVehicleType() != VEHICLE_TYPE_CAR)
        return;
    CAutomobile *car = (CAutomobile *)vehicle;
    std::map<int, uint16_t>::iterator found = shownOpen.find(handle);
    uint16_t before = found == shownOpen.end() ? 0 : found->second;
    for (int door = 0; door < MAX_DOORS; door++) {
        int open = (state->open >> (door * 2)) & 3;
        if (open == ((before >> (door * 2)) & 3) || vehicle->IsDoorMissing((eDoors)door))
            continue;
        int node = CDamageManager::GetCarNodeIndexFromDoor((eDoors)door);
        if (car->m_aCarNodes[node] != NULL)
            vehicle->OpenDoor(NULL, node, (eDoors)door, open / 3.0f, false);
    }
    shownOpen[handle] = state->open;
}

// Called by the game where a player's vehicle takes its horn and siren from the pad (CVehicle::ProcessSirenAndHorn,
// which reads the local pad whoever drives): a remote player's vehicle has them from its own game, and true.
bool MpGameVehicleHornHook(CVehicle *vehicle)
{
    CPed *driver = vehicle->pDriver;
    if (driver == NULL || !driver->IsPlayer() || !((CPlayerPed *)driver)->GetPlayerData()->m_bMpRemote)
        return false;
    std::map<int, uint8_t>::iterator found = shownFlags.find(CPools::GetVehiclePool().GetIndex(vehicle));
    uint8_t flags = found == shownFlags.end() ? 0 : found->second;
    vehicle->m_cHorn = flags & MP_VEHICLE_HORN ? 1 : 0;
    vehicle->m_nVehicleFlags.bSirenOrAlarm = (flags & MP_VEHICLE_SIREN) != 0;
    return true;
}

// The world's clock and weather, as the server says: the clock is set when it's more than two minutes off (it runs
// a minute a second in every game), and the weather comes at once the first time, then as the game changes it.
void MpGameSetWorld(uint8_t hour, uint8_t minute, uint8_t weather)
{
    int off = (int)CClock::GetGameClockHours() * 60 + CClock::GetGameClockMinutes() - ((int)hour * 60 + minute);
    if (off < 0)
        off = -off;
    if (off > 720)
        off = 1440 - off;
    if (off > 2)
        CClock::SetGameClock(hour, minute, 0);
    static bool told = false;
    if (!told)
        CWeather::ForceWeatherNow(weather);
    else if (CWeather::ForcedWeatherType != weather)
        CWeather::ForceWeather(weather);
    told = true;
}

// The parts last put on each vehicle another game simulates, by its handle: only what changed is done again.
static std::map<int, MpVehicleState> shownDamage;

// Makes a vehicle another game simulates what that game says it is: its health, its parts, and a wreck when it
// blew up there. The game's own code does each part (the damaged model, the door off its hinges, the explosion);
// `quiet` when the vehicle is made already so, with nothing flying off it.
static void ShowDamage(int handle, CVehicle *vehicle, const MpVehicleState *state, bool quiet)
{
    std::map<int, MpVehicleState>::iterator found = shownDamage.find(handle);
    if (found == shownDamage.end()) {
        MpVehicleState now = {};
        ReadDamage(vehicle, &now);
        found = shownDamage.insert(std::make_pair(handle, now)).first;
    }
    MpVehicleState &shown = found->second;

    if (state->flags & MP_VEHICLE_WRECKED) {
        if (vehicle->GetStatus() != STATUS_WRECKED) {
            vehicle->m_nVehicleFlags.bCanBeDamaged = true;
            vehicle->BlowUpCar(NULL, false);
        }
        shown = *state;
        return;
    }
    if (vehicle->GetStatus() == STATUS_WRECKED)
        return;  // it blew up here first (it was burning): its own game says so next
    vehicle->m_nHealth = (float)state->health;

    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_BIKE) {
        CBike *bike = (CBike *)vehicle;
        for (int wheel = 0; wheel < NUM_BIKE_WHEELS; wheel++)
            bike->m_nWheelStatus[wheel] = (state->wheels >> (wheel * 2)) & 3;
        shown = *state;
        return;
    }
    if (vehicle->GetBaseVehicleType() != VEHICLE_TYPE_CAR) {
        shown = *state;
        return;
    }
    if (state->panels == shown.panels && state->doors == shown.doors && state->wheels == shown.wheels &&
        state->lights == shown.lights && state->engine == shown.engine)
        return;

    CAutomobile *car = (CAutomobile *)vehicle;
    CDamageManager &damage = car->Damage;
    bool plane = vehicle->GetVehicleType() == VEHICLE_TYPE_PLANE;
    // Mended there (a garage, a cheat): a part in a better state than it was shown in. The game mends the whole
    // vehicle, and what is still damaged is put back.
    bool mended = false;
    for (int door = 0; door < MAX_DOORS; door++)
        mended |= ((state->doors >> (door * 3)) & 7) < ((shown.doors >> (door * 3)) & 7);
    for (int wheel = 0; wheel < MAX_WHEELS; wheel++)
        mended |= ((state->wheels >> (wheel * 2)) & 3) < ((shown.wheels >> (wheel * 2)) & 3);
    for (int light = 0; light < MAX_LIGHTS; light++)
        mended |= ((state->lights >> (light * 2)) & 3) < ((shown.lights >> (light * 2)) & 3);
    if (!plane)
        for (int panel = 0; panel < MAX_PANELS; panel++)
            mended |= ((state->panels >> (panel * 4)) & 15) < ((shown.panels >> (panel * 4)) & 15);
    if (mended) {
        vehicle->Fix();
        ReadDamage(vehicle, &shown);
        quiet = true;
    }

    for (int door = 0; door < MAX_DOORS; door++) {
        uint32 status = (state->doors >> (door * 3)) & 7;
        if (status != ((shown.doors >> (door * 3)) & 7)) {
            damage.SetDoorStatus((eDoors)door, status);
            car->SetDoorDamage((eDoors)door, quiet);
        }
    }
    if (plane) {
        damage.m_Panels = state->panels;  // an aeroplane's parts: their state, not yet what they look like
    } else {
        for (int panel = 0; panel < MAX_PANELS; panel++) {
            uint32 status = (state->panels >> (panel * 4)) & 15;
            if (status != ((shown.panels >> (panel * 4)) & 15)) {
                damage.SetPanelStatus(panel, status);
                if (panel == FRONT_BUMPER || panel == REAR_BUMPER)
                    car->SetBumperDamage((ePanels)panel, quiet);
                else
                    car->SetPanelDamage((ePanels)panel, quiet);
            }
        }
    }
    for (int wheel = 0; wheel < MAX_WHEELS; wheel++)
        damage.SetWheelStatus(wheel, (state->wheels >> (wheel * 2)) & 3);
    for (int light = 0; light < MAX_LIGHTS; light++)
        damage.SetLightStatus((eLights)light, (state->lights >> (light * 2)) & 3);
    damage.SetEngineStatus(state->engine);
    shown = *state;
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
    ReadDamage(vehicle, state);
    ReadDetails(vehicle, state);
    *model = (uint16_t)vehicle->GetModelIndex();
    return 1;
}

void MpGameVehicleHit(int handle, int shooter, uint8_t weapon, uint8_t part, uint16_t damage, const float *place)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL || IsSimulatedElsewhere(vehicle) || vehicle->GetStatus() == STATUS_WRECKED)
        return;
    CPlayerPed *by = RemotePed(shooter);
    applyingVehicleHit = true;
    if (part >= 1 && part <= 4) {
        vehicle->BurstTyre((uint8)(COLPOINT_PIECETYPE_FRONTLEFTWHEEL + part - 1), true);
    } else {
        // a blast is the game's explosion, whatever was thrown
        bool blast = IsThrown(weapon) || weapon == WEAPONTYPE_ROCKETLAUNCHER || weapon == WEAPONTYPE_ROCKETLAUNCHER_HS;
        vehicle->InflictDamage(by, blast ? WEAPONTYPE_EXPLOSION : (eWeaponType)weapon, (float)damage,
                               CVector(place[0], place[1], place[2]));
    }
    applyingVehicleHit = false;
}

// The vehicle's doors as the server has them for this player: locked, the game itself lets nobody in (its own
// lock, as a parked car's in the story), and a player inside still gets out.
void MpGameVehicleLock(int handle, int locked)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    eCarLockState lock = locked ? CARLOCK_LOCKED : CARLOCK_UNLOCKED;
    if (vehicle->m_eDoorLockState != lock)
        vehicle->SetCarDoorLocks(lock);
}

void MpGameVehicleSetOwned(int handle, int owned)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    // Nothing in this game damages a vehicle another game simulates: its damage is that game's to report, and
    // comes with its synchronisation.
    bool proof = !owned;
    if (owned) {
        shownDamage.erase(handle);  // its parts are this game's to change now
        vehicle->OverrideLights = NO_CAR_LIGHT_OVERRIDE;  // and its lights its clock's
    }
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
    if ((!IsDrivableClass(vehicleClass) && vehicleClass != VEHICLE_TYPE_TRAILER) ||
        CPools::GetVehiclePool().GetNoOfFreeSpaces() < 8)  // room left for the game's own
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
    case VEHICLE_TYPE_TRAILER:
        vehicle = new CTrailer(model, MISSION_VEHICLE);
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
    shownDamage.erase(handle);
    shownOpen.erase(handle);
    shownFlags.erase(handle);
    ShowDamage(handle, vehicle, state, true);
    ShowDetails(handle, vehicle, state);
    return handle;
}

// Closes a share of the gap to where its own game has it: its place and its orientation, and how it moves and
// turns, so that what's left to close doesn't grow back.
int MpGameVehicleUpdate(int handle, const MpVehicleState *state, float strength)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return 0;
    ShowDamage(handle, vehicle, state, false);
    ShowDetails(handle, vehicle, state);
    if (strength <= 0.0f)
        return 1;
    CVector target(state->position[0], state->position[1], state->position[2]);
    CVector gap = target - vehicle->GetPosition();
    if (gap.Magnitude() > kVehicleJumpDistance) {
        PlaceVehicle(vehicle, state);
        return 1;
    }
    float share = strength * kCorrectionRate * CTimer::GetTimeStep() / kStepsPerSecond;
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

// The game keeps, for each thing that moves, the hardest blow of its last step and what gave it
// (CPhysical::SetDamagedPieceRecord): the impulse, which over the mass is the change of speed.
float MpGameVehicleImpact(int handle, int *otherHandle)
{
    *otherHandle = -1;
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL || vehicle->GetDamageEntity() == NULL || vehicle->GetMass() <= 0.0f)
        return 0.0f;
    CEntity *other = vehicle->GetDamageEntity();
    if (other->GetIsTypeVehicle())
        *otherHandle = CPools::GetVehiclePool().GetIndex((CVehicle *)other);
    else if (other->GetIsTypePed())
        return 0.0f;  // a ped doesn't stop a car
    return vehicle->GetDamageImpulseMagnitude() / vehicle->GetMass() * kStepsPerSecond;
}

// how each vehicle moved and turned when it was last noted (MpGameVehicleMark), by its handle
struct MarkedSpeed {
    CVector move;
    CVector turn;
};
static std::map<int, MarkedSpeed> markedSpeeds;

void MpGameVehicleMark(int handle)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL) {
        markedSpeeds.erase(handle);
        return;
    }
    MarkedSpeed &marked = markedSpeeds[handle];
    marked.move = vehicle->GetMoveSpeed();
    marked.turn = vehicle->GetTurnSpeed();
}

int MpGameVehicleChange(int handle, float *push, float *spin)
{
    CVehicle *vehicle = VehicleAt(handle);
    std::map<int, MarkedSpeed>::iterator marked = markedSpeeds.find(handle);
    if (vehicle == NULL || marked == markedSpeeds.end())
        return 0;
    CVector moved = (vehicle->GetMoveSpeed() - marked->second.move) * kStepsPerSecond;
    CVector turned = (vehicle->GetTurnSpeed() - marked->second.turn) * kStepsPerSecond;
    push[0] = moved.x, push[1] = moved.y, push[2] = moved.z;
    spin[0] = turned.x, spin[1] = turned.y, spin[2] = turned.z;
    return 1;
}

void MpGameVehicleKick(int handle, const float *push, const float *spin, const float *shift)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    vehicle->SetMoveSpeed(vehicle->GetMoveSpeed() + CVector(push[0], push[1], push[2]) / kStepsPerSecond);
    vehicle->SetTurnSpeed(vehicle->GetTurnSpeed() + CVector(spin[0], spin[1], spin[2]) / kStepsPerSecond);
    vehicle->SetPosition(vehicle->GetPosition() + CVector(shift[0], shift[1], shift[2]));
}

void MpGameVehicleSet(int handle, const MpVehicleState *state)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle != NULL)
        PlaceVehicle(vehicle, state);
}

int MpGameVehicleTowedBy(int handle)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL || vehicle->m_pTowingVehicle == NULL)
        return -1;
    return CPools::GetVehiclePool().GetIndex(vehicle->m_pTowingVehicle);
}

void MpGameVehicleParts(int handle, float *parts)
{
    for (int i = 0; i < MP_VEHICLE_PARTS; i++)
        parts[i] = 0.0f;
    parts[6] = -1.0f;
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    if (float *spin = SpinOf(vehicle))
        parts[0] = *spin;
    if (vehicle->GetVehicleType() == VEHICLE_TYPE_PLANE)
        parts[1] = ((CPlane *)vehicle)->m_fLGearAngle;
    if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
        CAutomobile *car = (CAutomobile *)vehicle;
        parts[2] = car->m_nSuspensionHydraulics;
        parts[3] = car->GunOrientation;
        parts[4] = car->GunElevation;
        parts[5] = car->m_fTyreTemp < 0.0f ? 1.0f : 0.0f;
    }
    if (vehicle->m_pVehicleBeingTowed != NULL)
        parts[6] = (float)CPools::GetVehiclePool().GetIndex(vehicle->m_pVehicleBeingTowed);
}

// The game's own way of having one thing go through another (CPhysical::m_pNOCollisionVehicle, which
// CVehicle::SpecialEntityPreCollisionStuff reads for both of the two).
void MpGameVehiclePass(int handle, int through)
{
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle != NULL)
        vehicle->m_pNOCollisionVehicle = through >= 0 ? VehicleAt(through) : NULL;
}

// The game steps what moves in the order of its list of moving things, newest first, and the order counts: of
// two cars that crash, the one stepped first turns more (the first pass has the blow's torque, the next ones
// don't: CWorld::Process). Each game makes its own car before it makes the others', so the same crash went two
// ways in two games. The world's vehicles are put in the list in one order for every game: the server's ids'.
void MpGameVehicleOrder(const int *handles, int count)
{
    for (int i = count - 1; i >= 0; i--) {
        CVehicle *vehicle = VehicleAt(handles[i]);
        if (vehicle == NULL || vehicle->m_pMovingListNode == NULL)
            continue;  // at rest: the game puts it back in the list when it moves
        if (vehicle->m_pTowingVehicle != NULL)
            continue;  // towed: it goes with the one that tows it
        // what it tows is stepped right after it, as the game has the two when it hooks them up
        // (CTrailer::SetTowLink)
        CVehicle *towed = vehicle->m_pVehicleBeingTowed;
        if (towed != NULL && towed->m_pMovingListNode != NULL) {
            towed->RemoveFromMovingList();
            towed->AddToMovingList();
        }
        vehicle->RemoveFromMovingList();
        vehicle->AddToMovingList();  // at the head: the last put there is the first stepped
    }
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
    shownDamage.erase(handle);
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
    remoteLean[slot] = false;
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
            if (!IsBeingPulledOut(ped))
                ped->GetPedIntelligence()->AddTaskPrimaryMaybeInGroup(
                    new CTaskComplexLeaveCar(leaving, 0, 0, true, false), false);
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
            // Somebody else is in that seat here, or this player is being pulled out of it. The one that was
            // getting in took it, as the server has it: whoever is left in it is put out. The one that lost it
            // stays out until its own game says so too.
            CPed *holder = seat == 0 ? vehicle->pDriver : vehicle->pPassengers[seat - 1];
            bool taken = holder != NULL && holder != ped;
            if (taken && remoteStage[slot] == STAGE_ENTERING && remoteVehicle[slot] == vehicleHandle) {
                if (holder == FindPlayerPed())
                    PutLocalOut();
                else
                    WarpOut(holder, vehicle);
            } else if (taken || IsBeingPulledOut(ped)) {
                pad->OldState = pad->NewState;
                pad->NewState.Clear();
                return false;
            }
            WarpIn(ped, vehicle, seat);
        }
        if (remoteStage[slot] != STAGE_SEATED || remoteVehicle[slot] != vehicleHandle)
            SetStage(slot, STAGE_SEATED, vehicleHandle, seat);
        remoteDriveBy[slot] = 0;
        // what it shoots with from its seat
        SetWeapon(ped, state);
        if (there)
            PutSeatedGunAway(ped);
        remoteLean[slot] = seat != 0 && (state->flags & MP_STATE_AIMING) && IsLeanWeapon(state->weapon);
        remoteLeanTarget[slot] = CVector(state->aim[0], state->aim[1], state->aim[2]);
        if (seat == 0) {
            remoteDriveBy[slot] = state->flags & (MP_STATE_LOOK_LEFT | MP_STATE_LOOK_RIGHT | MP_STATE_FIRING);
            SetDrivingCommands(slot, vehicle, state);
            // (its doors aren't locked: a passenger gets in, and a player can pull it out and take the wheel, which
            // the server settles)
        } else {
            pad->OldState = pad->NewState;
            pad->NewState.Clear();
            // leaning out, its fire is the pad's circle, as CTaskSimpleGangDriveBy reads it
            if (remoteLean[slot] && (state->flags & MP_STATE_FIRING))
                pad->NewState.ButtonCircle = kButtonDown;
        }
        return false;
    }

    if ((state->flags & MP_STATE_ENTERING) && vehicle != NULL && !sat) {
        if (remoteStage[slot] != STAGE_ENTERING || remoteVehicle[slot] != vehicleHandle) {
            ped->GetPedIntelligence()->FlushImmediately(false);
            ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
            CTask *task = state->seat == 0
                              ? (CTask *)new CTaskComplexEnterCarAsDriver(vehicle)
                              : (CTask *)new CTaskComplexEnterCarAsPassenger(
                                    vehicle, CCarEnterExit::ComputeTargetDoorToEnterAsPassenger(*vehicle, state->seat - 1),
                                    false);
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
        // Thrown off (a bike that fell, a quad that rolled): it didn't get out, so it isn't shown stepping off. It
        // is where its own game has it at once, moving as it moves there, and down as that game says.
        // (Its own game may have it a few frames in the task that knocks it off before it's down: by then it's
        // stepping off here, which this cuts short.)
        if ((state->flags & MP_STATE_BODY) && state->body == MP_BODY_DOWN) {
            if (leaving->pDriver == ped)
                leaving->SetCarDoorLocks(CARLOCK_UNLOCKED);
            WarpOut(ped, leaving);
            Place(ped, state);
            ped->SetMoveSpeed(CVector(state->velocity[0], state->velocity[1], state->velocity[2]) / kStepsPerSecond);
            SetStage(slot, STAGE_FOOT, -1, 0);
            fprintf(stderr, "mp: player in slot %d was thrown off its vehicle\n", slot);
            return true;
        }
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
        // out of the seat: the rest of getting out (closing the door) plays before it's moved again, unless it
        // was thrown off and is down
        bool down = (state->flags & MP_STATE_BODY) && state->body == MP_BODY_DOWN;
        if (down) {
            ped->GetPedIntelligence()->FlushImmediately(false);
            ped->GetPedIntelligence()->AddTaskDefault(new CTaskSimplePlayerOnFoot(), false);
            Place(ped, state);
            fprintf(stderr, "mp: player in slot %d was thrown off its vehicle\n", slot);
        } else if (ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_COMPLEX_LEAVE_CAR) != NULL &&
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

// A remote player's reaction to a hit, as its own game played it: the fall or the flinch the game has for it. What
// names the animation comes from another game, and is checked before the game is asked for it.
static void PlayReaction(int slot, CPlayerPed *ped, const MpPlayerState *state)
{
    int group = state->reaction_group;
    int anim = state->reaction & ~MP_REACTION_FALLS;
    bool falls = (state->reaction & MP_REACTION_FALLS) != 0;
    if (ped->m_nPedFlags.bInVehicle || group >= CAnimManager::GetNumAnimAssocDefinitions() ||
        !CAnimManager::GetAnimBlendAssoc((AssocGroupId)group)->MpHasAnimation((uint32)anim))
        return;
    fprintf(stderr, "mp: player in slot %d reacts with %d of group %d%s\n", slot, anim, group, falls ? ", down" : "");
    CPedIntelligence *intelligence = ped->GetPedIntelligence();
    if (falls) {
        intelligence->AddTaskPhysResponse(new CTaskComplexFallAndGetUp((AnimationId)anim, (AssocGroupId)group, 500),
                                          false);
        return;
    }
    // as CEventHandler::ComputeDamageResponse: an animation flagged USER3 is blended over what it's doing, the
    // others are played by a task
    CAnimBlendStaticAssociation *association = CAnimManager::GetAnimAssociation((AssocGroupId)group, (AnimationId)anim);
    if (association->IsFlagSet(ABA_FLAG_USER3)) {
        CAnimBlendAssociation *played;
        if (anim >= ANIM_STD_HITBYGUN_FRONT && anim <= ANIM_STD_HITBYGUN_RIGHT && group == ANIM_STD_PED) {
            played = RpAnimBlendClumpGetAssociation((RpClump *)ped->m_pRwObject, (AnimationId)anim);
            if (played == NULL)
                played = CAnimManager::AddAnimation((RpClump *)ped->m_pRwObject, (AssocGroupId)group, (AnimationId)anim);
            played->SetBlendAmount(0.0f);
            played->SetBlendDelta(8.0f);
        } else {
            played = CAnimManager::BlendAnimation((RpClump *)ped->m_pRwObject, (AssocGroupId)group, (AnimationId)anim,
                                                  8.0f);
        }
        if (played != NULL)
            played->SetCurrentTime(0.0f);
    } else {
        CTaskSimpleBeHit *task = new CTaskSimpleBeHit(NULL, PED_SPHERE_CHEST, 0, 0);
        task->AnimAdded((AnimationId)anim, (AssocGroupId)group, false);
        intelligence->AddTaskPhysResponse(task, false);
    }
}

// The game asks a player in the water for its swim's commands (CTaskSimpleSwim::ProcessControlInput). A remote
// player's are what its own game says: the stroke, how far it's pushed, the way it faces and how it leans under
// water. The pad of its slot carries a walk's commands, which a swim reads otherwise.
bool MpGameSwimHook(CPlayerPed *ped, CTaskSimpleSwim *swim)
{
    if (!ped->IsRemote())
        return false;
    int slot = -1;
    for (int i = MP_FIRST_REMOTE_PLAYER; i < WORLD_MAX_PLAYERS; i++) {
        if (CWorld::Players[i].pPed == ped)
            slot = i;
    }
    if (slot < 0)
        return true;
    const MpPlayerState &state = remoteState[slot];
    bool swims = (state.flags & MP_STATE_BODY) && state.body >= MP_BODY_SWIM_IDLE && state.body <= MP_BODY_SWIM_JUMP;
    int theirs = swims ? state.body - MP_BODY_SWIM_IDLE + SWIM_IDLE : SWIM_IDLE;
    float stroke = swims ? state.move_amount / (float)MP_MOVE_AMOUNT_FULL : 0.0f;
    ped->SetDesiredHeading(state.heading);
    if (theirs == SWIM_DIVE || theirs == SWIM_UNDERWATER) {
        if (swim->m_nSwimState <= SWIM_CRAWL) {
            swim->m_nSwimState = SWIM_DIVE;  // the game takes it under from there
            stroke = 0.0f;
        } else if (swim->m_nSwimState == SWIM_UNDERWATER && theirs == SWIM_UNDERWATER) {
            swim->m_fDiveAngle = state.pitch / 127.0f * HALFPI;
        }
    } else {
        if (swim->m_nSwimState == SWIM_UNDERWATER) {
            swim->m_nSwimState = SWIM_IDLE;  // it came up
            swim->m_fDiveSurfaceSpeed = 0.0f;
        }
        if (swim->m_nSwimState <= SWIM_CRAWL)
            swim->m_nSwimState = (int16)(theirs == SWIM_JUMP ? SWIM_JUMP : theirs);
        swim->m_fDiveAngle = 0.0f;
    }
    ped->GetPlayerData()->m_moveBlendRatio = stroke;
    return true;
}

// ---- What the server says a player is at: actions and animations by name

static MpPose poseNow[WORLD_MAX_PLAYERS];
static int poseSerial[WORLD_MAX_PLAYERS];
static bool poseSerialsSet = false;
static bool poseEnded = false, ownJetpackSeen = false;
static int remoteSurf[WORLD_MAX_PLAYERS];

static int SlotOf(CPed *ped)
{
    for (int i = 0; i < WORLD_MAX_PLAYERS; i++) {
        if (CWorld::Players[i].pPed == ped)
            return i;
    }
    return -1;
}

static const struct { const char *library, *name; int flags; } kActionPose[] = {
    {NULL, NULL, 0},                                  // none
    {NULL, NULL, 0},                                  // the jetpack: a task of the game's
    {"PED", "handsup", MP_POSE_FREEZE},               // hands up
    {NULL, NULL, 0},                                  // cuffed: the game has no animation for it
    {NULL, NULL, 0},                                  // the phone: a task of the game's
    {"PED", "SEAT_idle", MP_POSE_LOOP},               // sat
    {"SMOKING", "M_smklean_loop", MP_POSE_LOOP},      // smoking
    {"BAR", "dnk_stndM_loop", MP_POSE_LOOP},          // drinking: a beer, wine, a can
    {"BAR", "dnk_stndM_loop", MP_POSE_LOOP},
    {"BAR", "dnk_stndM_loop", MP_POSE_LOOP},
    {"DANCING", "dnce_M_a", MP_POSE_LOOP},            // the four dances
    {"DANCING", "dnce_M_b", MP_POSE_LOOP},
    {"DANCING", "dnce_M_c", MP_POSE_LOOP},
    {"DANCING", "dnce_M_d", MP_POSE_LOOP},
    {"CARRY", "crry_prtial", MP_POSE_LOOP | MP_POSE_UPPER_BODY},  // carrying
    {"PAULNMAC", "Piss_loop", MP_POSE_LOOP},          // pissing
};

static const int kPoseHolds = 1 << 8;  // beside MP_POSE_*, for PlayNamed

// Plays an animation of the game's by its file's and its own names, as the script's TASK_PLAY_ANIM does
// (Control/script11.cpp). False when the game has no such animation.
static bool PlayNamed(CPed *ped, const char *library, const char *name, int flags)
{
    CAnimBlock *block = CAnimManager::GetAnimationBlock(library);
    if (block == NULL)
        return false;
    if (!block->m_loaded) {
        CStreaming::RequestAnimations(CAnimManager::GetAnimationBlockIndex(library), STRFLAG_MISSION_REQUIRED);
        CStreaming::LoadAllRequestedModels(false);
    }
    if (!block->m_loaded || CAnimManager::GetAnimation(name, block) == NULL)
        return false;
    int32 play = ABA_FLAG_ISPARTIAL;
    if (flags & MP_POSE_LOOP)
        play |= ABA_FLAG_ISLOOPED;
    if (flags & MP_POSE_MOVES)
        play |= ABA_FLAG_CANEXTRACTVELOCITY | ABA_FLAG_CANEXTRACTXVELOCITY;
    if (!(flags & MP_POSE_FREEZE))
        play |= ABA_FLAG_ISFINISHAUTOREMOVE;
    if (flags & MP_POSE_UPPER_BODY)
        play |= ABA_FLAG_USER3;
    // (kPoseHolds: nothing of the game's own takes it off, as the script's TASK_PLAY_ANIM_NON_INTERRUPTABLE: a body
    // in the air would otherwise go back to its fall)
    CTask *task = new CTaskSimpleRunNamedAnim(name, library, play, 4.0f, -1, (flags & kPoseHolds) != 0, false, false, false);
    if (flags & MP_POSE_UPPER_BODY)
        task = new CTaskSimpleAffectSecondaryBehaviour(true, TASK_SECONDARY_PARTIAL_ANIM, task);
    CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
    ped->GetPedIntelligence()->AddEvent(event, false);
    return true;
}

static void StopPose(CPed *ped)
{
    CPedIntelligence *mind = ped->GetPedIntelligence();
    if (CTaskSimpleJetPack *jetpack = mind->GetTaskJetPack())
        jetpack->MpFinish();
    static const int kinds[] = {CTaskTypes::TASK_SIMPLE_NAMED_ANIM, CTaskTypes::TASK_COMPLEX_USE_MOBILE_PHONE};
    for (int kind : kinds) {
        if (CTask *task = mind->FindTaskActiveByType(kind))
            task->MakeAbortable(ped, CTaskComplex::ABORT_PRIORITY_IMMEDIATE, NULL);
    }
    if (CTask *partial = mind->GetTaskSecondary(TASK_SECONDARY_PARTIAL_ANIM))
        partial->MakeAbortable(ped, CTaskComplex::ABORT_PRIORITY_IMMEDIATE, NULL);
}

static bool PoseLasts(const MpPose *pose)
{
    return pose->action != MP_ACTION_NONE || (pose->name[0] != '\0' && (pose->flags & (MP_POSE_LOOP | MP_POSE_FREEZE)));
}

void MpGamePose(int slot, const MpPose *pose)
{
    if (!poseSerialsSet) {
        for (int i = 0; i < WORLD_MAX_PLAYERS; i++)
            poseSerial[i] = -1;
        poseSerialsSet = true;
    }
    CPlayerPed *ped = slot == 0 ? FindPlayerPed() : RemotePed(slot);
    if (slot < 0 || slot >= WORLD_MAX_PLAYERS || ped == NULL || poseSerial[slot] == (int)pose->serial)
        return;
    if (ped->m_nPedFlags.bInVehicle || IsDying(ped) || (slot == 0 && localDead))
        return;  // once it's on its feet
    bool fresh = poseSerial[slot] < 0;
    poseSerial[slot] = pose->serial;
    poseNow[slot] = *pose;
    if (fresh && !PoseLasts(pose))
        return;  // just come into view: what was played once is over
    StopPose(ped);
    if (slot == 0)
        ownJetpackSeen = false;
    const char *library = pose->library, *name = pose->name;
    int flags = pose->flags;
    if (name[0] == '\0' && pose->action < sizeof(kActionPose) / sizeof(kActionPose[0]) &&
        kActionPose[pose->action].name != NULL) {
        library = kActionPose[pose->action].library;
        name = kActionPose[pose->action].name;
        flags = kActionPose[pose->action].flags;
    }
    if (pose->action == MP_ACTION_JETPACK) {
        CTask *task = new CTaskSimpleJetPack(NULL, 10.0f, 0, NULL);
        CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
        ped->GetPedIntelligence()->AddEvent(event, false);
    } else if (pose->action == MP_ACTION_PHONE) {
        CTask *task = new CTaskComplexUseMobilePhone(-1);
        CEventScriptCommand event(TASK_PRIORITY_PRIMARY, task, false);
        ped->GetPedIntelligence()->AddEvent(event, false);
    } else if (name[0] != '\0' && !PlayNamed(ped, library, name, flags)) {
        fprintf(stderr, "mp: no animation %s %s\n", library, name);
    }
    fprintf(stderr, "mp: pose slot %d action %u animation %s %s\n", slot, (unsigned)pose->action, library, name);
}

int MpGameTakePoseEnded(void)
{
    bool ended = poseEnded;
    poseEnded = false;
    return ended ? 1 : 0;
}

// The local player's part of a pose, each frame: the keys that end it, and what it can't do meanwhile.
// The parachute is the game's own script for it (data/script/script.img's player_parachute, which the story starts
// when its player is given one): the fall, the opening, the steering and the landing are exactly the story's. It's
// started here for a player that has a parachute and none running, with the two variables of the story's it reads:
// the player ($2) and its character ($3).
static void OwnParachute(CPlayerPed *ped)
{
    static int index = -2;
    static CRunningScript *running;
    if (index < 0) {
        // (not known while the game is still loading: asked again until it is)
        index = CTheScripts::StreamedScripts.FindStreamedScriptQuiet("player_parachute");
        if (index >= 0)
            fprintf(stderr, "mp: parachute script %d\n", index);
    }
    if (index < 0 || ped == NULL)
        return;
    if (running != NULL) {
        for (CRunningScript *script = CTheScripts::pActiveScripts; script != NULL; script = script->pNext)
            if (script == running && script->bIsThisAStreamedScript)
                return;
        running = NULL;
        fprintf(stderr, "mp: parachute script ended\n");
    }
    if (!ped->DoWeHaveWeaponAvailable(WEAPONTYPE_PARACHUTE) || ped->m_nHealth <= 0.0f)
        return;
    if (!CStreaming::HasScriptLoaded(index)) {
        CStreaming::RequestScript(index, STRFLAG_MISSION_REQUIRED);
        return;
    }
    Int32 *variables = (Int32 *)CTheScripts::ScriptSpace;
    variables[2] = 0;
    variables[3] = CPools::GetPedPool().GetIndex(ped);
    // The script's own settings ($1497 to $1513: its speeds falling and under the canopy) are given their values by
    // the story's first lines, which don't run here: the same values (main.scm, where it sets $1500)
    for (int variable = 1497; variable <= 1513; variable++)
        variables[variable] = 0;
    float *settings = (float *)variables;
    settings[1500] = 5.0f;
    settings[1501] = -5.0f;
    settings[1502] = 8.5f;
    settings[1503] = -1.5f;
    settings[1504] = -30.0f;
    settings[1505] = 32.0f;
    variables[1510] = 1;
    running = CTheScripts::StreamedScripts.StartNewStreamedScript(index);
    fprintf(stderr, "mp: parachute script started %p\n", (void *)running);
}

// A remote player with a parachute: its body plays what its own game's does, and from the opening on it has a
// canopy of its own here, which plays the same. Its fall is its own game's: it moves here at the speed it has there.
static int remoteParachute[WORLD_MAX_PLAYERS];
static CObject *remoteCanopy[WORLD_MAX_PLAYERS];
static int remoteCanopyPlays[WORLD_MAX_PLAYERS];

static void RemoveCanopy(int slot)
{
    if (CObject *canopy = remoteCanopy[slot]) {
        // (still the one made here: the game may have taken it out of the world with everything else)
        bool there = false;
        for (int i = 0; i < CPools::GetObjectPool().GetSize(); i++)
            there = there || CPools::GetObjectPool().GetSlot(i) == canopy;
        if (there) {
            CWorld::Remove(canopy);
            CWorld::RemoveReferencesToDeletedObject(canopy);
            delete canopy;
        }
    }
    remoteCanopy[slot] = NULL;
    remoteCanopyPlays[slot] = 0;
}

static bool RemoteParachute(int slot, CPlayerPed *ped, const MpPlayerState *state)
{
    int theirs = (state->flags & MP_STATE_BODY) && state->body == MP_BODY_PARACHUTE && state->move_amount >= 1 &&
                         state->move_amount < kParachuteAnims
                     ? state->move_amount
                     : 0;
    if (theirs != remoteParachute[slot]) {
        remoteParachute[slot] = theirs;
        fprintf(stderr, "mp: player in slot %d parachute %s\n", slot, theirs ? kParachute[theirs].name : "over");
        if (theirs == 0) {
            RemoveCanopy(slot);
        } else {
            PlayNamed(ped, "PARACHUTE", kParachute[theirs].name,
                      (kParachute[theirs].loops ? MP_POSE_LOOP : MP_POSE_FREEZE) | kPoseHolds);
        }
    }
    if (theirs == 0) {
        // over: whatever of it the body still plays goes (each frame: one asked for late would stay for good)
        if (ParachuteOf(ped) != 0) {
            if (CTask *task = ped->GetPedIntelligence()->FindTaskActiveByType(CTaskTypes::TASK_SIMPLE_NAMED_ANIM))
                task->MakeAbortable(ped, CTaskComplex::ABORT_PRIORITY_IMMEDIATE, NULL);
            for (int i = 1; i < kParachuteAnims; i++) {
                CAnimBlendAssociation *playing =
                    RpAnimBlendClumpGetAssociation((RpClump *)ped->m_pRwObject, kParachute[i].name);
                if (playing != NULL) {
                    playing->SetBlendDelta(-8.0f);
                    playing->SetFlag(ABA_FLAG_ISBLENDAUTOREMOVE);
                }
            }
        }
        return false;
    }
    if (theirs >= kParachuteOpen) {
        if (remoteCanopy[slot] == NULL) {
            if (!CStreaming::HasModelLoaded(MODEL_PARACHUTE)) {
                CStreaming::RequestModel(MODEL_PARACHUTE, STRFLAG_MISSION_REQUIRED);
                CStreaming::LoadAllRequestedModels(false);
            }
            if (CStreaming::HasModelLoaded(MODEL_PARACHUTE)) {
                // as the script makes its own (CREATE_OBJECT, ATTACH_OBJECT_TO_CHAR)
                CObject *canopy = CObject::Create(MODEL_PARACHUTE, false);
                canopy->ObjectCreatedBy = MISSION_OBJECT;
                canopy->SetPosition(ped->GetPosition());
                canopy->SetOrientation(0.0f, 0.0f, 0.0f);
                canopy->UpdateRwMatrix();
                canopy->UpdateRwFrame();
                CWorld::Add(canopy);
                canopy->AttachEntityToEntity(ped, CVector(0.0f, 0.0f, 0.0f), CVector(0.0f, 0.0f, 0.0f));
                remoteCanopy[slot] = canopy;
                remoteCanopyPlays[slot] = 0;
            }
        }
        CObject *canopy = remoteCanopy[slot];
        if (canopy != NULL && remoteCanopyPlays[slot] != theirs && canopy->m_pRwObject != NULL) {
            // as its PLAY_OBJECT_ANIM (Control/script10.cpp); the object has a body once the game has drawn it
            char name[32];
            snprintf(name, sizeof(name), "%s_O", kParachute[theirs].name);
            CAnimBlock *block = CAnimManager::GetAnimationBlock("PARACHUTE");
            CAnimBlendHierarchy *animation = block != NULL ? CAnimManager::GetAnimation(name, block) : NULL;
            if (animation != NULL) {
                if (!RpAnimBlendClumpIsInitialized((RpClump *)canopy->m_pRwObject))
                    RpAnimBlendClumpInit((RpClump *)canopy->m_pRwObject);
                CAnimManager::BlendAnimation((RpClump *)canopy->m_pRwObject, animation,
                                             kParachute[theirs].loops ? ABA_FLAG_ISLOOPED : 0,
                                             kParachute[theirs].loops ? 1.0f : 1000.0f);
                remoteCanopyPlays[slot] = theirs;
            }
        }
    }
    ped->SetMoveSpeed(CVector(state->velocity[0], state->velocity[1], state->velocity[2]) / kStepsPerSecond);
    ped->SetHeading(state->heading);
    ped->SetCurrentHeading(state->heading);
    ped->SetDesiredHeading(state->heading);
    return true;
}

static void OwnPose(CPlayerPed *ped, CControllerState *state)
{
    const MpPose &pose = poseNow[0];
    if (!PoseLasts(&pose) || ped == NULL)
        return;
    if (pose.action == MP_ACTION_JETPACK) {
        // taken off by the game's own key
        bool flying = ped->GetPedIntelligence()->GetTaskJetPack() != NULL;
        if (ownJetpackSeen && !flying) {
            poseEnded = true;
            poseNow[0] = MpPose();
        }
        ownJetpackSeen = flying;
        return;
    }
    if (state->ButtonTriangle && pose.action != MP_ACTION_HANDS_UP && pose.action != MP_ACTION_CUFFED) {
        poseEnded = true;  // the server ends it for everybody, this game included
        poseNow[0] = MpPose();
    }
    // nothing in its hands, and no getting into a vehicle
    state->ButtonCircle = 0;
    state->RightShoulder1 = 0;
    state->ButtonTriangle = 0;
}

bool MpGameJetpackHook(CPlayerPed *ped, CTaskSimpleJetPack *jetpack)
{
    if (!ped->IsRemote())
        return false;
    int slot = SlotOf(ped);
    if (slot < 0)
        return true;
    const MpPlayerState &state = remoteState[slot];
    ped->SetDesiredHeading(state.heading);
    if ((state.flags & MP_STATE_BODY) && state.body == MP_BODY_JETPACK) {
        int said = state.move_amount;
        jetpack->MpSetThrust((said & 2) ? 1 : 0, (said & 1) ? 1 : 0, ((said >> 2) - 10) / 10.0f, state.pitch / 127.0f);
    } else {
        jetpack->MpSetThrust(0, 0, 0.0f, 0.0f);
    }
    return true;
}

int MpGameLocalSurf(float *offset)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL || ped->m_nPedFlags.bInVehicle)
        return -1;
    CEntity *under = ped->m_pEntityStandingOn != NULL ? ped->m_pEntityStandingOn : (CEntity *)ped->m_pGroundPhysical;
    if (under == NULL || !under->GetIsTypeVehicle())
        return -1;
    CVehicle *vehicle = (CVehicle *)under;
    CVector from = ped->GetPosition() - vehicle->GetPosition();
    const CMatrix &matrix = vehicle->GetMatrix();
    offset[0] = DotProduct(from, matrix.GetRight());
    offset[1] = DotProduct(from, matrix.GetForward());
    offset[2] = DotProduct(from, matrix.GetUp());
    return CPools::GetVehiclePool().GetIndex(vehicle);
}

void MpGameRemoteSurf(int slot, int vehicleHandle)
{
    if (slot >= 0 && slot < WORLD_MAX_PLAYERS)
        remoteSurf[slot] = vehicleHandle + 1;  // 0: none
}

// ---- The knife from behind


int MpGameTakeStealth(int *handle)
{
    if (stealthTarget < 0)
        return 0;
    *handle = stealthTarget;
    stealthTarget = -1;
    return 1;
}

void MpGameStealth(int killerSlot, int victimSlot)
{
    CPlayerPed *killer = killerSlot == 0 ? FindPlayerPed() : RemotePed(killerSlot);
    CPlayerPed *victim = victimSlot == 0 ? FindPlayerPed() : RemotePed(victimSlot);
    if (killer == NULL || victim == NULL || killer == victim)
        return;
    AssocGroupId group = CWeaponInfo::GetWeaponInfo(WEAPONTYPE_KNIFE, WEAPONSKILL_STD)->GetStealthAnimGroup();
    killer->GetPedIntelligence()->AddTaskPrimary(new CTaskSimpleStealthKill(true, victim, group), false);
    victim->GetPedIntelligence()->AddTaskPrimary(new CTaskSimpleStealthKill(false, killer, group), false);
    fprintf(stderr, "mp: stealth kill, slot %d on slot %d\n", killerSlot, victimSlot);
}

// ---- The other players on the radar and the map

void MpGameBlips(const MpBlip *blips, int count)
{
    static std::map<unsigned, int> shown;  // a player's id to its blip
    static int said = -1;
    if (count != said) {
        said = count;
        fprintf(stderr, "mp: %d players on the radar\n", count);
    }
    for (auto entry = shown.begin(); entry != shown.end();) {
        bool listed = false;
        for (int i = 0; i < count && !listed; i++)
            listed = blips[i].id == entry->first;
        if (!listed) {
            CRadar::ClearBlip(entry->second);
            entry = shown.erase(entry);
        } else {
            ++entry;
        }
    }
    for (int i = 0; i < count; i++) {
        CVector place(blips[i].position[0], blips[i].position[1], blips[i].position[2]);
        auto found = shown.find(blips[i].id);
        if (found == shown.end()) {
            int blip = CRadar::SetCoordBlip(BLIPTYPE_COORDS, place, BLIP_COLOUR_WHITE, BLIPDISPLAY_BLIPONLY, NULL);
            CRadar::ChangeBlipScale(blip, 2);
            shown[blips[i].id] = blip;
        } else {
            int index = CRadar::GetActualBlipArrayIndex(found->second);
            if (index >= 0)
                CRadar::ms_RadarTrace[index].position = place;
        }
    }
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
    jumpPlayed[slot] = false;
    remoteState[slot] = *state;
    remoteReaction[slot] = -1;
    remoteThrowing[slot] = false;
    remoteStage[slot] = STAGE_FOOT;
    remoteVehicle[slot] = -1;
    remoteSeat[slot] = 0;
    remoteDead[slot] = false;
    remoteFighting[slot] = false;
    remoteReloading[slot] = false;
    lastBlast[slot] = 0;

    CPlayerPed::SetupPlayerPed(slot);
    CPlayerPed *ped = CWorld::Players[slot].pPed;
    if (ped == NULL)
        return -1;
    ped->GetPlayerData()->m_bMpRemote = true;
    Dress(ped, false);  // its body is the local player's, built already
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
    // Dead, as the server has it: it dies here, where it is, and stays down. Alive again, it's made anew.
    if (state->health == 0) {
        if (!remoteDead[slot]) {
            remoteDead[slot] = true;
            CPad::GetPad(slot)->NewState.Clear();
            if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL) {
                if (ped->m_pMyVehicle->pDriver == ped)
                    ped->m_pMyVehicle->SetCarDoorLocks(CARLOCK_UNLOCKED);
                WarpOut(ped, ped->m_pMyVehicle);
                SetStage(slot, STAGE_FOOT, -1, 0);
            }
            Die(ped, WEAPONTYPE_UNARMED);
        }
        return 1;
    }
    if (remoteDead[slot]) {
        MpGameRemoteRemove(slot);
        return 0;
    }
    remoteState[slot] = *state;
    if (!UpdateSeat(slot, ped, state, vehicleHandle))
        return 1;
    if ((state->flags & MP_STATE_REACTION) && remoteReaction[slot] != state->reaction_count) {
        remoteReaction[slot] = state->reaction_count;
        PlayReaction(slot, ped, state);
    }
    SetWeapon(ped, state);
    SetCommands(slot, ped, state);
    SetGun(slot, ped, state);
    SetFight(slot, ped, state);
    ped->m_nArmour = state->armour;
    RemoteParachute(slot, ped, state);

    // The commands move it as the game moves a player; this closes what gap is left to where its own game has it.
    CVector there(state->position[0], state->position[1], state->position[2]);
    // (on the ground the game finds its height itself; in the water and on a wall its height is its own game's)
    bool heightIsTheirs = (state->flags & MP_STATE_BODY) && state->body != MP_BODY_DOWN;
    // stood on a vehicle, it is where it stands on the vehicle as this game has it, not where the world had both
    CVehicle *under = (state->flags & MP_STATE_SURF) && remoteSurf[slot] > 0 ? VehicleAt(remoteSurf[slot] - 1) : NULL;
    if (under != NULL) {
        const CMatrix &matrix = under->GetMatrix();
        there = under->GetPosition() + matrix.GetRight() * state->surf_offset[0] +
                matrix.GetForward() * state->surf_offset[1] + matrix.GetUp() * state->surf_offset[2];
        heightIsTheirs = true;
    }
    CVector gap = there - ped->GetPosition();
    if (!heightIsTheirs && CMaths::Abs(gap.z) < kHeightDeadZone)
        gap.z = 0.0f;
    float distance = gap.Magnitude();
    if (distance > kJumpDistance) {
        ped->Teleport(there, false);
        Place(ped, state);
    } else if (under != NULL) {
        ped->SetPosition(there);  // carried: no gap to close a share of
        ped->SetMoveSpeed(under->GetMoveSpeed());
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
    poseSerial[slot] = -1;  // the next one in this slot is given what lasts of its own
    remoteSurf[slot] = 0;
    remoteParachute[slot] = 0;
    RemoveCanopy(slot);
    if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL) {
        if (ped->m_pMyVehicle->pDriver == ped)
            ped->m_pMyVehicle->SetCarDoorLocks(CARLOCK_UNLOCKED);
        WarpOut(ped, ped->m_pMyVehicle);
    } else {
        ped->GetPedIntelligence()->FlushImmediately(false);
    }
    remoteNames[slot][0] = '\0';
    MpGameCollisions(slot, 0);
    remoteStage[slot] = STAGE_FOOT;
    remoteVehicle[slot] = -1;
    remoteDead[slot] = false;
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

const char *MpGameRemoteBody(int slot)
{
    CPlayerPed *ped = RemotePed(slot);
    return ped != NULL ? BodyOf(ped) : "foot";
}

// What a player looks like: a ped's model, 0 for the story's own player with its clothes. The model is loaded
// there and then if the game doesn't have it, which stops it for a moment the first time.
static void SetSkin(CPlayerPed *ped, uint16_t model)
{
    if (ped == NULL || ped->m_nModelIndex == model)
        return;
    if (!CStreaming::HasModelLoaded(model)) {
        if (model == 0)
            CStreaming::RequestSpecialModel(0, "player", STRFLAG_DONTDELETE | STRFLAG_FORCE_LOAD | STRFLAG_PRIORITY_LOAD);
        else
            CStreaming::RequestModel(model, STRFLAG_MISSION_REQUIRED | STRFLAG_FORCE_LOAD | STRFLAG_PRIORITY_LOAD);
        CStreaming::LoadAllRequestedModels(true);
    }
    if (!CStreaming::HasModelLoaded(model))
        return;
    // as the script's SET_PLAYER_MODEL, with what it holds taken off the old body and put in the new one's hand
    int gun = CWeaponInfo::GetWeaponInfo(ped->GetWeapon()->GetWeaponType(), WEAPONSKILL_STD)->GetModelId();
    ped->RemoveWeaponModel(-1);
    int group = ped->m_motionAnimGroup;
    ped->DeleteRwObject();
    ped->m_nModelIndex = -1;
    ped->SetModelIndex(model);
    ped->m_motionAnimGroup = (AssocGroupId)group;
    if (model == 0)
        Dress(ped, true);
    else
        CStreaming::SetMissionDoesntRequireModel(model);  // the ped holds it from now
    if (gun > 0)
        ped->AddWeaponModel(gun);
}

void MpGameLocalSkin(uint16_t model)
{
    SetSkin(FindPlayerPed(), model);
}

void MpGameRemoteSkin(int slot, uint16_t model)
{
    SetSkin(RemotePed(slot), model);
}

// ---- the interface (ui.cpp): drawn over the game's own, with the game's renderer ----


void MpGameRemoteName(int slot, unsigned id, const char *name)
{
    if (RemotePed(slot) == NULL)
        return;
    remoteIds[slot] = id;
    snprintf(remoteNames[slot], sizeof(remoteNames[slot]), "%s", name);
}

#define MP_UI_MAX_PAGES 16
#define MP_UI_BATCH 512
static RwRaster *uiPages[MP_UI_MAX_PAGES];
static RwIm2DVertex uiVertices[MP_UI_BATCH * 4];
static RwImVertexIndex uiIndices[MP_UI_BATCH * 6];
static int uiBatched;
static int uiBatchPage = -1;

// The page of the text's as a texture of the game's, filled again when the text added shapes to it.
static RwRaster *UiPage(int page)
{
    if (page < 0 || page >= MP_UI_MAX_PAGES || page >= MpUiPages())
        return NULL;
    int size = MpUiPageSize();
    bool fresh = uiPages[page] == NULL;
    if (fresh)
        uiPages[page] = RwRasterCreate(size, size, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    if (uiPages[page] == NULL)
        return NULL;
    if (MpUiPageChanged(page) || fresh) {
        const unsigned char *from = MpUiPage(page);
        RwUInt8 *to = RwRasterLock(uiPages[page], 0, rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH);
        if (to != NULL && from != NULL) {
            int stride = RwRasterGetStride(uiPages[page]);
            for (int y = 0; y < size; y++) {
                const unsigned char *in = from + (size_t)y * size * 4;
                RwUInt8 *out = to + (size_t)y * stride;
                for (int x = 0; x < size; x++, in += 4, out += 4) {  // red, green, blue to the raster's blue, green, red
                    out[0] = in[2];
                    out[1] = in[1];
                    out[2] = in[0];
                    out[3] = in[3];
                }
            }
        }
        if (to != NULL)
            RwRasterUnlock(uiPages[page]);
    }
    return uiPages[page];
}

// An image a gamemode sent, as a texture of the game's, made again when its pixels changed.
static RwRaster *uiImages[MP_UI_MAX_IMAGES];
static int uiImageVersions[MP_UI_MAX_IMAGES];

static RwRaster *UiImage(int index)
{
    int width = 0, height = 0, version = 0;
    const unsigned char *from = MpUiImagePixels(index, &width, &height, &version);
    if (from == NULL || index >= MP_UI_MAX_IMAGES)
        return NULL;
    if (uiImages[index] != NULL && uiImageVersions[index] == version)
        return uiImages[index];
    if (uiImages[index] != NULL)
        RwRasterDestroy(uiImages[index]);
    uiImages[index] = RwRasterCreate(width, height, 32, rwRASTERTYPETEXTURE | rwRASTERFORMAT8888);
    uiImageVersions[index] = version;
    if (uiImages[index] == NULL)
        return NULL;
    RwUInt8 *to = RwRasterLock(uiImages[index], 0, rwRASTERLOCKWRITE | rwRASTERLOCKNOFETCH);
    if (to != NULL) {
        int stride = RwRasterGetStride(uiImages[index]);
        for (int y = 0; y < height; y++) {
            const unsigned char *in = from + (size_t)y * width * 4;
            RwUInt8 *out = to + (size_t)y * stride;
            for (int x = 0; x < width; x++, in += 4, out += 4) {
                out[0] = in[2];
                out[1] = in[1];
                out[2] = in[0];
                out[3] = in[3];
            }
        }
        RwRasterUnlock(uiImages[index]);
    }
    return uiImages[index];
}

// The game's own font set up for a line of the interface's: `size` is the height of a letter's cell in pixels.
static void UiGameFont(int font, float size)
{
    CFont::SetProportional(true);
    CFont::SetBackground(false, false);
    CFont::SetFontStyle((uint8)font);
    CFont::SetScale(size / 32.0f, size / 16.0f);
    CFont::SetOrientation(FO_LEFT);
    CFont::SetJustify(false);
    CFont::SetWrapx(RsGlobal.screenWidth * 4.0f);
    CFont::SetDropShadowPosition(0);
}

static float UiGameTextWidth(int font, float size, const char *text)
{
    UiGameFont(font, size);
    return CFont::GetStringWidth((char *)text, true, false);
}

static void UiStates()
{
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)rwBLENDINVSRCALPHA);
    RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, (void *)rwFILTERLINEAR);
    RwRenderStateSet(rwRENDERSTATETEXTUREADDRESS, (void *)rwTEXTUREADDRESSCLAMP);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)FALSE);
}

// A line of the interface's written by the game, now: over what was drawn before it, under what comes after.
static void UiGameText(const MpUiGameText &line)
{
    static char text[sizeof(line.text)];  // the game takes a text it may write in
    memcpy(text, line.text, sizeof(text));
    UiGameFont(line.font, line.size);
    CFont::SetEdge((int8)line.outline);
    CFont::SetDropColor(CRGBA(0, 0, 0, line.alpha));
    CFont::SetColor(CRGBA(line.red, line.green, line.blue, line.alpha));
    CFont::PrintString(line.x, line.y, text);
    CFont::RenderFontBuffer();
    CFont::SetEdge(0);
    UiStates();
}

void MpGameScriptEffects(void)
{
    // the game's own counters, hidden while a script says so (the game's scripts' own switch; the radar stays)
    static bool hidden;
    bool hide = MpScriptHudOff() != 0;
    if (hide != hidden) {
        CTheScripts::bDisplayHud = !hide;
        hidden = hide;
    }
    for (int sound = MpScriptTakeSound(); sound != 0; sound = MpScriptTakeSound())
        AudioEngine.ReportFrontendAudioEvent(sound == 1   ? AUDIO_EVENT_FRONTEND_RACE_321
                                             : sound == 2 ? AUDIO_EVENT_FRONTEND_RACE_GO
                                             : sound == 3 ? AUDIO_EVENT_FRONTEND_PART_MISSION_COMPLETE
                                                          : AUDIO_EVENT_FRONTEND_BUY_CAR_MOD,
                                             0.0f, 1.0f);
    static bool noRadar;
    bool radarOff = MpScriptRadarOff() != 0;
    if (radarOff != noRadar) {
        CHud::bScriptDontDisplayRadar = radarOff;
        noRadar = radarOff;
    }
    // the game keeps the texts it is given: each kind's stays here while shown
    static char shown[2][200];
    char asked[200];
    int kind = 0, ms = 0;
    while (MpScriptTakeText(&kind, asked, sizeof(asked), &ms)) {
        if (kind < 0 || kind > 2)
            continue;
        char *text = kind == 2 ? scriptHelp : shown[kind];
        size_t length = 0;
        for (const char *in = asked; *in != 0 && length + 1 < sizeof(scriptHelp); in++)
            text[length++] = *in == '~' || (unsigned char)*in < 32 || (unsigned char)*in > 126 ? ' ' : *in;
        text[length] = 0;
        if (kind == 0) {
            CMessages::ClearThisBigPrintNow(BIG_MESSAGE_4);
            if (text[0] != 0)
                CMessages::AddBigMessage(text, (UInt32)ms, BIG_MESSAGE_4);
        } else if (kind == 1) {
            CMessages::ClearSmallMessagesOnly();
            if (text[0] != 0)
                CMessages::AddMessageJumpQ(text, (UInt32)ms, 0, false);
        } else
            CHud::SetHelpMessage(text[0] != 0 ? text : NULL, true, false, false);
    }
    CVehicle *vehicle = FindPlayerVehicle();
    MpScriptSetVehicle(vehicle != NULL ? vehicle->m_nHealth : -1.0f, vehicle != NULL ? vehicle->GetModelIndex() : -1);
}

static void UiFlush()
{
    if (uiBatched > 0) {
        RwRaster *raster = uiBatchPage >= MP_UI_PAGE_IMAGE ? UiImage(uiBatchPage - MP_UI_PAGE_IMAGE)
                           : uiBatchPage < 0 ? NULL : UiPage(uiBatchPage);
        RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void *)raster);
        RwIm2DRenderIndexedPrimitive_BUGFIX(rwPRIMTYPETRILIST, uiVertices, uiBatched * 4, uiIndices, uiBatched * 6);
    }
    uiBatched = 0;
}

void MpGameDrawUi()
{
    // nothing of ours over the game's own menu
    if (FrontEndMenuManager.m_field5c)
        return;
    // the names over the players this game shows, where their heads are on the screen now
    MpUiClearTags();
    CPlayerPed *own = CWorld::Players[0].pPed;
    const CVector &eye = TheCamera.GetPosition();
    for (int slot = MP_FIRST_REMOTE_PLAYER; slot < WORLD_MAX_PLAYERS; slot++) {
        CPlayerPed *ped = CWorld::Players[slot].pPed;
        // none over a screen that is fading or black
        if (ped == NULL || remoteNames[slot][0] == '\0' || own == NULL || TheCamera.GetScreenFadeStatus() != 0)
            continue;
        RwV3d head, screen;
        ped->GetBonePosition(head, BONETAG_HEAD, false);
        head.z += 0.28f;
        float dx = head.x - eye.x, dy = head.y - eye.y, dz = head.z - eye.z;
        float distance = CMaths::Sqrt(dx * dx + dy * dy + dz * dz);
        float scaleX, scaleY;
        if (distance > 40.0f || !CSprite::CalcScreenCoors(head, &screen, &scaleX, &scaleY, true, true))
            continue;
        // not through walls: seen from the camera or, as the camera can sit against a wall, from the player's head
        CVector there(head.x, head.y, head.z);
        RwV3d ownHead;
        own->GetBonePosition(ownHead, BONETAG_HEAD, false);
        if (!CWorld::GetIsLineOfSightClear(eye, there, true, false, false, false, false, true, false) &&
            !CWorld::GetIsLineOfSightClear(CVector(ownHead.x, ownHead.y, ownHead.z), there, true, false, false, false,
                                           false, true, false))
            continue;
        MpUiTag(remoteIds[slot], remoteNames[slot], screen.x, screen.y, distance);
    }

    MpUiSetGameTextWidth(UiGameTextWidth);
    int count = 0;
    const MpUiQuad *quads = MpUiBuild(RsGlobal.screenWidth, RsGlobal.screenHeight, &count);
    if (count == 0)
        return;
    for (int page = 0; page < MpUiPages(); page++)  // before the first draw, which may be of a page filled since
        UiPage(page);
    UiStates();
    int lines = 0;
    const MpUiGameText *texts = MpUiGameTexts(&lines);
    float z = CSprite2d::NearScreenZ, w = CSprite2d::RecipNearClip;
    for (int i = 0; i < count; i++) {
        const MpUiQuad &quad = quads[i];
        if (quad.page == MP_UI_PAGE_GAME_TEXT) {
            UiFlush();
            if ((int)quad.u0 < lines)
                UiGameText(texts[(int)quad.u0]);
            continue;
        }
        if (uiBatched == MP_UI_BATCH || (uiBatched > 0 && quad.page != uiBatchPage))
            UiFlush();
        uiBatchPage = quad.page;
        RwIm2DVertex *vertex = &uiVertices[uiBatched * 4];
        const float xs[4] = {quad.x0, quad.x1, quad.x1, quad.x0}, ys[4] = {quad.y0, quad.y0, quad.y1, quad.y1};
        const float us[4] = {quad.u0, quad.u1, quad.u1, quad.u0}, vs[4] = {quad.v0, quad.v0, quad.v1, quad.v1};
        for (int corner = 0; corner < 4; corner++) {
            RwIm2DVertexSetScreenX(&vertex[corner], xs[corner]);
            RwIm2DVertexSetScreenY(&vertex[corner], ys[corner]);
            RwIm2DVertexSetScreenZ(&vertex[corner], z);
            RwIm2DVertexSetRecipCameraZ(&vertex[corner], w);
            RwIm2DVertexSetU(&vertex[corner], us[corner], w);
            RwIm2DVertexSetV(&vertex[corner], vs[corner], w);
            RwIm2DVertexSetIntRGBA(&vertex[corner], quad.red, quad.green, quad.blue, quad.alpha);
        }
        RwImVertexIndex *index = &uiIndices[uiBatched * 6], first = (RwImVertexIndex)(uiBatched * 4);
        index[0] = first;
        index[1] = first + 1;
        index[2] = first + 2;
        index[3] = first;
        index[4] = first + 2;
        index[5] = first + 3;
        uiBatched++;
    }
    UiFlush();
    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void *)NULL);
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
// a script's "look": the place the aiming camera is turned to, as a player's mouse turns it
static bool lookHeld;
static bool lookAtPlayer;  // at the nearest other player, wherever it goes
static bool lookAtHead;    // at its head, wherever that is (leaning out of a car, say), not its middle
static CVector lookPlace;

// Turns the aiming camera a share of the way to the place looked at, from where its crosshair points now.
static void TurnCamera(CPlayerPed *ped)
{
    CCam &cam = TheCamera.Cams[0];
    if (!lookHeld || (cam.Mode != CCam::MODE_AIMWEAPON && cam.Mode != CCam::MODE_AIMWEAPON_FROMCAR))
        return;
    if (lookAtPlayer) {
        float nearest = 1.0e9f;
        for (int slot = MP_FIRST_REMOTE_PLAYER; slot < WORLD_MAX_PLAYERS; slot++) {
            CPlayerPed *other = CWorld::Players[slot].pPed;
            if (other == NULL)
                continue;
            float distance = (other->GetPosition() - ped->GetPosition()).Magnitude();
            if (distance < nearest) {
                nearest = distance;
                lookPlace = other->GetPosition() + CVector(0.0f, 0.0f, 0.3f);
                if (lookAtHead) {
                    RwV3d head;
                    other->GetBonePosition(head, BONETAG_HEAD, false);
                    lookPlace = CVector(head.x, head.y, head.z + 0.05f);
                }
            }
        }
        if (nearest > 1.0e8f)
            return;
    }
    CVector start, target;
    TheCamera.Find3rdPersonCamTargetVector(50.0f, ped->GetPosition() + CVector(0.0f, 0.0f, ATTACK_GUN_HEIGHT), start,
                                           target);
    CVector points = target - start;
    CVector wanted = lookPlace - start;
    if (points.Magnitude() < 0.01f || wanted.Magnitude() < 0.01f)
        return;
    float turn = CGeneral::LimitRadianAngle(CMaths::ATan2(wanted.y, wanted.x) - CMaths::ATan2(points.y, points.x));
    float rise = CMaths::ASin(wanted.z / wanted.Magnitude()) - CMaths::ASin(points.z / points.Magnitude());
    cam.Beta += 0.5f * turn;
    cam.Alpha += 0.5f * rise;
}

extern "C" void MpGamePadHook(CControllerState *state);

static int controlsOff;

// The ghosts: the vehicle of each, by the server's number, and how opaque each is drawn (CVehicle::UpdateClumpAlpha
// asks, Vehicles/Vehicle.cpp).
static std::map<int, int> ghostHandles;
static std::map<CVehicle *, int> ghostAlpha;

bool MpGameGhostAlphaHook(CVehicle *vehicle, int *alpha)
{
    if (ghostAlpha.empty())
        return false;
    std::map<CVehicle *, int>::iterator found = ghostAlpha.find(vehicle);
    if (found == ghostAlpha.end())
        return false;
    *alpha = found->second;
    return true;
}

void MpGameGhostRemove(int id)
{
    std::map<int, int>::iterator known = ghostHandles.find(id);
    if (known == ghostHandles.end())
        return;
    CVehicle *vehicle = VehicleAt(known->second);
    if (vehicle != NULL) {
        ghostAlpha.erase(vehicle);
        MpGameVehicleRemove(known->second);
    }
    ghostHandles.erase(known);
}

void MpGameGhost(int id, uint16_t model, const float *position, const float *rotation)
{
    MpVehicleState state = {};
    memcpy(state.position, position, sizeof(state.position));
    memcpy(state.rotation, rotation, sizeof(state.rotation));
    state.health = 1000;
    state.colours[0] = state.colours[1] = 7;  // the game's blue
    std::map<int, int>::iterator known = ghostHandles.find(id);
    CVehicle *vehicle = known == ghostHandles.end() ? NULL : VehicleAt(known->second);
    if (vehicle != NULL && vehicle->GetModelIndex() != model) {
        MpGameGhostRemove(id);
        vehicle = NULL;
    }
    if (vehicle == NULL) {
        int handle = MpGameVehicleCreate(model, &state);
        vehicle = VehicleAt(handle);
        if (vehicle == NULL)
            return;
        ghostHandles[id] = handle;
        // nothing touches it, nobody gets into it, nothing damages it (MpGameVehicleCreate's proofs)
        vehicle->SetUsesCollision(false);
        vehicle->SetCarDoorLocks(CARLOCK_LOCKED);
        fprintf(stderr, "mp: ghost %d, model %u\n", id, (unsigned)model);
    }
    PlaceVehicle(vehicle, &state);
    // as BUST's on MTA: nearly gone when the player is on it, so that it never hides the road
    int alpha = 210;
    CPlayerPed *player = FindPlayerPed();
    if (player != NULL) {
        float distance = (player->GetPosition() - vehicle->GetPosition()).Magnitude();
        float blend = (distance - 2.5f) / (18.0f - 2.5f);
        blend = blend < 0.0f ? 0.0f : blend > 1.0f ? 1.0f : blend;
        alpha = (int)(25.0f + (210.0f - 25.0f) * blend + 0.5f);
    }
    ghostAlpha[vehicle] = alpha;
}

void MpGameControls(int off)
{
    controlsOff = off;
}

// sao.project's: as the players' names are placed (CSprite::CalcScreenCoors)
static int ProjectForScripts(const float *world, float *screen)
{
    RwV3d place = {world[0], world[1], world[2]};
    RwV3d on;
    float scaleX, scaleY;
    if (!CSprite::CalcScreenCoors(place, &on, &scaleX, &scaleY, true, true))
        return 0;
    const CVector &eye = TheCamera.GetPosition();
    float dx = world[0] - eye.x, dy = world[1] - eye.y, dz = world[2] - eye.z;
    screen[0] = on.x;
    screen[1] = on.y;
    screen[2] = CMaths::Sqrt(dx * dx + dy * dy + dz * dz);
    return 1;
}

// What each player goes through, by its slot (the local one's is 0), and how many go through something.
static uint8_t collisionsOff[WORLD_MAX_PLAYERS];
static int collisionsOffCount;

void MpGameCollisions(int slot, int off)
{
    if (slot < 0 || slot >= WORLD_MAX_PLAYERS || collisionsOff[slot] == (uint8_t)off)
        return;
    collisionsOff[slot] = (uint8_t)off;
    collisionsOffCount = 0;
    for (int i = 0; i < WORLD_MAX_PLAYERS; i++)
        collisionsOffCount += collisionsOff[i] != 0;
}

// The gamemode's actors, by its numbers; `ped` is NULL until the model has come.
struct Actor {
    CPed *ped;
    uint16_t model;
    CVector position;
    float heading;
    bool solid;
};
static std::map<int, Actor> actors;
static int actorsThrough;  // how many are in the world and not solid

static void RemoveActorPed(Actor &actor)
{
    if (actor.ped != NULL) {
        if (!actor.solid)
            actorsThrough--;
        CTheScripts::RemoveThisPed(actor.ped);
        actor.ped = NULL;
        CStreaming::SetMissionDoesntRequireModel(actor.model);
    }
}

void MpGameActor(int id, uint16_t model, const float *position, float heading, int flags)
{
    if (id < 0) {
        for (std::map<int, Actor>::iterator it = actors.begin(); it != actors.end(); ++it)
            RemoveActorPed(it->second);
        actors.clear();
        return;
    }
    std::map<int, Actor>::iterator known = actors.find(id);
    if (known != actors.end()) {
        RemoveActorPed(known->second);
        actors.erase(known);
    }
    if (model == 0)
        return;
    Actor actor = {NULL, model, CVector(position[0], position[1], position[2]), heading,
                   (flags & MP_ACTOR_SOLID) != 0};
    actors[id] = actor;
}

void MpGameActorsFrame(void)
{
    MpScriptSetProjector(ProjectForScripts);
    for (std::map<int, Actor>::iterator it = actors.begin(); it != actors.end(); ++it) {
        Actor &actor = it->second;
        if (actor.ped != NULL)
            continue;
        if (!CStreaming::HasModelLoaded(actor.model)) {
            CStreaming::RequestModel(actor.model, STRFLAG_MISSION_REQUIRED);
            continue;
        }
        if (CPools::GetPedPool().GetNoOfFreeSpaces() < 8)
            continue;
        // as the script's CREATE_CHAR: a mission's character, which the game's own clearing of its people leaves,
        // standing still for good; nothing moves it (FREEZE_CHAR_POSITION) and nothing hurts it
        CPed *ped = new CCivilianPed(PEDTYPE_CIVMALE, actor.model);
        ped->GetPedIntelligence()->AddTaskDefault(
            new CTaskSimpleStandStill(SCRIPT_STAND_STILL_FOREVER, true, false, 8.0f), false);
        ped->SetCharCreatedBy(MISSION_CHAR);
        ped->m_nPedFlags.bAllowMedicsToReviveMe = false;
        ped->SetPosition(actor.position);
        ped->SetHeading(actor.heading);
        ped->SetCurrentHeading(actor.heading);
        ped->SetDesiredHeading(actor.heading);
        CWorld::Add(ped);
        CPopulation::ms_nTotalMissionPeds++;
        ped->m_nPhysicalFlags.bCoorsFrozenByScript = true;
        ped->m_nPhysicalFlags.bNotDamagedByBullets = true;
        ped->m_nPhysicalFlags.bNotDamagedByFlames = true;
        ped->m_nPhysicalFlags.bNotDamagedByCollisions = true;
        ped->m_nPhysicalFlags.bNotDamagedByMelee = true;
        ped->m_nPhysicalFlags.bIgnoresExplosions = true;
        actor.ped = ped;
        if (!actor.solid)
            actorsThrough++;
        fprintf(stderr, "mp: actor %d, model %u\n", it->first, (unsigned)actor.model);
    }
}

// The player a ped is, or whose vehicle it is (its driver's, or a passenger's with nobody at the wheel): its slot,
// or -1 for the game's own.
static int PlayerSlotOf(CEntity *entity, bool *vehicle)
{
    CPed *ped = NULL;
    if (entity->GetIsTypePed()) {
        ped = (CPed *)entity;
    } else {
        CVehicle *car = (CVehicle *)entity;
        *vehicle = true;
        ped = car->pDriver;
        for (int i = 0; (ped == NULL || !ped->IsPlayer()) && i < car->m_nMaxPassengers; i++)
            ped = car->pPassengers[i];
    }
    if (ped == NULL || !ped->IsPlayer())
        return -1;
    for (int i = 0; i < WORLD_MAX_PLAYERS; i++)
        if (CWorld::Players[i].pPed == ped)
            return i;
    return -1;
}

// Called by CPhysical::ProcessCollisionSectorList, ProcessShiftSectorList and ProcessCollisionSectorList_SimpleCar
// for the two that are about to be tested: whether the gamemode has them go through each other. Asked both ways
// round, with the same answer.
bool MpGameNoCollision(CEntity *a, CEntity *b)
{
    if (collisionsOffCount == 0 && actorsThrough == 0)
        return false;
    if (!(a->GetIsTypePed() || a->GetIsTypeVehicle()) || !(b->GetIsTypePed() || b->GetIsTypeVehicle()))
        return false;  // the world, and the game's objects, are always solid
    if (actorsThrough != 0) {
        for (std::map<int, Actor>::iterator it = actors.begin(); it != actors.end(); ++it)
            if (!it->second.solid && it->second.ped != NULL && (it->second.ped == a || it->second.ped == b))
                return true;
    }
    if (collisionsOffCount == 0)
        return false;
    bool vehicle = false;
    int first = PlayerSlotOf(a, &vehicle);
    if (first < 0)
        return false;
    int second = PlayerSlotOf(b, &vehicle);
    if (second < 0 || second == first)
        return false;
    int off = collisionsOff[first] | collisionsOff[second];
    return (off & (vehicle ? MP_COLLISIONS_VEHICLES : MP_COLLISIONS_PLAYERS)) != 0;
}

// How vehicles drive, as the gamemode says. The game keeps one handling for each line of handling.cfg, shared by
// every vehicle of the models that name it; a vehicle the gamemode changed gets its own copy here, made from the
// line as the file has it (its units: the game's own aren't turned back exactly) with the gamemode's fields over it.
typedef std::vector<std::pair<uint8_t, uint32_t> > HandlingFields;
static tHandlingData fileHandling[VT_MAX];
static tBikeHandlingData fileBikeHandling[NUM_BIKE_HANDLING_DATA];
static std::map<int, HandlingFields> modelHandling;  // by model
static HandlingFields ownHandling;  // the local player's vehicle's, on top of its model's
static uint32_t handlingStamp = 1;  // goes up with every change

struct VehicleHandling {
    tHandlingData car;
    tBikeHandlingData bike;
    tFlyingHandlingData flying;
    tBoatHandlingData boat;
    uint32_t stamp;
    bool own;
    bool hasBike;
    bool suspension;  // its fields touch what SetupSuspensionLines reads
    bool flags;  // its fields touch the handling flags the vehicle keeps a copy of
};
static std::map<int, VehicleHandling *> vehicleHandling;  // by the vehicle's handle

// Called by cHandlingDataMgr::LoadHandlingData for each line, before it turns it into the game's units.
void MpGameHandlingLoaded(const tHandlingData *pHand)
{
    int index = (int)(pHand - mod_HandlingManager.m_aHandlingData);
    if (index >= 0 && index < VT_MAX)
        fileHandling[index] = *pHand;
}

void MpGameBikeHandlingLoaded(const tBikeHandlingData *pBikeHand)
{
    int index = (int)(pBikeHand - mod_HandlingManager.m_aBikeHandlingData);
    if (index >= 0 && index < NUM_BIKE_HANDLING_DATA)
        fileBikeHandling[index] = *pBikeHand;
}

// The number a field's value goes in, for those that are numbers with a fraction: mp/core's handling numbers.
static float *HandlingFloat(VehicleHandling &to, int id)
{
    tHandlingData &car = to.car;
    switch (id) {
    case 0: return &car.fMass;
    case 1: return &car.fTurnMass;
    case 2: return &car.fDragCoeff;
    case 3: return &car.CentreOfMass.x;
    case 4: return &car.CentreOfMass.y;
    case 5: return &car.CentreOfMass.z;
    case 7: return &car.fTractionMultiplier;
    case 8: return &car.fTractionLoss;
    case 9: return &car.fTractionBias;
    case 11: return &car.Transmission.m_fMaxVelocity;
    case 12: return &car.Transmission.m_fEngineAcceleration;
    case 13: return &car.Transmission.m_fEngineInertia;
    case 16: return &car.fBrakeDeceleration;
    case 17: return &car.fBrakeBias;
    case 19: return &car.fSteeringLock;
    case 20: return &car.fSuspensionForce;
    case 21: return &car.fSuspensionDamping;
    case 22: return &car.fSuspensionHighSpdComDamp;
    case 23: return &car.fSuspensionUpperLimit;
    case 24: return &car.fSuspensionLowerLimit;
    case 25: return &car.fSuspensionBias;
    case 26: return &car.fSuspensionAntiDive;
    case 27: return &car.fSeatOffsetDist;
    case 28: return &car.fCollisionDamageMultiplier;
    }
    // the three other lines are numbers one after the other, in the file's order
    if (id >= 40 && id <= 54)
        return &to.bike.fLeanFwdCOMMult + (id - 40);
    if (id >= 60 && id <= 80)
        return &to.flying.fThrust + (id - 60);
    if (id >= 90 && id <= 103)
        return &to.boat.fThrustOffsetY + (id - 90);
    return NULL;
}

static void PatchHandling(VehicleHandling &to, const HandlingFields &fields)
{
    for (size_t i = 0; i < fields.size(); i++) {
        bool scale = (fields[i].first & MP_HANDLING_SCALE) != 0;
        int id = fields[i].first & ~MP_HANDLING_SCALE;
        uint32_t bits = fields[i].second;
        if (id == 20 || id == 23 || id == 24 || id == 30)
            to.suspension = true;
        if (id == 31)
            to.flags = true;
        float *number = HandlingFloat(to, id);
        if (number != NULL) {
            float value;
            memcpy(&value, &bits, sizeof(value));
            if (scale)
                *number *= value;
            else
                *number = id == 12 ? value * 0.4f : value;  // the engine's, as the file's reader takes it
            continue;
        }
        tHandlingData &car = to.car;
        switch (id) {
        case 6: car.nPercentSubmerged = (uint8)(bits < 1 ? 1 : bits > 255 ? 255 : bits); break;
        case 10: car.Transmission.m_nNumberOfGears = (uint8)(bits < 1 ? 1 : bits > 5 ? 5 : bits); break;
        case 14: car.Transmission.m_nDriveType = (char)bits; break;
        case 15: car.Transmission.m_nEngineType = (char)bits; break;
        case 18: car.bABS = bits != 0; break;
        case 29: car.nMonetaryValue = bits; break;
        case 30: car.mFlags = bits; break;
        case 31: car.hFlags = bits; break;
        case 32: car.HeadLightType = (UInt8)bits; break;
        case 33: car.RearLightType = (UInt8)bits; break;
        case 34: car.AnimGroup = (UInt8)bits; break;
        }
    }
}

static int HandlingIdOf(CVehicle *vehicle)
{
    return ((CVehicleModelInfo *)CModelInfo::GetModelInfo(vehicle->GetModelIndex()))->GetHandlingId();
}

// A vehicle's own handling: the file's line, the model's fields, then the driver's.
static void BuildHandling(CVehicle *vehicle, VehicleHandling &to, const HandlingFields *model, bool own)
{
    int id = HandlingIdOf(vehicle);
    int bike = id - FIRST_BIKE_HANDLING;
    to.car = fileHandling[id];
    to.hasBike = bike >= 0 && bike < NUM_BIKE_HANDLING_DATA;
    if (to.hasBike)
        to.bike = fileBikeHandling[bike];
    to.flying = *mod_HandlingManager.GetFlyingPointer((uint8)id);
    to.boat = *mod_HandlingManager.GetBoatPointer((uint8)id);
    to.suspension = to.flags = false;
    if (model != NULL)
        PatchHandling(to, *model);
    if (own)
        PatchHandling(to, ownHandling);
    if (to.car.fMass < 1.0f)
        to.car.fMass = 1.0f;
    if (to.car.fTurnMass < 1.0f)
        to.car.fTurnMass = 1.0f;
    if (to.car.fSuspensionForce < 0.01f)
        to.car.fSuspensionForce = 0.01f;
    to.car.Transmission.m_nFlags = to.car.hFlags;
    mod_HandlingManager.ConvertDataToGameUnits(&to.car);
    if (to.hasBike)
        mod_HandlingManager.ConvertBikeDataToGameUnits(&to.bike);
}

// Has the vehicle drive by `with`, or by the game's own with NULL, and what the vehicle keeps of its handling
// follow, as its constructor sets it. `suspension` and `flags`: whether what goes or what comes touches those.
static void PointHandling(CVehicle *vehicle, VehicleHandling *with, bool suspension, bool flags)
{
    int id = HandlingIdOf(vehicle);
    int base = vehicle->GetBaseVehicleType();
    vehicle->pHandling = with != NULL ? &with->car : mod_HandlingManager.GetPointer((uint8)id);
    vehicle->pFlyingHandling = with != NULL ? &with->flying : mod_HandlingManager.GetFlyingPointer((uint8)id);
    bool hasBike = id >= FIRST_BIKE_HANDLING && id < FIRST_BIKE_HANDLING + NUM_BIKE_HANDLING_DATA;
    if (hasBike && base == VEHICLE_TYPE_BIKE)
        ((CBike *)vehicle)->pBikeHandling = with != NULL ? &with->bike : mod_HandlingManager.GetBikePointer((uint8)id);
    else if (hasBike && vehicle->GetVehicleType() == VEHICLE_TYPE_QUADBIKE)
        ((CQuadBike *)vehicle)->pBikeHandling =
            with != NULL ? &with->bike : mod_HandlingManager.GetBikePointer((uint8)id);
    if (base == VEHICLE_TYPE_BOAT)
        ((CBoat *)vehicle)->pBoatHandling = with != NULL ? &with->boat : mod_HandlingManager.GetBoatPointer((uint8)id);
    tHandlingData *handling = vehicle->pHandling;
    vehicle->m_fMass = handling->fMass;
    vehicle->m_fTurnMass = handling->fTurnMass;
    float z = vehicle->m_vecCOM.z;
    vehicle->m_vecCOM = handling->CentreOfMass;
    if (base == VEHICLE_TYPE_BIKE)
        vehicle->m_vecCOM.z = z;  // a bike's is its own
    vehicle->m_fBuoyancyConstant = handling->fBuoyancyConstant;
    if (handling->fDragCoeff > 0.01f)
        vehicle->m_fAirResistance = handling->fDragCoeff / GAME_AIR_RESISTANCE_MASS * 0.5f;
    else
        vehicle->m_fAirResistance = handling->fDragCoeff;
    if (flags)
        vehicle->hFlagsLocal = handling->hFlags;
    if (suspension && (base == VEHICLE_TYPE_CAR || base == VEHICLE_TYPE_BIKE))
        vehicle->SetupSuspensionLines();
}

void MpGameHandling(int model, const uint8_t *ids, const uint32_t *values, int count)
{
    HandlingFields fields;
    for (int i = 0; i < count; i++)
        fields.push_back(std::make_pair(ids[i], values[i]));
    if (model < 0) {
        modelHandling.clear();
        ownHandling.clear();
    } else if (model == 0)
        ownHandling = fields;
    else if (fields.empty())
        modelHandling.erase(model);
    else
        modelHandling[model] = fields;
    handlingStamp++;
}

void MpGameHandlingFrame(void)
{
    if (vehicleHandling.empty() && modelHandling.empty() && ownHandling.empty())
        return;
    // those whose vehicle is gone
    for (std::map<int, VehicleHandling *>::iterator it = vehicleHandling.begin(); it != vehicleHandling.end();) {
        if (CPools::GetVehiclePool().GetAt(it->first) == NULL) {
            delete it->second;
            vehicleHandling.erase(it++);
        } else
            ++it;
    }
    CPlayerPed *player = FindPlayerPed();
    CVehicle *driven = FindPlayerVehicle();
    if (driven != NULL && driven->pDriver != player)
        driven = NULL;
    for (int i = 0; i < CPools::GetVehiclePool().GetSize(); i++) {
        CVehicle *vehicle = CPools::GetVehiclePool().GetSlot(i);
        if (vehicle == NULL)
            continue;
        int base = vehicle->GetBaseVehicleType();
        if (base != VEHICLE_TYPE_CAR && base != VEHICLE_TYPE_BIKE && base != VEHICLE_TYPE_BOAT)
            continue;
        int handle = CPools::GetVehiclePool().GetIndex(vehicle);
        std::map<int, HandlingFields>::iterator model = modelHandling.find(vehicle->GetModelIndex());
        bool own = vehicle == driven && !ownHandling.empty();
        std::map<int, VehicleHandling *>::iterator had = vehicleHandling.find(handle);
        if (!own && model == modelHandling.end()) {
            if (had != vehicleHandling.end()) {
                PointHandling(vehicle, NULL, had->second->suspension, had->second->flags);
                delete had->second;
                vehicleHandling.erase(had);
            }
            continue;
        }
        if (had != vehicleHandling.end() && had->second->stamp == handlingStamp && had->second->own == own)
            continue;
        VehicleHandling *with = had != vehicleHandling.end() ? had->second : new VehicleHandling;
        bool suspension = had != vehicleHandling.end() && with->suspension;
        bool flags = had != vehicleHandling.end() && with->flags;
        BuildHandling(vehicle, *with, model == modelHandling.end() ? NULL : &model->second, own);
        with->stamp = handlingStamp;
        with->own = own;
        vehicleHandling[handle] = with;
        PointHandling(vehicle, with, suspension || with->suspension, flags || with->flags);
    }
}

// Called by CAutomobile::ProcessControl for the one car that floats as a boat: its own boat handling, when the
// gamemode gave it one.
tBoatHandlingData *MpGameBoatHandling(CVehicle *pVehicle, tBoatHandlingData *pOwn)
{
    if (vehicleHandling.empty())
        return pOwn;
    std::map<int, VehicleHandling *>::iterator had = vehicleHandling.find(CPools::GetVehiclePool().GetIndex(pVehicle));
    return had != vehicleHandling.end() ? &had->second->boat : pOwn;
}

// Where the local player looks from, as the gamemode says.
static int cameraMode = MP_CAMERA_OWN;
static int cameraSlot = -1;
static CEntity *cameraEntity;  // who the game's camera was last told to look at; only ever compared
static bool cameraPointed;  // whether it was told anything since the mode came
static CVector cameraFrom, cameraTo, cameraLookFrom, cameraLookTo;
static uint32 cameraMoveStart;
static int cameraMoveMs;  // 0: no move going on
static float cameraFov;  // 0: the game's

// The player's vehicle when it is in one, or its body; NULL when it isn't in this game's world.
static CEntity *CameraEntityOf(int slot)
{
    if (slot < 0 || slot >= WORLD_MAX_PLAYERS)
        return NULL;
    CPed *ped = CWorld::Players[slot].pPed;
    if (ped == NULL)
        return NULL;
    if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL)
        return ped->m_pMyVehicle;
    return ped;
}

// The camera's place for this frame, and for FIXED where it looks: a move's, or where it ends.
static void CameraPlace(void)
{
    float done = 1.0f;
    if (cameraMoveMs > 0) {
        done = (float)(CTimer::GetTimeInMilliseconds() - cameraMoveStart) / (float)cameraMoveMs;
        if (done >= 1.0f) {
            done = 1.0f;
            cameraMoveMs = 0;
        }
        done = done * done * (3.0f - 2.0f * done);  // eased at both ends
    }
    CVector place = cameraFrom + (cameraTo - cameraFrom) * done;
    TheCamera.SetCamPositionForFixedMode(place, CVector(0.0f, 0.0f, 0.0f));
    if (cameraMode == MP_CAMERA_FIXED) {
        CVector look = cameraLookFrom + (cameraLookTo - cameraLookFrom) * done;
        TheCamera.TakeControlNoEntity(look, CCamera::TRANS_JUMP_CUT, 1);
    }
}

// WATCH and FOLLOW: the game's camera told who to look at, when that changed.
static void CameraPoint(void)
{
    CEntity *entity = CameraEntityOf(cameraSlot);
    if (cameraPointed && entity == cameraEntity)
        return;
    if (cameraMode == MP_CAMERA_WATCH) {
        if (entity != NULL)
            TheCamera.TakeControl(entity, CCam::MODE_FIXED, CCamera::TRANS_JUMP_CUT, 1);
        else
            TheCamera.TakeControlNoEntity(cameraLookTo, CCamera::TRANS_JUMP_CUT, 1);
    } else if (entity != NULL) {
        TheCamera.TakeControl(entity, entity->GetIsTypeVehicle() ? CCam::MODE_CAM_ON_A_STRING : CCam::MODE_FOLLOWPED,
                              CCamera::TRANS_JUMP_CUT, 1);
    } else if (cameraPointed) {
        // who it followed is out of sight: it stays where it was, looking there
        CCam &cam = TheCamera.Cams[TheCamera.ActiveCam];
        TheCamera.SetCamPositionForFixedMode(cam.Source, CVector(0.0f, 0.0f, 0.0f));
        TheCamera.TakeControlNoEntity(cam.Source + cam.Front * 10.0f, CCamera::TRANS_JUMP_CUT, 1);
    } else
        return;  // nobody to follow yet
    cameraEntity = entity;
    cameraPointed = true;
}

void MpGameCamera(int mode, const float *position, const float *lookAt, int slot, float fov, int ms)
{
    if (mode == MP_CAMERA_SHAKE) {
        CamShakeNoPos(&TheCamera, fov);
        return;
    }
    CCam &cam = TheCamera.Cams[TheCamera.ActiveCam];
    // the field of view: the gamemode's, moved to over the same time, or the game's back
    if (fov > 0.0f) {
        float from = ms > 0 ? (cameraFov > 0.0f ? cameraFov : cam.FOV) : fov;
        TheCamera.LerpFOV(from, fov, ms > 0 ? (float)ms : 1.0f, true);
        // the angle is set here and now: the game only sets it while the move lasts, and one that is over by the
        // next frame would leave it at nothing (and the game looking for peds infinitely far)
        TheCamera.ProcessFOVLerp(0.0f);
        TheCamera.PersistFOV(true);
    } else if (cameraFov > 0.0f)
        TheCamera.PersistFOV(false);
    cameraFov = fov > 0.0f ? fov : 0.0f;
    if (mode == MP_CAMERA_OWN) {
        if (cameraMode != MP_CAMERA_OWN) {
            if (ms > 0)
                TheCamera.Restore();
            else
                TheCamera.RestoreWithJumpCut();
        }
        cameraMode = MP_CAMERA_OWN;
        cameraMoveMs = 0;
        return;
    }
    CVector to(position[0], position[1], position[2]), look(lookAt[0], lookAt[1], lookAt[2]);
    CVector from = cam.Source;
    CVector lookFrom = cameraMode == MP_CAMERA_FIXED ? cameraLookTo : cam.Source + cam.Front * (look - to).Magnitude();
    cameraMode = mode;
    cameraSlot = slot;
    cameraPointed = false;
    cameraEntity = NULL;
    cameraTo = to;
    cameraLookTo = look;
    cameraFrom = ms > 0 ? from : to;
    cameraLookFrom = ms > 0 ? lookFrom : look;
    cameraMoveStart = CTimer::GetTimeInMilliseconds();
    cameraMoveMs = ms > 0 ? ms : 0;
    if (mode == MP_CAMERA_FIXED || mode == MP_CAMERA_WATCH)
        CameraPlace();
    if (mode == MP_CAMERA_WATCH || mode == MP_CAMERA_FOLLOW)
        CameraPoint();
}

void MpGameCameraTarget(int slot)
{
    cameraSlot = slot;
}

void MpGameCameraFrame(void)
{
    if (cameraMode == MP_CAMERA_OWN)
        return;
    if (cameraMoveMs > 0 && (cameraMode == MP_CAMERA_FIXED || cameraMode == MP_CAMERA_WATCH))
        CameraPlace();
    if (cameraMode == MP_CAMERA_WATCH || cameraMode == MP_CAMERA_FOLLOW)
        CameraPoint();
}

void MpGameCameraFade(int out, int ms, int red, int green, int blue)
{
    TheCamera.SetFadeColour((UInt8)red, (UInt8)green, (UInt8)blue);
    TheCamera.Fade((float)ms / 1000.0f, out ? CCamera::FADE_OUT : CCamera::FADE_IN);
}

// Called by CPad::UpdatePads once the local pad has its frame's state: a script's held values take the place of the
// keyboard's and the controller's.
void MpGamePadHook(CControllerState *state)
{
    // a player typing in the chat isn't playing: nothing held or pressed reaches the game
    if (MpClientTyping()) {
        state->Clear();
        return;
    }
    for (int i = 0; i < kPadFields; i++)
        if (padHeld[i])
            state->*(padFields[i].field) = padValue[i];
    // what the server says the player can't do: the key that gets it in and out of a vehicle
    if (controlsOff != 0) {
        CPlayerPed *ped = FindPlayerPed();
        bool inVehicle = ped != NULL && ped->m_nPedFlags.bInVehicle;
        if (controlsOff & (inVehicle ? MP_CONTROL_EXIT_VEHICLE : MP_CONTROL_ENTER_VEHICLE))
            state->ButtonTriangle = 0;
        // the pad's keys as the game reads them: circle fires (on foot, and a vehicle's weapons, with the left
        // shoulder), the right shoulder aims on foot, the two triggers take the next and the last weapon on foot
        if (controlsOff & MP_CONTROL_FIRE) {
            state->ButtonCircle = 0;
            if (inVehicle)
                state->LeftShoulder1 = 0;
        }
        if (!inVehicle && (controlsOff & MP_CONTROL_AIM))
            state->RightShoulder1 = 0;
        if (!inVehicle && (controlsOff & MP_CONTROL_SWITCH_WEAPON))
            state->LeftShoulder2 = state->RightShoulder2 = 0;
    }
    if (padPressCross) {
        state->ButtonCross = kButtonDown;
        padPressCross = false;
    }
    if (online)
        OwnPose(FindPlayerPed(), state);
        OwnParachute(FindPlayerPed());
}

int MpGameOnline(void)
{
    return online ? 1 : 0;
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

int MpGameMakeVehicle(const char *what)
{
    static const struct { const char *name; int model; } names[] = {
        {"infernus", 411}, {"sultan", 560},  {"nrg", 522},     {"bmx", 481},     {"sanchez", 468}, {"pcj", 461},
        {"faggio", 462},   {"maverick", 487}, {"hydra", 520},  {"hunter", 425},  {"shamal", 519},  {"dodo", 593},
        {"jetmax", 493},   {"taxi", 420},     {"police", 596}, {"bus", 431},     {"rhino", 432},   {"monster", 444},
        {"quad", 471},     {"bullet", 541},   {"turismo", 451}, {"cheetah", 415}, {"banshee", 429}, {"elegy", 562},
        {"savanna", 567},  {"ambulance", 416}, {"firetruck", 407},
    };
    int model = atoi(what);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcasecmp(what, names[i].name) == 0)
            model = names[i].model;
    CPlayerPed *ped = FindPlayerPed();
    if (model < 400 || model > 611 || ped == NULL || ped->m_nPedFlags.bInVehicle || localDead)
        return 0;
    char command[32];
    snprintf(command, sizeof(command), "car %d", model);
    return MpGameTestCommand(command);
}

int MpGameTestCommand(const char *line)
{
    char name[32];
    int value, second;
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
    if (strncmp(line, "say ", 4) == 0) {
        // a line in the chat, as typed
        MpGameSay(line + 4);
        return 1;
    }
    if (strncmp(line, "chatkey ", 8) == 0) {
        // a key of the chat's, as pressed: open, enter, escape, backspace
        const char *name = line + 8;
        if (strcmp(name, "scores") == 0 || strcmp(name, "noscores") == 0) {  // the scores' key, held and let go
            if (name[0] == 's')
                MpClientKeyDown(MP_KEY_SCORES);
            else
                MpClientKeyUp(MP_KEY_SCORES);
            return 1;
        }
        MpUiKeyDown(strcmp(name, "open") == 0 ? MP_KEY_OPEN : strcmp(name, "enter") == 0 ? MP_KEY_ENTER
                    : strcmp(name, "escape") == 0 ? MP_KEY_ESCAPE : strcmp(name, "backspace") == 0 ? MP_KEY_BACKSPACE
                    : MP_KEY_OTHER);
        return 1;
    }
    if (sscanf(line, "carcolour %d %d", &value, &second) == 2) {
        // the colours of the vehicle the player sits in
        if (ped == NULL || !ped->m_nPedFlags.bInVehicle || ped->m_pMyVehicle == NULL)
            return 0;
        ped->m_pMyVehicle->m_colour1 = (uint8)value;
        ped->m_pMyVehicle->m_colour2 = (uint8)second;
        return 1;
    }
    if (sscanf(line, "door %d %d", &value, &second) == 2) {
        // a door of the vehicle the player sits in (0 the bonnet, 1 the boot, 2 to 5 the doors), 0 shut to 3 wide open
        if (ped == NULL || !ped->m_nPedFlags.bInVehicle || ped->m_pMyVehicle == NULL ||
            ped->m_pMyVehicle->GetBaseVehicleType() != VEHICLE_TYPE_CAR || value < 0 || value >= MAX_DOORS)
            return 0;
        int node = CDamageManager::GetCarNodeIndexFromDoor((eDoors)value);
        ped->m_pMyVehicle->OpenDoor(NULL, node, (eDoors)value, second / 3.0f, false);
        return 1;
    }
    if (sscanf(line, "siren %d", &value) == 1) {
        // the siren of the vehicle the player sits in
        if (ped == NULL || !ped->m_nPedFlags.bInVehicle || ped->m_pMyVehicle == NULL)
            return 0;
        ped->m_pMyVehicle->m_nVehicleFlags.bSirenOrAlarm = value != 0;
        return 1;
    }
    if (strcmp(line, "world") == 0) {
        // the clock and the weather this game has
        fprintf(stderr, "mp: world %02d:%02d weather %d\n", (int)CClock::GetGameClockHours(),
                (int)CClock::GetGameClockMinutes(), (int)CWeather::NewWeatherType);
        return 1;
    }
    if (strcmp(line, "gait") == 0) {
        // which of the game's groups of animations the local player moves with, and the story's player's own
        if (ped != NULL)
            fprintf(stderr, "mp: gait %d (the story's player's: %d)\n", (int)ped->m_motionAnimGroup, (int)ANIM_PLAYER_PED);
        return 1;
    }
    if (strncmp(line, "type ", 5) == 0) {
        // what the keyboard writes in the line being typed
        MpUiTyped(line + 5);
        return 1;
    }
    if (sscanf(line, "hud %d", &value) == 1) {
        // the game's own display (the weapon, the clock, the money, the radar), shown or not
        CTheScripts::bDisplayHud = value != 0;
        CHud::bScriptDontDisplayRadar = value == 0;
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
    if (strncmp(line, "state", 5) == 0) {  // how fast the vehicle goes and drives, and where the camera is
        CVehicle *vehicle = FindPlayerVehicle();
        CCam &cam = TheCamera.Cams[TheCamera.ActiveCam];
        if (vehicle != NULL)
            fprintf(stderr, "mp: test state: %.1f km/h, mass %.0f, top %.4f, engine %.6f, drive %c, gears %d\n",
                    vehicle->m_vecMoveSpeed.Magnitude() * 180.0f, vehicle->m_fMass,
                    vehicle->pHandling->Transmission.m_fMaxVelocity,
                    vehicle->pHandling->Transmission.m_fEngineAcceleration,
                    vehicle->pHandling->Transmission.m_nDriveType,
                    (int)vehicle->pHandling->Transmission.m_nNumberOfGears);
        fprintf(stderr, "mp: test camera: at (%.1f, %.1f, %.1f), mode %d, fov %.1f, fading %d\n", cam.Source.x,
                cam.Source.y, cam.Source.z, (int)cam.Mode, cam.FOV, (int)TheCamera.GetFading());
        return 1;
    }
    if (strncmp(line, "menu on", 7) == 0) {  // the game's menu, as Escape opens it (and as a lost focus does)
        FrontEndMenuManager.m_field33 = true;
        return 1;
    }
    if (strncmp(line, "menu off", 8) == 0) {  // and its "resume"
        FrontEndMenuManager.m_field32 = true;
        return 1;
    }
    if (strncmp(line, "clock", 5) == 0) {  // whether the game's time runs
        fprintf(stderr, "mp: test clock: %u ms, menu %d, paused %d\n", CTimer::m_snTimeInMilliseconds,
                (int)FrontEndMenuManager.m_field5c, (int)CTimer::m_UserPause);
        return 1;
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
    float metres;
    if (sscanf(line, "towall %f %f %f %f %f", &x, &y, &z, &heading, &metres) == 5) {
        // the first wall met from that place going that way: the player, or its vehicle, is put that many metres
        // before it and facing it. Two games given the same place and way are on one line to the same wall.
        CVector way(-CMaths::Sin(heading), CMaths::Cos(heading), 0.0f);
        CVector from(x, y, z);
        CColPoint hit;
        CEntity *wall = NULL;
        if (!CWorld::ProcessLineOfSight(from, from + way * 400.0f, hit, wall, true, false, false, false, false, false,
                                        false, false) ||
            CMaths::Abs(hit.GetNormal().z) > 0.3f) {
            fprintf(stderr, "mp: towall: no wall that way\n");
            return 0;
        }
        CVector place = hit.GetPosition() - way * metres;
        fprintf(stderr, "mp: towall: wall at %.1f %.1f %.1f, put at %.1f %.1f\n", hit.GetPosition().x,
                hit.GetPosition().y, hit.GetPosition().z, place.x, place.y);
        CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
        if (vehicle != NULL) {
            vehicle->Teleport(place, false);
            vehicle->SetHeading(heading);
        } else {
            ped->Teleport(place, false);
            ped->SetHeading(heading);
        }
        return 1;
    }
    if (strcmp(line, "ride") == 0)  // the passenger's key
        return MpGameEnterAsPassenger();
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
    if (strncmp(line, "findclimb", 9) == 0) {
        // the places around the player where the game would have it climb, nearest first: the game's own test,
        // run with the player stood at each
        CVector was = ped->GetPosition();
        float wasHeading = ped->GetCurrentHeading();
        int found = 0;
        for (int ring = 1; ring <= 40 && found < 12; ring++) {
            for (int step = 0; step < ring * 8 && found < 12; step++) {
                float around = step * TWOPI / (ring * 8);
                float px = was.x + ring * CMaths::Sin(around), py = was.y + ring * CMaths::Cos(around);
                bool ground = false;
                float pz = CWorld::FindGroundZFor3DCoord(px, py, was.z + 3.0f, &ground, NULL);
                if (!ground || CMaths::Abs(pz - was.z) > 3.0f)
                    continue;
                for (int turn = 0; turn < 8; turn++) {
                    float facing = CGeneral::LimitRadianAngle(turn * TWOPI / 8);
                    ped->SetPosition(CVector(px, py, pz + 1.0f));
                    ped->SetHeading(facing);
                    CVector edge;
                    float edgeHeading = 0.0f;
                    uint8 surface = 0;
                    CEntity *entity = CTaskSimpleClimb::TestForClimb(ped, edge, edgeHeading, surface, true);
                    if (entity != NULL && !entity->GetIsPhysical()) {
                        fprintf(stderr, "mp: climb at %.1f %.1f %.1f facing %.2f, edge %.1f up\n", px, py, pz + 1.0f,
                                facing, edge.z - pz);
                        found++;
                        break;
                    }
                }
            }
        }
        ped->SetPosition(was);
        ped->SetHeading(wasHeading);
        return 1;
    }
    if (sscanf(line, "look %f %f %f", &x, &y, &z) == 3) {
        lookHeld = true;
        lookAtPlayer = false;
        lookPlace = CVector(x, y, z);
        return 1;
    }
    if (strncmp(line, "look player", 11) == 0 || strncmp(line, "look head", 9) == 0) {
        lookHeld = true;
        lookAtPlayer = true;
        lookAtHead = line[5] == 'h';
        return 1;
    }
    if (strncmp(line, "look away", 9) == 0) {
        lookHeld = false;
        return 1;
    }
    if (sscanf(line, "weapon %d", &value) == 1) {
        // one of the weapons the player has, in its hands
        if (value != WEAPONTYPE_UNARMED &&
            (value < 0 || value >= WEAPONTYPE_LAST_WEAPONTYPE || ped->GetWeaponSlot((eWeaponType)value) < 0 ||
             ped->m_WeaponSlots[ped->GetWeaponSlot((eWeaponType)value)].GetWeaponType() != value))
            return 0;
        ped->SetCurrentWeapon((eWeaponType)value);
        return 1;
    }
    if (sscanf(line, "hurt %d", &value) == 1) {
        // as a fall hurts it: by its own game
        ped->m_nHealth = CMaths::Max(1.0f, ped->m_nHealth - (float)value);
        return 1;
    }
    if (strncmp(line, "smash", 5) == 0 || strncmp(line, "mend", 4) == 0 || strncmp(line, "blowup", 6) == 0 ||
        sscanf(line, "carhealth %d", &value) == 1) {
        // the vehicle the player is in or was last in, damaged or mended by the game's own code, as a crash or a
        // garage does
        CVehicle *vehicle = ped->m_pMyVehicle;
        if (vehicle == NULL)
            return 0;
        if (line[0] == 'c') {
            vehicle->m_nHealth = (float)value;
        } else if (line[0] == 'm') {
            vehicle->Fix();
            vehicle->m_nHealth = VEHICLE_HEALTH_FULL;
        } else if (line[0] == 'b') {
            vehicle->BlowUpCar(NULL, false);
        } else if (vehicle->GetBaseVehicleType() == VEHICLE_TYPE_CAR) {
            CAutomobile *car = (CAutomobile *)vehicle;
            car->Damage.SetDoorStatus(BONNET, DT_DOOR_BASHED);
            car->SetDoorDamage(BONNET, false);
            car->Damage.SetDoorStatus(FRONT_RIGHT_DOOR, DT_DOOR_MISSING);
            car->SetDoorDamage(FRONT_RIGHT_DOOR, false);
            car->Damage.SetPanelStatus(FRONT_BUMPER, DT_PANEL_MISSING);
            car->SetBumperDamage(FRONT_BUMPER, false);
            car->Damage.SetPanelStatus(WINDSCREEN_PANEL, DT_PANEL_BASHED);
            car->SetPanelDamage(WINDSCREEN_PANEL, false);
            car->Damage.SetPanelStatus(REAR_BUMPER, DT_PANEL_BASHED);
            car->SetBumperDamage(REAR_BUMPER, false);
            car->Damage.SetLightStatus(LEFT_HEADLIGHT, DT_LIGHT_SMASHED);
            car->Damage.SetWheelStatus(REAR_LEFT_WHEEL, DT_WHEEL_BURST);
            vehicle->m_nHealth = 600.0f;
        }
        return 1;
    }
    if (strncmp(line, "hydraulics", 10) == 0 || sscanf(line, "nitro %d", &value) == 1) {
        // the vehicle the player is in, fitted as the garage fits it: hydraulics, or that many nitro boosts
        CVehicle *vehicle = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
        if (vehicle == NULL || vehicle->GetBaseVehicleType() != VEHICLE_TYPE_CAR)
            return 0;
        if (line[0] == 'n') {
            ((CAutomobile *)vehicle)->NitrousControl((int8)value);
            return 1;
        }
        if (!CStreaming::HasModelLoaded(MI_HYDRAULICS)) {
            CStreaming::RequestModel(MI_HYDRAULICS, STRFLAG_FORCE_LOAD | STRFLAG_PRIORITY_LOAD);
            CStreaming::LoadAllRequestedModels(true);
        }
        vehicle->AddVehicleUpgrade(MI_HYDRAULICS);
        return 1;
    }
    if (sscanf(line, "trailer %d", &value) == 1) {
        // a vehicle of that model made behind the one the player drives, and hooked to it as backing up to it does
        CVehicle *tractor = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
        if (tractor == NULL)
            return 0;
        CVehicle *trailer = CCheat::VehicleCheat(value);
        if (trailer == NULL)
            return 0;
        trailer->Teleport(tractor->GetPosition() - tractor->GetMatrix().GetForward() * 9.0f, false);
        trailer->SetHeading(tractor->GetHeading());
        return trailer->SetTowLink(tractor, true) ? 1 : 0;
    }
    if (strncmp(line, "unhitch", 7) == 0) {
        CVehicle *tractor = ped->m_nPedFlags.bInVehicle ? ped->m_pMyVehicle : NULL;
        if (tractor == NULL)
            return 0;
        if (tractor->m_pVehicleBeingTowed != NULL)  // (the game may have let it go itself: braking hard does)
            tractor->m_pVehicleBeingTowed->BreakTowLink();
        return 1;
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

// Held: where, as the matrix of what is held (the vehicle the player drives, or the player).
static bool localHeld;
static bool heldSet;
static CMatrix heldMatrix;

// The vehicle the server gave the local player (MpGameLocalMount), or -1.
static int mountHandle = -1;

int MpGameMountHandle(void)
{
    return VehicleAt(mountHandle) != NULL ? mountHandle : -1;
}

void MpGameLocalMount(uint16_t model, const float *position, float heading, const uint8_t *colours)
{
    CPlayerPed *ped = FindPlayerPed();
    if (ped == NULL || localDead)
        return;
    if (ped->m_nPedFlags.bInVehicle)
        PutLocalOut();
    if (mountHandle >= 0) {
        MpGameVehicleRemove(mountHandle);
        mountHandle = -1;
    }
    heldSet = false;  // held: where it is put now
    if (model == 0)
        return;
    MpVehicleState state = {};
    for (int i = 0; i < 3; i++)
        state.position[i] = position[i];
    state.rotation[2] = CMaths::Sin(heading * 0.5f);
    state.rotation[3] = CMaths::Cos(heading * 0.5f);
    state.health = 1000;
    state.colours[0] = colours[0];
    state.colours[1] = colours[1];
    ped->Teleport(CVector(position[0], position[1], position[2] + 1.0f), false);
    int handle = MpGameVehicleCreate(model, &state);
    CVehicle *vehicle = VehicleAt(handle);
    if (vehicle == NULL)
        return;
    MpGameVehicleSetOwned(handle, 1);
    // sat at its wheel as the script's WARP_CHAR_INTO_CAR does (Control/script4.cpp)
    ped->GetPedIntelligence()->FlushImmediately(false);
    CTaskSimpleCarSetPedInAsDriver task(vehicle, NULL);
    task.SetIsWarpingPedIntoCar();
    task.ProcessPed(ped);
    TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
    mountHandle = handle;
}

void MpGameLocalHold(int on)
{
    localHeld = on != 0;
    heldSet = false;
}

void MpGameHoldFrame(void)
{
    CPlayerPed *ped = FindPlayerPed();
    if (!localHeld || ped == NULL || localDead)
        return;
    CPhysical *held = ped;
    if (ped->m_nPedFlags.bInVehicle && ped->m_pMyVehicle != NULL)
        held = ped->m_pMyVehicle;
    if (!heldSet) {
        heldMatrix = held->GetMatrix();
        heldSet = true;
    }
    held->GetMatrix().GetRight() = heldMatrix.GetRight();
    held->GetMatrix().GetForward() = heldMatrix.GetForward();
    held->GetMatrix().GetUp() = heldMatrix.GetUp();
    held->SetPosition(heldMatrix.GetTranslate());
    held->SetMoveSpeed(CVector(0.0f, 0.0f, 0.0f));
    held->SetTurnSpeed(CVector(0.0f, 0.0f, 0.0f));
}

// Whether the game makes its own people and its own traffic: the server's word (the story's scripts, which set the
// same two numbers, don't run under a server).
static bool makesPeds = true;
static bool makesVehicles = true;

// The game's car generators (Vehicles/cargen.cpp) make no parked car while the server wants none.
bool MpGameNoParkedCars(void)
{
    return !makesVehicles;
}

void MpGamePopulationFrame(void)
{
    // every frame: the game puts them back to 1 when it starts a session again
    CPopulation::PedDensityMultiplier = makesPeds ? 1.0f : 0.0f;
    CCarCtrl::CarDensityMultiplier = makesVehicles ? 1.0f : 0.0f;
}

void MpGamePopulation(int peds, int vehicles, const int *keep, int count)
{
    makesPeds = peds != 0;
    makesVehicles = vehicles != 0;
    MpGamePopulationFrame();
    CPlayerPed *player = FindPlayerPed();
    int vehiclesGone = 0;
    int pedsBefore = CPools::GetPedPool().GetNoOfUsedSpaces();
    if (!makesVehicles) {
        // as CWorld::ClearCarsFromArea, over the whole map: the game's own traffic and parked cars, with who is in
        // them. Not the one the local player is in, nor those the server knows (the players' are the mission's)
        CVehiclePool &pool = CPools::GetVehiclePool();
        for (int i = 0; i < pool.GetSize(); i++) {
            CVehicle *vehicle = pool.GetSlot(i);
            if (vehicle == NULL || !vehicle->CanBeDeleted())
                continue;
            if (player != NULL && (player->m_pMyVehicle == vehicle || vehicle->pDriver == player))
                continue;
            int handle = pool.GetIndex(vehicle);
            bool kept = false;
            for (int k = 0; k < count && !kept; k++)
                kept = keep[k] == handle;
            if (kept)
                continue;
            if (vehicle->pDriver != NULL) {
                CPed *driver = vehicle->pDriver;
                CPopulation::RemovePed(driver);
                TIDYREF(vehicle->pDriver, (CEntity **)&vehicle->pDriver);
                vehicle->pDriver = NULL;
            }
            for (int seat = 0; seat < vehicle->m_nMaxPassengers; seat++) {
                CPed *passenger = vehicle->pPassengers[seat];
                if (passenger != NULL) {
                    vehicle->RemovePassenger(passenger);
                    CPopulation::RemovePed(passenger);
                }
            }
            CCarCtrl::RemoveFromInterestingVehicleList(vehicle);
            CWorld::Remove(vehicle);
            delete vehicle;
            vehiclesGone++;
        }
    }
    if (!makesPeds)
        CPopulation::RemoveAllRandomPeds();  // those on foot; a driver goes with its car, or keeps driving it
    fprintf(stderr, "mp: population: %d vehicles and %d people of the game's own went\n", vehiclesGone,
            pedsBefore - CPools::GetPedPool().GetNoOfUsedSpaces());
}

// The server's marks: the game's checkpoint and the blip on the map, by the server's number.
static std::map<int, std::pair<int32, int32> > marks;

void MpGameMark(int id, int kind, const float *position, const float *toward, float size)
{
    std::map<int, std::pair<int32, int32> >::iterator known = marks.find(id);
    if (known != marks.end()) {
        CTheScripts::RemoveScriptCheckpoint(known->second.first);
        CRadar::ClearBlip(known->second.second);
        marks.erase(known);
    }
    if (kind == MP_MARK_NONE)
        return;
    int32 checkpoint = CTheScripts::AddScriptCheckpoint(position[0], position[1], position[2], toward[0], toward[1],
                                                        toward[2], size,
                                                        kind == MP_MARK_FINISH ? CHECKPOINT_ENDTUBE : CHECKPOINT_TUBE);
    int32 blip = CRadar::SetCoordBlip(BLIPTYPE_COORDS, CVector(position[0], position[1], position[2]), 0,
                                      BLIPDISPLAY_BLIPONLY, NULL);
    marks[id] = std::make_pair(checkpoint, blip);
}
