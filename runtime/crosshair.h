// The crosshairs to choose from, drawn for the game and for the launcher.
// The game has two textures: the ring and the four ticks around it. (x, y) runs from -1 to 1 over the texture; the result is the
// distance to the shape, negative inside.
#pragma once
#include <math.h>
#include <stdint.h>

static inline float cross_min(float a, float b) { return a < b ? a : b; }
static inline float cross_max(float a, float b) { return a > b ? a : b; }
static inline float cross_bar(float x, float y, float x0, float x1, float half) {  // horizontal bar from x0 to x1
    return cross_max(fabsf(x - (x0 + x1) / 2) - (x1 - x0) / 2, fabsf(y) - half);
}
static inline float cross_shape(int style, bool ring, float x, float y) {
    float r = sqrtf(x * x + y * y), ax = fabsf(x), ay = fabsf(y), big = cross_max(ax, ay), low = cross_min(ax, ay), none = 9;
    switch (style) {
    case 0: return ring ? cross_max(fabsf(r - 0.70f) - 0.035f, 0.18f - low) : cross_bar(big, low, 0.72f, 0.98f, 0.045f);  // roughly the game's own; only the launcher draws it
    case 1: return ring ? r - 0.16f : none;                                                                                 // dot
    case 2: return ring ? r - 0.05f : cross_bar(big, low, 0.28f, 0.92f, 0.045f);                                            // cross
    case 3: return ring ? cross_min(fabsf(r - 0.80f) - 0.045f, r - 0.09f) : none;                                           // circle and dot
    case 4: return ring ? cross_min(fabsf(r - 0.62f) - 0.035f, r - 0.06f) : cross_bar(big, low, 0.62f, 0.98f, 0.045f);      // tactical
    case 5: return ring ? cross_min(r - 0.08f, cross_max(fabsf(big - 0.78f) - 0.05f, 0.42f - low)) : none;                  // corner brackets
    case 6: return ring ? cross_min(r - 0.07f, cross_max(fabsf(y - ax * 1.1f - 0.12f) - 0.09f, ax - 0.55f)) : none;         // chevron
    }
    return none;
}
// part: 1 the ring, 2 the ticks, 3 both. Pixels are R, G, B, A in memory; colour is 0xRRGGBB.
static inline void crosshair_draw(int style, int part, uint32_t size, uint32_t color, uint32_t* out) {
    for (uint32_t py = 0; py < size; py++)
        for (uint32_t px = 0; px < size; px++) {
            float x = (px + 0.5f) * 2 / size - 1, y = (py + 0.5f) * 2 / size - 1, d = 9;
            if (part & 1) d = cross_shape(style, true, x, y);
            if (part & 2) d = cross_min(d, cross_shape(style, false, x, y));
            d *= size / 2;
            auto cover = [](float v) { return v < 0 ? 0.0f : v > 1 ? 1.0f : v; };
            float fill = cover(0.5f - d), edge = cover(size * 0.022f + 0.5f - d);  // dark outline, so that it shows on bright ground
            uint32_t v = (uint32_t)(edge * (0.75f + 0.25f * fill) * 255) << 24;
            for (int k = 0; k < 3; k++) v |= (uint32_t)((color >> (16 - k * 8) & 255) * fill) << (k * 8);
            *out++ = v;
        }
}
