#include <Arduino.h>
#include <TFT_eSPI.h>
#include "ask.h"
#include "colors.h"
#include "eyes.h"
#include "music.h"
#include "palette.h"
#include "game.h"
#include "timer.h"
#include "timerview.h"
#include "fonts.h"

extern TFT_eSprite frame;

static constexpr uint16_t PLACEHOLDER = pal::TRACK; // an empty cover, until the real one arrives
static constexpr uint16_t NOTE = pal::QUIET;
static constexpr uint16_t NO_ACCENT = pal::QUIET;   // for black and white covers

// the layout: the cover top left, Steve in his headphones beside it, then the title, the
// artist in the cover's colour, and the progress bar with its times. Everything is placed
// from the cover's size (ART_SIZE in ask.h), so changing that one number moves the rest.
// Steve's box never overlaps the other three, so most frames only push his
static const int ART_X = 18, ART_Y = 18;
static const int ART_RADIUS = 7;
static const int ART_BOTTOM = ART_Y + ART_SIZE;
static const int TITLE_Y = ART_BOTTOM + 13;  // top of the title
static const int LINE2_Y = TITLE_Y + 20;     // a title too long for one line takes two
static const int ARTIST_GAP = 25;            // the artist's top, below the title's last line
static const int BAR_Y = TITLE_Y + 60;
static const int TIMES_Y = BAR_Y + 9;        // top of the times under it

static const Rect ART_BOX = {ART_X, ART_Y, ART_SIZE, ART_SIZE};
static const Rect STEVE_BOX = {ART_X + ART_SIZE + 8, 4, 320 - (ART_X + ART_SIZE + 8), TITLE_Y - 9};
static const Rect TEXT_BOX = {0, TITLE_Y - 4, 320, BAR_Y - 2 - (TITLE_Y - 4)};
static const Rect BAR_BOX = {0, BAR_Y - 2, 320, 240 - (BAR_Y - 2)};
static const Rect ALL = {0, 0, 320, 240};

static const int TEXT_X = 20;
static const int TEXT_W = 280;
static const int BAR_X = 20, BAR_W = 280, BAR_H = 4;

// Steve while listening: small, in the middle of the space right of the cover, sized to it
static const float FACE_SCALE = ART_SIZE / 240.0f;
static const int FACE_SHIFT = (ART_X + ART_SIZE + 320) / 2 - CENTER_X;
static const int FACE_OFFSET_Y = ART_Y + ART_SIZE / 2 + 6 - CENTER_Y;

// the headphones, in unscaled sizes, so they grow and shrink with him
static const float BAND_R = 130;
static const float BAND_THICK = 13;
static const float CUP_W = 26, CUP_H = 56, CUP_DROP = 4;

// nodding along to the song's tempo, which the server looks up. Every nod is a quick dip and
// back, however slow the song: he can only move in whole pixels, and a slow 3 px move shows
// as three separate steps. Slow songs just get longer still moments between nods
static const float FASTEST_BPM = 130;       // above this, nod every other beat (half time)
static const unsigned long NOD_MS = 260;    // one dip and back
static const int NOD_PX = 5;
// no tempo: no nodding at all. Nodding at a made-up speed is what looked wrong on slow songs

// his eyes look a little down, toward the song, and glance between a few spots now and then.
// Each glance is a quick move, for the same whole-pixel reason as the nods
static const float GLANCE_X[] = {-6, 0, 6}; // kept small so his eyes stay inside the headphones
static const float LOOK_DOWN = 4;
static const long GLANCE_MIN_MS = 2500, GLANCE_MAX_MS = 5000;

static const unsigned long SETTLE_MS = 400;        // a bit longer than his 300 ms resize
static const unsigned long HIDE_AFTER_MS = 12000;  // the gap between songs reads as "not playing", don't flash away for that
static const unsigned long PAUSED_KEEP_MS = 5UL * 60 * 1000; // a paused song stays up this long, so a tap can start it again

// taps: wait this long after a tap for another one before deciding what they meant.
// About the same as earbuds, short enough that a single tap doesn't feel slow
static const unsigned long MULTI_TAP_MS = 350;
static const int PAUSE_BAR_W = 4, PAUSE_BAR_H = 12, PAUSE_GAP = 4;
static const unsigned long RETURN_DELAY_MS = 500;  // after an answer or a timer, let him get back to normal first

// the song. Paused results come back blank, so this keeps the last one that was playing
static bool haveSong = false;
static NowPlaying song = {};
static unsigned long songAt = 0;       // when that result arrived, to move the progress along
static unsigned long lastPlayingAt = 0;
static unsigned long pausedSince = 0;
// Spotify keeps calling the last song "paused" for hours after you stop listening, so a paused
// song only stays on screen if Steve saw it playing first (or paused it himself). Otherwise
// a reboot would bring up whatever you listened to yesterday
static bool heardPlaying = false;      // a song has played since Steve started
static bool pausedHere = false;        // the current pause happened while he was watching
static int taps = 0;
static unsigned long lastTapAt = 0;
static bool refreshWanted = false;
static bool showingPlaying = false;    // which face he has on: happy while it plays, neutral paused
static char artAsked[32] = "";         // the album whose cover was last requested

static uint16_t *artPixels = nullptr;
static bool artOk = false;             // artPixels holds the current album's cover
static uint16_t accent = NO_ACCENT;

static bool setAside = false;
static bool wasBlocked = false;
static unsigned long unblockedAt = 0;

static bool shown = false;
static unsigned long shownAt = 0;
static bool leaving = false;           // just hidden, Steve still sliding back to the middle
static unsigned long hiddenAt = 0;
static bool clearPending = false;

static bool artDirty = false, textDirty = false, barDirty = false;
static int pushedBarPx = -1;
static long pushedSecond = -1;
static Rect extra = {0, 0, 0, 0};
static bool extraPending = false;

static bool tickerWas = false;         // the game ticker had the bottom band last frame

static bool nudgeMine = false;
static bool gazeMine = false;

static int bobOffset();
// his eyes in the cover's colour, lightened a little, the way the mockup tints them. A
// black and white cover leaves them his own colour
static void tintEyes()
{
    if (accent == NO_ACCENT)
    {
        resetEyeColour();
    }
    else
    {
        setEyeColour(frame.alphaBlend(166, accent, TFT_WHITE)); // 65% the cover, 35% white
    }
}
static int glance = 1;                 // which of GLANCE_X he's looking at
static unsigned long nextGlanceAt = 0;

static Rect unite(Rect a, Rect b)
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    int left = min(a.x, b.x);
    int top = min(a.y, b.y);
    int right = max(a.x + a.w, b.x + b.w);
    int bottom = max(a.y + a.h, b.y + b.h);
    return {left, top, right - left, bottom - top};
}

static bool overlaps(Rect a, Rect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static bool contains(Rect outer, Rect inner)
{
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}

static bool settled()
{
    return millis() - shownAt >= SETTLE_MS;
}

// how far into the song right now: the last answer plus the time since, while it's playing
static unsigned long progressNow()
{
    if (!song.playing)
    {
        return song.progressMs;
    }
    unsigned long p = song.progressMs + (millis() - songAt);
    return p < song.durationMs ? p : song.durationMs;
}

// the cover's most common strong colour, brightened up, for the artist and the progress bar.
// Hues go in 12 buckets, each pixel counting more the more colourful and bright it is
static uint16_t pickAccent(const uint16_t *px)
{
    float weight[12] = {0};
    for (int i = 0; i < ART_SIZE * ART_SIZE; i += 7) // every 7th pixel is plenty
    {
        uint16_t c = px[i];
        float r = ((c >> 11) & 31) / 31.0f;
        float g = ((c >> 5) & 63) / 63.0f;
        float b = (c & 31) / 31.0f;
        float hi = max(r, max(g, b));
        float lo = min(r, min(g, b));
        float sat = hi > 0 ? (hi - lo) / hi : 0;
        if (sat < 0.25f || hi < 0.25f)
        {
            continue; // greys, blacks and whites have no real colour to offer
        }
        // hue from 0 to 6, the usual way: which channel is biggest decides the sixth
        float d = hi - lo;
        float hue = hi == r ? fmodf((g - b) / d + 6, 6) : (hi == g ? (b - r) / d + 2 : (r - g) / d + 4);
        weight[(int)(hue * 2) % 12] += sat * hi;
    }

    int best = 0;
    for (int i = 1; i < 12; i++)
    {
        if (weight[i] > weight[best])
        {
            best = i;
        }
    }
    if (weight[best] < 20)
    {
        return NO_ACCENT; // a black and white cover, or nearly
    }

    // that bucket's middle hue, fairly saturated and full brightness, so it shows on black
    float h = (best + 0.5f) / 2; // 0 to 6
    float s = 0.65f;
    float x = 1 - fabsf(fmodf(h, 2) - 1);
    float r = 0, g = 0, b = 0;
    switch ((int)h)
    {
    case 0: r = 1; g = x; break;
    case 1: r = x; g = 1; break;
    case 2: g = 1; b = x; break;
    case 3: g = x; b = 1; break;
    case 4: r = x; b = 1; break;
    default: r = 1; b = x; break;
    }
    // pull each channel toward white by (1 - s)
    r = 1 - s + s * r;
    g = 1 - s + s * g;
    b = 1 - s + s * b;
    return rgb565(r * 255, g * 255, b * 255);
}

void musicInit()
{
    artPixels = (uint16_t *)ps_malloc(ART_BYTES);
}

void musicResult(const NowPlaying &n)
{
    if (!n.ok)
    {
        return; // a failed check says nothing about the music, keep what we had
    }

    if (!n.playing && !n.paused)
    {
        // stopped, or nothing at all: freeze the bar where it got to. The screen stays up a
        // few seconds in case it's only the gap between songs
        if (haveSong && (song.playing || song.paused))
        {
            song.progressMs = progressNow();
            song.playing = false;
            song.paused = false;
            barDirty = true;
        }
        return;
    }

    if (!haveSong || strcmp(n.title, song.title) != 0 || strcmp(n.artist, song.artist) != 0)
    {
        textDirty = true;
        barDirty = true;
    }
    if (strcmp(n.artId, song.artId) != 0)
    {
        artOk = false; // the old cover is for another album, show the placeholder until this one arrives
        artAsked[0] = '\0';  // and ask for this one, even if it's an album we asked for before
        
        // the colour stays the old album's until the new cover arrives, so it changes once
        
        artDirty = true;
        textDirty = true;
        barDirty = true;
    }

    if (n.paused && !song.paused)
    {
        pausedSince = millis();
        pausedHere = song.playing; // it was playing a moment ago, not paused since before he looked
    }
    if (n.paused != song.paused || n.playing != song.playing)
    {
        barDirty = true; // the pause sign comes or goes
    }

    song = n;
    songAt = millis();
    haveSong = true;
    if (n.playing)
    {
        lastPlayingAt = millis();
        heardPlaying = true;
    }

}

void musicArtReady()
{
    // check which album it's for before copying: a slow download for an older song mustn't
    // replace the cover of the one playing now
    char id[32];
    bool ok = artLatest(id, sizeof(id), nullptr);
    if (strcmp(id, song.artId) != 0)
    {
        return;
    }
    artOk = ok && artPixels != nullptr && artLatest(id, sizeof(id), artPixels);
    if (artOk)
    {
        accent = pickAccent(artPixels);
    }
    else
    {
        accent = NO_ACCENT; // no cover, no colour: quiet grey text and his own eyes
        Serial.println("album art failed, showing a placeholder");
    }
    if (shown)
    {
        tintEyes(); // his eyes take the new cover's colour
    }
    artDirty = true;
    textDirty = true; // the artist and the bar are in the cover's colour
    barDirty = true;
}

bool musicTap()
{
    if (!shown)
    {
        return false;
    }
    taps++;
    lastTapAt = millis();
    return true;
}

void musicControl(const char *action)
{
    if (!playerRequest(action))
    {
        Serial.println("Steve's busy, try again in a sec");
        return;
    }
    refreshWanted = true;

    // show it straight away instead of waiting for Spotify. If it didn't work, the next check
    // puts the screen right again
    unsigned long now = millis();
    if (strcmp(action, "pause") == 0 && song.playing)
    {
        song.progressMs = progressNow();
        song.playing = false;
        song.paused = true;
        songAt = now;
        pausedSince = now;
        pausedHere = true;
        barDirty = true;
    }
    else if (strcmp(action, "play") == 0 && !song.playing)
    {
        song.playing = true;
        song.paused = false;
        songAt = now;
        lastPlayingAt = now;
        barDirty = true;
    }
    else if (strcmp(action, "next") == 0)
    {
        // a quick look to the right, toward the next song, while it changes over
        glance = 2;
        nextGlanceAt = now + 1500;
    }
}

void musicPlayerResult()
{
    char reason[24];
    if (playerLatest(reason, sizeof(reason)))
    {
        return;
    }
    if (strcmp(reason, "no_device") == 0)
    {
        Serial.println("Spotify isn't open on any device, start it on your phone or computer first");
    }
    refreshWanted = true; // undo the guess on screen as soon as possible
}

bool musicTakeRefresh()
{
    bool r = refreshWanted;
    refreshWanted = false;
    return r;
}

void musicSetAside(bool aside)
{
    setAside = aside;
}

static void lookAt(float x, float y)
{
    setGazeTarget(x, y);
    gazeMine = true;
}

static void stopLooking()
{
    if (gazeMine)
    {
        clearGazeTarget();
        gazeMine = false;
    }
}

static void show()
{
    setFaceScale(FACE_SCALE, FACE_OFFSET_Y);
    setFaceShift(FACE_SHIFT);
    setExpression(song.playing ? HAPPY : NEUTRAL);
    showingPlaying = song.playing;
    shown = true;
    tintEyes();
    leaving = false;
    shownAt = millis();
    artDirty = textDirty = barDirty = true; // nothing of it is on screen yet
}

static void hide(bool blocked)
{
    setFaceScale(1.0f, 0);
    setFaceShift(0);
    // put his normal face back only if the music stopped. If an answer or a timer is
    // taking over, it sets its own
    if (!blocked)
    {
        setExpression(NEUTRAL);
    }
    stopLooking();
    resetEyeColour();
    if (nudgeMine)
    {
        setFaceNudge(0, 0);
        nudgeMine = false;
    }
    shown = false;
    leaving = true;
    hiddenAt = millis();
    clearPending = true;
}

void updateMusic()
{
    unsigned long now = millis();

    // a timer is checked here rather than by main, so the music steps aside in the same frame
    // the timer view takes over, before it, and never undoes the timer's layout
    bool blocked = setAside || timerRunning() || timerViewBusy();
    if (wasBlocked && !blocked)
    {
        unblockedAt = now;
    }
    wasBlocked = blocked;
    // ask for the cover only once it can be seen. Songs that come and go during a timer or an
    // answer don't each fetch one, just the song that's on when it's over. If the queue is
    // full, artAsked doesn't change and the next frame tries again
    if (!blocked && artPixels != nullptr && song.artId[0] != '\0' && strcmp(song.artId, artAsked) != 0 &&
        artRequest(song.artId))
    {
        snprintf(artAsked, sizeof(artAsked), "%s", song.artId);
    }

    // the game ticker borrows the bottom of the screen: the bar, and the end of a long
    // title's artist. When it goes, both come back
    if (gameTickerUp() != tickerWas)
    {
        tickerWas = gameTickerUp();
        barDirty = true;
        textDirty = true;
    }

    // up while it plays (and for a few seconds after, between songs), or while a song sits paused
    bool recent = heardPlaying && now - lastPlayingAt < HIDE_AFTER_MS;
    bool pausedUp = song.paused && pausedHere && now - pausedSince < PAUSED_KEEP_MS;
    bool want = haveSong && (recent || pausedUp) && !blocked && now - unblockedAt >= RETURN_DELAY_MS;
    if (want && !shown)
    {
        show();
    }
    else if (!want && shown)
    {
        hide(blocked);
    }

    if (leaving && now - hiddenAt >= SETTLE_MS)
    {
        leaving = false;
    }
    if (!shown)
    {
        taps = 0; // taps only mean something while the screen is up
        return;
    }

    // the taps have stopped coming: one means play or pause, two or more skip
    if (taps > 0 && now - lastTapAt >= MULTI_TAP_MS)
    {
        int count = taps;
        taps = 0;
        if (count == 1)
        {
            musicControl(song.playing ? "pause" : "play");
        }
        else
        {
            musicControl("next");
        }
    }

    // happy while it plays, neutral while it's paused
    if (song.playing != showingPlaying)
    {
        showingPlaying = song.playing;
        setExpression(showingPlaying ? HAPPY : NEUTRAL);
    }

    // every few seconds, look at a different spot. The eyes glide there in about a third of a second
    if ((long)(now - nextGlanceAt) >= 0)
    {
        glance = (glance + random(1, 3)) % 3; // any spot but the current one
        nextGlanceAt = now + random(GLANCE_MIN_MS, GLANCE_MAX_MS);
    }
    lookAt(GLANCE_X[glance], LOOK_DOWN);

    // nodding along while the song plays, still while it's paused
    int bob = 0;
    if (song.playing)
    {
        bob = bobOffset();
    }
    if (bob != 0 || nudgeMine)
    {
        setFaceNudge(0, bob);
        nudgeMine = bob != 0;
    }

    // the bar only needs redrawing when its fill moves a pixel or the time ticks over a second
    unsigned long p = progressNow();
    int barPx = song.durationMs == 0 ? 0 : (int)((uint64_t)BAR_W * p / song.durationMs);
    long second = p / 1000;
    if (barPx != pushedBarPx || second != pushedSecond)
    {
        barDirty = true;
        pushedBarPx = barPx;
        pushedSecond = second;
    }
}

// how far up his head is this frame
static int bobOffset()
{
    if (song.bpm <= 0)
    {
        return 0;
    }

    float bpm = song.bpm;
    while (bpm > FASTEST_BPM)
    {
        bpm /= 2; // half time: nodding at 170 beats a minute just looks frantic
    }
    float beatMs = 60000.0f / bpm;

    // timed from the song's own position, so it starts fresh with each song and stays put
    // through a pause. Where the first beat falls isn't known, so it's the right speed but
    // not guaranteed to land exactly on the beat
    float into = fmodf((float)progressNow(), beatMs);
    if (into >= NOD_MS)
    {
        return 0; // still until the next beat
    }
    // down and back up in one smooth bump. Positive is down: a nod, not a hop
    return (int)(NOD_PX * sinf(PI * into / NOD_MS) + 0.5f);
}

static void drawPlaceholder()
{
    frame.fillSmoothRoundRect(ART_X, ART_Y, ART_SIZE, ART_SIZE, ART_RADIUS, PLACEHOLDER, pal::GROUND);
    // a pair of joined notes in the middle
    int cx = ART_X + ART_SIZE / 2, cy = ART_Y + ART_SIZE / 2;
    frame.fillSmoothCircle(cx - 14, cy + 18, 8, NOTE, PLACEHOLDER);
    frame.fillSmoothCircle(cx + 16, cy + 12, 8, NOTE, PLACEHOLDER);
    frame.fillRect(cx - 8, cy - 22, 4, 40, NOTE);
    frame.fillRect(cx + 22, cy - 28, 4, 40, NOTE);
    frame.fillTriangle(cx - 8, cy - 22, cx + 26, cy - 28, cx + 26, cy - 20, NOTE);
    frame.fillTriangle(cx - 8, cy - 22, cx + 26, cy - 20, cx - 8, cy - 14, NOTE);
}
// the cover's corners rounded off into the ground. The library can't draw an image with
// round corners, so each pixel in a corner that's outside the curve is blended toward the
// ground by how far outside it is: a soft edge, like the shapes drawn with fillSmooth
static void roundCorners(int x, int y, int size, int r)
{
    for (int j = 0; j < r; j++)
    {
        for (int i = 0; i < r; i++)
        {
            // from this pixel's middle to the middle of the corner's circle
            float dx = r - i - 0.5f, dy = r - j - 0.5f;
            float outside = sqrtf(dx * dx + dy * dy) - r + 0.5f;
            if (outside <= 0)
            {
                continue;
            }
            uint8_t keep = outside >= 1 ? 0 : (uint8_t)((1 - outside) * 255);
            // the same spot in all four corners, mirrored
            int xs[2] = {x + i, x + size - 1 - i};
            int ys[2] = {y + j, y + size - 1 - j};
            for (int a = 0; a < 2; a++)
            {
                for (int b = 0; b < 2; b++)
                {
                    uint16_t was = frame.readPixel(xs[a], ys[b]);
                    frame.drawPixel(xs[a], ys[b], frame.alphaBlend(keep, was, pal::GROUND));
                }
            }
        }
    }
}

static void drawArt()
{
    if (!artOk)
    {
        drawPlaceholder();
        return;
    }
    // pushImage sends each value's bytes swapped, the sprite has to be told to swap them back
    frame.setSwapBytes(true);
    frame.pushImage(ART_X, ART_Y, ART_SIZE, ART_SIZE, artPixels);
    frame.setSwapBytes(false);
    roundCorners(ART_X, ART_Y, ART_SIZE, ART_RADIUS);
}

// text that fits maxW in the current font, cut with "..." if it has to be
static void fitLine(char *out, size_t size, const char *text, int maxW)
{
    snprintf(out, size, "%s", text);
    if (frame.textWidth(out) <= maxW)
    {
        return;
    }
    for (int len = strlen(text) - 1; len > 0; len--)
    {
        int keep = len;
        while (keep > 0 && text[keep - 1] == ' ')
        {
            keep--; // so it never reads "word ..."
        }
        snprintf(out, size, "%.*s...", keep, text);
        if (frame.textWidth(out) <= maxW)
        {
            return;
        }
    }
    snprintf(out, size, "...");
}

static void drawText()
{
    char line1[72], line2[72] = "", artist[72];

    frame.setTextDatum(TL_DATUM);
    useFont(frame, Font::Title);

    // the title on one line if it fits, else broken at the last space that lets the first
    // line fit, with the rest on a second line (cut if even that's too long)
    if (frame.textWidth(song.title) <= TEXT_W)
    {
        snprintf(line1, sizeof(line1), "%s", song.title);
    }
    else
    {
        int split = -1;
        for (int i = strlen(song.title) - 1; i > 0; i--)
        {
            if (song.title[i] != ' ')
            {
                continue;
            }
            snprintf(line1, sizeof(line1), "%.*s", i, song.title);
            if (frame.textWidth(line1) <= TEXT_W)
            {
                split = i;
                break;
            }
        }
        if (split < 0)
        {
            fitLine(line1, sizeof(line1), song.title, TEXT_W); // one long word, nothing better than cutting it
        }
        else
        {
            fitLine(line2, sizeof(line2), song.title + split + 1, TEXT_W);
        }
    }

    frame.setTextColor(pal::TEXT, pal::GROUND);
    frame.drawString(line1, TEXT_X, TITLE_Y);
    int artistY = TITLE_Y + ARTIST_GAP;
    if (line2[0] != '\0')
    {
        frame.drawString(line2, TEXT_X, LINE2_Y);
        artistY = LINE2_Y + ARTIST_GAP - 4; // a touch closer, so the two-line title still clears the bar
    }

    useFont(frame, Font::Label);
    fitLine(artist, sizeof(artist), song.artist, TEXT_W);
    frame.setTextColor(accent, pal::GROUND); // the cover's colour, quiet grey until it arrives
    frame.drawString(artist, TEXT_X, artistY);
    releaseFont(frame);
}

static void drawBar()
{
    unsigned long p = progressNow();
    frame.fillSmoothRoundRect(BAR_X, BAR_Y, BAR_W, BAR_H, 2, pal::TRACK, pal::GROUND);
    int fill = song.durationMs == 0 ? 0 : (int)((uint64_t)BAR_W * p / song.durationMs);
    if (fill >= BAR_H) // any shorter and the rounded ends would overlap
    {
        frame.fillSmoothRoundRect(BAR_X, BAR_Y, fill, BAR_H, 2, accent, pal::TRACK);
    }

    char text[16];
    useFont(frame, Font::Label); // its digits are all one width, so the times don't jiggle
    frame.setTextColor(pal::QUIET, pal::GROUND);
    unsigned long s = p / 1000;
    snprintf(text, sizeof(text), "%lu:%02lu", s / 60, s % 60);
    frame.setTextDatum(TL_DATUM);
    frame.drawString(text, BAR_X, TIMES_Y);
    s = song.durationMs / 1000;
    snprintf(text, sizeof(text), "%lu:%02lu", s / 60, s % 60);
    frame.setTextDatum(TR_DATUM);
    frame.drawString(text, BAR_X + BAR_W, TIMES_Y);
    releaseFont(frame);

    // paused: the usual two bars, in the middle between the times
    if (song.paused)
    {
        int x = BAR_X + BAR_W / 2 - PAUSE_GAP / 2 - PAUSE_BAR_W;
        int y = TIMES_Y + 1;
        frame.fillSmoothRoundRect(x, y, PAUSE_BAR_W, PAUSE_BAR_H, 1, pal::TEXT, pal::GROUND);
        frame.fillSmoothRoundRect(x + PAUSE_BAR_W + PAUSE_GAP, y, PAUSE_BAR_W, PAUSE_BAR_H, 1, pal::TEXT, pal::GROUND);
    }
}

static void drawHeadphones()
{
    // drawn wherever he is right now, so they slide and shrink with him and bob along too
    float ax, ay, s;
    faceAnchor(ax, ay, s);
    int r = BAND_R * s;
    int thick = max(3, (int)(BAND_THICK * s));
    // over the top: drawSmoothArc counts clockwise from 6 o'clock, so 95 to 265 is the top half
    frame.drawSmoothArc(ax, ay, r, r - thick, 95, 265, pal::HEADBAND, pal::GROUND, true);
    for (int side = -1; side <= 1; side += 2)
    {
        float cx = ax + side * (r - thick / 2.0f);
        frame.fillSmoothRoundRect(cx - CUP_W * s / 2, ay - CUP_H * s / 2 + CUP_DROP * s, CUP_W * s, CUP_H * s,
                                  9 * s, pal::CUPS, pal::GROUND);
    }
}

// draws one of the still parts if it changed or main cleared it, and remembers to push it
static void drawPart(Rect box, bool &dirty, void (*draw)(), Rect pushed)
{
    if (!dirty && !overlaps(pushed, box))
    {
        return;
    }
    frame.fillRect(box.x, box.y, box.w, box.h, pal::GROUND);
    draw();
    dirty = false;
    if (!contains(pushed, box))
    {
        extra = unite(extraPending ? extra : Rect{0, 0, 0, 0}, box);
        extraPending = true;
    }
}

void drawMusic(Rect pushed)
{
    if (!shown)
    {
        return;
    }
    drawHeadphones();

    // while he's moving into place the card waits, so it never lands on top of him mid-slide.
    // It all appears together on the first frame after
    if (!settled())
    {
        return;
    }
    drawPart(ART_BOX, artDirty, drawArt, pushed);
    drawPart(TEXT_BOX, textDirty, drawText, pushed);
    if (!gameTickerUp())
    {
        drawPart(BAR_BOX, barDirty, drawBar, pushed); // under the game ticker while a game's on
    }
}

bool musicActive()
{
    return shown || leaving;
}

bool musicOwnsFace()
{
    return shown && settled();
}

Rect musicRegion()
{
    // the whole screen while he moves in or out (he crosses everything), then just his box
    if (!shown || !settled())
    {
        return ALL;
    }
    return STEVE_BOX;
}

bool musicTakeExtra(Rect &out)
{
    if (!extraPending)
    {
        return false;
    }
    extraPending = false;
    out = extra;
    return true;
}

bool musicTakeClear(Rect &out)
{
    if (!clearPending)
    {
        return false;
    }
    clearPending = false;
    out = ALL;
    return true;
}