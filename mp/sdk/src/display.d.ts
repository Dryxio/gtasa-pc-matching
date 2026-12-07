// What a display script has: the `sao` object, and the language. Nothing else: no file, no network, no module.
// A display script runs in each player's game (QuickJS, mp/client/src/script.cpp); it draws and reads, and can
// change nothing of the game. Put `/// <reference path="../../sdk/src/display.d.ts" />` at its top for the types.

/** "#rgb", "#rrggbb", "#rrggbbaa", or a number 0xRRGGBBAA */
type SaoColour = string | number;
/** the game's own fonts: its small text, its subtitles, its menus' (Bank Gothic), its titles' (Pricedown) */
type SaoFont = "gothic" | "subtitles" | "bankgothic" | "pricedown";

interface Sao {
  /** every frame, with the seconds since the last one: the only place where drawing shows */
  on(event: "frame", handler: (seconds: number) => void): void;
  /** what the gamemode tells (`player.tell(name, data)`, `server.tell(name, data)`) */
  on(event: string, handler: (data: any) => void): void;
  /** a rectangle, in the screen's pixels from its top left; `radius` rounds its corners */
  rect(x: number, y: number, width: number, height: number, colour?: SaoColour, radius?: number): void;
  /**
   * a line of text, its top left at (x, y), or its top middle or top right with `align`; gives its width. With
   * `font` it is written in one of the game's own fonts (ASCII only), `size` then the height of a letter's cell
   * (a capital is about two thirds of it), with a black edge of `outline` pixels
   */
  text(
    text: string, x: number, y: number, size?: number, colour?: SaoColour,
    options?: { align?: "left" | "center" | "right"; bold?: boolean; font?: SaoFont; outline?: number },
  ): number;
  /** an image the gamemode gave (`server.addDisplayImage(name, file)`), stretched over the rectangle, tinted by `colour`; false while it has none of that name */
  image(name: string, x: number, y: number, width: number, height: number, colour?: SaoColour): boolean;
  /** the game's own counters (health, weapon, money, clock, the names of places and vehicles) shown or hidden; its radar stays */
  hud(on: boolean): void;
  /** one of the game's own sounds: a countdown's beep, its GO, a checkpoint passed, a record */
  sound(name: "countdown" | "go" | "checkpoint" | "record"): void;
  /** the game's own big text in the middle of the screen, as a race's 3, 2, 1, GO, for that long (ASCII only) */
  bigText(text: string, ms?: number): void;
  /** the game's own line at the bottom of the screen, as a mission's, for that long (ASCII only; "" takes it away) */
  subtitle(text: string, ms?: number): void;
  /** the game's own help box at the top left, shown a few seconds (ASCII only; "" takes it away) */
  helpText(text: string): void;
  /** the game's radar shown or hidden */
  radar(on: boolean): void;
  /**
   * where a place of the world is on the screen (pixels) and how far from the camera (metres); null when it is
   * behind the camera. For a title over somebody, a prompt at a door.
   */
  project(x: number, y: number, z: number): { x: number; y: number; distance: number } | null;
  /** a key pressed or let go, by its name in small letters ("return", "escape", "up", "a", "f1", "space"); not while a line is typed in the chat */
  on(event: "key", handler: (event: { key: string; down: boolean; repeat: boolean }) => void): void;
  /** a mouse button pressed or let go, while the script has the keyboard and the mouse (`focus`) */
  on(event: "click", handler: (event: { x: number; y: number; button: "left" | "right" | "middle"; down: boolean }) => void): void;
  /** the wheel, in notches (up is positive), and what is typed, while the script has the keyboard and the mouse */
  on(event: "wheel", handler: (notches: number) => void): void;
  on(event: "text", handler: (text: string) => void): void;
  /**
   * Takes the keyboard and the mouse for a menu (the pointer shows, the game isn't played), or gives them back.
   * The game goes on meanwhile: it is never paused.
   */
  focus(on: boolean): void;
  /**
   * Says something to the gamemode (`server.onSignal(name, (player, data) => ...)`): 60 letters of name, 1000 bytes
   * of JSON, twenty a second. False when it wasn't taken.
   */
  send(name: string, data?: unknown): boolean;
  /** how wide the text would be */
  measure(text: string, size?: number, bold?: boolean | { font: SaoFont }): number;
  /** the server's clock in milliseconds, the one the gamemode's times are on; -1 while unknown */
  time(): number;
  /** a line in the game's log */
  log(...parts: unknown[]): void;
  /** the screen's size in pixels; `scale` is its height over 900, what the chat is drawn to */
  readonly screen: { width: number; height: number; scale: number };
  /** where the pointer is, in the screen's pixels; `focused`: a script has the keyboard and the mouse */
  readonly mouse: { x: number; y: number };
  readonly focused: boolean;
  /** this game's player: where it is, its speed in metres a second */
  readonly player: {
    x: number; y: number; z: number; heading: number; speed: number;
    inVehicle: boolean; health: number; armour: number;
    /** the vehicle it drives: its health as the game has it (1000 new, burning under 250) and its model; -1 on foot */
    vehicleHealth: number; vehicleModel: number;
  };
}

declare const sao: Sao;
