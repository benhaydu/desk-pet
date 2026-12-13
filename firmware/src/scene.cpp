#include <TFT_eSPI.h>
#include "eyes.h"
#include "scene.h"
#include "colors.h"
#include "palette.h"

extern TFT_eSprite frame;

// how long a scene stays up, about as long as the longest headline
static const unsigned long SCENE_HOLD_MS = 7000;

// the face's width, from the top of the screen down to the headline strip.
// staying inside the face's width keeps the push time reasonable
static const Rect SCENE_AREA = {REGION_X, 0, REGION_W, REGION_Y + REGION_H};

// the storm's flash has to light the whole sky to look like lightning, and the suns sun beams so it goes edge to edge,
// still stopping at the headline strip. About 10% more to push than the face's width
static const Rect FULL_W_AREA = {0, 0, 320, REGION_Y + REGION_H};


static constexpr uint16_t RAIN_BLUE = rgb565(55, 138, 221);
static constexpr uint16_t SUN_YELLOW = rgb565(250, 199, 117);
static constexpr uint16_t CLOUD_LIGHT = rgb565(211, 209, 199);
static constexpr uint16_t CLOUD_MID = rgb565(180, 178, 169);
static constexpr uint16_t CLOUD_GREY = rgb565(136, 135, 128);
static constexpr uint16_t CLOUD_DARK = rgb565(95, 94, 90);
static constexpr uint16_t STORM_CLOUD = rgb565(68, 68, 65);
static constexpr uint16_t STORM_CLOUD_DARK = rgb565(44, 44, 42);
static constexpr uint16_t STORM_FLASH = rgb565(57, 57, 57);
static constexpr uint16_t LIGHTNING = rgb565(250, 199, 117);
static constexpr uint16_t SNOW_WHITE = rgb565(255, 255, 255);
static constexpr uint16_t SNOW_GROUND = rgb565(241, 239, 232);
static constexpr uint16_t HAT_DARK = rgb565(44, 44, 42);
static constexpr uint16_t CARROT = rgb565(216, 90, 48);
static constexpr uint16_t TWIG_BROWN = rgb565(153, 60, 29);
static constexpr uint16_t FOG_GREY = rgb565(180, 178, 169);

// faces the scenes put on
static const Expression SUN_SQUINT = {0, 0, 22};
static const Expression FOG_SQUINT = {15, 15, 14};
static const Expression WORRIED = {0, 20, 0};

struct Pt
{
    float x, y;
};

// the same number in always gives the same "random" 0..1 out,
// so each drop, flake or bolt keeps its own spot from frame to frame
static float hash01(uint32_t n)
{
    n *= 2654435761u;
    n ^= n >> 13;
    n *= 0x5bd1e995u;
    n ^= n >> 15;
    return (n & 0xFFFF) / 65535.0f;
}
// a puffy cloud from four circles and a flat bottom, s scales it
static void drawCloud(float x, float y, float s, uint16_t color)
{
    frame.fillCircle(x, y, 22 * s, color);
    frame.fillCircle(x + 22 * s, y - 10 * s, 26 * s, color);
    frame.fillCircle(x + 48 * s, y, 22 * s, color);
    frame.fillCircle(x + 24 * s, y + 6 * s, 24 * s, color);
    frame.fillRect(x - 4 * s, y, 56 * s, 22 * s, color);
}

// slanted rain drops falling across the storm, starting a little past the right edge since
// they drift left as they fall
static void drawRainDrops(unsigned long t, int count, int speed, float slant, int top, int fallH, int offsetX)
{
    for (int i = 0; i < count; i++)
    {
        int y = top + (t * speed / 1000 + (int)(hash01(i + 100) * fallH)) % fallH;
        int x = FULL_W_AREA.x + hash01(i) * (FULL_W_AREA.w + 60) - (y - top) * slant + offsetX;
        int dx = 2 + slant * 6;
        frame.drawLine(x, y, x - dx, y + 9, RAIN_BLUE);
        frame.drawLine(x + 1, y, x + 1 - dx, y + 9, RAIN_BLUE);
    }
}

// rain: a small dark cloud raining on him, his outer lids down a little, and a puddle
// rippling under him. Mostly dark: the only colour is his eyes and the rain

static const Expression RAIN_SAD = {0, 18, 0}; // the outer corners of his eyes drop, a touch sad
// smaller and a bit lower, to make room for the cloud. Sized so even a full glance up or down
// stays between the cloud and the headline strip: 120 + 12 +/- (30 + 45) * 0.75 is y 76 to 188
static const float RAIN_FACE_SCALE = 0.75f;
static const int RAIN_FACE_OFFSET_Y = 12;

static const Pt CLOUD_MID_PT = {160, 40};
static const int CLOUD_HALF_W = 95; // a little wider than his eyes, so the rain covers all of him
static const int RAIN_DROPS = 12;
static const int RAIN_DROP_LEN = 10;
static const int RAIN_SPEED = 150;      // px per second
static const int RAIN_TOP = 60;         // drops start up inside the cloud, so they slide out of it
static const int RAIN_BOTTOM = 182;     // and land in the puddle
static const int RAIN_LEFT = CLOUD_MID_PT.x - CLOUD_HALF_W + 12; // the cloud's width, less
static const int RAIN_RIGHT = CLOUD_MID_PT.x + CLOUD_HALF_W - 8;  // its rounded ends

static const Pt PUDDLE = {160, 186};
static const float PUDDLE_RX = 90, PUDDLE_RY = 5;
static const uint8_t PUDDLE_FILL_ALPHA = 40; // just a hint of blue on the ground
static const unsigned long RIPPLE_MS = 1600; // one ring spreading out to the puddle's edge
static const int RIPPLE_RINGS = 2;           // half a cycle apart

static void rainBegin()
{
    setFaceScale(RAIN_FACE_SCALE, RAIN_FACE_OFFSET_Y);
    setExpression(RAIN_SAD);
}

static void rainEnd()
{
    setFaceScale(1.0f, 0);
    setExpression(NEUTRAL);
}

// a ring lying flat on the puddle, as short smooth line pieces. The colour is worked out
// against the puddle once, so a faint ring is just a darker blue, no real transparency.
// The soft edges blend into the puddle's colour too, so rings crossing don't cut dark gaps
static void flatRing(Pt c, float rx, float ry, uint8_t alpha, uint16_t under)
{
    uint16_t colour = frame.alphaBlend(alpha, pal::RAIN, under);
    const int pieces = 28;
    float px = c.x + rx, py = c.y;
    for (int k = 1; k <= pieces; k++)
    {
        float a = k * 2 * PI / pieces;
        float nx = c.x + rx * cosf(a), ny = c.y + ry * sinf(a);
        frame.drawWideLine(px, py, nx, ny, 1.5f, colour, under);
        px = nx;
        py = ny;
    }
}

// behind him, so his eyes are in front of the rain falling past them
static void rainBack(unsigned long t)
{
    // the drops: each starts at its own height and they all fall at the same speed, a little
    // slanted, like the mockup's. A drop near the bottom fades, so it sinks into the puddle
    const int fall = RAIN_BOTTOM - RAIN_TOP;
    for (int i = 0; i < RAIN_DROPS; i++)
    {
        float x = RAIN_LEFT + hash01(i + 7) * (RAIN_RIGHT - RAIN_LEFT);
        int y = RAIN_TOP + (int)((t * RAIN_SPEED / 1000 + (int)(hash01(i + 300) * fall)) % fall);
        float left = 1 - (y - RAIN_TOP) / (float)fall; // 1 at the cloud, 0 at the puddle
        uint8_t alpha = left > 0.25f ? 255 : (uint8_t)(255 * left / 0.25f);
        uint16_t colour = frame.alphaBlend(alpha, pal::RAIN, pal::GROUND);
        frame.drawWideLine(x, y, x - 2.5f, y + RAIN_DROP_LEN, 2, colour, pal::GROUND);
    }

    // the cloud, drawn after the drops so it hides them until they fall out of it. Four
    // round puffs over a flat, rounded bottom. No background colour given, so where puffs
    // overlap their soft edges blend into each other instead of into the ground
    frame.fillSmoothCircle(CLOUD_MID_PT.x - 54, CLOUD_MID_PT.y + 10, 22, pal::CLOUD);
    frame.fillSmoothCircle(CLOUD_MID_PT.x - 20, CLOUD_MID_PT.y - 1, 28, pal::CLOUD);
    frame.fillSmoothCircle(CLOUD_MID_PT.x + 18, CLOUD_MID_PT.y - 5, 30, pal::CLOUD);
    frame.fillSmoothCircle(CLOUD_MID_PT.x + 54, CLOUD_MID_PT.y + 9, 22, pal::CLOUD);
    frame.fillSmoothRoundRect(CLOUD_MID_PT.x - CLOUD_HALF_W, CLOUD_MID_PT.y + 6, CLOUD_HALF_W * 2, 28, 14, pal::CLOUD);

    // the puddle: a dim pool with a faint rim, and rings spreading out from the middle as
    // the drops land
    uint16_t pool = frame.alphaBlend(PUDDLE_FILL_ALPHA, pal::RAIN, pal::GROUND);
    frame.fillEllipse(PUDDLE.x, PUDDLE.y, PUDDLE_RX, PUDDLE_RY, pool);
    flatRing(PUDDLE, PUDDLE_RX, PUDDLE_RY, 110, pool);
    for (int r = 0; r < RIPPLE_RINGS; r++)
    {
        float p = ((t + r * RIPPLE_MS / RIPPLE_RINGS) % RIPPLE_MS) / (float)RIPPLE_MS; // 0 to 1
        float rx = 10 + (PUDDLE_RX - 14) * p;
        flatRing(PUDDLE, rx, rx * PUDDLE_RY / PUDDLE_RX, (uint8_t)(150 * (1 - p)), pool);
    }
}

static const Pt SUN = {160, 36};
static const int SUN_R = 18;
static const int SUN_RAYS = 10;       // the short spikes around the sun
static const int BEAMS = 9;           // the long beams fanning down
static const float BEAM_LEN = 340;    // long enough to reach past the screen's edges
static const float BEAM_HALF = 0.05f; // half a beam's width, in radians

static void sunBegin()
{
    setExpression(SUN_SQUINT);
    setGazeTarget(0, -10); // looking up toward the sun
}

static void sunEnd()
{
    setExpression(NEUTRAL);
    clearGazeTarget();
}

// a point dist away from the sun's centre, in direction a (radians, 0 = right, PI/2 = down)
static Pt fromSun(float a, float dist)
{
    return {SUN.x + cosf(a) * dist, SUN.y + sinf(a) * dist};
}

static void sunBack(unsigned long t)
{
    float ts = t / 1000.0f;

    // beams fan out below the sun, from down-right round to down-left.
    // over a black background a see-through beam looks the same as a solid dark one,
    // so each beam is a plain colour blended once per frame, way cheaper than real transparency
    float sway = 0.04f * sinf(ts * 0.5f);
    for (int i = 0; i < BEAMS; i++)
    {
        float a = PI * 0.2f + i * PI * 0.075f + sway;
        // every other beam a little brighter, and each one pulses on its own
        int alpha = 31 + 15 * sinf(ts * 1.3f + i * 1.7f) + (i % 2 == 0 ? 13 : 0);
        uint16_t color = frame.alphaBlend(alpha, SUN_YELLOW, pal::GROUND);

        Pt left = fromSun(a - BEAM_HALF, BEAM_LEN);
        Pt right = fromSun(a + BEAM_HALF, BEAM_LEN);
        frame.fillTriangle(SUN.x, SUN.y, left.x, left.y, right.x, right.y, color);
    }

    // the sun on top of its beams, with short spikes slowly turning around it
    frame.fillCircle(SUN.x, SUN.y, SUN_R, SUN_YELLOW);
    for (int i = 0; i < SUN_RAYS; i++)
    {
        float a = i * 2 * PI / SUN_RAYS + ts * 0.35f;
        float len = SUN_R + 13 + 2 * sinf(ts * 3 + i);

        // a thin triangle: a 5 px wide base just off the sun, coming to a point further out
        Pt base = fromSun(a, SUN_R + 5);
        float px = -sinf(a) * 2.5f, py = cosf(a) * 2.5f; // sideways from the spike's direction
        Pt tip = fromSun(a, len);
        frame.fillTriangle(base.x + px, base.y + py, base.x - px, base.y - py, tip.x, tip.y, SUN_YELLOW);
    }
}

// cloud: five clouds drifting at different heights and speeds, he watches the biggest

struct DriftingCloud
{
    float y;
    float scale;
    float speed; // px per second
    uint16_t color;
    float offset; // where it starts along its loop
};

static const DriftingCloud CLOUDS[] = {
    {20, 0.8f, 12, CLOUD_DARK, 0},
    {38, 1.1f, 20, CLOUD_MID, 160},
    {26, 0.6f, 30, CLOUD_GREY, 290},
    {64, 0.7f, 16, CLOUD_LIGHT, 60},
    {14, 0.9f, 24, CLOUD_LIGHT, 230},
};
static const int NUM_CLOUDS = sizeof(CLOUDS) / sizeof(CLOUDS[0]);
static const float CLOUD_LOOP = 460; // each cloud travels this far, then starts again off the left

static float cloudX(const DriftingCloud &cl, float ts)
{
    return fmodf(ts * cl.speed + cl.offset, CLOUD_LOOP) - 90;
}

static void cloudEnd()
{
    clearGazeTarget();
}

static void cloudFront(unsigned long t)
{
    float ts = t / 1000.0f;

    // watch the biggest cloud that's on screen
    float best = 0, targetX = 0;
    for (int i = 0; i < NUM_CLOUDS; i++)
    {
        float x = cloudX(CLOUDS[i], ts);
        if (CLOUDS[i].scale > best && x > 0 && x < 300)
        {
            best = CLOUDS[i].scale;
            targetX = (x + 24 * CLOUDS[i].scale - 160) / 3;
        }
    }
    // scenes only draw, but this is the simplest place to steer the eyes each frame
    setGazeTarget(targetX, -12);

    for (int i = 0; i < NUM_CLOUDS; i++)
    {
        drawCloud(cloudX(CLOUDS[i], ts), CLOUDS[i].y, CLOUDS[i].scale, CLOUDS[i].color);
    }
}

// snow: falling flakes, a snow bank along the bottom and a little snowman

static const int FLAKES = 26;
static const int GROUND_Y = 186;
static const Pt SNOWMAN = {36, 0}; // only x is used, it stands on the ground

static void snowEnd()
{
    clearGazeTarget();
}

static void drawSnowman()
{
    int x = SNOWMAN.x;
    frame.fillCircle(x, 174, 13, SNOW_WHITE); // bottom
    frame.fillCircle(x, 154, 9, SNOW_WHITE);  // middle
    frame.fillCircle(x, 139, 7, SNOW_WHITE);  // head

    frame.fillRect(x - 7, 126, 14, 8, HAT_DARK); // hat
    frame.fillRect(x - 10, 133, 20, 3, HAT_DARK);

    frame.fillRect(x - 3, 137, 2, 2, TFT_BLACK); // eyes
    frame.fillRect(x + 2, 137, 2, 2, TFT_BLACK);
    frame.fillTriangle(x, 140, x + 8, 141, x, 142, CARROT);

    frame.drawLine(x - 9, 152, x - 20, 146, TWIG_BROWN); // arms
    frame.drawLine(x + 9, 152, x + 20, 146, TWIG_BROWN);
}

static void snowFront(unsigned long t)
{
    float ts = t / 1000.0f;

    // every 7 seconds he spends 2 looking over at the snowman
    if (t % 7000 > 5000)
    {
        setGazeTarget(-45, 20);
    }
    else
    {
        clearGazeTarget();
    }

    for (int i = 0; i < FLAKES; i++)
    {
        float x = fmodf(hash01(i) * 320 + sinf(ts * 1.5f + i) * 8 + 320, 320);
        float y = fmodf(ts * 26 + hash01(i + 3) * 190, 190);
        if (y < GROUND_Y - 4) // flakes vanish into the snow bank
        {
            frame.fillCircle(x, y, 1 + hash01(i + 5) * 2, SNOW_WHITE);
        }
    }

    // a flat bank with bumps along the top
    frame.fillRect(SCENE_AREA.x, GROUND_Y, SCENE_AREA.w, SCENE_AREA.y + SCENE_AREA.h - GROUND_Y, SNOW_GROUND);
    for (int i = 0; i < 9; i++)
    {
        frame.fillEllipse(i * 40 + 10, GROUND_Y + 1, 26, 6, SNOW_GROUND);
    }

    drawSnowman();
}

// fog: four bands drifting both ways, see-through so his eyes still show

static const int FOG_BANDS = 4;

// a rounded band drawn on every other row, which looks see-through and costs nothing
static void drawFogBand(int x, int y, int w, int h)
{
    float r = h / 2.0f;
    for (int row = y; row < y + h; row += 2)
    {
        // pull the ends in near the top and bottom so the band has rounded ends
        float dy = row - (y + r);
        int inset = r - sqrtf(max(0.0f, r * r - dy * dy));
        frame.drawFastHLine(x + inset, row, w - 2 * inset, FOG_GREY);
    }
}

static void fogBegin()
{
    setExpression(FOG_SQUINT);
}

static void fogEnd()
{
    setExpression(NEUTRAL);
}

static void fogFront(unsigned long t)
{
    float ts = t / 1000.0f;
    for (int i = 0; i < FOG_BANDS; i++)
    {
        int y = 64 + i * 32;
        float dir = (i % 2) ? -1 : 1;
        // the + 440 keeps fmodf positive when the band moves left
        float off = fmodf(fmodf(dir * ts * (12 + i * 5) + i * 97, 440) + 440, 440) - 110;
        drawFogBand(off - 150, y, 290, 21);
        drawFogBand(off + 175, y + 5, 230, 17);
    }
}

// storm: dark cloud bank, slanted rain, worried eyes, lightning with a startle and a shake

static const unsigned long STORM_CYCLE_MS = 3400;

struct StormMoment
{
    uint32_t strike; // which strike this is, picks its side and shape
    unsigned long p; // ms since this strike
    bool flash;      // the double flicker
    float startle;   // 0..1..0 just after the strike
    int shake;       // px, the "thunder" a moment later
    int side;        // -1 left, 1 right
};

static StormMoment stormAt(unsigned long t)
{
    StormMoment m;
    m.strike = t / STORM_CYCLE_MS;
    m.p = t % STORM_CYCLE_MS;
    m.flash = m.p < 70 || (m.p > 130 && m.p < 200);
    m.startle = m.p < 450 ? sinf(m.p / 450.0f * PI) : 0;
    m.shake = 0;
    if (m.p > 250 && m.p < 700)
    {
        float fade = 1 - (m.p - 250) / 450.0f;
        m.shake = 3 * fade * sinf(m.p * 0.09f);
    }
    m.side = hash01(m.strike) > 0.5f ? 1 : -1;
    return m;
}

static void stormBegin()
{
    setExpression(WORRIED);
}

static void stormEnd()
{
    setExpression(NEUTRAL);
    setFaceNudge(0, 0);
    setFaceStretch(1.0f);
}

static void stormBack(unsigned long t)
{
    // the flash lights up everything behind him
    if (stormAt(t).flash)
    {
        frame.fillRect(FULL_W_AREA.x, FULL_W_AREA.y, FULL_W_AREA.w, FULL_W_AREA.h, STORM_FLASH);
    }
}

static void stormFront(unsigned long t)
{
    StormMoment m = stormAt(t);

    // he flinches away from the strike, then the thunder shakes him
    setFaceNudge(-m.side * 6 * m.startle + m.shake, -8 * m.startle);
    setFaceStretch(1 + 0.1f * m.startle);

    drawRainDrops(t, 34, 230, 0.35f, 30, 165, m.shake);

    for (int i = 0; i < 9; i++)
    {
        float s = 0.95f + hash01(i + 40) * 0.3f;
        drawCloud(-30 + i * 42 + m.shake, 8 + (i % 2) * 6, s, (i % 2) ? STORM_CLOUD_DARK : STORM_CLOUD);
    }

    if (m.flash)
    {
        // a jagged bolt off to one side, each strike gets its own shape
        int x = 160 + m.side * (95 + hash01(m.strike + 3) * 25) + m.shake;
        int y = 34;
        for (int s = 1; s <= 5; s++)
        {
            int nx = x + (hash01(m.strike * 7 + s) * 2 - 1) * 14;
            int ny = y + 22;
            for (int w = -1; w <= 1; w++)
            {
                frame.drawLine(x + w, y, nx + w, ny, LIGHTNING);
            }
            if (s == 2)
            {
                // a small branch partway down
                frame.drawLine(nx, ny, nx + m.side * 18, ny + 18, LIGHTNING);
            }
            x = nx;
            y = ny;
        }
    }
}

struct Scene
{
    const char *name;
    void (*begin)();                // runs once when the scene starts, or nullptr
    void (*end)();                  // runs once when it ends, to undo begin
    void (*back)(unsigned long t);  // drawn before the face, or nullptr
    void (*front)(unsigned long t); // drawn after the face, or nullptr
    Rect region;
};

// names have to match the server's Scene list exactly
static const Scene SCENES[] = {
    {"rain", rainBegin, rainEnd, rainBack, nullptr, SCENE_AREA},
    {"sun", sunBegin, sunEnd, sunBack, nullptr, FULL_W_AREA},
    {"cloud", nullptr, cloudEnd, nullptr, cloudFront, SCENE_AREA},
    {"snow", nullptr, snowEnd, nullptr, snowFront, SCENE_AREA},
    {"fog", fogBegin, fogEnd, nullptr, fogFront, SCENE_AREA},
    {"storm", stormBegin, stormEnd, stormBack, stormFront, FULL_W_AREA},
};
static const size_t NUM_SCENES = sizeof(SCENES) / sizeof(SCENES[0]);

static const Scene *current = nullptr; // nullptr = no scene
static unsigned long shownAt = 0;

// after a scene ends, its area still has the last frame on screen
static bool clearPending = false;
static Rect clearRegion = {0, 0, 0, 0};

void sceneShow(const char *name)
{
    for (size_t i = 0; i < NUM_SCENES; i++)
    {
        if (strcmp(SCENES[i].name, name) == 0)
        {
            // undo whatever the old scene did to the face before the new one starts
            if (current != nullptr && current->end != nullptr)
            {
                current->end();
            }
            current = &SCENES[i];
            shownAt = millis();
            if (current->begin != nullptr)
            {
                current->begin();
            }
            return;
        }
    }
    // "none", or a scene the board doesn't know yet
    sceneHide();
}

void updateScene()
{
    if (current != nullptr && millis() - shownAt >= SCENE_HOLD_MS)
    {
        sceneHide();
    }
}

// clip to the scene's area, so nothing can draw into the headline strip
// or outside the part of the screen that gets pushed
static void drawLayer(void (*layer)(unsigned long t))
{
    if (current == nullptr || layer == nullptr)
    {
        return;
    }
    const Rect &r = current->region;
    frame.setViewport(r.x, r.y, r.w, r.h, false); // false = keep using screen coordinates
    layer(millis() - shownAt);
    frame.resetViewport();
}

void drawSceneBack()
{
    if (current != nullptr)
    {
        drawLayer(current->back);
    }
}

void drawSceneFront()
{
    if (current != nullptr)
    {
        drawLayer(current->front);
    }
}

Rect sceneRegion()
{
    if (current == nullptr)
    {
        return {0, 0, 0, 0};
    }
    return current->region;
}

bool sceneTakeClear(Rect &out)
{
    if (!clearPending)
    {
        return false;
    }
    out = clearRegion;
    clearPending = false;
    return true;
}

bool sceneActive()
{
    return current != nullptr;
}

void sceneHide()
{
    if (current == nullptr)
    {
        return; // nothing showing, nothing to clear
    }
    // main wipes and pushes this area once, so the last frame doesn't stay on screen
    clearRegion = current->region;
    clearPending = true;
    if (current->end != nullptr)
    {
        current->end();
    }
    current = nullptr;
}