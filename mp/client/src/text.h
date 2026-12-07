// The interface's text: UTF-8 laid out as textured rectangles, letters from Inter (thirdparty/stb_truetype.h) and
// emoji in colour from Noto Color Emoji, both read from mp/client/assets at run time. Nothing of the game's is
// used here: the pages are plain pixels, which the bridge puts in textures of the game's (ui.cpp).
#pragma once

#include <stdint.h>
#include <vector>

// a page is a square of RGBA pixels, this many a side
#define MP_TEXT_PAGE 1024

enum MpTextFont { MP_TEXT_REGULAR = 0, MP_TEXT_SEMIBOLD = 1, MP_TEXT_FONTS };

// One rectangle to draw: where on the screen, and where in which page. A letter is white with the letter's shape as
// alpha, to be tinted; an emoji has its own colours.
struct MpTextQuad {
    float x0, y0, x1, y1;
    float u0, v0, u1, v1;
    int page;
    bool colour;
};

// Reads the fonts from the folder. False if a font is missing (nothing is drawn then).
bool MpTextInit(const char *folder);
// Lays out one line of UTF-8 in that font at that height in pixels, its top left at (x, y), and adds its rectangles
// to `quads` (none added when it's NULL: a measure). No more than `limit` pixels wide: what doesn't fit is left out
// (0 for no limit). Returns the line's width.
float MpTextLine(int font, int pixels, const char *text, float x, float y, float limit, std::vector<MpTextQuad> *quads);
// A white disc of that radius in pixels, its edge smoothed, for the corners of a rounded rectangle: where it is in
// which page (the quad's place on the screen isn't filled in). False if there is no room for it.
bool MpTextDisc(int radius, MpTextQuad *quad);
// The height of a line of that size, top to bottom.
float MpTextLineHeight(int pixels);
// The pages so far.
int MpTextPages();
const uint8_t *MpTextPage(int page);
// Whether the page changed since this was last asked.
bool MpTextPageChanged(int page);
// The number of bytes of the UTF-8 character that starts at `text` (1 for a byte that starts none).
int MpTextCharBytes(const char *text);
