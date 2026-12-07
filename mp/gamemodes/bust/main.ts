// BUST on San Andreas Online. The time trials come first; the chase (1 against 1) follows.

import { server } from "../../sdk/src/index.ts";
import "./trial.ts";
import "./chase.ts";

// Grove Street, where everybody waits
if (!process.env.SAO_SPAWN) {
  server.configure({
    spawnPoints: [
      { position: [2495, -1668, 13.4], heading: 0 },
      { position: [2491, -1668, 13.4], heading: 0 },
      { position: [2487, -1668, 13.4], heading: 0 },
      { position: [2483, -1668, 13.4], heading: 0 },
    ],
  });
}

server.on("start", () => server.log(`BUST, ${server.players.size} players already here`));
server.on("playerJoin", (player) => {
  player.message("BUST. /duel <player> is a chase, /trial a time trial, /help the rest.");
});
