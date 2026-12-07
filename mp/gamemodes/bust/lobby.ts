// BUST's lobby, Grove Street: where a player is when it is in no trial and no chase. As on BUST's MTA server (its
// server/lobby.lua, server/interactions.lua and config.lua): the players there go through each other, nobody fires
// or aims, and the hosts stand at their places: walk up to one and press E. The trial and the chase say what their
// hosts do (`actions`); the others' games aren't on San Andreas Online yet.

import { server } from "../../sdk/src/index.ts";
import type { Player, Vec3 } from "../../sdk/src/index.ts";

interface Host { id: string; title: string; model: number; position: Vec3; heading: number; radius: number }
const WEST = Math.PI / 2;
const host = (id: string, title: string, model: number, x: number, y: number): Host =>
  ({ id, title, model, position: [x, y, 13.3], heading: WEST, radius: 2.4 });
/** BUST's hosts, where its config.lua has them. */
export const hosts: Host[] = [
  host("trial", "BUST TRIALS", 147, 2488, -1667.25),
  host("spectate", "WATCH LIVE", 186, 2490.2, -1673.25),
  host("queue", "1V1 PURSUIT (RANKED)", 217, 2488, -1664.25),
  host("freeroam", "FREEROAM", 23, 2490.2, -1658.5),
  host("skin", "APPEARANCE", 211, 2490.2, -1661.5),
  host("settings", "SETTINGS", 141, 2490.2, -1670.25),
  host("vip", "VIP EXPERIENCE", 50, 2490.2, -1665.75),
];
/** Where a player comes into the lobby. */
export const spawn: { position: Vec3; heading: number } = { position: [2485, -1667, 13.3], heading: 0 };

/** What a host does for the player that asks, by the host's id. */
export const actions: Record<string, (player: Player) => void> = {};

const inside = new Set<number>();
export const inLobby = (player: Player) => inside.has(player.id);

/** The player is in the lobby from now on: every way out of a trial or a chase ends here. */
export async function enterLobby(player: Player) {
  if (!player.connected) return;
  inside.add(player.id);
  // Grove Street stays calm: the server refuses a hit from a player that can't fire
  await player.setControls({ fire: false, aim: false, switchWeapon: false });
  await player.setCollisions({ players: false });
  hosts.forEach((host, index) => player.showActor(index + 1, host.model, host.position, host.heading));
  player.tell("lobby:on", {
    hosts: hosts.map(({ id, title, position: [x, y, z], radius }) => ({ id, title, x, y, z, radius })),
  });
}

/** The player leaves the lobby for a trial or a chase, which says what it can do there. */
export async function leaveLobby(player: Player) {
  if (!inside.delete(player.id) || !player.connected) return;
  hosts.forEach((_, index) => player.hideActor(index + 1));
  player.tell("lobby:off");
  await player.setCollisions({});
}

server.on("start", () => {
  server.addDisplayScript(new URL("./lobby-hud.ts", import.meta.url));
  // a gamemode that starts again finds its players where they were: in the lobby
  for (const player of server.players.values()) enterLobby(player);
});
server.on("playerJoin", (player) => {
  enterLobby(player);
});
server.on("playerLeave", (player) => {
  inside.delete(player.id);
});

// E by a host. A player's word: it has to be in the lobby, alive and by that host as the server has it.
server.onSignal("lobby:interact", (player, data) => {
  const host = hosts.find((host) => host.id === data?.id);
  if (!host || !inLobby(player) || !player.alive) return;
  if (player.distanceTo(host.position) > host.radius + 0.75) return;
  const action = actions[host.id];
  if (action) action(player);
  else player.tell("bust:notice", { text: `${host.title}: not on San Andreas Online yet.`, ms: 4000 });
});
