#include <Arduino.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include "ask.h"
#include "colors.h"
#include "palette.h"
#include "eyes.h"
#include "fonts.h"
#include "game.h"
#include "timer.h"
#include "timerview.h"

extern TFT_eSprite frame;

static const Rect ALL = {0, 0, 320, 240};

// the ticker: the band under Steve's face, the same one the headline and the music's bar use
static const int TICKER_Y = 196;
static const int TICKER_H = 240 - TICKER_Y;
static const Rect BAND = {0, TICKER_Y, 320, TICKER_H};

// it crawls right to left like a TV ticker, but only when something happens: in from the right
// edge, the games crossing a few times, then the last of it out to the left
static const float CRAWL_PX_S = 36;
static const int CRAWL_GAP = 26; // between one game and the next
static const float TICKER_PASSES = 6; // each event shows every game crossing this many times
static const unsigned long TICKER_REMIND_MS = 10 * 60 * 1000UL; // and a game on with nothing happening, this often

// how long each takeover lasts. Goals and touchdowns are the moment, then a scoreboard
static const unsigned long KICK_MS = 600;       // the puck sliding in, the ball flying
static const unsigned long FLASH_MS = 3000;     // the light spinning and the screen pulsing
static const unsigned long FLASH_SWAP_MS = 500; // 2 swaps a second: fast flashing can trigger seizures
static const unsigned long BOARD_AT_MS = 4000;  // when the scoreboard takes over
static const unsigned long GOAL_MS = 10000;
static const unsigned long FG_KICK_MS = 1500;
static const unsigned long WIN_MS = 8000;
static const unsigned long SUMMARY_MS = 8000;
static const unsigned long DROP_MS = 450;          // the big word dropping in
static const unsigned long DOOR_MS = 350;          // each takeover opens from the middle and closes back into it
static const unsigned long PENDING_MAX_MS = 90000; // a celebration that waited longer than this is old news

static const int DEFAULT_DELAY_S = 45;
static const int MAX_DELAY_S = 300; // the most the server's /game accepts

// colours. The ice and the parade are the two looks, everything else comes from the teams
static constexpr uint16_t ICE = rgb565(10, 26, 58);
static constexpr uint16_t ICE_HI = rgb565(22, 50, 104); // the pulse while the light spins
static constexpr uint16_t LINE_BLUE = rgb565(31, 61, 120);
static constexpr uint16_t LINE_RED = rgb565(70, 30, 48);
static constexpr uint16_t LIGHT_BASE = rgb565(68, 68, 68);
static constexpr uint16_t PUCK = rgb565(17, 17, 17);
static constexpr uint16_t PUCK_EDGE = rgb565(120, 130, 140);
static constexpr uint16_t NIGHT = rgb565(7, 20, 54);       // behind the Toronto skyline
static constexpr uint16_t NOLA_NIGHT = rgb565(20, 12, 38); // behind the New Orleans one
static constexpr uint16_t NOLA_CITY = rgb565(82, 48, 132);
static constexpr uint16_t PURPLE = rgb565(27, 16, 48);
static constexpr uint16_t PURPLE_HI = rgb565(42, 23, 72);
static constexpr uint16_t GOLD = rgb565(212, 175, 55);
static constexpr uint16_t BEAD_PURPLE = rgb565(142, 68, 214);
static constexpr uint16_t LILAC = rgb565(205, 184, 238);
static constexpr uint16_t HANDLE = rgb565(119, 119, 119);
static constexpr uint16_t BALL = rgb565(139, 69, 19);
static constexpr uint16_t GREY = rgb565(180, 190, 200);
static constexpr uint16_t DIM = rgb565(150, 165, 185);
static constexpr uint16_t NO_COLOUR = rgb565(120, 120, 120);
static constexpr uint16_t LOGO_DISC = rgb565(236, 240, 245); // what /logo puts behind the logo
// Steve's own eye colour for the summary, where he isn't in team colours
static constexpr uint16_t STEVE_EYE = pal::EYE;

// spotting goals: what each game looked like in the last answer
enum class ScoreKind
{
    None, // not worth a horn: a football try or safety
    Goal,
    Touchdown,
    FieldGoal
};

enum class Event
{
    None,
    FirstLook, // a game we hadn't seen yet. Turning Steve on at 3-1 isn't a goal
    OurScore,
    TheirScore,
    Correction, // a score went down: a goal taken back after a review
    Start,      // it went from not started to being played
    PeriodEnd,  // the end of a period or quarter, or halftime
    Win,
    Loss
};

struct Change
{
    Event event;
    ScoreKind score;
};

struct Seen
{
    bool used;
    char id[12];
    int us, them;
    bool live;
    bool onBreak; // between periods or quarters
};

static Seen seen[MAX_GAMES];

// the takeovers
enum class Show
{
    None,
    Goal,
    Touchdown,
    FieldGoal,
    Win,
    Summary
};

static Show pending = Show::None;
static TeamGame pendingGame;
static unsigned long pendingAt = 0;
static Show showing = Show::None;
static TeamGame showGame;
static unsigned long showStart = 0;
static bool clearPending = false;

static GameState latest = {}; // the last good answer, for the ticker
static bool aside = false;    // something needs his face and the band
static bool asleep = false;   // asleep or waking: celebrations wait, the ticker doesn't

// a focus timer: nothing interrupts it, and a summary of the games comes after
static bool inFocus = false;
static TeamGame missed[MAX_GAMES];
static int missedCount = 0;
static bool summaryDue = false;

// the crawl. It keeps moving while something else has the band, so it carries on from where
// it would have been rather than restarting
static GameState crawlGames = {}; // what it's showing: the latest games, or the last ones while it leaves
static bool crawlOn = false;      // on its way in, crawling, or on its way out
static bool crawlEnding = false;  // the games are gone, the copies on screen are leaving
static unsigned long crawlStart = 0;
static float passesLeft = 0;      // how many more times the games cross for the last event, 0 = none
static float passesSeenAt = 0;    // crawlTravelled() last frame, so only what was on screen counts
static unsigned long lastRunAt = 0; // when the last event started the ticker
static int crawlWidth = 0;         // one set of games as wide as it was last frame, 0 before the first
static float crawlStopAt = 0;    // how far it had gone when the games went
static bool crawlHidden = false; // something else is using the band for now
static bool crawlWasDrawn = false;
static Rect extra = {0, 0, 0, 0};
static bool extraPending = false;

// /preview ticker: a made-up game for a few seconds
static GameState preview = {};
static unsigned long previewUntil = 0;

// logos, downloaded once per team and kept while that team is around
struct TeamLogos
{
    bool used;
    char league[8];
    char abbr[8];
    uint16_t *small;
    uint16_t *big;
    bool smallOk, bigOk;
    bool smallTried, bigTried;
    int fails; // a failed download is tried again a minute later, a few times
    unsigned long retryAt;
    unsigned long usedAt;
};
static const int LOGO_TRIES = 3;
static const unsigned long LOGO_RETRY_MS = 60000;
static const int LOGO_SLOTS = 4; // both teams of two games
static TeamLogos logos[LOGO_SLOTS];
static bool logoWaiting = false;
static unsigned long seenLogo = 0;

static int delaySeconds = DEFAULT_DELAY_S;

// small helpers

static bool overlaps(Rect a, Rect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static bool contains(Rect outer, Rect inner)
{
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}

static float easeOut(float t)
{
    t = constrain(t, 0.0f, 1.0f);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

// overshoots a little then settles, like something dropped that bounces once
static float easeOutBack(float t)
{
    t = constrain(t, 0.0f, 1.0f);
    const float c1 = 1.70158f, c3 = c1 + 1;
    return 1 + c3 * powf(t - 1, 3) + c1 * powf(t - 1, 2);
}

static float brightness(uint16_t c)
{
    float r = ((c >> 11) & 31) / 31.0f, g = ((c >> 5) & 63) / 63.0f, b = (c & 31) / 31.0f;
    return 0.3f * r + 0.59f * g + 0.11f * b;
}

// a team colour light enough to read on the dark backgrounds. Turned up first, which keeps
// it as colourful as it was (the Leafs' navy becomes a clear blue), then a little white only
// if it still needs it. Mixing in white alone washed the navy out to grey
static uint16_t bright(uint16_t c)
{
    if (c == 0)
    {
        return NO_COLOUR;
    }
    float r = ((c >> 11) & 31) / 31.0f, g = ((c >> 5) & 63) / 63.0f, b = (c & 31) / 31.0f;
    float hi = max(r, max(g, b));
    if (hi < 0.05f)
    {
        return NO_COLOUR; // black has no colour to turn up
    }
    c = rgb565(r / hi * 255, g / hi * 255, b / hi * 255);
    for (int i = 0; i < 6 && brightness(c) < 0.45f; i++)
    {
        c = frame.alphaBlend(40, TFT_WHITE, c);
    }
    return c;
}

static bool isFootball(const TeamGame &g)
{
    return strcmp(g.league, "nfl") == 0;
}

static bool isSaints(const TeamGame &g)
{
    return strcmp(g.id, "saints") == 0;
}

static bool isLeafs(const TeamGame &g)
{
    return strcmp(g.id, "leafs") == 0;
}

// "leafs" -> "Leafs"
static void teamName(char *out, size_t size, const char *id)
{
    snprintf(out, size, "%s", id);
    if (out[0] >= 'a' && out[0] <= 'z')
    {
        out[0] -= 'a' - 'A';
    }
}

// spotting goals

static ScoreKind scoreKind(const char *league, int jump)
{
    if (jump <= 0)
    {
        return ScoreKind::None;
    }
    if (strcmp(league, "nfl") == 0)
    {
        if (jump >= 6)
        {
            return ScoreKind::Touchdown; // 6, or 7 or 8 when the try lands in the same answer
        }
        if (jump >= 3)
        {
            return ScoreKind::FieldGoal;
        }
        return ScoreKind::None; // the try after a touchdown, or a safety
    }
    // hockey, and anything the server didn't label: every jump is a goal. Two at once still
    // gets one horn. Missing a league should never mean missing a goal
    return ScoreKind::Goal;
}

static const char *scoreName(ScoreKind k)
{
    switch (k)
    {
    case ScoreKind::Goal:
        return "goal";
    case ScoreKind::Touchdown:
        return "touchdown";
    case ScoreKind::FieldGoal:
        return "field goal";
    default:
        return "none";
    }
}

static const char *eventName(Event e)
{
    switch (e)
    {
    case Event::FirstLook:
        return "first look";
    case Event::OurScore:
        return "our score";
    case Event::TheirScore:
        return "their score";
    case Event::Correction:
        return "correction";
    case Event::Start:
        return "start";
    case Event::PeriodEnd:
        return "period end";
    case Event::Win:
        return "win";
    case Event::Loss:
        return "loss";
    default:
        return "nothing";
    }
}

// ESPN's short status between periods or quarters: "End of 1st", "End of 3rd", "Halftime"
static bool isBreak(const char *detail)
{
    return strncmp(detail, "End", 3) == 0 || strncmp(detail, "Half", 4) == 0;
}

// compares one game with what it was last time, and remembers it as it is now
static Change compare(Seen &s, const TeamGame &t)
{
    if (!s.used)
    {
        s.used = true;
        snprintf(s.id, sizeof(s.id), "%s", t.id);
        s.us = t.usScore;
        s.them = t.themScore;
        s.live = t.live;
        s.onBreak = isBreak(t.detail);
        return {Event::FirstLook, ScoreKind::None};
    }

    int usJump = t.usScore - s.us;
    int themJump = t.themScore - s.them;
    bool ended = s.live && !t.live;
    bool started = !s.live && t.live;
    bool breakStarted = isBreak(t.detail) && !s.onBreak;
    s.us = t.usScore;
    s.them = t.themScore;
    s.live = t.live;
    s.onBreak = isBreak(t.detail);

    // the end comes first: a shootout winner raises the score and ends the game in one answer,
    // and that's a win, not just a goal
    if (ended)
    {
        return {t.usScore > t.themScore ? Event::Win : Event::Loss, ScoreKind::None};
    }
    if (usJump > 0)
    {
        return {Event::OurScore, scoreKind(t.league, usJump)};
    }
    if (usJump < 0 || themJump < 0)
    {
        return {Event::Correction, ScoreKind::None};
    }
    if (themJump > 0)
    {
        return {Event::TheirScore, ScoreKind::None};
    }
    if (started)
    {
        return {Event::Start, ScoreKind::None};
    }
    if (breakStarted)
    {
        return {Event::PeriodEnd, ScoreKind::None};
    }
    return {Event::None, ScoreKind::None};
}

static Seen *seenFor(const char *id)
{
    for (int i = 0; i < MAX_GAMES; i++)
    {
        if (seen[i].used && strcmp(seen[i].id, id) == 0)
        {
            return &seen[i];
        }
    }
    for (int i = 0; i < MAX_GAMES; i++)
    {
        if (!seen[i].used)
        {
            return &seen[i];
        }
    }
    return nullptr;
}

// logos

static void logoKey(char *out, size_t size, const TeamLogos &l, int px)
{
    snprintf(out, size, "%s/%s/%d", l.league, l.abbr, px); // the same as ask.cpp's request
}

static TeamLogos *logosFor(const char *league, const char *abbr)
{
    for (int i = 0; i < LOGO_SLOTS; i++)
    {
        if (logos[i].used && strcmp(logos[i].league, league) == 0 && strcmp(logos[i].abbr, abbr) == 0)
        {
            return &logos[i];
        }
    }
    return nullptr;
}

// makes sure a team has a slot, taking over the one used longest ago if they're all full
static void wantLogos(const char *league, const char *abbr)
{
    if (abbr[0] == '\0')
    {
        return;
    }
    TeamLogos *l = logosFor(league, abbr);
    if (l == nullptr)
    {
        l = &logos[0];
        for (int i = 0; i < LOGO_SLOTS; i++)
        {
            if (!logos[i].used)
            {
                l = &logos[i];
                break;
            }
            if (logos[i].usedAt < l->usedAt)
            {
                l = &logos[i];
            }
        }
        l->used = true;
        snprintf(l->league, sizeof(l->league), "%s", league);
        snprintf(l->abbr, sizeof(l->abbr), "%s", abbr);
        l->smallOk = l->bigOk = l->smallTried = l->bigTried = false;
        l->fails = 0;
        l->retryAt = 0;
    }
    l->usedAt = millis();
}

// a team whose logos may be asked for right now
static bool canAsk(const TeamLogos &l)
{
    return l.used && l.small != nullptr && l.big != nullptr && l.fails < LOGO_TRIES &&
           (long)(millis() - l.retryAt) >= 0;
}

// one download at a time, small ones first: the ticker needs them sooner
static void askNextLogo()
{
    if (logoWaiting)
    {
        return;
    }
    for (int i = 0; i < LOGO_SLOTS; i++)
    {
        TeamLogos &l = logos[i];
        if (!canAsk(l))
        {
            continue;
        }
        if (!l.smallTried)
        {
            if (logoRequest(l.league, l.abbr, LOGO_SMALL))
            {
                l.smallTried = true;
                logoWaiting = true;
            }
            return;
        }
    }
    for (int i = 0; i < LOGO_SLOTS; i++)
    {
        TeamLogos &l = logos[i];
        if (canAsk(l) && !l.bigTried)
        {
            if (logoRequest(l.league, l.abbr, LOGO_BIG))
            {
                l.bigTried = true;
                logoWaiting = true;
            }
            return;
        }
    }
}

// a failed download goes back in line for later. Render restarting forgets which teams it's
// seen, so the first ask after a restart can fail even though the next one works
static void logoFailed(TeamLogos &l, bool &tried)
{
    tried = false;
    l.fails++;
    l.retryAt = millis() + LOGO_RETRY_MS;
}

static void logoArrived()
{
    logoWaiting = false;
    char key[24];
    logoLatest(key, sizeof(key), nullptr, 0); // which one it was, before copying anything
    for (int i = 0; i < LOGO_SLOTS; i++)
    {
        TeamLogos &l = logos[i];
        if (!l.used)
        {
            continue;
        }
        char want[24];
        logoKey(want, sizeof(want), l, LOGO_SMALL);
        if (strcmp(key, want) == 0)
        {
            l.smallOk = logoLatest(key, sizeof(key), l.small, LOGO_SMALL);
            if (!l.smallOk)
            {
                logoFailed(l, l.smallTried);
            }
            return;
        }
        logoKey(want, sizeof(want), l, LOGO_BIG);
        if (strcmp(key, want) == 0)
        {
            l.bigOk = logoLatest(key, sizeof(key), l.big, LOGO_BIG);
            if (!l.bigOk)
            {
                logoFailed(l, l.bigTried);
            }
            return;
        }
    }
}

// a logo on its light disc, or the team's colour with its letters until one arrives
static void drawLogo(const char *league, const char *abbr, uint16_t colour, int cx, int cy, int size, uint16_t bg)
{
    int r = size / 2;
    TeamLogos *l = logosFor(league, abbr);
    const uint16_t *px = nullptr;
    if (l != nullptr)
    {
        px = size == LOGO_BIG ? (l->bigOk ? l->big : nullptr) : (l->smallOk ? l->small : nullptr);
    }

    if (px != nullptr)
    {
        frame.fillSmoothCircle(cx, cy, r, LOGO_DISC, bg);
        // only the pixels inside the circle, one short of its edge so the smooth rim stays
        int x0 = cx - r, y0 = cy - r;
        int inside = (r - 1) * (r - 1);
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                int dx = x - r, dy = y - r;
                if (dx * dx + dy * dy <= inside)
                {
                    frame.drawPixel(x0 + x, y0 + y, px[y * size + x]);
                }
            }
        }
        return;
    }

    uint16_t c = colour == 0 ? NO_COLOUR : colour;
    frame.fillSmoothCircle(cx, cy, r, c, bg);
    releaseFont(frame);                    // a smooth font in use would win over the badge's font
    frame.setTextFont(size >= 40 ? 2 : 1); // the small built-in fonts fit three letters in a badge
    frame.setTextColor(brightness(c) > 0.6f ? TFT_BLACK : TFT_WHITE);
    frame.setTextDatum(MC_DATUM);
    frame.drawString(abbr, cx, cy + 1);
}

// Steve in the celebrations, drawn here in team colours rather than with his real face
static void eyesWide(int y, int w, int h, uint16_t colour, uint16_t bg)
{
    frame.fillSmoothRoundRect(160 - 28 - w / 2, y, w, h, w * 3 / 10, colour, bg);
    frame.fillSmoothRoundRect(160 + 28 - w / 2, y, w, h, w * 3 / 10, colour, bg);
}

// happy arcs: the top of a circle, counted clockwise from 6 o'clock like the headphones.
// size 1 is the big pair, smaller for the scoreboard
static void eyesHappy(int y, uint16_t colour, uint16_t bg, float size = 1)
{
    int r = 28 * size, ir = 18 * size, gap = 30 * size;
    frame.drawSmoothArc(160 - gap, y + r, r, ir, 125, 235, colour, bg, true);
    frame.drawSmoothArc(160 + gap, y + r, r, ir, 125, 235, colour, bg, true);
}

static void bigWord(const char *word, int y, uint16_t colour)
{
    frame.setFreeFont(&FreeSansBold24pt7b);
    frame.setTextDatum(MC_DATUM);
    frame.setTextColor(colour);
    frame.drawString(word, 160, y);
}

static void line(const char *text, const GFXfont *font, int y, uint16_t colour)
{
    frame.setFreeFont(font);
    frame.setTextDatum(MC_DATUM);
    frame.setTextColor(colour);
    frame.drawString(text, 160, y);
}

// where the big word is while it drops in: from above the screen to restY, with a bounce
static int dropY(unsigned long since, int restY)
{
    return -30 + (int)((restY + 30) * easeOutBack(since / (float)DROP_MS));
}

static uint16_t eyeColour(const TeamGame &g)
{
    return isSaints(g) ? GOLD : bright(g.usColor);
}

// the ice: deep blue, the two blue lines and the red one, faint
static void drawIce(uint16_t bg, bool circle)
{
    frame.fillRect(0, 0, 320, 240, bg);
    frame.fillRect(38, 0, 4, 240, LINE_BLUE);
    frame.fillRect(278, 0, 4, 240, LINE_BLUE);
    frame.fillRect(158, 0, 4, 240, LINE_RED);
    if (circle)
    {
        frame.drawSmoothArc(160, 200, 36, 34, 0, 360, LINE_BLUE, bg, false);
    }
}


// the goal light above the net, in our colour rather than red, beams sweeping round
static void drawGoalLight(unsigned long since, uint16_t bg, uint16_t colour)
{
    uint16_t beam = frame.alphaBlend(55, colour, bg); // faint, so it washes over the ice
    float a = since / 1000.0f * TWO_PI * 0.75f;
    for (int side = 0; side < 2; side++)
    {
        float b = a + side * PI;
        float w = 0.2f;
        frame.fillTriangle(160, 18,
                           160 + cosf(b - w) * 420, 18 + sinf(b - w) * 420,
                           160 + cosf(b + w) * 420, 18 + sinf(b + w) * 420, beam);
    }
    frame.fillSmoothCircle(160, 22, 14, colour, bg);
    frame.fillRect(145, 23, 30, 14, bg); // only the dome shows
    frame.fillRect(140, 22, 40, 6, LIGHT_BASE);
}

// Mardi Gras beads falling, each one at its own speed
static void drawBeads(unsigned long e, uint16_t bg, int count)
{
    for (int i = 0; i < count; i++)
    {
        float x = (i * 73 + 17) % 320;
        float speed = 40 + (i * 37) % 50; // pixels a second
        float y = fmodf((i * 53) % 240 + speed * e / 1000.0f, 260) - 10;
        frame.fillSmoothCircle(x, y, 3, i % 2 ? GOLD : BEAD_PURPLE, bg);
    }
}

// a second line: parade umbrellas drifting across the bottom, bobbing as they go
static void drawUmbrellas(unsigned long e, uint16_t bg, int r, int baseY)
{
    for (int i = 0; i < 4; i++)
    {
        float x = fmodf(i * 85 + e * 0.03f, 340) - 10;
        float y = baseY + 4 * sinf(e / 250.0f + i * 1.7f);
        frame.fillSmoothCircle(x, y, r, i % 2 ? BEAD_PURPLE : GOLD, bg);
        frame.fillRect(x - r - 1, y + 1, 2 * r + 3, r + 1, bg); // only the top half is the canopy
        frame.fillRect(x - 1, y, 2, r + 8, HANDLE);
    }
}


// Toronto along the bottom, rising into place, the CN Tower in the middle
static void drawSkyline(unsigned long e, uint16_t colour)
{
    int base = 240 + (int)(70 * (1 - easeOut(e / 900.0f)));
    // {x, width, height} of each building, left to right
    static const int16_t BUILDINGS[][3] = {
        {0, 24, 14}, {24, 20, 22}, {44, 20, 17}, {64, 14, 28}, {78, 24, 19}, {102, 16, 30}, {118, 28, 21}, {146, 24, 10}, {170, 28, 21}, {198, 16, 30}, {214, 26, 22}, {240, 20, 27}, {260, 28, 18}, {288, 32, 24}};
    for (auto &b : BUILDINGS)
    {
        frame.fillRect(b[0], base - b[2], b[1], b[2], colour);
    }
    // the tower stands well above everything around it, but stays under the words
    frame.fillRect(155, base - 58, 10, 58, colour);                     // the main shaft
    frame.fillSmoothRoundRect(148, base - 62, 24, 9, 4, colour, NIGHT); // the pod
    frame.fillRect(158, base - 72, 4, 10, colour);                      // the upper shaft
    frame.fillRect(159, base - 86, 2, 14, colour);                      // the antenna
}

// New Orleans along the bottom the same way, the Superdome in the middle: a wide, low dome
static void drawNolaSkyline(unsigned long e, uint16_t colour)
{
    int base = 240 + (int)(70 * (1 - easeOut(e / 900.0f)));
    static const int16_t BUILDINGS[][3] = {
        {0, 22, 26}, {22, 18, 40}, {40, 24, 30}, {64, 16, 52}, {80, 22, 34}, {212, 20, 46}, {232, 24, 32}, {256, 16, 58}, {272, 22, 36}, {294, 26, 28}};
    for (auto &b : BUILDINGS)
    {
        frame.fillRect(b[0], base - b[2], b[1], b[2], colour);
    }
    frame.fillRect(104, base - 18, 112, 18, colour);   // the drum
    frame.fillEllipse(160, base - 18, 58, 26, colour); // the roof
    frame.fillRect(96, base - 6, 128, 6, colour);      // the base it sits on
}

// fireworks: bursts of sparks that spread, fall a little and fade, one after another
static void drawFireworks(unsigned long e, uint16_t bg, const uint16_t *colours, int colourCount)
{
    // {x, y, when it first goes off}. Kept to the sides and the sky, clear of the words
    static const int16_t BURSTS[][3] = {
        {62, 52, 150}, {258, 46, 650}, {40, 158, 1200}, {280, 150, 1700}, {96, 34, 2300}, {226, 30, 2800}};
    const unsigned long PERIOD = 3300, BURST = 1100;
    for (int i = 0; i < 6; i++)
    {
        if (e < (unsigned long)BURSTS[i][2])
        {
            continue;
        }
        unsigned long t = (e - BURSTS[i][2]) % PERIOD;
        if (t >= BURST)
        {
            continue;
        }
        float k = t / (float)BURST;
        float r = 34 * easeOut(k);
        uint16_t c = frame.alphaBlend((uint8_t)(255 * (1 - k * k)), colours[i % colourCount], bg); // bright, then fading fast at the end
        for (int s = 0; s < 12; s++)
        {
            float a = s * TWO_PI / 12;
            float x = BURSTS[i][0] + cosf(a) * r;
            float y = BURSTS[i][1] + sinf(a) * r + 12 * k * k; // the sparks drift down as they fade
            frame.drawSpot(x, y, 2.2f, c, bg);
        }
    }
}

static void scoreLine(char *out, size_t size, const TeamGame &g)
{
    snprintf(out, size, "%s %d - %d %s", g.us, g.usScore, g.themScore, g.them);
}

// after the moment: big logos, the score, the clock, and what happened
static void drawBoard(const TeamGame &g, uint16_t bg, const char *label)
{
    uint16_t eye = eyeColour(g);
    eyesHappy(14, eye, bg, 0.6f);
    drawLogo(g.league, g.us, g.usColor, 50, 112, LOGO_BIG, bg);
    drawLogo(g.league, g.them, g.themColor, 270, 112, LOGO_BIG, bg);
    char text[24];
    snprintf(text, sizeof(text), "%d - %d", g.usScore, g.themScore);
    // the big font, unless the score's too wide to sit between the logos ("14 - 10" is)
    frame.setFreeFont(&FreeSansBold24pt7b);
    line(text, frame.textWidth(text) <= 136 ? &FreeSansBold24pt7b : &FreeSansBold18pt7b, 112, TFT_WHITE);
    line(g.detail, &FreeSansBold9pt7b, 160, GREY);
    line(label, &FreeSansBold12pt7b, 210, eye);
}

static void drawGoal(unsigned long e, const TeamGame &g)
{
    bool pulsing = e >= KICK_MS && e < KICK_MS + FLASH_MS && ((e - KICK_MS) / FLASH_SWAP_MS) % 2 == 1;
    uint16_t bg = pulsing ? ICE_HI : ICE; // the ice brightens and settles, in its own blue
    uint16_t eye = eyeColour(g);
    char name[16], label[32];
    teamName(name, sizeof(name), g.id);

    if (e >= BOARD_AT_MS)
    {
        drawIce(ICE, false);
        snprintf(label, sizeof(label), "%s goal", name);
        drawBoard(g, ICE, label);
        return;
    }

    drawIce(bg, true);
    if (e < KICK_MS)
    {
        // the puck slides in from the left, a dashed trail behind it
        int x = -20 + (int)(180 * (e / (float)KICK_MS));
        for (int d = x - 90; d < x - 6; d += 8)
        {
            frame.fillRect(d, 152, 4, 2, PUCK_EDGE);
        }
        frame.fillSmoothRoundRect(x - 7, 148, 14, 8, 3, PUCK, bg);
        return;
    }

    unsigned long since = e - KICK_MS;
    drawGoalLight(since, bg, eye);
    eyesHappy(42, eye, bg);
    bigWord("Goal!", dropY(since, 140), TFT_WHITE);
    drawLogo(g.league, g.us, g.usColor, 108, 204, LOGO_SMALL, bg);
    drawLogo(g.league, g.them, g.themColor, 212, 204, LOGO_SMALL, bg);
    char text[16];
    snprintf(text, sizeof(text), "%d - %d", g.usScore, g.themScore);
    line(text, &FreeSansBold12pt7b, 205, TFT_WHITE);
}

// the background for a football team: the parade's purple for the Saints, the team's own
// colour darkened for anyone else
static uint16_t footballBg(const TeamGame &g, bool flashing)
{
    if (isSaints(g))
    {
        return flashing ? PURPLE_HI : PURPLE;
    }
    uint16_t c = g.usColor == 0 ? NO_COLOUR : g.usColor;
    return frame.alphaBlend(flashing ? 70 : 45, c, TFT_BLACK);
}

static void drawTouchdown(unsigned long e, const TeamGame &g)
{
    bool flashing = e < FLASH_MS && (e / FLASH_SWAP_MS) % 2 == 1;
    uint16_t bg = footballBg(g, flashing);
    char name[16], label[32], text[40];
    teamName(name, sizeof(name), g.id);

    frame.fillRect(0, 0, 320, 240, bg);
    if (isSaints(g))
    {
        drawBeads(e, bg, 22);
    }
    if (e >= BOARD_AT_MS)
    {
        snprintf(label, sizeof(label), "%s touchdown", name);
        drawBoard(g, bg, label);
        return;
    }
    eyesHappy(20, eyeColour(g), bg);
    bigWord("Touchdown!", dropY(e, 108), eyeColour(g));
    scoreLine(text, sizeof(text), g);
    line(text, &FreeSansBold12pt7b, 150, LILAC);
    if (isSaints(g))
    {
        drawUmbrellas(e, bg, 28, 206);
    }
}

static void drawFieldGoal(unsigned long e, const TeamGame &g)
{
    uint16_t bg = footballBg(g, false);
    uint16_t gold = isSaints(g) ? GOLD : bright(g.usColor);
    char name[16], label[32], text[40];
    teamName(name, sizeof(name), g.id);
    frame.fillRect(0, 0, 320, 240, bg);

    if (e >= BOARD_AT_MS + FG_KICK_MS - KICK_MS)
    {
        snprintf(label, sizeof(label), "%s field goal", name);
        drawBoard(g, bg, label);
        return;
    }
    if (e < FG_KICK_MS)
    {
        // the uprights across most of the screen, and the ball flying up between them from the
        // bottom, getting smaller as it goes
        frame.fillRect(66, 120, 188, 6, gold); // the crossbar
        frame.fillRect(66, 12, 6, 114, gold);  // the uprights
        frame.fillRect(248, 12, 6, 114, gold);
        frame.fillRect(157, 126, 6, 70, gold); // the post holding it up
        frame.fillRect(0, 226, 320, 2, LILAC); // the goal line, far below
        float t = e / (float)FG_KICK_MS;
        int y = 236 - (int)(206 * easeOut(t));
        int x = 160 + (int)(16 * sinf(t * PI));
        int w = (int)(18 * (1 - 0.65f * t)) + 2;
        frame.fillEllipse(x, y, w, w * 6 / 10, BALL);
        return;
    }
    eyesHappy(20, eyeColour(g), bg);
    bigWord("Field goal", dropY(e - FG_KICK_MS, 108), gold);
    scoreLine(text, sizeof(text), g);
    line(text, &FreeSansBold12pt7b, 150, LILAC);
}

static void drawWin(unsigned long e, const TeamGame &g)
{
    char name[16], word[32], text[32];
    teamName(name, sizeof(name), g.id);
    snprintf(word, sizeof(word), "%s win", name);
    snprintf(text, sizeof(text), "Final  %d - %d", g.usScore, g.themScore);
    uint16_t eye = eyeColour(g);

    if (isSaints(g))
    {
        // the touchdown is a parade, the win is the city at night: gold and purple fireworks
        // over New Orleans
        static const uint16_t SPARKS[] = {GOLD, BEAD_PURPLE, TFT_WHITE};
        frame.fillRect(0, 0, 320, 240, NOLA_NIGHT);
        drawFireworks(e, NOLA_NIGHT, SPARKS, 3);
        eyesHappy(28, eye, NOLA_NIGHT);
        bigWord(word, dropY(e, 104), eye);
        line(text, &FreeSansBold12pt7b, 138, LILAC);
        drawNolaSkyline(e, NOLA_CITY);
        return;
    }
    if (isFootball(g))
    {
        uint16_t bg = footballBg(g, false);
        frame.fillRect(0, 0, 320, 240, bg);
        eyesHappy(28, eye, bg);
        bigWord(word, dropY(e, 104), eye);
        line(text, &FreeSansBold12pt7b, 138, LILAC);
        return;
    }

    // hockey: the Leafs get Toronto at night with white fireworks, anyone else the ice
    if (isLeafs(g))
    {
        static const uint16_t SPARKS[] = {TFT_WHITE};
        frame.fillRect(0, 0, 320, 240, NIGHT);
        drawFireworks(e, NIGHT, SPARKS, 1);
        eyesHappy(28, eye, NIGHT);
        bigWord(word, dropY(e, 104), TFT_WHITE);
        line(text, &FreeSansBold12pt7b, 138, GREY);
        drawSkyline(e, rgb565(29, 78, 216));
        return;
    }
    drawIce(ICE, false);
    eyesHappy(28, eye, ICE);
    bigWord(word, dropY(e, 104), TFT_WHITE);
    line(text, &FreeSansBold12pt7b, 138, GREY);
}

// the summary: one card per game that changed while the timer ran
static const int CARD_X = 16, CARD_W = 288, CARD_H = 50, CARD_R = 8;
static const int CARD_TOP = 82, CARD_STEP = 58; // 8 px between the two cards

static void drawSummary()
{
    frame.fillRect(0, 0, 320, 240, pal::GROUND);
    eyesWide(14, 26, 34, STEVE_EYE, pal::GROUND);
    frame.setTextDatum(TC_DATUM);
    useFont(frame, Font::Label);
    frame.setTextColor(pal::AMBER, pal::GROUND); // amber is time, and this is about the timer
    frame.drawString("While you focused", 160, 60);

    for (int i = 0; i < missedCount; i++)
    {
        const TeamGame &g = missed[i];
        int y = CARD_TOP + i * CARD_STEP;
        int mid = y + CARD_H / 2;
        frame.fillSmoothRoundRect(CARD_X, y, CARD_W, CARD_H, CARD_R, pal::TRACK, pal::GROUND);
        // the team's colour marks the card, a short bar just inside its left edge
        uint16_t team = isSaints(g) ? GOLD : bright(g.usColor);
        frame.fillSmoothRoundRect(CARD_X + 8, y + 12, 4, CARD_H - 24, 2, team, pal::TRACK);

        drawLogo(g.league, g.us, g.usColor, CARD_X + 34, mid, LOGO_SMALL, pal::TRACK);
        char text[16];
        snprintf(text, sizeof(text), "%d - %d", g.usScore, g.themScore);
        frame.setTextDatum(ML_DATUM);
        useFont(frame, Font::Title);
        frame.setTextColor(pal::TEXT, pal::TRACK);
        frame.drawString(text, CARD_X + 54, mid);
        int after = CARD_X + 54 + frame.textWidth(text) + 22;
        drawLogo(g.league, g.them, g.themColor, after, mid, LOGO_SMALL, pal::TRACK);
        frame.setTextDatum(MR_DATUM);
        useFont(frame, Font::Label);
        frame.setTextColor(pal::QUIET, pal::TRACK);
        frame.drawString(g.live ? g.detail : "Final", CARD_X + CARD_W - 14, mid);
    }
    releaseFont(frame);
}

// the crawl

static bool previewing()
{
    return previewUntil != 0 && millis() < previewUntil;
}

static const GameState &tickerSource()
{
    return previewing() ? preview : latest;
}

// something happened: show the games for a few passes. A new event while it's up starts the
// count again, so a goal right after the end of a period still gets its full run
static void startRun()
{
    passesLeft = TICKER_PASSES;
    lastRunAt = millis();
}

static float crawlTravelled()
{
    return (millis() - crawlStart) * CRAWL_PX_S / 1000.0f;
}

// one game in the crawl: its logo, the score, their logo, the clock. Draws it at x if draw is
// true, and either way says how wide it is
static int crawlItem(const TeamGame &g, int x, bool draw)
{
    const int mid = TICKER_Y + TICKER_H / 2 + 1;
    char score[16];
    snprintf(score, sizeof(score), "%d - %d", g.usScore, g.themScore);
    useFont(frame, Font::Title);
    int scoreW = frame.textWidth(score);
    useFont(frame, Font::Label);
    int detailW = frame.textWidth(g.detail);
    releaseFont(frame);
    int width = LOGO_SMALL + 8 + scoreW + 8 + LOGO_SMALL + 12 + detailW + CRAWL_GAP;
    if (!draw || x > 320 || x + width < 0)
    {
        return width;
    }

    drawLogo(g.league, g.us, g.usColor, x + LOGO_SMALL / 2, mid - 1, LOGO_SMALL, pal::GROUND);
    x += LOGO_SMALL + 8;
    frame.setTextDatum(ML_DATUM);
    useFont(frame, Font::Title);
    frame.setTextColor(pal::TEXT, pal::GROUND);
    frame.drawString(score, x, mid);
    x += scoreW + 8;
    drawLogo(g.league, g.them, g.themColor, x + LOGO_SMALL / 2, mid - 1, LOGO_SMALL, pal::GROUND);
    x += LOGO_SMALL + 12;
    frame.setTextDatum(ML_DATUM); // the badge's letters set their own datum
    useFont(frame, Font::Label);
    frame.setTextColor(pal::QUIET, pal::GROUND);
    frame.drawString(g.detail, x, mid);
    releaseFont(frame);
    x += detailW + CRAWL_GAP / 2;
    frame.fillSmoothCircle(x, mid - 1, 2, pal::QUIET, pal::GROUND); // a small dot between games
    return width;
}

// all the games once: the piece that repeats along the crawl
static int crawlPattern(int x, bool draw)
{
    int w = 0;
    for (int i = 0; i < crawlGames.count; i++)
    {
        w += crawlItem(crawlGames.games[i], x + w, draw);
    }
    return w;
}

// the last copy that had started coming on when the games went: everything after it never joins
static int crawlLastCopy(int w)
{
    return (int)ceilf(crawlStopAt / w) - 1;
}

static bool crawlDone()
{
    int w = crawlPattern(0, false);
    return w <= 0 || crawlTravelled() >= 320 + (crawlLastCopy(w) + 1) * (float)w;
}

static void drawCrawl()
{
    frame.fillRect(BAND.x, BAND.y, BAND.w, BAND.h, pal::GROUND);
    int w = crawlPattern(0, false);
    if (!crawlOn || w <= 0)
    {
        return;
    }
        frame.fillRect(0, TICKER_Y, 320, 1, pal::TRACK);

    // a game's text changing width (a goal, the clock going from 10:00 to 9:59, "Final") moves
    // copy k by k times the change, thousands of pixels an hour into a game. So the start moves
    // so t has to change by k times the change in w, and t comes from how long ago the start was
    if (crawlWidth > 0 && w != crawlWidth)
    {
        int k = max(0, (int)floorf((crawlTravelled() - 320) / crawlWidth)); // the copy on screen now
        float shiftPx = (float)k * (w - crawlWidth);
        // wider means further along, so an earlier start. Negative works too: unsigned maths
        // wraps the same way it does for millis()
        crawlStart -= lroundf(shiftPx * 1000 / CRAWL_PX_S);
    }
    crawlWidth = w;

    // copy k starts at 320 - travelled + k * w: ...

    // after it follows on. While leaving, no new copies join the end
    float t = crawlTravelled();
    int first = max(0, (int)floorf((t - 320) / w));
    int last = crawlEnding ? crawlLastCopy(w) : first + 320 / w + 2;
    for (int k = first; k <= last; k++)
    {
        float x = 320 - t + k * (float)w;
        if (x >= 320)
        {
            break;
        }
        crawlPattern((int)floorf(x), true); // floor, not (int): (int) rounds negatives up, so copies either side of the edge drifted 1 px apart
    }
}

// the takeovers

static unsigned long showLength(Show s)
{
    switch (s)
    {
    case Show::Win:
        return WIN_MS;
    case Show::Summary:
        return SUMMARY_MS;
    case Show::FieldGoal:
        return GOAL_MS + FG_KICK_MS - KICK_MS;
    default:
        return GOAL_MS;
    }
}

static void startShow(Show s, const TeamGame &g)
{
    showing = s;
    showGame = g;
    showStart = millis();
    Serial.printf("game: showing %s\n", s == Show::Summary ? "the summary" : g.id);
}

static void endShow()
{
    showing = Show::None;
    clearPending = true; // everything underneath needs drawing again
}

// a celebration to show as soon as Steve's face is free. A win beats anything waiting
static void queueShow(Show s, const TeamGame &g)
{
    if (pending == Show::Win && s != Show::Win)
    {
        return;
    }
    pending = s;
    pendingGame = g;
    pendingAt = millis();
}

static void rememberMissed(const TeamGame &t)
{
    for (int i = 0; i < missedCount; i++)
    {
        if (strcmp(missed[i].id, t.id) == 0)
        {
            missed[i] = t;
            return;
        }
    }
    if (missedCount < MAX_GAMES)
    {
        missed[missedCount++] = t;
    }
}

void gameInit()
{
    for (int i = 0; i < LOGO_SLOTS; i++)
    {
        logos[i].small = (uint16_t *)ps_malloc(LOGO_SMALL * LOGO_SMALL * sizeof(uint16_t));
        logos[i].big = (uint16_t *)ps_malloc(LOGO_BIG * LOGO_BIG * sizeof(uint16_t));
    }
    Preferences prefs;
    // read-write even though it only reads: read-only fails, with an error in the log, on the
    // very first boot, before anything has been saved
    prefs.begin("steve", false);
    delaySeconds = prefs.getInt("delay", DEFAULT_DELAY_S);
    prefs.end();
}

void gameResult(const GameState &g)
{
    if (!g.ok)
    {
        return; // a failed check says nothing about the games, keep what we had
    }

    for (int i = 0; i < g.count; i++)
    {
        const TeamGame &t = g.games[i];
        Seen *s = seenFor(t.id);
        if (s == nullptr)
        {
            continue;
        }
        Change c = compare(*s, t);
        if (c.event != Event::None)
        {
            Serial.printf("game: %s %s %d - %d %s, %s%s%s\n", t.id, t.us, t.usScore, t.themScore, t.them,
                          eventName(c.event), c.score != ScoreKind::None ? ", " : "",
                          c.score != ScoreKind::None ? scoreName(c.score) : "");
        }
        wantLogos(t.league, t.us);
        wantLogos(t.league, t.them);

        if (inFocus)
        {
            rememberMissed(t); // no horns during focus, the summary shows it after
            continue;
        }
        if (c.event != Event::None)
        {
            startRun(); // anything worth a log line is worth a few passes of the ticker
        }
        if (c.event == Event::Win)
        {
            queueShow(Show::Win, t);
        }
        else if (c.event == Event::OurScore && c.score != ScoreKind::None)
        {
            queueShow(c.score == ScoreKind::Goal ? Show::Goal : c.score == ScoreKind::Touchdown ? Show::Touchdown
                                                                                                : Show::FieldGoal,
                      t);
        }
    }

    // forget games that have gone from the answer, so tomorrow's game starts fresh and last
    // night's 1-0 can't make tonight's first look at 2-0 look like a goal
    for (int i = 0; i < MAX_GAMES; i++)
    {
        bool still = false;
        for (int j = 0; j < g.count; j++)
        {
            still = still || (seen[i].used && strcmp(seen[i].id, g.games[j].id) == 0);
        }
        if (seen[i].used && !still)
        {
            seen[i].used = false;
        }
    }

    latest = g;
}

void gameSetAside(bool a, bool s)
{
    aside = a;
    asleep = s;
}

void updateGame()
{
    unsigned long now = millis();

    // a logo came back
    if (logoVersion() != seenLogo)
    {
        seenLogo = logoVersion();
        logoArrived();
    }
    askNextLogo();

    // focus: from the moment it starts until its ending is put away. A break starting after it
    // counts as put away, so the summary shows then
    bool focusRunning = timerRunning() && timerKind() == TimerKind::Focus;
    if (focusRunning && !inFocus)
    {
        inFocus = true;
        missedCount = 0;
        for (int i = 0; i < latest.count; i++)
        {
            rememberMissed(latest.games[i]); // a game already on counts as one you missed some of
        }
    }
    else if (inFocus && !focusRunning && !(timerViewBusy() && !timerRunning()))
    {
        inFocus = false;
        summaryDue = missedCount > 0;
        pending = Show::None; // anything that happened is in the summary
    }

    // a takeover: finished, or cut short because Steve's needed (a question comes first)
    if (showing != Show::None && (now - showStart >= showLength(showing) || aside || asleep))
    {
        endShow();
    }
    if (pending != Show::None && now - pendingAt > PENDING_MAX_MS)
    {
        pending = Show::None; // it waited so long it's not news anymore
    }
    if (showing == Show::None && !aside && !asleep && !inFocus)
    {
        if (summaryDue)
        {
            summaryDue = false;
            startShow(Show::Summary, missed[0]);
        }
        else if (pending != Show::None)
        {
            startShow(pending, pendingGame);
            pending = Show::None;
        }
    }

    // out of the way of everything else that uses the band, or the whole screen. Also while a
    // celebration waits to start, so the ticker can't give the new score away first (unless he's
    // asleep, when the celebration waits for morning but the ticker doesn't)
    crawlHidden = aside || showing != Show::None || (pending != Show::None && !asleep);

    // a game that's on, but nothing's happened for a while: show it anyway
    bool anyLive = false;
    for (int i = 0; i < latest.count; i++)
    {
        anyLive = anyLive || latest.games[i].live;
    }
    if (anyLive && passesLeft <= 0 && now - lastRunAt >= TICKER_REMIND_MS)
    {
        startRun();
    }

    // count the passes down, but only while they're on screen: time behind a celebration or a
    // question doesn't use them up. One pass is the crawl moving one set of games' width
    if (crawlOn && !crawlEnding && !crawlHidden && passesLeft > 0)
    {
        int w = crawlPattern(0, false);
        if (w > 0)
        {
            passesLeft -= (crawlTravelled() - passesSeenAt) / w;
        }
    }
    passesSeenAt = crawlOn ? crawlTravelled() : 0;

    // the crawl: on while there are passes to show (or a preview), leaving once there aren't. A
    // run that starts behind a celebration waits for it, so it slides in afterwards instead of
    // cutting in halfway. Focus stops it on the spot, with no crawling out and no wiping: the
    // vine is about to take over that part of the screen
    const GameState &src = tickerSource();
    bool want = src.count > 0 && (passesLeft > 0 || previewing()) && (crawlOn || !crawlHidden);
    if (inFocus)
    {
        crawlOn = false;
        crawlWasDrawn = false;
    }
    else if (want)
    {
        crawlGames = src; // the scores change as it goes, the copies on screen show the new ones
        if (!crawlOn)
        {
            crawlOn = true;
            crawlStart = now;
            crawlWidth = 0; // a new crawl, the last one's width means nothing now
        }
        crawlEnding = false;
    }
    else if (crawlOn && !crawlEnding)
    {
        crawlEnding = true;
        crawlStopAt = crawlTravelled();
    }
    if (crawlOn && crawlEnding && crawlDone())
    {
        crawlOn = false;
    }
    
    // something just took the band over: its last frame would otherwise sit there frozen, so
    // redraw the whole screen once without it. A takeover covers everything anyway
    if (crawlWasDrawn && crawlHidden && showing == Show::None)
    {
        clearPending = true;
        crawlWasDrawn = false;
    }
}

// the takeover, opening from the middle like a pair of doors and closing back into it at the
// end. Outside the doors is whatever main drew underneath, so they open from Steve's normal
// screen and close back onto it
static void drawShow(unsigned long e)
{
    unsigned long len = showLength(showing);
    float open = 1;
    if (e < DOOR_MS)
    {
        open = easeOut(e / (float)DOOR_MS);
    }
    else if (e + DOOR_MS > len)
    {
        open = easeOut((len - e) / (float)DOOR_MS);
    }
    int w = (int)(320 * open) & ~1; // even, so both doors move the same
    if (w < 4)
    {
        return;
    }
    int x = 160 - w / 2;

    frame.setViewport(x, 0, w, 240, false); // false: keep drawing in screen coordinates, just clipped
    switch (showing)
    {
    case Show::Goal:
        drawGoal(e, showGame);
        break;
    case Show::Touchdown:
        drawTouchdown(e, showGame);
        break;
    case Show::FieldGoal:
        drawFieldGoal(e, showGame);
        break;
    case Show::Win:
        drawWin(e, showGame);
        break;
    case Show::Summary:
        drawSummary();
        break;
    default:
        break;
    }
    frame.resetViewport();

    if (open < 1)
    {
        // the doors' edges, in the team's colour
        uint16_t edge = showing == Show::Summary ? STEVE_EYE : eyeColour(showGame);
        frame.fillRect(x, 0, 2, 240, edge);
        frame.fillRect(x + w - 2, 0, 2, 240, edge);
    }
}

void drawGame(Rect pushed)
{
    if (showing != Show::None)
    {
        drawShow(millis() - showStart);
        return;
    }

    // the crawl moves every frame, so while it's showing it's drawn every frame. Pushed on its
    // own if the main push doesn't reach the band. Once it's gone, the band is wiped once
    bool visible = crawlOn && !crawlHidden;
    bool cleaning = crawlWasDrawn && !crawlOn;
    crawlWasDrawn = visible;
    if (!visible && !cleaning)
    {
        return;
    }
    drawCrawl();
    if (!contains(pushed, BAND))
    {
        extra = BAND;
        extraPending = true;
    }
}

bool gameOwnsScreen()
{
    return showing != Show::None;
}

bool gameTakeExtra(Rect &out)
{
    if (!extraPending)
    {
        return false;
    }
    extraPending = false;
    out = extra;
    return true;
}

bool gameTakeClear(Rect &out)
{
    if (!clearPending)
    {
        return false;
    }
    clearPending = false;
    out = ALL;
    return true;
}

bool gameTickerUp()
{
    return crawlOn && !crawlHidden;
}

bool gameBusy()
{
    for (int i = 0; i < latest.count; i++)
    {
        if (latest.games[i].live)
        {
            return true;
        }
    }
    return showing != Show::None || pending != Show::None || summaryDue;
}

bool gameTap()
{
    if (showing == Show::None)
    {
        return false;
    }
    endShow();
    return true;
}

int gameDelay()
{
    return delaySeconds;
}

void gameSetDelay(int seconds)
{
    delaySeconds = constrain(seconds, 0, MAX_DELAY_S);
    Preferences prefs;
    prefs.begin("steve", false);
    prefs.putInt("delay", delaySeconds);
    prefs.end();
}

// made-up games for /preview and /gametest
static TeamGame fakeGame(const char *id, const char *league, const char *us, const char *them,
                         uint16_t usColor, uint16_t themColor, int usScore, int themScore, bool live, const char *detail)
{
    TeamGame g = {};
    snprintf(g.id, sizeof(g.id), "%s", id);
    snprintf(g.league, sizeof(g.league), "%s", league);
    snprintf(g.us, sizeof(g.us), "%s", us);
    snprintf(g.them, sizeof(g.them), "%s", them);
    g.usColor = usColor;
    g.themColor = themColor;
    g.usScore = usScore;
    g.themScore = themScore;
    g.live = live;
    snprintf(g.detail, sizeof(g.detail), "%s", detail);
    return g;
}

static TeamGame fakeLeafs(int us, int them, bool live)
{
    return fakeGame("leafs", "nhl", "TOR", "CAR", rgb565(0, 32, 91), rgb565(204, 0, 0), us, them, live,
                    live ? "08:12 - 2nd" : "Final");
}

static TeamGame fakeSaints(int us, int them, bool live)
{
    return fakeGame("saints", "nfl", "NO", "GB", rgb565(211, 188, 141), rgb565(32, 78, 50), us, them, live,
                    live ? "4:21 - 2nd" : "Final");
}

bool gamePreview(const char *what)
{
    if (strcmp(what, "goal") == 0)
    {
        startShow(Show::Goal, fakeLeafs(3, 1, true));
    }
    else if (strcmp(what, "td") == 0)
    {
        startShow(Show::Touchdown, fakeSaints(14, 10, true));
    }
    else if (strcmp(what, "fg") == 0)
    {
        startShow(Show::FieldGoal, fakeSaints(17, 10, true));
    }
    else if (strcmp(what, "win") == 0)
    {
        startShow(Show::Win, fakeLeafs(4, 2, false));
    }
    else if (strcmp(what, "saintswin") == 0)
    {
        startShow(Show::Win, fakeSaints(27, 20, false));
    }
    else if (strcmp(what, "summary") == 0)
    {
        missed[0] = fakeLeafs(3, 1, false);
        missed[1] = fakeSaints(7, 3, true);
        missedCount = 2;
        startShow(Show::Summary, missed[0]);
    }
    else if (strcmp(what, "ticker") == 0)
    {
        preview = {};
        preview.ok = true;
        preview.count = 2;
        preview.games[0] = fakeLeafs(2, 1, true);
        preview.games[1] = fakeSaints(14, 10, true);
        previewUntil = millis() + 30000;
    }
    else
    {
        return false;
    }
    return true;
}

// feeds one made-up answer through compare and prints what came out
static void testStep(Seen &s, const TeamGame &t, const char *want)
{
    Change c = compare(s, t);
    Serial.printf("  %s %d - %d %s: %s%s%s (want %s)\n", t.us, t.usScore, t.themScore, t.live ? "live" : "final",
                  eventName(c.event), c.score != ScoreKind::None ? ", " : "",
                  c.score != ScoreKind::None ? scoreName(c.score) : "", want);
}

void gameSelfTest()
{
    Serial.println("scoring rules:");
    Serial.printf("  1: %s (want goal)\n", scoreName(scoreKind("nhl", 1)));
    Serial.printf("  2: %s (want goal)\n", scoreName(scoreKind("nhl", 2)));
    Serial.printf("  3: %s (want none)\n", scoreName(scoreKind("nhl", 0)));
    Serial.printf("  4: %s (want none)\n", scoreName(scoreKind("nhl", -1)));
    Serial.printf("  5: %s (want touchdown)\n", scoreName(scoreKind("nfl", 6)));
    Serial.printf("  6: %s (want touchdown)\n", scoreName(scoreKind("nfl", 7)));
    Serial.printf("  7: %s (want touchdown)\n", scoreName(scoreKind("nfl", 8)));
    Serial.printf("  8: %s (want field goal)\n", scoreName(scoreKind("nfl", 3)));
    Serial.printf("  9: %s (want none)\n", scoreName(scoreKind("nfl", 1)));
    Serial.printf("  10: %s (want none)\n", scoreName(scoreKind("nfl", 2)));
    Serial.printf("  11: %s (want goal)\n", scoreName(scoreKind("", 1)));

    Serial.println("a hockey game:");
    Seen s = {};
    testStep(s, fakeLeafs(1, 0, true), "first look");
    testStep(s, fakeLeafs(2, 0, true), "our score, goal");
    testStep(s, fakeLeafs(2, 1, true), "their score");
    testStep(s, fakeLeafs(1, 1, true), "correction");
    testStep(s, fakeLeafs(2, 1, false), "win");

    Serial.println("a football game:");
    s = {};
    testStep(s, fakeSaints(0, 0, true), "first look");
    testStep(s, fakeSaints(6, 0, true), "our score, touchdown");
    testStep(s, fakeSaints(7, 0, true), "our score");
    testStep(s, fakeSaints(10, 0, true), "our score, field goal");
    testStep(s, fakeSaints(10, 7, true), "their score");
    testStep(s, fakeSaints(10, 7, false), "win");
}