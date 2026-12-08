#pragma once
#include "eyes.h" // Rect

// test only: /fonts covers the screen with the new fonts and colours, to check sizes on the
// real panel, and prints how long text takes to draw with the old fonts and the new ones
void fontTestToggle();              // opens it (and runs the timing) or closes it
bool fontTestActive();
void drawFontTest();                // once per frame while it's open, last, over everything
bool fontTestTakeClear(Rect &out);  // true once after it closes, with the area to wipe