// BUST's chase: one against one, in a world of their own. The fugitive has to lose the chaser; the chaser has to
// stay on it until the clock runs out, or stop it. No checkpoints, no route.
//
// The server is the only judge: it gives the two the same car, lets them go at the same moment of its clock, and
// decides from what it knows of the two (where they are, how fast, what state their cars are in) who won and why.
// The rules, the cars and the places are those of BUST's MTA server (its config.lua).

import { existsSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { server } from "../../sdk/src/index.ts";
import type { Player, Vec3 } from "../../sdk/src/index.ts";
import { guards, inTrial, leave as leaveTrial } from "./trial.ts";
import { actions, enterLobby, leaveLobby } from "./lobby.ts";

/** What decides a round. */
export const rules = {
  roundMs: 210_000,
  countdownMs: 5000,
  /** the chaser's car has a little more than the fugitive's, whatever the car: what it has, times these */
  chaserHandling: { engineAcceleration: 1.07, maxVelocity: 1.04 },
  /** the fugitive is getting away from this far (metres), held this long; under `escapeLost` it starts again */
  escapeFrom: 300,
  escapeLost: 285,
  escapeMs: 5000,
  /** the fugitive is stopped: this slow (metres a second: 5 km/h) with the chaser this near, held this long */
  arrestSpeed: 5 / 3.6,
  arrestWithin: 8,
  arrestLost: 11,
  arrestMs: 4000,
  /** a car is out under this health (its engine burns), on its roof this long (its up under `rolledUp`), or left */
  healthOut: 250,
  rolledUp: -0.15,
  fugitiveRolledMs: 150,
  chaserRolledMs: 2000,
  onFootMs: 1000,
  seatedMs: 5000,
  /** how long the result stays, and a rematch can be asked, before the two are put back */
  resultMs: 15_000,
  inviteMs: 30_000,
};

/** The cars a round is driven in: the same for the two, drawn each round, some more often than others. */
export const cars: { model: number; name: string; weight: number }[] = [
  { model: 560, name: "Sultan", weight: 2 }, { model: 562, name: "Elegy", weight: 0.5 },
  { model: 559, name: "Jester", weight: 1 }, { model: 402, name: "Buffalo", weight: 1 },
  { model: 565, name: "Flash", weight: 1 }, { model: 558, name: "Uranus", weight: 1 },
  { model: 541, name: "Bullet", weight: 1 }, { model: 411, name: "Infernus", weight: 1 },
  { model: 415, name: "Cheetah", weight: 2 }, { model: 451, name: "Turismo", weight: 1 },
];

interface Place { position: Vec3; heading: number }
const degrees = (value: number) => (value * Math.PI) / 180;
const place = (x: number, y: number, z: number, rz: number): Place => ({ position: [x, y, z], heading: degrees(rz) });

/** Where a round starts: each one's place, the fugitive ahead of the chaser on the same road. */
export const starts: { name: string; chaser: Place; fugitive: Place }[] = process.env.BUST_DEV
  ? [{ name: "runway", chaser: place(1450, -2494, 13.2, 270), fugitive: place(1465, -2494, 13.2, 270) }]
  : [
    { name: "grove_01", chaser: place(2500.7627, -1657.33044, 13.10135, 89.11829), fugitive: place(2481.69678, -1657.6156, 13.0357, 89.76562) },
    { name: "ls_02", chaser: place(2054.64136, -1694.73486, 13.27396, 271.1311), fugitive: place(2066.59668, -1694.49854, 13.27395, 271.13086) },
    { name: "ls_03", chaser: place(1987.71191, -2062.78223, 13.09826, 79.64124), fugitive: place(1972.73914, -2059.12061, 13.11468, 76.59302) },
    { name: "ls_04", chaser: place(1692.76782, -1910.14612, 13.27514, 1.39307), fugitive: place(1692.36194, -1893.43713, 13.27133, 1.39465) },
    { name: "ls_05", chaser: place(1062.47339, -1740.30603, 13.19809, 269.33038), fugitive: place(1075.07874, -1740.46277, 13.21599, 269.26196) },
    { name: "ls_06", chaser: place(928.85944, -1102.81323, 24.04803, 268.82556), fugitive: place(943.90833, -1102.92456, 24.01568, 271.72498) },
    { name: "ls_07", chaser: place(327.37564, -1804.01282, 4.31603, 312.00366), fugitive: place(342.37115, -1791.27649, 4.63801, 298.18188) },
    { name: "ls_08", chaser: place(1797.51697, -1589.06665, 13.23891, 314.58972), fugitive: place(1807.89136, -1578.81775, 13.21589, 314.65295) },
    { name: "ls_09", chaser: place(2021.57471, -1287.81433, 23.65927, 1.83929), fugitive: place(2021.21082, -1276.54297, 23.70174, 1.82776) },
    { name: "ls_10", chaser: place(2223.43408, -1170.08752, 25.45365, 1.46503), fugitive: place(2223.01001, -1154.48425, 25.49704, 1.86273) },
    { name: "ls_11", chaser: place(2544.39819, -1189.82751, 59.877, 272.37457), fugitive: place(2554.56665, -1189.2843, 60.86676, 272.56055) },
  ];

type Role = "fugitive" | "chaser";
/** Why a round ended, by the names BUST's screens know. */
type Cause =
  | "escape" | "arrest" | "timeout" | "forfeit" | "disconnect" | "vehicle_fire" | "water" | "rollover"
  | "vehicle_exit" | "player_death";
const FUGITIVE_COLOURS: [number, number] = [3, 3];
const CHASER_COLOURS: [number, number] = [7, 7];

interface Duel {
  id: number;
  fugitive: Player;
  chaser: Player;
  car: { model: number; name: string };
  state: "starting" | "running" | "over";
  /** when the two are let go, and when the clock runs out, on the server's clock (ms) */
  startedAt: number;
  endsAt: number;
  lastTick: number;
  /** how long the fugitive has been getting away, or stopped, so far; -1 when it isn't */
  escape: number;
  arrest: number;
  /** how long each has been rolled over, and without its car */
  rolled: Map<number, number>;
  onFoot: Map<number, number>;
  seated: Set<number>;
  /** which gauge the two were last told of */
  told: "escape" | "arrest" | "";
  /** the rounds each won against the other since they met, where each was before, who asked for another */
  score: Map<number, number>;
  from: Map<number, Vec3>;
  rematch: Set<number>;
  timers: ReturnType<typeof setTimeout>[];
}

let nextDuel = 1;
const duels = new Map<number, Duel>();
/** who asked whom, and until when */
const invites = new Map<number, { from: number; until: number }>();
/** who looks for an opponent, and since when (the computer's clock) */
const queue = new Map<number, number>();
/** what each name did since the server started: there are no accounts yet */
const records = new Map<string, { games: number; wins: number; losses: number }>();

const duelOf = (player: Player) => duels.get(player.id);
export const inDuel = (player: Player) => duels.has(player.id);
const other = (duel: Duel, player: Player) => (player === duel.fugitive ? duel.chaser : duel.fugitive);
const roleOf = (duel: Duel, player: Player): Role => (player === duel.fugitive ? "fugitive" : "chaser");
const recordOf = (player: Player) => {
  let record = records.get(player.name);
  if (!record) records.set(player.name, (record = { games: 0, wins: 0, losses: 0 }));
  return record;
};

guards.push((player) => (inDuel(player) ? "Not during a chase. /forfeit gives it up." : undefined));

/** What a player's screen shows of itself (BUST's card at the top right). */
function tellProfile(player: Player) {
  player.tell("bust:profile", { name: player.name, id: player.id, ...recordOf(player) });
}
function tellQueue(player: Player) {
  const since = queue.get(player.id);
  player.tell("bust:queue", { queued: since !== undefined, waitedMs: since === undefined ? 0 : Date.now() - since });
}
/** A line at the bottom of a player's screen, for a few seconds. */
function notice(player: Player, text: string, ms = 5000) {
  player.tell("bust:notice", { text, ms });
}

function drawCar() {
  let left = Math.random() * cars.reduce((sum, car) => sum + car.weight, 0);
  return cars.find((car) => (left -= car.weight) < 0) ?? cars[0];
}

/** A round between the two; `before` is the round they just played, for another with the roles the other way. */
async function start(first: Player, second: Player, before?: Duel) {
  // the roles are drawn (in development the one who asked flees, so that a test knows who is who), or swapped
  const [fugitive, chaser] = before
    ? [before.chaser, before.fugitive]
    : process.env.BUST_DEV || Math.random() < 0.5 ? [first, second] : [second, first];
  const car = drawCar();
  const where = starts[Math.floor(Math.random() * starts.length)];
  const duel: Duel = {
    id: nextDuel++, fugitive, chaser, car, state: "starting", startedAt: 0, endsAt: 0, lastTick: 0,
    escape: -1, arrest: -1, rolled: new Map(), onFoot: new Map(), seated: new Set(), told: "",
    score: before?.score ?? new Map([[fugitive.id, 0], [chaser.id, 0]]), from: before?.from ?? new Map(),
    rematch: new Set(), timers: [],
  };
  for (const player of [fugitive, chaser]) {
    if (inTrial(player)) await leaveTrial(player);
    if (!before) duel.from.set(player.id, [...player.position] as Vec3);
    queue.delete(player.id);
    invites.delete(player.id);
    duels.set(player.id, duel);
    tellQueue(player);
    await leaveLobby(player);
  }
  for (const player of [fugitive, chaser]) {
    const mine = player === fugitive ? where.fugitive : where.chaser;
    // the screen is dark while the world changes around it
    await player.fadeCamera(true, 0);
    await player.resetCamera();
    await player.setWorld(2000 + duel.id);
    // a wreck that went off on the result killed its driver: it doesn't wait for its respawn
    if (!player.alive) await player.spawn(mine.position, mine.heading);
    await player.mount(car.model, mine.position, mine.heading, player === fugitive ? FUGITIVE_COLOURS : CHASER_COLOURS);
    await player.setHandling(player === chaser ? { scale: rules.chaserHandling } : null);
    await player.hold();
    await player.fadeCamera(false, 600);
    await player.setControls({ exitVehicle: false, enterVehicle: false });
  }
  if (duels.get(fugitive.id) !== duel || duel.state !== "starting") return;
  // the two are let go at the same moment of the server's clock, whatever their pings
  const [one, two] = await Promise.all([fugitive.release(rules.countdownMs), chaser.release(rules.countdownMs)]);
  if (duels.get(fugitive.id) !== duel || duel.state !== "starting") return;
  duel.startedAt = Math.max(one, two);
  duel.endsAt = duel.startedAt + rules.roundMs;
  duel.lastTick = duel.startedAt;
  duel.state = "running";
  for (const player of [fugitive, chaser]) {
    const role = roleOf(duel, player);
    const against = other(duel, player);
    player.tell("chase:round", {
      id: duel.id, role, opponent: { name: against.name }, vehicleName: car.name, startAt: duel.startedAt,
      endsAt: duel.endsAt, ownScore: duel.score.get(player.id) ?? 0, opponentScore: duel.score.get(against.id) ?? 0,
    });
    player.message(
      role === "fugitive"
        ? `You are the FUGITIVE against ${chaser.name}, in a ${car.name}. Lose it before the clock runs out.`
        : `You are the CHASER against ${fugitive.name}, in a ${car.name}. Stay on it, or stop it.`,
    );
  }
  server.log(`chase ${duel.id}: ${fugitive.name} flees ${chaser.name}, ${car.name}, ${where.name}`);
}

function tellResult(duel: Duel, player: Player, result: object) {
  const against = other(duel, player);
  player.tell("chase:result", {
    ...result, ownRematch: duel.rematch.has(player.id), opponentRematch: duel.rematch.has(against.id),
  });
}

function end(duel: Duel, winner: Player, cause: Cause) {
  if (duel.state !== "running") return;  // the first end accepted is the result
  duel.state = "over";
  const loser = other(duel, winner);
  duel.score.set(winner.id, (duel.score.get(winner.id) ?? 0) + 1);
  recordOf(winner).wins++;
  recordOf(loser).losses++;
  const elapsedMs = Math.max(0, Math.min(rules.roundMs, duel.lastTick - duel.startedAt));
  for (const player of [duel.fugitive, duel.chaser]) {
    recordOf(player).games++;
    if (!player.connected) continue;
    const against = other(duel, player);
    player.hold();
    // the one who lost watches the one who won
    if (player !== winner && winner.connected) player.setCamera({ follow: winner });
    tellProfile(player);
    tellResult(duel, player, {
      id: duel.id, won: player === winner, cause, elapsedMs, vehicleName: duel.car.name, forMs: rules.resultMs,
      opponent: against.connected ? { name: against.name } : null,
      ownScore: duel.score.get(player.id) ?? 0, opponentScore: duel.score.get(against.id) ?? 0,
    });
    player.message(`${player === winner ? "You won" : "You lost"}: ${cause.replace("_", " ")}. F6 asks for a rematch.`);
  }
  server.log(`chase ${duel.id}: ${winner.name} (${roleOf(duel, winner)}) beat ${loser.name}: ${cause}`);
  duel.timers.push(setTimeout(() => back(duel), rules.resultMs));
}

/** The two go back where they were. */
async function back(duel: Duel) {
  duel.timers.forEach(clearTimeout);
  for (const player of [duel.fugitive, duel.chaser]) {
    if (duels.get(player.id) !== duel) continue;
    duels.delete(player.id);
    if (!player.connected) continue;
    player.tell("chase:off");
    await player.resetCamera();
    await player.setHandling(null);
    await player.release();
    await player.dismount();
    await player.setWorld(0);
    const from = duel.from.get(player.id);
    if (from) await (player.alive ? player.place(from) : player.spawn(from));
    await enterLobby(player);
  }
}

// F6 on the result: another round, the roles the other way, once the two have asked.
server.onSignal("chase:rematch", (player) => {
  const duel = duelOf(player);
  if (!duel || duel.state !== "over" || duel.rematch.has(player.id)) return;
  const against = other(duel, player);
  if (!against.connected || duels.get(against.id) !== duel) return;
  duel.rematch.add(player.id);
  for (const one of [player, against]) {
    one.tell("chase:rematch", { own: duel.rematch.has(one.id), opponent: duel.rematch.has(other(duel, one).id) });
  }
  if (!duel.rematch.has(against.id)) return;
  duel.timers.forEach(clearTimeout);
  // the result stays a moment more, for the two to read that the other said yes
  duel.timers.push(setTimeout(() => {
    if (duels.get(player.id) !== duel || !player.connected || !against.connected) return back(duel);
    for (const one of [player, against]) one.tell("chase:off");
    start(duel.fugitive, duel.chaser, duel).catch((error) => {
      // a round that can't start doesn't keep the two: they go back
      server.log(`chase ${duel.id}: the rematch didn't start: ${error}`);
      back(duel);
    });
  }, 1500));
});

// Ten times a second: what the server knows of the two decides.
server.on("tick", (time) => {
  for (const duel of new Set(duels.values())) {
    if (duel.state !== "running" || time < duel.startedAt) continue;
    const elapsed = Math.min(1000, time - duel.lastTick);
    duel.lastTick = time;
    const { fugitive, chaser } = duel;

    // a car that can't go on loses, the fugitive's looked at first
    let out: [Player, Cause] | undefined;
    for (const player of [fugitive, chaser]) {
      const car = player.car;
      const timed = (map: Map<number, number>, on: boolean) => {
        const held = on ? (map.get(player.id) ?? 0) + elapsed : 0;
        map.set(player.id, held);
        return held;
      };
      // (out of its car once it has been seen in it: its game may take a moment to say it is at the wheel)
      if (car) duel.seated.add(player.id);
      const onFoot = timed(duel.onFoot, !car && (duel.seated.has(player.id) || time > duel.startedAt + rules.seatedMs));
      const rolled = timed(duel.rolled, !!car && car.up < rules.rolledUp);
      if (out) continue;
      if (!player.alive) out = [player, "player_death"];
      else if (onFoot >= rules.onFootMs) out = [player, "vehicle_exit"];
      else if (car && (car.wrecked || car.health <= rules.healthOut)) out = [player, "vehicle_fire"];
      else if (car?.inWater) out = [player, "water"];
      else if (rolled >= (player === fugitive ? rules.fugitiveRolledMs : rules.chaserRolledMs)) out = [player, "rollover"];
    }
    if (out) {
      end(duel, other(duel, out[0]), out[1]);
      continue;
    }

    const apart = fugitive.distanceTo(chaser);
    // getting away: far enough, for long enough
    if (duel.escape < 0) {
      if (apart >= rules.escapeFrom) duel.escape = 0;
    } else if (apart < rules.escapeLost) duel.escape = -1;
    else duel.escape += elapsed;
    // stopped: slow enough with the chaser on it, for long enough
    const speed = fugitive.car?.speed ?? 0;
    if (duel.arrest < 0) {
      if (speed <= rules.arrestSpeed && apart < rules.arrestWithin) duel.arrest = 0;
    } else if (speed > rules.arrestSpeed || apart > rules.arrestLost) duel.arrest = -1;
    else duel.arrest += elapsed;

    if (process.env.BUST_TRACE && Math.floor(time / 1000) !== Math.floor((time - elapsed) / 1000)) {
      server.log(`chase ${duel.id}: apart ${apart.toFixed(1)} m, fugitive ${speed.toFixed(1)} m/s, arrest ${duel.arrest}`);
    }
    if (duel.escape >= rules.escapeMs) end(duel, fugitive, "escape");
    else if (duel.arrest >= rules.arrestMs) end(duel, chaser, "arrest");
    // no escape made by the end is the chaser's round, however near the fugitive was to one
    else if (time >= duel.endsAt) end(duel, chaser, "timeout");
    else {
      // the gauge, told to the two when it starts and when it is lost (their screens run it between): never how
      // far apart they are
      const kind = duel.arrest >= 0 ? "arrest" : duel.escape >= 0 ? "escape" : "";
      if (kind !== duel.told) {
        duel.told = kind;
        const progress = kind === ""
          ? null
          : {
            kind, at: time, elapsedMs: kind === "arrest" ? duel.arrest : duel.escape,
            requiredMs: kind === "arrest" ? rules.arrestMs : rules.escapeMs,
          };
        fugitive.tell("chase:progress", progress);
        chaser.tell("chase:progress", progress);
      }
    }
  }

  // those who look for an opponent, two by two, the longest wait first
  const waiting = [...queue.keys()].map((id) => server.players.get(id)).filter((player): player is Player =>
    !!player && player.alive && !inDuel(player) && !inTrial(player));
  for (let at = 0; at + 1 < waiting.length; at += 2) start(waiting[at], waiting[at + 1]);
});

server.on("playerJoin", (player) => {
  tellProfile(player);
  tellQueue(player);
});

server.on("playerLeave", (player) => {
  invites.delete(player.id);
  queue.delete(player.id);
  const duel = duelOf(player);
  if (!duel) return;
  if (duel.state === "running") end(duel, other(duel, player), "disconnect");
  else {
    // before the start, or on the result: nothing to decide, the other goes back
    duel.state = "over";
    back(duel);
  }
});

server.on("start", () => {
  // BUST's own artwork isn't the repository's to give: its screens are drawn without it when it isn't there
  for (const [name, file, width] of [["bust-logo", "logo.png", 384], ["bust-discord", "discord-icon.png", 128]] as const) {
    const path = fileURLToPath(new URL(`./assets/${file}`, import.meta.url));
    if (existsSync(path)) server.addDisplayImage(name, path, width);
  }
  server.addDisplayScript(new URL("./bust-hud.ts", import.meta.url));
});

/** Looks for an opponent, or stops looking; what it says is why not. */
function toggleQueue(player: Player) {
  if (queue.delete(player.id)) {
    tellQueue(player);
    notice(player, "Search cancelled.");
    return;
  }
  if (inDuel(player)) return "You are in a chase.";
  if (inTrial(player)) return "Leave the trial first: /exit.";
  if (!player.alive) return "Not while dead.";
  queue.set(player.id, Date.now());
  tellQueue(player);
  notice(player, "Searching for an opponent... /queue again to cancel.", 8000);
}
server.command(["queue", "play"], toggleQueue, "looks for an opponent for a chase, or stops looking");
// the lobby's host of the chase does the same
actions.queue = (player) => {
  const why = toggleQueue(player);
  if (why) notice(player, why);
};

server.command(["duel", "chase"], (player, [name]) => {
  if (!name) return "/duel <player>";
  if (inDuel(player)) return "You are in a chase.";
  if (!player.alive) return "Not while dead.";
  const wanted = server.findPlayer(name);
  if (!wanted || wanted === player) return "No such player.";
  if (inDuel(wanted)) return `${wanted.name} is in a chase.`;
  invites.set(wanted.id, { from: player.id, until: Date.now() + rules.inviteMs });
  wanted.message(`${player.name} challenges you to a chase. /accept or /decline.`);
  return `Asked ${wanted.name}.`;
}, "<player> challenges a player to a chase");

server.command("accept", (player) => {
  const invite = invites.get(player.id);
  invites.delete(player.id);
  const from = invite && server.players.get(invite.from);
  if (!invite || !from || Date.now() > invite.until) return "Nobody is asking.";
  if (inDuel(player) || inDuel(from) || !player.alive || !from.alive) return "Not now.";
  start(from, player);
}, "accepts a chase");

server.command("decline", (player) => {
  const invite = invites.get(player.id);
  invites.delete(player.id);
  const from = invite && server.players.get(invite.from);
  if (!from) return "Nobody is asking.";
  from.message(`${player.name} declined.`);
  return "Declined.";
}, "declines a chase");

// For the bench ($BUST_DEV): a death at any moment, as a wreck going off on the result gives.
if (process.env.BUST_DEV) server.command("die", (player) => { player.kill(); });

server.command(["forfeit", "ff"], (player) => {
  const duel = duelOf(player);
  if (!duel || duel.state !== "running") return "You are not in a chase.";
  end(duel, other(duel, player), "forfeit");
}, "gives up the chase");
