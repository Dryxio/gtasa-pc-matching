// What BUST keeps: every finished run, in one SQLite file ($BUST_DB, or data/bust.sqlite beside this file).
// A player is its identity (the server's `player.identity`: the key its game holds, proven at the connection):
// it has an account from its first visit, with nothing to type. Its name is only what is shown, and it can change.

import { mkdirSync } from "node:fs";
import { dirname, join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import type { Player } from "../../sdk/src/index.ts";

export interface Run {
  /** whose it is: its account's key */
  player: string;
  /** the name it is shown under */
  name: string;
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
  create table if not exists accounts (
    number integer primary key,
    key text not null unique,
    name text not null,
    games integer not null default 0,
    wins integer not null default 0,
    losses integer not null default 0,
    rating real not null,
    created_at integer not null,
    seen_at integer not null
  );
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
// (a run from before the accounts has a name as its player: it is shown as it is)
const best = database.prepare(`
  select player, coalesce(accounts.name, player) as name, time_ms, splits from trial_runs
  left join accounts on accounts.key = player
  where course = ? and version = ? and player = ? order by time_ms limit 1
`);
const top = database.prepare(`
  select player, coalesce(accounts.name, player) as name, min(time_ms) as time_ms from trial_runs
  left join accounts on accounts.key = player
  where course = ? and version = ? group by player order by time_ms limit ?
`);
const faster = database.prepare(`
  select count(*) as ahead from (
    select min(time_ms) as time_ms from trial_runs where course = ? and version = ? group by player
  ) where time_ms < ?
`);

type Row = { player: string; name: string; time_ms: number; splits?: string };
const run = (row: Row): Run => ({
  player: row.player, name: row.name, timeMs: row.time_ms, splits: JSON.parse(row.splits ?? "[]"),
});

/** What BUST knows of a player, from one visit to the next. */
export interface Account {
  /** its BUST ID: 1 for the first player the server ever saw */
  number: number;
  name: string;
  games: number;
  wins: number;
  losses: number;
  rating: number;
}
/** where everybody starts, and how many chases a player's rating moves fast for (it isn't placed yet) */
export const rating = { start: 1500, placementGames: 10, placementStep: 40, step: 24 };

const open = database.prepare(`
  insert into accounts (key, name, rating, created_at, seen_at) values (?, ?, ?, ?, ?)
  on conflict (key) do update set name = excluded.name, seen_at = excluded.seen_at
`);
const account = database.prepare("select number, name, games, wins, losses, rating from accounts where key = ?");
const played = database.prepare(
  "update accounts set games = games + 1, wins = wins + ?, losses = losses + ?, rating = ? where key = ?",
);

/**
 * The key of a player's account: its identity. A player without one (a bot) is its name, marked so that no name
 * can be taken for somebody's identity.
 */
export const keyOf = (player: Player) => player.identity || `~${player.name}`;

export const storage = {
  /** The player's account, opened at its first visit; its name is the one it came with this time. */
  account(player: Player): Account {
    const key = keyOf(player);
    open.run(key, player.name, rating.start, Date.now(), Date.now());
    return account.get(key) as unknown as Account;
  },
  /**
   * A chase is over: both accounts count it, and the ratings move (Elo: beating a stronger player gives more,
   * and a player's first chases move its rating faster). Gives how much each moved.
   */
  played(winner: Player, loser: Player): { won: number; lost: number } {
    const [first, second] = [storage.account(winner), storage.account(loser)];
    const expected = 1 / (1 + 10 ** ((second.rating - first.rating) / 400));
    const step = (of: Account) => (of.games < rating.placementGames ? rating.placementStep : rating.step);
    const won = step(first) * (1 - expected);
    const lost = -step(second) * (1 - expected);
    played.run(1, 0, first.rating + won, keyOf(winner));
    played.run(0, 1, second.rating + lost, keyOf(loser));
    return { won, lost };
  },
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
