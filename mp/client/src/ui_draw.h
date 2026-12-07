// What a display script draws with (script.cpp), in the screen's pixels, while ui.cpp builds a frame: the same
// rectangles and text as the chat's. A colour is 0xRRGGBBAA.
#pragma once

// A rectangle, its corners rounded by that many pixels (0: square).
void MpUiDrawRect(float x0, float y0, float x1, float y1, int radius, unsigned colour);
// A line of text, its top left there; bold or not. Returns its width.
float MpUiDrawText(bool bold, int pixels, const char *text, float x, float y, unsigned colour);
float MpUiTextWidth(bool bold, int pixels, const char *text);
