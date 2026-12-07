// The gamemode's display scripts: JavaScript the server sends, run here by QuickJS (thirdparty/quickjs) with nothing
// but a small `sao` object: it draws on the screen and reads (the player's place, the server's clock, what the
// gamemode tells it), and can change nothing of the game, read no file and reach no network. Knows nothing of the
// game: it is told what it may read, and draws through the interface's rectangles (ui.cpp).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Every script is forgotten (the gamemode started again, or the connection ended).
void MpScriptReset(void);
// A script by its name, in place of the one of that name: run once now; what it registers with sao.on stays.
void MpScriptLoad(const char *name, const char *source, size_t length);
// Something the gamemode tells the scripts: the handlers of that name get the data (JSON).
void MpScriptTell(const char *name, const char *json, size_t length);
// What the scripts may read, each frame: where this game's player is and how it moves, and the server's clock (ms,
// negative when unknown).
void MpScriptSetPlayer(const float *position, const float *velocity, float heading, int inVehicle, int health,
                       int armour);
void MpScriptSetClock(double serverMs);
// What the player does, for the scripts' "key" ({key, down, repeat}), "click" ({x, y, button, down}), "wheel" (notches)
// and "text" (what was typed) handlers; where the mouse is, for sao.mouse.
void MpScriptKey(const char *key, int down, int repeat);
void MpScriptMouse(int x, int y);
void MpScriptClick(int button, int down);
void MpScriptWheel(int notches);
void MpScriptTyped(const char *text);
// 1 while a script has asked for the keyboard and the mouse (sao.focus(true)): a menu is open, the game isn't played.
int MpScriptFocused(void);
// The next thing a script says to the gamemode (sao.send): its name and its JSON, each ended by a 0; 1, or 0 when
// there is none.
int MpScriptTakeSent(char *name, size_t nameSize, char *json, size_t jsonSize);
// Runs the scripts' frame handlers, which draw, for a screen of that size (ui.cpp's MpUiBuild calls it).
void MpScriptDraw(int width, int height);

#ifdef __cplusplus
}
#endif
