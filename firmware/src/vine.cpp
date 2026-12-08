#include <Arduino.h>
#include <TFT_eSPI.h>
#include "colors.h"
#include "vine.h"
#include "palette.h"

extern TFT_eSprite frame;

// the plant in the darker green, so it doesn't compete with his eyes. Every other leaf a
// little dimmer, so neighbours don't blend together. Amber flowers: time's up, it bloomed
static constexpr uint16_t STEM = pal::PLANT;
static constexpr uint16_t LEAF = pal::PLANT;
static constexpr uint16_t LEAF_DIM = rgb565(0x4D, 0x75, 0x4C); // PLANT at 80% on the ground
static constexpr uint16_t PETALS = pal::AMBER;
static constexpr uint16_t FLOWER_MIDDLE = pal::POT_RIM;

// a clay pot in the bottom right: a flat rim over a body that narrows toward the bottom
static const int POT_X = 238;       // its middle
static const int RIM_TOP = 177;
static const int RIM_HALF_W = 23;
static const int RIM_H = 7;
static const int BODY_TOP = RIM_TOP + RIM_H;
static const int BODY_HALF_TOP = 20, BODY_HALF_BOTTOM = 15;
static const int POT_BOTTOM = 208;
static const int SOIL_Y = RIM_TOP + 2; // height 0 of the vine: just behind the rim
static const int FULL_HEIGHT = 42;     // full grown, the tip is at y 137, its flower still under y 126

// it leans a little side to side as it climbs, fading in over the first 14 px, so it
// comes straight up out of the pot before it starts to wander
static const float WIND_PX = 3;
static const float WIND_SCALE = 12;
static const float WIND_RAMP = 14;

static const int STEM_STEP = 3; // the stem is short straight pieces this tall
static const int STEM_WIDTH = 3;

// a leaf every 13 px, alternating sides. Each one unfurls over the 10 px of growth after
// the stem passes it, so they grow in instead of appearing
static const int LEAF_FIRST = 12;
static const int LEAF_GAP = 13;
static const int LEAF_COUNT = (FULL_HEIGHT - LEAF_FIRST + LEAF_GAP - 1) / LEAF_GAP; // 3
static const float LEAF_LEN = 15;
static const float LEAF_UNFURL = 10;
static const float LEAF_WIDTH = 0.34f; // half its width at the widest point, as a fraction of its length
static const int LEAF_SIDES = 6;       // points along each edge of the leaf shape

// flowers sit just past every other leaf's tip, plus a bigger one on top
static const float FLOWER_R = 4;
static const float TOP_FLOWER = 1.4f;
static const float FLOWER_OUT_X = 12, FLOWER_OUT_Y = -5;
static const float POP_STAGGER = 0.18f; // each flower starts this far into the bloom after the one below
static const float POP_LENGTH = 0.3f;   // and takes this much of it to open

static float clamp01(float v)
{
    return v < 0 ? 0 : (v > 1 ? 1 : v);
}

// overshoots a little past 1 and settles back, so the flowers pop
static float easeOutBack(float t)
{
    const float c1 = 1.70158f;
    const float c3 = c1 + 1;
    float u = t - 1;
    return 1 + c3 * u * u * u + c1 * u * u;
}

// the vine's middle at a height above the soil
static float stemX(float h)
{
    float ramp = clamp01(h / WIND_RAMP);
    ramp = ramp * ramp * (3 - 2 * ramp); // eases in and out, so there's no kink where it starts
    return POT_X + WIND_PX * ramp * sinf(h / WIND_SCALE);
}

static float stemY(float h)
{
    return SOIL_Y - h;
}

int vineGrowthPx(float growth)
{
    return (int)(clamp01(growth) * FULL_HEIGHT + 0.5f);
}

void vineTip(float growth, int &x, int &y)
{
    float h = vineGrowthPx(growth);
    x = (int)stemX(h);
    y = (int)stemY(h);
}

static void drawPot(int shiftX)
{
    int x = POT_X + shiftX;

    // the body narrows toward the bottom: a trapezoid as two triangles
    frame.fillTriangle(x - BODY_HALF_TOP, BODY_TOP, x + BODY_HALF_TOP, BODY_TOP, x + BODY_HALF_BOTTOM, POT_BOTTOM, pal::POT);
    frame.fillTriangle(x - BODY_HALF_TOP, BODY_TOP, x + BODY_HALF_BOTTOM, POT_BOTTOM, x - BODY_HALF_BOTTOM, POT_BOTTOM, pal::POT);

    // the rim in front, a shade darker, so the two read as separate pieces
    frame.fillSmoothRoundRect(x - RIM_HALF_W, RIM_TOP, 2 * RIM_HALF_W, RIM_H, 2, pal::POT_RIM, pal::GROUND);
}

// a pointed oval from its base along an angle, drawn as a fan of triangles from the base.
// The shape is convex, so a fan from any point on its edge covers it exactly
static void drawLeaf(float bx, float by, float len, float angleDeg, uint16_t colour)
{
    float a = angleDeg * PI / 180;
    float ca = cosf(a), sa = sinf(a);

    // the outline in the leaf's own direction: along it is u, across it is v.
    // Up one edge to the tip, back down the other
    float px[2 * LEAF_SIDES];
    float py[2 * LEAF_SIDES];
    int n = 0;
    for (int i = 1; i <= LEAF_SIDES; i++)
    {
        float t = i / (float)LEAF_SIDES;
        float u = t * len, v = -sinf(t * PI) * len * LEAF_WIDTH;
        px[n] = bx + u * ca - v * sa;
        py[n] = by + u * sa + v * ca;
        n++;
    }
    for (int i = LEAF_SIDES - 1; i >= 0; i--)
    {
        float t = i / (float)LEAF_SIDES;
        float u = t * len, v = sinf(t * PI) * len * LEAF_WIDTH;
        px[n] = bx + u * ca - v * sa;
        py[n] = by + u * sa + v * ca;
        n++;
    }
    for (int i = 0; i + 1 < n; i++)
    {
        frame.fillTriangle(bx, by, px[i], py[i], px[i + 1], py[i + 1], colour);
    }
}

static void drawFlower(float x, float y, float r, uint16_t colour)
{
    if (r < 1)
    {
        return;
    }
    // five round petals around a middle, the first pointing straight up. drawSpot takes a
    // float radius, so a flower opening grows smoothly instead of in whole-pixel steps
    for (int k = 0; k < 5; k++)
    {
        float a = k * 2 * PI / 5 - PI / 2;
        frame.drawSpot(x + cosf(a) * r, y + sinf(a) * r, r * 0.75f, colour);
    }
    frame.drawSpot(x, y, r * 0.55f, FLOWER_MIDDLE);
}

void drawVine(float growth, float bloom, int shiftX)
{
    float h = vineGrowthPx(growth);
    if (h <= 0)
    {
        drawPot(shiftX);
        return;
    }

    // the stem, bottom to top. No background colour given, so the smooth edges blend with
    // whatever's under them (the soil, the piece before) instead of with black. That's why
    // timerview always clears the vine's box before drawing it
    // starting a pixel up, so the stem's rounded end stays inside the soil and off the rim
    float lastX = stemX(1) + shiftX, lastY = stemY(1);
    for (float s = STEM_STEP; s < h + STEM_STEP; s += STEM_STEP)
    {
        float at = s < h ? s : h; // the last piece stops exactly at the tip
        float x = stemX(at) + shiftX, y = stemY(at);
        frame.drawWideLine(lastX, lastY, x, y, STEM_WIDTH, STEM);
        lastX = x;
        lastY = y;
    }

    // leaves, and where each odd one's flower goes. Folded leaves get no flower, so the
    // flowers go away with their leaves when the vine pulls back in
    float flowerX[LEAF_COUNT / 2 + 1], flowerY[LEAF_COUNT / 2 + 1], flowerSize[LEAF_COUNT / 2 + 1];
    int flowers = 0;
    for (int i = 0; i < LEAF_COUNT; i++)
    {
        float lh = LEAF_FIRST + i * LEAF_GAP;
        float open = clamp01((h - lh) / LEAF_UNFURL);
        if (open <= 0)
        {
            break; // the rest are higher up
        }
        float x = stemX(lh) + shiftX, y = stemY(lh);
        bool right = i % 2 == 0;
        // pointing up and out: 25 degrees above horizontal on either side
        drawLeaf(x, y, LEAF_LEN * open, right ? -25 : 205, right ? LEAF : LEAF_DIM);
        if (!right)
        {
            flowerX[flowers] = x - FLOWER_OUT_X;
            flowerY[flowers] = y + FLOWER_OUT_Y;
            flowerSize[flowers] = open;
            flowers++;
        }
    }
    // the pot over the bottom of the stem, so it grows out from behind the rim
    drawPot(shiftX);
    if (bloom <= 0)
    {
        // still growing: a little curl at the tip, which the top flower covers later
        if (h < FULL_HEIGHT)
        {
            float cx = stemX(h) + shiftX, cy = stemY(h) - 3;
            float px = cx + 4 * cosf(150 * PI / 180), py = cy + 4 * sinf(150 * PI / 180);
            for (int deg = 180; deg <= 420; deg += 30)
            {
                float a = deg * PI / 180;
                float nx = cx + 4 * cosf(a), ny = cy + 4 * sinf(a);
                frame.drawWideLine(px, py, nx, ny, 2, STEM);
                px = nx;
                py = ny;
            }
        }
        return;
    }

    // and the top one, on the tip
    flowerX[flowers] = stemX(h) + shiftX;
    flowerY[flowers] = stemY(h);
    flowerSize[flowers] = TOP_FLOWER;
    flowers++;

    // bottom to top, each one popping open a little after the one below it
    for (int n = 0; n < flowers; n++)
    {
        float t = clamp01((bloom - n * POP_STAGGER) / POP_LENGTH);
        if (t <= 0)
        {
            continue;
        }
        drawFlower(flowerX[n], flowerY[n], FLOWER_R * flowerSize[n] * easeOutBack(t), PETALS);
    }
}