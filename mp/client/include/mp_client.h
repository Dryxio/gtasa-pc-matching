// mp/client's interface to the game: the only header a hook includes (mp/README.md, "Hooks"). Plain C declarations,
// as the game's units are built as C++98.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// once, when the game's renderer has started
void MpClientStart(void);
// once a turn of the main loop while a game is being played
void MpClientFrame(void);
// once, before the game shuts down
void MpClientStop(void);

// The keyboard, for the chat (the window layer calls these, platform/window_sdl2.cpp).
// (MP_KEY_PASSENGER: gets into the nearest vehicle as a passenger)
// (MP_KEY_LOCK: the driver locks its vehicle's doors, or unlocks them)
enum { MP_KEY_OTHER = 0, MP_KEY_OPEN, MP_KEY_ENTER, MP_KEY_ESCAPE, MP_KEY_BACKSPACE, MP_KEY_SCORES, MP_KEY_PASSENGER, MP_KEY_LOCK };
// A key went down. 1 if the chat took it: the game doesn't get it then.
int MpClientKeyDown(int key);
// A key came up: the scores are shown while theirs is held.
void MpClientKeyUp(int key);
// What the keyboard wrote (UTF-8) while a line is being typed.
void MpClientTyped(const char *text);
// Whether a line is being typed: the keyboard then writes text, and the game gets no key.
int MpClientTyping(void);
// A key by its name (SDL's, in small letters: "return", "escape", "up", "a", "f1", "space"), pressed or let go, for
// the gamemode's display scripts. 1 when a script's menu has the keyboard: the key isn't the game's.
int MpClientKey(const char *name, int down, int repeat);
// Where the mouse is, in the game's pixels; a button (0 left, 1 right, 2 middle) pressed or let go; the wheel.
void MpClientMouse(int x, int y);
void MpClientMouseButton(int button, int down);
void MpClientWheel(int notches);
// 1 while a script's menu is open: the pointer is shown and free, and the mouse isn't the game's.
int MpClientPointing(void);

#ifdef __cplusplus
}
#endif
