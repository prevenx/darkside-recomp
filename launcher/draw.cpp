#include "draw.h"
#include <algorithm>
#include <map>
#include <math.h>
#include <tuple>

float u = 1;
int g_w = 1280, g_h = 720;
static ID2D1Factory* d2d;
static IDWriteFactory* dw;
static IWICImagingFactory* wic;
static ID2D1RenderTarget* rt;
static ID2D1HwndRenderTarget* win;
static IWICBitmap* sheet;
static ID2D1SolidColorBrush* brush;
static std::vector<Image*> on_card;
static const wchar_t* face_name[4];
template <class T> static void drop(T*& p) { if (p) p->Release(); p = 0; }

bool draw_init() {
    // From the system folder only: a d3d11.dll next to the launcher belongs to the game (see dxvk() in ui.cpp).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE a = LoadLibraryW(L"d2d1.dll"), b = LoadLibraryW(L"dwrite.dll");
    typedef HRESULT(WINAPI * MakeD2D)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    typedef HRESULT(WINAPI * MakeDW)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
    MakeD2D m = a ? (MakeD2D)(void*)GetProcAddress(a, "D2D1CreateFactory") : 0;
    MakeDW n = b ? (MakeDW)(void*)GetProcAddress(b, "DWriteCreateFactory") : 0;
    if (!m || !n || FAILED(m(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), 0, (void**)&d2d)) || FAILED(n(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw)) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    static const wchar_t* const names[4][7] = {{L"Segoe UI", L"Noto Sans", L"Open Sans", L"DejaVu Sans", L"Liberation Sans", L"Arial", L"Tahoma"}, {L"Segoe UI", L"Noto Sans", L"Open Sans", L"DejaVu Sans", L"Liberation Sans", L"Arial", L"Tahoma"},
        {L"Palatino Linotype", L"Book Antiqua", L"Liberation Serif", L"Times New Roman", L"Noto Serif", L"DejaVu Serif", L"Georgia"}, {L"Consolas", L"Noto Sans Mono", L"Liberation Mono", L"DejaVu Sans Mono", L"Courier New", L"Lucida Console", L"Tahoma"}};
    IDWriteFontCollection* c;
    if (FAILED(dw->GetSystemFontCollection(&c, FALSE))) return false;
    for (int f = 0; f < 4; f++) {
        face_name[f] = names[f][6];
        for (const wchar_t* n2 : names[f]) { UINT32 i; BOOL is = FALSE; if (SUCCEEDED(c->FindFamilyName(n2, &i, &is)) && is) { face_name[f] = n2; break; } }
    }
    c->Release();
    return true;
}
static bool ready() { return rt && SUCCEEDED(brush ? S_OK : rt->CreateSolidColorBrush(D2D1::ColorF(0, 0), &brush)); }
void draw_drop() {
    for (Image* i : on_card) drop(i->bmp);
    on_card.clear();
    drop(brush);
    drop(rt);
    win = 0;
}
bool draw_begin(HWND w) {
    RECT r;
    GetClientRect(w, &r);
    g_w = r.right;
    g_h = r.bottom;
    if (g_w <= 0 || g_h <= 0) return false;
    if (!win) {
        D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        if (FAILED(d2d->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(w, D2D1::SizeU(g_w, g_h)), &win))) return false;
        rt = win;
    } else if (win->GetPixelSize().width != (UINT)g_w || win->GetPixelSize().height != (UINT)g_h) { if (FAILED(win->Resize(D2D1::SizeU(g_w, g_h)))) { draw_drop(); return false; } }
    if (!ready()) return false;
    rt->BeginDraw();
    return true;
}
bool draw_begin_offscreen(int w, int h) {
    if (!rt) {
        if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &sheet)) || FAILED(d2d->CreateWicBitmapRenderTarget(sheet, D2D1::RenderTargetProperties(), &rt))) return false;
        g_w = w;
        g_h = h;
    }
    if (!ready()) return false;
    rt->BeginDraw();
    return true;
}
bool draw_end() {
    HRESULT h = rt->EndDraw();
    if (FAILED(h)) draw_drop();
    return SUCCEEDED(h);
}
bool draw_save(const std::wstring& file) {
    IWICStream* s = 0;
    IWICBitmapEncoder* e = 0;
    IWICBitmapFrameEncode* f = 0;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    bool ok = SUCCEEDED(wic->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) && SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, 0, &e)) &&
              SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache)) && SUCCEEDED(e->CreateNewFrame(&f, 0)) && SUCCEEDED(f->Initialize(0)) && SUCCEEDED(f->SetSize(g_w, g_h)) && SUCCEEDED(f->SetPixelFormat(&fmt)) &&
              SUCCEEDED(f->WriteSource(sheet, 0)) && SUCCEEDED(f->Commit()) && SUCCEEDED(e->Commit());
    drop(f); drop(e); drop(s);
    return ok;
}

static D2D1_RECT_F px(Box b) { return D2D1::RectF(b.x * u, b.y * u, (b.x + b.w) * u, (b.y + b.h) * u); }
static ID2D1Brush* with(Color c) { brush->SetColor(D2D1::ColorF(c.r, c.g, c.b, c.a)); return brush; }
static ID2D1Bitmap* card(Image& i) {
    if (!i.bmp && SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(i.w, i.h), i.px.data(), i.w * 4, D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &i.bmp))) on_card.push_back(&i);
    return i.bmp;
}
// Round things and gradients are made from small pictures, because Wine's Direct2D draws them jagged or with the wrong transparency.
static Color plain(Color c) { auto q = [](float v) { return floorf(v * 63 + 0.5f) / 63; }; return {q(c.r), q(c.g), q(c.b), c.a}; }  // few enough colors to keep a disc of each
static void mask(D2D1_RECT_F to, Color c, D2D1_RECT_F from) {  // a piece of a disc of this color
    static std::map<u32, Image> all;
    if (all.size() > 600) {
        for (auto& e : all) { drop(e.second.bmp); on_card.erase(std::remove(on_card.begin(), on_card.end(), &e.second), on_card.end()); }
        all.clear();
    }
    u32 r = (u32)(c.r * 255 + 0.5f), g = (u32)(c.g * 255 + 0.5f), b = (u32)(c.b * 255 + 0.5f);
    Image& i = all[r << 16 | g << 8 | b];
    if (i.px.empty()) {
        i.w = i.h = 128;
        for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) {
            float v = 60.5f - hypotf(x - 63.5f, y - 63.5f);
            u32 al = (u32)(255 * (v < 0 ? 0 : v > 1 ? 1 : v));
            i.px.push_back(al << 24 | r * al / 255 << 16 | g * al / 255 << 8 | b * al / 255);
        }
    }
    if (ID2D1Bitmap* p = card(i)) rt->DrawBitmap(p, to, c.a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, from);
}
static const float RIM = 128 / 2 - 60.0f;  // empty border of the disc picture
void dot(float x, float y, float r, Color c) {
    if (c.a <= 0) return;
    c = plain(c);
    float q = r * u * 64 / 60;
    x *= u; y *= u;
    mask(D2D1::RectF(x - q, y - q, x + q, y + q), c, D2D1::RectF(0, 0, 128, 128));
}
void fill(Box b, Color c, float r) {
    if (c.a <= 0 || b.w <= 0 || b.h <= 0) return;
    if (r <= 0) { rt->FillRectangle(px(b), with(c)); return; }
    c = plain(c);
    D2D1_RECT_F p = px(b);  // on whole pixels, so that the pieces neither overlap nor leave gaps
    p = D2D1::RectF(floorf(p.left + 0.5f), floorf(p.top + 0.5f), floorf(p.right + 0.5f), floorf(p.bottom + 0.5f));
    float q = floorf(fminf(r * u, fminf(p.right - p.left, p.bottom - p.top) / 2));
    if (q < 1) { rt->FillRectangle(p, with(c)); return; }
    for (int i = 0; i < 4; i++) {
        float x = i & 1 ? p.right - q : p.left, y = i & 2 ? p.bottom - q : p.top, sx = i & 1 ? 64 : RIM, sy = i & 2 ? 64 : RIM;
        mask(D2D1::RectF(x, y, x + q, y + q), c, D2D1::RectF(sx, sy, sx + 60, sy + 60));
    }
    with(c);
    rt->FillRectangle(D2D1::RectF(p.left + q, p.top, p.right - q, p.bottom), brush);
    rt->FillRectangle(D2D1::RectF(p.left, p.top + q, p.left + q, p.bottom - q), brush);
    rt->FillRectangle(D2D1::RectF(p.right - q, p.top + q, p.right, p.bottom - q), brush);
}
void frame(Box b, Color c, float width, float r) {
    if (c.a <= 0) return;
    b = {b.x + width / 2, b.y + width / 2, b.w - width, b.h - width};
    if (r > 0) rt->DrawRoundedRectangle(D2D1::RoundedRect(px(b), r * u, r * u), with(c), width * u); else rt->DrawRectangle(px(b), with(c), width * u);
}
void line(float x0, float y0, float x1, float y1, Color c, float width) { if (c.a > 0) rt->DrawLine(D2D1::Point2F(x0 * u, y0 * u), D2D1::Point2F(x1 * u, y1 * u), with(c), width * u); }
void ring(float x, float y, float r, Color c, float width) { if (c.a > 0) rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x * u, y * u), r * u, r * u), with(c), width * u); }
// A ramp between two colors: along x, or from the middle outwards. The stronger opacity is left to the drawing, so that a glow that
// swells and fades uses one picture.
static Image& ramp(Color a, Color b, bool round) {
    static std::map<std::tuple<u32, u32, u32, u32, bool>, Image> all;
    auto pack = [](Color c) { return (u32)(c.r * 255 + 0.5f) << 16 | (u32)(c.g * 255 + 0.5f) << 8 | (u32)(c.b * 255 + 0.5f); };
    Image& i = all[std::make_tuple(pack(a), pack(b), (u32)(a.a * 255 + 0.5f), (u32)(b.a * 255 + 0.5f), round)];
    if (!i.px.empty()) return i;
    i.w = round ? 192 : 256;
    i.h = round ? 192 : 1;
    for (UINT y = 0; y < i.h; y++) for (UINT x = 0; x < i.w; x++) {
        float t = round ? fminf(1, hypotf(x - 95.5f, y - 95.5f) / 95) : x / 255.0f;
        Color c = mix(a, b, t);
        // a little noise against visible steps in dark ramps
        u32 n = (x * 374761393u + y * 668265263u) * 1274126177u;
        auto q = [&](float v) { float e = v * 255 + (n >> 24) / 256.0f; return (u32)(v <= 0 ? 0 : e > 255 ? 255 : e); };
        u32 al = q(c.a), m[3] = {q(c.b * c.a), q(c.g * c.a), q(c.r * c.a)};
        for (u32& v : m) v = v < al ? v : al;
        i.px.push_back(al << 24 | m[2] << 16 | m[1] << 8 | m[0]);
    }
    return i;
}
void gradient(Box b, Color from, Color to, bool down) {
    float most = fmaxf(from.a, to.a);
    if (most <= 0 || b.w <= 0 || b.h <= 0) return;
    from.a /= most;
    to.a /= most;
    ID2D1Bitmap* p = card(ramp(from, to, false));
    if (!p) return;
    D2D1_RECT_F r = px(b), s = D2D1::RectF(0.5f, 0, 255.5f, 1);
    if (!down) { rt->DrawBitmap(p, r, most, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, s); return; }
    rt->SetTransform(D2D1::Matrix3x2F(0, 1, 1, 0, 0, 0));  // x and y swapped
    rt->DrawBitmap(p, D2D1::RectF(r.top, r.left, r.bottom, r.right), most, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, s);
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
}
void glow(float x, float y, float rx, float ry, Color middle, Color rim, Box over) {
    float most = fmaxf(middle.a, rim.a);
    if (most <= 0) return;
    Color outside = rim;
    middle.a /= most;
    rim.a /= most;
    ID2D1Bitmap* p = card(ramp(middle, rim, true));
    if (!p) return;
    D2D1_RECT_F o = px(over), r = D2D1::RectF(floorf((x - rx) * u), floorf((y - ry) * u), ceilf((x + rx) * u), ceilf((y + ry) * u));
    rt->PushAxisAlignedClip(o, D2D1_ANTIALIAS_MODE_ALIASED);
    rt->DrawBitmap(p, r, most, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, D2D1::RectF(0.5f, 0.5f, 191.5f, 191.5f));
    if (outside.a > 0) {
        with(outside);
        rt->FillRectangle(D2D1::RectF(o.left, o.top, o.right, r.top), brush);
        rt->FillRectangle(D2D1::RectF(o.left, r.bottom, o.right, o.bottom), brush);
        rt->FillRectangle(D2D1::RectF(o.left, r.top, r.left, r.bottom), brush);
        rt->FillRectangle(D2D1::RectF(r.right, r.top, o.right, r.bottom), brush);
    }
    rt->PopAxisAlignedClip();
}
void image(Image& i, Box to, float alpha, const Box* from) {
    if (i.px.empty() || alpha <= 0) return;
    if (!card(i)) return;
    D2D1_RECT_F s = from ? D2D1::RectF(from->x, from->y, from->x + from->w, from->y + from->h) : D2D1::RectF(0, 0, (float)i.w, (float)i.h);
    rt->DrawBitmap(i.bmp, px(to), alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, s);
}
void clip(Box b) { rt->PushAxisAlignedClip(px(b), D2D1_ANTIALIAS_MODE_ALIASED); }
void unclip() { rt->PopAxisAlignedClip(); }

static IDWriteTextFormat* format(int size, Align a, Face f, bool wrap) {
    static std::map<std::tuple<int, int, int, bool>, IDWriteTextFormat*> all;
    if (all.size() > 300) { for (auto& e : all) drop(e.second); all.clear(); }  // sizes from dragging the window's edge
    IDWriteTextFormat*& t = all[std::make_tuple(size, (int)a, (int)f, wrap)];
    if (!t && SUCCEEDED(dw->CreateTextFormat(face_name[f], 0, f == BOLD ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size / 4.0f, L"en-us", &t))) {
        t->SetTextAlignment(a == LEFT ? DWRITE_TEXT_ALIGNMENT_LEADING : a == CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING);
        t->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        t->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    return t;
}
static IDWriteTextLayout* layout(const std::string& s, float w, float h, float size, Align a, Face f, bool wrap) {
    IDWriteTextFormat* t = format((int)(size * u * 4 + 0.5f), a, f, wrap);
    IDWriteTextLayout* l = 0;
    std::wstring ws = wide(s);
    if (t) dw->CreateTextLayout(ws.c_str(), (UINT32)ws.size(), t, fmaxf(1, w * u), fmaxf(1, h * u), &l);
    return l;
}
float text(const std::string& s, Box b, float size, Color c, Align a, Face f, bool wrap) {
    if (s.empty()) return 0;
    if (!wrap) { float w = text_width(s, size, f); if (w > b.w && b.w > 0) size *= fmaxf(0.6f, b.w / w); }  // never cut off
    IDWriteTextLayout* l = layout(s, b.w, b.h, size, a, f, wrap);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    if (c.a > 0) rt->DrawTextLayout(D2D1::Point2F(floorf(b.x * u + 0.5f), floorf(b.y * u + 0.5f)), l, with(c), D2D1_DRAW_TEXT_OPTIONS_NONE);
    l->Release();
    return m.height / u;
}
float text_width(const std::string& s, float size, Face f) {
    static std::map<std::tuple<std::string, int, int>, float> known;
    if (known.size() > 4000) known.clear();
    auto k = std::make_tuple(s, (int)(size * u * 4 + 0.5f), (int)f);
    auto i = known.find(k);
    if (i != known.end()) return i->second / u;
    IDWriteTextLayout* l = layout(s, 20000, 200, size, LEFT, f, false);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    l->Release();
    known[k] = m.widthIncludingTrailingWhitespace;
    return m.widthIncludingTrailingWhitespace / u;
}
float text_height(const std::string& s, float width, float size, Face f) {
    IDWriteTextLayout* l = layout(s, width, 20000, size, LEFT, f, true);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    l->Release();
    return m.height / u;
}

static Image decode(IWICBitmapDecoder* d) {
    Image i;
    IWICBitmapFrameDecode* f = 0;
    IWICFormatConverter* c = 0;
    if (d && SUCCEEDED(d->GetFrame(0, &f)) && SUCCEEDED(wic->CreateFormatConverter(&c)) && SUCCEEDED(c->Initialize(f, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, 0, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(c->GetSize(&i.w, &i.h)) && i.w && i.h && i.w <= 8192 && i.h <= 8192) {
        i.px.resize((size_t)i.w * i.h);
        if (FAILED(c->CopyPixels(0, i.w * 4, i.w * i.h * 4, (BYTE*)i.px.data()))) i.px.clear();
    }
    drop(c); drop(f); drop(d);
    return i;
}
Image load_image(const void* data, size_t n) {
    IWICStream* s = 0;
    IWICBitmapDecoder* d = 0;
    if (SUCCEEDED(wic->CreateStream(&s)) && SUCCEEDED(s->InitializeFromMemory((BYTE*)data, (DWORD)n))) wic->CreateDecoderFromStream(s, 0, WICDecodeMetadataCacheOnDemand, &d);
    Image i = decode(d);
    drop(s);
    return i;
}
Image load_image(const std::wstring& file) {
    IWICBitmapDecoder* d = 0;
    if (exists(file)) wic->CreateDecoderFromFilename(file.c_str(), 0, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d);
    return decode(d);
}
