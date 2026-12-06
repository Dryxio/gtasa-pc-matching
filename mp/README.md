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
| `mp/core/` | the network core, used by the server and linked into the game: connection, lanes, encryption, messages (to come, phase 2) | Rust |
| `mp/server/` | the dedicated server | Rust |
| `mp/schema/` | the scripting API, described once for every scripting language | to be chosen |
| `mp/docs/` | the design: [what has to be synchronised](docs/sync-inventory.md), [the architecture](docs/architecture.md) | |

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

The game with the client module, on macOS (docs/macos-port.md has the rest):

```sh
cmake -G Ninja -S port/linux -B build/macos-mp -DCMAKE_BUILD_TYPE=RelWithDebInfo -DGTASA_MP=ON
cmake --build build/macos-mp
```

The server:

```sh
cargo run --release --manifest-path mp/server/Cargo.toml -- 0.0.0.0:7777
```

## Status

Phase 0, the skeleton. The client module starts and stops with the game and is called once a frame in play. With
`GTASA_MP_SERVER=host:port` set it sends the server one probe datagram a second and logs the answers: that only
shows both sides build, start and reach each other. The probe is plain text and isn't the protocol; it goes when the
generated one arrives.
