// Native replacements for a few guest functions (see tools/hooks.txt).
#include "runtime.h"

// printf-style log output of the game. Variadic arguments: r4-r10, then the stack; doubles in f1-f8.
void hook_report(Ctx* c) {
    std::string out;
    int gi = 4, fi = 1;
    u32 stack = c->r[1] + 8;
    auto word = [&]() { if (gi <= 10) return c->r[gi++]; u32 v = lwn(stack); stack += 4; return v; };
    for (const char* p = (const char*)gptr(c->r[3]); *p && out.size() < 4000;) {
        if (*p != '%') { out += *p++; continue; }
        std::string spec = "%";
        for (p++; *p && strchr("-+ #0123456789.*", *p); p++) spec += *p == '*' ? std::to_string((s32)word()) : std::string(1, *p);
        bool wide = false;
        for (; *p && strchr("hlLzt", *p); p++) wide |= *p == 'l' && p[1] == 'l';
        char k = *p ? *p++ : '%', b[1100];
        if (k == '%') { out += '%'; continue; }
        if (strchr("eEfFgG", k)) snprintf(b, sizeof b, (spec + k).c_str(), fi <= 8 ? c->f[fi++].a : 0.0);
        else if (k == 's') {
            u32 a = word();
            snprintf(b, sizeof b, (spec + "s").c_str(), a && guest_range_ok(a, 1) ? (const char*)gptr(a) : "(null)");
        } else if (wide) {
            if (gi <= 10 && !(gi & 1)) gi++;  // 64-bit values start at an odd register
            u64 hi = word();
            snprintf(b, sizeof b, (spec + "ll" + k).c_str(), hi << 32 | word());
        } else snprintf(b, sizeof b, (spec + (k == 'p' ? 'x' : k)).c_str(), word());
        out += b;
    }
    logf("%s", out.c_str());
}

float g_aim[4];

// Keeps the aim on the screen: clamps x and y, in pixels of 640x480, to the picture. The game's own version knows only 16:9.
void hook_aim_clamp(Ctx* c) {
    u32 p = c->r[4];
    c->r[3] = 0;
    for (int a = 0; a < 2; a++) {
        float v, half = a ? 240 : 320, lo = half - half * g_shape[a] + 1, hi = half + half * g_shape[a] - 1;
        u32 b = lw(p + a * 4);
        memcpy(&v, &b, 4);
        if (v >= lo && v <= hi) continue;
        v = v < lo ? lo : hi;
        memcpy(&b, &v, 4);
        sw(p + a * 4, b);
        c->r[3] = 1;
    }
}

// WPADProbe(chan, type*): one Wii Remote with a Nunchuk on channel 0.
void hook_wpad_probe(Ctx* c) {
    bool on = c->r[3] == 0;
    if (c->r[4]) sw(c->r[4], on ? 1 : 253);
    c->r[3] = on ? 0 : 0xFFFFFFFF;
}

// KPADReadEx(chan, KPADStatus* samples, count, err*): one fresh sample per call.
void hook_kpad_read(Ctx* c) {
    static u32 held;
    static float px, py;
    u32 chan = c->r[3], p = c->r[4], count = c->r[5], err = c->r[6];
    bool ok = chan == 0 && count && p;
    if (err) sw(err, ok ? 0 : 0xFFFFFFFF);
    c->r[3] = ok;
    if (!ok) return;
    Input in = input_state();
    patches_frame();
    g_aim[2] = in.x;
    g_aim[3] = in.y;
    pointer_to_game(in.x, in.y);
    g_aim[0] = in.x;
    g_aim[1] = in.y;
    in.x *= 0.8f;  // the game stretches the pointer by 1/0.8 and 1/0.6 to keep the hand off the screen edges
    in.y *= 0.6f;
    auto f = [&](u32 off, float v) { u32 b; memcpy(&b, &v, 4); sw(p + off, b); };
    for (u32 i = 0; i < 0xB0; i += 4) sw(p + i, 0);
    sw(p, in.buttons);
    sw(p + 4, in.buttons & ~held);
    sw(p + 8, held & ~in.buttons);
    held = in.buttons;
    float wave = in.shake ? (float)sin(now_seconds() * 60) * 3 : 0;  // reload gesture
    f(0x0C, wave * 0.5f); f(0x10, -1 + wave); f(0x14, wave * 0.5f);
    f(0x18, 1 + fabsf(wave)); f(0x1C, fabsf(wave));
    f(0x20, in.x); f(0x24, in.y); f(0x28, in.x - px); f(0x2C, in.y - py);
    f(0x30, hypotf(in.x - px, in.y - py));
    px = in.x; py = in.y;
    f(0x34, 1); f(0x48, 1); f(0x54, 1);
    sb(p + 0x5C, 1);   // Nunchuk attached
    sb(p + 0x5E, 2);   // pointer sees both sensor bar ends
    sb(p + 0x5F, 5);   // accelerometer + pointer + Nunchuk
    f(0x60, in.stick_x); f(0x64, in.stick_y); f(0x68, wave * 0.5f); f(0x6C, -1 + wave); f(0x70, wave * 0.5f); f(0x74, 1 + fabsf(wave)); f(0x78, fabsf(wave));  // some moments ask to wave the Nunchuk
}
