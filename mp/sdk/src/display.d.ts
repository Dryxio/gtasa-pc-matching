// What a display script has: the `sao` object, and the language. Nothing else: no file, no network, no module.
// A display script runs in each player's game (QuickJS, mp/client/src/script.cpp); it draws and reads, and can
// change nothing of the game. Put `/// <reference path="../../sdk/src/display.d.ts" />` at its top for the types.

/** "#rgb", "#rrggbb", "#rrggbbaa", or a number 0xRRGGBBAA */
type SaoColour = string | number;

interface Sao {
  /** every frame, with the seconds since the last one: the only place where drawing shows */
  on(event: "frame", handler: (seconds: number) => void): void;
  /** what the gamemode tells (`player.tell(name, data)`, `server.tell(name, data)`) */
  on(event: string, handler: (data: any) => void): void;
  /** a rectangle, in the screen's pixels from its top left; `radius` rounds its corners */
  rect(x: number, y: number, width: number, height: number, colour?: SaoColour, radius?: number): void;
  /** a line of text, its top left at (x, y), or its top middle or top right with `align`; gives its width */
  text(
    text: string, x: number, y: number, size?: number, colour?: SaoColour,
    options?: { align?: "left" | "center" | "right"; bold?: boolean },
  ): number;
  /** how wide the text would be */
  measure(text: string, size?: number, bold?: boolean): number;
  /** the server's clock in milliseconds, the one the gamemode's times are on; -1 while unknown */
  time(): number;
  /** a line in the game's log */
  log(...parts: unknown[]): void;
  /** the screen's size in pixels; `scale` is its height over 900, what the chat is drawn to */
  readonly screen: { width: number; height: number; scale: number };
  /** this game's player: where it is, its speed in metres a second */
  readonly player: {
    x: number; y: number; z: number; heading: number; speed: number;
    inVehicle: boolean; health: number; armour: number;
  };
}

declare const sao: Sao;
