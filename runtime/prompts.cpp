// Buttons on the screen: the game's pictures and sentences speak of the Wii Remote; here they become the keys and mouse buttons that
// the player has set in the launcher.
#include "gfx.h"
#include <string.h>

// ---------------------------------------------------------------- names
// What the game calls a button: A B C Z 1 2 - +, R = shaking the remote, u d l r = direction pad, w s a e = stick up, down, left, right.
static int key_of(char what) {
    static const char* const NAMES[][2] = {{"A", "key_ok"}, {"A", "key_ok2"}, {"B", "key_shoot"}, {"C", "key_c"}, {"Z", "key_z"}, {"1", "key_one"}, {"2", "key_two"}, {"-", "key_minus"}, {"+", "key_plus"}, {"+", "key_plus2"}, {"R", "key_reload"},
        {"u", "key_up"}, {"d", "key_down"}, {"l", "key_left"}, {"r", "key_right"}, {"w", "key_stick_up"}, {"s", "key_stick_down"}, {"a", "key_stick_left"}, {"e", "key_stick_right"}};
    for (auto& n : NAMES) if (n[0][0] == what) for (auto& k : g_keys) if (!strcmp(k.name, n[1]) && k.key) return k.key;
    return 0;
}
static std::string key_name(int k, bool brief) {
    static const struct { int key; const char *full, *brief; } N[] = {{0, "(none)", "?"}, {VK_LBUTTON, "Left Mouse", "LMB"}, {VK_RBUTTON, "Right Mouse", "RMB"}, {VK_MBUTTON, "Middle Mouse", "MMB"}, {VK_XBUTTON1, "Mouse 4", "M4"}, {VK_XBUTTON2, "Mouse 5", "M5"},
        {VK_BACK, "Backspace", "Bksp"}, {VK_TAB, "Tab", "Tab"}, {VK_RETURN, "Enter", "Enter"}, {VK_CAPITAL, "Caps Lock", "Caps"}, {VK_ESCAPE, "Esc", "Esc"}, {VK_SPACE, "Space", "Space"}, {VK_PRIOR, "Page Up", "PgUp"}, {VK_NEXT, "Page Down", "PgDn"},
        {VK_END, "End", "End"}, {VK_HOME, "Home", "Home"}, {VK_LEFT, "Left Arrow", "Left"}, {VK_UP, "Up Arrow", "Up"}, {VK_RIGHT, "Right Arrow", "Right"}, {VK_DOWN, "Down Arrow", "Down"}, {VK_INSERT, "Insert", "Ins"}, {VK_DELETE, "Delete", "Del"},
        {VK_SHIFT, "Shift", "Shift"}, {VK_CONTROL, "Ctrl", "Ctrl"}, {VK_MENU, "Alt", "Alt"}, {VK_LSHIFT, "Left Shift", "Shift"}, {VK_RSHIFT, "Right Shift", "Shift"}, {VK_LCONTROL, "Left Ctrl", "Ctrl"}, {VK_RCONTROL, "Right Ctrl", "Ctrl"}, {VK_LMENU, "Left Alt", "Alt"}, {VK_RMENU, "Right Alt", "Alt"}};
    for (auto& n : N) if (n.key == k) return brief ? n.brief : n.full;
    if (k >= VK_NUMPAD0 && k <= VK_NUMPAD9) return (brief ? "Num" : "Numpad ") + std::to_string(k - VK_NUMPAD0);
    if (k >= VK_F1 && k <= VK_F24) return "F" + std::to_string(k - VK_F1 + 1);
    char b[32] = {};
    if ((k < '0' || k > '9') && (k < 'A' || k > 'Z')) GetKeyNameTextA(MapVirtualKeyA(k, MAPVK_VK_TO_VSC) << 16, b, sizeof b);
    else b[0] = (char)k;
    return b[0] ? b : "Key " + std::to_string(k);
}

// ---------------------------------------------------------------- sentences
// {A} and so on become the key; {pad} the direction keys. The first line that fits is used. shortcut: English only, the French and
// Spanish texts of the American disc keep their Wii words until someone translates these lines.
static const char* const LINES[][2] = {
    {"Press the A Button on the controller", 0},
    {"Press the A Button", "Press {A}"}, {"Press the B Button", "Press {B}"}, {"Press the C Button", "Press {C}"}, {"Press the Z Button", "Press {Z}"}, {"and B Button!", "and {B}!"},
    {"Wave the Wii Remote!", "Press {R}!"}, {"Wave the Nunchuk!", "Press {R}!"}, {"Wave the %s (2P:%s) to reload.", "Press {R} to reload."}, {"Wave the %s to reload.", "Press {R} to reload."},
    {"waving the %s.", "pressing {R}."}, {"You can also wave the %s ", "You can also press {R} "}, {"left to right to reload.", "to reload."}, {"wave the %s repeatedly and ", "press {R} repeatedly and "},
    {"Press %s while waving the %s ", "Press %s and {R} together "}, {"You can wave the Wii Remote or Nunchuk ", "You can press {R} "}, {"Play using the Wii Remote.", "Use mouse and keyboard."},
    {"Press a direction on the +Control Pad", "Press one of the {pad}"}, {"Point to the location on the +Control Pad you", "Point to the direction key you"}, {"Press the +Control Pad to change ", "Use the {pad} to change "},
    {"the +Control Pad", "the {pad}"}, {"+Control Pad Up", "{u}"}, {"+Control Pad Down", "{d}"}, {"+Control Pad Left", "{l}"}, {"+Control Pad Right", "{r}"}, {"to the %s Button.", "to %s."},
    {"LEFT and RIGHT on the Control Stick", "{a} and {e}"}, {"UP and DOWN on the Control Stick", "{w} and {s}"}};
static std::string fill_in(const char* p, bool brief) {
    std::string o;
    for (; *p; p++) {
        if (*p != '{') { o += *p; continue; }
        if (!strncmp(p, "{pad}", 5)) { o += key_of('u') == VK_UP ? "arrow keys" : "D-pad keys"; p += 4; continue; }
        o += key_name(key_of(p[1]), brief);
        p += 2;
    }
    return o;
}
// The game's file of messages: every sentence ends with a zero byte and has to stay within its place.
void prompt_text(std::vector<u8>& file) {
    u32 changed = 0;
    for (size_t at = 0; at < file.size(); ) {
        char* s = (char*)&file[at];
        size_t n = strnlen(s, file.size() - at);
        if (n > 5 && at + n < file.size())
            for (auto& l : LINES) {
                char* hit = strstr(s, l[0]);
                if (!hit) continue;
                if (!l[1]) break;
                std::string rest = hit + strlen(l[0]), to = fill_in(l[1], false);
                if (to.size() > strlen(l[0])) to = fill_in(l[1], true);
                if (to.size() > strlen(l[0])) break;
                size_t room = n - (hit - s);
                memset(hit, 0, room);
                memcpy(hit, (to + rest).data(), to.size() + rest.size());
                changed++;
                break;
            }
        at += n + 1;
    }
    logf("messages: %u now name keys\n", changed);
}

// ---------------------------------------------------------------- pictures
// Pictures with button art, by hash_bytes() of their data as the game loads it: the American disc's layout/*_us, _fu, _su and
// sysres/font*/utf8_E, F, S. Then boxes in its pixels: button, x, y, width, height, size of the drawing. D is the direction pad, S the stick,
// W a remote to be waved: gx.cpp makes room for the square picture that replaces it.
static const struct { u64 hash; const char* boxes; } ART[] = {
    {0xA933055AADC01679ULL, "- 0 0 25 27 23"},  // -_back
    {0xD696CE549EA44529ULL, "A 1 0 25 27 24 B 27 0 25 27 24"},  // ab_decision
    {0x4B6943C0E1C01DDCULL, "1 0 0 18 19 17 2 20 0 20 19 17"},  // arc_button1
    {0xD763188449D56EF7ULL, "C 0 0 25 27 23"},  // c_back
    {0x751C14AA016A4829ULL, "- 0 0 25 27 23"},  // -_back
    {0x6E7B58DBB8DBB3FAULL, "A 1 0 25 27 24 B 27 0 25 27 24"},  // ab_decision
    {0xBB5A04DDED9136C2ULL, "D 0 0 24 27 24"},  // cross_select
    {0x0B8E22B0D63518EAULL, "C 0 0 25 27 23"},  // c_back
    {0x5212D3718B51B41DULL, "A 0 0 79 120 62 B 110 0 130 120 66"},  // ABbutton
    {0xA3B328E78CCB180CULL, "A 0 0 120 120 68"},  // Abutton
    {0xAAF3EFA9A5EB9E03ULL, "B 0 0 120 120 76"},  // Bbutton
    {0xA079361282BA2DFDULL, "W 0 0 56 122 54"},  // cont
    {0x952B793801D3870FULL, "B 0 0 120 120 66 Z 144 0 96 120 62"},  // CZbutton
    {0x00AA3C5C767273C6ULL, "W 0 0 56 122 54"},  // nunchaku
    {0xFC9113750B86C20EULL, "Z 0 0 120 120 72"},  // Zbutton
    {0x93DCBE43E4E8D8C2ULL, "1 0 0 26 27 25"},  // button_1
    {0xAFF2BCBAF89E77F3ULL, "A 0 0 26 27 25"},  // button_A
    {0x9520236B25246265ULL, "B 0 0 26 27 25"},  // button_B
    {0xB36A90F6DE4E601FULL, "C 0 0 26 27 25"},  // button_C
    {0xC598D683C297A819ULL, "- 0 0 26 27 25"},  // button_minus
    {0x86922DD39A9523C7ULL, "+ 0 0 26 27 25"},  // button_plus
    {0xD8526F0039B1E65AULL, "Z 0 0 26 27 25"},  // button_Z
    {0xAD17C216CB699774ULL, "A 1 0 25 27 24 B 27 0 25 27 24"},  // ab_decision
    {0x170C05B6DA90ADD1ULL, "D 0 0 24 27 24"},  // cross_select
    {0xC5D5127636DD644AULL, "C 0 0 25 27 23"},  // c_back
    {0x491649B85F38CACEULL, "A 0 0 26 27 24"},  // a_button
    {0x7C815DFB6F61C100ULL, "2 1 199 30 32 29 - 1 232 30 32 29 A 1 265 30 32 29 + 1 298 30 32 29 B 1 331 30 32 29 Z 1 364 30 32 29"},
    {0xCFFDB71E8DD61B32ULL, "C 1 34 30 32 29 S 1 67 30 32 29 D 1 232 30 32 29 1 1 397 30 32 29"},
    {0xB79B4AB1809963E1ULL, "2 1 133 30 32 29 - 1 166 30 32 29 A 1 199 30 32 29"},
    {0xF8A8B8D096289128ULL, "+ 1 1 30 32 29 B 1 34 30 32 29 Z 1 67 30 32 29"},
    {0xFF81E89C4DEA8A6BULL, "C 1 1 30 32 29 S 1 34 30 32 29 D 1 166 30 32 29"},
    {0x378E229DD0C1CAF9ULL, "1 1 100 30 32 29"},
    {0xECEBC0CEEFF0594FULL, "2 1 34 30 32 29 - 1 67 30 32 29 A 1 100 30 32 29 + 1 133 30 32 29 B 1 166 30 32 29 Z 1 199 30 32 29"},
    {0x97319A10939680D8ULL, "C 1 133 30 32 29 S 1 166 30 32 29"},
    {0x5F9FCF8C5CA1B93FULL, "D 1 166 30 32 29"},
    {0x8A6DBB070463D96AULL, "2 1 169 26 27 25 - 1 197 26 27 25 A 1 225 26 27 25"},
    {0x4C432B6C39184C34ULL, "+ 1 1 26 27 25 B 1 29 26 27 25 Z 1 57 26 27 25 C 1 197 26 27 25 S 1 225 26 27 25"},
    {0xB2ED3F647E51F1D6ULL, "D 1 113 26 27 25"},
    {0xE053E3F4CC717134ULL, "1 1 29 26 27 25"},
    {0x441D40E3F50AA0FBULL, "2 1 197 26 27 25 - 1 225 26 27 25"},
    {0x13EF194EFE886354ULL, "A 1 1 26 27 25 + 1 29 26 27 25 B 1 57 26 27 25 Z 1 85 26 27 25 C 1 225 26 27 25"},
    {0x07E42E7AD9A308E7ULL, "S 1 1 26 27 25 D 1 113 26 27 25"},
    {0xF937528E2E420D5EULL, "1 1 29 26 27 25"},
    {0xAD9386957EBB5D40ULL, "2 1 113 26 27 25 - 1 141 26 27 25 A 1 169 26 27 25 + 1 197 26 27 25 B 1 225 26 27 25"},
    {0x5F6FF182A13A4226ULL, "Z 1 1 26 27 25 C 1 141 26 27 25 S 1 169 26 27 25"},
    {0x57DF97343AC8D9D5ULL, "D 1 113 26 27 25"},
    {0xD02C218362842181ULL, "1 1 29 26 27 25"},
};
struct Canvas {
    std::vector<u32>& px;
    int w, h;
    bool grey;
    void dot(int x, int y, u32 rgb, float a) {  // RGBA in memory
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        a = fminf(a, 1);
        if (grey) rgb = ((rgb >> 16 & 255) * 77 + (rgb >> 8 & 255) * 151 + (rgb & 255) * 28 >> 8) * 0x10101;
        u32& c = px[y * w + x];
        float under = (c >> 24) / 255.0f * (1 - a), all = a + under;
        u32 o = (u32)(all * 255 + 0.5f) << 24;
        for (int k = 0; k < 3; k++) o |= (u32)(((rgb >> (16 - k * 8) & 255) * a + (c >> (k * 8) & 255) * under) / all + 0.5f) << (k * 8);
        c = o;
    }
    // everything whose distance to the shape is below 0, with a soft edge of one pixel
    template <class F> void shape(float cx, float cy, float rx, float ry, u32 rgb, F distance) {
        for (int y = (int)(cy - ry - 2); y <= cy + ry + 2; y++)
            for (int x = (int)(cx - rx - 2); x <= cx + rx + 2; x++) dot(x, y, rgb, 0.5f - distance(x + 0.5f - cx, y + 0.5f - cy));
    }
};
static float round_box(float x, float y, float hw, float hh, float r) {
    float dx = fabsf(x) - hw + r, dy = fabsf(y) - hh + r;
    return hypotf(fmaxf(dx, 0), fmaxf(dy, 0)) + fminf(fmaxf(dx, dy), 0) - r;
}
enum { EDGE = 0x4C5150, FACE = 0xFAFAF7, SIDE = 0xB4BBBA, INKY = 0x3A3E3D, PRESS = 0xD3202A };

struct Label { std::vector<u8> a; int w = 0, h = 0; };
static Label label(const std::string& s, int size) {  // white on black, only as big as the letters
    Label l;
    HDC dc = CreateCompatibleDC(0);
    HFONT f = CreateFontA(-size, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
    HGDIOBJ f0 = SelectObject(dc, f);
    SIZE z = {};
    GetTextExtentPoint32A(dc, s.c_str(), (int)s.size(), &z);
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), z.cx + 4, -(z.cy + 4), 1, 32}};
    u32* bits = 0;
    HBITMAP b = CreateDIBSection(dc, &bi, 0, (void**)&bits, 0, 0);
    if (b) {
        HGDIOBJ b0 = SelectObject(dc, b);
        SetTextColor(dc, 0xFFFFFF);
        SetBkMode(dc, TRANSPARENT);
        TextOutA(dc, 2, 2, s.c_str(), (int)s.size());
        GdiFlush();
        int W = z.cx + 4, H = z.cy + 4, x0 = W, x1 = 0, y0 = H, y1 = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (bits[y * W + x] & 0x80) { x0 = x < x0 ? x : x0; x1 = x >= x1 ? x + 1 : x1; y0 = y < y0 ? y : y0; y1 = y >= y1 ? y + 1 : y1; }
        if (x1 > x0) {
            l.w = x1 - x0; l.h = y1 - y0;
            for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) l.a.push_back((u8)bits[y * W + x]);
        }
        SelectObject(dc, b0);
        DeleteObject(b);
    }
    SelectObject(dc, f0);
    DeleteObject(f);
    DeleteDC(dc);
    return l;
}

static void draw_mouse(Canvas& c, int key, float cx, float cy, float s) {
    float hw = s * 0.36f, hh = s * 0.5f, line = fmaxf(1.5f, s * 0.045f), split = -hh * 0.12f;
    auto body = [&](float x, float y) { return round_box(x, y, hw, hh, hw * 0.95f); };
    c.shape(cx, cy, hw, hh, EDGE, body);
    c.shape(cx, cy, hw, hh, FACE, [&](float x, float y) { return body(x, y) + line; });
    int side = key == VK_LBUTTON ? -1 : key == VK_RBUTTON ? 1 : 0;
    if (side) c.shape(cx, cy, hw, hh, PRESS, [&](float x, float y) { return fmaxf(body(x, y) + line, fmaxf(y - split, -x * side)); });
    c.shape(cx, cy, hw, hh, EDGE, [&](float x, float y) { return fmaxf(body(x, y), fminf(fabsf(y - split), y < split ? fabsf(x) : 1e9f) - line * 0.5f); });
    bool thumb = key == VK_XBUTTON1 || key == VK_XBUTTON2;
    float wx = thumb ? -hw : 0, wy = thumb ? hh * (key == VK_XBUTTON1 ? 0.3f : 0.02f) : -hh * 0.52f, ww = s * 0.075f, wh = s * 0.12f;
    c.shape(cx + wx, cy + wy, ww, wh, EDGE, [&](float x, float y) { return round_box(x, y, ww, wh, ww); });
    c.shape(cx + wx, cy + wy, ww, wh, key == VK_MBUTTON || thumb ? PRESS : SIDE, [&](float x, float y) { return round_box(x, y, ww, wh, ww) + line * 0.6f; });
}
static void draw_key(Canvas& c, int key, float cx, float cy, float s, float room) {
    if (key && key <= VK_XBUTTON2 && key != VK_CANCEL) return draw_mouse(c, key, cx, cy, s);
    bool arrow = key >= VK_LEFT && key <= VK_DOWN;
    Label l;
    float hw = s * 0.48f, hh = s * 0.46f, line = fmaxf(1.5f, s * 0.05f), lip = s * 0.09f;
    if (!arrow) {
        std::string name = key_name(key, true);
        int size = (int)(s * (name.size() > 1 ? 0.46f : 0.62f));
        l = label(name, size);
        float most = room - s * 0.3f;
        if (l.w > most) l = label(name, (int)(size * most / l.w));
        hw = fminf(fmaxf(hw, l.w / 2.0f + s * 0.17f), room / 2);
    }
    c.shape(cx, cy, hw, hh, EDGE, [&](float x, float y) { return round_box(x, y, hw, hh, s * 0.17f); });
    c.shape(cx, cy, hw, hh, SIDE, [&](float x, float y) { return round_box(x, y, hw - line, hh - line, s * 0.13f); });
    c.shape(cx, cy - lip / 2, hw, hh, FACE, [&](float x, float y) { return round_box(x, y, hw - line, hh - line - lip / 2, s * 0.13f); });
    cy -= lip / 2;
    if (arrow) {
        static const float D[4][2] = {{-1, 0}, {0, -1}, {1, 0}, {0, 1}};  // left, up, right, down
        const float* d = D[key - VK_LEFT];
        c.shape(cx, cy, s / 2, s / 2, INKY, [&](float x, float y) {
            float along = x * d[0] + y * d[1], across = fabsf(x * d[1]) + fabsf(y * d[0]), t = s * 0.2f;
            return fmaxf(-along - t * 0.7f, (across + along - t) * 0.7071f);
        });
    }
    for (int y = 0; y < l.h; y++) for (int x = 0; x < l.w; x++) c.dot((int)(cx - l.w / 2.0f + 0.5f) + x, (int)(cy - l.h / 2.0f + 0.5f) + y, INKY, l.a[y * l.w + x] / 255.0f);
}

// "Wave it!": the key that does it, with marks of shaking on both sides.
static void draw_wave(Canvas& c, float cx, float cy, float s) {
    draw_key(c, key_of('R'), cx, cy, s * 0.5f, s * 0.56f);
    for (int side = -1; side <= 1; side += 2)
        for (int ring = 0; ring < 2; ring++) {
            float r = s * (0.335f + ring * 0.095f), thick = s * 0.024f, half = ring ? 0.62f : 0.5f;  // a piece of a circle around the key, with round ends
            auto arc = [&](float x, float y) {
                float a = atan2f(y, x * side);
                a = a > half ? half : a < -half ? -half : a;
                return hypotf(x - side * r * cosf(a), y - r * sinf(a)) - thick;
            };
            c.shape(cx, cy, s / 2, s / 2, EDGE, [&](float x, float y) { return arc(x, y) - s * 0.014f; });
            c.shape(cx, cy, s / 2, s / 2, PRESS, arc);
        }
}

// The picture with keys in place of Wii buttons, four times as large, or null if it has none.
ID3D11ShaderResourceView* prompt_art(u64 hash, u32 w, u32 h, u32 format, const std::vector<u32>& in) {
    const char* p = 0;
    for (auto& a : ART) if (a.hash == hash) p = a.boxes;
    if (!p) return 0;
    bool wave = *p == 'W';
    std::vector<u32> px = wave ? std::vector<u32>(512 * 512) : hd_enlarge(hd_enlarge(in, w, h), w * 2, h * 2);
    Canvas c = {px, wave ? 512 : (int)w * 4, wave ? 512 : (int)h * 4, format <= 3};
    if (wave) { draw_wave(c, 256, 256, 500); p = ""; }
    char what;
    int x, y, bw, bh, size, used;
    for (; sscanf(p, " %c %d %d %d %d %d%n", &what, &x, &y, &bw, &bh, &size, &used) == 6; p += used) {
        for (int j = y * 4; j < (y + bh) * 4 && j < c.h; j++) for (int i = x * 4; i < (x + bw) * 4 && i < c.w; i++) px[j * c.w + i] = 0;
        float cx = (x + bw / 2.0f) * 4, cy = (y + bh / 2.0f) * 4, s = size * 4.0f, k = s / 3;
        if (what == 'D' || what == 'S') {  // four keys as they lie on the keyboard
            const char* four = what == 'D' ? "uldr" : "wase";
            for (int i = 0; i < 4; i++) draw_key(c, key_of(four[i]), cx + (i ? (i - 2) * k : 0), cy + (i ? k / 2 : -k / 2), k, k);
        } else draw_key(c, key_of(what), cx, cy, s, bw * 4.0f - 4);
    }
    D3D11_TEXTURE2D_DESC d = {(UINT)c.w, (UINT)c.h, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA sub = {px.data(), (UINT)c.w * 4};
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* v;
    HR(dev->CreateTexture2D(&d, &sub, &t));
    HR(dev->CreateShaderResourceView(t, 0, &v));
    t->Release();
    return v;
}
