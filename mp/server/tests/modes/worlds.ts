// What server/tests/gamemode.rs drives: worlds, holding, and the places a player is waited for at.
import { server } from "../../../sdk/src/index.ts";

server.command("world", (player, [world]) => {
  player.setWorld(Number(world));
  return `world ${world}`;
});
server.command("hold", async (player) => {
  await player.hold();
  return "held";
});
server.command("release", async (player, [after]) => {
  const at = await player.release(Number(after ?? 0));
  return `released at ${at > 0}`;
});
server.command("watch", async (player, [x, y, z, radius]) => {
  await player.watch(7, [Number(x), Number(y), Number(z)], Number(radius));
  return "watching";
});
server.command("mount", async (player, [model]) => {
  await player.mount(Number(model));
  return `model ${model}`;
});
server.command("empty", async (player) => {
  await player.setPopulation({ peds: false });
  return "empty";
});
server.onSignal("pick", (player, data) => {
  player.message(`picked ${data.course}`);
});
server.on("playerReached", (player, id, time) => {
  player.message(`reached ${id} ${time > 0 && Number.isFinite(time)}`);
});
