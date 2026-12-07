// BUST on San Andreas Online. The time trials come first; the chase (1 against 1) follows.

import { server } from "../../sdk/src/index.ts";
import "./trial.ts";
import "./chase.ts";
import { spawn } from "./lobby.ts";

// Grove Street, where everybody waits: BUST's one place, as the players there go through each other
if (!process.env.SAO_SPAWN) server.configure({ spawnPoints: [spawn] });

server.on("start", () => {
  // as on MTA, where a server has nobody of the game's own: the lobby, the courses and the chases are the players'
  server.setPopulation({ peds: false, vehicles: false });
  server.log(`BUST, ${server.players.size} players already here`);
});
server.on("playerJoin", (player) => {
  player.message("BUST. Walk up to a host and press E. /help lists the commands.");
});
