/// <reference path="../../sdk/src/display.d.ts" />
// The time trial's screen, run in the player's game: the panel at the bottom right (the course, the rival, the
// clock, the checkpoints, the best, the gap at a checkpoint, the result), and the game's own race countdown.
// Drawn as BUST's MTA server draws it (its client/trial_race.lua: the same places, sizes and colours, in pixels).
// It shows what trial.ts tells it; the times are the server's.

interface Trial {
  name: string;
  total: number;
  /** when the clock starts, on the server's clock */
  startAt: number;
  best: { timeMs: number; rank: number | null } | null;
  target: { name: string; rank: number | null; timeMs: number };
}
interface Split { index: number; elapsed: number; gap: number | null; rivalGap: number | null }
interface Result {
  elapsed: number; medal: string; personalBest: boolean; rivalBeaten: boolean;
  best: { timeMs: number; rank: number };
}

let trial: Trial | null = null;
let passed = 0;
let delta: number | null = null;
let deltaUntil = 0;
let result: Result | null = null;
/** the last step of the countdown shown: 3, 2, 1, then 0 for GO */
let counted = -1;

const rgb = (red: number, green: number, blue: number, alpha = 255) =>
  ((red << 24) | (green << 16) | (blue << 8) | alpha) >>> 0;
const two = (value: number) => `${Math.floor(value)}`.padStart(2, "0");
/** 02:41.350 */
function clock(ms: number) {
  const whole = Math.max(0, Math.floor(ms));
  return `${two(whole / 60000)}:${two((whole % 60000) / 1000)}.${`${whole % 1000}`.padStart(3, "0")}`;
}
const medals: Record<string, number> = {
  NEON: rgb(125, 235, 255), GOLD: rgb(255, 205, 65), SILVER: rgb(210, 225, 240), BRONZE: rgb(220, 145, 80),
  FINISHER: rgb(235, 235, 235),
};

type Align = "left" | "center" | "right";
/** A line of the game's Bank Gothic in a box, as MTA's dxDrawText at that scale: centred up and down. */
function gothic(text: string, left: number, top: number, right: number, bottom: number, colour: number, scale: number, align: Align) {
  const size = scale * 30;
  const width = sao.measure(text, size, { font: "bankgothic" });
  const x = align === "left" ? left : align === "right" ? right - width : (left + right - width) / 2;
  sao.text(text, x, (top + bottom) / 2 - size * 0.635, size, colour, { font: "bankgothic" });
}
/** A line of plain bold text in a box, as MTA's default-bold at that scale. */
function plain(text: string, left: number, top: number, right: number, bottom: number, colour: number, scale: number, align: Align) {
  const size = Math.round(scale * 13);
  const width = sao.measure(text, size, true);
  const x = align === "left" ? left : align === "right" ? right - width : (left + right - width) / 2;
  sao.text(text, x, (top + bottom) / 2 - size * 0.62, size, colour, { bold: true });
}

sao.on("trial:start", (data: Trial) => {
  trial = data;
  passed = 0;
  delta = null;
  result = null;
  counted = -1;
});
sao.on("trial:split", (data: Split) => {
  passed = data.index;
  // against the rival when it has a time there, else against the player's own best
  delta = data.rivalGap ?? data.gap;
  deltaUntil = sao.time() + 1800;
  sao.sound("checkpoint");
});
sao.on("trial:finish", (data: Result) => {
  result = data;
  if (trial) {
    passed = trial.total;
    trial.best = data.best;
  }
  sao.sound(data.personalBest ? "record" : "checkpoint");
});
sao.on("trial:off", () => {
  trial = null;
  result = null;
  sao.bigText("", 0);
});
// F6 starts again, F9 leaves
sao.on("key", (event: { key: string; down: boolean; repeat: boolean }) => {
  if (!trial || !event.down || event.repeat) return;
  if (event.key === "f6") sao.send("trial:restart");
  else if (event.key === "f9") sao.send("trial:exit");
});

/** The game's own race countdown: its big numbers and its beeps, then its GO. */
function countdown(current: Trial, now: number) {
  const left = current.startAt - now;
  const step = left > 0 ? Math.ceil(left / 1000) : 0;
  if (step === counted || left < -1000) return;
  counted = step;
  sao.bigText(step > 0 ? `${step}` : "GO!", 1000);
  sao.sound(step > 0 ? "countdown" : "go");
}

sao.on("frame", () => {
  if (!trial) return;
  const { width: screenWidth, height: screenHeight } = sao.screen;
  const now = sao.time();
  const elapsed = result ? result.elapsed : Math.max(0, now - trial.startAt);
  if (!result) countdown(trial, now);

  const width = 500, height = result ? 202 : 150;
  const marginX = Math.max(24, screenWidth * 0.018), marginY = Math.max(32, screenHeight * 0.045);
  const x = screenWidth - width - marginX, y = screenHeight - height - marginY;
  sao.rect(x, y, width, height, rgb(8, 8, 8, 210));
  sao.rect(x, y, 7, height, rgb(255, 195, 35));
  gothic("BUST TIME TRIAL", x + 22, y + 10, x + width - 18, y + 36, rgb(255, 205, 70), 1.05, "left");
  plain(trial.name, x + 22, y + 35, x + 260, y + 58, rgb(240, 240, 240), 0.95, "left");
  const rank = trial.target.rank ? `  #${trial.target.rank}` : "";
  plain(`RIVAL · ${trial.target.name}${rank} · ${clock(trial.target.timeMs)}`, x + 245, y + 34, x + width - 18, y + 58, rgb(90, 190, 255), 0.82, "right");
  gothic(clock(elapsed), x + 22, y + 58, x + width - 18, y + 91, rgb(255, 255, 255), 1.35, "left");
  gothic(`CP ${Math.min(passed + 1, trial.total)} / ${trial.total}`, x + 250, y + 58, x + width - 20, y + 91, rgb(210, 210, 210), 0.95, "right");
  if (trial.best) {
    const bestRank = trial.best.rank ? `  #${trial.best.rank}` : "";
    plain(`PB ${clock(trial.best.timeMs)}${bestRank}`, x + 250, y + 92, x + width - 20, y + 116, rgb(170, 220, 255), 0.85, "right");
  }
  if (delta !== null && now < deltaUntil && !result) {
    const ahead = delta <= 0;
    gothic(`RIVAL ${ahead ? "-" : "+"}${(Math.abs(delta) / 1000).toFixed(3)}`, x, y + 116, x + width, y + 146, ahead ? rgb(90, 235, 130) : rgb(255, 100, 90), 1.05, "center");
  }
  if (result) {
    const good = result.rivalBeaten || result.personalBest;
    const label = result.rivalBeaten ? "RIVAL BEATEN" : result.personalBest ? "NEW PERSONAL BEST" : "RUN COMPLETE";
    gothic(label, x + 20, y + 120, x + width - 20, y + 146, good ? rgb(100, 235, 140) : rgb(255, 235, 100), 1, "center");
    gothic(result.medal, x + 20, y + 145, x + width - 20, y + 168, medals[result.medal] ?? medals.FINISHER, 0.95, "center");
    plain("F6 · NEXT RIVAL     F9 · EXIT", x + 12, y + 168, x + width - 12, y + 198, rgb(235, 235, 235), 1.05, "center");
  }
});
