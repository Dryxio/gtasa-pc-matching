// Written by tools/generate.mjs from mp/schema/api.json: don't edit it, edit the schema.

/** What the server tells a gamemode. */
export interface Events {
  /** The gamemode's program has started (or started again) and the server knows it: the players already there. */
  start: {
    /** the network protocol's version */
    protocol: number;
    /** who is connected */
    players: { id: number; name: string; skin: number; alive: boolean }[];
  };
  /** A player connected. */
  playerJoin: {
    player: number;
    name: string;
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
  /** Where the players are, ten times a second. Each entry is [id, x, y, z, heading, health, armour, weapon, vehicle (0: on foot), alive (0 or 1), action (what it is at: setPose's numbers)]. */
  state: {
    /** the server's clock, in milliseconds */
    time: number;
    players: number[][];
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
}
