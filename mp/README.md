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
| `mp/schema/` | the scripting API, described once for every scripting language | to be chosen |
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
| `src/Game/Core/Pad.cpp` | `CPad::UpdatePads`, after the pads' update | `MpGamePadHook()`: a test script's hold on the local pad |
| `port/linux/platform/window_sdl2.cpp`, `platform.h` | beside `PortTakeScreenshotRequest` | `PortRequestScreenshot()`: a test script's `shot` |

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

## Building

The game with the client module, on macOS (docs/macos-port.md has the rest). It needs Rust (`cargo`), which builds
the core:

```sh
cmake -G Ninja -S port/linux -B build/macos-mp -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGTASA_MP=ON
cmake --build build/macos-mp
```

The server, the bots and the tests, from `mp/`:

```sh
cargo run --release -p sao-server -- 0.0.0.0:7777
cargo run --release -p sao-bot -- 127.0.0.1:7777 100 30 300   # 100 bots for 30 s in a disc of 300 units
cargo test --workspace
```

The game joins a server with `GTASA_MP_SERVER=host:port` (and `GTASA_MP_NAME`) in its environment.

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

A script (`$GTASA_MP_SCRIPT`, one `<seconds> <command>` a line) starts when the game is being played, the intro
skipped, and holds the local pad's buttons and sticks as a player would (`pad LeftStickY -128`), or does what a
test needs done at once: `warp`, `car <model>`, `shot <name>`, `mark <text>`, `report`, `quit`
(mp/client/src/game_bridge.h). The scripts so far: `onfoot-walker.txt` with `watcher.txt`, `driving-driver.txt`
with `driving-watcher.txt`.

## Status

Phase 2, first step. What works:

- **The connection** (mp/core): the handshake, encryption, refusal of replays, the reliable lane, the round trip
  and the server's clock.
- **The server**: players join and leave, each sample a client sends is checked (docs/security.md), and each client
  is sent the players nearest to it within a byte budget.
- **The game**: it connects, sends the local player's state every frame and receives the others'. Players within
  150 units are shown as **players of the game**: each is a `CPlayerPed` in a player slot of its own, with its own
  pad. Its state carries its commands (the heading steered to, how far the stick is pushed, sprinting, ducking,
  jumping), which are put on that pad, so the game moves and animates it as it does the local player; what gap is
  left to where its own game has it is closed a share each frame. All look like the local CJ.
- **The vehicle a player drives** travels in its driver's state: where it is, how it's turned, how it moves and
  turns, its model, and the driving commands (steering, accelerator, brake, handbrake). The other games make that
  vehicle, sit the remote player in it as its driver and put the commands on its pad, so the game drives it as it
  drives the local player's; the gap in place, orientation and speeds is closed a share each frame.

Measured on one Mac over the loopback, bots and server together (2026-12-06): 1000 bots, 9.8 ms mean tick of the
33 ms a tick has, 18 kB/s sent to each. Not measured: a real network, delay and loss, several machines.

Measured with two games on one Mac over the loopback (2026-12-07), one walking, running, sprinting, ducking and
running back by script, the other watching: the distance on the ground between where the watcher shows the walker
and where the walker's game had it 100 ms before was 4 to 5 cm on average and 14 to 32 cm at worst while it moved.
Seen in the watcher's screenshots: the run, the duck and the run back are the game's own animations. Two players
standing in the same spot push each other 0.8 m apart, which that measure counts as a gap.

Measured the same way with the bench (2026-12-07), one game driving an Infernus down the Los Santos runway by
script (to 180 km/h, a swerve, braking, reversing, a handbrake turn), the other watching: 3 cm on average, 4 cm
for 95% of the reports, on the ground. The worst, 2.6 m, is the moment the car is made in the watcher's game.
Seen in the watcher's screenshot: the car going by with its driver in it. A Mesa measures the same; an NRG-500 and
a Maverick run without a crash but aren't tuned (the bike's rider falls off in the script's swerve, and what the
watcher shows then hasn't been looked at). The orientation's gap isn't measured yet, only the place's.

Known gaps, next:

- **Only what was tried is known to work**: run, sprint, duck, run back, and driving a car. The jump is 40 cm off
  on average; the climb, the fall and swimming haven't been looked at.
- **Vehicles aren't entities of their own yet.** A vehicle exists in the other games only while a player drives
  it: when its driver gets out it disappears there, and getting in and out are instant, with no animation. A
  passenger is shown on foot, sliding. A remote player's vehicle can't be damaged or entered in this game, and its
  damage, colour, lights, horn and doors aren't sent. Trains and trailers aren't shown. Loading a vehicle's model
  the first time stops the game for a moment. All of it comes with the entities and their owners
  (docs/architecture.md).
- **In the engine, a remote driver's vehicle is "the player's vehicle"** (`STATUS_PLAYER`), and that code hasn't
  been gone through either: the two-wheels counter, the stats, the radio and the drive-by read the local player.
- **The engine's other uses of "the player"** haven't been gone through: 482 `IsPlayer()` tests and the code that
  reads pad 0 or the camera for whichever player ped it's handed. The shadow manager was one (a crash when the
  game shut down); there will be others. A remote player's ped can't be hurt in this game for now.
- **Weapons, aiming, health, the player's own model and clothes** come with their synchronisation.
- **The bots** walk a circle at one height, through walls and slopes: fine for load, not for judging movement.
- The server refuses a legitimate jump of the player's place (the game's own, when the intro is skipped) as too
  fast, until the allowance has grown enough: places the server itself decides come with spawning.
- The client is only updated while a game is being played, so a long load would time it out; a new game or a
  loaded save while connected isn't handled; no grid yet (the server looks at every pair of players each tick);
  the server's key isn't pinned, so a client can't yet tell the server it reached is the one it meant.
