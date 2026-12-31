// Better textures, prepared by worker threads while the game goes on: a picture from the player's texture pack if there is one,
// otherwise the original enlarged along its edges. Can also write the originals out, so that other tools can work on them.
#include "gfx.h"
#include <wincodec.h>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

typedef std::vector<u32> Px;
static std::string g_dir;
static std::mutex g_lock;
static std::condition_variable g_wake;
static std::deque<HdJob> g_jobs;
static std::vector<HdResult> g_ready;

static u32 tone(u32 c) { return (((c & 255) * 77 + (c >> 8 & 255) * 151 + (c >> 16 & 255) * 28) >> 8) + (c >> 25); }  // colour and transparency both count as edges

// Twice the size. New pixels are interpolated along the direction in which the picture changes least, so edges stay sharp and free
// of steps (directional cubic convolution).
static Px enlarge(const Px& in, int w, int h, bool wrap_x, bool wrap_y) {
    int W = w * 2, H = h * 2;
    Px out(W * H);
    std::vector<int> t(W * H);
    auto X = [&](int x) { return wrap_x ? (x + W * 4) % W : x < 0 ? x & 1 : x >= W ? W - 2 + (x & 1) : x; };
    auto Y = [&](int y) { return wrap_y ? (y + H * 4) % H : y < 0 ? y & 1 : y >= H ? H - 2 + (y & 1) : y; };
    auto at = [&](int x, int y) { return Y(y) * W + X(x); };
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { out[y * 2 * W + x * 2] = in[y * w + x]; t[y * 2 * W + x * 2] = tone(in[y * w + x]); }
    auto cubic = [&](int a, int b, int c, int d) {  // b and c are the near ones
        u32 r = 0;
        for (int s = 0; s < 32; s += 8) {
            int v = (9 * ((int)(out[b] >> s & 255) + (int)(out[c] >> s & 255)) - (int)(out[a] >> s & 255) - (int)(out[d] >> s & 255) + 8) >> 4;
            r |= (u32)(v < 0 ? 0 : v > 255 ? 255 : v) << s;
        }
        return r;
    };
    auto choose = [&](int g1, int g2, u32 p1, u32 p2) {  // change along direction 1 and 2, what each would give
        // Only a clear edge gets a direction of its own; on rough ground that would draw little worms.
        if (g1 + 24 > (g2 + 24) * 2) return p2;
        if (g2 + 24 > (g1 + 24) * 2) return p1;
        float a = 1.0f / ((g1 + 24.0f) * (g1 + 24.0f)), b = 1.0f / ((g2 + 24.0f) * (g2 + 24.0f)), k = a / (a + b);
        u32 r = 0;
        for (int s = 0; s < 32; s += 8) r |= (u32)((p1 >> s & 255) * k + (p2 >> s & 255) * (1 - k) + 0.5f) << s;
        return r;
    };
    for (int y = 1; y < H; y += 2)
        for (int x = 1; x < W; x += 2) {
            int g1 = 0, g2 = 0;
            for (int j = -3; j <= 1; j += 2)
                for (int i = -3; i <= 1; i += 2) {
                    g1 += abs(t[at(x + i + 2, y + j)] - t[at(x + i, y + j + 2)]);
                    g2 += abs(t[at(x + i, y + j)] - t[at(x + i + 2, y + j + 2)]);
                }
            u32 p1 = cubic(at(x + 3, y - 3), at(x + 1, y - 1), at(x - 1, y + 1), at(x - 3, y + 3));
            u32 p2 = cubic(at(x - 3, y - 3), at(x - 1, y - 1), at(x + 1, y + 1), at(x + 3, y + 3));
            out[y * W + x] = choose(g1, g2, p1, p2);
        }
    for (int y = 1; y < H; y += 2) for (int x = 1; x < W; x += 2) t[y * W + x] = tone(out[y * W + x]);
    for (int y = 0; y < H; y++)
        for (int x = 1 - (y & 1); x < W; x += 2) {
            int g1 = abs(t[at(x - 1, y)] - t[at(x + 1, y)]) * 2, g2 = abs(t[at(x, y - 1)] - t[at(x, y + 1)]) * 2;
            for (int j = -1; j <= 1; j += 2) {
                g1 += abs(t[at(x - 2, y + j)] - t[at(x, y + j)]) + abs(t[at(x, y + j)] - t[at(x + 2, y + j)]);
                g2 += abs(t[at(x + j, y - 2)] - t[at(x + j, y)]) + abs(t[at(x + j, y)] - t[at(x + j, y + 2)]);
            }
            out[y * W + x] = choose(g1, g2, cubic(at(x - 3, y), at(x - 1, y), at(x + 1, y), at(x + 3, y)), cubic(at(x, y - 3), at(x, y - 1), at(x, y + 1), at(x, y + 3)));
        }
    return out;
}

std::vector<u32> hd_enlarge(const std::vector<u32>& px, int w, int h) { return enlarge(px, w, h, false, false); }

// Sharpens without going past the neighbours, and gives rough surfaces the fine grain that the small original could not hold.
static void refine(Px& p, int w, int h, bool grain) {
    Px in = p;
    auto at = [&](int x, int y) { return in[(y + h) % h * w + (x + w) % w]; };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 c = at(x, y), n[8] = {at(x - 1, y), at(x + 1, y), at(x, y - 1), at(x, y + 1), at(x - 2, y), at(x + 2, y), at(x, y - 2), at(x, y + 2)};
            int lo = tone(c), hi = lo;
            for (u32 v : n) { int k = tone(v); lo = k < lo ? k : lo; hi = k > hi ? k : hi; }
            u32 rnd = (u32)(x * 374761393 + y * 668265263);
            rnd = (rnd ^ rnd >> 13) * 1274126177;
            int noise = grain ? ((int)((rnd ^ rnd >> 16) & 255) - 128) * (hi - lo > 40 ? 40 : hi - lo) / 640 : 0;
            u32 r = c & 0xFF000000;
            for (int s = 0; s < 24; s += 8) {
                int v = c >> s & 255, sum = 0, a = v, b = v;
                for (int i = 0; i < 8; i++) { int k = n[i] >> s & 255; if (i < 4) sum += k; a = k < a ? k : a; b = k > b ? k : b; }
                int o = v + (v * 4 - sum) * 3 / 8;
                o = (o < a ? a : o > b ? b : o) + noise;
                r |= (u32)(o < 0 ? 0 : o > 255 ? 255 : o) << s;
            }
            p[y * w + x] = r;
        }
}

static ID3D11ShaderResourceView* upload(const Px& top, u32 w, u32 h) {
    std::vector<Px> level(1, top);
    u32 lw = w, lh = h;
    while (lw > 1 || lh > 1) {
        u32 nw = lw > 1 ? lw / 2 : 1, nh = lh > 1 ? lh / 2 : 1, dx = lw > 1, dy = lh > 1;
        const Px& a = level.back();
        Px b(nw * nh);
        for (u32 y = 0; y < nh; y++)
            for (u32 x = 0; x < nw; x++) {
                u32 q[4] = {a[y * (1 + dy) * lw + x * (1 + dx)], a[y * (1 + dy) * lw + x * (1 + dx) + dx], a[(y * (1 + dy) + dy) * lw + x * (1 + dx)], a[(y * (1 + dy) + dy) * lw + x * (1 + dx) + dx]}, r = 0;
                for (int s = 0; s < 32; s += 8) r |= ((q[0] >> s & 255) + (q[1] >> s & 255) + (q[2] >> s & 255) + (q[3] >> s & 255) + 2) / 4 << s;
                b[y * nw + x] = r;
            }
        level.push_back(std::move(b));
        lw = nw;
        lh = nh;
    }
    std::vector<D3D11_SUBRESOURCE_DATA> sub(level.size());
    for (size_t i = 0; i < level.size(); i++) sub[i] = {level[i].data(), (w >> i ? w >> i : 1) * 4};
    D3D11_TEXTURE2D_DESC d = {w, h, (UINT)level.size(), 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D* t;
    ID3D11ShaderResourceView* v = 0;
    if (FAILED(dev->CreateTexture2D(&d, sub.data(), &t))) return 0;  // out of video memory: the original stays
    if (FAILED(dev->CreateShaderResourceView(t, 0, &v))) v = 0;
    t->Release();
    return v;
}

static std::wstring wide(const std::string& s) {
    std::wstring w(s.size() + 1, 0);
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, &w[0], (int)w.size());
    w.resize(wcslen(w.c_str()));
    return w;
}

static bool load(IWICImagingFactory* f, const std::string& path, Px& px, u32& w, u32& h) {
    IWICBitmapDecoder* d = 0;
    IWICBitmapFrameDecode* fr = 0;
    IWICFormatConverter* c = 0;
    bool ok = GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES && SUCCEEDED(f->CreateDecoderFromFilename(wide(path).c_str(), 0, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d)) &&
              SUCCEEDED(d->GetFrame(0, &fr)) && SUCCEEDED(f->CreateFormatConverter(&c)) &&
              SUCCEEDED(c->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, 0, 0, WICBitmapPaletteTypeCustom)) && SUCCEEDED(c->GetSize(&w, &h)) && w && h && w <= 8192 && h <= 8192;
    if (ok) {
        px.resize((size_t)w * h);
        ok = SUCCEEDED(c->CopyPixels(0, w * 4, w * h * 4, (BYTE*)px.data()));
    }
    rel(c); rel(fr); rel(d);
    return ok;
}

static void save(IWICImagingFactory* f, const std::string& path, const Px& px, u32 w, u32 h) {
    if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    IWICStream* s = 0;
    IWICBitmapEncoder* e = 0;
    IWICBitmapFrameEncode* fr = 0;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    Px bgra(px);
    for (u32& c : bgra) c = (c & 0xFF00FF00) | (c >> 16 & 255) | (c & 255) << 16;
    bool ok = SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(wide(path).c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, 0, &e)) && SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache)) && SUCCEEDED(e->CreateNewFrame(&fr, 0)) &&
              SUCCEEDED(fr->Initialize(0)) && SUCCEEDED(fr->SetSize(w, h)) && SUCCEEDED(fr->SetPixelFormat(&fmt)) && SUCCEEDED(fr->WritePixels(h, w * 4, w * h * 4, (BYTE*)bgra.data())) &&
              SUCCEEDED(fr->Commit()) && SUCCEEDED(e->Commit());
    if (!ok) logf("could not write %s\n", path.c_str());
    rel(fr); rel(e); rel(s);
}

static void worker() {
    CoInitializeEx(0, COINIT_MULTITHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    IWICImagingFactory* f = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) f = 0;
    for (;;) {
        HdJob j;
        {
            std::unique_lock<std::mutex> lk(g_lock);
            g_wake.wait(lk, [] { return !g_jobs.empty(); });
            j = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        char name[32];
        sprintf(name, "%016llX.png", j.name);
        if (f && g_set.tex_dump) save(f, g_dir + "\\original\\" + name, j.px, j.w, j.h);
        if (!g_set.tex_hd) continue;
        Px px;
        u32 w = 0, h = 0;
        if (!f || !load(f, g_dir + "\\hd\\" + name, px, w, h)) {
            px = std::move(j.px);
            w = j.w;
            h = j.h;
            for (int n = 0; n < 2 && w * h <= 256 * 256 && w <= 1024 && h <= 1024; n++) {
                px = enlarge(px, w, h, j.wrap_x, j.wrap_y);
                w *= 2;
                h *= 2;
                refine(px, w, h, j.mips);
            }
        }
        if (ID3D11ShaderResourceView* v = upload(px, w, h)) {
            std::lock_guard<std::mutex> lk(g_lock);
            g_ready.push_back({j.key, j.name, v});
        }
    }
}

void hd_init(const std::string& dir) {
    g_dir = dir;
    if (g_set.tex_dump) { CreateDirectoryA(dir.c_str(), 0); CreateDirectoryA((dir + "\\original").c_str(), 0); }
    if (g_set.tex_hd || g_set.tex_dump) for (int i = 0; i < 3; i++) std::thread(worker).detach();
}
void hd_request(HdJob&& j) {
    { std::lock_guard<std::mutex> lk(g_lock); g_jobs.push_back(std::move(j)); }
    g_wake.notify_one();
}
std::vector<HdResult> hd_ready() {
    std::lock_guard<std::mutex> lk(g_lock);
    std::vector<HdResult> r;
    r.swap(g_ready);
    return r;
}
