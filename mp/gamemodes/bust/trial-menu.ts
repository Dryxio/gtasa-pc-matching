/// <reference path="../../sdk/src/display.d.ts" />
// The time trials' menu, run in the player's game: /trial with no course, or F2, opens it; the arrows or the mouse
// choose a course, Enter or the button starts it, Escape closes it. Drawn as BUST's MTA server draws it (its
// client/trial_menu.lua: the same places, sizes and colours), in the game's fonts. It only asks: trial.ts decides.

interface Course {
  id: string; name: string; vehicle: string; checkpoints: number;
  best: { timeMs: number; rank: number | null } | null;
  competitors: number;
  target: { name: string; timeMs: number; hasGhost: boolean };
  top: { name: string; timeMs: number }[];
}
interface Box { x: number; y: number; w: number; h: number }

let courses: Course[] | null = null;
let ghost = true;
let chosen = 0;
let starting = false;
/** what can be clicked, where it was last drawn */
let buttons: (Box & { action: "course" | "ghost" | "start"; index?: number })[] = [];

const palette = {
  black: [7, 7, 7], cream: [244, 199, 58], white: [238, 238, 238], muted: [145, 145, 150], blue: [70, 175, 255],
  green: [80, 220, 135],
} as const;
type Tint = keyof typeof palette;
const colour = (name: Tint, alpha = 255) => {
  const [red, green, blue] = palette[name];
  return ((red << 24) | (green << 16) | (blue << 8) | Math.round(alpha)) >>> 0;
};
const two = (value: number) => `${Math.floor(value)}`.padStart(2, "0");
const clock = (ms: number | undefined) => {
  if (ms === undefined) return "--:--.---";
  const whole = Math.max(0, Math.floor(ms));
  return `${two(whole / 60000)}:${two((whole % 60000) / 1000)}.${`${whole % 1000}`.padStart(3, "0")}`;
};

// the game's fonts against MTA's (see bust-hud.ts)
const fonts = { bankgothic: { cell: 30, middle: 0.635 }, pricedown: { cell: 24, middle: 0.575 } } as const;
type Font = keyof typeof fonts;
/** A line in a box as MTA's dxDrawText: centred up and down, made smaller if it is too wide for the box. */
function write(
  text: string, x: number, y: number, w: number, h: number, tint: number, scale: number,
  font: Font = "bankgothic", align: "left" | "center" | "right" = "left",
) {
  let size = scale * fonts[font].cell;
  let width = sao.measure(text, size, { font });
  if (width > w && width > 0) {
    size *= w / width;
    width = w;
  }
  const left = align === "left" ? x : align === "right" ? x + w - width : x + (w - width) / 2;
  sao.text(text, left, y + h / 2 - size * fonts[font].middle, size, tint, { font });
}
const inside = (box: Box) =>
  sao.mouse.x >= box.x && sao.mouse.x <= box.x + box.w && sao.mouse.y >= box.y && sao.mouse.y <= box.y + box.h;

function close() {
  courses = null;
  starting = false;
  sao.focus(false);
}
function start() {
  if (!courses?.[chosen] || starting) return;
  starting = true;
  sao.send("trial:pick", { course: courses[chosen].id });
}

sao.on("menu:courses", (data: { ghost: boolean; courses: Course[] }) => {
  courses = data.courses;
  ghost = data.ghost;
  chosen = 0;
  starting = false;
  sao.focus(true);
});
sao.on("menu:ghost", (shown: boolean) => {
  ghost = shown;
});
sao.on("trial:start", close);

sao.on("key", ({ key, down }: { key: string; down: boolean }) => {
  if (!down) return;
  if (!courses) {
    if (key === "f2") sao.send("menu:ask");
    return;
  }
  if (key === "escape" || key === "f2" || key === "f9") close();
  else if (key === "up") chosen = Math.max(0, chosen - 1);
  else if (key === "down") chosen = Math.min(courses.length - 1, chosen + 1);
  else if (key === "return") start();
});
sao.on("wheel", (notches: number) => {
  if (courses) chosen = Math.max(0, Math.min(courses.length - 1, chosen - Math.sign(notches)));
});
sao.on("click", ({ button, down }: { button: string; down: boolean }) => {
  if (!courses || !down || button !== "left") return;
  const hit = buttons.find(inside);
  if (!hit) return;
  if (hit.action === "course") chosen = hit.index ?? 0;
  else if (hit.action === "start") start();
  else sao.send("trial:ghost");
});

sao.on("frame", () => {
  if (!courses) return;
  const { width: sw, height: sh } = sao.screen;
  const scale = Math.min(Math.max(sh / 1080, 0.72), 1.08);
  const width = Math.min(1060 * scale, sw - 36), height = Math.min(720 * scale, sh - 36);
  const x = (sw - width) / 2, y = (sh - height) / 2;
  const leftWidth = 330 * scale;
  sao.rect(x, y, width, height, colour("black", 246));
  sao.rect(x, y, 6 * scale, height, colour("cream"));
  write("BUST TIME TRIALS", x + 28 * scale, y + 15 * scale, width - 56 * scale, 42 * scale, colour("cream"), 1.2 * scale, "pricedown", "center");
  write("Pick a route, chase an achievable rival, climb the standings.", x + 28 * scale, y + 55 * scale, width - 56 * scale, 28 * scale, colour("muted"), 0.68 * scale, "bankgothic", "center");

  buttons = [];
  courses.forEach((course, index) => {
    const row = { x: x + 24 * scale, y: y + (102 + index * 88) * scale, w: leftWidth - 36 * scale, h: 74 * scale };
    const selected = index === chosen, hovered = inside(row);
    sao.rect(row.x, row.y, row.w, row.h, selected || hovered ? colour("cream", selected ? 42 : 24) : colour("white", 10));
    write(course.name, row.x + 13 * scale, row.y + 7 * scale, row.w - 26 * scale, 25 * scale, colour(selected ? "cream" : "white"), 0.76 * scale);
    write(`${course.vehicle} - ${course.checkpoints} CP`, row.x + 13 * scale, row.y + 35 * scale, row.w - 26 * scale, 23 * scale, colour("muted"), 0.61 * scale);
    buttons.push({ ...row, action: "course", index });
  });

  const course = courses[chosen];
  if (course) {
    const contentX = x + leftWidth + 22 * scale, contentY = y + 101 * scale;
    const contentWidth = width - leftWidth - 46 * scale;
    write(course.name, contentX, contentY, contentWidth, 34 * scale, colour("white"), 0.94 * scale, "pricedown");
    const bestColumnWidth = contentWidth * 0.64;
    const labelWidth = sao.measure("PERSONAL BEST", 0.61 * scale * fonts.bankgothic.cell, { font: "bankgothic" }) + 14 * scale;
    write("PERSONAL BEST", contentX, contentY + 42 * scale, labelWidth, 30 * scale, colour("muted"), 0.61 * scale);
    const rank = course.best?.rank ? `  No.${course.best.rank}` : "";
    write(`${clock(course.best?.timeMs)}${rank}`, contentX + labelWidth, contentY + 42 * scale, Math.max(1, bestColumnWidth - labelWidth), 30 * scale, colour("blue"), 0.68 * scale);
    write(`${course.competitors} COMPETITORS`, contentX + bestColumnWidth, contentY + 42 * scale, contentWidth - bestColumnWidth, 30 * scale, colour("muted"), 0.66 * scale, "bankgothic", "right");
    write(`CURRENT RIVAL  ${course.target.name}  -  ${clock(course.target.timeMs)}`, contentX, contentY + 78 * scale, contentWidth, 34 * scale, colour("green"), 0.75 * scale);
    const ghostState = course.target.hasGhost && ghost ? "GHOST READY - Beat it to unlock the next rival"
      : course.target.hasGhost ? "GHOST HIDDEN - TARGET CLOCK ACTIVE"
      : "TARGET CLOCK - No ghost recorded for this rival yet";
    write(ghostState, contentX, contentY + 110 * scale, contentWidth, 24 * scale, colour("muted"), 0.6 * scale);

    write("TOP 10", contentX, contentY + 151 * scale, contentWidth, 28 * scale, colour("cream"), 0.74 * scale);
    for (let index = 0; index < 10; index++) {
      const entry = course.top[index];
      const rowY = contentY + (179 + index * 28) * scale;
      sao.rect(contentX, rowY, contentWidth, 25 * scale, colour("white", index % 2 === 1 ? 8 : 3));
      write(`${index + 1}.`, contentX + 8 * scale, rowY, 42 * scale, 25 * scale, colour("muted"), 0.58 * scale);
      write(entry?.name ?? "-", contentX + 52 * scale, rowY, contentWidth - 200 * scale, 25 * scale, colour(entry ? "white" : "muted"), 0.61 * scale);
      write(clock(entry?.timeMs), contentX + contentWidth - 160 * scale, rowY, 150 * scale, 25 * scale, colour(entry ? "blue" : "muted"), 0.61 * scale, "bankgothic", "right");
    }

    const preferenceY = y + height - 111 * scale;
    const auto = { x: contentX, y: preferenceY, w: 145 * scale, h: 27 * scale };
    const ghostBox = { x: contentX + 153 * scale, y: preferenceY, w: 140 * scale, h: 27 * scale };
    sao.rect(auto.x, auto.y, auto.w, auto.h, colour("cream", 55));
    write("AUTO RIVAL", auto.x, auto.y, auto.w, auto.h, colour("cream"), 0.57 * scale, "bankgothic", "center");
    sao.rect(ghostBox.x, ghostBox.y, ghostBox.w, ghostBox.h, inside(ghostBox) ? colour("cream", 45) : colour("white", 14));
    write(ghost ? "GHOST ON" : "GHOST OFF", ghostBox.x, ghostBox.y, ghostBox.w, ghostBox.h, colour(ghost ? "blue" : "muted"), 0.57 * scale, "bankgothic", "center");
    buttons.push({ ...ghostBox, action: "ghost" });
    const hintX = ghostBox.x + ghostBox.w + 10 * scale;
    write("MATCHED TO YOUR LEVEL", hintX, preferenceY, contentX + contentWidth - hintX, 27 * scale, colour("muted"), 0.48 * scale, "bankgothic", "right");

    const startBox = { x: contentX, y: y + height - 70 * scale, w: contentWidth, h: 44 * scale };
    sao.rect(startBox.x, startBox.y, startBox.w, startBox.h, inside(startBox) ? colour("cream") : colour("cream", 215));
    write(starting ? "STARTING..." : "START THIS TRIAL", startBox.x, startBox.y, startBox.w, startBox.h, colour("black"), 0.82 * scale, "bankgothic", "center");
    buttons.push({ ...startBox, action: "start" });
  }
  write("ARROWS / MOUSE - ENTER TO START - ESC TO CLOSE", x + 24 * scale, y + height - 28 * scale, leftWidth - 36 * scale, 20 * scale, colour("muted"), 0.55 * scale, "bankgothic", "center");
});
