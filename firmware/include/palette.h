#pragma once
#include "colors.h"

// the night console's colours, by what they're for rather than what they look like. Every
// screen that's been redesigned uses these, so a colour is changed here once.
// In a namespace (pal::GROUND) because some screens still have their own TRACK or TEXT
namespace pal
{
// the screen itself: a dim slate rather than pure black, easier on the eyes at night
constexpr uint16_t GROUND = hex565(0x0B0F14);
constexpr uint16_t TRACK = hex565(0x18202A); // the empty part of a ring or a progress bar

constexpr uint16_t TEXT = hex565(0xE6EAF0);  // soft off-white, never TFT_WHITE
constexpr uint16_t QUIET = hex565(0x8A97A8); // labels and times, a step back from the text

constexpr uint16_t EYE = hex565(0x93C08C);   // Leaf, Steve's one eye colour
constexpr uint16_t AMBER = hex565(0xF0B46A); // means time: the countdown ring, "focus"

constexpr uint16_t PLANT = hex565(0x5E8F5A); // darker than his eyes, so it doesn't compete
constexpr uint16_t POT = hex565(0xD08A6C);
constexpr uint16_t POT_RIM = hex565(0xB87458);

constexpr uint16_t RAIN = hex565(0x6E9CC8);
constexpr uint16_t CLOUD = hex565(0x2E3846);

constexpr uint16_t HEADBAND = hex565(0x4A5564);
constexpr uint16_t CUPS = hex565(0x5A6573);

constexpr uint16_t GLOVES = hex565(0x8B5E3C); // hand colour gripping paper, look like gloves and light enough to stand out on both the paper and the background.
}