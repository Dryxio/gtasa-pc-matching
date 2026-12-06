# What has to be synchronised

The inventory of everything the multiplayer has to carry between players: the checklist the protocol and the
scripting API are designed against. It says **what**, never **how**.

Where it comes from:

- **The game's own source** (`src/Game/`): the entities and systems that exist, which is what a player can see or
  cause.
- **MTA's and SA-MP's feature lists**, read only as lists (mp/README.md, rule 5): the names of MTA's 98 packet types
  and 224 server-to-client property calls (`Shared/sdk/net/Packets.h`, `rpc_enums.h`), and SA-MP 0.3.7's remote
  calls and entity pools. They show what gamemodes rely on. No packet layout or synchronisation logic was read.

## Four classes

Everything below belongs to one of four classes, and the class decides how it travels.

| Class | What it is | How it travels |
|---|---|---|
| **Stream** | state that changes every frame: where something is and what it is doing | from its owner, many times a second, only to those near enough to see it; a lost update is replaced by the next |
| **Event** | something that happens once: a shot, an explosion, entering a car | reliably and in order, to those it concerns |
| **State** | a property that holds until it's changed: a car's colour, the weather, a player's money | decided by the server, sent when it changes and when the thing comes into view |
| **Local** | what each game works out by itself from the three above: particles, sounds, skid marks | never sent |

**Owner**: each streamed thing has exactly one simulator at a time. For a player it's that player's game; for a
vehicle its driver's; for anything else (an empty car, a pedestrian, a prop) it's assigned, and can be a player's
game or a headless instance of the game on the server. The rest of the design doesn't know which.

**Scope**: any State item, and any Event a script sends, is either for everybody or for chosen players. SA-MP's
gamemodes lean on this everywhere (an object, a label, a checkpoint, the weather, a vehicle's lock for one player
only), and MTA has it as visibility. It's a property of the class, not a row of its own.

The **Phase** column is the roadmap's phase the item is first needed in (2 first playable, 3 living world,
4 gamemodes, 5 compatibility, 6 product); `-` means it stays local.

## 1. Session

| Item | Class | Phase |
|---|---|---|
| Connect, version check, refusal with a reason, disconnect, timeout | Event | 2 |
| Join: the player list, each player's name and id, leave | Event / State | 2 |
| Identity and sign-in, bans | Event | 6 |
| Ping and connection quality of each player | State | 2 |
| A common clock, so every game agrees on when something happened | State | 2 |
| Far players, at a low rate: where they are and their health, for the map, the radar and the scoreboard | Stream | 2 |
| A player renamed; sent to another server; remote administration (kick, ban, mute, console) | Event | 6 |
| The server's name, rules, player count (for a server list) | State | 6 |
| What the world holds when a player arrives (every State item below) | State | 2 |
| Download of a server's scripts and files, with progress | Event | 4 |
| Game file integrity, anti-cheat reports | Event | 6 |

## 2. Players

Owner: the player's own game.

| Item | Class | Phase |
|---|---|---|
| Position, heading, velocity | Stream | 2 |
| Movement: walk, run, sprint, crouch, jump, fall, climb, swim, dive | Stream | 2 |
| Controls held and camera direction (what the remote ped's AI is driven by) | Stream | 2 |
| Aiming: target point, weapon held, firing | Stream | 2 |
| Health and armour | Stream / State | 2 |
| Spawn, death (with the killer and the weapon), respawn | Event | 2 |
| Choosing a character before spawning (SA-MP's class selection) | Event / State | 5 |
| Arrested (busted) | Event | 3 |
| Weapons carried, ammunition, the slot in hand, reload | State / Event | 2 |
| Entering, leaving and being pulled out of a vehicle, with the seat and the door | Event | 2 |
| Seat in a vehicle; shooting from it (drive-by) | Stream | 2 |
| Standing or lying on a moving vehicle | Stream | 2 |
| Jetpack, parachute, free fall | Stream | 3 |
| Animations played by scripts or the game (sitting, phone, smoking, dancing, hands up, cuffed, drinking, choking) | State / Event | 4 |
| Model or skin; CJ's clothes, tattoos, haircut; fat and muscle | State | 4 |
| Weapon skills, fighting style, walking style | State | 4 |
| Interior, and the separate world a script puts the player in (MTA's dimension, SA-MP's virtual world) | State | 4 |
| Money, wanted level, score, team, name colour, name tag | State | 4 |
| On fire, drunk, frozen, invisible, collisions off, gravity | State | 4 |
| Transparency; headless; night and thermal goggles | State | 4 |
| Limits of where a player may go (world bounds) | State | 5 |
| A control pressed for the player by a script | State | 4 |
| Speech: which line a ped or a player says | Event | 3 |
| A chat bubble over a player's head | Event | 5 |
| Watching another player (spectating) | State | 4 |
| What a player is looking at or has clicked (targeting, map click) | Event | 4 |
| Voice | Stream | 6 |

## 3. Fighting

| Item | Class | Phase |
|---|---|---|
| A bullet: who fired, with what, from where to where, what it hit and where on it | Event | 2 |
| Melee: the blow, who it hit, the knock-down; stealth kills | Event | 2 |
| Damage: who took how much, from whom, with what, on which body part | Event | 2 |
| Thrown and fired projectiles: grenade, molotov, tear gas, satchel and its detonation, rocket, heat-seeking rocket, flare | Event + Stream | 2 |
| Explosions: kind, place, who caused it | Event | 2 |
| Fire: started, spreading, put out | Event / State | 3 |
| Flamethrower, spray can, fire extinguisher, camera | Stream | 3 |
| Vehicle weapons: Hydra, Hunter, Rustler, Sea Sparrow, Rhino, the water cannons, the RC Baron | Event + Stream | 3 |
| A weapon dropped on death and picked up | Event | 3 |
| Weapon properties changed by a script: damage, range, accuracy, rate of fire | State | 4 |
| Weapons a script places in the world and fires, with no ped holding them | State / Event | 5 |
| Friendly fire between team mates, and between vehicles, on or off | State | 4 |
| The game's known glitches (quick reload, fast fire, crouch bug and the like) allowed or not | State | 5 |

## 4. Vehicles

Owner: the driver; with no driver, an assigned owner. Types in the game: car, monster truck, quad, motorbike,
bicycle, boat, helicopter, plane, train, trailer.

| Item | Class | Phase |
|---|---|---|
| Created, destroyed, respawned | Event | 2 |
| Position, rotation, linear and angular velocity | Stream | 2 |
| Steering, throttle, brake, handbrake as the driver holds them | Stream | 2 |
| Health; blown up; in water | Stream / Event | 2 |
| Who sits where | State | 2 |
| An empty vehicle that moves: pushed, rammed, rolling, exploding | Stream | 2 |
| Body damage: each door, panel, bumper, light, windscreen; each tyre burst | State | 2 |
| Bike lean and wheelie; the bicycle's hop | Stream | 2 |
| Engine on, lights, siren, horn, alarm, locked, taxi light | State / Stream | 3 |
| Doors and boot open by how much | State | 3 |
| Hydraulics, nitrous | Stream / Event | 3 |
| Helicopter rotor; plane control surfaces, landing gear; the Hydra's thrust angle | Stream | 3 |
| Turrets and moving parts: fire truck, SWAT van, Rhino, forklift, bulldozer, dumper, tow truck, Packer's ramp, Andromada's ramp | Stream | 3 |
| Trailers: hitched, unhitched; towing; the magnet and crane ropes | Event + Stream | 3 |
| Trains: track, place on it, speed, direction, carriages, derailed | Stream / State | 3 |
| Parts knocked off that fly away | Event | 3 |
| Colours, paint job, upgrades (wheels, spoiler, and the rest), number plate, variant, dirt | State | 4 |
| Headlight colour, custom sirens, windows up or down, the objective arrow over a vehicle | State | 5 |
| What a player changes in the game's own garages: mod shops, Pay 'n' Spray, bomb shop | Event | 4 |
| Handling changed by a script; damage proof; frozen; fuel tank explodable | State | 4 |

## 5. The living world (NPCs)

The game's own population stays on. Owner: assigned.

| Item | Class | Phase |
|---|---|---|
| Pedestrians: who is where, walking, and every reaction the game gives them (fleeing, fighting, ducking, getting run over, talking) | Stream + Event | 3 |
| Traffic: cars, bikes, boats, with their drivers and passengers, driving the roads | Stream + Event | 3 |
| A change of owner in the middle of what an NPC is doing | Event | 3 |
| Parked cars placed by the map | State | 3 |
| Police and the wanted level's response: patrols, pursuit, roadblocks, helicopters, SWAT, FBI, army | Stream + Event | 3 |
| Ambulances and fire trucks answering | Stream + Event | 3 |
| Gang members, territories, gang wars | Stream / State | 3 |
| Ambient trains and planes | Stream | 3 |
| Peds using the world: sitting, queueing, cash machines, shops | Stream | 3 |
| Peds a script creates and controls (MTA's peds, SA-MP's actors and NPC players) | Stream / State | 4 |

## 6. Objects and the map

| Item | Class | Phase |
|---|---|---|
| Objects a script places: created, moved, rotated, scaled, attached to something, made breakable, destroyed | State / Event | 4 |
| Map objects removed or restored by a script | State | 4 |
| Loose props knocked over or broken: lamp posts, fences, barrels, boxes | Event + Stream | 3 |
| Breakable glass: windows and panes | Event | 3 |
| Anything attached to anything: an object on a player, a player on a vehicle, with its offsets | State | 4 |
| A player moving and turning an object by hand (the in-game object editor) | Event | 5 |
| The game's shops and their interiors: food, clothes, barbers, tattoos, Ammu-Nation, vending machines | Event / State | 4 |
| Pickups: weapons, health, armour, money, script pickups; taken, respawned | State / Event | 3 |
| Markers, checkpoints, race checkpoints, and who is in them | State / Event | 4 |
| Zones a script watches for entry and exit | State / Event | 4 |
| Radar blips, radar areas, gang zones (flashing included) | State | 4 |
| Text placed in the world (3D labels) | State | 4 |
| Garages and gates: open, closed; cranes; traffic lights | State | 3 |
| Interiors and their entrances | State | 3 |
| Water: level, waves, colour, edited areas | State | 4 |

## 7. The environment

All State, decided by the server (or per player when a script says so), phase 4 unless noted.

- Clock, and how long a game minute lasts (phase 2)
- Weather, and the blend from one to the next (phase 2)
- Gravity, game speed
- Wind, rain, wave height
- Sky colours, sun and moon size, fog and draw distances, heat haze, clouds
- Maximum heights for aircraft and the jetpack

## 8. Scripting

What gamemodes need beyond the world itself.

| Item | Class | Phase |
|---|---|---|
| Events between a server script and a client script, with any data | Event | 4 |
| Data attached to anything, shared with those who should see it | State | 4 |
| A script moving anything: its position, rotation, velocity, set from the server | State | 2 |
| The tree every thing belongs to, which a script walks and destroys by branch | State | 4 |
| Large transfers that mustn't block the rest | Event | 4 |
| Chat, commands, the kill list, the scoreboard | Event / State | 4 |
| Keys bound by scripts; controls switched off; the cursor | State / Event | 4 |
| Camera: fixed, attached, faded, pointed | State | 4 |
| HUD parts shown or hidden; text on screen; dialogs and menus and their answers | State / Event | 4 |
| Sounds a script plays, at a place or for a player; audio streams | Event | 4 |
| Custom models, textures, collisions and fonts a server brings | State | 5 |
| New model ids a server adds beside the game's own | State | 5 |
| World special properties: hover cars, flying cars, extra jumps and the like | State | 5 |
| The frame rate limit a server asks for | State | 4 |
| Screenshots asked for by the server | Event | 6 |

What a gamemode needs that isn't synchronisation (files, databases, HTTP, timers) belongs to the scripting API's
own inventory, not here.

## 9. Local: never sent

Worked out by each game from what it receives, so it costs nothing on the network: particles and smoke, sounds,
skid marks and tyre smoke, broken glass, shadows, rubbish and leaves, birds and fish, clouds, the radio, the level of
detail and what's loaded around the camera.

## 10. The single-player game: what's switched off or changed

Not synchronisation, but each has to be decided, because the game assumes one player.

| System | What to do with it |
|---|---|
| The story script (missions, cutscenes, phone calls) | off by default; a gamemode replaces it |
| Saving and loading | off; the server holds what lasts |
| Pause menu stopping the world | the menu opens, the world goes on |
| Cheats | off, or allowed by the server |
| Slow motion, time skips, adrenaline | a server setting, the same for everybody |
| Replays | local only |
| The two-player mode | off (player slot 1 is its switch) |
| Progression: stats, girlfriends, schools, properties | off by default; a script can drive them |
| One wanted level for the one player | one for each player |
| Death sends the player to hospital, arrest to the police station, and both take weapons and money | off by default; the gamemode decides where and how a player comes back |
| Collectibles, stunt jumps and their bonuses, spray tags | off by default; a server setting |
| The world loaded around the one player | around the local player only; other players' surroundings aren't loaded |

## How complete this is

Checked name by name against MTA's 98 packet types and 224 property calls: every one has a row here or falls under
Scope. SA-MP 0.3.7's remote calls were checked the same way where their names are known; about 80 of them are still
unnamed in the reference at hand, and SA-MP's script functions haven't been gone through one by one, which is
phase 5's first job. The game's side was taken from `src/Game/`'s folders and file names,
not from reading each system, so a system with no file of its own can be missing. Each phase starts by reading its
systems in the source and adding what this page lacks: the ped tasks and events before phase 3 above all, as they
are what "every reaction the game gives them" stands for.

## What the first playable needs

The phase 2 rows together: session, a player on foot with weapons and damage, vehicles with their drivers,
passengers and damage, the clock and the weather. That is the smallest set in which two players can fight and drive
together, and everything in it is exercised by the two-client test bench.
