// What a display script draws with (script.cpp), in the screen's pixels, while ui.cpp builds a frame: the same
// rectangles and text as the chat's. A colour is 0xRRGGBBAA.
#pragma once

// A rectangle, its corners rounded by that many pixels (0: square).
void MpUiDrawRect(float x0, float y0, float x1, float y1, int radius, unsigned colour);
// A line of text, its top left there; bold or not. Returns its width.
float MpUiDrawText(bool bold, int pixels, const char *text, float x, float y, unsigned colour);
float MpUiTextWidth(bool bold, int pixels, const char *text);
// A line in one of the game's own fonts (ui.h's MP_UI_FONT_*), its top left there, `size` the height of a letter's
// cell in pixels, with a black edge of `outline` pixels. Returns its width.
float MpUiDrawGameText(int font, float size, const char *text, float x, float y, unsigned colour, int outline);
float MpUiGameTextWidth(int font, float size, const char *text);
// An image the gamemode sent, by its name, stretched over that rectangle and tinted. False when there is none.
bool MpUiDrawImage(const char *name, float x0, float y0, float x1, float y1, unsigned colour);
