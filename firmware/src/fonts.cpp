#include "fonts.h"
#include "fontdata.h"

// one font, already loaded: what the library worked out about the whole font, and where it
// put each letter's sizes. These are exactly the fields loadFont fills in on a sprite
struct Loaded
{
    TFT_eSPI::fontMetrics metrics;
    uint16_t *unicode;
    uint8_t *height;
    uint8_t *width;
    uint8_t *xAdvance;
    int16_t *dY;
    int8_t *dX;
    uint32_t *bitmap;
    bool ready;
};

// in Font's order
static const uint8_t *const SOURCES[] = {FONT_NUMBERS, FONT_TITLE, FONT_LABEL, FONT_HEADLINE, FONT_HEADLINE_MID, FONT_HEADLINE_SMALL};
static const int COUNT = sizeof(SOURCES) / sizeof(SOURCES[0]);

static Loaded cache[COUNT];
static unsigned long loadUs = 0;

// leaves the sprite with no smooth font, without freeing anything: the sizes it pointed at
// belong to the cache. Setting the pointers back to NULL also means a stray unloadFont later
// has nothing to free
static void detach(TFT_eSPI &t)
{
    t.fontLoaded = false;
    t.gFont.gArray = nullptr;
    t.gUnicode = NULL;
    t.gHeight = NULL;
    t.gWidth = NULL;
    t.gxAdvance = NULL;
    t.gdY = NULL;
    t.gdX = NULL;
    t.gBitmap = NULL;
}

void fontsInit(TFT_eSPI &loader)
{
    unsigned long start = micros();
    for (int i = 0; i < COUNT; i++)
    {
        if (cache[i].ready)
        {
            continue; // already loaded, a second call mustn't load them twice
        }

        // let the library read the font the normal way, then take what it made and keep it
        loader.loadFont(SOURCES[i]);
        Loaded &c = cache[i];
        c.metrics = loader.gFont;
        c.unicode = loader.gUnicode;
        c.height = loader.gHeight;
        c.width = loader.gWidth;
        c.xAdvance = loader.gxAdvance;
        c.dY = loader.gdY;
        c.dX = loader.gdX;
        c.bitmap = loader.gBitmap;
        // if PSRAM ran out a list is missing, and drawing with it would crash. Such a font
        // stays unusable and its text falls back to the old fonts
        c.ready = loader.fontLoaded && c.unicode && c.height && c.width && c.xAdvance && c.dY && c.dX && c.bitmap;
        if (c.ready)
        {
            detach(loader); // the sprite lets go, the cache keeps them
        }
        else
        {
            loader.unloadFont(); // frees whatever half of it did load
            Serial.printf("font %d didn't load, its text will use the old fonts\n", i);
        }
    }
    loadUs = micros() - start;
}

void useFont(TFT_eSPI &target, Font font)
{
    const Loaded &c = cache[(int)font];
    if (!c.ready)
    {
        return;
    }
    // the library wraps smooth text that runs off the right edge onto the next line at x 0,
    // where the old fonts were just cut off. Text half off the screen, like the ticker sliding
    // in, would show up again at the bottom left
    target.setTextWrap(false, false);
    if (target.fontLoaded && target.gFont.gArray == c.metrics.gArray)
    {
        return; // already the one in use
    }
    target.gFont = c.metrics;
    target.gUnicode = c.unicode;
    target.gHeight = c.height;
    target.gWidth = c.width;
    target.gxAdvance = c.xAdvance;
    target.gdY = c.dY;
    target.gdX = c.dX;
    target.gBitmap = c.bitmap;
#ifdef FONT_FS_AVAILABLE
    target.fs_font = false; // the letters are in the array, not in a file
#endif
    target.fontLoaded = true;
}

void releaseFont(TFT_eSPI &target)
{
    detach(target);
}

unsigned long fontsLoadUs()
{
    return loadUs;
}