#include <Arduino.h>
#include <TFT_eSPI.h>
#include "eyes.h" // REGION_Y and REGION_H
#include "headline.h"
#include "palette.h"
#include "fonts.h"

extern TFT_eSprite frame;

// the strip below the face, the face loop never draws here
static const int STRIP_Y = REGION_Y + REGION_H; // first row below the face (195)
static const int STRIP_H = 240 - STRIP_Y;       // the rest of the screen (45)
static const int STRIP_W = 320;
static const int MARGIN = 8; // keep text off the very edge

// how long a headline stays up: a base, plus a bit more for longer ones, with a cap
static const unsigned long HOLD_BASE_MS = 3000;
static const unsigned long HOLD_PER_CHAR_MS = 100;
static const unsigned long HOLD_MAX_MS = 7000;


// on one line if one of these fits, biggest first. 36 px has capitals as tall as the old
// FreeSans 18pt, so short headlines look like they used to
static const Font ONE_LINE[] = {Font::Headline, Font::HeadlineMid, Font::HeadlineSmall};
// otherwise two lines, in the first of these where both halves fit. A 55-character answer
// (the server's limit) usually fits at 20 px
static const Font TWO_LINES[] = {Font::HeadlineSmall, Font::Title, Font::Label};
// baseline to baseline for two lines of each, tighter than the font's own line height so
// both fit the 45 px strip
static const int LINE_PITCH[] = {21, 19, 15};

static const int MAX_W = STRIP_W - 2 * MARGIN;

static char text[56];
static int split = -1; // where the second line starts, -1 when it's all on one line
static Font chosenFont;
static int pitch = 0;
static bool showing = false;
static bool dirty = false;
static unsigned long shownAt = 0;
static unsigned long holdMs = 0;

// the most even place to break text into two lines that both fit in the current font:
// the space that makes the wider of the two lines as narrow as possible. -1 if none works
static int bestSplit()
{
    char first[sizeof(text)];
    int best = -1;
    int bestWidth = MAX_W + 1;
    for (int i = 1; text[i] != '\0'; i++)
    {
        if (text[i] != ' ')
        {
            continue;
        }
        snprintf(first, sizeof(first), "%.*s", i, text);
        int w = max(frame.textWidth(first), frame.textWidth(text + i + 1));
        if (w < bestWidth)
        {
            best = i + 1;
            bestWidth = w;
        }
    }
    return best;
}

void headlineShow(const char *t)
{
    snprintf(text, sizeof(text), "%s", t);

    // the biggest size it fits on one line, else the biggest it fits on two, else the
    // smallest two lines, cut off at the edges if even that doesn't fit
    split = -1;
    bool fitted = false;
    for (Font f : ONE_LINE)
    {
        useFont(frame, f);
        if (frame.textWidth(text) <= MAX_W)
        {
            chosenFont = f;
            fitted = true;
            break;
        }
    }
    for (size_t i = 0; !fitted && i < sizeof(TWO_LINES) / sizeof(TWO_LINES[0]); i++)
    {
        useFont(frame, TWO_LINES[i]);
        split = bestSplit();
        chosenFont = TWO_LINES[i];
        pitch = LINE_PITCH[i];
        fitted = split > 0;
    }
    releaseFont(frame);

    // longer headlines get a little longer on screen
    holdMs = HOLD_BASE_MS + HOLD_PER_CHAR_MS * strlen(text);
    if (holdMs > HOLD_MAX_MS)
    {
        holdMs = HOLD_MAX_MS;
    }

    showing = true;
    shownAt = millis();
    dirty = true;
}

void updateHeadline()
{
    if (showing && millis() - shownAt >= holdMs)
    {
        headlineHide();
    }
}

void drawHeadline(Rect pushed)
{
    // the main push cleared the strip under it (a timer or the music screen leaving wipes a
    // big box for a few frames), so the text has to go back on, or it's gone until it changes
    bool covered = pushed.y + pushed.h > STRIP_Y && pushed.y < STRIP_Y + STRIP_H &&
                   pushed.x < STRIP_W && pushed.x + pushed.w > 0;
    if (showing && covered)
    {
        dirty = true;
    }

    if (!dirty)
    {
        return;
    }

    frame.fillRect(0, STRIP_Y, STRIP_W, STRIP_H, pal::GROUND);

    if (showing)
    {
        useFont(frame, chosenFont);
        frame.setTextColor(pal::TEXT, pal::GROUND);
        frame.setTextDatum(MC_DATUM);
        int mid = STRIP_Y + STRIP_H / 2;
        if (split < 0)
        {
            frame.drawString(text, STRIP_W / 2, mid);
        }
        else
        {
            char first[sizeof(text)];
            snprintf(first, sizeof(first), "%.*s", split - 1, text); // up to the space
            frame.drawString(first, STRIP_W / 2, mid - pitch / 2);
            frame.drawString(text + split, STRIP_W / 2, mid + (pitch + 1) / 2);
        }
        releaseFont(frame);
    }

    // send just the strip to the screen, whether we drew text or only cleared it
    frame.pushSprite(0, STRIP_Y, 0, STRIP_Y, STRIP_W, STRIP_H);
    dirty = false;
}

bool headlineActive()
{
    return showing;
}

void headlineHide()
{
    // drawHeadline does the actual clearing next frame
    showing = false;
    dirty = true;
}