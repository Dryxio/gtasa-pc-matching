// BUST's chase: one against one, in a world of their own. The fugitive has to lose the chaser; the chaser has to
// stay on it until the clock runs out, or stop it. No checkpoints, no route.
//
// The server is the only judge: it gives the two the same car, lets them go at the same moment of its clock, and
// decides from what it knows of the two (where they are, how fast, what state their cars are in) who won and why.

import { server } from "../../sdk/src/index.ts";
import type { Player, Vec3 } from "../../sdk/src/index.ts";
import { courses } from "./courses.ts";
import { guards, inTrial, leave as leaveTrial } from "./trial.ts";

/** What decides a round. Data, to be tuned by playing. */
export const rules = {
  roundMs: 210_000,
  countdownMs: 5000,
  /** the fugitive is getting away from this far (metres), held this long; under `escapeLost` it starts again */
  escapeFrom: 300,
  escapeLost: 285,
  escapeMs: 5000,
  /** the fugitive is stopped: this slow (metres a second: 5 km/h) with the chaser this near, held this long */
  arrestSpeed: 5 / 3.6,
  arrestWithin: 8,
  arrestLost: 11,
  arrestMs: 4000,
  /** a car is out under this health (its engine burns), or this long past its side, or without its driver */
  healthOut: 250,
  rolledMs: 700,
  onFootMs: 1000,
  /** how far behind the fugitive the chaser starts (metres) */
  gap: 15,
  /** how long the result stays before the two are put back */
  resultMs: 8000,
  inviteMs: 30_000,
};

/** The cars a round is driven in: the same for the two, drawn each round. */
export const cars: { model: number; name: string }[] = [
  { model: 560, name: "Sultan" }, { model: 562, name: "Elegy" }, { model: 559, name: "Jester" },
  { model: 402, name: "Buffalo" }, { model: 565, name: "Flash" }, { model: 558, name: "Uranus" },
  { model: 541, name: "Bullet" }, { model: 411, name: "Infernus" }, { model: 506, name: "Super GT" },
  { model: 451, name: "Turismo" },
];

/** Where a round starts: the chaser's place and the way the two face; the fugitive is `rules.gap` ahead. */
export const starts: { name: string; position: Vec3; heading: number }[] = process.env.BUST_DEV
  ? [{ name: "Runway", position: [1450, -2494, 13.2], heading: (3 * Math.PI) / 2 }]
  // until the chase has places of its own: where the time trials start, which are on a road and face along it
  : courses.map((course) => ({ name: course.name, position: course.start, heading: course.heading }));

type Role = "fugitive" | "chaser";
type Reason = "escape" | "arrest" | "time" | "forfeit" | "left" | "engine" | "water" | "rolled" | "on foot" | "dead";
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
  told: string;
  from: Map<number, Vec3>;
  timers: ReturnType<typeof setTimeout>[];
}

let nextDuel = 1;
const duels = new Map<number, Duel>();
/** who asked whom, and until when */
const invites = new Map<number, { from: number; until: number }>();

const duelOf = (player: Player) => duels.get(player.id);
export const inDuel = (player: Player) => duels.has(player.id);
const other = (duel: Duel, player: Player) => (player === duel.fugitive ? duel.chaser : duel.fugitive);
const roleOf = (duel: Duel, player: Player): Role => (player === duel.fugitive ? "fugitive" : "chaser");

guards.push((player) => (inDuel(player) ? "Not during a chase. /forfeit gives it up." : undefined));

const reasons: Record<Reason, string> = {
  escape: "the fugitive got away",
  arrest: "the fugitive was stopped",
  time: "the clock ran out",
  forfeit: "forfeit",
  left: "the other left",
  engine: "engine on fire",
  water: "car in the water",
  rolled: "car on its roof",
  "on foot": "out of the car",
  dead: "dead",
};

async function start(first: Player, second: Player) {
  // the roles and the car are drawn; the place too
  // (in development the one who asked flees, so that a test knows who is who)
  const [fugitive, chaser] = process.env.BUST_DEV || Math.random() < 0.5 ? [first, second] : [second, first];
  const car = cars[Math.floor(Math.random() * cars.length)];
  const place = starts[Math.floor(Math.random() * starts.length)];
  const duel: Duel = {
    id: nextDuel++, fugitive, chaser, car, state: "starting", startedAt: 0, endsAt: 0, lastTick: 0,
    escape: -1, arrest: -1, rolled: new Map(), onFoot: new Map(), told: "", from: new Map(), timers: [],
  };
  const ahead: Vec3 = [
    place.position[0] - Math.sin(place.heading) * rules.gap,
    place.position[1] + Math.cos(place.heading) * rules.gap,
    place.position[2],
  ];
  for (const player of [fugitive, chaser]) {
    if (inTrial(player)) await leaveTrial(player);
    duel.from.set(player.id, [...player.position] as Vec3);
    duels.set(player.id, duel);
  }
  for (const player of [fugitive, chaser]) {
    const mine = player === fugitive;
    await player.setWorld(2000 + duel.id);
    await player.setPopulation({ peds: false, vehicles: false });
    await player.mount(car.model, mine ? ahead : place.position, place.heading, mine ? FUGITIVE_COLOURS : CHASER_COLOURS);
    await player.hold();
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
    player.tell("chase:start", {
      role, opponent: other(duel, player).name, car: car.name, startAt: duel.startedAt, endsAt: duel.endsAt,
    });
    player.message(
      role === "fugitive"
        ? `You are the FUGITIVE against ${chaser.name}, in a ${car.name}. Lose it before the clock runs out.`
        : `You are the CHASER against ${fugitive.name}, in a ${car.name}. Stay on it, or stop it.`,
    );
  }
  server.log(`chase ${duel.id}: ${fugitive.name} flees ${chaser.name}, ${car.name}, ${place.name}`);
}

function end(duel: Duel, winner: Player, reason: Reason) {
  if (duel.state === "over") return;  // the first end accepted is the result
  duel.state = "over";
  const loser = other(duel, winner);
  for (const player of [duel.fugitive, duel.chaser]) {
    if (!player.connected) continue;
    player.hold();
    player.tell("chase:end", { won: player === winner, reason: reasons[reason], role: roleOf(duel, player) });
    player.message(`${player === winner ? "You won" : "You lost"}: ${reasons[reason]}.`);
  }
  server.log(`chase ${duel.id}: ${winner.name} (${roleOf(duel, winner)}) beat ${loser.name}: ${reason}`);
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
    await player.release();
    await player.dismount();
    await player.setWorld(0);
    await player.setPopulation({ peds: true, vehicles: true });
    await player.setControls({});
    const from = duel.from.get(player.id);
    if (from && player.alive) await player.place(from);
  }
}

// Ten times a second: what the server knows of the two decides.
server.on("tick", (time) => {
  for (const duel of new Set(duels.values())) {
    if (duel.state !== "running" || time < duel.startedAt) continue;
    const elapsed = Math.min(1000, time - duel.lastTick);
    duel.lastTick = time;
    const { fugitive, chaser } = duel;

    // a car that can't go on loses, the fugitive's looked at first
    let out: [Player, Reason] | undefined;
    for (const player of [fugitive, chaser]) {
      const car = player.car;
      const timed = (map: Map<number, number>, on: boolean) => {
        const held = on ? (map.get(player.id) ?? 0) + elapsed : 0;
        map.set(player.id, held);
        return held;
      };
      const onFoot = timed(duel.onFoot, !car);
      const rolled = timed(duel.rolled, !!car && car.up < 0);
      if (out) continue;
      if (!player.alive) out = [player, "dead"];
      else if (onFoot >= rules.onFootMs) out = [player, "on foot"];
      else if (car && (car.wrecked || car.health <= rules.healthOut)) out = [player, "engine"];
      else if (car?.inWater) out = [player, "water"];
      else if (rolled >= rules.rolledMs) out = [player, "rolled"];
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
    else if (time >= duel.endsAt) end(duel, chaser, "time");
    else {
      // the gauges, shown to the two when they move: never how far apart they are
      const gauges = {
        escape: duel.escape < 0 ? 0 : Math.min(1, duel.escape / rules.escapeMs),
        arrest: duel.arrest < 0 ? 0 : Math.min(1, duel.arrest / rules.arrestMs),
      };
      const text = `${gauges.escape.toFixed(2)} ${gauges.arrest.toFixed(2)}`;
      if (text !== duel.told) {
        duel.told = text;
        fugitive.tell("chase:gauges", gauges);
        chaser.tell("chase:gauges", gauges);
      }
    }
  }
});

server.on("playerLeave", (player) => {
  invites.delete(player.id);
  const duel = duelOf(player);
  if (!duel) return;
  if (duel.state === "over") return;
  if (duel.state === "starting") {
    duel.state = "over";
    back(duel);
  } else end(duel, other(duel, player), "left");
});

server.on("start", () => {
  server.addDisplayScript(new URL("./chase-hud.ts", import.meta.url));
});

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

server.command(["forfeit", "ff"], (player) => {
  const duel = duelOf(player);
  if (!duel || duel.state !== "running") return "You are not in a chase.";
  end(duel, other(duel, player), "forfeit");
}, "gives up the chase");
