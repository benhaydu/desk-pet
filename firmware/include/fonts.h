#pragma once
#include <TFT_eSPI.h>

// the night console's smooth fonts, kept in flash (see tools/make_fonts.py).
//
// The library's loadFont reads every letter's sizes out of flash into RAM, about 0.6 ms, and a
// sprite only holds one font at a time. So they're all are loaded once at boot and kept, and
// useFont just points the sprite at the one it wants, which takes a microsecond.
// That means: never call loadFont or unloadFont on a sprite yourself. The library's unload
// frees the sizes it was pointed at, and those belong to the cache here.
//
// While a smooth font is in use on a sprite, ALL its text uses it, even after setFreeFont: the
// library checks for a smooth font first. So call releaseFont when done, until no screen uses
// the old fonts
enum class Font
{
    Numbers,       // Space Grotesk 36 px, digits : - . only, for times and scores
    Title,         // Inter SemiBold 17 px
    Label,         // Inter Medium 12 px, equal-width digits
    Headline,      // Inter SemiBold 36 px, the strip under the face: short ones
    HeadlineMid,   // 28 px, when 36 doesn't fit
    HeadlineSmall, // 20 px, a full 30-character answer
};

void fontsInit(TFT_eSPI &loader);          // once in setup, after the sprite exists
void useFont(TFT_eSPI &target, Font font); // switch to it, does nothing if it's already in use
void releaseFont(TFT_eSPI &target);        // back to whatever setFreeFont or setTextFont says
unsigned long fontsLoadUs();               // how long fontsInit took, for /fonts