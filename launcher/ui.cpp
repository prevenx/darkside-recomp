// DARKSIDE RECOMP, the launcher: installs, sets up and starts the game. The whole window is drawn again for every picture; a widget is
// a function call that draws itself, reacts, and changes the setting it belongs to. Keys and ranges match runtime/settings.cpp.
#include "build.h"
#include "draw.h"
#include "../runtime/crosshair.h"
#include <algorithm>
#include <commdlg.h>
#include <filesystem>
#include <map>
#include <math.h>
#include <shellapi.h>
#include <thread>
#include <windowsx.h>

namespace fs = std::filesystem;
typedef std::string S;
static HWND g_wnd;
static std::wstring g_dir, g_ini;
static bool g_still;   // the system is set to show no animations
static double g_time;  // seconds since the start, and since the last picture
static float g_dt;

// ---------------------------------------------------------------- settings
struct Opt { const char* key; int def, v; };
static Opt g_opt[] = {
    {"api", 0}, {"upscale", 0}, {"framegen", 0}, {"scale", 2}, {"aniso", 4}, {"trilinear", 1}, {"fxaa", 1}, {"sharpen", 0}, {"pixelated", 0}, {"tex_hd", 0}, {"tex_dump", 0}, {"relief", 0}, {"gloss", 0},
    {"ao", 0}, {"rt_shadows", 0}, {"rt_reflect", 0}, {"shafts", 0}, {"fx_res", 1}, {"tex_bias", 0}, {"vignette", 0}, {"grain", 0}, {"warmth", 0}, {"hdr", 0}, {"hdr_white", 200}, {"hdr_peak", 800},
    {"fullscreen", 0}, {"width", 1280}, {"height", 720}, {"aspect", 0}, {"hud", 100}, {"film_fill", 1}, {"fps", 240}, {"vsync", 0}, {"show_fps", 0},
    {"brightness", 0}, {"contrast", 100}, {"gamma", 100}, {"saturation", 100}, {"volume", 100},
    {"cross_style", 3}, {"cross_size", 100}, {"cross_tint", 1}, {"cross_color", 0x00FF66},
    {"key_shoot", 1}, {"key_ok", 2}, {"key_ok2", 32}, {"key_reload", 82}, {"key_plus", 13}, {"key_plus2", 27}, {"key_minus", 9}, {"key_z", 160}, {"key_c", 67}, {"key_home", 72},
    {"key_one", 49}, {"key_two", 50}, {"key_up", 38}, {"key_down", 40}, {"key_left", 37}, {"key_right", 39}, {"key_stick_up", 87}, {"key_stick_down", 83}, {"key_stick_left", 65}, {"key_stick_right", 68},
};
struct KeyName { const char *key, *label; };
static const KeyName KEYS[20] = {
    {"key_shoot", "Shoot (B)"}, {"key_ok", "OK / action (A)"}, {"key_ok2", "OK, second key"}, {"key_reload", "Reload"}, {"key_plus", "Plus / pause"}, {"key_plus2", "Plus, second key"}, {"key_minus", "Minus / back"},
    {"key_z", "Z"}, {"key_c", "C"}, {"key_home", "Home"}, {"key_one", "Button 1"}, {"key_two", "Button 2"}, {"key_up", "D-pad up"}, {"key_down", "D-pad down"}, {"key_left", "D-pad left"}, {"key_right", "D-pad right"},
    {"key_stick_up", "Nunchuk up"}, {"key_stick_down", "Nunchuk down"}, {"key_stick_left", "Nunchuk left"}, {"key_stick_right", "Nunchuk right"}};
struct Preset { const char* name; std::vector<std::pair<const char*, int>> v; };
static const std::vector<Preset> PRESETS = {
    {"Low", {{"scale", 1}, {"aniso", 1}, {"trilinear", 0}, {"fxaa", 0}, {"sharpen", 0}, {"tex_hd", 0}, {"relief", 0}, {"gloss", 0}, {"ao", 0}, {"rt_shadows", 0}, {"rt_reflect", 0}, {"shafts", 0}, {"fx_res", 0}, {"tex_bias", 0}}},
    {"Medium", {{"scale", 2}, {"aniso", 4}, {"trilinear", 1}, {"fxaa", 1}, {"sharpen", 0}, {"tex_hd", 1}, {"relief", 0}, {"gloss", 0}, {"ao", 60}, {"rt_shadows", 0}, {"rt_reflect", 0}, {"shafts", 0}, {"fx_res", 1}, {"tex_bias", 0}}},
    {"High", {{"scale", 3}, {"aniso", 8}, {"trilinear", 1}, {"fxaa", 1}, {"sharpen", 15}, {"tex_hd", 1}, {"relief", 40}, {"gloss", 40}, {"ao", 80}, {"rt_shadows", 80}, {"rt_reflect", 0}, {"shafts", 60}, {"fx_res", 1}, {"tex_bias", 0}}},
    {"Ultra", {{"scale", 4}, {"aniso", 16}, {"trilinear", 1}, {"fxaa", 1}, {"sharpen", 15}, {"tex_hd", 1}, {"relief", 60}, {"gloss", 60}, {"ao", 100}, {"rt_shadows", 100}, {"rt_reflect", 80}, {"shafts", 80}, {"fx_res", 1}, {"tex_bias", 0}}}};

static Opt& opt(const S& key) {
    static std::map<S, Opt*> at;
    if (at.empty()) for (Opt& o : g_opt) at[o.key] = &o;
    return *at.at(key);
}
static int& val(const S& key) { return opt(key).v; }
static int ini_int(const wchar_t* section, const S& key, int def) { return (int)GetPrivateProfileIntW(section, wide(key).c_str(), def, g_ini.c_str()); }
static std::wstring ini_str(const std::wstring& file, const wchar_t* section, const wchar_t* key) {
    wchar_t b[2048];
    GetPrivateProfileStringW(section, key, L"", b, 2048, file.c_str());
    return b;
}
static bool ini_put(const std::wstring& file, const wchar_t* section, const S& key, const std::wstring& v) { return WritePrivateProfileStringW(section, wide(key).c_str(), v.c_str(), file.c_str()) != 0; }
static void defaults(const std::function<bool(const S&)>& which) { for (Opt& o : g_opt) if (which(o.key)) o.v = o.def; }
static bool starts(const S& s, const char* with) { return !s.compare(0, strlen(with), with); }

// ---------------------------------------------------------------- input and widgets
struct Input { float x = -1, y = -1, wheel = 0; bool down = false, hit = false, up = false; int key = 0; bool shift = false; } in;
struct Spot { S id; Box b; bool page; };
static std::vector<Spot> g_spots, g_last_spots;  // what the keyboard can reach, in order
static std::map<S, bool> g_adjust;               // widgets that use the left and right keys themselves
static std::map<S, float> g_ease;
static S g_active, g_focus, g_hint, g_waiting;   // pressed widget, keyboard focus, explanation shown below, key being chosen
static bool g_show_focus, g_off, g_hand, g_over, g_reveal, g_in_page;
static Box g_clip = {0, 0, 1e6f, 1e6f};
static int g_page = -1;
struct Question { S text, yes; std::function<void()> act; };
static std::vector<Question> g_asked;
static void say(const S& t) { g_asked.push_back({t, "", 0}); }

static float ease(const S& id, float goal, float speed = 15) {
    float& v = g_ease.emplace(id, goal).first->second;
    if (g_still || fabsf(goal - v) < 0.004f) v = goal;
    else { v += (goal - v) * (1 - expf(-g_dt * speed)); }
    return v;
}
struct Feel { bool press, held, focus; float glow; };
static Feel widget(const S& id, Box b, bool on = true, const char* hint = 0) {
    Feel f = {};
    if (g_off) return {false, false, false, g_ease.count(id) ? g_ease[id] : 0};
    if (on) g_spots.push_back({id, b, g_in_page});
    bool inside = b.has(in.x, in.y) && g_clip.has(in.x, in.y);
    g_over |= inside;
    if (inside && on && (g_active.empty() || g_active == id)) g_hand = true;
    if (inside && on && in.hit) { g_active = g_focus = id; g_show_focus = false; }
    f.held = g_active == id && in.down;
    f.press = on && ((g_active == id && in.up && inside) || (g_focus == id && (in.key == VK_RETURN || in.key == VK_SPACE)));
    f.focus = on && g_focus == id && g_show_focus;
    bool lit = on && ((inside && (g_active.empty() || g_active == id)) || f.held || f.focus);
    if (hint && (lit || (inside && !on))) g_hint = hint;
    f.glow = ease(id, lit ? 1.0f : 0.0f);
    return f;
}
static void focus_box(Box b, const Feel& f, float r = 6) { if (f.focus) frame({b.x - 3, b.y - 3, b.w + 6, b.h + 6}, ICE, 2, r); }

static struct { float x, y, w, x0, w0, y0, low; bool two; } cur;  // where the next row goes
static void columns() { cur.x0 = cur.x; cur.w0 = cur.w; cur.y0 = cur.low = cur.y; cur.two = cur.w >= 620; if (cur.two) cur.w = (cur.w - 40) / 2; }
static void next_column() { if (!cur.two) return; cur.low = std::max(cur.low, cur.y); cur.y = cur.y0; cur.x = cur.x0 + cur.w + 40; }
static void end_columns() { cur.y = std::max(cur.low, cur.y); cur.x = cur.x0; cur.w = cur.w0; }

static void heading(const S& t) {
    cur.y += 10;
    text(t, {cur.x, cur.y, cur.w, 26}, 19, ICE, LEFT, SERIF);
    gradient({cur.x, cur.y + 29, cur.w, 1}, fade(ICE, 0.45f), fade(ICE, 0), false);
    cur.y += 38;
}
static void note(const S& t, Color c = DIM, float size = 14.5f) { cur.y += text(t, {cur.x, cur.y, cur.w, 4000}, size, c, LEFT, SANS, true) + 10; }
enum { PLAIN, CHOSEN, STRONG };
static bool button(const S& id, Box b, const S& label, int style = PLAIN, bool on = true, const char* hint = 0) {
    Feel f = widget(id, b, on, hint);
    float push = ease(id + "|", f.held ? 1.0f : 0.0f, 30), strong = ease(id + "/", style ? 1.0f : 0.0f);
    Box d = {b.x + push * 2, b.y + push * 1.5f, b.w - push * 4, b.h - push * 3};
    Color back = mix(mix(FIELD, rgb(0x3A5080), f.glow), mix(rgb(0xA9CDF5), rgb(0xE4F1FF), f.glow), strong);
    fill(d, fade(back, on ? 1 : 0.35f), 5);
    text(label, {d.x + 10, d.y, d.w - 20, d.h}, 15.5f, fade(mix(INK, DARK, strong), on ? 1 : 0.4f), CENTER, style ? BOLD : SANS);
    focus_box(b, f);
    return f.press;
}
static float wide_enough(const S& label) { return text_width(label, 15.5f, BOLD) + 40; }
static bool row_button(const S& label, float& x, int style = PLAIN, bool on = true, const char* hint = 0) {  // side by side, onto the next line when there is no room
    float w = std::min(wide_enough(label), cur.w);
    if (x + w > cur.x + cur.w + 0.5f && x > cur.x) { x = cur.x; cur.y += 44; }
    Box b = {x, cur.y, w, 36};
    x += w + 8;
    return button(label + "#" + std::to_string(g_page), b, label, style, on, hint);
}
static bool toggle(const S& id, const S& label, bool v, const char* hint) {
    Box b = {cur.x - 8, cur.y, cur.w + 16, 38};
    Feel f = widget(id, b, true, hint);
    float t = ease(id + "/", v ? 1.0f : 0.0f, 18);
    fill(b, fade(ICE, 0.09f * f.glow), 6);
    text(label, {cur.x, b.y, cur.w - 60, b.h}, 16, INK);
    Box s = {cur.x + cur.w - 46, b.y + 8, 46, 22};
    fill(s, mix(FIELD, rgb(0x5C93D6), t), 11);
    dot(s.x + 11 + 24 * t, s.y + 11, 7.5f + f.glow, mix(DIM, rgb(0xFFFFFF), t));
    focus_box(b, f);
    cur.y += 42;
    return f.press;
}
static void check(const char* key, const char* label, const char* hint) { if (toggle(key, label, val(key) != 0, hint)) val(key) = !val(key); }
// The open list of a choice. It lies on top of the page, which does not react until the list is closed again.
static struct { S id; std::vector<S> names; int now = 0, picked = -1; Box at; } g_list;
static void close_list() { g_focus = g_list.id; g_list.id.clear(); }
static void draw_list(float W, float H) {
    const float ROW = 32;
    int n = (int)g_list.names.size();
    float in_ = ease("list", 1, 20), w = g_list.at.w, h = n * ROW + 10, below = g_list.at.y + g_list.at.h + 4;
    for (const S& t : g_list.names) w = std::max(w, text_width(t, 15.5f) + 52);
    Box b = {std::max(8.0f, g_list.at.x + g_list.at.w - w), below + h <= H - 8 ? below : g_list.at.y - h - 4 >= 8 ? g_list.at.y - h - 4 : std::max(8.0f, H - h - 8), w, h};
    b.y -= (1 - in_) * 6;
    if (in.key == VK_ESCAPE || (in.hit && !b.has(in.x, in.y))) { in.key = 0; in.hit = false; close_list(); return; }
    fill({b.x - 3, b.y - 1, b.w + 6, b.h + 7}, rgb(0x02040A, 0.5f * in_), 9);
    fill(b, rgb(0x16223F, in_), 7);
    frame(b, fade(ICE, 0.45f * in_), 1, 7);
    for (int i = 0; i < n; i++) {
        Box q = {b.x + 5, b.y + 5 + i * ROW, b.w - 10, ROW};
        Feel f = widget("list " + std::to_string(i), q);
        fill(q, fade(ICE, 0.18f * f.glow), 5);
        text(g_list.names[i], {q.x + 26, q.y, q.w - 32, q.h}, 15.5f, fade(i == g_list.now ? rgb(0xFFFFFF) : mix(rgb(0xBDCBE2), INK, f.glow), in_), LEFT, i == g_list.now ? BOLD : SANS);
        if (i == g_list.now) dot(q.x + 13, q.y + q.h / 2, 3.5f, fade(ICE, in_));
        if (f.press) { g_list.picked = i; g_list.id.clear(); g_focus.clear(); return; }
    }
}
// A field that opens a list. Returns the new index. The left and right keys change it without opening the list.
static int choice(const S& id, const char* label, const std::vector<S>& names, int i, const char* hint) {
    static S last;  // whose list was open
    Box b = {cur.x - 8, cur.y, cur.w + 16, 42};
    g_adjust[id] = true;
    Feel f = widget(id, b, true, hint);
    float w = std::min(cur.w * 0.56f, 230.0f);
    Box s = {cur.x + cur.w - w, b.y + 4, w, 34};
    int n = (int)names.size();
    i = std::max(0, std::min(n - 1, i));
    if (last == id && g_list.picked >= 0) { i = std::min(n - 1, g_list.picked); g_list.picked = -1; g_focus = id; }
    if (g_focus == id && !g_off && (in.key == VK_LEFT || in.key == VK_RIGHT)) i = std::max(0, std::min(n - 1, i + (in.key == VK_LEFT ? -1 : 1)));
    if (f.press) {
        g_list.id = last = id;
        g_focus = "list " + std::to_string(i);
        g_ease["list"] = 0;
        g_active.clear();
        in.hit = in.up = false;  // this click is used up
        in.key = 0;
    }
    bool open = g_list.id == id;
    if (open) { g_list.names = names; g_list.now = i; g_list.at = s; }
    float lit = open ? 1 : f.glow;
    fill(b, fade(ICE, 0.09f * lit), 6);
    text(label, {cur.x, b.y, cur.w - w - 10, b.h}, 16, INK);
    fill(s, mix(FIELD, rgb(0x31446B), lit), 5);
    if (open) frame(s, fade(ICE, 0.6f), 1, 5);
    text(names[i], {s.x + 13, s.y, s.w - 42, s.h}, 15.5f, INK);
    float x = s.x + s.w - 17, y = s.y + 17, way = open ? -1.0f : 1.0f;
    line(x - 5, y - 2.5f * way, x, y + 2.5f * way, mix(DIM, INK, lit), 1.8f);
    line(x, y + 2.5f * way, x + 5, y - 2.5f * way, mix(DIM, INK, lit), 1.8f);
    focus_box(b, f);
    cur.y += 46;
    return i;
}
static void choose(const char* key, const char* label, const std::vector<S>& names, const std::vector<int>& values, const char* hint) {
    int at = (int)(std::find(values.begin(), values.end(), val(key)) - values.begin());
    bool own = at == (int)values.size();  // set by hand in settings.ini: shown, and kept until the player picks something else
    std::vector<S> n = names;
    if (own) n.push_back("Custom: " + std::to_string(val(key)));
    int i = choice(key, label, n, at, hint);
    if (i < (int)values.size()) val(key) = values[i];
}
static void strength(const char* key, const char* label, const char* hint) { choose(key, label, {"Off", "Very low", "Low", "Medium", "High", "Full"}, {0, 20, 40, 60, 80, 100}, hint); }
static void amount(const char* key, const char* label, const char* hint) { choose(key, label, {"Off", "Light", "Medium", "Strong", "Very strong"}, {0, 25, 50, 75, 100}, hint); }

// ---------------------------------------------------------------- pictures
static Image g_logo, g_strip, g_fog, g_back;
static Image resource(const wchar_t* name) {
    HRSRC r = FindResourceW(0, name, L"PICTURE");
    return r ? load_image(LockResource(LoadResource(0, r)), SizeofResource(0, r)) : Image();
}
static void renew(Image& i) { if (i.bmp) i.bmp->Release(); i.bmp = 0; }
static void crosshair(float x, float y, float half, int slot, float alpha = 1, int style = -1) {
    static Image pic[9];
    static u64 made[9];
    int n = std::max(8, std::min(512, (int)(half * u * 2.2f))), color = val("cross_tint") ? val("cross_color") : 0xE03030;
    if (style < 0) style = val("cross_style");
    u64 want = (u64)n << 32 | style << 24 | color | 1ull << 60;
    if (made[slot] != want) {
        renew(pic[slot]);
        std::vector<u32> p((size_t)n * n);
        crosshair_draw(style, 3, n, color, p.data());
        for (u32& c : p) { u32 a = c >> 24; c = a << 24 | (c & 255) * a / 255 << 16 | (c >> 8 & 255) * a / 255 << 8 | (c >> 16 & 255) * a / 255; }
        pic[slot].w = pic[slot].h = n;
        pic[slot].px = p;
        made[slot] = want;
    }
    float s = n / u;
    image(pic[slot], {x - s / 2, y - s / 2, s, s}, alpha);
}

// ---------------------------------------------------------------- the background
struct Shot { float x, y; double at; u32 seed; };
static std::vector<Shot> g_shots;
static float rnd(u32& s) { s = s * 1664525 + 1013904223; return (s >> 8) / 16777216.0f; }
static void backdrop(float W, float H, float slide) {
    static float mx = 0.5f, my = 0.4f;
    float k = g_still ? 1 : 1 - expf(-g_dt * 5), t = g_still ? 0 : (float)g_time;
    if (in.x >= 0) { mx += (in.x / W - mx) * k; my += (in.y / H - my) * k; }
    fill({0, 0, W, H}, rgb(0x050B1C));
    if (!g_back.px.empty()) {
        float s = std::max(W / g_back.w, H / (g_back.h * 0.87f)) * 1.05f, w = g_back.w * s, h = g_back.h * s;  // the lowest part, with writing in it, stays outside
        float x = (W - w) * (0.5f + (mx - 0.5f) * 0.5f), y = std::max(-0.13f * h * (0.2f + 0.3f * my), H - h);
        image(g_back, {x + slide * W * 0.02f, y, w, h});
    }
    for (int i = 0; i < 2 && !g_fog.px.empty(); i++) {  // two banks of fog passing each other
        float size = (i ? 900.0f : 1300.0f), x = -fmodf(t * (i ? 13 : 7) + mx * 30, size), y = H - size * (i ? 0.62f : 0.55f);
        for (; x < W; x += size) image(g_fog, {x, y, size, size}, i ? 0.16f : 0.20f);
    }
    float compact = W < 1080 || H < 640 ? 1.0f : 0.0f;
    gradient({0, 0, W * 0.62f, H}, rgb(0x030816, 0.88f), rgb(0x030816, 0), false);
    fill({0, 0, W, H}, rgb(0x030816, 0.35f * std::max(slide, compact * 1.5f)));
    glow(mx * W, my * H, W * 0.55f, H * 0.75f, rgb(0x02050E, 0), rgb(0x02050E, 0.55f), {0, 0, W, H});
    for (u32 i = 0; i < 34; i++) {  // ash in the air
        u32 s = i * 7919 + 17;
        float a = rnd(s), b = rnd(s), c = rnd(s), life = fmodf(t * (0.02f + 0.03f * c) + b, 1);
        dot((a + 0.05f * sinf(t * 0.4f + b * 20)) * W, H * (1.05f - 1.1f * life), 0.8f + 1.4f * c, fade(rgb(0xBFD6F5), 0.5f * sinf(life * 3.14f) * (0.4f + 0.6f * c)));
    }
    for (size_t i = 0; i < g_shots.size();) {
        Shot& q = g_shots[i];
        float age = (float)(g_time - q.at), a = 1 - std::max(0.0f, age - 5) / 1.5f, x = q.x * W, y = q.y * H;
        if (a <= 0) { g_shots.erase(g_shots.begin() + i); continue; }
        u32 s = q.seed;
        for (int n = 0; n < 9; n++) {
            float d = n * 0.7f + rnd(s) * 0.5f, l = 10 + rnd(s) * 26, bend = d + (rnd(s) - 0.5f) * 0.5f, m = l * 0.5f;
            line(x + cosf(d) * 5, y + sinf(d) * 5, x + cosf(d) * m, y + sinf(d) * m, rgb(0xD6E6FA, 0.55f * a), 1);
            line(x + cosf(d) * m, y + sinf(d) * m, x + cosf(bend) * l, y + sinf(bend) * l, rgb(0xD6E6FA, 0.35f * a), 0.8f);
        }
        dot(x, y, 7.5f, rgb(0xC3D8F2, 0.5f * a));
        dot(x, y, 5.5f, rgb(0x02040A, 0.95f * a));
        if (age < 0.09f && !g_still) glow(x, y, 260, 260, rgb(0xFFF1CF, 0.75f * (1 - age / 0.09f)), rgb(0xFFF1CF, 0), {0, 0, W, H});
        i++;
    }
}

// ---------------------------------------------------------------- saves
static std::wstring nand() { return g_dir + L"\\game\\nand"; }
static std::wstring backups() { return g_dir + L"\\backups"; }
static std::vector<S> g_saves;
static int g_save = -1;
static bool has_saves() {
    std::error_code e;
    for (auto& f : fs::recursive_directory_iterator(nand(), e)) if (f.is_regular_file(e)) return true;
    return false;
}
static void backup(const wchar_t* why) {
    if (!has_saves()) throw Fail("there are no saves yet");
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t n[64];
    swprintf(n, 64, L"\\%04d-%02d-%02d %02d.%02d.%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    make_dirs(backups());
    fs::copy(nand(), backups() + n + why, fs::copy_options::recursive);
}
static void list_saves() {
    std::error_code e;
    g_saves.clear();
    g_save = -1;
    for (auto& f : fs::directory_iterator(backups(), e)) if (f.is_directory(e)) g_saves.push_back(narrow(f.path().filename().wstring()));
    std::sort(g_saves.rbegin(), g_saves.rend());
}
static void restore(const S& name) {
    if (has_saves()) backup(L" before restoring");
    std::wstring fresh = nand() + L".new", old = nand() + L".old";
    fs::remove_all(fresh);
    fs::copy(backups() + L"\\" + wide(name), fresh, fs::copy_options::recursive);  // complete copy first, so a full disk cannot cost the current save
    fs::remove_all(old);
    if (exists(nand())) fs::rename(nand(), old);
    fs::rename(fresh, nand());
    fs::remove_all(old);
}
static void guard(const S& what, const std::function<void()>& act) {
    try { act(); } catch (Fail& f) { say(what + ": " + f.what); } catch (std::exception& e) { say(what + ": " + e.what()); }
}

// ---------------------------------------------------------------- patches
struct Patch { S file, name, info, author; bool on; };
static std::vector<Patch> g_patches;
static void list_patches() {
    std::error_code e;
    g_patches.clear();
    for (auto& f : fs::directory_iterator(g_dir + L"\\patches", e)) {
        std::wstring p = f.path().wstring(), stem = f.path().stem().wstring(), ext = f.path().extension().wstring();
        if (_wcsicmp(ext.c_str(), L".ini")) continue;
        Patch q = {narrow(stem), narrow(ini_str(p, L"patch", L"name")), narrow(ini_str(p, L"patch", L"info")), narrow(ini_str(p, L"patch", L"author")), GetPrivateProfileIntW(L"patches", stem.c_str(), 0, g_ini.c_str()) == 1};
        if (q.name.empty()) q.name = q.file;
        g_patches.push_back(q);
    }
    std::sort(g_patches.begin(), g_patches.end(), [](const Patch& a, const Patch& b) { return a.name < b.name; });
}

// ---------------------------------------------------------------- installing
static std::unique_ptr<Work> g_work;  // while something runs, and afterwards for its log
static std::atomic<int> g_state{0};   // 0 idle, 1 running, 2 done, 3 failed, 4 cancelled
static const S VERSION = "v.1.a experimental";
static S g_stop;  // why the game cannot be installed or run here
static void look_at_computer() {
    wchar_t tmp[MAX_PATH], full[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, tmp);
    GetLongPathNameW(tmp, full, MAX_PATH);
    size_t n = wcslen(full);
    HANDLE h = CreateFileW((g_dir + L"\\write.tmp").c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, 0);
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma")) g_stop = "The processor of this computer has no AVX2 and FMA, which the game needs. It cannot run here.";
    else if (n && !_wcsnicmp(g_dir.c_str(), full, n) && (g_dir.find(L".zip", n) != S::npos || g_dir.find(L"\\7z", n - 1) != S::npos || g_dir.find(L"\\Rar$", n - 1) != S::npos))
        g_stop = "The launcher was opened from inside the ZIP file. Extract the ZIP into a folder of its own first, and open Launcher.exe there.";
    else if (h == INVALID_HANDLE_VALUE) g_stop = "The launcher may not write into its own folder. Move it to a folder of your own, such as C:\\Games\\Darkside or Documents, not Program Files.";
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}
static S g_error, g_done, g_dump_info, g_dump_error;
static S g_lib_error;  // which upscaler libraries failed; written by the job, read after it
static std::wstring g_dump, g_key, g_tools;
static int g_all_steps = STEPS_FULL;
static bool g_need_key, g_key_ok, g_dump_ok;

static bool installed() { return exists(g_dir + L"\\darkside.exe") && exists(g_dir + L"\\game\\DATA\\sys\\main.dol"); }
static void look_at_dump() {
    g_dump_info = g_dump_error = "";
    g_dump_ok = g_need_key = g_key_ok = false;
    if (g_dump.empty()) return;
    try {
        auto d = open_disc(g_dump);
        g_dump_info = d->format + "  ·  " + d->id + "  ·  " + d->title;
        g_need_key = d->needs_key;
        g_dump_ok = d->id == "SBDE08";
        if (!g_dump_ok) g_dump_error = "Only the American version, SBDE08, is supported so far.";
        if (g_need_key && !g_key.empty()) { g_key_ok = d->try_keys(read_file(g_key)); if (!g_key_ok) g_dump_error = "No fitting key in that key file."; }
    } catch (Fail& f) { g_dump_error = f.what; g_dump_ok = false; }
}
static void find_dump() {  // a dump lying next to the launcher or one folder up is offered by itself
    std::error_code e;
    for (std::wstring base : {g_dir, g_dir + L"\\.."})
        for (auto& f : fs::directory_iterator(base, e)) {
            std::wstring x = f.path().extension().wstring();
            if (_wcsicmp(x.c_str(), L".rvz") && _wcsicmp(x.c_str(), L".iso") && _wcsicmp(x.c_str(), L".wbfs")) continue;
            g_dump = fs::weakly_canonical(f.path(), e).wstring();
            look_at_dump();
            if (g_dump_ok) return;
            g_dump.clear();
            look_at_dump();
        }
}
static void start(int steps, const S& done, const std::function<void(Work&)>& job) {
    if (g_state == 1) return;
    g_done = done;
    g_lib_error.clear();
    g_work = std::make_unique<Work>();
    g_all_steps = steps;
    g_error.clear();
    g_state = 1;
    std::thread([job] {
        Work& w = *g_work;
        int end = 2;
        try { job(w); }
        catch (Cancelled&) { end = 4; w.say("cancelled"); }
        catch (Fail& f) { end = 3; g_error = f.what; w.say(f.what); }
        catch (std::exception& e) { end = 3; g_error = e.what(); w.say(g_error); }
        g_state = end;
        PostMessageW(g_wnd, WM_APP, 0, 0);
    }).detach();
}
// The upscaler libraries the player has asked for. Asking for one means accepting its maker's licence.
static bool g_want[3];
static int wanted() { int n = 0; for (bool b : g_want) n += b; return n; }
static void fetch_wanted(Work& w) {  // they are extras: one that fails does not stop the rest
    g_lib_error.clear();
    for (size_t i = 0; i < LIBRARIES.size(); i++) if (g_want[i]) {
        auto failed = [&](const S& why) { g_lib_error += (g_lib_error.empty() ? "" : "\n") + S(LIBRARIES[i].name) + ": " + why; w.say(why); };
        try { fetch_library(g_dir, LIBRARIES[i], w); g_want[i] = false; }
        catch (Fail& f) { failed(f.what); }
        catch (std::exception& e) { failed(e.what()); }
    }
}
static std::wstring pick_file(const wchar_t* title, const wchar_t* filter) {
    wchar_t b[4096] = {};
    OPENFILENAMEW o = {sizeof o};
    o.hwndOwner = g_wnd;
    o.lpstrFilter = filter;
    o.lpstrFile = b;
    o.nMaxFile = 4096;
    o.lpstrTitle = title;
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&o) ? b : L"";
}

// ---------------------------------------------------------------- starting the game
static HANDLE g_game;
static bool g_safe_run;
static std::wstring log_file() { return g_dir + L"\\darkside.log"; }
static bool save_settings() {
    bool ok = true;
    for (Opt& o : g_opt) ok &= ini_put(g_ini, L"game", o.key, std::to_wstring(o.v));
    for (Patch& p : g_patches) ok &= ini_put(g_ini, L"patches", p.file, p.on ? L"1" : L"0");
    if (!g_dump.empty()) ini_put(g_ini, L"launcher", "dump", g_dump);
    if (!ok) say("settings.ini cannot be written. Move the game folder to a place you may write to, such as Documents.");
    return ok;
}
// Wine's own Direct3D 11 is much slower for this game than DXVK. If a Proton or DXVK is installed on this computer, its two files are
// copied next to the game. Returns whether they are there. On Windows they make the game stall whenever something new comes into view,
// and Windows would load them without asking: there they are set aside as *.wine.dll, unless the player has chosen Vulkan.
static bool dxvk(bool want) {
    for (const wchar_t* a : {L"\\d3d11", L"\\dxgi"}) {
        std::wstring used = g_dir + a + L".dll", aside = g_dir + a + L".wine.dll";
        if (want && !exists(used)) MoveFileW(aside.c_str(), used.c_str());
        if (!want && exists(used)) {
            SetFileAttributesW(aside.c_str(), FILE_ATTRIBUTE_NORMAL);
            MoveFileExW(used.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    if (!want) return false;
    if (exists(g_dir + L"\\d3d11.dll") && exists(g_dir + L"\\dxgi.dll")) return true;
    if (!on_wine()) return false;
    std::error_code e;
    std::vector<fs::path> found;
    for (auto& home : fs::directory_iterator("Z:\\home", e)) {
        for (const char* a : {".local/share/Steam/compatibilitytools.d", ".steam/root/compatibilitytools.d", ".local/share/Steam/steamapps/common"})
            for (auto& p : fs::directory_iterator(home.path() / a, e)) for (const char* b : {"files/lib/wine/dxvk/x86_64-windows", "files/lib64/wine/dxvk", "dist/lib64/wine/dxvk"}) found.push_back(p.path() / b);
        for (auto& p : fs::directory_iterator(home.path() / ".local/share/lutris/runtime/dxvk", e)) found.push_back(p.path() / "x64");
    }
    for (const char* a : {"Z:\\usr\\share\\dxvk\\x64", "Z:\\usr\\lib\\dxvk\\x64"}) found.push_back(a);
    for (auto& p : found) {
        if (!fs::exists(p / "d3d11.dll", e) || !fs::exists(p / "dxgi.dll", e)) continue;
        std::error_code a, b;
        fs::copy_file(p / "d3d11.dll", g_dir + L"\\d3d11.dll", fs::copy_options::overwrite_existing, a);
        fs::copy_file(p / "dxgi.dll", g_dir + L"\\dxgi.dll", fs::copy_options::overwrite_existing, b);
        if (!a && !b) return true;
    }
    return false;
}
static const char* NO_DXVK = "Vulkan needs DXVK: put its 64-bit d3d11.dll and dxgi.dll next to Launcher.exe, or choose DirectX 11 or 12.";
enum { GUIDE = 9 };  // number of the guide's first page, after those of the menu
static void open_page(int p);
static float g_scroll, g_scroll_goal;
static void play(bool safe) {
    if (g_game || g_state == 1) return;
    if (!installed()) { open_page(7); return; }
    if (!save_settings()) return;
    SetEnvironmentVariableW(L"DC_INI", 0);
    if (safe) {
        std::wstring f = g_dir + L"\\safe.ini";
        for (Opt& o : g_opt) ini_put(f, L"game", o.key, std::to_wstring(starts(o.key, "key_") ? o.v : o.def));
        for (auto& v : PRESETS[0].v) ini_put(f, L"game", v.first, std::to_wstring(v.second));
        ini_put(f, L"game", "width", L"960");
        ini_put(f, L"game", "height", L"540");
        ini_put(f, L"game", "fps", L"0");
        SetEnvironmentVariableW(L"DC_INI", f.c_str());
    }
    bool vulkan = val("api") == 2 && !safe, fast = dxvk(on_wine() || vulkan) && !safe;
    if (vulkan && !fast && !on_wine()) { say(NO_DXVK); return; }
    if (on_wine()) SetEnvironmentVariableW(L"WINEDLLOVERRIDES", fast ? L"d3d11,dxgi=n,b" : L"d3d11,dxgi=b");
    SetEnvironmentVariableW(L"DXVK_HDR", val("hdr") && !safe ? L"1" : 0);
    SECURITY_ATTRIBUTES sa = {sizeof sa, 0, TRUE};
    HANDLE log = CreateFileW(log_file().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, 0);
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = log;
    std::wstring exe = g_dir + L"\\darkside.exe", line = L"\"" + exe + L"\"";
    BOOL ok = CreateProcessW(exe.c_str(), &line[0], 0, 0, TRUE, CREATE_NO_WINDOW, 0, g_dir.c_str(), &si, &pi);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) { say("The game cannot be started (code " + std::to_string(GetLastError()) + ")."); return; }
    CloseHandle(pi.hThread);
    g_game = pi.hProcess;
    g_safe_run = safe;
    ShowWindow(g_wnd, SW_HIDE);
}
static void game_over() {
    DWORD code = 0;
    GetExitCodeProcess(g_game, &code);
    CloseHandle(g_game);
    g_game = 0;
    ShowWindow(g_wnd, SW_SHOW);
    SetForegroundWindow(g_wnd);
    if (!code) return;
    open_page(8);
    say("The game stopped because of an error (code " + std::to_string(code) + "). The log on this page has the details." + (g_safe_run ? "" : " If it keeps happening, try safe mode."));
}
static std::vector<S> log_tail(size_t n) {
    std::vector<S> l;
    if (!exists(log_file())) return {"No log yet. It appears after the game was started from this launcher."};
    Bytes b;
    try { b = read_file(log_file()); } catch (Fail&) { return {"The log is in use."}; }
    S s(b.begin(), b.end());
    for (size_t p = 0; p < s.size();) { size_t e = s.find('\n', p); if (e == S::npos) e = s.size(); l.push_back(s.substr(p, e - p)); while (!l.back().empty() && l.back().back() == '\r') l.back().pop_back(); p = e + 1; }
    if (l.size() > n) l.erase(l.begin(), l.end() - n);
    return l;
}
static void copy_report() {
    S r = "DARKSIDE RECOMP " + VERSION + "\r\n" + S(on_wine() ? "Wine" : "Windows") + "\r\n\r\n";
    if (exists(g_ini)) { Bytes b = read_file(g_ini); r.append(b.begin(), b.end()); }
    for (auto& l : log_tail(200)) r += l + "\r\n";
    wchar_t name[256];
    DWORD n = 256;
    if (GetUserNameW(name, &n) && wcslen(name) > 1) { S me = narrow(name); for (size_t p; (p = r.find(me)) != S::npos;) r.replace(p, me.size(), "(name)"); }
    std::wstring w = wide(r);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2);
    memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * 2);
    GlobalUnlock(h);
    if (!OpenClipboard(g_wnd)) throw Fail("the clipboard is in use");
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, h);
    CloseClipboard();
    say("Report copied. Your user name was left out.");
}

// ---------------------------------------------------------------- pages
// What the upscalers need: DirectX 12 and their files, which are not ours to give away.
static void page_upscaling() {
    heading("Upscaling and generated pictures");
    int before[2] = {val("upscale"), val("framegen")};
    columns();
    choose("upscale", "Upscaling", {"Off", "AMD FSR 4 / newest", "AMD FSR 3", "Intel XeSS", "NVIDIA DLSS"}, {0, 1, 4, 2, 3}, "Draws the scene at the render resolution and enlarges it to your window with the help of the pictures before. Also smooths edges and calms flicker. The HUD stays sharp.");
    next_column();
    choose("framegen", "Generated pictures", {"Off", "AMD FSR", "Intel XeSS", "NVIDIA DLSS"}, {0, 1, 2, 3}, "Shows a calculated picture between every two drawn ones. For fast monitors when the graphics card cannot keep up; the aim reacts a little later.");
    end_columns();
    int up = val("upscale"), gen = val("framegen");
    if (((up && !before[0]) || (gen && !before[1])) && val("api") != 1) { val("api") = 1; say("Switched to DirectX 12, which upscaling and generated pictures need."); }
    if (!up && !gen) return;
    if (val("api") != 1) { note("Has no effect now: it needs \"Play with DirectX 12\" on the page Display & HUD.", INK); return; }
    const char* file[] = {0, "amd_fidelityfx_loader_dx12.dll", "libxess.dll", "sl.interposer.dll", "amd_fidelityfx_loader_dx12.dll", "libxess_fg.dll"};
    for (int k : {up, gen == 2 ? 5 : gen}) if (k && !exists(g_dir + L"\\upscalers\\" + wide(file[k]))) {
        note("Missing: upscalers\\" + S(file[k]) + ". The game runs without it, but this option then has no effect.", INK);
        float x = cur.x;
        if (row_button("Get the libraries…", x, STRONG, true, "Opens the page Install game, where they can be downloaded from their makers.")) { open_page(7); g_scroll_goal = 1e6f; return; }
        cur.y += 46;
        break;
    }
    if (up) {
        int h = val("fullscreen") ? GetSystemMetrics(SM_CYSCREEN) : val("height"), s = val("scale"), out = std::min({6, s * 3, (int)ceilf(h / 456.0f - 0.25f)});  // as large_size() in runtime/render.cpp
        note(out <= s ? "The scene is drawn at " + std::to_string(s) + "×, already enough for your window, so only edges and flicker get better. Lower the render resolution for more speed."
                      : "The scene is drawn at " + std::to_string(s) + "× and enlarged to " + std::to_string(out) + "×.");
    }
    if (up == 3 || gen == 3) note("DLSS needs a GeForce RTX card, generated pictures an RTX 40 or newer. Not tested yet: if it does not start, the game runs without it.");
    if (gen) note("Generated pictures switch HDR off. They make the picture smoother, not the aim faster.");
}
static void page_graphics() {
    float x = cur.x;
    for (const Preset& p : PRESETS) {
        bool on = true;
        for (auto& v : p.v) on &= val(v.first) == v.second;
        if (row_button(p.name, x, on ? CHOSEN : PLAIN, true, "Sets everything on this page at once. You can still change single options afterwards.")) for (auto& v : p.v) val(v.first) = v.second;
    }
    if (row_button("Defaults", x, PLAIN, true, "Back to the original settings of this page.")) { defaults([](const S& k) { for (auto& v : PRESETS[0].v) if (k == v.first) return true; return k == "pixelated" || k == "tex_dump" || k == "upscale" || k == "framegen"; }); }
    cur.y += 50;
    columns();
    heading("Picture");
    choose("scale", "Render resolution", {"1× (480p, Wii)", "2× (960p)", "3× (1440p)", "4× (1920p)", "5× (2400p)", "6× (2880p)"}, {1, 2, 3, 4, 5, 6}, "Has the most effect on sharpness and on the load of the graphics card.");
    choose("aniso", "Anisotropic filtering", {"Off", "2×", "4×", "8×", "16×"}, {1, 2, 4, 8, 16}, "Clearer textures on slanted and distant surfaces.");
    choose("sharpen", "Sharpening", {"Off", "Light", "Medium", "Strong", "Very strong"}, {0, 15, 30, 50, 80}, "Crisper final picture.");
    check("trilinear", "Trilinear filtering", "Smoother transitions between texture detail levels.");
    check("fxaa", "Smooth edges (FXAA)", "Reduces jagged edges.");
    check("pixelated", "Sharp pixels (retro)", "Most visible at 1× render resolution.");
    next_column();
    heading("Lighting");
    strength("ao", "Ambient occlusion", "Soft shadows in corners and under objects. Cheap.");
    strength("rt_shadows", "RT shadows (experimental)", "Ray tracing: shadows of characters along the sunlight. Replaces the coarse original shadows.");
    strength("rt_reflect", "RT reflections (experimental)", "Ray tracing: dark and wet floors reflect their surroundings. The most demanding effect.");
    note("Ray tracing is experimental and still has many bugs: reflections can flicker and some places can look too dark. If something looks wrong, turn the reflections off first, then the shadows.", val("rt_shadows") || val("rt_reflect") ? INK : DIM);
    strength("shafts", "Volumetric light", "Shafts of sunlight in dusty air.");
    choose("fx_res", "Detail of the lighting", {"Low", "Normal", "High", "Full"}, {0, 1, 2, 3}, "How finely shadows in corners, ray tracing and volumetric light are calculated. High and Full are demanding.");
    end_columns();
    if (!on_wine()) page_upscaling();
    heading("Textures and characters");
    columns();
    check("tex_hd", "HD textures", "Enlarges textures up to 4 times and keeps their edges sharp. A picture of the same name in textures\\hd is used first.");
    check("tex_dump", "Save original textures", "Writes the textures you meet while playing to textures\\original, to improve with AI and put into textures\\hd.");
    choose("tex_bias", "Texture sharpness", {"Softer", "Soft", "Normal", "Sharp", "Very sharp"}, {-2, -1, 0, 1, 2}, "Sharper textures in the distance; too much of it shimmers in motion.");
    next_column();
    strength("relief", "Surface relief", "Skin, cloth, wood and stone get depth from their textures (PBR style).");
    strength("gloss", "Surface gloss", "Smooth surfaces catch the sunlight (PBR style).");
    end_columns();
}
static void page_screen() {
    columns();
    heading("Window");
    check("fullscreen", "Full screen (F11)", "In the game, F11 or Alt+Enter switches between full screen and window.");
    static const int SIZES[][2] = {{960, 540}, {1280, 720}, {1280, 800}, {1024, 768}, {1600, 900}, {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}, {720, 1280}};
    std::vector<S> names;
    int at = -1, n = 0;
    std::vector<int> which;
    for (auto& z : SIZES) {
        bool now = z[0] == val("width") && z[1] == val("height");
        if (!now && (z[0] > GetSystemMetrics(SM_CXVIRTUALSCREEN) || z[1] > GetSystemMetrics(SM_CYVIRTUALSCREEN))) { n++; continue; }
        if (now) at = (int)which.size();
        which.push_back(n++);
        names.push_back(std::to_string(z[0]) + " × " + std::to_string(z[1]));
    }
    if (at < 0) { at = (int)which.size(); which.push_back(-1); names.push_back(std::to_string(val("width")) + " × " + std::to_string(val("height"))); }
    int i = which[choice("size", "Window size", names, at, "Size of the game window at the start. It can still be resized.")];
    if (i >= 0) { val("width") = SIZES[i][0]; val("height") = SIZES[i][1]; }
    choose("aspect", "Screen shape", {"16:9 (original)", "Match window", "16:10", "4:3", "21:9 ultrawide", "32:9 super ultrawide", "9:16 portrait"}, {0, 2, 3, 1, 4, 5, 6}, "Shows more to the sides or above and below, without stretching. \"Match window\" fits any monitor.");
    choose("hud", "HUD position", {"Screen edges", "Near the edges", "Halfway", "16:9 area"}, {100, 75, 50, 0}, "Where health, ammunition and the other displays sit on a wide or tall screen.");
    choose("film_fill", "Films", {"Fill the screen", "Original shape"}, {1, 0}, "On a wide or tall screen: films either fill it and lose a little at the edges, or are shown whole with blurred sides.");
    next_column();
    if (!on_wine()) {  // there it is always DXVK
        heading("Graphics interface");
        choose("api", "Play with", {"DirectX 11", "DirectX 12", "Vulkan"}, {0, 1, 2}, "The picture is the same with each. If one runs badly or not at all on your computer, try another.");
        bool have = true;
        for (const wchar_t* a : {L"\\d3d11", L"\\dxgi"}) have &= exists(g_dir + a + L".dll") || exists(g_dir + a + L".wine.dll");
        if (val("api") == 2 && !have) note(NO_DXVK);
    }
    heading("Frame rate");
    choose("fps", "FPS limit", {"Original (30/60)", "60", "120", "144", "165", "240", "360", "Unlimited"}, {0, 60, 120, 144, 165, 240, 360, 1000}, "Only the picture gets smoother; the game runs at the same speed with every choice.");
    check("vsync", "VSync", "Prevents tearing, but the monitor then limits the FPS.");
    check("show_fps", "Show FPS", "A small number in the corner of the picture.");
    heading("HDR");
    check("hdr", "HDR", "Needs an HDR monitor with HDR switched on in the system. Otherwise the game uses normal colors.");
    choose("hdr_white", "Picture brightness", {"Dark (120 nits)", "Dim (160 nits)", "Normal (200 nits)", "Bright (250 nits)", "Brighter (300 nits)", "Very bright (400 nits)"}, {120, 160, 200, 250, 300, 400}, "Brightness of plain white while HDR is on.");
    choose("hdr_peak", "Peak brightness", {"400 nits", "600 nits", "800 nits", "1000 nits", "1500 nits", "2000 nits"}, {400, 600, 800, 1000, 1500, 2000}, "Brightness of glaring light. Choose what your monitor can do.");
    end_columns();
    cur.y += 8;  // a small screen that shows what the choice means
    static const float RATIO[] = {16 / 9.0f, 4 / 3.0f, 0, 1.6f, 21 / 9.0f, 32 / 9.0f, 9 / 16.0f};
    float r = RATIO[std::max(0, std::min(6, val("aspect")))];
    if (!r) r = val("fullscreen") ? (float)GetSystemMetrics(SM_CXSCREEN) / GetSystemMetrics(SM_CYSCREEN) : (float)val("width") / val("height");
    r = ease("ratio", r, 12);
    float h = 150, w = h * r;
    if (w > cur.w) { w = cur.w; h = w / r; }
    Box b = {cur.x + (cur.w - w) / 2, cur.y + (150 - h) / 2, w, h};
    fill(b, rgb(0x15233F), 3);
    float iw = std::min(w, h * 16 / 9), ih = iw * 9 / 16, k = ease("hud~", val("hud") / 100.0f);
    Box s = {b.x + (b.w - iw) / 2, b.y + (b.h - ih) / 2, iw, ih}, e = {s.x + (b.x - s.x) * k, s.y + (b.y - s.y) * k, s.w + (b.w - s.w) * k, s.h + (b.h - s.h) * k};
    frame(s, fade(ICE, 0.35f), 1);
    float bar = iw * 0.24f, m = iw * 0.035f;
    for (int q = 0; q < 2; q++) fill({q ? e.x + e.w - m - bar : e.x + m, e.y + m, bar, 4}, rgb(0x6FA3EE), 2);
    ring(e.x + m + 11, e.y + m + 22, 9, rgb(0x9FB1CC), 2.5f);
    crosshair(b.x + b.w / 2, b.y + b.h / 2, 11, 8);
    frame(b, ICE, 2, 3);
    cur.y += 156;
    text("Thin line: the original 16:9 picture. Thick line: your screen.", {cur.x, cur.y, cur.w, 20}, 13.5f, DIM, CENTER);
    cur.y += 28;
}
static void page_picture() {
    static Image small, shown;
    static std::vector<int> made;
    const int W = 400, H = 170;
    if (small.px.empty() && !g_back.px.empty()) {  // a piece of the background as the test picture
        small.w = W; small.h = H;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            u32 sum[3] = {}, n = 0;
            for (int q = 0; q < 4; q++) { u32 px = (u32)((0.28f + 0.48f * (x + (q & 1) * 0.5f) / W) * g_back.w), py = (u32)(0.13f * g_back.h + (y + (q >> 1) * 0.5f) * 0.48f * g_back.w / W); u32 c = g_back.px[std::min(py, g_back.h - 1) * g_back.w + std::min(px, g_back.w - 1)]; for (int k = 0; k < 3; k++) sum[k] += c >> (k * 8) & 255; n++; }
            small.px.push_back(0xFF000000 | sum[2] / n << 16 | sum[1] / n << 8 | sum[0] / n);
        }
    }
    std::vector<int> now = {val("brightness"), val("contrast"), val("gamma"), val("saturation"), val("warmth"), val("vignette"), val("grain")};
    if (!small.px.empty() && now != made) {  // the same steps as ps_present in runtime/gx_shaders.h
        renew(shown);
        shown = small;
        u32 seed = 1, n = 0;
        for (u32& c : shown.px) {
            float x = ((n % W) / (float)W - 0.5f) * 1.15f, y = (n / W) / (float)H - 0.5f, d = std::max(0.0f, std::min(1.0f, ((x * x + y * y) * 1.6f - 0.12f) / 0.63f));
            n++;
            float v[3];
            for (int k = 0; k < 3; k++) v[k] = ((c >> (k * 8) & 255) / 255.0f - 0.5f) * now[1] / 100 + 0.5f + now[0] / 100.0f;
            float l = v[2] * 0.3f + v[1] * 0.59f + v[0] * 0.11f;
            for (float& q : v) q = powf(std::max(0.0f, std::min(1.0f, l + (q - l) * now[3] / 100)), 100.0f / now[2]);
            static const float WARM[] = {-0.14f, 0.01f, 0.10f};
            for (int k = 0; k < 3; k++) v[k] *= (1 + now[4] / 100.0f * WARM[k]) * (1 - now[5] / 100.0f * d * d * (3 - 2 * d));
            l = std::max(0.0f, std::min(1.0f, v[2] * 0.3f + v[1] * 0.59f + v[0] * 0.11f));
            float g = (rnd(seed) + rnd(seed) - 1) * now[6] / 100.0f * 0.16f * sqrtf(l) * (1.15f - l);
            c = 0xFF000000;
            for (int k = 0; k < 3; k++) c |= (u32)(std::max(0.0f, std::min(1.0f, v[k] + g)) * 255) << (k * 8);
        }
        made = now;
    }
    columns();
    heading("Color");
    choose("brightness", "Brightness", {"Much darker", "Darker", "Slightly darker", "Normal", "Slightly brighter", "Brighter", "Much brighter"}, {-20, -10, -5, 0, 5, 10, 20}, "Moves all colors brighter or darker.");
    choose("contrast", "Contrast", {"Very soft", "Soft", "Normal", "Strong", "Very strong"}, {80, 90, 100, 110, 125}, "Distance between dark and bright.");
    choose("gamma", "Dark areas (gamma)", {"Much darker", "Darker", "Normal", "Brighter", "Much brighter", "Brightest"}, {70, 85, 100, 115, 130, 160}, "Lifts dark areas without making bright ones glare.");
    choose("saturation", "Color strength", {"Black and white", "Pale", "Slightly pale", "Normal", "Strong", "Very strong"}, {0, 60, 80, 100, 120, 150}, "How colorful the picture is.");
    choose("warmth", "Color temperature", {"Cold", "Cool", "Normal", "Warm", "Very warm"}, {-60, -30, 0, 30, 60}, "Bluer or warmer light.");
    heading("Film look");
    amount("vignette", "Dark corners", "Darkens the picture towards its corners.");
    amount("grain", "Film grain", "Fine moving noise, like on film.");
    next_column();
    heading("Example");
    float h = cur.w * H / W;
    image(shown, {cur.x, cur.y, cur.w, h});
    cur.y += h + 12;
    float x = cur.x;
    if (row_button("Reset colors", x)) defaults([](const S& k) { return k == "brightness" || k == "contrast" || k == "gamma" || k == "saturation" || k == "warmth" || k == "vignette" || k == "grain"; });
    cur.y += 48;
    heading("Sound");
    choose("volume", "Game volume", {"Off", "Very quiet", "Quiet", "Half", "Loud", "Full"}, {0, 10, 25, 50, 75, 100}, "Only the volume inside the game.");
    end_columns();
}
static void page_crosshair() {
    static const char* const NAMES[7] = {"Original", "Dot", "Cross", "Circle and dot", "Tactical", "Brackets", "Chevron"};
    static const u32 COLORS[7] = {0x00FF66, 0x33CCFF, 0xFFE14D, 0xFF7A1A, 0xFF3B3B, 0xFF5FD2, 0xFFFFFF};
    static const char* const CALLED[7] = {"Green", "Light blue", "Yellow", "Orange", "Red", "Pink", "White"};
    int per = cur.w > 560 ? 7 : 4;
    float s = std::min(96.0f, (cur.w - 8 * (per - 1)) / per), h = 0;
    for (int i = 0; i < 7; i++) {
        Box b = {cur.x + (i % per) * (s + 8), cur.y + (i / per) * (s + 8), s, s};
        S id = S("cross") + NAMES[i];
        Feel f = widget(id, b, true, NAMES[i]);
        float on = ease(id + "/", val("cross_style") == i ? 1.0f : 0.0f);
        gradient(b, rgb(0x141F38), rgb(0x8D8F8A), true);  // dark to bright ground
        crosshair(b.x + s / 2, b.y + s / 2, s * 0.27f * (1 + 0.14f * f.glow), i, 1, i);
        frame(b, mix(fade(ICE, 0.5f * f.glow), ICE, on), 1.5f + 1.5f * on);
        focus_box(b, f);
        if (f.press) val("cross_style") = i;
        h = b.y + s;
    }
    cur.y = h + 14;
    columns();
    heading("Size and color");
    choose("cross_size", "Size", {"Very small", "Small", "Normal", "Large", "Very large", "Huge"}, {50, 75, 100, 125, 150, 200}, "Size of the crosshair in the game.");
    check("cross_tint", "Use chosen color", "When off, the game decides (red).");
    float x = cur.x, c = std::min(40.0f, (cur.w - 6 * 8) / 7);
    for (int i = 0; i < 7; i++, x += c + 8) {
        Box b = {x, cur.y + 4, c, 32};
        Feel f = widget(S("color") + CALLED[i], b, true, CALLED[i]);
        fill(b, rgb(COLORS[i], val("cross_tint") ? 1 : 0.4f), 5);
        if (val("cross_color") == (int)COLORS[i]) frame({b.x - 3, b.y - 3, b.w + 6, b.h + 6}, INK, 2, 7); else frame({b.x - 3, b.y - 3, b.w + 6, b.h + 6}, fade(ICE, f.glow), 1.5f, 7);
        if (f.press) { val("cross_color") = COLORS[i]; val("cross_tint") = 1; }
    }
    cur.y += 50;
    x = cur.x;
    if (row_button("Other color…", x)) {
        static COLORREF own[16];
        int v = val("cross_color");
        CHOOSECOLORW q = {sizeof q, g_wnd, 0, RGB(v >> 16 & 255, v >> 8 & 255, v & 255), own, CC_FULLOPEN | CC_RGBINIT};
        if (ChooseColorW(&q)) { val("cross_color") = GetRValue(q.rgbResult) << 16 | GetGValue(q.rgbResult) << 8 | GetBValue(q.rgbResult); val("cross_tint") = 1; }
    }
    if (row_button("Defaults", x)) defaults([](const S& k) { return starts(k, "cross_"); });
    cur.y += 48;
    next_column();
    heading("Preview");
    Box b = {cur.x, cur.y, cur.w, 210};
    gradient(b, rgb(0x16233F), rgb(0x9A9A92), false);
    crosshair(b.x + b.w / 2, b.y + b.h / 2, 38 * val("cross_size") / 100.0f, 7);
    cur.y += 220;
    end_columns();
}
static S key_name(int k) {
    static const std::map<int, const char*> N = {{0, "(none)"}, {1, "Left click"}, {2, "Right click"}, {4, "Middle click"}, {5, "Mouse 4"}, {6, "Mouse 5"}, {8, "Backspace"}, {9, "Tab"}, {13, "Enter"}, {20, "Caps Lock"}, {27, "Esc"}, {32, "Space"},
        {33, "Page Up"}, {34, "Page Down"}, {35, "End"}, {36, "Home"}, {37, "Left arrow"}, {38, "Up arrow"}, {39, "Right arrow"}, {40, "Down arrow"}, {45, "Insert"}, {46, "Delete"},
        {0xA0, "Left Shift"}, {0xA1, "Right Shift"}, {0xA2, "Left Ctrl"}, {0xA3, "Right Ctrl"}, {0xA4, "Left Alt"}, {0xA5, "Right Alt"}};
    auto i = N.find(k);
    if (i != N.end()) return i->second;
    if (k >= 96 && k <= 105) return "Numpad " + std::to_string(k - 96);
    if (k >= 112 && k <= 135) return "F" + std::to_string(k - 111);
    if ((k >= 48 && k <= 57) || (k >= 65 && k <= 90)) return S(1, (char)k);
    wchar_t b[64] = {};
    GetKeyNameTextW(MapVirtualKeyW(k, MAPVK_VK_TO_VSC) << 16, b, 64);
    return b[0] ? narrow(b) : "Key " + std::to_string(k);
}
static void page_keys() {
    std::map<int, int> used;
    for (auto& k : KEYS) used[val(k.key)]++;
    bool clash = false;
    columns();
    for (int i = 0; i < 20; i++) {
        if (i == 10) next_column();
        const KeyName& k = KEYS[i];
        Box b = {cur.x - 8, cur.y, cur.w + 16, 38}, s = {cur.x + cur.w - 130, cur.y + 3, 130, 32};
        Feel f = widget(k.key, b, true, "Click, then press the new key or mouse button. Aiming always uses the mouse.");
        bool wait = g_waiting == k.key, bad = val(k.key) && used[val(k.key)] > 1;
        clash |= bad;
        fill(b, fade(ICE, 0.09f * f.glow), 6);
        text(k.label, {cur.x, b.y, cur.w - 140, b.h}, 16, INK);
        fill(s, wait ? ICE : bad ? RED : mix(FIELD, rgb(0x3A5080), f.glow), 5);
        text(wait ? "Press a key…" : key_name(val(k.key)), s, 15, wait ? DARK : INK, CENTER);
        focus_box(b, f);
        if (f.press && g_waiting.empty()) g_waiting = k.key;
        cur.y += 41;
    }
    end_columns();
    cur.y += 8;
    float x = cur.x;
    if (row_button("Defaults", x)) defaults([](const S& k) { return starts(k, "key_"); });
    if (clash) text("The red ones share a key, so both act at the same time.", {x + 8, cur.y, cur.x + cur.w - x - 8, 36}, 14.5f, INK);
    cur.y += 46;
}
static void page_patches() {
    if (g_patches.empty()) {
        note("No patches yet.", INK, 17);
        note("Your patches will appear here with an on/off switch. Put .ini files into the patches folder next to this launcher:");
        static const char* const SAMPLE = "[patch]\nname=Name of the patch\ninfo=What it does\nauthor=Who made it\n\n[start]\n80512340=3F800000      ; written once before the game starts\n[always]\n80512344=0000270F      ; written again on every frame";
        Box b = {cur.x, cur.y, cur.w, text_height(SAMPLE, cur.w - 32, 14, MONO) + 24};
        fill(b, rgb(0x0B1326), 6);
        text(SAMPLE, {b.x + 16, b.y + 12, b.w - 32, b.h}, 14, ICE, LEFT, MONO, true);
        cur.y += b.h + 14;
        note("Addresses and values are hexadecimal. This way changes game data. Patches that change game code have to be built in.");
    }
    for (Patch& p : g_patches) {
        if (toggle("patch " + p.file, p.name, p.on, "Takes effect the next time the game starts.")) p.on = !p.on;
        cur.y -= 6;
        if (!p.info.empty() || !p.author.empty()) note(p.info + (p.author.empty() ? "" : (p.info.empty() ? "by " : "  ·  by ") + p.author), DIM, 14);
        cur.y += 4;
    }
    float x = cur.x;
    cur.y += 4;
    if (row_button("Open patches folder", x)) guard("The folder cannot be opened", [] { make_dirs(g_dir + L"\\patches"); ShellExecuteW(g_wnd, L"open", (g_dir + L"\\patches").c_str(), 0, 0, SW_SHOW); });
    if (row_button("Reload list", x)) { save_settings(); list_patches(); }
    if (row_button("Turn all off", x, PLAIN, !g_patches.empty())) for (Patch& p : g_patches) p.on = false;
    cur.y += 46;
}
static void page_saves() {
    note("Backups are kept in the backups folder next to the launcher. Make one before you try a patch or something new.");
    if (g_saves.empty()) note("No backups yet.", INK, 16);
    for (size_t i = 0; i < g_saves.size(); i++) {
        Box b = {cur.x, cur.y, cur.w, 36};
        S id = "save " + g_saves[i];
        Feel f = widget(id, b);
        float on = ease(id + "/", g_save == (int)i ? 1.0f : 0.0f);
        fill(b, mix(mix(fade(FIELD, 0.6f), rgb(0x31446B), f.glow), ICE, on), 5);
        text(g_saves[i], {b.x + 14, b.y, b.w - 28, b.h}, 15.5f, mix(INK, DARK, on));
        focus_box(b, f);
        if (f.press) g_save = (int)i;
        cur.y += 40;
    }
    cur.y += 8;
    float x = cur.x;
    if (row_button("Back up now", x, STRONG)) guard("The saves cannot be backed up", [] { backup(L""); list_saves(); });
    if (row_button("Restore selected", x, PLAIN, g_save >= 0)) {
        S name = g_saves[g_save];
        g_asked.push_back({"Replace the current saves with the backup " + name + "? The current saves are backed up first.", "Restore", [name] { guard("The saves cannot be restored", [&] { restore(name); list_saves(); say("The saves have been restored."); }); }});
    }
    cur.y += 46;
}
static void state(const S& t, bool ok) {  // one line with a mark in front
    dot(cur.x + 9, cur.y + 11, 9, ok ? rgb(0x4C9A6A) : rgb(0x5A6B8C));
    if (ok) { line(cur.x + 5, cur.y + 11, cur.x + 8, cur.y + 15, INK, 2); line(cur.x + 8, cur.y + 15, cur.x + 14, cur.y + 7, INK, 2); }
    cur.y += std::max(24.0f, text(t, {cur.x + 30, cur.y, cur.w - 30, 400}, 15.5f, INK, LEFT, SANS, true)) + 8;
}
static bool have_data() { return exists(g_dir + L"\\game\\DATA\\sys\\main.dol"); }
static bool dump_ready() { return g_dump_ok && (!g_need_key || g_key_ok); }
static void part_dump() {
    bool busy = g_state == 1;
    note("Choose your own Resident Evil: The Darkside Chronicles disc (USA) as an ISO, RVZ or WBFS file. You can also drop it onto this window.");
    if (!g_dump.empty()) state(narrow(g_dump) + (g_dump_info.empty() ? "" : "\n" + g_dump_info), g_dump_ok);
    float x = cur.x;
    if (row_button("Choose dump…", x, g_dump.empty() ? STRONG : PLAIN, !busy)) {
        std::wstring f = pick_file(L"Choose the game dump", L"Wii disc dump (*.iso, *.rvz, *.wbfs)\0*.iso;*.rvz;*.wbfs\0All files\0*.*\0");
        if (!f.empty()) { g_dump = f; look_at_dump(); }
    }
    if (g_need_key && row_button("Choose key file…", x, g_key_ok ? PLAIN : STRONG, !busy)) {
        std::wstring f = pick_file(L"Choose the key file from your Wii", L"All files\0*.*\0");
        if (!f.empty()) { g_key = f; look_at_dump(); }
    }
    cur.y += 46;
    if (g_need_key) note(g_key_ok ? "The key fits." : "ISO and WBFS files are encrypted. Choose a file that holds the common key from your Wii (such as keys.bin), or convert the dump to RVZ with Dolphin; RVZ needs no key.", g_key_ok ? DIM : INK);
    if (!g_dump_error.empty()) note(g_dump_error, rgb(0xFF8A7A), 15.5f);
}
static void part_libraries() {
    if (on_wine()) { note("Not available under Wine: they need DirectX 12 on Windows."); return; }
    static S card;
    if (card.empty()) {
        DISPLAY_DEVICEW d = {sizeof d};
        for (DWORD i = 0; EnumDisplayDevicesW(0, i, &d, 0); i++) if (d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) card = narrow(d.DeviceString);
        if (card.empty()) card = "unknown";
    }
    note("These raise the frame rate, but the game also runs without them. They belong to AMD, Intel and NVIDIA and are not part of this project, so they are downloaded from their makers. Your graphics card: " + card + ".");
    for (size_t i = 0; i < LIBRARIES.size(); i++) {
        const Library& l = LIBRARIES[i];
        bool have = have_library(g_dir, l);
        S size = std::to_string(library_mb(l)) + " MB";
        if (have && !g_want[i]) state(l.name + S(", ready."), true);
        else if (toggle(S("want ") + l.id, l.name + S("  ·  ") + size, g_want[i], "Choose it to download it.") && g_state != 1) {
            if (g_want[i]) g_want[i] = false;
            else g_asked.push_back({l.name + S(" (") + size + ") comes from " + l.source + ". It is under the licence of " + l.maker + ", not under the licence of this project. By choosing it you accept that licence; the button \"Licence of " + l.maker + "\" shows it." +
                                    (l.id == S("dlss") ? " NVIDIA only lets adults accept it. If you are under age, ask a parent or guardian." : ""), "Accept", [i] { g_want[i] = true; }});
        }
        note(l.what, DIM, 14);
        float x = cur.x;
        cur.y -= 4;
        if (row_button("Licence of " + S(l.maker), x, PLAIN, true, "Opens the licence in your browser.")) ShellExecuteW(g_wnd, L"open", l.licence, 0, 0, SW_SHOWNORMAL);
        cur.y += 48;
    }
    if (!g_lib_error.empty() && g_state != 1) note("Not downloaded. " + g_lib_error, rgb(0xFF8A7A), 15);
}
static void part_progress() {
    S now;
    { std::lock_guard<std::mutex> l(g_work->m); now = g_work->now; }
    float p = g_work->part;
    text(g_work->cancel ? "Cancelling…" : now, {cur.x, cur.y, cur.w - 120, 24}, 17, INK);
    text((p > 0 ? std::to_string((int)(p * 100)) + "%   " : S()) + std::to_string(std::min((int)g_work->steps, g_all_steps)) + "/" + std::to_string(g_all_steps), {cur.x + cur.w - 120, cur.y, 120, 24}, 15.5f, ICE, RIGHT);
    fill({cur.x, cur.y + 32, cur.w, 8}, FIELD, 4);
    if (p > 0) fill({cur.x, cur.y + 32, std::max(8.0f, cur.w * ease("bar", p, 10)), 8}, rgb(0x7FB2EA), 4);
    else { float t = g_still ? 0.4f : 0.5f + 0.5f * sinf((float)g_time * 2.2f); fill({cur.x + (cur.w - 120) * t, cur.y + 32, 120, 8}, rgb(0x7FB2EA), 4); }
    cur.y += 56;
    float x = cur.x;
    if (row_button("Cancel", x, PLAIN, !g_work->cancel, "Finished parts are kept; the next installation continues from there.")) g_work->cancel = true;
    cur.y += 48;
}
static void part_result() {
    if (g_state == 3) note("Failed: " + g_error, rgb(0xFF8A7A), 15.5f);
    if (g_state == 4) note("Cancelled. Finished parts are kept.", INK, 15.5f);
    if (!g_work) return;
    std::vector<S> l;
    { std::lock_guard<std::mutex> k(g_work->m); l = g_work->log; }
    S all;
    for (size_t i = l.size() > 12 ? l.size() - 12 : 0; i < l.size(); i++) all += l[i] + "\n";
    float h = text_height(all, cur.w - 32, 13, MONO) + 16;
    fill({cur.x, cur.y, cur.w, h}, rgb(0x0B1326), 6);
    text(all, {cur.x + 16, cur.y + 10, cur.w - 32, h}, 13, DIM, LEFT, MONO, true);
    cur.y += h + 12;
}
static void page_install() {
    if (!g_stop.empty()) { note(g_stop, rgb(0xFF8A7A), 16.5f); return; }
    bool busy = g_state == 1;
    float x = cur.x;
    if (row_button("Open the guide", x, installed() ? PLAIN : STRONG, !busy, "Leads through all of this step by step.")) { open_page(GUIDE); return; }
    cur.y += 46;
    if (busy) part_progress();
    heading("1. Your game dump");
    part_dump();
    heading("2. Build tools");
    if (!g_tools.empty()) state("C++ compiler ready (llvm-mingw).", true);
    else {
        note("The game is translated and compiled on this computer, which takes a compiler: " + tools_offer() + ".");
        x = cur.x;
        if (row_button("Download build tools", x, STRONG, !busy)) start(2, "", [](Work& w) { fetch_tools(g_dir, w, L""); });
        cur.y += 46;
    }
    heading("3. Install");
    if (installed()) state("The game is installed.", true);
    x = cur.x;
    if (row_button("Install & build", x, STRONG, !busy && !g_tools.empty() && dump_ready(), "Extracts the data, translates, compiles, tests and installs the game. Needs about 6 GB of disk space. Saves and settings are not touched.")) {
        save_settings();
        Plan p = {g_dir, g_dump, g_key, g_tools};
        start(STEPS_FULL, "The game is installed and ready to play.", [p](Work& w) { install(p, w); });
    }
    if (row_button("Only build again", x, PLAIN, !busy && !g_tools.empty() && have_data(), "Uses the game data that is already extracted. For after an update of the launcher.")) {
        Plan p = {g_dir, L"", L"", g_tools};
        start(STEPS_BUILD, "The game is installed and ready to play.", [p](Work& w) { install(p, w); });
    }
    if (row_button("Back to previous build", x, PLAIN, !busy && exists(g_dir + L"\\darkside.old.exe"), "Swaps the game with the build before this one.")) {
        std::wstring a = g_dir + L"\\darkside.exe", b = g_dir + L"\\darkside.old.exe", t = g_dir + L"\\darkside.swap.exe";
        if (!MoveFileW(a.c_str(), t.c_str()) || !MoveFileW(b.c_str(), a.c_str()) || !MoveFileW(t.c_str(), b.c_str())) say("They cannot be swapped; close the game first."); else say("The previous build is in use again. Press once more to swap back.");
    }
    cur.y += 48;
    part_result();
    heading("4. Upscaling and generated pictures (optional)");
    part_libraries();
    if (!on_wine()) {
        x = cur.x;
        if (row_button("Download the chosen ones", x, STRONG, !busy && wanted())) start(wanted() * 2, "", fetch_wanted);
        cur.y += 46;
    }
}
// The guide for the first start: the same parts, one after another.
static void guide_welcome() {
    if (!g_stop.empty()) { note(g_stop, rgb(0xFF8A7A), 16.5f); return; }
    note("This launcher makes a PC version of Resident Evil: The Darkside Chronicles out of your own Wii disc. The guide takes you through it once. You only choose; the launcher does the rest, on this computer.", INK, 16.5f);
    heading("What you need");
    state("Your own dump of the American disc (SBDE08), as RVZ, ISO or WBFS.", dump_ready() || have_data());
    ULARGE_INTEGER left = {};
    GetDiskFreeSpaceExW(g_dir.c_str(), &left, 0, 0);
    state("About 6 GB of free disk space. Free here: " + std::to_string(left.QuadPart >> 30) + " GB.", left.QuadPart >> 30 >= 6);
    state(g_tools.empty() ? "An internet connection for the free build tools: " + tools_offer() + "." : "The build tools (llvm-mingw).", !g_tools.empty());
    heading("What happens");
    note("1.  You choose your dump.\n2.  If you like, you add AMD FSR, Intel XeSS or NVIDIA DLSS.\n3.  The launcher gets the build tools, reads the disc, translates the game's code, compiles it and tries it out. This takes several minutes.\n4.  You play.", INK, 15.5f);
    note("An experimental fan project, not affiliated with or approved by Capcom or Nintendo. It contains no game files. Do not share the finished game: it contains parts of your disc.");
}
static void guide_disc() {
    part_dump();
    if (!g_dump_ok && have_data()) state("The data of the game is already here, so you can go on without a dump.", true);
    heading("No dump yet?");
    note("Read your disc with CleanRip on your own Wii; it saves an ISO. Then Dolphin can make an RVZ of it: right-click the game there and choose Convert File. An RVZ is smaller and needs no key file. This project does not offer game files or keys.");
}
static void guide_upscaling() {
    part_libraries();
    note("Later you turn them on under Graphics, together with DirectX 12. You can also come back for them at any time: page Install game.");
}
static void guide_install() {
    bool busy = g_state == 1, full = dump_ready();
    int libs = wanted();
    if (busy) { note("You can leave this window open and do something else. The computer is busy for several minutes.", INK, 15.5f); part_progress(); part_result(); return; }
    state(full ? "Dump: " + narrow(fs::path(g_dump).filename().wstring()) : have_data() ? "The data of the game is already here." : "Dump: go back to the step Your disc and choose it.", full || have_data());
    state(g_tools.empty() ? "Build tools: are downloaded first. " + tools_offer() + "." : "Build tools: ready.", !g_tools.empty());
    S names;
    for (size_t i = 0; i < LIBRARIES.size(); i++) if (g_want[i]) names += (names.empty() ? "" : ", ") + S(LIBRARIES[i].name);
    if (libs) state("Downloaded at the end: " + names + ".", false);
    if (installed()) state("The game is installed.", true);
    cur.y += 8;
    float x = cur.x;
    if (row_button(installed() ? "Install again" : "Install & build", x, installed() && libs ? PLAIN : STRONG, full || have_data(), "Does everything in one go. Saves and settings are not touched.")) {
        save_settings();
        Plan p = {g_dir, full ? g_dump : L"", g_key, g_tools};
        start((g_tools.empty() ? 2 : 0) + (full ? STEPS_FULL : STEPS_BUILD) + libs * 2, "The game is installed and ready to play.", [p](Work& w) mutable {
            if (p.tools.empty()) { fetch_tools(p.dir, w, L""); p.tools = find_tools(p.dir); }
            install(p, w);
            fetch_wanted(w);
        });
    }
    if (installed() && libs && row_button("Only download the libraries", x, STRONG)) start(libs * 2, "", fetch_wanted);
    cur.y += 50;
    part_result();
}
static void guide_ready() {
    if (!installed()) { note("The game is not installed yet. Go back one step to install it.", INK, 16.5f); return; }
    state("The game is installed and ready to play.", true);
    for (auto& l : LIBRARIES) if (have_library(g_dir, l)) state(l.name + S(" is ready. Turn it on under Graphics, Upscaling and generated pictures."), true);
    if (!g_lib_error.empty()) note("Not downloaded. " + g_lib_error + "\nTry again on the page Install game.", rgb(0xFF8A7A), 15);
    heading("Good to know");
    note("Aim with the mouse. " + key_name(val("key_shoot")) + " shoots, " + key_name(val("key_ok")) + " is OK, " + key_name(val("key_reload")) + " reloads and also stands for shaking the remote. All keys can be changed under Controls.", INK, 15.5f);
    note("Start with a preset under Graphics: Medium suits most computers. If something goes wrong, Help has a safe mode and a report for bug reports.", INK, 15.5f);
    float x = cur.x;
    cur.y += 6;
    if (row_button("Choose graphics", x)) { open_page(0); return; }
    cur.y += 46;
}
static std::vector<S> g_log;
static void page_help() {
    float x = cur.x;
    if (row_button("Start in safe mode", x, STRONG, installed(), "One run with the lightest settings in a small window. Your settings stay as they are.")) play(true);
    if (row_button("Copy report", x, PLAIN, true, "Settings and log, without your user name. Nothing is sent anywhere.")) guard("The report cannot be copied", copy_report);
    if (row_button("Open game folder", x)) ShellExecuteW(g_wnd, L"open", g_dir.c_str(), 0, 0, SW_SHOW);
    if (row_button("Reset everything", x, PLAIN, true, "Resets all settings, including keys."))
        g_asked.push_back({"Reset all settings, including keys and crosshair? Game saves are not touched.", "Reset", [] { defaults([](const S&) { return true; }); }});
    cur.y += 46;
    note("In the launcher: Tab or arrow keys to move, Enter to choose, left/right to change a value, Esc to go back, F11 for full screen. In the game: F11 for full screen.");
    if (!g_back.px.empty()) note("The background is background.jpg next to the launcher: your own picture, not part of this program. The game and its characters belong to Capcom.");
    heading("Log of the last game");
    S all;
    for (auto& l : g_log) all += l + "\n";
    float h = text_height(all, cur.w - 32, 13, MONO) + 20;
    fill({cur.x, cur.y, cur.w, h}, rgb(0x0B1326), 6);
    text(all, {cur.x + 16, cur.y + 10, cur.w - 32, h}, 13, DIM, LEFT, MONO, true);
    cur.y += h + 10;
}

struct Page { const char *name, *about; void (*draw)(); };
static const Page PAGES[] = {
    {"Graphics", "Sharpness, lighting and textures.", page_graphics}, {"Display & HUD", "Screen shape, HUD position, FPS and HDR.", page_screen}, {"Color & sound", "", page_picture}, {"Crosshair", "", page_crosshair},
    {"Controls", "Keyboard and mouse as Wii Remote and Nunchuk.", page_keys}, {"Patches", "", page_patches}, {"Saves", "", page_saves}, {"Install game", "From your own dump; everything happens on this computer.", page_install}, {"Help", "", page_help},
    // from here on the guide, which has its own list of steps instead of the menu
    {"Welcome", "", guide_welcome}, {"Your disc", "", guide_disc}, {"Upscaling", "Optional.", guide_upscaling}, {"Install & build", "", guide_install}, {"Ready", "", guide_ready}};
static const int PAGE_N = GUIDE, STEPS = sizeof PAGES / sizeof *PAGES - GUIDE;
static void open_page(int p) {
    if (p == g_page) p = -1;
    if (g_page >= 0 && p >= 0) g_ease["nudge"] = 1;
    g_page = p;
    g_scroll = g_scroll_goal = 0;
    g_waiting.clear();
    g_list.id.clear();
    if (p == 5) list_patches();
    if (p == 6) list_saves();
    if (p == 7 || p >= GUIDE) g_tools = find_tools(g_dir);
    if (p == 8) g_log = log_tail(120);
    if (p < 0) save_settings();
}

// ---------------------------------------------------------------- the window
static bool g_full;
static WINDOWPLACEMENT g_placed = {sizeof g_placed};
static void full_screen(bool on) {
    if (on == g_full) return;
    DWORD st = GetWindowLongW(g_wnd, GWL_STYLE);
    if (on) {
        MONITORINFO m = {sizeof m};
        GetWindowPlacement(g_wnd, &g_placed);
        GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &m);
        SetWindowLongW(g_wnd, GWL_STYLE, st & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(g_wnd, HWND_TOP, m.rcMonitor.left, m.rcMonitor.top, m.rcMonitor.right - m.rcMonitor.left, m.rcMonitor.bottom - m.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(g_wnd, GWL_STYLE, st | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_wnd, &g_placed);
        SetWindowPos(g_wnd, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    g_full = on;
}

static void nav_item(int p, Box b, bool small) {
    Feel f = widget(S("nav ") + PAGES[p].name, b);
    float on = ease(S("nav/") + PAGES[p].name, g_page == p ? 1.0f : 0.0f), g = std::max(f.glow, on);
    image(g_strip, {b.x - 26, b.y - 5, 60 + (b.w - 10) * (0.35f + 0.65f * g), b.h + 10}, 0.16f * f.glow + 0.30f * on);
    fill({b.x - 2, b.y + b.h * 0.5f * (1 - g) + 6 * g, 3, std::max(0.0f, (b.h - 12) * g)}, mix(ICE, RED, on), 1);
    text(PAGES[p].name, {b.x + 10 + 9 * g, b.y, b.w - 20, b.h}, small ? 19.0f : 21.0f, mix(rgb(0xBDCBE2), rgb(0xFFFFFF), g), LEFT, SERIF);
    focus_box(b, f);
    if (f.press) open_page(p);
}
static void main_button(Box b) {
    bool busy = g_state == 1, ok = installed();
    Feel f = widget("main", b);
    float push = ease("main|", f.held ? 1.0f : 0.0f, 30), g = f.glow, grow = 5 * g - 6 * push;
    glow(b.x + b.w / 2, b.y + b.h / 2, b.w * 0.75f, b.h * 1.6f, rgb(0x8FC0FF, 0.34f * g), rgb(0x8FC0FF, 0), {b.x - b.w * 0.4f, b.y - b.h * 1.4f, b.w * 1.8f, b.h * 3.8f});
    image(g_strip, {b.x - b.w * 0.066f - grow, b.y - b.h * 0.26f - grow * 0.4f, b.w * 1.132f + grow * 2, b.h * 1.52f + grow * 0.8f});
    S label = busy ? "INSTALLING " + std::to_string((int)(100 * (std::max(0, std::min((int)g_work->steps, g_all_steps) - 1) + g_work->part) / g_all_steps)) + "%" : ok ? "PLAY" : "INSTALL GAME";
    text(label, {b.x, b.y + push, b.w, b.h}, busy || !ok ? 25.0f : 30.0f, DARK, CENTER, SERIF);
    focus_box(b, f);
    if (f.press) { if (busy || !ok) { if (g_page != 7) open_page(7); } else play(false); }
}
static bool corner(const S& id, Box b, int what) {  // 0 full screen, 1 close
    Feel f = widget(id, b, true, what ? "Quit" : "Full screen (F11)");
    Color c = mix(fade(DIM, 0.7f), INK, f.glow);
    fill(b, fade(what ? RED : FIELD, 0.75f * f.glow), 5);
    float x = b.x + b.w / 2, y = b.y + b.h / 2, r = 6;
    if (what) { line(x - r, y - r, x + r, y + r, c, 1.8f); line(x - r, y + r, x + r, y - r, c, 1.8f); }
    else for (int i = 0; i < 4; i++) { float sx = i & 1 ? 1.0f : -1.0f, sy = i & 2 ? 1.0f : -1.0f, q = r + 1; line(x + sx * q, y + sy * q, x + sx * 2.5f, y + sy * q, c, 1.8f); line(x + sx * q, y + sy * q, x + sx * q, y + sy * 2.5f, c, 1.8f); }
    focus_box(b, f);
    return f.press;
}

static bool step_open(int i) { return !i || (g_stop.empty() && (i < 2 || dump_ready() || have_data())); }  // without a dump there is nothing to install
static void guide_steps(Box b, float pitch) {
    for (int i = 0; i < STEPS; i++) {
        int p = GUIDE + i;
        bool on = step_open(i) && g_page != p, past = p < g_page;
        Box q = {b.x, b.y + pitch * i, b.w, pitch - 4};
        Feel f = widget("step " + std::to_string(i), q, on);
        float now = ease("step/" + std::to_string(i), g_page == p ? 1.0f : 0.0f), g = std::max(f.glow, now), x = q.x + 16, y = q.y + q.h / 2;
        image(g_strip, {b.x - 26, q.y - 5, 60 + (b.w - 10) * (0.35f + 0.65f * g), q.h + 10}, 0.16f * f.glow + 0.30f * now);
        if (i + 1 < STEPS) line(x, y + 14, x, y + pitch - 14, fade(ICE, 0.25f), 1.5f);
        dot(x, y, 13, mix(past ? rgb(0x4C9A6A) : FIELD, ICE, now));
        if (past) { line(x - 5, y, x - 1, y + 4, INK, 2); line(x - 1, y + 4, x + 6, y - 5, INK, 2); }
        else text(std::to_string(i + 1), {x - 13, y - 13, 26, 26}, 15, mix(INK, DARK, now), CENTER, BOLD);
        text(PAGES[p].name, {x + 26, q.y, q.w - 44, q.h}, 20, fade(mix(rgb(0xBDCBE2), rgb(0xFFFFFF), g), on || now > 0.5f ? 1 : 0.45f), LEFT, SERIF);
        focus_box(q, f);
        if (f.press) { open_page(p); return; }
    }
}
static void guide_footer(Box b) {  // the buttons below a step
    int i = g_page - GUIDE;
    bool busy = g_state == 1, last = i == STEPS - 1, any = false;
    for (auto& l : LIBRARIES) any |= have_library(g_dir, l);
    S next = i == 0 ? "Begin" : i == 2 && !wanted() && !any ? "Skip" : last ? installed() ? "Play" : "Close" : "Next";
    float w = std::max(110.0f, wide_enough(next)), x = b.x + b.w - w;
    bool on = last || (step_open(i + 1) && !(i == 3 && (busy || !installed())));
    if (button("guide next", {x, b.y, w, 38}, next, STRONG, on)) { if (last) { open_page(-1); if (installed()) play(false); } else { open_page(g_page + 1); g_focus = "guide next"; } return; }
    if (i > 0 && button("guide back", {x - 106, b.y, 98, 38}, "Back", PLAIN, !busy)) { open_page(g_page - 1); return; }
    if (button("guide leave", {b.x, b.y, 130, 38}, "Leave guide", PLAIN, true, "To the menu. The guide is also on the page Install game.")) open_page(-1);
}

static void page_view(Box b, float slide, bool compact) {
    const Page& p = PAGES[g_page];
    float nudge = ease("nudge", 0, 14);
    fill(b, PANEL, 10);
    frame(b, fade(ICE, 0.16f), 1, 10);
    float pad = compact ? 22.0f : 32.0f, x = b.x + pad + nudge * 26, top = b.y + (compact ? 14.0f : 22.0f);
    text(p.name, {x, top, b.w - pad * 2 - 80, 38}, 31, INK, LEFT, SERIF);
    if (g_page >= GUIDE && compact) text("Step " + std::to_string(g_page - GUIDE + 1) + " of " + std::to_string(STEPS), {x, top + 7, b.w - pad * 2, 30}, 15, ICE, RIGHT);
    float tw = text_width(p.name, 31, SERIF);
    if (tw + 40 + text_width(p.about, 15) < b.w - pad * 2 - 80) text(p.about, {x + tw + 22, top + 7, b.w, 30}, 15, DIM);
    bool guide = g_page >= GUIDE;
    Box view = {b.x + 4, top + 50, b.w - 8, b.h - (top + 50 - b.y) - (guide ? 84.0f : 40.0f)};
    static float content;
    float most = std::max(0.0f, content - view.h);
    if (view.has(in.x, in.y) && !g_off) g_scroll_goal -= in.wheel * 90;
    if (g_reveal) {
        for (Spot& s : g_last_spots) if (s.id == g_focus && s.page) {
            if (s.b.y < view.y + 8) g_scroll_goal += s.b.y - view.y - 30;
            if (s.b.y + s.b.h > view.y + view.h - 8) g_scroll_goal += s.b.y + s.b.h - view.y - view.h + 30;
        }
        g_reveal = false;
    }
    if (!g_off && !g_focus.empty() && g_page != 4 && !in.shift) {
        if (in.key == VK_NEXT) g_scroll_goal += view.h * 0.85f;
        if (in.key == VK_PRIOR) g_scroll_goal -= view.h * 0.85f;
    }
    g_scroll_goal = std::max(0.0f, std::min(most, g_scroll_goal));
    if (g_still || fabsf(g_scroll_goal - g_scroll) < 0.3f) g_scroll = g_scroll_goal; else { g_scroll += (g_scroll_goal - g_scroll) * (1 - expf(-g_dt * 18)); }
    if (most > 0) {
        Box track = {b.x + b.w - 14, view.y, 8, view.h};
        float h = std::max(36.0f, view.h * view.h / content), at = (view.h - h) * g_scroll / most;
        g_adjust["scroll"] = false;
        bool inside = Box{track.x - 4, track.y, 16, track.h}.has(in.x, in.y) && !g_off;
        if (inside && in.hit) g_active = "scroll";
        bool held = g_active == "scroll" && in.down;
        g_over |= inside;
        if (held) g_scroll = g_scroll_goal = std::max(0.0f, std::min(most, (in.y - view.y - h / 2) / (view.h - h) * most));
        fill(track, fade(FIELD, 0.5f), 4);
        fill({track.x, track.y + at, track.w, h}, fade(ICE, 0.35f + 0.4f * ease("scroll~", inside || held ? 1.0f : 0.0f)), 4);
    }
    clip(view);
    g_clip = view;
    g_in_page = true;
    cur = {};
    cur.x = x;
    cur.y = view.y + 6 - g_scroll;
    cur.w = b.w - pad * 2 - (most > 0 ? 10 : 0);
    if (!compact) cur.w = std::min(cur.w, 980.0f);
    float y0 = cur.y;
    p.draw();
    content = cur.y - y0 + 12;
    g_in_page = false;
    g_clip = {0, 0, 1e6f, 1e6f};
    unclip();
    if (most > 0 && g_scroll < most - 2) gradient({view.x, view.y + view.h - 26, view.w - 16, 26}, rgb(0x070C1A, 0), rgb(0x070C1A, 0.95f), true);
    if (!guide) fill({b.x + 14, b.y + b.h - 38, b.w - 28, 1}, fade(ICE, 0.12f));
    if (guide && g_page >= GUIDE) { fill({b.x + 14, b.y + b.h - 82, b.w - 28, 1}, fade(ICE, 0.12f)); guide_footer({x, b.y + b.h - 78, b.w - pad * 2, 38}); }
    text(g_hint, {x, b.y + b.h - 36, b.w - pad * 2, 32}, 14.5f, DIM);
    (void)slide;
}

// The splash screen: the logo comes out of the dark, then glides to its place while the window appears behind it.
// Where Windows is set to show no animations it stands still.
static double g_splash = -1;  // when it began, or -1
static const float SPLASH_HOLD = 2.0f, SPLASH_END = 2.7f;
static Box g_logo_at;
static void logo(Box b) { g_logo_at = b; if (g_splash < 0) image(g_logo, b); }
static void splash(float W, float H) {
    float t = (float)(g_time - g_splash);
    if (t >= (g_still ? SPLASH_HOLD : SPLASH_END)) { g_splash = -1; image(g_logo, g_logo_at); return; }
    float in_ = g_still ? 1 : std::min(1.0f, t / 0.7f), k = std::max(0.0f, (t - SPLASH_HOLD) / (SPLASH_END - SPLASH_HOLD));
    k = k * k * (3 - 2 * k);
    float w = std::min(W * 0.62f, 760.0f), h = w * g_logo.h / std::max(1u, g_logo.w), grow = g_still ? 1 : 1 + 0.025f * std::min(t, SPLASH_HOLD);
    Box a = {(W - w * grow) / 2, H * 0.44f - h * grow / 2, w * grow, h * grow}, z = g_logo_at;
    fill({0, 0, W, H}, rgb(0x03060F, 1 - k));
    glow(W / 2, H * 0.44f, W * 0.5f, H * 0.6f, rgb(0x2A4F86, 0.34f * in_ * (1 - k)), rgb(0x2A4F86, 0), {0, 0, W, H});
    image(g_logo, {a.x + (z.x - a.x) * k, a.y + (z.y - a.y) * k, a.w + (z.w - a.w) * k, a.h + (z.h - a.h) * k}, in_);
    text("An unofficial fan project. Not affiliated with or approved by Capcom or Nintendo.", {20, H - 64, W - 40, 30}, 14.5f, fade(DIM, in_ * (1 - k)), CENTER, SANS, W < 640);
}
static void scene() {
    float W = g_w / u, H = g_h / u;
    bool compact = W < 1080 || H < 640;
    if (g_splash >= 0) {  // any key or click shortens it, and does nothing else
        if (in.key || in.hit) g_splash = std::min(g_splash, g_time - SPLASH_HOLD);
        in.key = 0;
        in.hit = in.up = false;
        in.x = in.y = -1;
    }
    g_hand = g_over = false;
    g_hint.clear();
    g_spots.clear();
    g_adjust.clear();
    float slide = ease("slide", g_page >= 0 ? 1.0f : 0.0f, 11);
    g_off = !g_asked.empty() || !g_list.id.empty();
    backdrop(W, H, slide);
    static const int ORDER[PAGE_N] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
    if (!compact) {
        float lw = 560 - 250 * slide, lh = lw * g_logo.h / std::max(1u, g_logo.w), top = 226 - 96 * slide;
        logo({40 - 6 * slide, 28 - 6 * slide, lw, lh});
        if (g_page >= GUIDE) guide_steps({62, top + 6, 268, 0}, std::min(56.0f, (H - top - 30) / STEPS));
        else {
        main_button({62, top, 268, 60});
        float pitch = std::min(44.0f, (H - top - 76 - 24) / PAGE_N);
        for (int i = 0; i < PAGE_N; i++) nav_item(ORDER[i], {62, top + 80 + pitch * i, 268, pitch - 4}, pitch < 36);
        }
        if (g_page >= 0) page_view({W - (W - 376) * slide + 0.0f, 30, W - 376 - 30, H - 60}, slide, false);
    } else if (g_page < 0) {
        float lw = std::min(W - 40, 560.0f), lh = lw * g_logo.h / std::max(1u, g_logo.w);
        if (lh > H * 0.3f) { lh = H * 0.3f; lw = lh * g_logo.w / g_logo.h; }
        logo({(W - lw) / 2, 14, lw, lh});
        int per = W > 900 ? 3 : W > 480 ? 2 : 1, rows = (PAGE_N + per - 1) / per;
        float y = lh + 34, bw = std::min(300.0f, W - 80), cw = std::min(270.0f, (W - 60) / per), x0 = (W - cw * per) / 2 + 16;
        main_button({(W - bw) / 2, y, bw, 56});
        float pitch = std::max(30.0f, std::min(50.0f, (H - y - 78 - 34) / rows));
        for (int i = 0; i < PAGE_N; i++) nav_item(ORDER[i], {x0 + cw * (i / rows), y + 78 + pitch * (i % rows), cw - 26, pitch - 6}, true);
    } else {
        if (button("back", {14, 12, 96, 34}, "‹  Menu")) open_page(-1);
        float lh = 40, lw = lh * g_logo.w / std::max(1u, g_logo.h);
        logo({(W - lw) / 2, 8, lw, lh});
        if (g_page >= 0) page_view({10 + (1 - slide) * W * 0.4f, 56, W - 20, H - 66}, slide, true);
    }
    if (corner("full", {W - (g_full ? 84.0f : 46.0f), 6, 32, 28}, 0)) { full_screen(!g_full); return; }
    if (g_full && corner("close", {W - 46, 6, 32, 28}, 1)) PostMessageW(g_wnd, WM_CLOSE, 0, 0);
    if (g_page < 0) {
        S preset = "Custom settings";
        for (const Preset& p : PRESETS) { bool on = true; for (auto& v : p.v) on &= val(v.first) == v.second; if (on) preset = p.name + S(" preset"); }
        text(VERSION + "  ·  " + preset + "  ·  render " + std::to_string(val("scale")) + "×  ·  " + (val("fps") == 1000 ? "unlimited FPS" : val("fps") ? "up to " + std::to_string(val("fps")) + " FPS" : "original FPS") + "  ·  " +
             (val("fullscreen") ? "full screen" : std::to_string(val("width")) + " × " + std::to_string(val("height"))), {20, H - 32, W - 40, 24}, 14, fade(DIM, 1 - slide), compact ? CENTER : RIGHT);
    }
    g_off = false;
    if (!g_list.id.empty() && g_asked.empty()) { g_spots.clear(); draw_list(W, H); }
    if (!g_asked.empty()) {  // a question or message on top of everything
        Question q = g_asked.front();
        g_spots.clear();
        float in_ = ease("ask", 1, 14), w = std::min(520.0f, W - 40), h = text_height(q.text, w - 56, 16.5f) + 112;
        fill({0, 0, W, H}, rgb(0x02040A, 0.66f * in_));
        Box b = {(W - w) / 2, (H - h) / 2 + (1 - in_) * 18, w, h};
        fill(b, rgb(0x101A33), 10);
        frame(b, fade(ICE, 0.4f), 1, 10);
        text(q.text, {b.x + 28, b.y + 26, w - 56, h}, 16.5f, INK, LEFT, SANS, true);
        g_over = true;
        S yes = q.yes.empty() ? "OK" : q.yes;
        float bw = wide_enough(yes), x = b.x + w - 28 - bw;
        bool go = button("ask yes", {x, b.y + h - 60, bw, 38}, yes, STRONG), stop = false;
        if (!q.yes.empty()) stop = button("ask no", {x - 108, b.y + h - 60, 98, 38}, "Cancel");
        if (in.key == VK_ESCAPE) { stop = true; in.key = 0; }
        if (go || stop) { g_asked.erase(g_asked.begin()); g_ease.erase("ask"); g_focus.clear(); if (go && q.act) q.act(); }
    } else g_ease["ask"] = 0;
    if (!g_over && in.hit && g_page < 0) { g_shots.push_back({in.x / W, in.y / H, g_time, (u32)(g_time * 1000) * 31 + 7}); if (g_shots.size() > 40) g_shots.erase(g_shots.begin()); }
    if (!g_over && in.x >= 0 && g_page < 0) crosshair(in.x, in.y, 17 * std::min(150, val("cross_size")) / 100.0f, 7);
    if (g_splash >= 0) splash(W, H);
}
// The keyboard moves the focus to the next widget in that direction.
static void steer() {
    int k = in.key;
    if (!k) return;
    if (k == VK_ESCAPE && !g_list.id.empty()) return;  // closes the list
    if (k == VK_ESCAPE && g_asked.empty()) { if (g_page >= 0) { S to = S("nav ") + PAGES[g_page].name; open_page(-1); g_focus = to; } return; }
    if (k != VK_TAB && k != VK_UP && k != VK_DOWN && k != VK_LEFT && k != VK_RIGHT) return;
    const std::vector<Spot>& l = g_last_spots;
    auto now = std::find_if(l.begin(), l.end(), [](const Spot& s) { return s.id == g_focus; });
    if (!g_show_focus && now != l.end() && k != VK_TAB && !((k == VK_LEFT || k == VK_RIGHT) && g_adjust.count(g_focus))) { g_show_focus = g_reveal = true; return; }
    if (l.empty()) return;
    g_show_focus = true;
    if (now == l.end()) { g_focus = l[0].id; g_reveal = true; return; }
    if (k == VK_TAB) { size_t i = now - l.begin(), n = l.size(); g_focus = l[(i + (in.shift ? n - 1 : 1)) % n].id; g_reveal = true; return; }
    if ((k == VK_LEFT || k == VK_RIGHT) && g_adjust.count(g_focus)) return;  // the widget uses it
    float best = 1e9f;
    bool across = k == VK_LEFT || k == VK_RIGHT;
    int way = k == VK_UP || k == VK_LEFT ? -1 : 1;
    const Box a = now->b;
    for (const Spot& s : l) {
        float dx = s.b.x + s.b.w / 2 - a.x - a.w / 2, dy = s.b.y + s.b.h / 2 - a.y - a.h / 2, ahead = (across ? dx : dy) * way;
        float side = across ? std::max(0.0f, std::max(s.b.y - a.y - a.h, a.y - s.b.y - s.b.h)) : std::max(0.0f, std::max(s.b.x - a.x - a.w, a.x - s.b.x - s.b.w));
        if (ahead < 4 || s.id == g_focus) continue;
        float cost = ahead + side * 3 + (across ? fabsf(dy) : fabsf(dx)) * 0.2f;
        if (cost < best) { best = cost; g_focus = s.id; g_reveal = true; }
    }
}
static void set_scale(float dpi) {
    bool upright = g_w < g_h * 1.25f;
    u = std::max(0.72f * dpi, std::min(4.0f, std::min((float)g_w / (upright ? 640 : 1280), (float)g_h / (upright ? 640 : 720))));
}
static float g_dpi = 1;
static void picture() {
    static double last;
    LARGE_INTEGER c, hz;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&hz);
    double now = (double)c.QuadPart / hz.QuadPart;
    static double first = now;
    g_dt = last ? (float)std::min(0.1, now - last) : 0.016f;
    last = now;
    g_time = now - first;
    RECT r;
    GetClientRect(g_wnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return;
    g_w = r.right;
    g_h = r.bottom;
    set_scale(g_dpi);
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(g_wnd, &p);
    bool here = GetForegroundWindow() == g_wnd && PtInRect(&r, p);
    if (here || in.down) { in.x = p.x / u; in.y = p.y / u; } else if (!in.hit && !in.up) in.x = in.y = -1;
    if (g_splash < 0) steer();
    if (!draw_begin(g_wnd)) return;
    scene();
    draw_end();
    g_last_spots = g_spots;
    if (in.up) g_active.clear();
    in.hit = in.up = false;
    in.wheel = 0;
    in.key = 0;
    SetCursor(!g_over && here && g_page < 0 ? 0 : LoadCursorW(0, g_hand ? IDC_HAND : IDC_ARROW));
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    auto rebound = [&](int k) { val(g_waiting) = k; g_waiting.clear(); g_active.clear(); };
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(w, 0); if (!g_game) picture(); return 0;
    case WM_SIZE: if (a != SIZE_MINIMIZED && g_wnd) picture(); return 0;  // also while the edge is being dragged
    case WM_GETMINMAXINFO: ((MINMAXINFO*)b)->ptMinTrackSize = {(LONG)(480 * g_dpi), (LONG)(400 * g_dpi)}; return 0;
    case WM_DPICHANGED: {
        g_dpi = LOWORD(a) / 96.0f;
        RECT* r = (RECT*)b;
        if (!g_full) SetWindowPos(w, 0, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETCURSOR: if (LOWORD(b) == HTCLIENT) return 1; break;
    case WM_LBUTTONDOWN:
        if (!g_waiting.empty()) { rebound(VK_LBUTTON); return 0; }
        in.down = in.hit = true;
        in.x = GET_X_LPARAM(b) / u;
        in.y = GET_Y_LPARAM(b) / u;
        SetCapture(w);
        return 0;
    case WM_LBUTTONUP: if (in.down) { in.down = false; in.up = true; ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: if (in.down) { in.down = false; g_active.clear(); } return 0;
    case WM_RBUTTONDOWN: if (!g_waiting.empty()) rebound(VK_RBUTTON); return 0;
    case WM_MBUTTONDOWN: if (!g_waiting.empty()) rebound(VK_MBUTTON); return 0;
    case WM_XBUTTONDOWN: if (!g_waiting.empty()) rebound(HIWORD(a) == 1 ? VK_XBUTTON1 : VK_XBUTTON2); else if (HIWORD(a) == 1 && g_page >= 0) open_page(-1); return 1;
    case WM_MOUSEWHEEL: in.wheel += GET_WHEEL_DELTA_WPARAM(a) / 120.0f; return 0;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN: {
        int k = (int)a;
        if (k == VK_F11 || (k == VK_RETURN && m == WM_SYSKEYDOWN)) { if (!(b & 1 << 30)) full_screen(!g_full); return 0; }
        if (!g_waiting.empty()) {
            if (k == VK_SHIFT) k = GetAsyncKeyState(VK_RSHIFT) < 0 ? VK_RSHIFT : VK_LSHIFT;  // which of the two
            if (k == VK_CONTROL) k = b & 1 << 24 ? VK_RCONTROL : VK_LCONTROL;
            if (k == VK_MENU) k = b & 1 << 24 ? VK_RMENU : VK_LMENU;
            rebound(k);
            return 0;
        }
        if (m == WM_SYSKEYDOWN) break;
        in.key = k;
        in.shift = GetKeyState(VK_SHIFT) < 0;
        picture();  // one picture per key, so that fast typing loses nothing
        return 0;
    }
    case WM_KILLFOCUS: g_waiting.clear(); return 0;
    case WM_DROPFILES: {
        wchar_t f[4096];
        if (DragQueryFileW((HDROP)a, 0, f, 4096) && g_state != 1) { g_dump = f; look_at_dump(); int to = g_page >= GUIDE ? GUIDE + 1 : 7; if (g_page != to) open_page(to); }
        DragFinish((HDROP)a);
        return 0;
    }
    case WM_APP:
        g_tools = find_tools(g_dir);
        if (g_state == 2 && g_page == GUIDE + 3) open_page(GUIDE + 4);
        else if (g_state == 2 && !g_done.empty()) say(g_done + (g_lib_error.empty() ? "" : "\n\nNot downloaded. " + g_lib_error));
        FlashWindow(w, TRUE);
        return 0;
    case WM_CLOSE:
        if (g_state == 1) {
            g_asked.push_back({"The installation is still running. Cancel it and quit? Finished parts are kept.", "Quit", [] { g_work->cancel = true; DestroyWindow(g_wnd); }});
            return 0;
        }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: {
        save_settings();
        WINDOWPLACEMENT p = {sizeof p};
        if (g_full) p = g_placed; else GetWindowPlacement(w, &p);
        RECT r = p.rcNormalPosition;
        for (auto& v : std::vector<std::pair<const char*, int>>{{"x", r.left}, {"y", r.top}, {"w", r.right - r.left}, {"h", r.bottom - r.top}, {"maximized", p.showCmd == SW_SHOWMAXIMIZED}, {"fullscreen", g_full}}) ini_put(g_ini, L"launcher", v.first, std::to_wstring(v.second));
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(w, m, a, b);
}

// ---------------------------------------------------------------- start
static int headless(const std::vector<std::wstring>& a) {  // --install [DUMP] [--key FILE]: the installation without a window, for scripts
    Plan p = {g_dir, L"", L"", find_tools(g_dir)};
    for (size_t i = 1; i < a.size(); i++) if (a[i] == L"--key" && i + 1 < a.size()) p.key = a[++i]; else p.dump = a[i];
    Work w;
    w.echo = stdout;
    try { install(p, w); return 0; } catch (Fail& f) { printf("FAILED: %s\n", f.what.c_str()); } catch (Cancelled&) {} catch (std::exception& e) { printf("FAILED: %s\n", e.what()); }
    fflush(stdout);
    return 1;
}
static int shoot(const std::vector<std::wstring>& a) {  // --shot FILE.png PAGE WIDTH HEIGHT [X Y [SCROLL [click]]]: a picture for the tests; page -1 is the menu, -2 a question, -3 the splash screen (X: seconds)
    g_still = true;
    int page = _wtoi(a[2].c_str());
    g_w = _wtoi(a[3].c_str());
    g_h = _wtoi(a[4].c_str());
    set_scale(1);
    if (page >= 0) open_page(page);
    if (page == -3) { g_still = false; g_splash = 0; g_time = a.size() > 5 ? _wtof(a[5].c_str()) : 1.5; }
    if (page == -2) g_asked.push_back({"Replace the current saves with the backup 2026-12-30 21.00.00? The current saves are backed up first.", "Restore", [] {}});
    if (a.size() > 6 && page != -3) { in.x = (float)_wtof(a[5].c_str()); in.y = (float)_wtof(a[6].c_str()); }
    for (int i = 0; i < 5; i++) {
        if (a.size() > 8) { in.hit = i == 1; in.up = i == 2; }
        if (a.size() > 7) g_scroll_goal = (float)_wtof(a[7].c_str());
        if (!draw_begin_offscreen(g_w, g_h)) return 1;
        scene();
        if (!draw_end()) return 1;
        g_last_spots = g_spots;
    }
    return draw_save(a[1]) ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    wchar_t exe[MAX_PATH * 4];
    GetModuleFileNameW(0, exe, MAX_PATH * 4);
    g_dir = exe;
    g_dir.resize(g_dir.find_last_of(L'\\'));
    g_ini = g_dir + L"\\settings.ini";
    int n = 0;
    LPWSTR* v = CommandLineToArgvW(GetCommandLineW(), &n);
    std::vector<std::wstring> a(v + 1, v + n);
    if (!a.empty() && a[0] == L"--install") return headless(a);
    if (a.size() == 2 && a[0] == L"--library") {  // fsr, xess or dlss: gets that library without a window. The licence of its maker applies.
        Work w;
        w.echo = stdout;
        for (auto& l : LIBRARIES) if (a[1] == wide(l.id)) try { fetch_library(g_dir, l, w); return 0; } catch (Fail& f) { printf("FAILED: %s\n", f.what.c_str()); return 1; }
        printf("unknown library\n");
        return 1;
    }
    if (a.size() == 3 && a[0] == L"--translate") {  // main.dol, folder: only the C++ of the game, for development
        try { HRSRC r = FindResourceW(0, L"HOOKS.TXT", L"SOURCE"); make_dirs(a[2]); translate(read_file(a[1]), S((const char*)LockResource(LoadResource(0, r)), SizeofResource(0, r)), a[2], 0); return 0; } catch (Fail& f) { printf("%s\n", f.what.c_str()); return 1; }
    }
    if (a.size() == 4 && a[0] == L"--extract") {  // dump, folder, key file: only the data, for tools/dev/check_launcher.sh
        try { auto d = open_disc(a[1]); if (d->needs_key) d->try_keys(read_file(a[3])); printf("%d files\n", (int)extract(*d, a[2], {nullptr, nullptr, false})); return 0; } catch (Fail& f) { printf("%s\n", f.what.c_str()); return 1; }
    }
    typedef BOOL(WINAPI * Aware)(HANDLE);
    HMODULE user = GetModuleHandleW(L"user32");
    Aware aware = (Aware)(void*)GetProcAddress(user, "SetProcessDpiAwarenessContext");
    if (!aware || !aware((HANDLE)-4)) SetProcessDPIAware();
    if (FAILED(CoInitializeEx(0, COINIT_APARTMENTTHREADED)) || !draw_init()) { MessageBoxW(0, L"Direct2D is not available on this system. Install the Windows updates, or a newer Wine.", L"DARKSIDE RECOMP", MB_OK); return 1; }
    for (Opt& o : g_opt) o.v = ini_int(L"game", o.key, o.def);
    list_patches();
    BOOL anim = TRUE;
    g_still = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0) && !anim;
    g_logo = resource(L"LOGO");
    g_strip = resource(L"STRIP");
    g_fog = resource(L"FOG");
    for (u32& c : g_fog.px) { u32 v = c & 255; c = v << 24 | v * 160 / 255 << 16 | v * 190 / 255 << 8 | v * 235 / 255; }  // grey to transparent blue
    g_back = load_image(g_dir + L"\\background.jpg");
    g_dump = ini_str(g_ini, L"launcher", L"dump");
    if (g_dump.empty() || !exists(g_dump)) { g_dump.clear(); find_dump(); } else look_at_dump();
    g_tools = find_tools(g_dir);
    look_at_computer();
    if (a.size() >= 5 && a[0] == L"--shot") return shoot(a);

    HDC dc = GetDC(0);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f;
    ReleaseDC(0, dc);
    WNDCLASSW c = {0, proc, 0, 0, inst, LoadIconW(inst, L"ICON"), 0, 0, 0, L"DarksideRecomp"};
    RegisterClassW(&c);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int ww = work.right - work.left, wh = work.bottom - work.top, w = ini_int(L"launcher", "w", 0), h = ini_int(L"launcher", "h", 0), x = ini_int(L"launcher", "x", 0), y = ini_int(L"launcher", "y", 0);
    RECT want = {x, y, x + w, y + h};
    if (w < 300 || h < 200 || !MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) {  // first start, or the screen it was on is gone
        w = std::min((int)(1280 * g_dpi), ww * 9 / 10);
        h = std::min((int)(760 * g_dpi), wh * 9 / 10);
        x = work.left + (ww - w) / 2;
        y = work.top + (wh - h) / 2;
    }
    g_wnd = CreateWindowExW(WS_EX_ACCEPTFILES, c.lpszClassName, L"DARKSIDE RECOMP", WS_OVERLAPPEDWINDOW, x, y, w, h, 0, 0, inst, 0);
    if (!g_wnd) return 1;
    g_focus = "main";
    ShowWindow(g_wnd, ini_int(L"launcher", "maximized", 0) ? SW_SHOWMAXIMIZED : SW_SHOW);
    if (ini_int(L"launcher", "fullscreen", 0)) full_screen(true);
    if (!a.empty() && a[0] == L"--play") play(false);  // for a shortcut straight into the game
    else g_splash = 0;
    if (!installed()) open_page(GUIDE);
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) return 0; TranslateMessage(&m); DispatchMessageW(&m); }
        bool front = GetForegroundWindow() == g_wnd && !IsIconic(g_wnd);
        DWORD start = GetTickCount(), rest;
        if (g_game) rest = INFINITE;  // hidden while the game runs
        else {
            if (!IsIconic(g_wnd)) picture();
            DWORD took = GetTickCount() - start, step = front ? 8 : 200;  // at most 120 pictures a second, slow in the background
            rest = took >= step ? 1 : step - took;
        }
        if (MsgWaitForMultipleObjects(g_game ? 1 : 0, &g_game, FALSE, rest, QS_ALLINPUT) == WAIT_OBJECT_0 && g_game) game_over();
    }
}
