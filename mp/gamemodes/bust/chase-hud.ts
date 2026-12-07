/// <reference path="../../sdk/src/display.d.ts" />
// The chase's screen, run in the player's game: the role, the countdown, the clock, the two gauges, the result.
// It shows what chase.ts tells it; the times and the result are the server's.

interface Chase { role: "fugitive" | "chaser"; opponent: string; car: string; startAt: number; endsAt: number }
interface Gauges { escape: number; arrest: number }
interface End { won: boolean; reason: string; role: string }

let chase: Chase | null = null;
let gauges: Gauges = { escape: 0, arrest: 0 };
let ended: End | null = null;
let endedAt = 0;

const clock = (ms: number) => {
  const whole = Math.max(0, Math.ceil(ms / 1000));
  return `${Math.floor(whole / 60)}:${`${whole % 60}`.padStart(2, "0")}`;
};

sao.on("chase:start", (data: Chase) => {
  chase = data;
  gauges = { escape: 0, arrest: 0 };
  ended = null;
});
sao.on("chase:gauges", (data: Gauges) => {
  gauges = data;
});
sao.on("chase:end", (data: End) => {
  ended = data;
  endedAt = sao.time();
});
sao.on("chase:off", () => {
  chase = null;
  ended = null;
});

const GOOD = "#5ee08a";
const BAD = "#ff6b6b";

function gauge(label: string, value: number, y: number, colour: string) {
  const { width, scale: s } = sao.screen;
  const w = 260 * s;
  const x = width / 2 - w / 2;
  sao.text(label, width / 2, y, 14 * s, colour, { align: "center", bold: true });
  sao.rect(x, y + 20 * s, w, 10 * s, "#0d1117cc", 5 * s);
  if (value > 0) sao.rect(x, y + 20 * s, Math.max(10 * s, w * value), 10 * s, colour, 5 * s);
}

sao.on("frame", () => {
  if (!chase) return;
  const { width, scale: s } = sao.screen;
  const middle = width / 2;
  const now = sao.time();
  const elapsed = now - chase.startAt;
  const fugitive = chase.role === "fugitive";

  // the panel at the top: the role, the clock, the other's name
  const panelWidth = 300 * s;
  sao.rect(middle - panelWidth / 2, 18 * s, panelWidth, 96 * s, "#0d1117cc", 14 * s);
  sao.text(fugitive ? "FUGITIVE" : "CHASER", middle, 26 * s, 13 * s, fugitive ? "#ffb347" : "#6cb6ff", { align: "center", bold: true });
  const left = ended ? chase.endsAt - endedAt : Math.min(chase.endsAt - chase.startAt, chase.endsAt - now);
  sao.text(clock(left), middle, 42 * s, 40 * s, "#ffffff", { align: "center", bold: true });
  sao.text(`vs ${chase.opponent}`, middle, 90 * s, 15 * s, "#9aa7b4", { align: "center" });

  // the countdown, then GO for a second
  if (!ended && elapsed < 1000) {
    const text = elapsed < 0 ? `${Math.ceil(-elapsed / 1000)}` : "GO!";
    const beat = elapsed < 0 ? 1 - ((-elapsed / 1000) % 1) : elapsed / 1000;
    sao.text(text, middle, 220 * s, (150 - 40 * beat) * s, elapsed < 0 ? "#ffffff" : GOOD, { align: "center", bold: true });
    if (elapsed < 0) {
      const goal = fugitive ? "LOSE THE CHASER" : "STAY ON THE FUGITIVE";
      sao.text(goal, middle, 380 * s, 22 * s, "#c9d1d9", { align: "center", bold: true });
    }
  }

  // the gauges, only while they fill: what is good for this player is green
  if (!ended) {
    let y = 126 * s;
    if (gauges.escape > 0) {
      gauge(fugitive ? "ESCAPING" : "LOSING THE FUGITIVE", gauges.escape, y, fugitive ? GOOD : BAD);
      y += 44 * s;
    }
    if (gauges.arrest > 0) gauge(fugitive ? "BUSTED" : "BUSTING", gauges.arrest, y, fugitive ? BAD : GOOD);
  }

  // the result
  if (ended) {
    const y = 130 * s;
    sao.rect(middle - 190 * s, y, 380 * s, 110 * s, "#0d1117e6", 16 * s);
    sao.text(ended.won ? "YOU WON" : "YOU LOST", middle, y + 16 * s, 40 * s, ended.won ? GOOD : BAD, { align: "center", bold: true });
    sao.text(ended.reason.toUpperCase(), middle, y + 72 * s, 16 * s, "#c9d1d9", { align: "center", bold: true });
  }
});
