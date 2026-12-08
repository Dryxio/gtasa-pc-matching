# Security: what the client isn't trusted with

The client is open source and runs on the player's machine. Anybody can change it, read its memory or write
another one that speaks the protocol. So the rule the whole design follows:

> **The server never believes a client. It believes what it can check, and decides the rest itself.**

Anti-cheat that watches the player's machine (scanning memory, checking files) can be added later and helps, but it
can always be defeated by whoever owns the machine. It is never what a rule depends on.

## Who decides what

| Thing | Decided by | The client's part |
|---|---|---|
| Health, armour, death, respawn | the server | none: it is told |
| Damage | the server | claims a hit; the claim is checked |
| Weapons carried and ammunition | the server | none: a shot with a weapon or a bullet it doesn't have is refused |
| Money, score, team, anything a script sets | the server | none |
| Who gets a seat, a pickup, a kill | the server | asks |
| Which things a client simulates | the server | none: it is lent ownership and loses it when told |
| Where the client's own player and vehicle are | the client, **within limits the server checks** | streams them |
| What the client is told about others | the server | none: it gets only what's near it |

## What the server checks on what it can't decide

A client has to be the one that says where its player is, or movement would feel delayed. So that stream is
checked, sample by sample:

- **Numbers:** finite, inside the world.
- **Movement:** the distance since the last sample against the fastest thing the player could be in; acceleration;
  height gained with nothing to climb. A teleport is something only the server does, so a jump the server didn't
  order is refused and the player is put back.
- **Commands:** what a player asks its character to do (steer, sprint, duck, jump) only changes how the others'
  games animate it, never where it is: each game draws it to the checked position. So a false command buys a
  wrong animation at most. They're still refused when no game could send them (an unknown flag, a stick pushed
  further than all the way).
- **Vehicles:** a vehicle's place is believed from the game the server named its owner, and from no other;
  it's checked as a player's is (numbers, the world's limits, the distance since the last sample) and its
  orientation has to be one. A vehicle is registered only with a vehicle's model, near where the server believes
  the player is, a few a second, and eight a player. A seat is given to the first that asks from near enough, and
  a sample that claims a seat that isn't the player's is dropped and the player told to get out. Not checked yet:
  that a player sat in a vehicle is where the vehicle is, the speed against that vehicle's own, and that a
  registered vehicle exists in the player's game at all (a cheat can make vehicles appear for the others, eight
  at most).
- **Rate:** more messages than the protocol allows are dropped, per kind.
- **State it depends on:** shooting needs the weapon, the ammunition, the reload time, being alive; entering needs
  being next to the door.
- **Hits:** the target was where the shooter says, at the instant the shooter says, within the weapon's range, and
  the instant is recent. The server keeps a second of everybody's positions for this.
- **Ownership:** an update for a thing is accepted only from its current owner, with the current grant's number.

**As built (2026-12-07), a vehicle's damage.** It is its owner's word, as its place is: the server checks that
each part is in a state the game has, that the health is one a vehicle can have, and that a wreck stays a wreck,
and passes it on. Nothing stops an owner saying its own vehicle whole again or blown up; what a vehicle's damage
is worth (to others in it, to a gamemode's rules) isn't decided yet.

**As built (2026-12-07), a vehicle's moving parts and what it tows.** A rotor's speed, a landing gear, an arm, a
turret, hydraulics and nitro are their owner's word, as its damage is: they change what the others see, not where
anything is. What a vehicle says it tows is checked: another vehicle of the world, within 20 m of it, with nobody
at its wheel; anything else is passed on as towing nothing. A towed vehicle is given to the game of the one that
tows it, which is how a cheat could take an empty vehicle's simulation from 20 m away: it could already, by
standing nearest to it.

**As built (2026-12-07), a crash one game decides for another's vehicle** (`VehicleCrash`, protocol 22). This is a
client changing how another player's vehicle moves, and then where it is, so it is the server's to believe or
not: the vehicle that hit must be one the sender's game simulates, the vehicle hit one another player's game
simulates, in the same world and within 25 m of each other as the server has them; the change of speed (or the
speed it is left with) is at most twice the two vehicles' fastest speeds of the last second and a half, plus
5 m/s, and never over 90 m/s; the turn at most 20 rad/s; where the crash is said to have left it is within 12 m
of where its own game last had it, turned as a vehicle can be; and a game reports at most thirty a second. What
isn't believed is counted (`Stats::crashes_refused`) and dropped: an honest game's can be late. The game that is
told drops one older than 0.8 s. What is left to a cheat: within those bounds, it can shove a car it really is
next to, or move it up to 12 m, at a speed the two really had, thirty times a second, without touching it. It
has to drive within 25 m of its victim to do it; the bounds that are missing are that the two really touched
(the server has no shapes), which way, and how often two vehicles can crash. A gamemode that judges a chase
should count crashes per pair (`Stats::crashes`, not yet given to gamemodes).

**As built (2026-12-07), lives.** The server holds each player's health and the weapons it gave it. A state can
lower its player's health, never raise it, and can't hold a weapon the server didn't give (the state is dropped).
A hit is believed when the shooter is alive and in the world, holds the weapon it names in its last state, the
weapon is one the server knows (a gun, fists or a blade, an explosive), the target is alive, the two are within
the weapon's range plus a slack as the server has them now (20 m for a bullet or a blast, 4 m for a blow), the
weapon can have hit that fast (each has its own rate, with two seconds' worth in hand for a bad network) and it
has ammunition left (counted from hits and throws); the damage is the server's table, not the claim's (twice
for a bullet the claim puts in the head, which the server can't check without the map and the bones), and
armour, which is the server's as health is, takes it first. A dead player's states and hits count for nothing
until the server has put it back and it says it is there (within 8 m of the place).

What is thrown or launched is passed on to the games nearby when its player is alive, was given that weapon, has
some left, and says it starts within 15 m of where the server has it, no faster than a rocket. A blast is believed
only for a while after its player threw something (15 s; for satchel charges, after the detonator), and still
counts if what it threw killed it meanwhile. A detonator with no charge laid does nothing. Where a grenade went
off is its thrower's game's to say (the others set theirs off there), within that window and the weapon's range
of its player. From a vehicle's seat only the guns that can be fired from one hit (pistols and submachine guns).
Where anything else went off is told the same way, and a blast's damage is measured by the server from those
places (the last 3 s): 250 at its foot, less further, nothing past its radius, and nothing at all with no place
told. A hit on a vehicle is checked as a hit on a player is (the weapon, its rate and ammunition, the range to
the vehicle, the place within 12 m of it), its damage is the server's, and it is passed to the one game that
simulates the vehicle; a vehicle's health is still that game's to say.

A death in a player's own game is credited by the server: to the player whose fire, gas or spray the victim's
game said was hurting it in the last 10 s, if that player was given such a weapon and is within sight; or to the
player whose bullet or blast last hit the vehicle the victim sits in. The victim can so choose among the players
that could have burnt it, and no more.

Left to each player's own game, so trusted from the victim: fire, gas and paint, falls, crashes, drowning. Not
checked yet: where the target was when the shot was fired (the second of history), that a blast was where the
thing thrown could have got to, the direction the shooter faced, and anything in between.

A refused message costs the sender: violations are counted, logged with their evidence, and passed to the gamemode
and to the server's own limits (correct, warn, kick).

**What these checks can't see,** and how it's closed later: the server has no map, so it can't tell a shot through
a wall or a player inside one. A simulation host has the map; hits and positions that matter can be replayed there
(docs/architecture.md, decision 2). Aim assistance that stays within human limits can't be proven from the stream
by any server; statistics over time and client-side measures are what reduce it.

## Knowing less is the best protection

A client can't reveal what it was never sent. The server sends each client only what's near enough to matter
(decision 3), so a map hack shows what the player could nearly see anyway. Far players are sent coarsely, and only
because the map and the scoreboard show them; a gamemode can turn that off.

Scripts follow the same rule: a server script's source, and data a script marks as private, never go to clients.

## The connection

- **No amplification:** the first message a client sends is as large as the largest reply, and the server keeps
  nothing about a client and sends nothing more until the client has proved it receives at the address it claims.
- **Encrypted and authenticated:** every datagram after the handshake, with X25519 for the key exchange and
  ChaCha20-Poly1305 for the data, from audited libraries. Nobody on the path can read, change or forge one.
- **No replays:** every datagram is numbered; one seen before, or too old, is dropped.
- **Limits before work:** datagram size, message rate and connection attempts are bounded before anything is
  decrypted or allocated.
- **Malformed input never crashes the server:** every field read from the network is bounds-checked, in a language
  (Rust) where a mistake there is an error and not memory corruption.

Not done yet, and needed before a public server: proving the server is the one the player chose (its key pinned
through the server list), bans that survive a new address or a new identity (a player's identity, a key its game
proves at the connection, tells who comes back; making a new one is free), and limits on connection attempts per address.

## What reaches the client's machine

A server sends scripts and files to the player. A hostile server is as real a threat as a hostile player.

- Client scripts run in a sandbox: no files outside the server's own folder, no processes, no network except through
  the API's calls, with limits on memory and time.
- Files a server sends are data (models, textures, sounds), never native code.
- What a client script may do is listed by the API, and anything sensitive (screenshots, the clipboard, opening a
  link) asks the player.

## The launcher, the directory, and what gets installed

The launcher installs a program on a player's machine and starts it: that is the most anybody could ask of us,
so it is what is guarded hardest (mp/launcher/core, tested in its `tests/launcher.rs`).

- **What is installed is what the release key signed, and nothing else.** A release's manifest names each
  archive's size and SHA-256 and is signed (ed25519); the launcher holds the public half. The signature is checked
  before anything is downloaded, the archive's size as it comes (one byte more than was said ends the download) and
  its hash after. Where the files are, who serves them and what is on the wire in between don't enter into it.
- **Never backwards.** A release that isn't newer than what is installed isn't an update: an old signed release
  can't be served again to bring back a hole that was closed.
- **The directory decides nothing.** It says which address to go to; the connection to that server is the game's
  own, with its own handshake and encryption, and the server still checks everything a player sends. A directory
  that lied could send players to the wrong server, which could then do to them what any server can: see
  [What reaches the client's machine](#what-reaches-the-clients-machine).
- **What the directory shows is somebody's text.** Titles, lines, descriptions, tags and authors are bounded and
  have no control characters, and the launcher's page puts every one of them through an escape before it is shown:
  a game called `<img onerror=…>` is shown as those letters (checked with such a game). A picture is a PNG or a
  JPEG by its first bytes and of a bounded size, served back with its own type.
- **A game is its key's.** The directory keeps the key's hash; changing, picturing, removing and announcing a game
  take the key, and each is refused without it (mp/directory/tests). A key that leaks lets somebody announce a
  server as that game: the maker removes the game and makes it again.
- **Known gaps**: the directory is told an address and a count and believes them once the key holds, so a maker
  can inflate their own game's players or point it at an address that isn't theirs (players' launchers would try to
  reach it: a few datagrams each); the release key is one key in one file, with no second signature and no way to
  retire it but a new launcher; the launcher's page allows any content security policy (it loads nothing but its
  own files and the directory's pictures, but nothing enforces that).

## How it's kept honest

- The load bots have a hostile mode: they send what a cheat would (teleports, speed, impossible hits, floods,
  malformed and replayed datagrams) and the test fails if the server accepts any of it or slows down.
- The decoding code is fuzzed.
- Every refusal is logged with what was claimed and what was allowed, so a rule that's too strict or too loose shows
  in the numbers.

## When a sample was sent

A sample is dated by the clock its datagram carries, which is the client's word. The server takes it for no
older than `max_sample_age_ms` (500) and never later than now, so a client that lies about it moves where the
others see it by half a second of its own movement at most. The speed check doesn't use that date: it still
measures between the moments two samples arrived. A sample dated before the last one accepted from the same
sender was overtaken on the way and is left out.
