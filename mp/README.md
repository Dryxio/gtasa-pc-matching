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

1. **Everything of ours is in `mp/`.** Outside it, a change is a hook and nothing else.
2. **A hook is a call under `#if defined(GTA_MP)`.** One line that calls into `mp/client/include/`, with no logic
   next to it. The game's own text is never edited or moved: upstream changes hundreds of files a week, and a hook
   that only adds lines merges cleanly.
3. **Off by default.** Without `-DGTASA_MP=ON` nothing of `mp/` is compiled and every upstream build, the matching
   ones included, is byte for byte what it was.
4. **Every hook is listed below**, so a merge that drops one is noticed.
5. **Built fresh.** MTA and SA-MP are references for what a multiplayer has to cover (what is synchronised, which
   features exist), not for how: no code or synchronisation logic is taken from them.

## Hooks

| File | Where | Call |
|---|---|---|
| `port/linux/CMakeLists.txt` | the end of the file | `option(GTASA_MP)` and `include(mp/client/client.cmake)` |
| `port/linux/platform/osw_linux.cpp` | the includes | `#include "mp_client.h"` |
| `port/linux/platform/osw_linux.cpp` | `main`, after `PortRendererStarted()` | `MpClientStart()` |
| `port/linux/platform/osw_linux.cpp` | `main`, at `case GS_PLAYING_GAME` | `MpClientFrame()` |
| `port/linux/platform/osw_linux.cpp` | `main`, before the audio engine's shutdown | `MpClientStop()` |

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

## Status

Phase 2, first step. What works:

- **The connection** (mp/core): the handshake, encryption, refusal of replays, the reliable lane, the round trip
  and the server's clock.
- **The server**: players join and leave, each sample a client sends is checked (docs/security.md), and each client
  is sent the players nearest to it within a byte budget.
- **The game**: it connects, sends the local player's position every frame and receives the others'. Players
  within 150 units are shown as puppets: a ped made as the game's scripts make one, put each frame where its
  player was 100 ms ago, between the two samples around that instant. They don't animate: a puppet is a standing
  ped that slides, all with one model. Seen in the game with bots (2026-12-06); how smooth the movement is hasn't
  been measured.

Measured on one Mac over the loopback, bots and server together (2026-12-06): 1000 bots, 9.8 ms mean tick of the
33 ms a tick has, 18 kB/s sent to each. Not measured: a real network, delay and loss, several machines.

Known gaps, next: puppets that are real player peds and animate (docs/architecture.md, decision 5), and the
two-client bench to measure them; the client is only updated while a game
is being played, so a long load would time it out; no grid yet (the server looks at every pair of players each
tick); the server's key isn't pinned, so a client can't yet tell the server it reached is the one it meant.
