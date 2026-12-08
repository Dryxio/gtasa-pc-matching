// Written by tools/generate.mjs from mp/schema/api.json: don't edit it, edit the schema.

/** What the server tells a gamemode. */
export interface Events {
  /** The gamemode's program has started (or started again) and the server knows it: the players already there. */
  start: {
    /** the network protocol's version */
    protocol: number;
    /** who is connected */
    players: { id: number; name: string; identity: string; skin: number; alive: boolean }[];
  };
  /** A player connected. Its identity is who it is from one connection to the next, whatever name it takes: 32 letters the server has checked its game holds the key of, the same on every server; empty for a client that has none (a bot). */
  playerJoin: {
    player: number;
    name: string;
    identity: string;
  };
  /** A player is gone: it left, timed out or was kicked. */
  playerLeave: {
    player: number;
    reason: string;
  };
  /** A player was put in the world: when it joined, and each time it comes back from dying. */
  playerSpawn: {
    player: number;
  };
  /** A player died. killer is 0 when nobody did it; weapon is the game's number for what did (51: a blast, 54: a fall, 0: unknown). */
  playerDeath: {
    player: number;
    killer: number;
    weapon: number;
  };
  /** A player said a line in the chat (already shown to everybody). */
  playerChat: {
    player: number;
    text: string;
  };
  /** A player wrote a line that starts with a slash: the line without the slash. Nobody else saw it. */
  playerCommand: {
    player: number;
    line: string;
  };
  /** A player's way went through a place it was waited for at (the watch call): the watch's number, and when on the server's clock, in milliseconds, to a fraction (between the two samples of the player's that the place lies between). The watch is over. */
  playerReached: {
    player: number;
    id: number;
    time: number;
  };
  /** One of the gamemode's display scripts, in a player's game, says something to the gamemode (sao.send(name, data)): a click, a choice in a menu. It is the player's word and nothing more: a modified game can say anything, so the gamemode checks it as it checks a command. Twenty a second for a player at most, 1000 bytes of JSON each. */
  playerSignal: {
    player: number;
    name: string;
    data: unknown;
  };
  /** Where the players are, ten times a second. Each entry is [id, x, y, z, heading, health, armour, weapon, vehicle (0: on foot), alive (0 or 1), action (what it is at: setPose's numbers)]. */
  state: {
    /** the server's clock, in milliseconds */
    time: number;
    players: number[][];
    /** the vehicles that have a driver: [id, driver, health (1000 new, it burns under 250), flags (1 wrecked, 128 in water), up (1 on its wheels, 0 on its side, -1 on its roof), speed in metres a second] */
    vehicles: number[][];
  };
}

/** What a gamemode asks of the server. */
export interface Calls {
  /** The first thing a gamemode's program says; answered with the start event. */
  hello: {
  };
  /** A line for the server's log. */
  log: {
    text: string;
  };
  /** A line in the chat that is nobody's (the server's voice), to one player or, with no player, to everybody. */
  message: {
    player?: number;
    text: string;
  };
  /** Gives a weapon, by the game's number, with its rounds (500 when left out), in place of what the player had of it. */
  giveWeapon: {
    player: number;
    weapon: number;
    rounds?: number;
  };
  /** Takes every weapon from the player. */
  removeWeapons: {
    player: number;
  };
  /** The player's health, 0 to 100; 0 kills it. */
  setHealth: {
    player: number;
    amount: number;
  };
  /** The player's armour, 0 to 100. */
  setArmour: {
    player: number;
    amount: number;
  };
  /** Kills the player; nobody is credited. */
  kill: {
    player: number;
  };
  /** Puts a player back in the world now, alive and whole, as a respawn does: where it is told, else at the server's next spawn point, else where it was. A dead player doesn't wait for its respawn; a living one starts again. */
  spawn: {
    player: number;
    position?: [number, number, number];
    heading?: number;
  };
  /** Puts a living player somewhere, on foot, facing heading (radians, 0 is north, counter-clockwise). */
  place: {
    player: number;
    position: [number, number, number];
    heading?: number;
  };
  /** What the player is at until told otherwise or until it ends it: one of the actions (0 none, 1 jetpack, 2 hands up, 3 cuffed, 4 phone, 5 sit, 6 smoke, 7 beer, 8 wine, 9 sprunk, 10 to 13 dances, 14 carry, 15 piss), or an animation of the game's by its file (library) and its own name. All left out: whatever it was at ends. */
  setPose: {
    player: number;
    action?: number;
    library?: string;
    name?: string;
    loop?: boolean;
    /** holds its last frame */
    freeze?: boolean;
    /** the animation moves the body */
    moves?: boolean;
    /** the legs stay free */
    upperBody?: boolean;
  };
  /** What the player looks like: one of the game's ped models (0 is the story's player). */
  setSkin: {
    player: number;
    skin: number;
  };
  /** The world's time of day, for everybody. */
  setClock: {
    hour: number;
    minute?: number;
  };
  /** The world's weather, for everybody, as the game numbers them (1 sunny, 8 storm, 9 fog, 16 rain, 19 sandstorm). */
  setWeather: {
    weather: number;
  };
  /** Removes the player from the server. */
  kick: {
    player: number;
    reason?: string;
  };
  /** How players are put in the world from now on: where (each place in turn), with which weapons and armour, and how long after dying. */
  configure: {
    spawnPoints?: { position: [number, number, number]; heading?: number }[];
    loadout?: { weapon: number; rounds?: number }[];
    armour?: number;
    respawnMs?: number;
  };
  /** Puts the player in a world: it sees, and is seen by, the players and vehicles of the same world only. Everybody starts in world 0. The vehicle it drives goes with it, and its passengers. */
  setWorld: {
    player: number;
    world: number;
  };
  /** Gives a living player a vehicle of that model (the game's number, 400 to 611) at position (where it is, if none), facing heading, sat at its wheel, in place of the one it was last given so. Model 0 takes that one away and leaves the player on foot. */
  mount: {
    player: number;
    model: number;
    position?: [number, number, number];
    heading?: number;
    /** its two colours, as the game numbers a car's colours (0 black, 1 white, 3 red, 6 yellow, 7 blue) */
    colours?: number[];
  };
  /** Holds the player, and the vehicle it drives, where it is (on true, the default), or lets it go afterMs from now (on false). Answers with the moment on the server's clock, in milliseconds: every game lets go at that moment, whatever its ping. */
  hold: {
    player: number;
    on?: boolean;
    afterMs?: number;
  };
  /** Waits for the player at a place: playerReached is told once, when its way goes within radius of position. id (0 to 255) is the gamemode's number for it; a watch with a number already used takes its place. 16 at most for a player. */
  watch: {
    player: number;
    id: number;
    position: [number, number, number];
    radius: number;
  };
  /** No longer waits for the player at that place, or at any when no id is given. */
  unwatch: {
    player: number;
    id?: number;
  };
  /** Shows the player, and nobody else, a mark in the world and on its map, by a number of the gamemode's (0 to 255): kind 1 a checkpoint whose arrow points toward the next place, 2 the last checkpoint, 0 takes the mark away. size is how wide it is (6 if none). */
  mark: {
    player: number;
    id: number;
    kind: number;
    position?: [number, number, number];
    toward?: [number, number, number];
    size?: number;
  };
  /** Gives every player's game a display script, by name: JavaScript that the game runs in a sandbox, where it can draw on the screen and read (the player's place, the server's clock, what the gamemode tells it) and can change nothing. A script of the same name takes its place. Players that join later get it too. 256 kB at most. With base64, the source is an image instead (its bytes in base64: the letters SAOI, its width and its height as two bytes each, low first, then its pixels as red, green, blue, alpha), which the scripts draw by that name. */
  script: {
    name: string;
    source: string;
    base64?: boolean;
  };
  /** Starts recording a player's drive in the vehicle the server gave it (on true, the default), or ends it (on false) and answers with the recording as text: where the vehicle was, twenty times a second, its times counted from since on the server's clock (ms; what came before is left out). A quarter of an hour at most. What the ghost call shows. */
  record: {
    player: number;
    on?: boolean;
    since?: number;
  };
  /** Locks a vehicle's doors (by the server's id for it, as a player's `vehicle`), or unlocks them. Locked, nobody gets a seat in it, by the door or by pulling somebody out, but `except`; those in it stay and can get out. Nothing locks a vehicle unless the gamemode does. */
  lockVehicle: {
    vehicle: number;
    locked?: boolean;
    except?: number;
  };
  /** Shows a player, and nobody else, a ghost by a number of the gamemode's (0 to 255): a vehicle of that model that nothing touches, driven as a recording says (the record call's text), the recording's time 0 being startAt on the server's clock (ms). It fades when the player is close. With no recording, the ghost of that number goes. */
  ghost: {
    player: number;
    id: number;
    model?: number;
    recording?: string;
    startAt?: number;
  };
  /** What a player can do: get out of the vehicle it is in (exitVehicle), get into one (enterVehicle), fire, hit or throw, from a vehicle too (fire: the server refuses its hits as well), aim a weapon (aim), take another weapon in hand (switchWeapon). All true unless said; each call says them all anew. Its game no longer takes the key; a modified game could still do it, which the gamemode sees in the player's state (its vehicle). */
  setControls: {
    player: number;
    exitVehicle?: boolean;
    enterVehicle?: boolean;
    fire?: boolean;
    aim?: boolean;
    switchWeapon?: boolean;
  };
  /** What a player bumps into: the other players on foot when it is on foot too (players), the other players' vehicles, and they its own (vehicles). Both true unless said; each call says them all anew. Two players go through each other when either of the two has it off, and every game is told, so that all of them have the two the same way. The world, the game's own people and traffic, and vehicles nobody drives are always solid. */
  setCollisions: {
    player: number;
    players?: boolean;
    vehicles?: boolean;
  };
  /** How vehicles handle. With a model and no player: the vehicles of that model in every game, and in the games of those who join later. With a player: the vehicle that player drives, whatever its model, on top of its model's. handling holds what differs from the game's own handling.cfg, by its columns' names and in its units (mass, turnMass, dragCoeff, centerOfMass [x, y, z], percentSubmerged, tractionMultiplier, tractionLoss, tractionBias, numberOfGears, maxVelocity, engineAcceleration, engineInertia, driveType, engineType, brakeDeceleration, brakeBias, abs, steeringLock, suspensionForceLevel, suspensionDamping, suspensionHighSpeedDamping, suspensionUpperLimit, suspensionLowerLimit, suspensionFrontRearBias, suspensionAntiDiveMultiplier, seatOffsetDistance, collisionDamageMultiplier, monetary, modelFlags, handlingFlags, headLight, tailLight, animGroup, and the lines of bikes, of what flies and of boats under bike, flying and boat). Under scale, the same names with a number each: what the vehicle has is multiplied by it (0.01 to 100), after what is set. None gives the game's own back. */
  setHandling: {
    player?: number;
    model?: number;
    handling?: unknown;
  };
  /** Where a player's game looks from. position and lookAt: from there, at that place. position and watch: from there, turning to keep that player in sight. follow: behind that player, as the game follows its own. shake: shakes where it is, that hard. None of them: the game's own camera again. fov is its angle in degrees (the game's own if none), ms how long it takes to get there from where it looks now (at once if none). */
  camera: {
    player: number;
    position?: [number, number, number];
    lookAt?: [number, number, number];
    watch?: number;
    follow?: number;
    shake?: number;
    fov?: number;
    ms?: number;
  };
  /** A player's screen goes to a colour (out true, the default; black if no colour) or comes back from it (out false), in ms (1000 if none). */
  fade: {
    player: number;
    out?: boolean;
    ms?: number;
    colour?: number[];
  };
  /** Shows the player, and nobody else, somebody of the gamemode's standing there, by a number of the gamemode's (0 to 255): a ped of that model that doesn't move, isn't hurt and isn't synchronised. Players go through it unless solid. No model takes it away. */
  actor: {
    player: number;
    id: number;
    model?: number;
    position?: [number, number, number];
    heading?: number;
    solid?: boolean;
  };
  /** Whether a player's game (everybody's, and that of those who join later, with no player) makes its own people on foot (peds) and its own traffic and parked cars (vehicles): both true unless said. The ones it has go when it no longer makes them. Players, and the vehicles the server knows, are never touched. */
  setPopulation: {
    player?: number;
    peds?: boolean;
    vehicles?: boolean;
  };
  /** Tells a player's display scripts (everybody's, with no player) something by name, with any data that fits in 1000 bytes of JSON: the scripts' sao.on(name, ...) handlers get it. */
  tell: {
    player?: number;
    name: string;
    data?: unknown;
  };
}
