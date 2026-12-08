// The interface drawn over the game: the chat, the kill feed, the names over the players. It knows nothing of the
// game: it's told what happened, and each frame it gives the rectangles to draw (ui.cpp), which the bridge draws
// with the game's renderer. Plain C declarations: the bridge is built as the game's units are.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// One rectangle to draw, in the screen's pixels: plain when page is -1, else textured from that page of the text's
// (MpUiPage), and tinted.
typedef struct MpUiQuad {
    float x0, y0, x1, y1;
    float u0, v0, u1, v1;
    int page;
    unsigned char red, green, blue, alpha;
} MpUiQuad;

// Two kinds of quad that aren't the text's pages: a line in one of the game's own fonts (`u0` is its place in
// MpUiGameTexts), which the bridge has the game write there, in order with the rest; and an image a gamemode sent
// (the page is MP_UI_PAGE_IMAGE plus its place in the images).
#define MP_UI_PAGE_GAME_TEXT -2
#define MP_UI_PAGE_IMAGE 1000
#define MP_UI_MAX_IMAGES 32

// The game's fonts, by the game's own numbers: its small text, its subtitles, its menus' (Bank Gothic), its titles'
// (Pricedown).
enum { MP_UI_FONT_GOTHIC = 0, MP_UI_FONT_SUBTITLES = 1, MP_UI_FONT_MENU = 2, MP_UI_FONT_TITLE = 3 };

typedef struct MpUiGameText {
    float x, y, size;  // its top left, and the height of a letter's cell in pixels
    int font, outline;
    unsigned char red, green, blue, alpha;
    char text[160];
} MpUiGameText;

// The lines in the game's fonts of the frame last built.
const MpUiGameText *MpUiGameTexts(int *count);
// How the interface learns how wide the game would write a line: the bridge gives it the game's answer.
void MpUiSetGameTextWidth(float (*width)(int font, float size, const char *text));
// An image a gamemode sent, by its name, as RGBA pixels (in place of the one of that name); all forgotten.
void MpUiImage(const char *name, const unsigned char *rgba, int width, int height);
void MpUiImagesClear(void);
// The images: how many, and one's pixels, with a number that changes when its pixels did.
int MpUiImages(void);
const unsigned char *MpUiImagePixels(int index, int *width, int *height, int *version);

// the keys the chat takes (MpUiKeyDown) are mp_client.h's MP_KEY_*

// Reads the fonts from the folder. 0 if they aren't there: nothing is drawn then.
int MpUiStart(const char *folder);
// A line said in the chat by the player of that id, and a line of the server's own (a player joined).
void MpUiChatLine(unsigned id, const char *name, const char *text);
void MpUiSystemLine(const char *text);
// A player came (1) or left (0): a line of the server's own, in the player's language.
void MpUiPresence(const char *name, int joined);
// A player died, by that player's weapon (killer 0, with an empty name, for nobody's).
void MpUiKill(unsigned killer, const char *killerName, int weapon, unsigned victim, const char *victimName);
// The names over the players, each frame: forgotten, then given one by one with where the player's head is on the
// screen and how far the player is.
void MpUiClearTags(void);
void MpUiTag(unsigned id, const char *name, float x, float y, float distance);
// The scores, shown while their key is held (MpUiKeyDown, MpUiKeyUp): the rows as the server last sent them, how
// many players are on, and which row is this game's player's.
typedef struct MpUiScore {
    unsigned id;
    const char *name;
    int kills, deaths, ping;
} MpUiScore;
void MpUiSetScores(const MpUiScore *rows, int count, int total, unsigned own);
// Whether the interface speaks French (the system's language)
int MpUiFrench(void);
int MpUiScoresShown(void);
void MpUiKeyUp(int key);
// A key went down. 1 if the chat took it and the game doesn't get it.
int MpUiKeyDown(int key);
// What the keyboard wrote (UTF-8), for the line being typed.
void MpUiTyped(const char *text);
// Whether a line is being typed: the keyboard then writes text.
int MpUiTyping(void);
// The next line the player sent, and 1; or 0 when there is none.
int MpUiTakeSent(char *text, int size);
// The frame's rectangles for a screen of that size, in the order to draw them; they stay until the next call.
const MpUiQuad *MpUiBuild(int width, int height, int *count);
// The text's pages: how many, a page's pixels (RGBA, MpUiPageSize a side), and whether it changed since last asked.
int MpUiPages(void);
int MpUiPageSize(void);
const unsigned char *MpUiPage(int page);
int MpUiPageChanged(int page);

#ifdef __cplusplus
}
#endif
