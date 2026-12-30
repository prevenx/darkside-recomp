// Drawing for the launcher: Direct2D and DirectWrite. All measures are in units of a 1280 x 720 design; `u` pixels make one unit.
#pragma once
#include "launcher.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

struct Color { float r, g, b, a; };
inline Color rgb(u32 v, float a = 1) { return {(v >> 16 & 255) / 255.0f, (v >> 8 & 255) / 255.0f, (v & 255) / 255.0f, a}; }
inline Color fade(Color c, float a) { c.a *= a; return c; }
inline Color mix(Color a, Color b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }
static const Color INK = rgb(0xE8F0FA), DIM = rgb(0x9FB1CC), ICE = rgb(0xA9CDF5), FIELD = rgb(0x24324F), PANEL = rgb(0x070C1A, 0.86f), RED = rgb(0xC8382E), DARK = rgb(0x081022);
struct Box { float x, y, w, h; bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; } };

enum Align { LEFT, CENTER, RIGHT };
enum Face { SANS, BOLD, SERIF, MONO };
struct Image { UINT w = 0, h = 0; std::vector<u32> px; ID2D1Bitmap* bmp = 0; };  // premultiplied BGRA

extern float u;  // pixels per unit
extern int g_w, g_h;  // window in pixels
bool draw_init();  // false when Direct2D or DirectWrite is missing
bool draw_begin(HWND w);
bool draw_begin_offscreen(int w, int h);
bool draw_end();  // false when the device was lost and everything has to be drawn again
bool draw_save(const std::wstring& file);
void draw_drop();

void fill(Box b, Color c, float round = 0);
void frame(Box b, Color c, float width, float round = 0);
void line(float x0, float y0, float x1, float y1, Color c, float width);
void dot(float x, float y, float r, Color c);
void ring(float x, float y, float r, Color c, float width);
void gradient(Box b, Color from, Color to, bool down);
void glow(float x, float y, float rx, float ry, Color middle, Color rim, Box over);
void image(Image& i, Box to, float alpha = 1, const Box* from = 0);
void clip(Box b);
void unclip();
float text(const std::string& s, Box b, float size, Color c, Align a = LEFT, Face f = SANS, bool wrap = false);  // centred vertically unless wrapped; returns the height
float text_width(const std::string& s, float size, Face f = SANS);
float text_height(const std::string& s, float width, float size, Face f = SANS);

Image load_image(const void* data, size_t n);  // empty when it cannot be read
Image load_image(const std::wstring& file);
