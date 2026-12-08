// The gamemode's side of San Andreas Online: import `server` and write what the mode does.
//
//   import { server, Weapon } from "../../sdk/src/index.ts";
//   server.on("playerSpawn", (player) => player.giveWeapon(Weapon.M4));
//   server.command("heal", (player) => { player.setHealth(100); return "healed"; }, "full health");
//
// A gamemode is a program of its own that the server runs (Node, TypeScript as it is). The server tells it what
// happens and it asks the server to do things; every ask is checked by the server, and one it refuses comes back
// as an error that says why (logged, and thrown to whoever awaited it). Nothing here can block the server.
//
// Erasable TypeScript only (no enum, no namespace, no parameter properties): Node runs these files directly.

import { readFileSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import { basename } from "node:path";
import { fileURLToPath } from "node:url";
import { inflateSync } from "node:zlib";
import { createInterface } from "node:readline";
import type { Calls, Events } from "./protocol.ts";

export type { Calls, Events } from "./protocol.ts";
export type Vec3 = [number, number, number];

/** The game's numbers for the weapons the server knows. */
export const Weapon = {
  Fists: 0, BrassKnuckles: 1, GolfClub: 2, Nightstick: 3, Knife: 4, Bat: 5, Shovel: 6, PoolCue: 7, Katana: 8,
  Chainsaw: 9, Flowers: 14, Cane: 15, Grenade: 16, Molotov: 18, Pistol: 22, SilencedPistol: 23, DesertEagle: 24,
  Shotgun: 25, SawnOff: 26, CombatShotgun: 27, Uzi: 28, MP5: 29, AK47: 30, M4: 31, Tec9: 32, Rifle: 33,
  Sniper: 34, RocketLauncher: 35, HeatSeeker: 36, Minigun: 38, Satchel: 39, Parachute: 46,
} as const;

/** The kinds of marks a player can be shown (`player.mark`). */
export const Mark = { None: 0, Checkpoint: 1, Finish: 2 } as const;

/** What a player can be put at (SA-MP's special actions). */
export const Action = {
  None: 0, Jetpack: 1, HandsUp: 2, Cuffed: 3, Phone: 4, Sit: 5, Smoke: 6, Beer: 7, Wine: 8, Sprunk: 9,
  Dance1: 10, Dance2: 11, Dance3: 12, Dance4: 13, Carry: 14, Piss: 15,
} as const;

export interface AnimationOptions {
  /** goes round until stopped */
  loop?: boolean;
  /** holds its last frame until stopped */
  freeze?: boolean;
  /** the animation moves the body */
  moves?: boolean;
  /** only the upper body: the legs stay free to walk */
  upperBody?: boolean;
}

export class Player {
  readonly id: number;
  name: string;
  /**
   * Who it is, from one connection to the next and whatever name it takes: what to keep a player's things under
   * (an account, a rating, a ban). 32 letters, the same on every server, which the server has checked its game
   * holds the key of: nobody else can come as it. Empty for a client that has none (a bot).
   */
  identity = "";
  skin = 0;
  alive = true;
  /** false once it has left: asks about it are refused by the server from then on */
  connected = true;
  /** where it is, refreshed ten times a second */
  position: Vec3 = [0, 0, 0];
  /** radians, 0 is north, counter-clockwise */
  heading = 0;
  health = 100;
  armour = 0;
  /** the weapon in its hands, by the game's number */
  weapon = 0;
  /** the vehicle it is in, by the server's id; 0 on foot */
  vehicle = 0;
  /**
   * The vehicle it drives, as its game says it ten times a second: its health (1000 new, it burns under 250), how
   * upright it stands (1 on its wheels, 0 on its side, -1 on its roof), its speed in metres a second, whether it
   * is in water or wrecked. Undefined when it drives none.
   */
  car: { id: number; health: number; up: number; speed: number; inWater: boolean; wrecked: boolean } | undefined;
  /** what it is at, one of `Action` (it can end one by itself) */
  action = 0;
  /** the world it is in: it sees, and is seen by, those of the same one only */
  world = 0;
  /** the gamemode's own notes about this player */
  data: Record<string, unknown> = {};

  constructor(id: number, name: string) {
    this.id = id;
    this.name = name;
  }

  /** A line in this player's chat, in the server's voice. */
  message(text: string) {
    return call("message", { player: this.id, text });
  }
  giveWeapon(weapon: number, rounds?: number) {
    return call("giveWeapon", { player: this.id, weapon, rounds });
  }
  removeWeapons() {
    return call("removeWeapons", { player: this.id });
  }
  /** 0 to 100; 0 kills. */
  setHealth(amount: number) {
    return call("setHealth", { player: this.id, amount });
  }
  setArmour(amount: number) {
    return call("setArmour", { player: this.id, amount });
  }
  kill() {
    return call("kill", { player: this.id });
  }
  /** Back in the world now, alive and whole: at `position`, else as a respawn would. A dead player doesn't wait. */
  spawn(position?: Vec3, heading?: number) {
    return call("spawn", { player: this.id, position, heading });
  }
  /** Puts it somewhere, on foot. */
  place(position: Vec3, heading?: number) {
    return call("place", { player: this.id, position, heading });
  }
  /** One of `Action`; `Action.None` ends what it was at. */
  setAction(action: number) {
    return call("setPose", { player: this.id, action });
  }
  /** Any animation of the game's, by its file's name and its own: `playAnimation("DANCING", "dnce_M_b", { loop: true })`. */
  playAnimation(library: string, name: string, options: AnimationOptions = {}) {
    return call("setPose", { player: this.id, library, name, ...options });
  }
  /** Ends the action or animation it was put at. */
  stopPose() {
    return call("setPose", { player: this.id });
  }
  setSkin(skin: number) {
    return call("setSkin", { player: this.id, skin });
  }
  kick(reason?: string) {
    return call("kick", { player: this.id, reason });
  }
  /** Puts it in a world of its own choice: 0 is everybody's. The vehicle it drives goes with it. */
  setWorld(world: number) {
    this.world = world;
    return call("setWorld", { player: this.id, world });
  }
  /** Gives it a vehicle (the game's model number) there, at its wheel, in place of the one it was last given. */
  mount(model: number, position?: Vec3, heading?: number, colours?: [number, number]) {
    return call("mount", { player: this.id, model, position, heading, colours });
  }
  /** Takes away the vehicle it was given: it is on foot. */
  dismount() {
    return call("mount", { player: this.id, model: 0 });
  }
  /** Holds it, and the vehicle it drives, where it is. */
  hold() {
    return call("hold", { player: this.id, on: true });
  }
  /**
   * Lets it go `afterMs` from now. Gives the moment on the server's clock (ms): its game lets go at that very
   * moment, whatever its ping, and `playerReached`'s times are on the same clock.
   */
  release(afterMs = 0): Promise<number> {
    return call("hold", { player: this.id, on: false, afterMs }) as Promise<number>;
  }
  /** Waits for it at a place: `playerReached` is told once, with `id`, when its way goes within `radius` of it. */
  watch(id: number, position: Vec3, radius: number) {
    return call("watch", { player: this.id, id, position, radius });
  }
  /** No longer waits for it at that place (at any, with no id). */
  unwatch(id?: number) {
    return call("unwatch", { player: this.id, id });
  }
  /** Shows it a checkpoint (`Mark.Checkpoint`, its arrow `toward` the next; `Mark.Finish`), by a number of yours. */
  mark(id: number, kind: number, position: Vec3, toward?: Vec3, size?: number) {
    return call("mark", { player: this.id, id, kind, position, toward, size });
  }
  /** Takes a mark away. */
  unmark(id: number) {
    return call("mark", { player: this.id, id, kind: 0 });
  }
  /** Tells this player's display scripts something: their `sao.on(name, ...)` handlers get `data` (JSON, 1000 bytes). */
  tell(name: string, data?: unknown) {
    return call("tell", { player: this.id, name, data });
  }
  /**
   * Whether its game makes its own people on foot and its own traffic and parked cars (both, unless said): the
   * ones it has go. `player.setPopulation({ peds: false, vehicles: false })` leaves it an empty town.
   */
  setPopulation(population: { peds?: boolean; vehicles?: boolean }) {
    return call("setPopulation", { player: this.id, ...population });
  }
  /** Starts recording its drive in the vehicle it was given: `stopRecording` gives the recording. */
  record() {
    return call("record", { player: this.id, on: true });
  }
  /**
   * Ends the recording and gives it as text (to keep, and to show with `showGhost`): where the vehicle was, twenty
   * times a second, its times counted from `since` on the server's clock (a run's start).
   */
  stopRecording(since = 0): Promise<string> {
    return call("record", { player: this.id, on: false, since: Math.round(since) }) as Promise<string>;
  }
  /**
   * Shows it, and nobody else, a ghost by a number of yours: a vehicle of that model that nothing touches, driven
   * as the recording says, the recording's time 0 being `startAt` on the server's clock.
   */
  showGhost(id: number, model: number, recording: string, startAt: number) {
    return call("ghost", { player: this.id, id, model, recording, startAt: Math.round(startAt) });
  }
  /** Takes a ghost away. */
  hideGhost(id: number) {
    return call("ghost", { player: this.id, id });
  }
  /**
   * What it can do: get out of the vehicle it is in, get into one (both, unless said; each call says them all).
   * `player.setControls({ exitVehicle: false })` keeps it at the wheel.
   */
  setControls(controls: {
    exitVehicle?: boolean;
    enterVehicle?: boolean;
    fire?: boolean;
    aim?: boolean;
    switchWeapon?: boolean;
  }) {
    return call("setControls", { player: this.id, ...controls });
  }
  /**
   * What it bumps into: the other players on foot (`players`), the other players' vehicles and they its own
   * (`vehicles`); both, unless said, and each call says them all. Two players go through each other when either
   * has it off, the same way in every game. `player.setCollisions({ players: false })` for a lobby,
   * `{ vehicles: false }` for a race where nobody is pushed off the road.
   */
  setCollisions(collisions: { players?: boolean; vehicles?: boolean }) {
    return call("setCollisions", { player: this.id, ...collisions });
  }
  /**
   * Shows it, and nobody else, somebody of yours standing there (a ped's model, a heading in radians), by a number
   * of yours: it doesn't move and isn't hurt; players go through it unless `solid`.
   */
  showActor(id: number, model: number, position: Vec3, heading = 0, options: { solid?: boolean } = {}) {
    return call("actor", { player: this.id, id, model, position, heading, solid: options.solid });
  }
  /** Takes an actor away. */
  hideActor(id: number) {
    return call("actor", { player: this.id, id });
  }
  /**
   * How the vehicle it drives handles, whatever its model, on top of what `server.setHandling` gave the model:
   * `player.setHandling({ scale: { engineAcceleration: 1.07, maxVelocity: 1.04 } })`. It goes with the player
   * from one vehicle to the next; `null` takes it away.
   */
  setHandling(handling: Handling | null) {
    return call("setHandling", { player: this.id, handling: handling ?? undefined });
  }
  /**
   * Where its game looks from. `{ position, lookAt }`: from a place, at a place. `{ position, watch }`: from a
   * place, turning to keep a player in sight. `{ follow }`: behind a player, as the game follows its own. `fov` is
   * the angle in degrees (alone, it changes the game's own camera's); `ms` how long the move from where it looks
   * now takes, a cut if none.
   */
  setCamera(camera: {
    position?: Vec3;
    lookAt?: Vec3;
    watch?: Player | number;
    follow?: Player | number;
    fov?: number;
    ms?: number;
  }) {
    const id = (who?: Player | number) => (who instanceof Player ? who.id : who);
    return call("camera", { player: this.id, ...camera, watch: id(camera.watch), follow: id(camera.follow) });
  }
  /** The game's own camera again (over `ms`, a cut if none). */
  resetCamera(ms?: number) {
    return call("camera", { player: this.id, ms });
  }
  /** Shakes its camera where it is: 0.1 is a nudge, 1 an explosion next to it. */
  shakeCamera(strength = 0.3) {
    return call("camera", { player: this.id, shake: strength });
  }
  /**
   * Its screen goes to a colour (`out`, black unless `colour: [r, g, b]`) or comes back from it, over `ms`
   * (a second if none). It stays there until told to come back.
   */
  fadeCamera(out: boolean, ms?: number, colour?: [number, number, number]) {
    return call("fade", { player: this.id, out, ms, colour });
  }
  /** Metres to another player or to a place. */
  distanceTo(other: Player | Vec3): number {
    const [x, y, z] = other instanceof Player ? other.position : other;
    return Math.hypot(this.position[0] - x, this.position[1] - y, this.position[2] - z);
  }
}

/** The numbers of a handling.cfg line that can be multiplied. */
type HandlingNumbers = {
  mass?: number;
  turnMass?: number;
  dragCoeff?: number;
  centerOfMass?: Vec3;
  tractionMultiplier?: number;
  tractionLoss?: number;
  tractionBias?: number;
  /** km/h */
  maxVelocity?: number;
  engineAcceleration?: number;
  engineInertia?: number;
  brakeDeceleration?: number;
  brakeBias?: number;
  /** degrees */
  steeringLock?: number;
  suspensionForceLevel?: number;
  suspensionDamping?: number;
  suspensionHighSpeedDamping?: number;
  suspensionUpperLimit?: number;
  suspensionLowerLimit?: number;
  suspensionFrontRearBias?: number;
  suspensionAntiDiveMultiplier?: number;
  seatOffsetDistance?: number;
  collisionDamageMultiplier?: number;
  /** Motorbikes' and bicycles' own line. */
  bike?: {
    leanForwardCOM?: number;
    leanForwardForce?: number;
    leanBackCOM?: number;
    leanBackForce?: number;
    maxLean?: number;
    fullAnimLean?: number;
    desLean?: number;
    speedSteer?: number;
    slipSteer?: number;
    noPlayerCOMz?: number;
    wheelieAngle?: number;
    stoppieAngle?: number;
    wheelieSteer?: number;
    wheelieStabMult?: number;
    stoppieStabMult?: number;
  };
  /** Planes' and helicopters' own line. */
  flying?: {
    thrust?: number;
    thrustFallOff?: number;
    yaw?: number;
    yawStab?: number;
    sideSlip?: number;
    roll?: number;
    rollStab?: number;
    pitch?: number;
    pitchStab?: number;
    formLift?: number;
    attackLift?: number;
    gearUpResistance?: number;
    gearDownLift?: number;
    wind?: number;
    moveResistance?: number;
    turnResistance?: Vec3;
    speedResistance?: Vec3;
  };
  /** Boats' own line. */
  boat?: {
    thrustY?: number;
    thrustZ?: number;
    thrustAppZ?: number;
    aquaplaneForce?: number;
    aquaplaneLimit?: number;
    aquaplaneOffset?: number;
    waveAudioMult?: number;
    lookBehindCamHeight?: number;
    moveResistance?: Vec3;
    turnResistance?: Vec3;
  };
};

/**
 * How a vehicle handles: what differs from the game's own, by handling.cfg's columns and in its units. Under
 * `scale`, the same names with a number that multiplies what the vehicle has (`scale: { maxVelocity: 1.1 }` is ten
 * percent faster, whatever the vehicle).
 */
export type Handling = HandlingNumbers & {
  percentSubmerged?: number;
  numberOfGears?: 1 | 2 | 3 | 4 | 5;
  /** Front, rear or four wheel drive. */
  driveType?: "F" | "R" | "4";
  /** Petrol, diesel or electric. */
  engineType?: "P" | "D" | "E";
  abs?: boolean;
  monetary?: number;
  /** handling.cfg's model flags and handling flags, as numbers (0x... in the file). */
  modelFlags?: number;
  handlingFlags?: number;
  headLight?: number;
  tailLight?: number;
  animGroup?: number;
  scale?: HandlingNumbers;
};

/** What a command's handler may give back: a line for the player that gave it, or nothing. */
type Answer = string | void | Promise<string | void>;
type CommandHandler = (player: Player, args: string[], line: string) => Answer;

interface Handlers {
  /** the gamemode's program is in: the players already there are in `server.players` */
  start: () => void;
  playerJoin: (player: Player) => void;
  playerLeave: (player: Player, reason: string) => void;
  /** put in the world: when it joined, and each time it comes back from dying */
  playerSpawn: (player: Player) => void;
  /** killer is undefined when nobody did it; weapon is the game's number for what did */
  playerDeath: (player: Player, killer: Player | undefined, weapon: number) => void;
  /** a line of chat, already shown to everybody */
  playerChat: (player: Player, text: string) => void;
  /** its way went through a place it was waited for at (`player.watch`): the watch's id, when on the server's clock (ms) */
  playerReached: (player: Player, id: number, time: number) => void;
  /** ten times a second, once every player's place is refreshed; `time` is the server's clock in milliseconds */
  tick: (time: number) => void;
}

class Server {
  /** Everybody connected, by id. */
  readonly players = new Map<number, Player>();
  /** the server's clock, in milliseconds, as of the last tick */
  time = 0;
  private handlers: { [K in keyof Handlers]?: Handlers[K][] } = {};
  private commands = new Map<string, { handler: CommandHandler; help: string; names: string[] }>();
  private signals = new Map<string, (player: Player, data: any) => void>();

  /** Runs `handler` each time `event` happens. */
  on<K extends keyof Handlers>(event: K, handler: Handlers[K]) {
    (this.handlers[event] ??= [] as Handlers[K][]).push(handler);
  }

  /**
   * A chat command: `/name args…`. Several names are the same command. What the handler returns is said to the
   * player that gave it. `help` is its line in `/help`.
   */
  command(names: string | string[], handler: CommandHandler, help = "") {
    const list = (Array.isArray(names) ? names : [names]).map((name) => name.toLowerCase());
    for (const name of list) this.commands.set(name, { handler, help, names: list });
  }

  /**
   * What a display script says to the gamemode with `sao.send(name, data)`: a click, a choice in a menu. It is the
   * player's word and nothing more (a modified game says what it likes): check it as you check a command.
   */
  onSignal(name: string, handler: (player: Player, data: any) => void) {
    this.signals.set(name, handler);
  }
  /** @internal */
  runSignal(player: Player, name: string, data: unknown) {
    try {
      this.signals.get(name)?.(player, data);
    } catch (error) {
      console.error(`gamemode: signal ${name}:`, error);
    }
  }

  /**
   * Gives every player's game a display script: a file of JavaScript or TypeScript (its types are taken out) that
   * the game runs in a sandbox. It draws with `sao` (see mp/sdk/src/display.d.ts) and can change nothing.
   * `server.addDisplayScript(new URL("./hud.ts", import.meta.url))`
   */
  addDisplayScript(file: URL | string) {
    const path = file instanceof URL ? fileURLToPath(file) : file;
    let source = readFileSync(path, "utf8");
    if (path.endsWith(".ts")) source = stripTypeScriptTypes(source);
    return call("script", { name: basename(path).replace(/\.[a-z]+$/, ""), source });
  }
  /**
   * Gives every player's game an image, which the display scripts draw by its name (`sao.image(name, ...)`): a PNG
   * file (8 bits a channel, with or without transparency), made `width` pixels wide if given. Its pixels are sent as
   * they are, so 256 kB at most: 250 by 250, or 400 by 160.
   */
  addDisplayImage(name: string, file: URL | string, width?: number) {
    const image = readPng(readFileSync(file instanceof URL ? fileURLToPath(file) : file));
    const small = width && width < image.width ? shrink(image, width) : image;
    const head = Buffer.alloc(8);
    head.write("SAOI");
    head.writeUInt16LE(small.width, 4);
    head.writeUInt16LE(small.height, 6);
    return call("script", { name, source: Buffer.concat([head, small.pixels]).toString("base64"), base64: true });
  }
  /** Tells everybody's display scripts something. */
  tell(name: string, data?: unknown) {
    return call("tell", { name, data });
  }
  /** A line in everybody's chat, in the server's voice. */
  broadcast(text: string) {
    return call("message", { text });
  }
  /**
   * Whether the games make their own people on foot and their own traffic and parked cars (both, unless said),
   * for everybody and for those who join later.
   */
  setPopulation(population: { peds?: boolean; vehicles?: boolean }) {
    return call("setPopulation", population);
  }
  /**
   * How every vehicle of a model handles, in every game and for those who join later: what differs from the game's
   * own handling.cfg. `server.setHandling(411, { mass: 1200, driveType: "4", scale: { maxVelocity: 1.2 } })`;
   * `null` gives the game's own back.
   */
  setHandling(model: number, handling: Handling | null) {
    return call("setHandling", { model, handling: handling ?? undefined });
  }
  /**
   * Locks a vehicle's doors, or unlocks them (`locked: false`): the vehicle by the server's id, as `player.vehicle`.
   * Locked, nobody gets a seat in it, by the door or by pulling somebody out, but `except`; those in it stay, and
   * can get out. `server.setVehicleLocked(player.vehicle, true, player)` is a car only its driver gets back into.
   * Nothing locks a vehicle unless the gamemode does: which key, and whose car, are the gamemode's to say.
   */
  setVehicleLocked(vehicle: number, locked = true, except?: Player) {
    return call("lockVehicle", { vehicle, locked, except: except?.id });
  }
  /** The world's time of day, for everybody. */
  setClock(hour: number, minute = 0) {
    return call("setClock", { hour, minute });
  }
  /** The world's weather, as the game numbers them (1 sunny, 8 storm, 9 fog, 16 rain, 19 sandstorm). */
  setWeather(weather: number) {
    return call("setWeather", { weather });
  }
  /** How players are put in the world from now on. */
  configure(options: Calls["configure"]) {
    return call("configure", options);
  }
  /** A line in the server's log. */
  log(...parts: unknown[]) {
    console.error("gamemode:", ...parts);
  }
  /** The first connected player whose name starts with `prefix`, whatever the case. */
  findPlayer(prefix: string): Player | undefined {
    const wanted = prefix.toLowerCase();
    for (const player of this.players.values()) if (player.name.toLowerCase().startsWith(wanted)) return player;
    return undefined;
  }

  /** @internal */
  emit<K extends keyof Handlers>(event: K, ...args: Parameters<Handlers[K]>) {
    for (const handler of this.handlers[event] ?? []) {
      guard(`on ${event}`, () => (handler as (...args: unknown[]) => unknown)(...args));
    }
  }

  /** @internal */
  runCommand(player: Player, line: string) {
    const [name = "", ...args] = line.trim().split(/\s+/);
    const command = this.commands.get(name.toLowerCase());
    if (!command) {
      if (name.toLowerCase() === "help" || name === "") {
        const seen = new Set<CommandHandler>();
        const lines: string[] = [];
        for (const entry of this.commands.values()) {
          if (seen.has(entry.handler)) continue;
          seen.add(entry.handler);
          lines.push("/" + entry.names[0] + (entry.help ? ` ${entry.help}` : ""));
        }
        // the chat's lines are short: a few commands on each
        for (let i = 0; i < lines.length; i += 4) player.message(lines.slice(i, i + 4).join("   "));
        return;
      }
      player.message(`no command /${name} (see /help)`);
      return;
    }
    guard(`command /${name}`, async () => {
      const answer = await command.handler(player, args, line);
      if (typeof answer === "string" && answer !== "") player.message(answer);
    }, () => player.message(`/${name} failed (the gamemode's log says why)`));
  }
}

/** The server this gamemode runs on. */
export const server = new Server();

// ---- the line to the server ----

let nextSeq = 1;
const waiting = new Map<number, { name: string; resolve: (value: unknown) => void; reject: (error: Error) => void }>();

function call<K extends keyof Calls>(name: K, fields: Calls[K]): Promise<unknown> {
  const seq = nextSeq++;
  const done = new Promise<unknown>((resolve, reject) => waiting.set(seq, { name, resolve, reject }));
  // a refusal nobody awaited is logged (below), and doesn't end the program
  done.catch(() => {});
  process.stdout.write(JSON.stringify({ call: name, seq, ...fields }) + "\n");
  return done;
}

// A handler that throws, now or later, is the gamemode's bug: logged with where, and the mode goes on.
function guard(what: string, run: () => unknown, failed?: () => void) {
  const report = (error: unknown) => {
    console.error(`gamemode: error in ${what}:`, error);
    failed?.();
  };
  try {
    const result = run();
    if (result instanceof Promise) result.catch(report);
  } catch (error) {
    report(error);
  }
}

function playerOf(id: number): Player | undefined {
  return server.players.get(id);
}

function receive(message: Record<string, unknown>) {
  if ("reply" in message) {
    const asked = waiting.get(message.reply as number);
    if (!asked) return;
    waiting.delete(message.reply as number);
    if (typeof message.error === "string") {
      console.error(`gamemode: the server refused ${asked.name}: ${message.error}`);
      asked.reject(new Error(`${asked.name}: ${message.error}`));
    } else {
      asked.resolve(message.value);
    }
    return;
  }
  switch (message.event as keyof Events) {
    case "start": {
      const event = message as unknown as Events["start"];
      server.players.clear();
      for (const entry of event.players) {
        const player = new Player(entry.id, entry.name);
        player.identity = entry.identity ?? "";
        player.skin = entry.skin;
        player.alive = entry.alive;
        server.players.set(entry.id, player);
      }
      server.emit("start");
      break;
    }
    case "playerJoin": {
      const event = message as unknown as Events["playerJoin"];
      const player = new Player(event.player, event.name);
      player.identity = event.identity ?? "";
      server.players.set(event.player, player);
      server.emit("playerJoin", player);
      break;
    }
    case "playerLeave": {
      const event = message as unknown as Events["playerLeave"];
      const player = playerOf(event.player);
      if (!player) break;
      player.connected = false;
      server.players.delete(event.player);
      server.emit("playerLeave", player, event.reason);
      break;
    }
    case "playerSpawn": {
      const player = playerOf((message as unknown as Events["playerSpawn"]).player);
      if (!player) break;
      player.alive = true;
      server.emit("playerSpawn", player);
      break;
    }
    case "playerDeath": {
      const event = message as unknown as Events["playerDeath"];
      const player = playerOf(event.player);
      if (!player) break;
      player.alive = false;
      player.health = 0;
      server.emit("playerDeath", player, playerOf(event.killer), event.weapon);
      break;
    }
    case "playerChat": {
      const event = message as unknown as Events["playerChat"];
      const player = playerOf(event.player);
      if (player) server.emit("playerChat", player, event.text);
      break;
    }
    case "playerCommand": {
      const event = message as unknown as Events["playerCommand"];
      const player = playerOf(event.player);
      if (player) server.runCommand(player, event.line);
      break;
    }
    case "playerSignal": {
      const event = message as unknown as Events["playerSignal"];
      const player = playerOf(event.player);
      if (player) server.runSignal(player, event.name, event.data);
      break;
    }
    case "playerReached": {
      const event = message as unknown as Events["playerReached"];
      const player = playerOf(event.player);
      if (player) server.emit("playerReached", player, event.id, event.time);
      break;
    }
    case "state": {
      const event = message as unknown as Events["state"];
      const cars = new Map<number, number[]>();
      for (const vehicle of event.vehicles ?? []) cars.set(vehicle[1], vehicle);
      for (const [id, x, y, z, heading, health, armour, weapon, vehicle, alive, action] of event.players) {
        const driven = cars.get(id);
        const driver = playerOf(id);
        if (driver) {
          driver.car = driven && {
            id: driven[0], health: driven[2], up: driven[4], speed: driven[5],
            inWater: (driven[3] & 128) !== 0, wrecked: (driven[3] & 1) !== 0,
          };
        }
        const player = playerOf(id);
        if (!player) continue;
        player.position = [x, y, z];
        player.heading = heading;
        player.health = health;
        player.armour = armour;
        player.weapon = weapon;
        player.vehicle = vehicle;
        player.alive = alive === 1;
        player.action = action;
      }
      server.time = event.time;
      server.emit("tick", event.time);
      break;
    }
  }
}

// The program's output is the line to the server: what the gamemode prints goes to the log instead.
console.log = console.info = console.debug = (...parts: unknown[]) => console.error("gamemode:", ...parts);

createInterface({ input: process.stdin }).on("line", (line) => {
  let message: unknown;
  try {
    message = JSON.parse(line);
  } catch {
    return;
  }
  if (message && typeof message === "object") receive(message as Record<string, unknown>);
});
// the server is gone: so is the gamemode
process.stdin.on("end", () => process.exit(0));
process.on("uncaughtException", (error) => console.error("gamemode: uncaught error:", error));

process.stdout.write(JSON.stringify({ call: "hello" }) + "\n");

interface Pixels { width: number; height: number; pixels: Buffer }

/** A PNG file's pixels as RGBA: 8 bits a channel, grey, colour or palette, not interlaced. */
function readPng(file: Buffer): Pixels {
  if (file.readUInt32BE(0) !== 0x89504e47) throw new Error("not a PNG file");
  let width = 0, height = 0, kind = 0, palette: Buffer | undefined, alphas: Buffer | undefined;
  const data: Buffer[] = [];
  for (let at = 8; at < file.length;) {
    const length = file.readUInt32BE(at);
    const name = file.toString("latin1", at + 4, at + 8);
    const body = file.subarray(at + 8, at + 8 + length);
    if (name === "IHDR") {
      width = body.readUInt32BE(0);
      height = body.readUInt32BE(4);
      kind = body[9];
      if (body[8] !== 8 || body[12] !== 0) throw new Error("a PNG of 8 bits a channel, not interlaced, is needed");
    } else if (name === "PLTE") palette = body;
    else if (name === "tRNS") alphas = body;
    else if (name === "IDAT") data.push(body);
    at += length + 12;
  }
  const channels = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[kind];
  if (!channels) throw new Error("an unknown kind of PNG");
  const raw = inflateSync(Buffer.concat(data));
  const row = width * channels;
  const lines = Buffer.alloc(row * height);
  for (let y = 0; y < height; y++) {
    const filter = raw[y * (row + 1)];
    for (let x = 0; x < row; x++) {
      const left = x >= channels ? lines[y * row + x - channels] : 0;
      const up = y > 0 ? lines[(y - 1) * row + x] : 0;
      const corner = x >= channels && y > 0 ? lines[(y - 1) * row + x - channels] : 0;
      let guess = 0;
      if (filter === 1) guess = left;
      else if (filter === 2) guess = up;
      else if (filter === 3) guess = (left + up) >> 1;
      else if (filter === 4) {
        const p = left + up - corner;
        const [a, b, c] = [Math.abs(p - left), Math.abs(p - up), Math.abs(p - corner)];
        guess = a <= b && a <= c ? left : b <= c ? up : corner;
      }
      lines[y * row + x] = (raw[y * (row + 1) + 1 + x] + guess) & 255;
    }
  }
  const pixels = Buffer.alloc(width * height * 4);
  for (let i = 0; i < width * height; i++) {
    const from = i * channels;
    let colour: number[];
    if (kind === 3) {
      const index = lines[from];
      colour = [palette![index * 3], palette![index * 3 + 1], palette![index * 3 + 2], alphas?.[index] ?? 255];
    } else if (kind === 0 || kind === 4) {
      colour = [lines[from], lines[from], lines[from], kind === 4 ? lines[from + 1] : 255];
    } else colour = [lines[from], lines[from + 1], lines[from + 2], kind === 6 ? lines[from + 3] : 255];
    pixels.set(colour, i * 4);
  }
  return { width, height, pixels };
}

/** The image made `width` wide: each of its pixels the mean of those it covers (weighed by how opaque they are). */
function shrink(image: Pixels, width: number): Pixels {
  const height = Math.max(1, Math.round((image.height * width) / image.width));
  const pixels = Buffer.alloc(width * height * 4);
  for (let y = 0; y < height; y++) {
    const [top, bottom] = [Math.floor((y * image.height) / height), Math.ceil(((y + 1) * image.height) / height)];
    for (let x = 0; x < width; x++) {
      const [left, right] = [Math.floor((x * image.width) / width), Math.ceil(((x + 1) * image.width) / width)];
      let [red, green, blue, alpha, count] = [0, 0, 0, 0, 0];
      for (let v = top; v < bottom; v++) {
        for (let u = left; u < right; u++) {
          const at = (v * image.width + u) * 4;
          const opaque = image.pixels[at + 3];
          red += image.pixels[at] * opaque;
          green += image.pixels[at + 1] * opaque;
          blue += image.pixels[at + 2] * opaque;
          alpha += opaque;
          count++;
        }
      }
      const colour = alpha > 0 ? [red / alpha, green / alpha, blue / alpha, alpha / count] : [0, 0, 0, 0];
      pixels.set(colour.map(Math.round), (y * width + x) * 4);
    }
  }
  return { width, height, pixels };
}
