// What BUST keeps: every finished run, in one SQLite file ($BUST_DB, or data/bust.sqlite beside this file).
// A player is its name for now: the server has no accounts yet.

import { mkdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { DatabaseSync } from "node:sqlite";

export interface Run {
  player: string;
  timeMs: number;
  splits: number[];
}

const file = process.env.BUST_DB ?? join(import.meta.dirname, "data", "bust.sqlite");
if (file !== ":memory:") mkdirSync(dirname(file), { recursive: true });
const database = new DatabaseSync(file);
database.exec(`
  create table if not exists trial_runs (
    id integer primary key,
    course text not null,
    version integer not null,
    player text not null,
    time_ms integer not null,
    splits text not null,
    finished_at integer not null
  );
  create index if not exists trial_runs_best on trial_runs (course, version, player, time_ms);
`);

// the drive of a run, to be shown as a ghost (the server's `record`): kept for a player's best only
const columns = database.prepare("pragma table_info(trial_runs)").all() as { name: string }[];
if (!columns.some((column) => column.name === "ghost")) database.exec("alter table trial_runs add column ghost text");

const insert = database.prepare(
  "insert into trial_runs (course, version, player, time_ms, splits, finished_at) values (?, ?, ?, ?, ?, ?)",
);
const forgetGhosts = database.prepare("update trial_runs set ghost = null where course = ? and version = ? and player = ?");
const keepGhost = database.prepare("update trial_runs set ghost = ? where id = ?");
const bestGhost = database.prepare(`
  select ghost from trial_runs where course = ? and version = ? and player = ? and ghost is not null
  order by time_ms limit 1
`);
const best = database.prepare(
  "select player, time_ms, splits from trial_runs where course = ? and version = ? and player = ? order by time_ms limit 1",
);
const top = database.prepare(`
  select player, min(time_ms) as time_ms from trial_runs
  where course = ? and version = ? group by player order by time_ms limit ?
`);
const faster = database.prepare(`
  select count(*) as ahead from (
    select min(time_ms) as time_ms from trial_runs where course = ? and version = ? group by player
  ) where time_ms < ?
`);

type Row = { player: string; time_ms: number; splits?: string };
const run = (row: Row): Run => ({ player: row.player, timeMs: row.time_ms, splits: JSON.parse(row.splits ?? "[]") });

export const storage = {
  /** Keeps a run, and gives its number. */
  save(course: string, version: number, player: string, timeMs: number, splits: number[]): number {
    const done = insert.run(course, version, player, Math.round(timeMs), JSON.stringify(splits.map(Math.round)), Date.now());
    return Number(done.lastInsertRowid);
  },
  /** Keeps the drive of a run (the player's best): the ones of its slower runs are forgotten. */
  saveGhost(run: number, course: string, version: number, player: string, ghost: string) {
    forgetGhosts.run(course, version, player);
    keepGhost.run(ghost, run);
  },
  /** The drive of the player's best run of the course, if it was kept. */
  ghost(course: string, version: number, player: string): string | undefined {
    return (bestGhost.get(course, version, player) as { ghost: string } | undefined)?.ghost;
  },
  /** The player's fastest run of the course, if it has one. */
  best(course: string, version: number, player: string): Run | undefined {
    const row = best.get(course, version, player) as Row | undefined;
    return row && run(row);
  },
  /** The fastest players of the course, each with its best time. */
  top(course: string, version: number, limit = 10): Run[] {
    return (top.all(course, version, limit) as Row[]).map(run);
  },
  /** The place a time would take among every player's best: 1 for the fastest. */
  rank(course: string, version: number, timeMs: number): number {
    return (faster.get(course, version, Math.round(timeMs)) as { ahead: number }).ahead + 1;
  },
};
