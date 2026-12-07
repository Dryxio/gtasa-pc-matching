/// <reference path="../../sdk/src/display.d.ts" />
// The time trial's screen, run in the player's game: the countdown, the clock, the checkpoints, the gap to the
// player's best, the result. It shows what trial.ts tells it; the times are the server's.

interface Trial {
  name: string;
  total: number;
  /** when the clock starts, on the server's clock */
  startAt: number;
  best: number | null;
}
interface Split { index: number; elapsed: number; gap: number | null; at: number }
interface Result { elapsed: number; medal: string; gap: number | null; rank: number; first: boolean }

let trial: Trial | null = null;
let passed = 0;
let split: Split | null = null;
let result: Result | null = null;

const clock = (ms: number) => {
  const whole = Math.max(0, Math.round(ms));
  return `${Math.floor(whole / 60000)}:${((whole % 60000) / 1000).toFixed(3).padStart(6, "0")}`;
};
const gapText = (ms: number) => `${ms < 0 ? "-" : "+"}${(Math.abs(ms) / 1000).toFixed(3)}`;
const gapColour = (ms: number) => (ms < 0 ? "#5ee08a" : "#ff6b6b");
const medals: Record<string, string> = { NEON: "#7df9ff", GOLD: "#ffd24a", SILVER: "#d5dbe3", BRONZE: "#d98a4e" };

sao.on("trial:start", (data: Trial) => {
  trial = data;
  passed = 0;
  split = null;
  result = null;
});
sao.on("trial:split", (data: { index: number; elapsed: number; gap: number | null }) => {
  passed = data.index;
  split = { ...data, at: sao.time() };
});
sao.on("trial:finish", (data: Result) => {
  result = data;
  if (trial) passed = trial.total;
});
sao.on("trial:off", () => {
  trial = null;
});

sao.on("frame", () => {
  if (!trial) return;
  const { width, scale: s } = sao.screen;
  const middle = width / 2;
  const now = sao.time();
  const elapsed = now - trial.startAt;

  // the panel at the top: the course, the clock, the checkpoints
  const panelWidth = 300 * s;
  sao.rect(middle - panelWidth / 2, 18 * s, panelWidth, 96 * s, "#0d1117cc", 14 * s);
  sao.text(trial.name.toUpperCase(), middle, 26 * s, 13 * s, "#9aa7b4", { align: "center", bold: true });
  const shown = result ? result.elapsed : Math.max(0, elapsed);
  sao.text(clock(shown), middle, 42 * s, 40 * s, result ? "#5ee08a" : "#ffffff", { align: "center", bold: true });
  sao.text(`${passed}/${trial.total}`, middle - panelWidth / 2 + 16 * s, 90 * s, 15 * s, "#c9d1d9", { bold: true });
  if (trial.best !== null) {
    sao.text(`BEST ${clock(trial.best)}`, middle + panelWidth / 2 - 16 * s, 90 * s, 15 * s, "#9aa7b4", { align: "right" });
  }

  // the countdown, then GO for a second
  if (!result && elapsed < 1000) {
    const left = Math.ceil(-elapsed / 1000);
    const text = elapsed < 0 ? `${left}` : "GO!";
    const beat = elapsed < 0 ? 1 - ((-elapsed / 1000) % 1) : elapsed / 1000;
    const size = (150 - 40 * beat) * s;
    sao.text(text, middle, 220 * s, size, elapsed < 0 ? "#ffffff" : "#5ee08a", { align: "center", bold: true });
  }

  // the last checkpoint's time, and the gap to the best, for three seconds
  if (split && !result && now - split.at < 3000) {
    const y = 124 * s;
    sao.rect(middle - 110 * s, y, 220 * s, 40 * s, "#0d1117cc", 10 * s);
    if (split.gap === null) {
      sao.text(clock(split.elapsed), middle, y + 8 * s, 22 * s, "#ffffff", { align: "center", bold: true });
    } else {
      sao.text(gapText(split.gap), middle, y + 6 * s, 26 * s, gapColour(split.gap), { align: "center", bold: true });
    }
  }

  // the result
  if (result) {
    const y = 130 * s;
    sao.rect(middle - 190 * s, y, 380 * s, 150 * s, "#0d1117e6", 16 * s);
    const title = result.first ? "FIRST TIME" : result.gap !== null && result.gap < 0 ? "NEW BEST" : "FINISHED";
    sao.text(title, middle, y + 14 * s, 16 * s, "#9aa7b4", { align: "center", bold: true });
    if (result.medal) {
      sao.text(result.medal, middle, y + 40 * s, 38 * s, medals[result.medal] ?? "#ffffff", { align: "center", bold: true });
    } else {
      sao.text("NO MEDAL", middle, y + 46 * s, 26 * s, "#6e7781", { align: "center", bold: true });
    }
    const line = result.gap === null ? `RANK ${result.rank}` : `${gapText(result.gap)}   RANK ${result.rank}`;
    sao.text(line, middle, y + 90 * s, 18 * s, result.gap !== null ? gapColour(result.gap) : "#c9d1d9", { align: "center", bold: true });
    sao.text("/restart   /exit", middle, y + 120 * s, 14 * s, "#9aa7b4", { align: "center" });
  }
});
