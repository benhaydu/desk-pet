#include <Arduino.h>
#include <TFT_eSPI.h>
#include "colors.h"
#include "panel.h"
#include "palette.h"
#include "fonts.h"

// your own team images, if you've made them. tools/make_team_icons.py writes this file from
// PNGs in firmware/icons/, and both are gitignored, so anyone else building the repo
// just gets the drawn icons
#if __has_include("team_icons.h")
#include "team_icons.h"
#define HAVE_TEAM_ICONS
#endif

extern TFT_eSprite frame;
// one colour per topic, all bright enough to read on black
static constexpr uint16_t LEAFS_BLUE = rgb565(74, 127, 232);
static constexpr uint16_t SAINTS_GOLD = rgb565(211, 188, 141);
static constexpr uint16_t CANADA_RED = rgb565(232, 69, 60);
static constexpr uint16_t TECH_CYAN = rgb565(46, 196, 214);
static constexpr uint16_t WORLD_VIOLET = rgb565(150, 130, 240);
static constexpr uint16_t PUCK_GREY = rgb565(200, 200, 200);
static constexpr uint16_t PLAIN = pal::TEXT; // a card id this firmware doesn't know
static constexpr uint16_t DOT_DIM = hex565(0x3A4452); // the other cards' dots, a step up from the ground

// layout in screen pixels. Mini Steve's box starts at x 270, so the title row stops short
static const int SCREEN_W = 320;
static const int TITLE_W = 264;
static const int TITLE_H = 44;
static const int ICON_SLOT = 40; // images fill it, drawn icons are 32 and sit in the middle
static const int ICON_X = 8;
static const int ICON_Y = 2;
static const int TITLE_X = 56;

// the facts and the story, the only rows besides the title that move during a slide. Both
// left-aligned, so a story wrapped over a few rows reads as one sentence
static const int BODY_Y = 48;
static const int BODY_H = 162; // down to the dots
static const int TEXT_X = 16;
static const int TEXT_W = SCREEN_W - 2 * TEXT_X;
static const int FACTS_Y = 56;   // the top of the first row
static const int STORY_GAP = 10; // extra room between the facts and the story
static const int ROW_PITCH = 26; // top to top, for the 20 px font
static const int SMALL_PITCH = 22; // the same for the 17 px one, when a story needs it
static const int MAX_ROWS = 6;

static const int DOTS_BAND_Y = 214;
static const int DOTS_BAND_H = 16;
static const int DOTS_Y = 222;
static const int DOT_GAP = 12;

static const unsigned long SLIDE_IN_MS = 300;
static const unsigned long SLIDE_OUT_MS = 220;

#ifdef HAVE_TEAM_ICONS
static_assert(TEAM_ICON_SIZE == ICON_SLOT, "rerun make_team_icons.py with SIZE matching ICON_SLOT");
#endif

// the drawn icons, each fits a 32x32 box with its top-left at (x, y)

static void iconPuck(int x, int y, uint16_t c)
{
    frame.drawWideLine(x + 26, y + 2, x + 12, y + 24, 4, c, pal::GROUND); // shaft
    frame.drawWideLine(x + 12, y + 24, x + 3, y + 26, 5, c, pal::GROUND); // blade
    frame.fillEllipse(x + 24, y + 27, 6, 3, PUCK_GREY);
}

static void iconFootball(int x, int y, uint16_t c)
{
    frame.fillEllipse(x + 16, y + 16, 15, 9, c);
    frame.fillRect(x + 9, y + 15, 14, 2, pal::GROUND); // seam
    for (int lx = x + 11; lx <= x + 20; lx += 3)
    {
        frame.fillRect(lx, y + 12, 2, 9, pal::GROUND); // laces
    }
}

// the outline of a maple leaf, clockwise from the top point
static const int8_t LEAF[][2] = {
    {16, 0}, {19, 7}, {23, 5}, {22, 13}, {29, 9}, {27, 15}, {32, 17}, {24, 22}, {25, 26},
    {18, 24}, {17, 31}, {15, 31}, {14, 24}, {7, 26}, {8, 22}, {0, 17}, {5, 15}, {3, 9},
    {10, 13}, {9, 5}, {13, 7}};

static void iconMaple(int x, int y, uint16_t c)
{
    // filled as a fan of triangles from the middle, like slices of a pie. That works
    // because every point of the outline can be reached in a straight line from (16, 17)
    const int n = sizeof(LEAF) / sizeof(LEAF[0]);
    for (int i = 0; i < n; i++)
    {
        int j = (i + 1) % n; // the last point joins back up with the first
        frame.fillTriangle(x + 16, y + 17,
                           x + LEAF[i][0], y + LEAF[i][1],
                           x + LEAF[j][0], y + LEAF[j][1], c);
    }
}

static void iconChip(int x, int y, uint16_t c)
{
    frame.fillRoundRect(x + 7, y + 7, 19, 19, 3, c);
    frame.fillRect(x + 12, y + 12, 9, 9, pal::GROUND);
    for (int i = 0; i < 3; i++)
    {
        int o = 10 + i * 6;
        frame.fillRect(x + o, y + 1, 2, 5, c);  // top pins
        frame.fillRect(x + o, y + 26, 2, 5, c); // bottom
        frame.fillRect(x + 1, y + o, 5, 2, c);  // left
        frame.fillRect(x + 26, y + o, 5, 2, c); // right
    }
}

static void iconGlobe(int x, int y, uint16_t c)
{
    frame.fillSmoothCircle(x + 16, y + 16, 15, c, pal::GROUND);
    // meridian two pixels thick, then the equator and two latitudes, all cut back out to the background
    frame.drawEllipse(x + 16, y + 16, 7, 15, pal::GROUND);
    frame.drawEllipse(x + 16, y + 16, 6, 15, pal::GROUND);
    frame.fillRect(x + 1, y + 15, 31, 2, pal::GROUND);
    frame.fillRect(x + 4, y + 8, 25, 2, pal::GROUND);
    frame.fillRect(x + 4, y + 22, 25, 2, pal::GROUND);
}

// what each card id looks like. A new topic is one more line here
struct Topic
{
    const char *id;
    uint16_t accent;
    void (*drawIcon)(int x, int y, uint16_t c);
};

static const Topic TOPICS[] = {
    {"leafs", LEAFS_BLUE, iconPuck},
    {"saints", SAINTS_GOLD, iconFootball},
    {"news_canada", CANADA_RED, iconMaple},
    {"news_tech", TECH_CYAN, iconChip},
    {"news_world", WORLD_VIOLET, iconGlobe},
};

enum class Slide
{
    Hidden,
    In,
    Shown,
    Out
};

static Card card; // our own copy, the caller's can go away
static uint16_t accent = PLAIN;
static void (*drawIcon)(int x, int y, uint16_t c) = nullptr;
static Font titleFont = Font::HeadlineMid;
static char storyRows[MAX_ROWS][sizeof(Card::story)]; // the story, already wrapped
static int storyRowCount = 0;
static Font storyFont = Font::HeadlineSmall;
static int storyPitch = ROW_PITCH;
static int dotIndex = 0;
static int dotTotal = 0;

static Slide slide = Slide::Hidden;
static unsigned long slideStart = 0;
static int offsetX = 0;       // how far the content is shifted sideways right now
static bool dirty = false;    // title and body need drawing
static bool dotsDirty = false;
static bool clearAll = false; // the slide-out just finished, wipe everything once

static float easeOut(float t)
{
    float u = 1 - t;
    return 1 - u * u * u; // fast start, gentle landing
}

static float easeIn(float t)
{
    return t * t * t; // gentle start, quick exit
}

// the biggest of these the title fits in, beside the icon and short of mini Steve
static Font fitTitle(const char *text)
{
    const Font sizes[] = {Font::HeadlineMid, Font::HeadlineSmall, Font::Title};
    for (Font f : sizes)
    {
        useFont(frame, f);
        if (frame.textWidth(text) <= TITLE_W - TITLE_X - 4)
        {
            releaseFont(frame);
            return f;
        }
    }
    releaseFont(frame);
    return Font::Title; // cut off at the edge, the server keeps titles short
}

// breaks text into rows that each fit TEXT_W in the font in use, as many words to a row as
// fit. Says how many rows it took, or -1 if it would need more than maxRows
static int wrap(const char *text, char rows[][sizeof(Card::story)], int maxRows)
{
    const size_t size = sizeof(Card::story);
    int count = 0;
    const char *p = text;
    while (*p != '\0')
    {
        if (count == maxRows)
        {
            return -1;
        }
        // the longest run of whole words from p that fits
        int end = 0;
        for (int i = 1;; i++)
        {
            if (p[i] != ' ' && p[i] != '\0')
            {
                continue;
            }
            snprintf(rows[count], size, "%.*s", i, p);
            if (frame.textWidth(rows[count]) > TEXT_W)
            {
                break;
            }
            end = i;
            if (p[i] == '\0')
            {
                break;
            }
        }
        if (end == 0)
        {
            end = strcspn(p, " "); // one word wider than a row goes on alone, cut at the edge
        }
        snprintf(rows[count], size, "%.*s", end, p);
        count++;
        p += end;
        while (*p == ' ')
        {
            p++;
        }
    }
    return count;
}

// where the story starts: under the facts, or at the top if there aren't any
static int storyTop()
{
    return card.lineCount == 0 ? FACTS_Y : FACTS_Y + card.lineCount * ROW_PITCH + STORY_GAP;
}
static bool drawImageIcon(const char *id, int x, int y)
{
#ifdef HAVE_TEAM_ICONS
    for (int i = 0; i < TEAM_ICON_COUNT; i++)
    {
        if (strcmp(TEAM_ICONS[i].id, id) != 0)
        {
            continue;
        }
        const uint16_t *pixels = TEAM_ICONS[i].pixels;
        for (int row = 0; row < TEAM_ICON_SIZE; row++)
        {
            for (int col = 0; col < TEAM_ICON_SIZE; col++)
            {
                uint16_t c = pixels[row * TEAM_ICON_SIZE + col];
                // black is the background the converter filled in, the screen's already black
                if (c != 0)
                {
                    frame.drawPixel(x + col, y + row, c);
                }
            }
        }
        return true;
    }
#else
    (void)id; // only used when the images exist, this keeps the compiler from warning
    (void)x;
    (void)y;
#endif
    return false;
}

static void drawContent(int dx)
{
    // the title row, clipped so a slide can never draw over mini Steve
    frame.setViewport(0, 0, TITLE_W, TITLE_H, false);
    frame.fillRect(0, 0, TITLE_W, TITLE_H, pal::GROUND);
    if (!drawImageIcon(card.id, ICON_X + dx, ICON_Y) && drawIcon != nullptr)
    {
        int inset = (ICON_SLOT - 32) / 2;
        drawIcon(ICON_X + inset + dx, ICON_Y + inset, accent);
    }
    useFont(frame, titleFont);
    frame.setTextDatum(ML_DATUM); // x is the left edge, y is the middle of the text
    frame.setTextColor(accent, pal::GROUND);
    frame.drawString(card.title, TITLE_X + dx, TITLE_H / 2);
    frame.resetViewport();

    // the facts in quiet text, then the story in full text under them
    frame.setViewport(0, BODY_Y, SCREEN_W, BODY_H, false);
    frame.fillRect(0, BODY_Y, SCREEN_W, BODY_H, pal::GROUND);
    frame.setTextDatum(TL_DATUM);
    useFont(frame, Font::HeadlineSmall);
    frame.setTextColor(pal::QUIET, pal::GROUND);
    for (int i = 0; i < card.lineCount; i++)
    {
        frame.drawString(card.lines[i], TEXT_X + dx, FACTS_Y + i * ROW_PITCH);
    }
    useFont(frame, storyFont);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    for (int i = 0; i < storyRowCount; i++)
    {
        frame.drawString(storyRows[i], TEXT_X + dx, storyTop() + i * storyPitch);
    }
    releaseFont(frame);
    frame.resetViewport();

    frame.pushSprite(0, 0, 0, 0, TITLE_W, TITLE_H);
    frame.pushSprite(0, BODY_Y, 0, BODY_Y, SCREEN_W, BODY_H);
}

static void drawDots()
{
    frame.fillRect(0, DOTS_BAND_Y, SCREEN_W, DOTS_BAND_H, pal::GROUND);
    int x0 = SCREEN_W / 2 - DOT_GAP * (dotTotal - 1) / 2;
    for (int i = 0; i < dotTotal; i++)
    {
        int x = x0 + i * DOT_GAP;
        if (i == dotIndex)
        {
            frame.fillSmoothCircle(x, DOTS_Y, 3, accent, pal::GROUND);
        }
        else
        {
            frame.fillSmoothCircle(x, DOTS_Y, 2, DOT_DIM, pal::GROUND);
        }
    }
    frame.pushSprite(0, DOTS_BAND_Y, 0, DOTS_BAND_Y, SCREEN_W, DOTS_BAND_H);
}

void panelShow(const Card &c, int index, int total)
{
    card = c;

    accent = PLAIN;
    drawIcon = nullptr;
    for (const Topic &t : TOPICS)
    {
        if (strcmp(t.id, card.id) == 0)
        {
            accent = t.accent;
            drawIcon = t.drawIcon;
            break;
        }
    }

    // pick the fonts and wrap the story once here, not every frame of the slide. The story
    // gets the 20 px font if it fits in the rows left under the facts, else the 17 px one
    titleFont = fitTitle(card.title);
    const Font storyFonts[] = {Font::HeadlineSmall, Font::Title};
    const int pitches[] = {ROW_PITCH, SMALL_PITCH};
    int room = BODY_Y + BODY_H - storyTop();
    int fits = 0;
    for (int i = 0; i < 2; i++)
    {
        storyFont = storyFonts[i];
        storyPitch = pitches[i];
        useFont(frame, storyFont);
        // the last row only needs the font's own height, the rest a full pitch each
        fits = min(MAX_ROWS, 1 + (room - frame.fontHeight()) / storyPitch);
        storyRowCount = wrap(card.story, storyRows, fits);
        if (storyRowCount >= 0)
        {
            break;
        }
    }
    if (storyRowCount < 0)
    {
        storyRowCount = fits; // too long even at 17 px: wrap filled the rows that fit, the rest is dropped
    }
    releaseFont(frame);

    dotIndex = index;
    dotTotal = total;

    slide = Slide::In;
    slideStart = millis();
    offsetX = SCREEN_W;
    dirty = true;
    dotsDirty = true;
    clearAll = false; // the new panel covers everything the old one left behind
}

void panelHide()
{
    if (slide == Slide::Hidden || slide == Slide::Out)
    {
        return;
    }
    slide = Slide::Out;
    slideStart = millis();
    dirty = true;
}

bool panelBusy()
{
    return slide == Slide::In || slide == Slide::Out;
}

void updatePanel()
{
    float t;
    switch (slide)
    {
    case Slide::In:
        t = (millis() - slideStart) / (float)SLIDE_IN_MS;
        if (t >= 1)
        {
            t = 1;
            slide = Slide::Shown;
        }
        offsetX = (int)(SCREEN_W * (1 - easeOut(t))); // 320 down to 0
        dirty = true;
        break;

    case Slide::Out:
        t = (millis() - slideStart) / (float)SLIDE_OUT_MS;
        if (t >= 1)
        {
            slide = Slide::Hidden;
            clearAll = true;
            break;
        }
        offsetX = (int)(-SCREEN_W * easeIn(t)); // 0 down to -320
        dirty = true;
        break;

    default:
        break; // Shown and Hidden don't move
    }
}

void drawPanel()
{
    if (clearAll)
    {
        frame.fillRect(0, 0, TITLE_W, TITLE_H, pal::GROUND);
        frame.fillRect(0, BODY_Y, SCREEN_W, BODY_H, pal::GROUND);
        frame.fillRect(0, DOTS_BAND_Y, SCREEN_W, DOTS_BAND_H, pal::GROUND);
        frame.pushSprite(0, 0, 0, 0, TITLE_W, TITLE_H);
        frame.pushSprite(0, BODY_Y, 0, BODY_Y, SCREEN_W, BODY_H);
        frame.pushSprite(0, DOTS_BAND_Y, 0, DOTS_BAND_Y, SCREEN_W, DOTS_BAND_H);
        clearAll = false;
        dirty = false;
        dotsDirty = false;
        return;
    }

    if (dirty && slide != Slide::Hidden)
    {
        drawContent(offsetX);
        dirty = false;
    }

    if (dotsDirty)
    {
        drawDots();
        dotsDirty = false;
    }
}