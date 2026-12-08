// BUST's time trials: a course alone against the clock, in a world of one's own.
//
// The server is the only judge: it gives the car, holds it until the start, says when the car's way went through
// each checkpoint (on its own clock, to a fraction of a millisecond) and keeps the times. The player's game only
// drives.

import { Mark, server } from "../../sdk/src/index.ts";
import type { Player, Vec3 } from "../../sdk/src/index.ts";
import { courses } from "./courses.ts";
import type { Course } from "./courses.ts";
import { keyOf, storage } from "./storage.ts";
import type { Run } from "./storage.ts";
import { actions, enterLobby, leaveLobby } from "./lobby.ts";

interface Session {
  course: Course;
  /** counts the starts: what is told of an earlier one is dropped */
  attempt: number;
  state: "starting" | "countdown" | "running" | "finished";
  /** the checkpoint waited for, from 0 */
  next: number;
  /** when the clock started, on the server's clock (ms) */
  startedAt: number;
  splits: number[];
  best: Run | undefined;
  /** the run to beat: another player's, just faster than this one's best, or the course's bronze time */
  target: Target;
  timers: ReturnType<typeof setTimeout>[];
  /** ticks in a row it was seen on foot while racing: a game that got out all the same */
  onFoot: number;
  /** where the player was before, to be put back */
  from: Vec3;
}

// For the bench ($BUST_DEV): a straight line down Los Santos airport's runway, which a script can drive blind.
if (process.env.BUST_DEV) {
  courses.push({
    id: "dev_runway", version: 1, name: "Runway", model: 560, markSize: 6, radius: 14, countdownMs: 3000,
    medals: { bronze: 30000, silver: 20000, gold: 15000, neon: 10000 },
    start: [1500, -2494, 13.2], heading: (3 * Math.PI) / 2,
    checkpoints: [[1560, -2494, 13.2], [1640, -2494, 13.2], [1740, -2494, 13.2]],
  });
}

/** The run a player is set against on a course. */
interface Target { player: string; name: string; timeMs: number; rank: number | null; splits: number[]; hasGhost: boolean }
/** who doesn't want the ghost shown (kept while the server runs) */
const ghostOff = new Set<string>();
const carNames: Record<number, string> = { 560: "Sultan", 562: "Elegy", 559: "Jester", 415: "Cheetah", 411: "Infernus" };

/**
 * The rival: the player just ahead of this one on the course (its own best when it is first), the slowest of the
 * others when it has no time yet; with nobody, a clock to beat: the bronze medal's.
 */
function targetOf(course: Course, player: Player): Target {
  const table = storage.top(course.id, course.version, 100000);
  const own = table.findIndex((row) => row.player === keyOf(player));
  const index = own > 0 ? own - 1 : own === 0 ? 0 : table.length - 1;
  const row = table[index];
  if (!row) return { player: "", name: "BUST Rookie", timeMs: course.medals.bronze, rank: null, splits: [], hasGhost: false };
  const run = storage.best(course.id, course.version, row.player);
  return {
    player: row.player, name: row.name, timeMs: row.timeMs, rank: index + 1, splits: run?.splits ?? [],
    hasGhost: storage.ghost(course.id, course.version, row.player) !== undefined,
  };
}
const rankOf = (course: Course, best: Run | undefined) =>
  best ? storage.rank(course.id, course.version, best.timeMs) : null;

const sessions = new Map<number, Session>();
export const inTrial = (player: Player) => sessions.has(player.id);
/** What else a player may be at (a chase): each says why a trial can't start now, or nothing. */
export const guards: ((player: Player) => string | undefined)[] = [];
const refused = (player: Player) => guards.map((guard) => guard(player)).find(Boolean);
/** the one mark a player in a trial is shown: its next checkpoint */
const NEXT = 1;
// the number of the ghost: the player's best drive of the course
const GHOST = 0;
/** a world of its own for each player in a trial */
const worldOf = (player: Player) => 1000 + player.id;

/** 83456 -> "1:23.456" */
export function clock(ms: number): string {
  const whole = Math.max(0, Math.round(ms));
  const minutes = Math.floor(whole / 60000);
  const seconds = ((whole % 60000) / 1000).toFixed(3).padStart(6, "0");
  return `${minutes}:${seconds}`;
}

/** -210 -> "-0.210", 1234 -> "+1.234" */
function gap(ms: number): string {
  return `${ms < 0 ? "-" : "+"}${(Math.abs(ms) / 1000).toFixed(3)}`;
}

function medal(course: Course, ms: number): string {
  const { neon, gold, silver, bronze } = course.medals;
  return ms <= neon ? "NEON" : ms <= gold ? "GOLD" : ms <= silver ? "SILVER" : ms <= bronze ? "BRONZE" : "";
}

function findCourse(wanted: string | undefined): Course | undefined {
  if (!wanted) return courses[0];
  const number = Number(wanted);
  if (Number.isInteger(number)) return courses[number - 1];
  const text = wanted.toLowerCase();
  return courses.find((course) => course.id === text || course.name.toLowerCase().includes(text));
}

function stopTimers(session: Session) {
  for (const timer of session.timers) clearTimeout(timer);
  session.timers = [];
}

function showNext(player: Player, session: Session) {
  const { checkpoints, markSize } = session.course;
  const at = checkpoints[session.next];
  if (!at) return player.unmark(NEXT);
  const last = session.next === checkpoints.length - 1;
  return player.mark(NEXT, last ? Mark.Finish : Mark.Checkpoint, at, checkpoints[session.next + 1] ?? at, markSize);
}

/** Puts the player on the start line, held, and counts down: every start of a trial, the first and the restarts. */
async function start(player: Player, session: Session) {
  const { course } = session;
  const attempt = ++session.attempt;
  stopTimers(session);
  session.state = "starting";
  session.next = 0;
  session.splits = [];
  session.best = storage.best(course.id, course.version, keyOf(player));
  session.target = targetOf(course, player);
  player.unwatch();
  await player.setWorld(worldOf(player));
  await player.mount(course.model, course.start, course.heading);
  await player.hold();
  // at the wheel until the trial is left: the key that gets out does nothing
  await player.setControls({ exitVehicle: false, enterVehicle: false });
  await showNext(player, session);
  if (sessions.get(player.id) !== session || session.attempt !== attempt) return;
  // its drive is recorded from here: a best is shown again as a ghost
  await player.record();
  // the car is let go at a moment of the server's clock, the same in the player's game whatever its ping
  session.startedAt = await player.release(course.countdownMs);
  // the rival's drive beside it, unless it doesn't want it
  const ghost = ghostOff.has(keyOf(player)) ? undefined : storage.ghost(course.id, course.version, session.target.player);
  if (ghost) player.showGhost(GHOST, course.model, ghost, session.startedAt);
  else player.hideGhost(GHOST);
  session.state = "countdown";
  player.watch(0, course.checkpoints[0], course.radius);
  // its screen (hud.ts) counts down to that moment and runs the clock from it
  player.tell("trial:start", {
    name: course.name, total: course.checkpoints.length, startAt: session.startedAt,
    best: session.best ? { timeMs: session.best.timeMs, rank: rankOf(course, session.best) } : null,
    target: { name: session.target.name, rank: session.target.rank, timeMs: session.target.timeMs },
  });
  session.timers.push(setTimeout(() => {
    session.state = "running";
  }, course.countdownMs));
}

function begin(player: Player, course: Course) {
  let session = sessions.get(player.id);
  if (!session) {
    session = {
      course, attempt: 0, state: "starting", next: 0, startedAt: 0, splits: [], best: undefined,
      target: targetOf(course, player), timers: [], onFoot: 0,
      from: [...player.position] as Vec3,
    };
    sessions.set(player.id, session);
    leaveLobby(player);
  }
  session.course = course;
  const best = storage.best(course.id, course.version, keyOf(player));
  player.message(`${course.name}: ${course.checkpoints.length} checkpoints. /restart starts again, /exit leaves.`);
  player.message(best ? `Your best: ${clock(best.timeMs)}` : `No time yet. Bronze is ${clock(course.medals.bronze)}.`);
  return start(player, session);
}

/** Ends the player's trial and puts it back where it was, in everybody's world. */
export async function leave(player: Player, putBack = true) {
  const session = sessions.get(player.id);
  if (!session) return false;
  stopTimers(session);
  sessions.delete(player.id);
  if (!player.connected) return true;
  player.unwatch();
  player.unmark(NEXT);
  player.tell("trial:off");
  player.hideGhost(GHOST);
  await player.release();
  await player.dismount();
  await player.setWorld(0);
  if (putBack && player.alive) await player.place(session.from);
  await enterLobby(player);
  return true;
}

server.on("playerReached", (player, id, time) => {
  const session = sessions.get(player.id);
  if (!session || id !== session.next || time < session.startedAt) return;
  // on foot, it isn't the car's way
  if (player.vehicle === 0) return;
  if (session.state !== "running" && session.state !== "countdown") return;
  const { course } = session;
  const elapsed = time - session.startedAt;
  session.splits.push(elapsed);
  session.next++;
  const before = session.best?.splits[id];
  if (session.next < course.checkpoints.length) {
    player.watch(session.next, course.checkpoints[session.next], course.radius);
    showNext(player, session);
    const rival = session.target.splits[id];
    player.tell("trial:split", {
      index: session.next, elapsed, gap: before === undefined ? null : elapsed - before,
      rivalGap: rival === undefined ? null : elapsed - rival,
    });
    return;
  }
  // the last one: the run is over, and kept
  session.state = "finished";
  player.unmark(NEXT);
  player.hold();
  const previous = session.best;
  const run = storage.save(course.id, course.version, keyOf(player), elapsed, session.splits);
  // a best's drive is kept, to race against next time
  if (!previous || elapsed < previous.timeMs) {
    const { id: courseId, version } = course;
    player.stopRecording(session.startedAt).then((drive) => {
      if (drive) storage.saveGhost(run, courseId, version, keyOf(player), drive);
    }, () => {});
  }
  const rank = storage.rank(course.id, course.version, Math.min(elapsed, previous?.timeMs ?? elapsed));
  const won = medal(course, elapsed);
  const personalBest = !previous || elapsed < previous.timeMs;
  player.tell("trial:finish", {
    elapsed, medal: won || "FINISHER", personalBest, rivalBeaten: elapsed < session.target.timeMs,
    best: { timeMs: Math.min(elapsed, previous?.timeMs ?? elapsed), rank },
  });
  player.message(`Finished in ${clock(elapsed)}${won ? `  ${won}` : ""}`);
  if (!previous) player.message(`First time on this course. Rank ${rank}.`);
  else if (elapsed < previous.timeMs) player.message(`New best! ${gap(elapsed - previous.timeMs)}. Rank ${rank}.`);
  else player.message(`Your best stays ${clock(previous.timeMs)} (${gap(elapsed - previous.timeMs)}). Rank ${rank}.`);
  player.message("/restart to go again, /exit to leave.");
  server.log(`trial: ${player.name} finished ${course.id} in ${clock(elapsed)}`);
});

server.on("start", () => {
  server.addDisplayScript(new URL("./trial-hud.ts", import.meta.url));
  server.addDisplayScript(new URL("./trial-menu.ts", import.meta.url));
});

// The game doesn't take the key that gets out of the car; one that got out all the same (a modified game, a car
// on fire) starts again: a time is driven, not walked.
server.on("tick", () => {
  for (const [id, session] of sessions) {
    const player = server.players.get(id);
    if (!player || session.state !== "running" || !player.alive || player.vehicle !== 0) {
      session.onFoot = 0;
    } else if (++session.onFoot >= 10) {
      session.onFoot = 0;
      player.message("Out of the car: starting again.");
      start(player, session);
    }
  }
});

server.on("playerLeave", (player) => {
  leave(player, false);
});
// dead in a trial (the car blew up, or it drowned): back on the start line once it's put back in the world
server.on("playerSpawn", (player) => {
  const session = sessions.get(player.id);
  if (session) start(player, session);
});

// The courses' menu (menu.ts): each course with the player's best on it.
function showMenu(player: Player) {
  player.tell("menu:courses", {
    ghost: !ghostOff.has(keyOf(player)),
    courses: courses.map((course) => {
      const best = storage.best(course.id, course.version, keyOf(player));
      const table = storage.top(course.id, course.version, 100000);
      const target = targetOf(course, player);
      return {
        id: course.id,
        name: course.name,
        vehicle: carNames[course.model] ?? `${course.model}`,
        checkpoints: course.checkpoints.length,
        best: best ? { timeMs: best.timeMs, rank: rankOf(course, best) } : null,
        competitors: table.length,
        target: { name: target.name, timeMs: target.timeMs, hasGhost: target.hasGhost },
        top: table.slice(0, 10).map((row) => ({ name: row.name, timeMs: row.timeMs })),
      };
    }),
  });
}
// the menu's switch: the rival's ghost shown or not
server.onSignal("trial:ghost", (player) => {
  if (!ghostOff.delete(keyOf(player))) ghostOff.add(keyOf(player));
  player.tell("menu:ghost", !ghostOff.has(keyOf(player)));
});
// F6 and F9 on the trial's screen: again, and out
server.onSignal("trial:restart", (player) => {
  const session = sessions.get(player.id);
  if (session && player.alive) start(player, session);
});
server.onSignal("trial:exit", (player) => {
  leave(player);
});
server.onSignal("menu:ask", (player) => {
  if (!refused(player)) showMenu(player);
});
// the lobby's host of the trials opens the same menu
actions.trial = (player) => {
  if (!refused(player)) showMenu(player);
};
// what the menu says is a player's word: the course has to be one of ours, and the player alive, as for /trial
server.onSignal("trial:pick", (player, data) => {
  const course = courses.find((course) => course.id === data?.course);
  if (course && player.alive && !refused(player)) begin(player, course);
});

server.command(["trial", "tt"], (player, [wanted]) => {
  if (!player.alive) return "Not while dead.";
  const why = refused(player);
  if (why) return why;
  if (!wanted) return showMenu(player);
  const course = findCourse(wanted);
  if (!course) return "No such course. /courses lists them.";
  begin(player, course);
}, "[course] a time trial: the course's number or name");

server.command(["restart", "r"], (player) => {
  const session = sessions.get(player.id);
  if (!session) return "You're not in a trial. /trial starts one.";
  if (!player.alive) return "Not while dead.";
  start(player, session);
}, "the trial again, from its start");

server.command(["exit", "leave"], async (player) => {
  return (await leave(player)) ? "Left the trial." : "You're not in a trial.";
}, "leaves the trial");

server.command("courses", (player) => {
  courses.forEach((course, index) => {
    const best = storage.best(course.id, course.version, keyOf(player));
    const yours = best ? `your best ${clock(best.timeMs)}` : "no time yet";
    player.message(`${index + 1}. ${course.name} (${course.checkpoints.length} checkpoints, ${yours})`);
  });
}, "the time trials' courses");

server.command("top", (player, [wanted]) => {
  const course = findCourse(wanted ?? sessions.get(player.id)?.course.id);
  if (!course) return "No such course. /courses lists them.";
  const rows = storage.top(course.id, course.version);
  if (rows.length === 0) return `${course.name}: nobody has a time yet.`;
  player.message(`${course.name}:`);
  rows.forEach((row, index) => player.message(`${index + 1}. ${clock(row.timeMs)}  ${row.name}`));
}, "[course] the course's ten fastest players");
