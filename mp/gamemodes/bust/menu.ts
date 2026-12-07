/// <reference path="../../sdk/src/display.d.ts" />
// The courses' menu, run in the player's game: /trial with no course, or F2, opens it; the arrows and Enter, or
// the mouse, pick a course; Escape closes it. It only asks: trial.ts decides, as for a command.

interface Row { id: string; name: string; checkpoints: number; best: number | null; medal: string }

let rows: Row[] | null = null;
let chosen = 0;
// where each row was last drawn, for the mouse
let boxes: { x: number; y: number; width: number; height: number }[] = [];
let mouse = { x: -1, y: -1 };
// frames since it opened: the pointer is put in the middle of the screen then, which isn't the player's choice
let frames = 0;

const clock = (ms: number) => `${Math.floor(ms / 60000)}:${((ms % 60000) / 1000).toFixed(3).padStart(6, "0")}`;
const medals: Record<string, string> = { NEON: "#7df9ff", GOLD: "#ffd24a", SILVER: "#d5dbe3", BRONZE: "#d98a4e" };

function close() {
  rows = null;
  sao.focus(false);
}
function pick(index: number) {
  if (!rows || !rows[index]) return;
  sao.send("trial:pick", { course: rows[index].id });
  close();
}
function under(x: number, y: number) {
  return boxes.findIndex((box) => x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height);
}

sao.on("menu:courses", (data: Row[]) => {
  rows = data;
  chosen = 0;
  frames = 0;
  sao.focus(true);
});
sao.on("trial:start", close);

sao.on("key", ({ key, down }) => {
  if (!down) return;
  if (!rows) {
    if (key === "f2") sao.send("menu:ask");
    return;
  }
  if (key === "escape" || key === "f2") close();
  else if (key === "up") chosen = (chosen + rows.length - 1) % rows.length;
  else if (key === "down") chosen = (chosen + 1) % rows.length;
  else if (key === "return") pick(chosen);
});
sao.on("click", ({ x, y, button, down }) => {
  if (!rows || !down || button !== "left") return;
  const index = under(x, y);
  if (index >= 0) pick(index);
});

sao.on("frame", () => {
  if (!rows) return;
  const { width, height, scale: s } = sao.screen;
  const rowHeight = 46 * s;
  const panelWidth = 460 * s;
  const panelHeight = 74 * s + rows.length * rowHeight + 34 * s;
  const left = (width - panelWidth) / 2;
  const top = (height - panelHeight) / 2;
  sao.rect(0, 0, width, height, "#00000066");
  sao.rect(left, top, panelWidth, panelHeight, "#0d1117f2", 14 * s);
  sao.text("TIME TRIALS", left + 24 * s, top + 22 * s, 22 * s, "#ffffff", { bold: true });

  // the mouse chooses when it moves, so that it doesn't take the choice back from the arrows by lying on a row
  if (sao.mouse.x !== mouse.x || sao.mouse.y !== mouse.y) {
    mouse = { x: sao.mouse.x, y: sao.mouse.y };
    const hovered = under(mouse.x, mouse.y);
    if (hovered >= 0 && frames > 5) chosen = hovered;
  }
  frames++;
  boxes = [];
  rows.forEach((row, index) => {
    const y = top + 66 * s + index * rowHeight;
    const box = { x: left + 12 * s, y, width: panelWidth - 24 * s, height: rowHeight - 6 * s };
    boxes.push(box);
    sao.rect(box.x, box.y, box.width, box.height, index === chosen ? "#2f81f7" : "#161b22", 8 * s);
    sao.text(row.name, box.x + 14 * s, y + 10 * s, 17 * s, "#ffffff", { bold: true });
    const right = box.x + box.width - 14 * s;
    if (row.best === null) {
      sao.text(`${row.checkpoints} checkpoints`, right, y + 11 * s, 15 * s, "#9aa7b4", { align: "right" });
    } else {
      const colour = index === chosen ? "#ffffff" : medals[row.medal] ?? "#c9d1d9";
      sao.text(clock(row.best), right, y + 10 * s, 17 * s, colour, { align: "right", bold: true });
    }
  });
  sao.text("Up / Down and Enter, or click.  Esc closes.", left + 24 * s, top + panelHeight - 30 * s, 13 * s, "#9aa7b4");
});
