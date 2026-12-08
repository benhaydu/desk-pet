#include <Arduino.h>
#include <TFT_eSPI.h>
#include "fonts.h"
#include "fonttest.h"
#include "palette.h"

extern TFT_eSprite frame;

static const Rect ALL = {0, 0, 320, 240};
static const int REPS = 100; // per measurement, so one slow draw doesn't decide the number

static bool showing = false;
static bool clearPending = false;

// how long one drawString takes, averaged. Drawn where the page will cover it next frame
static unsigned long timeDraw(const char *text)
{
    unsigned long start = micros();
    for (int i = 0; i < REPS; i++)
    {
        frame.drawString(text, 20, 100);
    }
    return (micros() - start) / REPS;
}

// the same text three ways: the old font as the screens draw it now, then the new one
// blending its soft edges into a colour it's told, then into whatever is already there
static void compare(const char *what, const char *text, const GFXfont *old, Font font)
{
    releaseFont(frame);
    frame.setFreeFont(old);
    frame.setTextColor(pal::TEXT);
    unsigned long before = timeDraw(text);

    useFont(frame, font);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    unsigned long known = timeDraw(text);

    frame.setTextColor(pal::TEXT); // no background given: each soft edge pixel is read back from the sprite first
    unsigned long over = timeDraw(text);

    Serial.printf("  %-6s \"%s\": old %lu us, new %lu us on a known colour, %lu us over the picture\n",
                  what, text, before, known, over);
}

static void benchmark()
{
    uint8_t datum = frame.getTextDatum();
    frame.setTextDatum(TL_DATUM);

    Serial.println("fonts: time per drawString, average of 100");
    // the old fonts are the ones those spots use today: the timer's time and the song title
    // are 12 pt, the song times are 9 pt
    compare("time", "12:34", &FreeSansBold12pt7b, Font::Numbers);
    compare("title", "How Much Is Weed?", &FreeSansBold12pt7b, Font::Title);
    compare("label", "1:23", &FreeSansBold9pt7b, Font::Label);

    // switching is what the cache in fonts.cpp is for: it points the sprite at sizes that were
    // loaded at boot instead of reading them again. 1000 times, it's too quick to time once
    unsigned long start = micros();
    for (int i = 0; i < 1000; i++)
    {
        useFont(frame, i % 2 ? Font::Title : Font::Label);
    }
    Serial.printf("  switching font: %.2f us (loading all three at boot took %lu us, once)\n",
                  (micros() - start) / 1000.0f, fontsLoadUs());

    releaseFont(frame);
    frame.setTextDatum(datum);
}

void fontTestToggle()
{
    showing = !showing;
    if (showing)
    {
        benchmark();
        Serial.println("swatches, left to right: ground, track, text, quiet, eye, amber, plant, pot, pot rim, "
                       "rain, cloud, headband, cups. /fonts again closes it");
    }
    else
    {
        clearPending = true;
    }
}

bool fontTestActive()
{
    return showing;
}

void drawFontTest()
{
    if (!showing)
    {
        return;
    }
    uint8_t datum = frame.getTextDatum();
    frame.fillRect(0, 0, 320, 240, pal::GROUND);

    // numbers: the timer's time, and one in amber because amber means time
    useFont(frame, Font::Numbers);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    frame.setTextDatum(TL_DATUM);
    frame.drawString("12:34", 12, 8);
    frame.setTextColor(pal::AMBER, pal::GROUND);
    frame.setTextDatum(TR_DATUM);
    frame.drawString("0:59", 308, 8);

    // titles: a song and its artist, the artist in a colour like Now Playing's
    useFont(frame, Font::Title);
    frame.setTextDatum(TL_DATUM);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    frame.drawString("How Much Is Weed?", 12, 48);
    frame.setTextColor(pal::EYE, pal::GROUND);
    frame.drawString("Dominic Fike", 12, 70);

    // labels: the small words, then every kind of character so a missing one shows as a box
    useFont(frame, Font::Label);
    frame.setTextColor(pal::QUIET, pal::GROUND);
    frame.drawString("left    focus    TOR 3 - 2 MTL    Final", 12, 98);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    frame.drawString("Aa Gg Qq 0123456789 ()&!?'\"-/#%@", 12, 116);

    // his eyes in Leaf, at the size the timer's ring will have them
    frame.fillSmoothRoundRect(26, 142, 34, 44, 9, pal::EYE, pal::GROUND);
    frame.fillSmoothRoundRect(72, 142, 34, 44, 9, pal::EYE, pal::GROUND);

    // a progress bar with its times, like the bottom of Now Playing
    frame.fillSmoothRoundRect(124, 152, 184, 7, 3, pal::TRACK, pal::GROUND);
    frame.fillSmoothRoundRect(124, 152, 110, 7, 3, pal::AMBER, pal::TRACK);
    frame.setTextColor(pal::QUIET, pal::GROUND);
    frame.drawString("1:23", 124, 166);
    frame.setTextDatum(TR_DATUM);
    frame.drawString("3:45", 308, 166);

    // every palette colour, in the order the serial line lists them. The ground swatch gets an
    // outline, or it would vanish into the screen
    const uint16_t swatches[] = {pal::GROUND, pal::TRACK, pal::TEXT, pal::QUIET, pal::EYE, pal::AMBER, pal::PLANT,
                                 pal::POT, pal::POT_RIM, pal::RAIN, pal::CLOUD, pal::HEADBAND, pal::CUPS};
    for (int i = 0; i < 13; i++)
    {
        frame.fillRect(5 + i * 24, 206, 20, 20, swatches[i]);
    }
    frame.drawRect(5, 206, 20, 20, pal::TRACK);

    // the rest of the screens still use the old fonts, and a loaded smooth font would take over
    // their text too
    releaseFont(frame);
    frame.setTextDatum(datum);
}

bool fontTestTakeClear(Rect &out)
{
    if (!clearPending)
    {
        return false;
    }
    clearPending = false;
    out = ALL;
    return true;
}