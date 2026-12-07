/// <reference path="../../sdk/src/display.d.ts" />
// BUST's lobby, run in the player's game: each host's title over its head and, close enough, what E does. Drawn as
// BUST's MTA server draws it (its client/interactions.lua: seen from 18 m, fading with the distance, the title gold
// within the host's reach). The server decides what E does (lobby.ts).

interface Host { id: string; title: string; x: number; y: number; z: number; radius: number }

const DRAW_DISTANCE = 18;
let hosts: Host[] | null = null;
let queued = false;

sao.on("lobby:on", (data: { hosts: Host[] }) => {
  hosts = data.hosts;
});
sao.on("lobby:off", () => {
  hosts = null;
});
sao.on("bust:queue", (data: { queued: boolean }) => {
  queued = !!data?.queued;
});

const rgba = (red: number, green: number, blue: number, alpha: number) =>
  ((red << 24) | (green << 16) | (blue << 8) | Math.max(0, Math.min(255, Math.round(alpha)))) >>> 0;
const distanceTo = (host: Host) =>
  Math.hypot(sao.player.x - host.x, sao.player.y - host.y, sao.player.z - host.z);

/** The host within reach, the nearest of them. */
function nearest(): Host | null {
  let found: Host | null = null;
  let best = Infinity;
  for (const host of hosts ?? []) {
    const distance = distanceTo(host);
    if (distance <= host.radius && distance < best) {
      found = host;
      best = distance;
    }
  }
  return found;
}

const prompt = (host: Host) =>
  host.id !== "queue" ? "Press E" : queued ? "Press E to leave the queue" : "Press E to join the queue";

/** A line with a black shadow one pixel down and right, as dxDrawText twice. */
function shadowed(text: string, x: number, y: number, size: number, colour: number, alpha: number) {
  sao.text(text, x + 1, y + 1, size, rgba(0, 0, 0, Math.min(alpha, 230)), { align: "center", bold: true });
  sao.text(text, x, y, size, colour, { align: "center", bold: true });
}

sao.on("frame", () => {
  // not under a menu, nor from a vehicle
  if (!hosts || sao.focused || sao.player.inVehicle) return;
  const within = nearest();
  for (const host of hosts) {
    const distance = distanceTo(host);
    if (distance > DRAW_DISTANCE) continue;
    const at = sao.project(host.x, host.y, host.z + 1.25);
    if (!at) continue;
    const alpha = Math.max(0, Math.min(255, ((DRAW_DISTANCE - distance) / 8) * 255));
    const close = host === within;
    const size = 14;  // BUST's name tags: Arial bold 14, whatever the screen
    shadowed(host.title, at.x, at.y, size, close ? rgba(244, 199, 58, alpha) : rgba(255, 255, 255, alpha), alpha);
    if (close) shadowed(prompt(host), at.x, at.y + size * 1.35, size * 0.82, rgba(235, 235, 235, alpha), alpha);
  }
});

sao.on("key", ({ key, down, repeat }: { key: string; down: boolean; repeat: boolean }) => {
  if (!down || repeat || key !== "e" || !hosts || sao.focused || sao.player.inVehicle) return;
  const host = nearest();
  if (host) sao.send("lobby:interact", { id: host.id });
});
