/// <reference path="../../sdk/src/display.d.ts" />
// BUST's screen, run in the player's game: its logo, the player's card and the search for an opponent, and in a
// chase the opponent, the clock, the car's condition, the gauge, the countdown and the result. Drawn as BUST's MTA
// server draws it (its client/hud.lua: the same places, sizes and colours, on a 640 by 448 screen scaled up), in the
// game's own fonts. It shows what chase.ts tells it; the times and the result are the server's.

const REFERENCE_WIDTH = 640, REFERENCE_HEIGHT = 448;

const palette = {
  black: [0, 0, 0], white: [225, 225, 225], red: [180, 25, 29], darkRed: [104, 15, 17], green: [54, 104, 44],
  cream: [226, 192, 99], gold: [144, 98, 16], gray: [150, 150, 150],
} as const;
type Tint = keyof typeof palette;
const colour = (name: Tint, alpha = 255) => {
  const [red, green, blue] = palette[name];
  return ((red << 24) | (green << 16) | (blue << 8) | Math.max(0, Math.min(255, Math.round(alpha)))) >>> 0;
};

// The game's fonts against MTA's: the height of a letter's cell that gives the letters of MTA's font at scale 1,
// and how far down its cell a line's middle is.
const fonts = {
  bankgothic: { cell: 30, middle: 0.635 },
  pricedown: { cell: 24, middle: 0.575 },
} as const;
type Font = keyof typeof fonts;

/** A piece of a line, in its own colour. */
type Piece = [text: string, tint: Tint];

/**
 * A line in a box, as MTA's dxDrawText: `scale` is MTA's text scale, the line is centred up and down, and to the
 * left, the middle or the right. A line too wide for its box is made as small as it takes to fit.
 */
function write(
  line: string | Piece[], left: number, top: number, right: number, bottom: number, tint: Tint, scale: number,
  font: Font, align: "left" | "center" | "right", outline = 0, alpha = 255,
) {
  const pieces: Piece[] = typeof line === "string" ? [[line, tint]] : line;
  let size = scale * fonts[font].cell;
  const widthAt = (cell: number) => pieces.reduce((sum, [text]) => sum + sao.measure(text, cell, { font }), 0);
  let width = widthAt(size);
  if (width > right - left && width > 0) {
    size *= (right - left) / width;
    width = right - left;
  }
  let x = align === "left" ? left : align === "right" ? right - width : (left + right - width) / 2;
  const y = (top + bottom) / 2 - size * fonts[font].middle;
  for (const [text, piece] of pieces) x += sao.text(text, x, y, size, colour(piece, alpha), { font, outline });
}

const clamp = (value: number, low: number, high: number) => Math.max(low, Math.min(high, value));
const two = (value: number) => `${Math.floor(value)}`.padStart(2, "0");
/** 02:41.350 */
function clock(ms: number) {
  const whole = Math.max(0, Math.floor(ms));
  return `${two(whole / 60000)}:${two((whole % 60000) / 1000)}.${`${whole % 1000}`.padStart(3, "0")}`;
}
/** 02:41 */
const shortClock = (ms: number) => `${two(Math.max(0, ms) / 60000)}:${two((Math.max(0, ms) % 60000) / 1000)}`;

const causes: Record<string, string> = {
  timeout: "Time expired", disconnect: "Opponent disconnected", vehicle_exit: "Left the vehicle",
  player_death: "Player incapacitated", forfeit: "Forfeit", escape: "Fugitive escaped", arrest: "Fugitive arrested",
  vehicle_fire: "Vehicle on fire", water: "Vehicle submerged", rollover: "Vehicle rolled over",
};

interface Profile {
  name: string; id: number; games: number; wins: number; losses: number; rating: number; placementGames: number;
}
interface Round {
  id: number; role: "fugitive" | "chaser"; opponent: { name: string }; vehicleName: string;
  startAt: number; endsAt: number; ownScore: number; opponentScore: number;
}
interface Progress { kind: "escape" | "arrest"; at: number; elapsedMs: number; requiredMs: number }
interface Result {
  id: number; won: boolean; cause: string; elapsedMs: number; vehicleName: string; forMs: number;
  opponent: { name: string } | null; ownScore: number; opponentScore: number;
  /** how much the chase moved its rating */
  ratingMoved: number;
  ownRematch: boolean; opponentRematch: boolean;
  /** when it was told and when it goes, on this game's reading of the server's clock */
  startedAt: number; expiresAt: number;
}

let profile: Profile | null = null;
let queuedSince: number | null = null;
let round: Round | null = null;
let progress: Progress | null = null;
let result: Result | null = null;
let notice: { text: string; ms: number; until: number } | null = null;
/** the last step of the countdown shown: 5, 4, 3, 2, 1, then 0 for GO */
let counted = -1;

sao.on("bust:profile", (data: Profile) => {
  profile = data;
});
sao.on("bust:queue", (data: { queued: boolean; waitedMs: number }) => {
  queuedSince = data.queued ? sao.time() - data.waitedMs : null;
});
sao.on("bust:notice", (data: { text: string; ms: number }) => {
  notice = { text: data.text, ms: data.ms, until: sao.time() + data.ms };
});
sao.on("chase:round", (data: Round) => {
  round = data;
  progress = null;
  result = null;
  notice = null;
  counted = -1;
});
sao.on("chase:progress", (data: Progress | null) => {
  progress = data;
});
sao.on("chase:result", (data: Result) => {
  const now = sao.time();
  result = { ...data, startedAt: now, expiresAt: now + data.forMs };
  progress = null;
});
sao.on("chase:rematch", (data: { own: boolean; opponent: boolean }) => {
  if (result) result = { ...result, ownRematch: data.own, opponentRematch: data.opponent };
});
sao.on("chase:off", () => {
  round = null;
  progress = null;
  result = null;
  sao.bigText("", 0);
});
// F6 on the result asks for another round
sao.on("key", (event: { key: string; down: boolean; repeat: boolean }) => {
  if (event.key === "f6" && event.down && !event.repeat && result && !result.ownRematch) {
    sao.send("chase:rematch", { id: result.id });
  }
});

function drawBrand(width: number, s: number) {
  // the lockup's own shape: 1200 by 400
  const w = 112 * s;
  sao.image("bust-logo", (width - w) / 2, 3 * s, w, (w * 400) / 1200);
}

function drawProgress(now: number, width: number, s: number) {
  if (!progress || progress.requiredMs <= 0) return;
  const ratio = clamp((progress.elapsedMs + (now - progress.at)) / progress.requiredMs, 0, 1);
  const w = 104 * s, h = 5 * s;
  const x = (width - w) / 2, y = 58 * s;
  const escape = progress.kind === "escape";
  const border = Math.max(2, Math.floor(s));
  write(escape ? "ESCAPE" : "ARREST", x, y - 14 * s, x + w, y - 2 * s, "white", 0.34 * s, "bankgothic", "center", 1);
  sao.rect(x - border, y - border, w + border * 2, h + border * 2, colour("black", 235));
  sao.rect(x, y, w, h, colour(escape ? "gold" : "darkRed", 245));
  sao.rect(x, y, w * ratio, h, colour(escape ? "cream" : "red"));
}

function drawAccountCard(now: number, width: number, s: number) {
  if (!profile) return;
  const queued = queuedSince !== null;
  const w = 170 * s;
  const baseHeight = 55 * s;
  const h = baseHeight + (queued ? 31 * s : 0);
  const x = width - w - 9 * s, y = 8 * s;
  const inset = 7 * s;
  sao.rect(x, y, w, h, colour("black", 205));
  sao.rect(x, y, 2 * s, h, colour("cream"));
  const headerSplit = x + 108 * s;
  // (the game's font has no # and no middle dot)
  write(`BUST ID - ${profile.id}`, x + inset, y + 3 * s, headerSplit - 4 * s, y + 18 * s, "cream", 0.29 * s, "bankgothic", "left", 1);
  write(`${profile.games} GAMES`, headerSplit, y + 4 * s, x + w - inset, y + 18 * s, "gray", 0.28 * s, "bankgothic", "right");
  write(profile.name, x + inset, y + 18 * s, x + w - inset, y + 35 * s, "white", 0.38 * s, "bankgothic", "left");
  const recordLeft = x + w - 70 * s;
  // its rating shows once it is placed: before, how far it is
  const rated = profile.games >= profile.placementGames
    ? `${profile.rating} ELO` : `PLACEMENT ${profile.games}/${profile.placementGames}`;
  write(rated, x + inset, y + 35 * s, recordLeft - 3 * s, y + 52 * s, "cream", 0.28 * s, "bankgothic", "left");
  write(`${profile.wins}W - ${profile.losses}L`, recordLeft, y + 35 * s, x + w - inset, y + 52 * s, "gray", 0.25 * s, "bankgothic", "right");
  if (queuedSince !== null) {
    const queueY = y + baseHeight;
    sao.rect(x + inset, queueY, w - inset * 2, Math.max(1, s), colour("gold", 240));
    write("SEARCHING", x + inset, queueY + 3 * s, x + w - 48 * s, queueY + 16 * s, "cream", 0.27 * s, "bankgothic", "left");
    write(shortClock(now - queuedSince), x + w - 48 * s, queueY + 3 * s, x + w - inset, queueY + 16 * s, "white", 0.28 * s, "bankgothic", "right");
    write("OPEN RANGE", x + inset, queueY + 16 * s, x + w - inset, queueY + 29 * s, "gray", 0.24 * s, "bankgothic", "left");
  }
}

function drawVehicleCondition(current: Round, now: number, width: number, s: number) {
  const health = sao.player.vehicleHealth;
  if (health < 0) return;
  const w = 150 * s, h = 55 * s;
  const x = width - w - 9 * s, y = 8 * s;
  const inset = 7 * s;
  const critical = 250;
  const ratio = clamp((health - critical) / (1000 - critical), 0, 1);
  const state: Tint = health <= critical + 150 ? "red" : health <= critical + 300 ? "gold" : "cream";
  const alpha = state === "red" ? Math.floor(210 + 45 * Math.abs(Math.sin(now / 180))) : 255;
  sao.rect(x, y, w, h, colour("black", 205));
  sao.rect(x, y, 2 * s, h, colour(state, alpha));
  write(current.vehicleName.toUpperCase(), x + inset, y + 5 * s, x + w - inset, y + 23 * s, "white", 0.4 * s, "bankgothic", "left");
  write("VEHICLE CONDITION", x + inset, y + 24 * s, x + w - 43 * s, y + 39 * s, "gray", 0.25 * s, "bankgothic", "left");
  write(`${Math.floor(ratio * 100 + 0.5)}%`, x + w - 43 * s, y + 24 * s, x + w - inset, y + 39 * s, state, 0.27 * s, "bankgothic", "right", 0, alpha);
  sao.rect(x + inset, y + 43 * s, w - inset * 2, 6 * s, colour("darkRed", 235));
  sao.rect(x + inset, y + 43 * s, (w - inset * 2) * ratio, 6 * s, colour(state, alpha));
}

function drawNotice(now: number, width: number, height: number, s: number) {
  if (!notice || now >= notice.until) return;
  // (the server's clock as this game reads it may have been set right since)
  if (notice.until - now > notice.ms) notice.until = now + notice.ms;
  const scale = 0.38 * s;
  const w = clamp(sao.measure(notice.text, scale * fonts.bankgothic.cell, { font: "bankgothic" }) + 18 * s, 210 * s, 300 * s);
  const h = 30 * s;
  const x = (width - w) / 2, y = height - h - 12 * s;
  sao.rect(x, y, w, h, colour("black", 190));
  write(notice.text, x + 7 * s, y, x + w - 7 * s, y + h, "white", scale, "bankgothic", "center");
}

function drawOpponentCard(current: Round, width: number, height: number, s: number) {
  // clear of the radar on its left and of the middle of the screen on its right
  const radarRight = 138 * (width / REFERENCE_WIDTH);
  const speedometerLeft = width / 2 - 58 * s;
  const squareCropLeft = Math.max(0, (width - height) / 2);
  const x = Math.max(radarRight + 7 * s, squareCropLeft + 16 * s);
  const w = Math.min(180 * s, speedometerLeft - x - 7 * s);
  if (w < 80 * s) return;
  const compact = w < 140 * s;
  const h = 40 * s;
  const y = height - 58 * s;
  const contentX = x + (compact ? 35 : 43) * s;
  sao.rect(x, y, w, h, colour("black", 190));
  sao.rect(x, y, 2 * s, h, colour("cream", 245));
  write("VS", x + 5 * s, y + 4 * s, x + (compact ? 32 : 39) * s, y + h - 4 * s, "cream", 0.7 * s, "pricedown", "center", 1);
  write(current.opponent.name, contentX, y + 5 * s, x + w - 6 * s, y + 22 * s, "white", 0.38 * s, "bankgothic", "left");
  // no rating yet: the rounds won by each since the two met
  write(`${current.ownScore} - ${current.opponentScore}`, contentX, y + 21 * s, x + w - 6 * s, y + h - 3 * s, "gray", 0.3 * s, "bankgothic", "right");
}

function drawTimer(current: Round, now: number, width: number, height: number, s: number) {
  const remaining = clamp(current.endsAt - now, 0, current.endsAt - current.startAt);
  const squareCropRight = Math.min(width, (width + height) / 2);
  const x = width / 2 + 54 * s;
  const right = Math.min(x + 130 * s, squareCropRight - 48 * s);
  const y = height - 58 * s;
  write(clock(remaining), x, y, right, y + 40 * s, remaining <= 60000 ? "red" : "white", 0.64 * s, "bankgothic", "left", 2);
}

/** The game's own race countdown: its big numbers and its beeps, then its GO. */
function countdown(current: Round, now: number) {
  const left = current.startAt - now;
  const step = left > 0 ? Math.ceil(left / 1000) : 0;
  if (step === counted || left < -1000) return;
  counted = step;
  if (step > 0) {
    sao.bigText(`${step}`, 1000);
    sao.sound("countdown");
  } else {
    sao.bigText("GO!", 1000);
    sao.sound("go");
  }
}

function drawResult(shown: Result, now: number, width: number, s: number) {
  const fadeIn = clamp((now - shown.startedAt) / 250, 0, 1);
  const fadeOut = clamp((shown.expiresAt - now) / 250, 0, 1);
  const alpha = Math.floor(255 * Math.min(fadeIn, fadeOut));
  if (alpha <= 0) return;

  const headlineY = 116 * s;
  write(shown.won ? "Victory!" : "Defeat!", 0, headlineY, width, headlineY + 42 * s, shown.won ? "gold" : "red", 1.25 * s, "pricedown", "center", 2, alpha);

  // only the values are coloured: the labels stay grey
  const mark: Tint = shown.won ? "cream" : "red";
  const lines: Piece[][] = [
    [["Opponent: ", "gray"], [shown.opponent?.name ?? "Disconnected", "white"]],
    [["Vehicle: ", "gray"], [shown.vehicleName, "white"]],
    [["Result: ", "gray"], [causes[shown.cause] ?? shown.cause, mark]],
    [["Time: ", "gray"], [clock(shown.elapsedMs), "cream"]],
    [["Score: (You) ", "gray"], [`${shown.ownScore}`, "cream"], [" - ", "gray"], [`${shown.opponentScore}`, "white"]],
    [["Rating: ", "gray"], [`${shown.ratingMoved >= 0 ? "+" : ""}${shown.ratingMoved}`, mark]],
  ];
  const rematch = !shown.opponent ? ""
    : shown.ownRematch && shown.opponentRematch ? "Rematch accepted - preparing..."
    : shown.ownRematch ? "Rematch requested - waiting..."
    : shown.opponentRematch ? "Opponent requested a rematch - F6"
    : "Press F6 to request a rematch";

  const lineScale = 0.36 * s;
  const cell = lineScale * fonts.bankgothic.cell;
  let w = 220 * s;
  for (const line of lines) {
    w = Math.max(w, line.reduce((sum, [text]) => sum + sao.measure(text, cell, { font: "bankgothic" }), 0) + 24 * s);
  }
  w = Math.min(w, 300 * s);
  const h = (124 + Math.max(0, lines.length - 5) * 15) * s;
  const x = (width - w) / 2, y = 164 * s;
  sao.rect(x, y, w, h, colour("black", alpha * 0.76));
  lines.forEach((line, index) => {
    write(line, x + 12 * s, y + (8 + index * 15) * s, x + w - 12 * s, y + (22 + index * 15) * s, "white", lineScale, "bankgothic", "left", 0, alpha);
  });
  write(rematch, x + 8 * s, y + h - 35 * s, x + w - 8 * s, y + h - 6 * s, "cream", 0.32 * s, "bankgothic", "center", 0, alpha);

  // where to play, in the middle of the picture: it stays in a square cut of a recording
  const ctaY = y + h + 6 * s;
  const ctaHeight = 48 * s;
  const icon = 42 * s;
  sao.rect(x, ctaY, w, ctaHeight, colour("black", alpha * 0.88));
  sao.rect(x, ctaY, 2 * s, ctaHeight, colour("cream", alpha));
  const hasIcon = sao.image("bust-discord", x + 5 * s, ctaY + 3 * s, icon, icon, (0xffffff00 | alpha) >>> 0);
  const textX = x + (hasIcon ? 53 : 8) * s;
  write("PLAY WITH US:", textX, ctaY + 4 * s, x + w - 7 * s, ctaY + 21 * s, "cream", 0.34 * s, "bankgothic", "left", 0, alpha);
  write("discord.gg/gtabust", textX, ctaY + 20 * s, x + w - 7 * s, ctaY + 44 * s, "white", 0.38 * s, "bankgothic", "left", 1, alpha);
}

sao.on("frame", () => {
  const { width, height } = sao.screen;
  const s = Math.max(0.75, Math.min(width / REFERENCE_WIDTH, height / REFERENCE_HEIGHT));
  const now = sao.time();
  // BUST's screen takes the place of the game's own counters; the radar stays
  sao.hud(false);
  drawBrand(width, s);
  if (round) {
    if (!result) {
      drawOpponentCard(round, width, height, s);
      drawTimer(round, now, width, height, s);
      countdown(round, now);
      drawVehicleCondition(round, now, width, s);
    }
  } else drawAccountCard(now, width, s);
  drawProgress(now, width, s);
  if (result) drawResult(result, now, width, s);
  drawNotice(now, width, height, s);
});
