// Freeroam: everybody is put at Grove Street and may give themselves anything. It is the gamemode's form of the
// server's test commands, and the place to try what the multiplayer synchronises.
//
//   SAO_GAMEMODE=mp/gamemodes/freeroam/main.ts sao-server

import { Action, server, Weapon } from "../../sdk/src/index.ts";
import type { Player, Vec3 } from "../../sdk/src/index.ts";

const places: Record<string, { position: Vec3; heading: number }> = {
  grove: { position: [2495, -1668, 13.4], heading: 0 },
  airport: { position: [1600, -2494, 13.6], heading: 4.71 },
  sea: { position: [720, -2000, 1], heading: 3.14 },
  beach: { position: [340, -1800, 4.6], heading: 3.14 },
  downtown: { position: [1480, -1740, 13.6], heading: 0 },
  sf: { position: [-2026, 156, 28.9], heading: 4.71 },
  lv: { position: [2027, 1343, 10.9], heading: 4.71 },
  chiliad: { position: [-2330, -1640, 483.8], heading: 3.14 },
  tower: { position: [1544, -1353, 330.5], heading: 3.14 },
  sky: { position: [1544, -1500, 900], heading: 3.14 },
};

const kit = [Weapon.Katana, Weapon.DesertEagle, Weapon.Shotgun, Weapon.Uzi, Weapon.M4, Weapon.Sniper, Weapon.RocketLauncher, Weapon.Grenade];

const actions: Record<string, number> = {
  jetpack: Action.Jetpack, handsup: Action.HandsUp, cuffed: Action.Cuffed, phone: Action.Phone, sit: Action.Sit,
  smoke: Action.Smoke, beer: Action.Beer, wine: Action.Wine, sprunk: Action.Sprunk, dance1: Action.Dance1,
  dance2: Action.Dance2, dance3: Action.Dance3, dance4: Action.Dance4, carry: Action.Carry, piss: Action.Piss,
};

// only if the server was given no places of its own (the bench gives its own)
if (!process.env.SAO_SPAWN) {
  server.configure({ spawnPoints: [places.grove, { position: [2499, -1668, 13.4], heading: 0 }] });
}

server.on("start", () => server.log(`freeroam, ${server.players.size} players already here`));
server.on("playerJoin", (player) => {
  player.message("Freeroam. /help lists the commands.");
});
server.on("playerDeath", (player, killer) => {
  if (killer) killer.message(`You killed ${player.name}.`);
});

const alive = (player: Player) => (player.alive ? undefined : "not while dead");

server.command(["weapon", "w", "arme"], async (player, [weapon, rounds]) => {
  const number = Number(weapon);
  if (weapon === undefined || !Number.isInteger(number)) {
    return "/weapon <n> [rounds]: 24 pistol, 25 shotgun, 28 uzi, 31 M4, 34 sniper, 35 rocket, 16 grenade, 18 molotov, 39 satchel, 8 katana";
  }
  try {
    await player.giveWeapon(number, rounds === undefined ? 500 : Number(rounds));
  } catch (error) {
    return (error as Error).message;
  }
  return `weapon ${number}, ${rounds ?? 500} rounds`;
}, "<n> [rounds]");

server.command(["weapons", "armes", "kit"], (player) => {
  for (const weapon of kit) player.giveWeapon(weapon, 500);
  return "a blade, a pistol, a shotgun, an uzi, an M4, a sniper rifle, rockets, grenades";
});

server.command(["parachute", "para"], (player) => {
  player.giveWeapon(Weapon.Parachute, 1);
  return "a parachute: jump from high (/tp tower, /tp sky), fire opens it";
});

server.command(["heal", "vie"], (player) => alive(player) ?? (player.setHealth(100), "healed"));
server.command(["armour", "armure", "armor"], (player, [amount]) => {
  const armour = Math.max(0, Math.min(100, Math.round(Number(amount ?? 100)) || 0));
  return alive(player) ?? (player.setArmour(armour), `armour ${armour}`);
}, "[n]");
server.command(["kill", "suicide"], (player) => alive(player) ?? (player.kill(), "dead"));

server.command(["tp", "goto"], (player, args) => {
  const dead = alive(player);
  if (dead) return dead;
  const [x, y, z] = args.map(Number);
  if (args.length >= 3 && [x, y, z].every(Number.isFinite)) {
    player.place([x, y, z]);
    return `at ${x.toFixed(0)} ${y.toFixed(0)} ${z.toFixed(0)}`;
  }
  const wanted = (args[0] ?? "").toLowerCase();
  const place = places[wanted];
  if (place) {
    player.place(place.position, place.heading);
    return `at ${wanted}`;
  }
  const other = wanted ? server.findPlayer(wanted) : undefined;
  if (other && other !== player) {
    const [ox, oy, oz] = other.position;
    player.place([ox + 1.5, oy, oz], other.heading);
    return `at ${other.name}`;
  }
  return "/tp <x y z>, /tp <a player's name>, /tp <a place> (see /places)";
}, "<x y z | player | place>");

server.command("places", () => Object.keys(places).join(", "));
server.command("pos", (player) => {
  const [x, y, z] = player.position;
  return `${x.toFixed(1)} ${y.toFixed(1)} ${z.toFixed(1)}, heading ${player.heading.toFixed(2)}`;
});

server.command(["time", "heure"], (_player, [time]) => {
  const [hour, minute = 0] = (time ?? "").split(":").map(Number);
  if (!Number.isInteger(hour) || hour < 0 || hour > 23 || !Number.isInteger(minute) || minute < 0 || minute > 59) {
    return "/time <hour[:minute]>";
  }
  server.setClock(hour, minute);
  return `${String(hour).padStart(2, "0")}:${String(minute).padStart(2, "0")}`;
}, "<h[:m]>");

server.command(["weather", "meteo"], (_player, [weather]) => {
  const number = Number(weather);
  if (weather === undefined || !Number.isInteger(number) || number < 0 || number > 22) {
    return "/weather <n>: 1 sunny, 8 storm, 9 fog, 16 rain, 19 sandstorm";
  }
  server.setWeather(number);
  return `weather ${number}`;
}, "<n>");

server.command("skin", (player, [skin]) => {
  const number = Number(skin);
  if (skin === undefined || !Number.isInteger(number)) return "/skin <n>";
  player.setSkin(number);
  return `skin ${number}`;
}, "<n>");

// asked again, an action ends
function toggle(player: Player, name: string): string {
  const action = actions[name];
  if (action === undefined) return `/action <${Object.keys(actions).join(" | ")}>`;
  const ends = player.action === action;
  player.action = ends ? Action.None : action;
  player.setAction(player.action);
  return ends ? "none" : name;
}
server.command("action", (player, [name]) => toggle(player, (name ?? "").toLowerCase()), "<name>");
for (const name of Object.keys(actions)) server.command(name, (player) => toggle(player, name));

server.command("anim", (player, [library, name, ...flags]) => {
  if (!library || !name) return "/anim <file> <name> [loop freeze moves upper], as /anim DANCING dnce_M_b loop";
  const has = (flag: string) => flags.some((given) => given.toLowerCase() === flag);
  player.playAnimation(library, name, { loop: has("loop"), freeze: has("freeze"), moves: has("moves"), upperBody: has("upper") });
  return `${library} ${name}`;
}, "<file> <name> [loop freeze moves upper]");

server.command("stop", (player) => {
  player.stopPose();
  return "stopped";
});
