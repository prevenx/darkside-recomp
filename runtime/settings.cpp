// settings.ini next to the exe, written by the launcher. A missing file or key means the default.
#include "runtime.h"
#include "crosshair.h"
#include <windows.h>
#include <stdlib.h>

Settings g_set;
KeyBind g_keys[20] = {  // names and default keys as in KEYS, launcher/ui.cpp
    {"key_shoot", VK_LBUTTON, 0x400}, {"key_ok", VK_RBUTTON, 0x800}, {"key_ok2", VK_SPACE, 0x800}, {"key_reload", 'R', 0x10000},
    {"key_plus", VK_RETURN, 0x10}, {"key_plus2", VK_ESCAPE, 0x10}, {"key_minus", VK_TAB, 0x1000},
    {"key_z", VK_LSHIFT, 0x2000}, {"key_c", 'C', 0x4000}, {"key_home", 'H', 0x8000}, {"key_one", '1', 0x200}, {"key_two", '2', 0x100},
    {"key_up", VK_UP, 8}, {"key_down", VK_DOWN, 4}, {"key_left", VK_LEFT, 1}, {"key_right", VK_RIGHT, 2},
    {"key_stick_up", 'W', 0x80000}, {"key_stick_down", 'S', 0x100000}, {"key_stick_left", 'A', 0x20000}, {"key_stick_right", 'D', 0x40000},
};

std::string settings_path() { return getenv("DC_INI") ? getenv("DC_INI") : g_root + "\\settings.ini"; }
void settings_load() {
    std::string path = settings_path();
    auto num = [&](const char* key, int def, int lo, int hi) {
        int v = (int)GetPrivateProfileIntA("game", key, def, path.c_str());
        return v < lo ? lo : v > hi ? hi : v;
    };
    g_set.api = num("api", 0, 0, 2);
    g_set.upscale = num("upscale", 0, 0, 4);
    g_set.framegen = num("framegen", 0, 0, 3);
    g_set.scale = num("scale", 2, 1, 6);
    g_set.fullscreen = num("fullscreen", 0, 0, 1);
    g_set.width = num("width", 1280, 640, 7680);
    g_set.height = num("height", 720, 360, 4320);
    g_set.vsync = num("vsync", 0, 0, 1);
    g_set.aniso = num("aniso", 4, 1, 16);
    g_set.trilinear = num("trilinear", 1, 0, 1);
    g_set.fxaa = num("fxaa", 1, 0, 1);
    g_set.sharpen = num("sharpen", 0, 0, 100);
    g_set.brightness = num("brightness", 0, -50, 50);
    g_set.contrast = num("contrast", 100, 50, 150);
    g_set.gamma = num("gamma", 100, 50, 200);
    g_set.saturation = num("saturation", 100, 0, 200);
    g_set.aspect = num("aspect", 0, 0, 6);
    g_set.hud = num("hud", 100, 0, 100);
    g_set.fps = num("fps", 240, 0, 1000);
    g_set.tex_hd = num("tex_hd", 0, 0, 1);
    g_set.tex_dump = num("tex_dump", 0, 0, 1);
    g_set.hdr = num("hdr", 0, 0, 1);
    g_set.hdr_peak = num("hdr_peak", 800, 200, 4000);
    g_set.hdr_white = num("hdr_white", 200, 80, 500);
    g_set.ao = num("ao", 0, 0, 100);
    g_set.rt_shadows = num("rt_shadows", 0, 0, 100);
    g_set.rt_reflect = num("rt_reflect", 0, 0, 100);
    g_set.shafts = num("shafts", 0, 0, 100);
    g_set.fx_res = num("fx_res", 1, 0, 3);
    g_set.tex_bias = num("tex_bias", 0, -2, 2);
    g_set.film_fill = num("film_fill", 1, 0, 1);
    g_set.vignette = num("vignette", 0, 0, 100);
    g_set.grain = num("grain", 0, 0, 100);
    g_set.warmth = num("warmth", 0, -100, 100);
    g_set.relief = num("relief", 0, 0, 100);
    g_set.gloss = num("gloss", 0, 0, 100);
    g_set.pixelated = num("pixelated", 0, 0, 1);
    g_set.show_fps = num("show_fps", 0, 0, 1);
    g_set.cross_style = num("cross_style", 3, 0, CROSS_STYLES - 1);
    g_set.cross_color = num("cross_color", 0x00FF66, 0, 0xFFFFFF);
    g_set.cross_tint = num("cross_tint", 1, 0, 1);
    g_set.cross_size = num("cross_size", 100, 50, 200);
    g_set.volume = num("volume", 100, 0, 100);
    for (auto& k : g_keys) k.key = num(k.name, k.key, 0, 254);
}

void picture_rect(float cw, float ch, float& x, float& y, float& w, float& h, float& ex, float& ey) {
    static const float ratios[] = {16 / 9.0f, 4 / 3.0f, 0, 16 / 10.0f, 21 / 9.0f, 32 / 9.0f, 9 / 16.0f};
    float ratio = ratios[g_set.aspect];
    w = cw;
    h = ch;
    if (!ratio) ratio = fmaxf(0.4f, fminf(cw / ch, 5));
    if (w / h > ratio) w = h * ratio;
    else h = w / ratio;
    x = (cw - w) / 2;
    y = (ch - h) / 2;
    ex = fmaxf(1, ratio * 9 / 16);
    ey = fmaxf(1, 16 / (9 * ratio));
}

void crosshair_pixels(int part, u32 size, u32* out) { crosshair_draw(g_set.cross_style, part, size, g_set.cross_tint ? (u32)g_set.cross_color : 0xFFFFFF, out); }
