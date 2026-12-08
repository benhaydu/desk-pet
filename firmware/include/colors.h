#pragma once
#include <stdint.h>

// (r, g, b) to the screen's 16-bit colour, worked out at compile time.
// 5 bits of red, 6 of green, 5 of blue: green gets the extra bit because eyes see it best
constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// the same from a web-style hex colour, so 0x93C08C can be copied straight from a design.
// Written as a 24-bit number it's three bytes, and this splits them back out
constexpr uint16_t hex565(uint32_t rgb)
{
    return rgb565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}