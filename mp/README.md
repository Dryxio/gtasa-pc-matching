# mp: the multiplayer

A multiplayer for the game this repository builds, written from scratch: a dedicated server, a client module inside
the game, and one network core both are built on. It targets
Windows, macOS, Linux, Android and iOS as native builds, and 1000 players a server.

This folder is not part of the upstream project (Almamu/gtasa-pc-matching). It lives on a fork that follows upstream's
`main`, so it is laid out to merge with it without conflicts.

## Layout

| Folder | What | Language |
|---|---|---|
| `mp/client/` | the client module, built into the game when `-DGTASA_MP=ON`: the bridge between the game's entities and the core | C++17 |
| `mp/core/` | the network core, used by the server and linked into the game: connection, lanes, encryption, messages | Rust |
| `mp/server/` | the dedicated server | Rust |
| `mp/bot/` | clients with no game, for load and hostile tests | Rust |
| `mp/directory/` | the directory of games: what the launcher's catalogue reads and game servers announce themselves to | Rust |
| `mp/launcher/` | the launcher: the catalogue of games, the game's install and updates, Play (`core/` does it and is tested, `app/` is its window) | Rust, and a page of HTML |
| `mp/schema/` | the scripting API, described once for every scripting language: `api.json` | JSON |
| `mp/sdk/` | what a gamemode imports: the players, the events, the calls, generated from the schema | TypeScript |
| `mp/gamemodes/` | the gamemodes: `freeroam` (weapons, places, poses, the clock: what there is to try) and `bust` (BUST's time trials, ported from its MTA resource) | TypeScript |
| `mp/docs/` | the design: [what has to be synchronised](docs/sync-inventory.md), [the architecture](docs/architecture.md), [security](docs/security.md) | |

## Rules

1. **The engine is ours to change.** We build the game from its source, so no limit of it is a limit of the
   multiplayer: player slots, pool sizes, what assumes one player, how the world is loaded, what the server knows of
   the game. The design is chosen first; then the engine is changed to fit it. MTA and SA-MP had to work around a
   closed executable, and that's the difference this project exists for.
2. **Our own code is in `mp/`**; what has to change in the game is changed in the game, where it belongs.
3. **Every change outside `mp/` is under `#if defined(GTA_MP)`**, with the original text kept in the `#else` when
   text is replaced, as the ports do with `GTA_PORT`. That's about form, not about how much may change: upstream
   moves hundreds of files a week, and a guarded change is one a merge can't silently undo and a reader can find.
4. **Off by default.** Without `-DGTASA_MP=ON` nothing of `mp/` is compiled, no guarded change applies, and every
   upstream build, the matching ones included, is byte for byte what it was.
5. **Changes outside `mp/` are listed below**, so a merge that drops one is noticed.
6. **Built fresh.** MTA and SA-MP are references for what a multiplayer has to cover (what is synchronised, which
   features exist), not for how: no code or synchronisation logic is taken from them.

## Changes outside mp/

| File | Where | Call |
|---|---|---|
| `port/linux/CMakeLists.txt` | the end of the file | `option(GTASA_MP)` and `include(mp/client/client.cmake)` |
| `port/linux/platform/osw_linux.cpp` | the includes | `#include "mp_client.h"` |
| `port/linux/platform/osw_linux.cpp` | `main`, after `PortRendererStarted()` | `MpClientStart()` |
| `port/linux/platform/osw_linux.cpp` | `main`, at `case GS_PLAYING_GAME` | `MpClientFrame()` |
| `port/linux/platform/osw_linux.cpp` | `main`, before `CGame::Shutdown()` | `MpClientStop()` |
| `port/linux/platform/osw_linux.cpp` | `psSelectDevice` | `$GTASA_PORT_RESOLUTION=max`: the display's largest mode, for playing a build by hand |
| `src/Game/Core/Pad.cpp` | `CPad::UpdatePads`, after the pads' update | `MpGamePadHook()`: a test script's hold on the local pad |
| `port/linux/platform/window_sdl2.cpp`, `platform.h` | beside `PortTakeScreenshotRequest` | `PortRequestScreenshot()`: a test script's `shot` |
| `port/linux/platform/window_sdl2.cpp` | the events' loop, at `SDL_KEYDOWN` and a new `SDL_TEXTINPUT` | `MpClientKeyDown()`, `MpClientKeyUp()`, `MpClientTyped()`, `MpClientTyping()`: the chat takes the key that opens it and, while a line is typed, every key; `Tab` held shows the scores |
| `src/Game/Control/script.cpp` | the top of `CTheScripts::Process` | `MpGameWorldIsServers()`: given a server, the player is made by the module and the story's scripts are taken off the list; only the streamed scripts the module starts itself run (the player's parachute) |
| `src/Game/Core/main.cpp` | the end of `Render2dStuffAfterFade` | `MpGameDrawUi()`: the chat, the kill feed and the players' names, drawn over the game's own display |
| `src/Game/Peds/PlayerPed.cpp` | where the player's group of movement animations is chosen | under a server every player walks as its model does, as the game's second player already did |
| `src/Game/Vehicles/Vehicle.cpp` | the top of `CVehicle::ProcessSirenAndHorn` | `MpGameVehicleHornHook()`: a remote player's vehicle has its horn and siren from its own game, not from the local pad |
| `src/Game/Core/Physical.cpp` | the three collision loops (`ProcessShiftSectorList`, `ProcessCollisionSectorList`, `ProcessCollisionSectorList_SimpleCar`), in the test of the two that touch | `MpGameNoCollision()`: the gamemode has two players' bodies or vehicles, or one of its actors and somebody, go through each other |
| `src/Game/Core/Init_overlay.cpp` | `cHandlingDataMgr::LoadHandlingData`, before each line is turned into the game's units | `MpGameHandlingLoaded()`, `MpGameBikeHandlingLoaded()`: the line as handling.cfg has it is kept, to make a vehicle's own handling from |
| `src/Game/Vehicles/handlingMgr.h` | `cHandlingDataMgr::ConvertDataToGameUnits` | public, for the same |
| `src/Game/Vehicles/Automobile.cpp` | `ProcessControl`, the car that floats as a boat | `MpGameBoatHandling()`: the boat handling the gamemode gave that vehicle |
| `src/Game/win/osw.cpp` | the Windows game's window: `WinMain`'s loop, `MainWndProc`'s keys, `WM_CHAR`, mouse and `WM_SETCURSOR`, `DInput8_GetMouseState` | what `port/linux/platform/osw_linux.cpp` and `window_sdl2.cpp` do for the other ports: `MpClientStart()`, `MpClientFrame()`, `MpClientStop()`; the chat's and the display scripts' keys, text and mouse; on a server the game leaves the main menu at once and goes on while its window is away; the mouse isn't the game's while a line is typed or a menu is open |
| `tools/modernx64.py` | `build_exe` | with `GTASA_MP` in the environment the 64-bit Windows exe has the client module: `GTA_MP` for every unit, the module's files, QuickJS, the bridge, and `mp/core` built by cargo with the static C runtime; into `build/modern-x64-...-mp/` |
| `src/Game/Control/gamelogic.cpp` | `CGameLogic::Update`, the dead player's wait | `MpGameRespawnPending()`: a place the server has given isn't waited for, whatever the death has played |
| `src/Game/Weapons/Weapon.cpp` | the top of `CWeapon::GenerateDamageEvent` | `MpGameDamageHook()`: a bullet or a blow on a remote player, or a remote player's, does nothing here; the local player's is told to the server, with the piece of the body it hit; a remote player's gas or spray on the local player is told as its doing |
| `src/Game/Vehicles/Vehicle.cpp` | the top of `CVehicle::InflictDamage` | `MpGameVehicleDamageHook()`: a vehicle is damaged by the game that simulates it; the local player's bullet on another game's is told to the server, and a remote player's shown bullet does nothing to this game's |
| `src/Game/Weapons/Weapon.cpp` | `CWeapon::FireInstantHit` and `CWeapon::DoBulletImpact`, where a bullet bursts a tyre | the same hook, with the wheel |
| `src/Game/Weapons/Explosion.cpp` | the top of `CExplosion::AddExplosion` | `MpGameExplosionAdded()`: where the local player's grenade, charge, rocket or molotov went off is told to the server |
| `port/linux/platform/window_sdl2.cpp` | the events' loop: `SDL_KEYDOWN`/`SDL_KEYUP`, `SDL_MOUSEMOTION`, new `SDL_MOUSEBUTTON*`, `SDL_MOUSEWHEEL` | `MpClientKey()`, `MpClientMouse()`, `MpClientMouseButton()`, `MpClientWheel()`: the display scripts' keys and mouse |
| `port/linux/platform/window_sdl2.cpp` | `PortWindowWarpMouse()` | no warp while a display script's menu has the pointer: the play's re-centring of every frame held it in the middle |
| `port/linux/platform/window_sdl2.cpp` | `UpdateRelativeMouse`, `PortWindowGetMouseState` | `MpClientPointing()`: the pointer is free and shown while a script's menu is open |
| `src/Game/Vehicles/Vehicle.cpp` | the top of `CVehicle::UpdateClumpAlpha` | `MpGameGhostAlphaHook()`: a ghost is as opaque as the multiplayer says, not faded by the game |
| `src/Game/Vehicles/cargen.cpp` | the top of `CTheCarGenerators::Process` | `MpGameNoParkedCars()`: no parked car is made while the server wants no vehicles of the game's own (`setPopulation`) |
| `src/Game/Task/TaskBasic.cpp` | `CTaskComplexOnFire::ComputeFireDamage` | `MpGameFireHook()`: the local player burns in its own game, and the server is told whose fire it is |
| `src/Game/Task/TaskAttack.cpp` | `CTaskSimpleGangDriveBy::ProcessPed` | a player leaning out of a window can be shot (`bTestForShotInVehicle`), as the game's other peds are; the game leaves its player out |
| `src/Game/Task/TaskPlayer.cpp` | `ProcessPlayerWeapon`, before the fight's command is given | `MpGameFightHook()`: the command is kept for the other games; no kill by stealth on a player |
| `src/Game/Weapons/ProjectileInfo.cpp` | `CProjectileInfo::AddProjectile`, before the projectile is made | `MpGameProjectileHook()`: the local player's is told to the server, a remote player's is made as its game said |
| `src/Game/Weapons/ProjectileInfo.cpp` | `CProjectileInfo::Update`, where a thrown thing's time is up | `MpGameFuseHook()`: a remote player's grenade waits to be told where it went off in its own game |
| `src/Game/Weapons/Weapon.cpp` | `CVehicle::DoDriveByShootings`, once it knows the side looked to and whether it fires | `MpGameDriveByHook()`: a remote driver's are its own game's, not this game's camera's; the local player's are kept for the others |
| `src/Game/Task/TaskCar.cpp` | `CTaskSimpleCarDrive::ProcessPed`, a passenger's part | `MpGameLeanStarts()`: a passenger that aims starts the game's leaning-out task |
| `src/Game/Task/TaskAttack.cpp` | `CTaskSimpleGangDriveBy`: `ProcessPed`, `PlayerTarget`, `FireGun`, `AimGun` | `MpGameLeanAim()`, `MpGameLeanEnds()`: a remote player aims at the place its own game says, not by this game's camera; a player leans back in when it stops aiming; a seated player's gun is brought out |
| `src/Game/Core/World.cpp` | `CWorld::UseDetonator` | `MpGameDetonatorHook()`: a detonator sets off its owner's charges only, and the others are told |
| `src/Game/Core/World.cpp` | `CWorld::TriggerExplosionSectorList` | `MpGameExplosionHook()`, `MpGameExplosionVehicleHook()`, `MpGameExplosionSpares()`: the local player's blast on a remote player, or on a vehicle another game simulates, is told to the server; a remote player's throws the local player without hurting it here |
| `src/Game/Control/gamelogic.cpp` | `CGameLogic::Update`, `GAMESTATE_DEATH` | `MpGameRespawnHook()`: on a server the dead player waits for the server's word and comes back where it says, with no hospital fee, no weapons taken and the clock left alone |
| `src/Game/Task/TaskPlayer.cpp` | the top of `CTaskSimpleSwim::ProcessControlInput` | `MpGameSwimHook()`: a remote player swims as its own game says (the stroke, the dive and its angle), not from a pad that only carries walking |
| `src/Game/EventHandler/EventHandler.cpp` | `ComputeDamageResponse`, once the response's animation is chosen | `MpGameReactionHook()`: the local player's flinch or fall is told to the other games |
| `src/Game/Task/TaskJumpFall.h` | `CTaskSimpleFall` | `MpAnimId()`, `MpAnimGroup()`: which fall the local player is in |
| `src/Game/Animation/AnimBlendAssocGroup.h` | `CAnimBlendAssocGroup` | `MpHasAnimation()`: an animation another game names is checked before it is played |
| `port/linux/platform/window_sdl2.cpp` | the events' loop, at `SDL_KEYDOWN` | the G key is `MP_KEY_PASSENGER` |
| `port/linux/platform/osw_linux.cpp` | `HandleEvent`, `PORT_EVENT_FOCUS`, and where the main loop holds the mouse | with a server the game goes on while its window is away: it only lets go of the mouse and the keys |
| `port/linux/platform/window_sdl2.cpp` | where a windowed mode's window is sized, and `PortWindowGetMouseState` | `$GTASA_PORT_WINDOW=x,y,width,height` places the window; a window that isn't typed into reads no mouse |
| `src/Game/Task/TaskJumpFall.h`, `TaskJumpFall.cpp` | `CTaskSimpleJetPack`, and the top of its `ProcessControlInput` | `MpGetThrust()`, `MpSetThrust()`, `MpFinish()`, `MpGameJetpackHook()`: a remote player's jetpack takes its thrust from its own game's, and the server can take a jetpack off |

In the engine, for remote players that are players of the game (docs/architecture.md, decision 5):

| File | What changes |
|---|---|
| `src/Game/Core/World.h` | `WORLD_MAX_PLAYERS` is 2 + 64: a slot for each remote player shown (`MP_FIRST_REMOTE_PLAYER`, `MP_MAX_REMOTE_PLAYERS`) |
| `src/Game/Core/World.cpp` | `Players` has that size; `ShutDown`'s clean-up and `FindPlayerSlotWithPedPointer` go over all the slots |
| `src/Game/Core/Pad.cpp` | a pad for each slot (`MAX_PADS`) |
| `src/Game/Peds/PedGroup.h` | a ped group for each remote slot (`MAX_NUM_GROUPS`) |
| `src/Game/Core/player.h` | `CPlayerPedData` knows its slot and whether another game plays it (`m_nMpSlot`, `m_bMpRemote`) |
| `src/Game/Peds/PlayerPed.h`, `.cpp` | `GetPadFromPlayer` is the slot's pad; `IsRemote`, `GetViewOrientation`; `GetPlayerInfoForThisPlayerPed` goes over all the slots; `ControlButtonSprint` takes a remote player's sprint button as its game's decision |
| `src/Game/Task/TaskPlayer.cpp` | on foot, the stick is turned by `GetViewOrientation` (the camera for the local player, the world for a remote one); a remote player doesn't run `ProcessPlayerWeapon`, which drives the camera |
| `src/Game/Renderer/RealTimeShadow.cpp` | the player's shadow is the local player's; a remote player gets one as any ped does |
| `src/Game/Peds/PlayerPed.h` | `GetPadNumber`: the pad of the player's slot, for the vehicle it drives |
| `src/Game/Vehicles/Automobile.cpp`, `Bike.cpp`, `Bmx.cpp`, `QuadBike.cpp`, `boat.cpp` | a vehicle a player drives reads its driver's pad (`ProcessControlInputs(GetPadNumber())`), where it took the ped type or the first two slots for the pad's number; a bike looks at its own rider, not the local player |
| `src/Game/Vehicles/Vehicle.h` | `GetSteer`, `SetSteer`: the steering smoothed from the stick, which a remote driver's vehicle is given |
| `src/Game/Task/TaskAttack.h`, `.cpp` | `CTaskSimpleUseGun::MpSetTarget`: where a remote player aims, said every frame; a remote player's gun task doesn't read the local camera |
| `src/Game/Weapons/Weapon.cpp` | `CWeapon::Fire`: a remote player's sniper rifle and first-person M16 don't shoot from the local camera |

## Building

The game with the client module, on macOS (docs/macos-port.md has the rest). It needs Rust (`cargo`), which builds
the core:

```sh
cmake -G Ninja -S port/linux -B build/macos-mp -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGTASA_MP=ON
cmake --build build/macos-mp
```

On Windows, the 64-bit exe (ide/README.md's "x64": Visual Studio 2022 or later, LLVM's installer, Python, `deps\`)
with Rust from rustup, from the repository's root. It's the game's own Windows window (`src/Game/win/osw.cpp`) with
Direct3D 9 and OpenGL, run from the game's folder:

```bat
set GTASA_MP=1
py -3 tools\modern.py --link --x64 --opt --fixes        & rem build\modern-x64-opt-fixes-mp\gta_sa.exe
```

`GTASA_MP_LOG=<file>` has the module write what it says there: a Windows game has no console. Tried once (2026-12-08):
a chase played between a Mac and a Windows laptop on one network, the server on the Mac. Known gaps: no Vulkan there
without `glslc`; a test script's `shot` is the SDL window's only; the pointer of a display script's menu hasn't been
tried in full screen; L (the doors' lock) and what the other ports' window does for a pad haven't been tried.

The server, the bots and the tests, from `mp/`:

```sh
cargo run --release -p sao-server -- 0.0.0.0:7777
cargo run --release -p sao-bot -- 127.0.0.1:7777 100 30 300   # 100 bots for 30 s in a disc of 300 units
cargo test --workspace
```

The game joins a server with `GTASA_MP_SERVER=host:port` (and `GTASA_MP_NAME`) in its environment. Its identity
is a key it makes at its first connection, `sao-identity.key` in the game's user folder (or the file
`$GTASA_MP_IDENTITY` names): whoever has the file is that player, so it is to be kept and never shared.

## The bench

Testing is done by the games themselves, played by scripts, with no window and nobody at the keyboard:

```sh
# the game with no window, no renderer and no sound: it runs the whole simulation
cmake -G Ninja -S port/linux -B build/headless-mp -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGTASA_MP=ON \
  -DGTASA_PORT_WINDOW=headless -DGTASA_PORT_RENDERER=null -DGTASA_PORT_AUDIO=null -DGTASA_PORT_MOVIES=null \
  -DGTASA_PORT_USERTRACKS=null
cmake --build build/headless-mp
python3 mp/bench/bench.py <game data folder> Driver=mp/bench/driving-driver.txt Watcher=mp/bench/driving-watcher.txt
```

`bench.py` starts a server and one game for each `<name>=<script>`, waits for them to quit, and prints for each game
the gap between where it showed the others and where their own games had them, grouped by what they were doing.
About 45 seconds a run. `--windowed` runs the window build (`build/macos-mp`) instead, where a script's `shot`
writes what the game drew to a PNG in the run's folder: the numbers come from the headless run (macOS slows a
window that is covered), the pictures from the windowed one.

`--ping <ms> --jitter <ms> --loss <percent>` put a bad network between the games and the server: every datagram,
each way, is held for half the ping plus up to the jitter, so some overtake others, or lost. And each game traces,
every frame and with the computer's clock, where it has what it simulates and where it shows what the others
simulate (`$GTASA_MP_TRACE`): the bench sets one against the other and prints what a player would have seen, for
each player and vehicle: how long ago the real one was where it's shown ("behind"), and how far it's shown from the
path the real one took ("off the path", which is what's wrong whatever the delay).

A script (`$GTASA_MP_SCRIPT`, one `<seconds> <command>` a line) starts when the game is being played, the intro
skipped, and holds the local pad's buttons and sticks as a player would (`pad LeftStickY -128`), or does what a
test needs done at once: `warp`, `car <model>`, `shot <name>`, `mark <text>`, `report`, `quit`
(mp/client/src/game_bridge.h). The scripts so far, in pairs: `onfoot-walker.txt` with `watcher.txt`,
`driving-driver.txt` with `driving-watcher.txt`, `swap-first.txt` with `swap-second.txt`, `passenger-driver.txt`
with `passenger-rider.txt`, `fight-first.txt` with `fight-second.txt`, `damage-owner.txt` with `damage-watcher.txt`
(a car smashed, mended, set burning and blown up with `smash`, `mend`, `carhealth <n>` and `blowup`; the bench
prints each vehicle's health and parts as the game that has it and the games that show it last said them).

When two vehicles of two games came within 7 m of each other the bench prints a `== contacts` part: how far the
two games disagree on where one car is from the other at the same moment ("apart": zero when both players see
the same crash), how far each game shows the other's car from where its own game has it ("ghost"), and how long
that takes to be under 25 cm again. `towall <x> <y> <z> <heading> <metres>` puts the player's vehicle that many
metres before the first wall met from that place going that way, facing it: two games given the same line stand
on it.

For each vehicle the bench also prints how far each game showed its nose and its roll from its own game's (a
wheelie, a bank), and the same for its moving parts when they moved: the rotor's or propeller's speed, the
landing gear, the moving part, the turret, the nitro and the vehicle it tows. `hydraulics` and `nitro <boosts>`
fit the vehicle the script's player sits in, `trailer <model>` makes a vehicle behind it and hooks it up, and
`unhitch` lets it go.

`--spawn "x,y,z,heading;..."` and `--loadout "weapon:ammunition,..."` are the server's `$SAO_SPAWN` and
`$SAO_LOADOUT`: where it puts players, each in turn, and the weapons it gives them (`--armour <n>` is
`$SAO_ARMOUR`). The fight scripts need both
(`--spawn "1600,-2494,13.6,4.71;1612,-2494,13.6,1.57;1606,-2486,13.6,3.14" --loadout "24:500,31:500"`); for a
game with weapons the bench also prints its bullets that hit, the times it was hurt, the deaths it was told of and
its health as the server had it. A script holds a weapon with `weapon <n>`, points its camera with `look player`
(at the nearest other player; `look head` at its head, wherever that is), `look <x> <y> <z>` or `look away`, and
hurts itself with `hurt <n>`. `findclimb` looks for something to climb in front of the player, and `ride` presses
the passenger's key. `carcolour <a> <b>`, `siren <0|1>` and `door <n> <0-3>` change the vehicle it sits in, and `world` says the
clock and weather its game has. `say <text>` says a line in the chat, and `hud 0` hides the game's own display
(the weapon, the clock, the money, the radar).

## Playing by hand

    python3 mp/bench/play.py <game data folder> [<players>]

starts a server with the freeroam gamemode (`mp/gamemodes/freeroam`; another with `$SAO_GAMEMODE`) and that many games (2) in windows side by side, named
A, B…, at Grove Street. Each has a folder of its own that stays from one launch to the next
(`~/Library/Application Support/San Andreas Online/play/<name>`, or `$SAO_PLAY_USERS`), so its settings and key
bindings are kept; `$SAO_PLAY_WIDTH`, `$SAO_PLAY_HEIGHT` and `$SAO_PLAY_TOP` size the windows; `$SAO_PLAY_LISTEN` (`0.0.0.0:7777`) opens its server to other machines. Click a window to play in it; the other goes on. T opens the chat, G gets in as a
passenger, Tab holds the scores. In the chat, a line that starts with a slash is a command:

| Command | What it does | Whose |
|---|---|---|
| `/weapons`, `/weapon <n> [rounds]` | a kit (blade, pistol, shotgun, uzi, M4, sniper rifle, rockets, grenades), or one weapon by the game's number | the server's |
| `/heal`, `/armour [n]`, `/kill` | full health, armour, death | the server's |
| `/tp <x y z>`, `/tp <player>`, `/tp <place>`, `/places`, `/pos` | puts the player there; the places are grove, airport, sea, beach, downtown, sf, lv, chiliad, tower (the roof to jump from) and sky (900 m up) | the server's |
| `/jetpack` | a jetpack, and off again | the server's |
| `/parachute` | a parachute: the game's own, once falling from high enough; the fire key opens it | the server gives it, the game's script flies it |
| `/action <name>`, or the name alone: `/handsup`, `/cuffed`, `/phone`, `/sit`, `/smoke`, `/beer`, `/wine`, `/sprunk`, `/dance1` to `/dance4`, `/carry`, `/piss` | what SA-MP calls a special action; asked again, or the key that gets out of a vehicle, ends it | the server's |
| `/anim <file> <name> [loop] [freeze] [moves] [upper]`, `/stop` | any animation of the game by its file's and its own names (`/anim PED handsup freeze`), and its end | the server's |
| `/time <h[:m]>`, `/weather <n>` | the world's clock and weather, for everybody | the server's |
| `/veh <model or name>` | a vehicle in front of the player, sat at its wheel (`/veh infernus`, `/veh 522`) | the game's, then registered as any vehicle |
| `/skin <n>` | what the player looks like | the game asks, the server decides |
| `/help` | the list | the server's |

These commands are the freeroam gamemode's (`mp/gamemodes/freeroam/main.ts`): each is a few lines of TypeScript
that ask the server, which still decides. The server has the same ones built in for the bench, given to any player
when `$SAO_COMMANDS` is set and no gamemode is attached.

## The launcher and the directory

A player doesn't pick a server: they pick a **game** in the launcher, a tile with a title, a picture and how many
play it now, and press Play. What runs behind a game, one server or twenty, is the directory's to know.

- **The directory** (`mp/directory`, `sao-directory [address] [folder]`) is a small web service that keeps the games
  (a title of 3 to 32 characters, a line, a description, a genre of six, five tags, an author, a picture) in one
  file and their **parties** in memory. A game is made with `POST /v1/games` and answered with its **key**, once:
  the directory keeps only its hash, and that key is what changes the game, sets its picture, removes it and lets a
  server say it runs it. A picture is a PNG or a JPEG, 16:9 to a hundredth, 640 to 1920 wide, 2 MB at most (1920 ×
  1080 is what the launcher is drawn for); what isn't one is refused by its first bytes. Each address can make five
  games a minute and write 240 times. `$SAO_DIRECTORY_REVIEW=1` keeps a new game out of the catalogue until the
  administrator's key (`$SAO_DIRECTORY_ADMIN`) approves it; that key also hides and removes any game.
- **A server announces itself** (`mp/server/src/announce.rs`): with `$SAO_DIRECTORY`, `$SAO_GAME` and
  `$SAO_GAME_KEY` it says every ten seconds, from a thread of its own, its port, its players, its room and its
  protocol; silent for thirty seconds, a party is forgotten. `$SAO_PUBLIC_HOST` is the name players reach it at
  when it isn't the address it speaks from. A directory that is down never holds a tick.
- **Play** is `POST /v1/games/<id>/join` with the game's protocol: the directory answers the address of the
  fullest party that still has room and speaks that protocol, so players are put together rather than spread; or
  why not (`closed`: nobody runs it, `full`, `update`: the parties are newer than the game, `behind`: they are
  older).
- **The launcher** (`mp/launcher`) is a Mac app of 10 MB. At its first start it asks where the player's own copy of
  the game's data is (it finds the usual places by itself, and checks the folder is one) and for a name. It ships
  no game data and no game: **the game is a release it downloads** to
  `~/Library/Application Support/San Andreas Online/game/<version>`, 24 MB today, and keeps up to date by itself
  when it starts. Its pages: the catalogue (the fullest game first, the genres, a search, what was played last),
  a game's page, the favourites, **Create** (publish a game, set its picture, and the one line that starts a
  server announcing it) and the settings. It speaks French on a French system and English otherwise.
  `sao://jeu/<id>` opens a game's page from anywhere a link can be clicked.
- **A release is signed.** `sao-release pack` archives the game's bundle and the launcher's, and writes a manifest
  (each archive's version, size and SHA-256) signed with the project's release key (ed25519); the launcher is built
  with the key's public half (`mp/launcher/release.pub`). A manifest whose signature doesn't hold is refused before
  anything is downloaded, an archive that isn't byte for byte the one the manifest names is refused after, and a
  release older than what is installed is never taken: who serves the files, or sits between, can't make a launcher
  install anything. The launcher replaces itself the same way (its bundle is put beside, checked, then swapped,
  and it opens again). The secret half is in no repository: who holds it decides what every launcher installs.
- **Building and trying it**: `cargo build --release` in `mp` (the directory, the server) and in `mp/launcher`
  (`sao-release`, `sao-launcher-cli`), `npx @tauri-apps/cli@2 build` in `mp/launcher/app` (the app, in
  `mp/launcher/target/release/bundle/macos`). `python3 mp/bench/launcher.py serve` then runs a directory with
  freeroam and BUST, a server of each and a release of the game as built here, on the addresses a launcher built
  with no other default looks at; `$SAO_DEFAULT_DIRECTORY` and `$SAO_DEFAULT_RELEASES` at build time are a public
  build's. `python3 mp/bench/launcher.py test <game data folder>` is the whole chain, checked: the game installed
  from a release, both games listed, a player sent to each one's party, the real game started there and counted by
  the catalogue, an update taken, a spoiled archive and a changed manifest refused, the launcher's bundle replaced.

Known gaps: **nothing is hosted yet** (no public directory, no public release: a launcher built today looks at
this machine); the app isn't signed with an Apple developer identity, so a Mac that downloaded it refuses to open
it until told to (right-click, Open); Mac only (the archives are `ditto`'s). Changing games ends the game and
starts it again on the other party: the catalogue isn't in the game yet. A name is whatever the
player typed and two players can have the same; a player's identity (protocol 26) isn't known to the directory
yet, so no friends and no "join my friend". The directory believes a
party's address and count once its key holds: it doesn't try to reach it, and a launcher shows no ping. An update
downloads the whole game again, not what changed. A picture is kept as sent, not made smaller for the tiles. A
maker's keys are in a file of the launcher's folder: lost with it, the game can only be removed by the
administrator.

## Gamemodes

A gamemode is a TypeScript program the server runs beside itself:

    SAO_GAMEMODE=mp/gamemodes/freeroam/main.ts mp/target/release/sao-server 0.0.0.0:7777

```ts
import { server, Weapon } from "../../sdk/src/index.ts";

server.on("playerSpawn", (player) => player.giveWeapon(Weapon.M4, 200));
server.command("heal", (player) => { player.setHealth(100); return "healed"; }, "full health");
```

- **It is its own program** (Node 22 or later, which runs TypeScript as it is; `$SAO_NODE` names another), started
  by the server and talked to in lines of JSON. The server's tick never waits for it: a gamemode that is slow, stuck
  or crashed costs the players nothing but its own answers, and it is started again a second after it ends.
  `$SAO_GAMEMODE_WATCH=1` starts it again each time its files are saved.
- **It asks, the server decides.** What it calls (`giveWeapon`, `place`, `setPose`, `setClock`, `kick`…) goes
  through the same checks as everything else; a refusal comes back as an error. It is told who joins, leaves,
  spawns, dies (and by whom, with what), what is said, the commands given (a line of chat that starts with a slash:
  the gamemode's when one is attached), and where every player is ten times a second.
- **What shapes a player's game** (protocol 14, mp/server/src/worlds.rs): a **world** of the gamemode's choice
  (`setWorld`: a player sees, and is seen by, the players and vehicles of its own world only, and can't hit or be
  hit across worlds); a **vehicle given** at a place with the player at its wheel (`mount`: its game makes it and
  registers it; the server takes it away when the player is given another or leaves); being **held** where it is
  and **let go at a moment of the server's clock** (`hold`: the game lets go at that moment whatever its ping,
  measured 4 to 10 ms after it, a frame); a **place it is waited for at** (`watch`: the server tells when the
  player's way went within a radius of it, on its own clock, between the two samples that the place lies between);
  and a **mark** shown to it alone (`mark`: the game's own checkpoint, and its blip on the map).
- **The API is described once**, in `mp/schema/api.json`; `node mp/sdk/tools/generate.mjs` writes the types the kit
  is built on (`mp/sdk/src/protocol.ts`), and a test holds the server to the same list.
- **BUST's chase** (`mp/gamemodes/bust/chase.ts`, protocol 21): `/queue` (looks for an opponent, or stops),
  `/duel <player>`, `/accept`, `/decline`, `/forfeit`, and F6 on the result for a rematch with the roles the other
  way. One against one in a world of their own, emptied of the game's people and cars: the two get the same car
  drawn from BUST's ten (some more often; their colours differ), at one of BUST's eleven starts, the fugitive ahead,
  a countdown of five seconds ended at the same moment of the server's clock for both, then 3 min 30. The server
  decides, ten times a second, from what it knows of the two: the fugitive wins by being 300 m away for 5 s (lost
  under 285 m); the chaser wins by the clock, or by the fugitive under 5 km/h within 8 m of it for 4 s (lost over
  11 m or moving); a car loses with its engine burning (health 250 or less), in the water, on its roof (0.15 s for
  the fugitive, 2 s for the chaser), or without its driver; a forfeit and a leave lose at once. The first end is the
  result, shown 15 s. The rules, cars and starts are those of BUST's MTA server (its config.lua). For it a gamemode
  knows each driven vehicle's health, its being upright, its speed and its being in the water (`player.car`), and
  `player.mount` takes the car's two colours. Known gaps: the queue takes the two who waited longest, whoever they are; the
  chaser's car isn't made a little faster as on BUST's server; no camera on the result; the arrest and escape
  gauges were measured in the server's log, not looked at on the screen; a player asked while in a time trial is
  taken out of it by accepting.
- **BUST's screen** (`mp/gamemodes/bust/bust-hud.ts`): drawn as BUST's MTA server draws it (its client/hud.lua: the
  same places, sizes and colours on a 640 by 448 screen scaled up), in the game's own fonts: the logo, the player's
  card and the search for an opponent, and in a chase the opponent, the clock, the car's condition, the gauge, the
  game's own race countdown and the result with the rematch. BUST's artwork (the logo, the Discord tile) isn't in
  the repository: the screen is drawn without it unless `mp/gamemodes/bust/assets/logo.png` and `discord-icon.png`
  are there. Known gaps: the letters' sizes against MTA's fonts are matched by eye; the game's fonts have no `#`
  and no middle dot.
- **What players bump into, and a gamemode's own people** (protocol 23). `player.setCollisions({ players, vehicles })`:
  whether a player bumps into the other players on foot, and into their vehicles (and they into its own). Two
  players go through each other when either has it off, and the server tells every game about every player, so
  that all of them have the two the same way; the world, the game's own people and vehicles nobody drives stay
  solid. It is the engine's own test of the two that touch that is skipped (`CPhysical`'s collision loops), not a
  flag on one of them: a player that goes through the others still stands on the ground and is still hit by a
  bullet. MTA has this per pair and in each game's own script (`setElementCollidableWith`), SA-MP for vehicles only
  (`DisableRemoteVehicleCollisions`); here one call on the server does both. `player.showActor(id, model, position,
  heading, { solid })` and `hideActor`: somebody of the gamemode's standing there for that player (SA-MP's actors,
  MTA's `createPed`): it doesn't move, isn't hurt, isn't synchronised, and players go through it unless `solid`.
  `player.setControls` also takes `fire`, `aim` and `switchWeapon`, and the server refuses the hits of a player
  that can't fire. A display script has `sao.project(x, y, z)`: where a place of the world is on the screen.
  Known gaps: no pair of players set apart from the others (a team that is solid for itself only); an actor has
  no animation and still turns its head to a noise; a thrown weapon of a player that can't fire isn't refused;
  a modified game could still push the others (the server doesn't check contacts on foot).
- **How vehicles drive, and the camera** (protocol 24). `server.setHandling(model, handling)`: every vehicle of
  a model, in every game and for those who join later; `player.setHandling(handling)`: the vehicle that player
  drives, whatever it is, on top of its model's, going with the player from one vehicle to the next. `handling`
  is what differs from handling.cfg, by its columns' names and in its units: all of a car's line, and the lines of
  bikes, of what flies and of boats (`bike`, `flying`, `boat`); under `scale`, a number multiplies what the vehicle
  has (`{ scale: { engineAcceleration: 1.07 } }`), so that a gamemode needn't know the game's numbers; `null` gives
  the game's own back. The game shares one handling between all the vehicles of a line; a changed vehicle gets its
  own copy, made from the file's line (kept as read: the game's units aren't turned back exactly), and what the
  vehicle keeps of it (mass, centre of mass, drag, buoyancy, suspension) follows. MTA has this per model and per
  vehicle in the file's units (`setModelHandling`, `setVehicleHandling`), SA-MP not at all. `player.setCamera`:
  from a place at a place (`position`, `lookAt`), from a place watching a player (`watch`), behind a player as the
  game follows its own (`follow`), with `fov` (alone: the game's own camera's angle) and `ms`, the time the move
  from where it looks now takes; `resetCamera`, `shakeCamera(strength)`, `fadeCamera(out, ms, colour)`. BUST's
  chaser has 7% more engine and 4% more top speed than the fugitive in the same car, the screen is dark while a
  round's world comes, and the one who lost watches the one who won. `player.spawn(position?, heading?)` puts a
  player back in the world now, alive and whole (MTA's `spawnPlayer`, SA-MP's `SpawnPlayer`): a dead one doesn't wait
  for its respawn, and its game comes back at the server's word, not after its own death scene. BUST uses it for a
  driver its wreck killed on the result: the rematch starts, and the way back to the lobby is a living player's.
  Known gaps: the server doesn't know the
  game's handling numbers (no `getHandling`, and its speed check is one limit for every vehicle, whatever handling
  it was given); the suspension's limits are a model's in the game (its collision lines are shared), so one
  vehicle's change of them shows on the others of its model; a player's own handling is in its own game only (the
  others see the vehicle move as it does, but would drive it by the model's if they took the wheel); `follow` and
  `watch` of a player far away only have it in sight while the server shows it to that game (what a player is sent
  goes by where its body is, not by where its camera is: no spectating across the map yet); the camera isn't
  attached to a vehicle with an offset, nor to a gamemode's actor; a fade also covers the game's own HUD, and a
  camera moved over `ms` goes in a straight line.
- **BUST's lobby** (`mp/gamemodes/bust/lobby.ts`, `lobby-hud.ts`): Grove Street as BUST's MTA server has it (its
  config.lua, lobby.lua, interactions.lua). A player in no trial and no chase is in the lobby: the players there
  go through each other, nobody fires or aims, the town is empty, and BUST's seven hosts stand at their places with
  their titles over their heads (seen from 18 m, gold within reach). E by a host: BUST TRIALS opens the courses'
  menu, 1V1 PURSUIT joins or leaves the queue; the other five (watch live, freeroam, appearance, settings, VIP)
  say their games aren't on San Andreas Online yet. Known gaps: no standings' panel in the street; the bench
  walked nobody through a host or a player (they were put in the same place and stayed there).
- **BUST's time trial screens** (`mp/gamemodes/bust/trial-hud.ts`, `trial-menu.ts`): drawn as BUST's MTA server
  draws them (its trial_race.lua and trial_menu.lua). The menu (F2 or `/trial`): the courses on the left; on the
  right the player's best, the number of competitors, the rival, the ten best, the ghost on or off, the start. In
  a run: the panel at the bottom right with the course, the rival, the clock, the checkpoint, the best and its
  rank, the gap to the rival at each checkpoint, the game's own countdown and sounds, and the result (rival
  beaten, new personal best or run complete, the medal), F6 for the next rival, F9 to leave. The rival is chosen
  by the server as on BUST's: the player just ahead in the standings, the player's own best when first, the
  slowest of the others for a player with no time, and "BUST Rookie" at the bronze time on an empty course; the
  ghost shown is the rival's run. Known gaps: the rival can't be picked by hand; MTA's Tahoma is drawn in the
  module's own font; seen in a small window only, driven by the bench.
- **The game's own interface for a gamemode** (display scripts, `mp/sdk/src/display.d.ts`): `sao.text` writes in
  the game's fonts with `font` ("bankgothic", "pricedown", "subtitles", "gothic") and a black edge with `outline`,
  and `sao.measure` measures them; `sao.image` draws an image the gamemode gave (`server.addDisplayImage(name,
  file, width)`: a PNG, read and made smaller by the SDK, its pixels sent as a display script is, 256 kB at most);
  `sao.hud(false)` hides the game's own counters (health, weapon, money, clock, the names of vehicles), the radar
  staying, and `sao.radar(false)` the radar; `sao.bigText` shows the game's big text in the middle (a race's 3, 2,
  1, GO), `sao.subtitle` its line at the bottom, `sao.helpText` its help box; `sao.sound("countdown" | "go")` plays
  its race beeps; `sao.player.vehicleHealth` and `vehicleModel` are the car it drives. A script still changes
  nothing of the game's world. Known gaps: the game's fonts write ASCII only; two sounds only; no part of an image,
  no rotation, no line, no clipping; `sao.helpText` wasn't seen on the screen yet; the game's other screens (its
  mission timers and counters, its wanted stars, its money) aren't given yet.
- **BUST's time trials** (`mp/gamemodes/bust`, `SAO_GAMEMODE=mp/gamemodes/bust/main.ts`): `/trial [course]`,
  `/restart`, `/exit`, `/courses`, `/top`. The four courses of BUST's MTA server with the same ids, checkpoints and
  medal times. The player is alone in a world of its own, given the Sultan on the start line, held for the
  countdown, timed checkpoint by checkpoint by the server; every finished run is kept in SQLite
  (`$BUST_DB`, or `mp/gamemodes/bust/data/bust.sqlite`), with the best time, the gap to it at each checkpoint, the
  medal and the rank.
- **A gamemode's code runs on the server's machine with its owner's rights**: it is the owner's own program, as the
  server is. What it sends to the players' games is another matter: see below.
- **Ghosts** (protocol 19): `player.record()` records the drive of the vehicle the server gave a player (as its
  game says it, on the server's clock, twenty frames a second, a quarter of an hour at most);
  `player.stopRecording(since)` gives it as text to keep; `player.showGhost(id, model, recording, startAt)` shows
  that player alone a vehicle that nothing touches, driven as the recording says from that moment of the server's
  clock, nearly gone when the player is on it. BUST's time trial keeps the drive of a player's best and races it
  again. Known gaps: a ghost's wheels don't turn or steer and it has no driver; its place and rotation only (no
  damage, lights, doors); the player's own best only (no other player's, no official one); a recording is hexadecimal
  text, 48 letters a frame (about 60 kB a minute).
- **What a player can do** (protocol 18): `player.setControls({ exitVehicle, enterVehicle })` empties the key
  that gets it out of, or into, a vehicle (both allowed unless said). BUST's time trial keeps the player at the
  wheel; a game that got out all the same (a modified one, a car on fire) is seen on foot by the gamemode for a
  second and starts again. A gamemode that starts again gives everybody their keys and their games' own people
  back. Known gaps: two controls only (no fire, jump, sprint yet); the server itself doesn't refuse the exit, the
  gamemode does. Message type 60: 48 to 59 are left to the vehicles' branch.
- **Menus** (protocol 17): a display script hears the keyboard (`sao.on("key")`, by SDL's names in small letters;
  never while a line is typed in the chat), takes the keyboard and the mouse for a menu (`sao.focus(true)`: the
  pointer shows, clicks, the wheel and typed text are the script's, the pad is empty; the game is never paused)
  and says things to the gamemode (`sao.send(name, data)` → `server.onSignal(name, (player, data) => ...)`).
  What a script says is the player's word: the server passes on twenty a second of 1000 bytes of JSON, and the
  gamemode checks it as it checks a command. BUST's `/trial` with no course, or F2, opens the courses' menu
  (`mp/gamemodes/bust/trial-menu.ts`). The bench has `key <name>` and `click <x> <y>`. Known gaps: the pointer is the
  system's; no images, no field of text ready-made, no pad in a menu; a controller's sticks are emptied with the
  rest while a menu is open.
- **The game's own people and traffic** (protocol 16): `player.setPopulation({ peds, vehicles })`, or
  `server.setPopulation(...)` for everybody and those who join later, says whether a game makes its own people on
  foot, and its own traffic and parked cars. The ones it has go at once; the players and the vehicles the server
  knows stay. BUST empties the town for everybody. Known gaps: the game's own people
  and cars are each game's alone (not shared between players, as before); a client that ignores the message only
  keeps obstacles for itself; emergency services, trains and planes of the game's own are not looked at yet.
- **Display scripts** (protocol 15): a gamemode draws its own screen. `server.addDisplayScript(file)` gives every
  player's game a script (JavaScript, or TypeScript with its types taken out), which the game runs with QuickJS
  (`mp/client/src/script.cpp`); `player.tell(name, data)` tells it things. The script has the language and one
  object, `sao` (`mp/sdk/src/display.d.ts`): `sao.on("frame", ...)` to draw each frame with `sao.rect` and
  `sao.text` (the chat's own rectangles and letters), `sao.on(name, ...)` for what the gamemode tells,
  `sao.time()` (the server's clock), `sao.player` and `sao.screen`. **A sandbox**: no file, no network, no module,
  nothing of the game to change; 64 MB, and 8 ms a call, after which a script is cut and the game goes on. A
  gamemode that starts again has the games forget its scripts, so with `$SAO_GAMEMODE_WATCH=1` a screen is
  redrawn as its file is saved. BUST's time trial is the first: `mp/gamemodes/bust/trial-hud.ts` (the countdown, the
  clock, the gap to the best at each checkpoint, the result).

## Status

Phase 2, first step. What works:

- **Who a player is, and BUST's accounts** (protocol 26). Nothing to type, no password, no sign-up: a game has
  a key of its own (x25519, made at its first connection, a file in its user folder) and proves at each
  connection that it holds it. The proof rides in the sealed CONNECT: the identity's public key, and a tag
  derived from the secret shared by that key and the server's (`identity_proof` in mp/core/src/crypto.rs), bound
  to this connection's keys and cookie, so that one heard on the wire opens nothing anywhere else. The server
  checks it and gives the gamemode `player.identity`, 32 hex characters that are the same at every visit and on
  every server; a claim that doesn't hold is nobody (no answer). A bot has none (`""`). **One identity is one
  player**: the same one coming in again takes the place of the one that was here. A name stays what the player
  typed, shown and nothing more. What an account *is* belongs to the gamemode: BUST opens one at a player's
  first visit (`accounts` in mp/gamemodes/bust/storage.ts: a BUST ID, its games, wins, losses and rating), its
  time trials and ghosts are its identity's whatever name it comes with, and a chase moves both ratings (Elo
  from 1500, 40 a game at most for a player's first 10 games, 24 after): shown on the result and, once placed, on
  the card. Run with the bench: two games, a chase forfeited, +20/-20, the same two back in a second run with
  their accounts (`$SAO_BENCH_IDENTITIES` keeps the bench's identities; without it each run's games are new
  players); one Rust test (the same identity twice is one player, an identity without its key is nobody).
  Known gaps: **a new identity costs nothing**, so it is no ban and no guard against a second account (a rating
  can be fed by one's own second game); the key is one file on one computer: lost, the account is lost, and
  there is no way yet to carry it to a second computer but copying the file; the server isn't proven to the
  player yet, so a false server learns a player's public identity (not its key: it can't be that player
  elsewhere); a run from before the accounts stays under the name it was made with; no ladder shown in game
  yet, and the queue doesn't look at the rating.
- **Locked doors, and a passenger pulled out** (protocol 25). Both are the game's own, found in its source and
  let through rather than written again. **A vehicle's doors can be locked**: the lock is the server's
  (`lock_vehicle` in mp/server/src/lib.rs, for everybody or for everybody but one player), which gives nobody
  it is locked for a seat, at a door or by force, and tells their games (`VehicleLock`), where it is the game's
  own lock (`CARLOCK_LOCKED`: the story's parked cars'): its own task finds the door locked and gives up. It
  stays locked when its keeper walks away, and opens when the keeper leaves the server. **No key locks a
  vehicle, and by default nothing does**: who may lock what, and how, isn't every game's rule but a gamemode's
  (a roleplay's car keys; BUST wants none). The gamemode's call is `server.setVehicleLocked(vehicle, locked, except?)` (MTA's `setVehicleLocked`, with SA-MP's per-player lock as `except`): the vehicle by the server's id, as `player.vehicle`. `$SAO_DRIVER_LOCKS=1` lets a driver's own game ask, for the bench. **G on a vehicle whose passenger seats
  are all taken goes for the seat of the nearest door**: the game's enter task drags out whoever sits in the seat
  it goes for (`CTaskComplexEnterCar`, a passenger as it does a driver), in every game, and the server settles
  the seat as it does the driver's (a second at the door). Run with the bench: `lock-*` (the thief refused at the
  locked door, then at the wheel once it is unlocked) and `pull-*`, three games and a fourth watching (the
  passenger down within 0.3 s in all four, the puller sat in its seat a second later); two Rust tests.
- **What two players notice first, put right** (no protocol change, 24). The pause menu doesn't pause a game on
  a server; a driver is shown as far as its car (270 m, was 170); a player put back in the world isn't put
  into a vehicle that is on the place (the car it blew up in killed it a second time: `carshot-*` now counts one
  death, and `a_player_is_put_back_beside_a_vehicle_that_is_on_the_place`); a player moved by the server keeps
  the weapon it held in its hand (`tp-player`); the scores' board always has the player's own line.
- **The launcher and the directory** (mp/directory, mp/launcher, mp/server/src/announce.rs): a Mac app lists the
  games of a directory with their pictures and players, installs the game from a signed release, keeps it and
  itself up to date, and Play starts the real game in the fullest party. Run whole by `mp/bench/launcher.py test`:
  the game installed (24 MB), two games listed, the real game joined freeroam and the catalogue counted 1 player,
  an update taken, a spoiled archive and a changed manifest refused, the launcher's bundle replaced. No protocol
  change. See [The launcher and the directory](#the-launcher-and-the-directory).
- **Gamemodes** (mp/server/src/gamemode.rs, mp/sdk, mp/gamemodes): the server runs a TypeScript gamemode beside
  itself and the test commands are now one, `freeroam`. Run with two games: the poses' bench passes with the
  gamemode giving the jetpack and taking it off; the tick stayed at 0.1 ms.
- **A gamemode's own screen** (protocol 15): BUST's time trial draws its countdown, clock, gaps and result
  through a display script the server sends (QuickJS in the game). Seen in the driver's screenshots of the
  `trial-*` run.
- **BUST's time trials** (protocol 14): the first gamemode that is a game. Run with two games (`trial-*`): the
  car given and held, the start, three checkpoints, the time kept, a restart and the way out, twice over at
  7.515 s and 7.549 s; the player beside the start line never saw the car or its driver.
- **The connection** (mp/core): the handshake, encryption, refusal of replays, the reliable lane, the round trip
  and the server's clock.
- **The server**: players join and leave, each sample a client sends is checked (docs/security.md), and each client
  is sent the players nearest to it within a byte budget.
- **The game**: it connects, sends the local player's state every frame and receives the others'. Players within
  150 units are shown as **players of the game**: each is a `CPlayerPed` in a player slot of its own, with its own
  pad. Its state carries its commands (the heading steered to, how far the stick is pushed, sprinting, ducking,
  jumping), which are put on that pad, so the game moves and animates it as it does the local player; what gap is
  left to where its own game has it is closed a share each frame. All look like the local CJ.
- **The rest of what a player does** (protocol 13). A **pose** is the server's: one of sixteen actions (the
  jetpack, hands up, a phone, a seat, a smoke, a drink, four dances, a carry…) or any animation of the game by its
  names, told to everybody and to who joins later, ended by the server or by its player. A **jetpack** flies in
  the other games with its own game's thrust. The **parachute** is the game's own script for it
  (`player_parachute` in script.img), run in its player's game with the story's settings, so the fall, the
  opening, the steering and the landing are the story's; the other games play the same animations and give the
  player a canopy from the opening on. A player **stood on a vehicle** says which and where on it, and is carried
  by that vehicle in the other games. A **kill by stealth** (a knife, from behind, locked on) is asked of the
  server, which checks the knife and the reach, has both games play it and takes the victim's life when the blow
  lands. **Far players** (beyond the 150 units a player is shown within) are told every two seconds, 120 at a
  time, and are white marks on the radar and the map.
- **Vehicles are things of the world**, each with an id of the server's and one game that simulates it (its
  owner): the driver's, or the last driver's while that player stays near, then the nearest player's. A vehicle of
  the game becomes the world's when a player gets into it. Its owner sends where it is; the other games make it,
  draw it there, and keep it when nobody is in it. A change of owner is the server's decision, told to both games.
- **Seats are the server's to give**, to the first that asks: a player's state says which vehicle and seat it's in
  or getting into, and a seat that's taken is refused (the player is put out). A driver's seat can be taken by
  force: a player that has been at the driver's door for a second (`jack_time`) gets the seat when its game says
  it sits there, and the driver is put out; sitting there without having been at the door is still refused. The
  thief's game plays the game's own task (the door, the driver pulled out), and so does the driver's. **G gets the
  local player in as a passenger** of the nearest vehicle with a free seat, within 12 m. The driver's commands (steering,
  accelerator, brake, handbrake) go on the remote player's pad, so the game drives the vehicle as it drives the
  local player's. Getting in and out are the game's own tasks on the remote player, so they're animated: the walk
  to the door, the door, the seat.

- **Two players' cars that touch.** Each game simulates its own car against the other's as it shows it, so a
  crash is two crashes, one in each game, and three things make them the same one. The game steps the things that
  move in the order it made them, and of two cars that crash the one stepped first turns more: each game made
  its own car first, so the same crash went two ways; the world's vehicles are now stepped in the order of the
  server's ids in every game. From a blow with a car this game simulates, the other's car is left to this game's
  physics, which has just crashed it as its own game is doing, until that game's samples show the blow: before,
  it was pulled on to where it would have been without the crash, through this game's car. And a car shown
  more than 1.5 m from where its own game has it goes through this game's car on its way back instead of
  shoving it, a shove its player never gave. A car that spins isn't taken to follow its nose any more.

- **One crash for both cars** (protocol 22). The same head-on crash still went one of two ways in each game
  (the car thrown 7 m/s more to one side or not), and each game kept its own answer for its own car. Now one
  game decides: the one that simulates the vehicle with the lower id. From a blow of 1.5 m/s or more between its
  car and another player's (shown within a metre of its place: further off, what happens here isn't what happens
  there, and each keeps its own), it says what its own step did to the other's car, the change of its speed and
  of its turn, at once; and 0.2 s later, the crash over, how it left it: where it is, turned how, moving and
  turning how. The server checks that both can be so (the hitting vehicle is the sender's, the other is somebody
  else's, the two within 25 m, no more than a crash at the speeds they had can give, left within 12 m of where
  it was) and passes them on. The other's game takes the first in place of the blow it worked out itself, and
  puts its car where the second has it, moved on by the time the news took. The deciding game leaves the other's
  car to its own physics until that car's samples are of after it was put there. A sustained push stays each
  game's own. `$GTASA_MP_OWN_CRASHES=1` has a game decide none, to compare: at 100 ms, 20 ms, 2%, ten head-on
  crashes each way, the two games were at worst 1.0 to 1.4 m apart in nine and 3.1 m in one with it, and over
  3.2 m (to 4.7 m) in five of ten without; they agreed again within 0.25 m after 1.0 s (median) for 1.7 s. A
  PIT at 150 km/h, six each way: 0.3 to 0.7 m apart with it, 1.0 to 1.9 m without. Where the deciding game has
  the car more than 5 m from where it is, only how it moves and turns is taken.

- **Bikes, aircraft, boats, and what moves on a vehicle** (protocol 14). A driver's state carries the rest of
  what the game reads off its pad: the lean (a bike's rider forward and back, so a wheelie and a stoppie; an
  aircraft's nose), the second stick (hydraulics, a turret, a tow truck's arm, a jet's nozzles), the two keys
  that turn an aircraft about its mast or its fin and the key under the second stick; they go on the remote
  player's pad with the steering and the pedals. A rider thrown off its bike is put where its own game has it,
  down, at once, instead of being shown stepping off. A vehicle's samples carry its moving parts as its own game
  has them: how fast its rotor or its propeller turns, its landing gear, its moving part (an arm, a bed, a
  jet's nozzles), its turret's turn and lift, hydraulics fitted, nitro burning, and the vehicle it tows; the
  games that show it put each there with the game's own code (the gear's doors and wheels, the garage's
  hydraulics, the nitro's flame, the tow link). **A towed vehicle** (a lorry's trailer, a car on a tow truck's
  arm) becomes the world's when it's hooked up if it wasn't, and is simulated by the game of the vehicle that
  tows it: the server believes a tow only of another vehicle within 20 m with nobody at its wheel, and hands
  the towed one over. 12 more bytes a vehicle, 4 a driver.

- **A vehicle's damage** goes with where it is, from the game that simulates it: its health (what it has left
  before it burns and blows up, 1000 when new) and, apart from it, the state of its parts as the game's damage
  manager has them (bonnet, boot and doors, wings, windscreen and bumpers, tyres, lights, the engine's smoke). The
  other games put each part in that state with the game's own code, so a door comes off, a tyre bursts, the car
  burns, and it blows up when it did there; a mended car is mended. 14 bytes a vehicle.
- **Weapons, aiming, health, death and coming back.** A player's state carries the weapon it holds, where it
  aims and whether it fires; the other games give its ped that gun and run the game's own gun task on it, told
  where to point, so it aims, strafes and fires as the local player does. The server holds every player's health
  and weapons. A bullet does nothing to another player in the game that fired it: the game tells the server it
  hit, the server checks the claim (docs/security.md), takes the weapon's damage off and tells the victim; at 0
  it tells everybody, each game plays the death, and 5 s later the server puts the player back whole at its next
  spawn point with its weapons. A player can only lower its own health (a fall, a crash). No police, no hospital
  fee, and one player's death doesn't move the clock.
- **Armour, reloading, fists and blades, the scope, explosives.** Armour is the server's too and takes the hits
  first. A reload is the weapon's own state, put on the remote player's weapon so the game plays it. A fight is
  the game's own fight task on the remote player, given each command its game gave (a punch, a block), once. A
  rifle's scope and the other first-person sights aim where the camera looks. What is thrown or launched (a
  grenade, a molotov, a satchel charge, tear gas, a rocket) is told once, with where it starts and how it moves,
  and made the same in the games nearby; a detonator sets off its owner's charges only. A blow or a blast on
  another player is claimed to the server like a bullet. The server counts ammunition and how fast each weapon
  can hit, and a blast only counts after something was thrown. A grenade bounces, and no two games bounce it
  quite alike: it goes off where its thrower's game says, in every game (a rocket lands within 15 cm by itself).
- **Shooting from the wheel.** The side a driver looks to and whether it fires go with its state, and the game's
  own drive-by plays them on the remote driver; its bullets are claimed like any other.
- **Shooting from a passenger's seat.** Holding its aim, a passenger leans out of its window with a pistol or a
  submachine gun and aims where it likes, over the roof for the other side: the game's own task for it
  (`CTaskSimpleGangDriveBy`, which the game keeps for its two-player mode), on a car, a motorbike or a quad. The
  other games play the same task on the remote passenger, aimed at the place its game says. The server lets only
  those guns hit from a seat. A player leaning out can be shot, which the game spares its own player.
- **Where a hit lands and whose it is.** A hit says the piece of the body the game found, and the head takes
  twice as much (`Config::head_damage`). A blast takes what the game's takes: 250 at its foot and less further,
  by the game's own measure (all of it up to half its radius, nothing at its edge), from the place the thrower's
  game says it went off, which is told for every explosive. A bullet or a blast on a vehicle another game
  simulates is claimed to the server, which passes it to that game: it damages the vehicle with the game's own
  code (the body, the petrol cap, a tyre), and the others see it with the vehicle's next samples. When a player
  dies in its own game, the server credits whoever's fire or gas was hurting it (told by the victim's game,
  believed if that player holds such a weapon nearby), or whoever last hit the vehicle it sat in (10 s).
- **The chat's pipe.** A line a player says goes to the server, which cleans it (no control characters, 120
  characters, emoji kept), drops what comes too fast (5 lines in 5 s) and passes it on to everybody with who said
  it; a test script says a line with `say <text>`.
- **A game with no story.** Given a server, the game doesn't run the story's script (no missions, markers,
  pickups, money or opening): it makes the player itself, at Grove Street until the server puts it somewhere, and
  the dead come back where the server says.
- **What a player looks like.** `/skin <n>` in the chat (or `$GTASA_MP_SKIN`) asks the server for one of the
  game's ped models; the server checks it is one and tells everybody, those who join later too. Seen in three
  windowed games: each in its model, kept through a death.
- **The scores.** While `Tab` is held the game asks the server each second for the scores: how many players are
  on and the first 50 by kills, the asker's own line among them, with deaths and ping. The server counts kills and
  deaths. Seen in a windowed game; the counting is the server's test.
- **The world's clock and weather** are the server's (`$SAO_TIME`, `$SAO_WEATHER`, each weather in turn for
  `$SAO_WEATHER_SECONDS`; the bench's `--time` and `--weather`): told to a game when it joins, when the weather
  changes and every half minute. Seen in two windowed games: the same minute and the same rain.
- **What a vehicle is, beyond its place and damage**: its four colours, its engine running, its lights, its horn,
  its siren and how far each door stands open go with its samples, and the games that show it make it so. The
  game read the local pad for the horn and siren of any player's vehicle: a remote player's now has its own
  game's. Run with the bench: a police car repainted, its siren on, its bonnet and a door open, at night, the
  same in the other game's log and screenshot; a horn held two seconds, heard as long by the other game's log.
- **The interface over the game** (`mp/client/src/ui.cpp`, `text.cpp`): the chat (top left; `T` opens it, Enter
  sends, Escape closes, Cmd/Ctrl+V pastes; it goes away 10 s after its last line), the kill feed (top right, under
  the game's own display), a line when a player joins or leaves, and the players' names over their heads (to
  40 m, not through walls). Dark panels, white text, colour only for names. The text is drawn from Inter and the
  emoji from Noto Color Emoji (flags, skin tones and joined emoji included), read at run time from
  `mp/client/assets` (or `$GTASA_MP_ASSETS`); in English, or in French when `$GTASA_MP_LANG` or the system's
  language starts with `fr`. The game's own display and radar are left as they are. Seen in three windowed games
  (2026-12-07), the keys given by a test script (`chatkey open|enter|escape|backspace|scores|noscores`, `type <text>`): a real
  keyboard goes through the window's events (`window_sdl2.cpp`), which no run has pressed yet.

Measured on one Mac over the loopback, bots and server together (2026-12-06): 1000 bots, 9.8 ms mean tick of the
33 ms a tick has, 18 kB/s sent to each. Not measured: a real network, several machines, 1000 bots with delay and loss.

Measured with two games on one Mac over the loopback (2026-12-07), one walking, running, sprinting, ducking and
running back by script, the other watching: the distance on the ground between where the watcher shows the walker
and where the walker's game had it 100 ms before was 4 to 5 cm on average and 14 to 32 cm at worst while it moved.
Seen in the watcher's screenshots: the run, the duck and the run back are the game's own animations. Two players
standing in the same spot push each other 0.8 m apart, which that measure counts as a gap.

Measured the same way with the bench (2026-12-07), headless:

| Script | What happens | Gap of the vehicle, on the ground |
|---|---|---|
| `driving-*` | an Infernus to 180 km/h on the Los Santos runway, a swerve, braking, reversing, a handbrake turn | 1 cm mean, 4 cm for 95% of the reports, 1.1 m worst (the moment it's made) |
| `swap-*` | a player gets out and walks away, the other gets in and drives off | 0 cm standing, 0 to 4 cm driven by its new owner |
| `passenger-*` | a driver and a passenger, 140 m down the runway | 5 cm mean seen from the passenger's game |
| `fight-*` | 12 m apart: one aims, sidesteps and kills the other with an M4 (4 bullets), who comes back and kills it with a Desert Eagle (2) | 4 cm; each death and return told to both games, also at 120 ms, 30 ms, 5% |
| `melee-*` | an arm's length apart: four punches (5 each), then a katana (35 each) until the other is dead | every blow claimed and counted, also at 120 ms, 30 ms, 3% |
| `blast-*` | two grenades from 18 m, then a rocket and a sniper's shot through the scope from 12 m | each thing thrown seen by the other game, each grenade going off at the same place in both; dead by the first grenade, by the rocket, by the shot |
| `satchel-*` | two satchel charges at the other's feet, set off from 25 m | the charges and the detonator seen by the other game |
| `driveby-*` | a driver fires a submachine gun out of its left window at a player 6 m away | the other game sees it fire; 20 a bullet, dead in 5 |
| `head-*` | a pistol from 12 m: twice at the body, then at the head | 25, 25, then 50 |
| `carshot-*` | an M4 on a car another player sits in, from 8 m, until it blows up | 30 to 45 bullets passed to the game that simulates the car, 30 each; the car burns and blows up in both games; the death in it is the shooter's (weapon 51) |
| `carblast-*` | grenades from 18 m on a car another player sits in | two blasts passed to the game that simulates the car, which is wrecked; the death in it is the thrower's (weapon 51) |
| `fire-*` | a flamethrower on a player 5 m away | it burns in its own game; its death is the other's (weapon 37) |
| `leanshot-*` (with `lean-driver`) | a passenger leans out of its window; a third player fires an M4 at its head from 6 m | 60 a bullet, dead in 2 |
| `move-*`, `swim-*`, `hit-*`, `ram-*`, `ride-*`, `jack-*` (each script's first lines say its `--spawn`) | a jump, a fall and a climb; a swim with a dive; hits and a knock-down by a car; the passenger's key; a driver pulled out | the jump, the fall and the climb 1 to 6 cm off the path, 100 ms behind; the swim 2 cm (median), 4 cm for 95% |
| `lean-*` | a passenger leans out of its window and fires a submachine gun at a third player 6 m away, then over the roof | the driver's game and the target's see it; dead in 5 bullets, also at 120 ms, 30 ms, 3% |
| `pose-*` (with `$SAO_COMMANDS=1`) | a dance, an animation by name, a seat ended by its player's key, a jetpack flown and taken off | each seen by the other game; the jetpack 5 cm off its path, 100 ms behind |
| `surf-*` | a player stood on the bed of a pickup another drives | carried 60 m; 1 cm from its place at rest, the usual delay (a metre at that speed) while the pickup accelerates |
| `knife-*` | a knife, the lock-on from behind, the blow | asked, checked, played in both games; the death is the killer's (weapon 4) |
| `trial-*` (with `SAO_GAMEMODE=$PWD/mp/gamemodes/bust/main.ts BUST_DEV=1 BUST_DB=:memory:`) | a time trial down the runway: given the car, held, let go, three checkpoints, the time; a restart; the way out | let go 4 to 10 ms after the server's moment; 7.515 s then 7.549 s; the car gone at the restart and at the end; the watcher saw no vehicle |
| `parachute-*` (with `$SAO_COMMANDS=1`) | 200 m up with a parachute: the fall at 30 m/s, the opening, a turn, a brake, the landing | the same animations in the other game, in the same order; 5 cm off its path, 90 ms behind |

Two cars of two games that touch (2026-12-07, headless, each run five times or more, with one game deciding
the crashes, protocol 22; the bench's `== contacts`). "Apart" is how far the two games disagree on where one car
is from the other, at its worst during the contact and the 1.5 s after; "ghost" is how far a game shows the
other's car from where its own game has it, the worst of all the runs. The machine ran other work during part
of these, and a run in five or so is well off the others:

| Script (each script's first lines say its `--spawn`) | What happens | No delay: apart, ghost | 100 ms, 20 ms, 2% | 200 ms, 50 ms, 5% |
|---|---|---|---|---|
| `crash-*` | two Infernus head-on, 95 km/h each | 0.4 to 1.9 m, 1.4 m | 0.9 to 1.5 m in fourteen runs of twenty, 2.1 to 3.8 m in six; 3.2 m (without deciding: over 3.2 m in five of ten) | 1.8 to 6.5 m, 3.8 m (without: 5.5 to 7.1 m in five of six) |
| `side-*` | a Sultan at 90 km/h into the side of one standing across its way | 0.2 to 0.8 m, 1.2 m | 0.1 to 1.1 m (2.1 m once), 2.2 m | 2.1 to 4.4 m, 4.2 m |
| `pit-*` | a chase's PIT at 150 km/h: caught up from a lane to the left, a turn into the rear wing | 0.2 to 1.8 m, 1.6 m | 0.3 to 1.7 m, 1.1 m (without: 1.0 to 1.9 m); 4 to 10 m in three runs of one series where nothing was decided | 2.1 to 4.2 m (10.6 m once), 4 m |
| `push-*` | a Sultan pushes another from behind for 8 s, 25 km/h | 0.0 to 0.2 m, 0.2 m | 0.4 to 1.3 m, 1.2 m | 0.8 to 1.0 m (2.7 m once), 2.7 m |
| `pin-*` | a Sultan drives another 9 m into a wall and holds it there | 0.3 to 0.7 m, 0.5 m | 0.6 to 1.6 m, 2.1 m | 1.5 to 3.0 m (26.6 m in one run of ten, no crash decided in it: not understood) |

The other kinds of vehicle, and what moves on them (2026-12-07, headless, one run each; how far the watcher's
game shows it from where its own game has it at the same moment, median and 95% of the frames):

| Script (each script's first lines say its `--spawn`) | What happens | No delay | 100 ms, 20 ms, 2% |
|---|---|---|---|
| `bike-*` | a PCJ-600 to 110 km/h, a weave, a wheelie held to 77 degrees, a stoppie that throws its rider, then into a wall | the bike 7 cm, 17 cm; its nose 0.1 degrees, 5.7; the rider thrown off 11 cm from where it lies (was 5 m, stepping off calmly) | 19 cm, 85 cm; 0.5 degrees, 16; 25 cm |
| `heli-*` | a Maverick lifts off, noses down, turns about its mast, banks and lands | 3 cm, 12 cm; nose and bank 0.1 degrees, 1.5; the rotor's speed the same | 10 cm, 38 cm; 0.4 degrees, 3.3 |
| `plane-*` | a Rustler takes off, pulls its gear up, banks, uses its rudder, lets its gear down | 18 cm, 38 cm at 200 km/h; 0.2 degrees, 2.1; the propeller the same (it lagged a third of its speed before), the gear 2% off on its way | 25 cm, 41 cm; 0.4 degrees, 3.9; the gear 4% |
| `boat-*` | a Speeder sets off, weaves and turns a circle and a half over its wake | 4 cm, 24 cm; its roll 0.1 degrees, 2.1 | 12 cm, 48 cm; 0.6 degrees, 9 |
| `turret-*` | a Rhino turns its turret 230 degrees, lifts its gun, drives off turning it back | the turret 2.7 degrees behind (mean) while it turns, 4.4 for 95%; the gun's lift 0.1 | 6.5 degrees, 10; 0.2 |
| `trailer-*` | a Linerunner hooked to a trailer to 100 km/h, a weave, the trailer let go; then a tow truck's arm, a car hooked on it, towed and let go | lorry, trailer, tow truck and car 5 cm, 16 cm; each hooking and letting go seen within 0.1 s; the arm 1% off | 4 cm, 73 cm; within 0.25 s; 2% |
| `tuning-*` | a Blade fitted with hydraulics and nitro: lifted, rocked side to side and front to back, then a nitro boost | 8 cm; the rocking (22 degrees) 0.0 degrees off, 1.6 for 95%; the nitro's burn seen from its first frame to its last | 13 cm; 7 degrees for 95% |

Before (the same runs at 100 ms, 20 ms, 2%), the other's car was shown 2 to 4 m from its place in a crash, a
side hit or against the wall, going on into this game's car for the 150 ms the news of the crash took, and it
turned up to three times as much as in its own game (a quarter turn for 36 degrees). What the pit's and the
push's numbers have left at 200 ms is the usual gap of a car shown over that network, braking or turning, not
the contact's.

With a bad network (2026-12-07), a car another game drives to 180 km/h (`driving-*`), as the watcher's game
showed it against where the driver's game had it at that moment:

| Ping, jitter, loss | From where it really was: median | 95% of the frames | Pointing off by, 95% |
|---|---|---|---|
| none (loopback) | 12 cm | 0.5 m | 3 degrees |
| 100 ms, 20 ms, 2% | 9 cm | 0.5 m | 6 degrees |
| 200 ms, 50 ms, 5% | 15 cm | 1.5 m | 14 degrees |
| 300 ms, 100 ms, 15% | 57 cm | 3.4 m | 22 degrees |

Two things make that. A sample is dated when its game sent it, not when it reached the server: the datagram
carries its sender's clock, the server knows the difference between the two clocks, and it takes the date no
older than 500 ms and never after now, so the way up being longer for one datagram than the next doesn't bend
the path. And a vehicle is shown where it should be by now: past its newest sample, turning at its turn speed
and gaining or losing speed as between its last two samples, for at most 500 ms. Before those two, the same
runs showed the car where it had been 110 to 300 ms earlier: 1.6 m from where it was (median) on the loopback
and 4.7 m at the worst network, 5 to 15 m for 95% of the frames. What's left at the worst network is the
manoeuvres (a swerve, a handbrake turn) that nothing announced 400 ms before.

A player on foot is still shown in the past (100 ms on the loopback, up to 270 ms at the worst network) and
within 2 cm of its path (median); showing it ahead would overshoot each time it stops. The swap and the passenger
runs go through at 300 ms, 100 ms, 15%. That network found one fault, mended: a game that asked twice for the
same vehicle, the answer being late, got two.

Seen in the screenshots of the windowed runs: the car going by with its driver; the driver's door opening and the
driver getting out; the car staying where it was left; the other player running to it; driver and passenger sat
in it, the passenger's camera following the car another game drives. The orientation's gap isn't measured yet,
only the place's. Only cars were run this way: the bike and the helicopter of the step before weren't run again.

Known gaps, next:

- **Gamemodes, what's left.** A display script draws rectangles and text: no image, no other font, no web page
  (MTA's and FiveM's HTML interfaces would take a browser in the game). It gets no key and no mouse, and can
  tell the gamemode nothing, so there are no menus yet. It reads the player's place and the clock, nothing else of
  the game; it can't hide the game's own HUD. A script is sent a datagram a tick, 1 kB each: 256 kB takes 8 s.
  A gamemode can't make objects or vehicles nobody drives. It learns where players are ten times a second, not each tick (the
  places it waits for them at are the server's to watch, each sample). It isn't told of vehicles at all. When it is
  started again, what it had in memory is lost (the players are told to it again; what it kept in a file is still
  there).
- **Time trials, what's left.** The player can get out of the car (the run then can't
  go on: a checkpoint counts only from a vehicle). A game that didn't hold its car at the start would be seen where
  it was held until the start, then anywhere the server's speed checks allow, which is further than a car gets
  from a standstill. The server's clock is 32 bits of milliseconds: a server up for 49 days wraps it. The same
  drive, run twice, differs by 5 to 35 ms.
- **Movement, what's left.** Run, sprint, duck, jump, fall, a low climb, swimming (crawl, dive, under water) and
  driving a car were run. A tall wall (the hang and the pull-up) wasn't. A player getting into a vehicle is seen
  to stop for about 0.2 s between the walk to the door and the door. A remote player thrown down stays down a
  fixed 500 ms before getting up, whatever its own game does; a flinch is shown once the server has counted the
  hit (a round trip), not at the shot; a reaction said just before a player comes into view may be played again.
- **Vehicles, what's left.** A door is open in four steps, not as it swings; a vehicle's extras (a taxi's light,
  a paint job, the radio) and its garage parts other than hydraulics (wheels, spoilers, nitro bottles before
  they burn) aren't sent. A vehicle another game simulates isn't damaged by this player's car running
  into it (only the other game's side of the crash counts), nor by its fire, and a blast doesn't push it; a
  vehicle no game simulates (its owner gone) takes nothing. A shot at a tyre wasn't seen to burst one in a run
  (the bench's aim never found the wheel): the path is written, not proven. An
  aeroplane's parts are sent and not shown; the parts that fly off a car fall where each game throws them.
  Trains aren't the world's. Loading a
  vehicle's model the first time stops the game for a moment.
- **Bikes, aircraft, boats and moving parts, what's left.** A bike's lean in a bend is each game's own (the
  game leans the model, not the bike's body, from its speed and steering): close, not measured. A moving part
  is shown where it was a display delay ago: a turret that turns is 3 degrees behind, 6 at 100 ms. What a
  vehicle's weapons do isn't sent: a Rhino's cannon, a Hunter's or a Hydra's rockets and guns, a fire engine's
  water are fired in their own game only. A jet's nozzles, a tipper's bed and a forklift's forks go by the same
  path as the tow truck's arm and weren't run; nor were a bicycle, a quad, a monster truck, a seaplane on
  water, a helicopter's winch or magnet. A player on foot is shown up to 150 m; in a vehicle, as far as the vehicle is (250 m: run by
  `far-*`, the car and its driver shown to 270 m, 2 cm from where they were). A trailer let go and left 80 m behind is
  deleted by its game, and so from the world. Hooking a trailer by backing up to it is the game's own and wasn't
  run (the bench hooks it by a command). The bike's wheelie in the bench ends on its back: a held lean flips a
  PCJ, which may be the script's doing.
- **Seats, what's left.** The lock isn't in the gamemodes' API yet (`lock_vehicle` is there for it to call),
  so no gamemode locks anything; nor can a gamemode forbid pulling players out. Pulling somebody out takes 6 to 12 s from the key to the seat in the bench (the walk
  round the car, the game's task starting twice), the same for a driver: not looked into. A bus's passengers
  and a bike's weren't run. The second it takes is one number for every vehicle, a bike included. The passenger's key isn't in a
  settings screen.
- **The game's own traffic and parked cars are each game's own** until a player gets into one: two players don't
  see the same cars around them. That is the NPCs' step.
- **A vehicle stays the world's** until the game that simulates it deletes it, or its player registers a ninth:
  nothing else removes one yet, and a server restart loses them all.
- **Two players' cars that touch, what's left.** A head-on crash at 190 km/h between them doesn't always go the
  same way in both games (one run in three at 100 ms: the cars shown 2 to 4 m apart for a second, then the
  same again): the bench's games draw 30 frames a second, a frame is 1.8 m at that speed, and what the game's
  crash does depends on how deep the cars are in each other when it finds them. One game now decides a
  crash for both cars, checked by the server (protocol 22), and the two games end on the same crash; but for as
  long as the news takes (0.2 s and a round trip), the other game has moved its car on its own answer, and the
  car is then put where the deciding game has it in one step: a jump of 0.2 to 1.6 m seen at 100 ms, not
  smoothed, in the middle of the crash. At 200 ms, 50 ms, 5% a crash is still 2 to 6 m apart for a moment (5 to
  7 m without). Only where a crash leaves a car and how it moves is decided so: what it breaks (panels,
  health) is still each owner's own game's, and so is a blow under 1.5 m/s, a push, and a crash with a car
  shown more than a metre from its place (a PIT at 150 km/h over a bad network, mostly). The player of the car
  that is put right loses what it did at the wheel for those 0.2 s. Three cars in one crash are decided two by
  two. Of two cars that crash the one with
  the lower id turns more: the game's own unevenness, now the same in every game, not yet taken out. A car
  another game drives that hits a wall or a post goes on for the 150 to 250 ms the news takes (2 m at
  150 km/h), and one that hits a car of this game's own traffic, which its game doesn't have, is pulled through
  it. Only cars were run against each other: no bike, no lorry, nothing with a trailer, and no third car in the
  crash.
- **In the engine, a remote driver's vehicle is "the player's vehicle"** (`STATUS_PLAYER`), and that code hasn't
  been gone through either: the two-wheels counter, the stats, the radio and the drive-by read the local player.
- **A jump of the player's place** (a script's `warp`, the game's own after the intro) is refused by the server as
  too fast until it has caught up at top speed, and a vehicle can't be registered until then: the bench's scripts
  wait 14 s after their warp. Places the server itself decides come with spawning.
- **Weapons, what's left.** Nobody leans out of a boat, a helicopter, a plane, a train, a bus or the back of a
  van (the game's own rule, `CVehicle::CanPedLeanOut`), a driver doesn't lean out (it fires to its sides), and
  the guns fired from a seat are a list in the server's code and the game's, not yet the gamemode's. Fire, gas
  and paint (the flamethrower, a molotov's fire, tear gas, the spray can) are shown, and what they do to a
  player is that player's own game saying its health dropped, as for a fall: the kill is credited, but a cheat
  doesn't burn. Only the flamethrower's credit was run; a molotov's, the gas's and the spray's go the same way
  and weren't. Two charges set off together count as one blast, the nearest. A player sat in a vehicle takes
  nothing from a blast until the vehicle blows up, as in the game, and is shot only in the head. A heat-seeking rocket
  flies straight in the other games. A pistol-whip counts as that gun's bullet. Ammunition is counted from hits
  and throws, not from shots that missed. The server has no map, so a hit through a wall counts, and the piece
  of the body hit is the claim's. What a weapon takes is a table in the server's code (mp/server/src/lib.rs,
  `weapon`): a gamemode will set it, and the limbs can then differ as the head does.
- **The world without the story** is bare: no pickups, no parked cars of the script's, no interiors' rules. The
  weather changes by the server's list, not by the game's own regions. `$GTASA_MP_STORY` runs the story's script
  as before. A new game or a loaded save while connected isn't handled.
- **What a player looks like** is one of the game's peds (276 models) or the story's player in its first clothes:
  no clothes, haircut or tattoos of the story's player yet. A model is loaded when first seen, which stops the
  game for a moment. A model walks as it does in the game while its hands are empty or hold a small weapon, and
  as the story's player with a rifle, a bat, a rocket launcher or a chainsaw (only the story's player has those
  stances); the server can't yet choose a player's walk apart from its model. The server doesn't keep a player's looks from
  one visit to the next.
- **Poses, the jetpack, the parachute, standing on a vehicle**: who may fly a jetpack or play what is the test
  commands' only; a gamemode will say. Cuffed has no animation yet, and a smoke or a drink has nothing in the
  hand. The server takes a player's word for the vehicle it stands on (it only checks that it's one it knows) and
  for its parachute: it doesn't know one was used, so the player has it again the next time it is put in the
  world, and the fall's speed isn't held to anything. The parachute needs the game's script.img (as the story
  does); its settings are copied from the story's first lines in the module (`OwnParachute`). The other games
  show a canopy from the opening on, not the pack's own animation before, and only within the 150 units a
  player is shown at: further, it is a mark on the radar. A kill by stealth is checked for the knife and the
  reach, not for being behind the victim. The far players' marks are all white, with no name on the map.
- **The game's pause menu** no longer pauses a game that is on a server (Escape): the menu is drawn in place of
  the world, the player's controls are off, and its game goes on under it. Run by `menu-*`: the game's clock ran
  through the six seconds of menu, and the player was shot twice and died in it. Left: it is still the story's
  menu (its map, its saves, its "new game"), to be replaced by a menu of ours with the settings only; a player
  that died in it is put back in the world when it closes it; the game's sounds play under it. A game goes on
  when its window loses the focus, but not when it's minimised.
- **The bots** walk a circle at one height, through walls and slopes: fine for load, not for judging movement.
- The client is only updated while a game is being played, so a long load would time it out; a new game or a
  loaded save while connected isn't handled; no grid yet (the server looks at every pair of players each tick);
  the server's key isn't pinned, so a client can't yet tell the server it reached is the one it meant.

## Other people's work in mp/

| What | Where | Licence |
|---|---|---|
| Inter (Regular, SemiBold), the interface's letters | `mp/client/assets/Inter-*.ttf` | SIL Open Font License 1.1 (`Inter-LICENSE.txt`) |
| Noto Color Emoji, the interface's emoji | `mp/client/assets/NotoColorEmoji.ttf` | SIL Open Font License 1.1 (`NotoColorEmoji-LICENSE.txt`) |
| stb_truetype.h 1.28, which reads the letters' outlines | `mp/client/thirdparty/stb_truetype.h` | MIT or public domain (in the file) |
| QuickJS-ng 0.18.0 (the release's `quickjs-amalgam.zip`), which runs the gamemodes' display scripts | `mp/client/thirdparty/quickjs/` | MIT (in the files) |
