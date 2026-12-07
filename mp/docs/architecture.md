# Architecture

The decisions the multiplayer is built on, and why. [sync-inventory.md](sync-inventory.md) says what has to travel;
this page says how the pieces that carry it are arranged. Numbers marked *(start)* are first values, to be replaced
by what the test bench measures; nothing here has been measured yet.

## The target

- 1000 players on one server, in one world.
- Native clients on Windows, macOS, Linux, Android and iOS, built from this repository's game.
- Existing MTA and SA-MP gamemodes run on it, through compatibility layers.
- The client is open source, so it can't be trusted: whatever matters is decided or checked by the server.

## What the game imposes

Read from `src/Game/Core/`:

| Fact | Where | What follows |
|---|---|---|
| 140 peds, 110 vehicles, 350 objects can exist at once | `Pools.h` | a client can show only that many, players and NPCs together, however many are near: the server chooses which |
| 2 player slots | `World.h`, `WORLD_MAX_PLAYERS` | what a remote player is in the game has to be chosen (decision 5): the limit can be raised, at a cost |
| The map is 6000 by 6000 units; interiors sit above z 950 | `World.h` | one flat grid covers the world; interiors and script worlds are separate spaces |
| The world is loaded around one player | the streaming | a client simulates only its surroundings; nobody simulates the whole map |

None of these is a limit of the multiplayer: we build the game, so each can be changed (mp/README.md, rule 1). They
are what the engine does today, and so what has to be changed where the design wants more. The pools are raised when
a client should show more than they hold; what that costs in memory and frame time is measured then.

## Decisions

### 1. A dedicated server every client talks to

Clients never talk to each other. The server holds the world's State, puts Events in order, and passes Streams on
to those who should get them, checking each on the way. It doesn't run the game: it knows positions, health and
properties as numbers, not as a simulated world.

*Why:* one place decides, so a modified client can lie only about itself and gets checked on that. Peer-to-peer
would expose every player's address and has no referee.

### 2. One simulator for each thing, and the simulator can be on the server

Every streamed thing has one owner at a time (the inventory's "Owner"). An owner is a connection with the right to
stream that thing, and there are two kinds:

- a **player's game**: owns its player, the vehicle it drives, and whatever else the server lends it nearby;
- a **simulation host**: the game built with no window and no sound, run next to the server, connected through the
  same protocol with a privileged role. It can own NPCs and empty vehicles like any client does.

The server hands ownership out and takes it back. Each grant has a number that goes up (an epoch); updates carrying
an old number are dropped, so two owners can never both be believed.

*Why:* the code that streams, receives and hands over a pedestrian is the same whether a player or the server
simulates it. We start with players as owners, which costs the server nothing, and move what matters to simulation
hosts once their CPU cost is known.

### 3. Each client gets what's nearest, within a budget

The world is cut into a grid of 100-unit cells *(start)*, one grid for each space (the outside, each interior, each
script world). The server knows which cell every thing is in, and for each client looks only at the cells around it.

Among those, it doesn't send everything every time. Each client has a byte budget for each server tick. Every thing
the client can see has a priority that grows with the time since it was last sent and shrinks with distance; each
tick the server fills the budget from the top of the list.

- A player alone gets everything near at the full rate.
- 300 players in one square still fits: the near ones update often, the far ones less, and the client is never sent
  more than its line or its pools can take.
- Far players are still sent a few times a second for the map and the scoreboard.

*Why:* a fixed "send everything within N metres" breaks exactly when a server is most alive, at an event where
everybody stands together. A budget degrades smoothly and makes the server's outgoing traffic predictable: 1000
clients at 20 kB/s *(start)* is 20 MB/s whatever the players do.

### 4. Rates

| What | Rate *(start)* |
|---|---|
| Server tick | 30 a second |
| An owner sending its own things | up to 30 a second |
| What a client receives for one thing | from 30 a second (near) down to 2 (far), by the budget |
| The picture a client shows of others | about 100 ms behind, so there are always two samples to move between |

Everything is stamped with the server's clock, which each client follows (an offset worked out from round trips), so
a shot or a sample means the same instant to everybody.

### 5. Others are puppets of real game entities

A remote player or vehicle is a real entity of the game (a ped, a car), so the game draws it, animates it and
collides with it as it does its own. Its position comes from the samples received, moved between smoothly; what it
is doing (running, aiming, steering) comes with them, so the game plays the right animation rather than us
reproducing it.

**Is a remote player one of the game's "players"?** The game has two slots, and being a "player" is more than a
slot. It gives:

- **the player's own code**: movement, aiming, firing, melee, sprint energy and breath all run from a pad
  (`CPlayerPed`, `CPlayerData`), so fed the remote player's controls the game produces exactly what it does locally;
- **the world's reactions**: 482 tests of `IsPlayer()` in 58 files decide how pedestrians, gangs and the police
  treat somebody; a wanted level belongs to a player;
- **CJ's clothes and body**, which only a player ped has.

And it costs: 1,798 calls in 111 files ask for "the player" (`FindPlayerPed` and the like) and 517 places read the
slots. Most mean "the one at this screen": the camera, the HUD, the sound, what's loaded, where pedestrians and
traffic appear. With more slots, each of those has to be told which player it means.

The number of slots needed is never 1000. A client can show at most what the ped pool holds, so it needs a slot only
for each player in view.

**Starting position:** a remote player is a real player ped, so it moves, fights and is reacted to as one, in slots
added for the players in view; "the player" keeps meaning the local one everywhere it's asked for. The alternative,
an ordinary ped the network drives, avoids the slots but has to rebuild what the list above gives for free.

*Why:* replaying another player's raw inputs drifts apart within seconds, and drawing them ourselves would mean
rewriting the game's animation. This keeps the game's own behaviour and the network's truth.

**Open, for phase 2:** this choice, and exactly how the puppet is driven, are the first things to settle, by reading
the player's code and the uses above in the source and measuring on the bench. Collisions between two vehicles with different
owners are the hard case: the starting rule is that each owner simulates its own and treats the other as moving on
its given path.

**As built (2026-12-07), on foot:** a remote player is a `CPlayerPed` in one of 64 player slots added to the
engine, each with its pad and its ped group (mp/README.md lists the changes). A player's state carries its commands
as states and not key presses (the heading steered to in the world, how far the stick is pushed, sprinting,
ducking, jumping), so a lost datagram loses nothing; the receiving game turns them back into its pad's stick and
buttons, pressing duck or jump when the remote player isn't doing what its own game says it is. The game then
moves and animates it, and a share of the gap to its real position is closed each frame (8 of it a second; put
there in one go beyond 3 m). Two games on one Mac: 4 to 5 cm of gap on average while moving. What it showed about
the cost: the first place that assumed one player, the shadow manager, crashed the game on shutdown; each such
place is found and decided as it shows up or by going through them.

**As built (2026-12-07), vehicles:** a vehicle is the first kind of entity with an owner. The server gives it an
id when a player's game registers it (a vehicle of that game the player gets into), keeps its seats and names its
owner: the driver's game, else the last driver's while that player is within 200 units, else the nearest
player's, else nobody's. The owner sends the vehicle's place, orientation and speeds (52 bytes) every tick it
changes and once a second at rest; the server believes them from the owner only and sends each client the
vehicles within 300 units it doesn't own, the longest unsent first. A player's state names the vehicle and seat
it's in or getting into (8 bytes more), plus the driver's commands, which go on the remote player's pad so that
each game drives the vehicle between corrections; each vehicle type reads its driver's pad, where the engine took
the ped type for the pad's number. Getting in and out are the game's own tasks given to the remote player. An
Infernus at 180 km/h: 1 cm of gap on average.

### 6. The server decides what matters

| Thing | Who decides |
|---|---|
| Where I am, what I'm doing | my game, checked by the server (speed, acceleration, jumps in position) |
| Health, armour, death | the server |
| A hit | the shooter's game claims it; the server checks it against where the target was at that instant (it keeps one second of everybody's positions), the weapon's range, rate and ammunition, then applies the damage |
| Who gets a seat, a pickup, ownership of something | the server: first valid request wins |
| Any State (money, weapons carried, a car's colour, the weather) | the server, usually a script |

Claiming hits on the shooter's side is what makes aiming feel right with latency: you hit what you saw. The server's
check keeps it honest within what it knows. It has no map geometry, so it can't see walls; a simulation host can,
and that's a later, stronger check.

### 7. One network core, in Rust, used by the server and inside the game

The connection, the lanes, encryption, the message types and their encoding live in one Rust library, `mp/core`.
The server is built on it. The game links the same library (Rust builds for every target we have) behind a small C
interface, and the client's C++ shrinks to the bridge: reading the game's entities to send, and applying what's
received to them.

*Why:* the protocol then exists once. There's no second implementation to keep in step and no generator between
them: the Rust types are the protocol, and their version is checked at connection. The test bots are that same
library with no game attached, so a thousand fake clients are cheap to run.

*This replaces* the first plan of a C++ network module beside a Rust server with generated code for both.
`mp/schema` keeps the scripting API, which does need one description for several languages.

*Cost:* the game's build needs Rust when `GTASA_MP` is on. Off, nothing changes.

### 8. The wire: UDP, three lanes, encrypted

One UDP socket, our own thin protocol over it, datagrams of at most 1200 bytes.

| Lane | For | Guarantee |
|---|---|---|
| Stream | positions and the like | none: newest wins, late ones are dropped |
| Event | shots, entries, script events, State changes | arrives, in order, per channel so one slow thing doesn't hold the rest |
| Bulk | files, large script data | arrives, paced so it never starves the other two |

- A handshake that makes the client prove its address before the server keeps anything about it or sends much back,
  so the server can't be used to flood somebody else.
- Every datagram encrypted and authenticated with standard primitives (X25519, ChaCha20-Poly1305) from audited
  libraries. We write the framing, not the cryptography.
- Encoding: fields packed to the bits they need (a heading doesn't need 32). Changes-only encoding against what the
  client last confirmed comes when the bench shows the budget needs it, not before.

*Why not QUIC or an existing game library:* QUIC brings a large dependency to every platform for guarantees we don't
want on the Stream lane, and the existing libraries each fix choices (their own reliability, their own encryption
or none) we'd then work around. The part we write is small, and it's the part a 1000-player budget depends on.

### 9. The server's shape

One process:

- **Network threads** receive, decrypt and decode, and encrypt and send.
- **The world**, one thread, 30 ticks a second: applies what came in, checks it, updates the grid, fills each
  client's budget. Filling budgets is independent for each client and is the first thing to spread over cores.
- **Script hosts**, each on its own thread: a gamemode's code never runs inside the tick. It sends requests to the
  world (set this, create that) and receives events from it, so a slow or crashing script delays itself, not the
  players.

At 30 ticks, 1000 players are 30,000 datagrams a second each way. That is the figure the first load test has to
reach on one machine.

### 10. Scripting

The API is described once in `mp/schema`; TypeScript is its first language, and Lua (for MTA's gamemodes) and Pawn
(for SA-MP's) are layers over the same calls. Every call ends as the same requests to the world as above, so a
gamemode can't do anything the protocol can't carry. Detailed in phase 4.

## How we know it works

Built with phase 2, not after:

- **Two-client bench:** two games with no window and a server on one machine. It drives one, records where the
  other sees it, and reports the error in position and time. Every change to the puppets is judged by it.
- **Load bots:** `mp/core` clients with no game, moving along recorded paths. The server's tick time, bytes sent and
  CPU are recorded at 100, 300 and 1000 of them, spread out and all in one place.
- **Bad network:** both run again with delay, jitter and loss added.

## What isn't decided

- Whether a remote player is a player ped in an added slot or an ordinary ped, how it is driven (decision 5), and
  vehicles colliding across owners.
- Whether the pools are raised, and to what.
- How much a simulation host costs, hence how many NPCs the server can own.
- The cell size, the budget and the rates: all *(start)*.
- How a player proves who they are (accounts), and the server list. Phase 6.

## As built (2026-12-07), time

Every sample has a time on the server's clock: when its game sent it (the datagram's clock, less the difference
between the clocks, bounded by the server). A game shows a player on foot 100 ms before now, between two samples
when it has them. It shows a vehicle at now: always past its newest sample, carried on by its speed, its turn
speed and its change of speed, for 500 ms at most. `mp/bench/bench.py --ping --jitter --loss` measures both
against where the other game really had them.

## As built (2026-12-07), weapons and lives

A remote player's gun is the game's own: its ped is given the weapon its state names and runs
`CTaskSimpleUseGun`, told every frame where its own game aims (the lock-on target, or the point the camera looks
at) and whether the trigger is held. Its bullets are drawn and heard, and do nothing: damage between players is
the server's. The shooter's game claims each bullet that hit a player (`Hit`), the server answers the victim
(`Health`) and, at 0, everybody (`Death`), then puts the player back (`Spawn`: the place, the health, the
weapons; with no place of the server's, the player stays where it is). The game plays the death and the return
with its own code (`CTaskComplexDie`, `CGameLogic`'s resurrection), which waits for the server's word.

The other weapons follow the same two rules: the game's own code plays them on the remote player, and what they
do to a player is claimed to the server. A fight is `CTaskSimpleFight`, given the commands the player's own game
gave its own (the state carries the last one and a count, so each is given once). A reload is the weapon's
reloading state, set on the remote player's weapon. What is thrown or launched is a message of its own
(`Projectile`: the weapon, where it starts, how it moves), sent once and reliably, and made in the other games by
`CProjectileInfo::AddProjectile` itself; the one a remote player's own tasks would make here is refused, so there
is one. Its blast is claimed by the thrower's game, as the weapon thrown, and throws the other players down in
their games without hurting them there. A grenade's bounces differ a little from game to game (0.5 to 2 m by
the time it goes off), so the thrower's game says where it went off (`Blast`) and the others', which hold theirs
until told, set it off there. A driver shooting from the wheel is the game's `CVehicle::DoDriveByShootings`,
given the side and the fire its own game had instead of this game's camera's. A passenger leaning out is the
game's `CTaskSimpleGangDriveBy`, started when it aims and ended when it stops; its state says it aims and where,
as on foot, and the remote passenger's task is aimed at that place. Fire is not claimed: a burning player's own
game lowers its health, and tells the server whose fire it is (`Hurt`), for the kill's credit.

A vehicle is damaged by the one game that simulates it. Another player's bullet or blast on it is a claim
(`VehicleHit`: the vehicle, the weapon, the body or a tyre, the place) that the server checks and passes to that
game, with the damage; there `CVehicle::InflictDamage` or `BurstTyre` does the rest, and the others see the result
in the vehicle's samples. The remote player's bullets shown in that game do nothing to the vehicle, so it's
damaged once.
