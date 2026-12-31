// Upscaling: a smaller picture of the scene, and what its points did since the picture before, become a large one.
// The structures below describe the memory layout of the libraries' public interfaces.
#include "upscale.h"
#include <math.h>

UpWork g_up;
static std::string folder() { return g_root + "\\upscalers\\"; }
static HMODULE open_dll(const char* name) {
    HMODULE m = LoadLibraryExA((folder() + name).c_str(), 0, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) logf("upscaling: upscalers\\%s cannot be loaded (code %u)\n", name, (u32)GetLastError());
    return m;
}
template <class F> static bool take(HMODULE m, F& f, const char* name) {
    f = (F)GetProcAddress(m, name);
    if (!f) logf("upscaling: %s is missing\n", name);
    return f != 0;
}

// ---------------------------------------------------------------- DirectX 12
void wait_12() {
    HR(g_12.queue->Signal(g_12.fence, ++g_12.passed));
    HR(g_12.fence->SetEventOnCompletion(g_12.passed, g_12.idle));
    WaitForSingleObject(g_12.idle, INFINITE);
}
void make_shared(Shared& s, int w, int h, DXGI_FORMAT f, D3D12_RESOURCE_STATES rest) {
    if (s.r) { rel(s.t.srv); rel(s.t.rtv); rel(s.t.tex); s.t = {}; ctx->Flush(); wait_12(); rel(s.r); s.r = 0; }
    D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC d = {D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, (UINT64)w, (UINT)h, 1, 1, f, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
                             D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
    HR(g_12.dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, rest, 0, __uuidof(ID3D12Resource), (void**)&s.r));
    D3D11_RESOURCE_FLAGS use = {D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
    HR(g_12.on->CreateWrappedResource(s.r, &use, rest, rest, __uuidof(ID3D11Texture2D), (void**)&s.t.tex));
    HR(dev->CreateRenderTargetView(s.t.tex, 0, &s.t.rtv));
    HR(dev->CreateShaderResourceView(s.t.tex, 0, &s.t.srv));
    s.t.w = w;
    s.t.h = h;
}
void lend(Shared& s) { ID3D11Resource* r = s.t.tex; g_12.on->AcquireWrappedResources(&r, 1); }
void give_back(Shared& s) { ID3D11Resource* r = s.t.tex; g_12.on->ReleaseWrappedResources(&r, 1); }

// Commands of our own: a few lists in turn, each used again when the graphics card is through with it.
static struct { ID3D12CommandAllocator* a; UINT64 busy; } g_lists[6];
static ID3D12GraphicsCommandList* g_cmd;
static int g_list;
static ID3D12GraphicsCommandList* begin_12() {
    auto& l = g_lists[g_list = (g_list + 1) % 6];
    if (!l.a) HR(g_12.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&l.a));
    if (g_12.fence->GetCompletedValue() < l.busy) {
        HR(g_12.fence->SetEventOnCompletion(l.busy, g_12.idle));
        WaitForSingleObject(g_12.idle, INFINITE);
    }
    HR(l.a->Reset());
    if (g_cmd) HR(g_cmd->Reset(l.a, 0));
    else HR(g_12.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, l.a, 0, __uuidof(ID3D12GraphicsCommandList), (void**)&g_cmd));
    return g_cmd;
}
static void end_12() {
    HR(g_cmd->Close());
    ID3D12CommandList* one = g_cmd;
    g_12.queue->ExecuteCommandLists(1, &one);
    HR(g_12.queue->Signal(g_12.fence, ++g_12.passed));
    g_lists[g_list].busy = g_12.passed;
}
static const D3D12_RESOURCE_STATES READ = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, WRITE = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

// ---------------------------------------------------------------- AMD FSR (interface of the FSR SDK 2.4, MIT licence)
struct FfxHead { u64 type; const void* next; };
struct FfxSize { u32 w, h; };
struct FfxTex { void* r; u32 type, format, w, h, depth, mips, flags, usage, state; };
struct FfxDevice { FfxHead head; ID3D12Device* dev; };
struct FfxUpCreate { FfxHead head; u32 flags; FfxSize render, out; void (*say)(u32, const wchar_t*); };
struct FfxUp {
    FfxHead head;
    void* cmd;
    FfxTex color, depth, motion, exposure, reactive, blended, out;
    float jitter[2], motion_scale[2];
    FfxSize render, size;
    bool sharpen;
    float sharpness, ms, exposure_before;
    bool reset;
    float near_, far_, fov, meters;
    u32 flags;
};
struct FfxVersion { FfxHead head; u64 id; const char* name; };
struct FfxVersions { FfxHead head; u64 what; void* dev; u64 *n, *ids; const char** names; };
struct FfxChoice { FfxHead head; u64 id; };
static struct {
    u32 (*create)(void**, FfxHead*, const void*);
    u32 (*destroy)(void**, const void*);
    u32 (*configure)(void**, const FfxHead*);
    u32 (*query)(void**, FfxHead*);
    u32 (*dispatch)(void**, const FfxHead*);
} ffx;
static void ffx_say(u32 type, const wchar_t* m) { logf("FSR %s: %ls\n", type ? "warning" : "error", m); }
static bool ffx_open() {
    static int state;
    if (!state) {
        HMODULE m = open_dll("amd_fidelityfx_loader_dx12.dll");
        state = m && take(m, ffx.create, "ffxCreateContext") && take(m, ffx.destroy, "ffxDestroyContext") && take(m, ffx.configure, "ffxConfigure") &&
                take(m, ffx.query, "ffxQuery") && take(m, ffx.dispatch, "ffxDispatch") ? 1 : -1;
    }
    return state > 0;
}
static FfxTex ffx_tex(const Shared& s, bool write = false) {
    if (!s.r) return {};
    D3D12_RESOURCE_DESC d = s.r->GetDesc();
    u32 f = 0;
    switch (d.Format) {  // numbers of the FSR interface
    case DXGI_FORMAT_R16G16B16A16_FLOAT: f = 4; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM: f = 10; break;
    case DXGI_FORMAT_R16G16_FLOAT: f = 18; break;
    case DXGI_FORMAT_R32_FLOAT: f = 28; break;
    default: break;
    }
    return {s.r, 2, f, (u32)d.Width, d.Height, 1, 1, 0, write ? 2u : 0u, write ? 2u : 4u};
}
static int g_kind, g_gen;  // the upscaler and the maker of pictures at work
static void* g_fsr;
static bool fsr_run(ID3D12GraphicsCommandList* cmd, bool fresh) {
    if (fresh) {
        if (g_fsr) { wait_12(); ffx.destroy(&g_fsr, 0); g_fsr = 0; }
        FfxDevice d = {{2, 0}, g_12.dev};
        FfxChoice old = {{5, 0}};
        u64 n = 16, ids[16] = {};
        const char* names[16] = {};
        FfxVersions all = {{4, 0}, 0x10000, g_12.dev, &n, ids, names};
        if (g_kind == UP_FSR3 && !ffx.query(0, &all.head))
            for (u64 i = 0; i < n; i++) if (names[i] && *names[i] == '3') { old.id = ids[i]; d.head.next = &old; break; }
        FfxUpCreate c = {{0x10000, &d}, 1 << 5 | 1 << 8, {(u32)g_up.color.t.w, (u32)g_up.color.t.h}, {(u32)g_up.out.t.w, (u32)g_up.out.t.h}, ffx_say};
        u32 e = ffx.create(&g_fsr, &c.head, 0);
        if (e) { logf("FSR cannot start (%u)\n", e); g_fsr = 0; return false; }
        FfxVersion v = {{6, 0}};
        ffx.query(&g_fsr, &v.head);
        logf("upscaling: FSR %s, %dx%d -> %dx%d\n", v.name ? v.name : "?", g_up.color.t.w, g_up.color.t.h, g_up.out.t.w, g_up.out.t.h);
    }
    if (!g_fsr) return false;
    FfxUp u = {{0x10001, 0}, cmd, ffx_tex(g_up.color), ffx_tex(g_up.depth), ffx_tex(g_up.motion), {}, {}, {}, ffx_tex(g_up.out, true)};
    memcpy(u.jitter, g_up.jitter, 8);
    u.motion_scale[0] = (float)g_up.color.t.w;
    u.motion_scale[1] = (float)g_up.color.t.h;
    u.render = {(u32)g_up.color.t.w, (u32)g_up.color.t.h};
    u.size = {(u32)g_up.out.t.w, (u32)g_up.out.t.h};
    u.ms = g_up.ms;
    u.exposure_before = 1;
    u.reset = g_up.reset;
    u.near_ = g_up.lens.near_;
    u.far_ = g_up.lens.far_;
    u.fov = g_up.lens.fov;
    u.meters = 1;
    u.flags = 2;  // ordinary screen colours
    static u32 last;
    u32 e = ffx.dispatch(&g_fsr, &u.head);
    if (e != last) logf("FSR: result %u\n", last = e);
    return !e;
}

// ---------------------------------------------------------------- Intel XeSS (interface of the XeSS SDK 3.0)
struct XeSize { u32 w, h; };
struct XeInit { XeSize out; int quality; u32 flags, node, nodes; void* heap0; u64 at0; void* heap1; u64 at1; void* library; };
struct XeRun { ID3D12Resource *color, *motion, *depth, *exposure, *mask, *out; float jitter[2], exposure_scale; u32 reset, w, h; XeSize base[6]; void* heap; u32 heap_at; };
static struct {
    int (*create)(ID3D12Device*, void**);
    int (*init)(void*, const XeInit*);
    int (*run)(void*, ID3D12GraphicsCommandList*, const XeRun*);
    int (*scale)(void*, float, float);
    void* c;
} xe;
static bool xess_open() {
    HMODULE m = open_dll("libxess.dll");
    if (!m || !take(m, xe.create, "xessD3D12CreateContext") || !take(m, xe.init, "xessD3D12Init") || !take(m, xe.run, "xessD3D12Execute") || !take(m, xe.scale, "xessSetVelocityScale")) return false;
    int e = xe.create(g_12.dev, &xe.c);
    if (e) logf("XeSS cannot start (%d)\n", e);
    return !e;
}
static bool xess_run(ID3D12GraphicsCommandList* cmd, bool fresh) {
    static int ok;
    if (fresh) {
        wait_12();
        float by = (float)g_up.out.t.w / g_up.color.t.w;
        XeInit i = {{(u32)g_up.out.t.w, (u32)g_up.out.t.h}, by < 1.05f ? 106 : by < 1.4f ? 105 : by < 1.6f ? 104 : by < 1.85f ? 103 : by < 2.15f ? 102 : by < 2.65f ? 101 : 100, 1 << 6};
        ok = xe.init(xe.c, &i);
        xe.scale(xe.c, (float)g_up.color.t.w, (float)g_up.color.t.h);
        logf("upscaling: XeSS, %dx%d -> %dx%d (%d)\n", g_up.color.t.w, g_up.color.t.h, g_up.out.t.w, g_up.out.t.h, ok);
    }
    if (ok) return false;
    XeRun r = {g_up.color.r, g_up.motion.r, g_up.depth.r, 0, 0, g_up.out.r, {g_up.jitter[0], g_up.jitter[1]}, 1, g_up.reset, (u32)g_up.color.t.w, (u32)g_up.color.t.h};
    static int last;
    int e = xe.run(xe.c, cmd, &r);
    if (e != last) logf("XeSS: result %d\n", last = e);
    return e >= 0;
}

// ---------------------------------------------------------------- NVIDIA DLSS by way of Streamline (interface of Streamline 2.14, MIT licence)
struct SlHead { const void* next; GUID kind; size_t version; };
struct SlSetup {
    SlHead head;
    bool console;
    u32 log;
    const wchar_t** folders;
    u32 n_folders;
    const wchar_t* log_folder;
    void *alloc, *release;
    void (*say)(u32, const char*);
    u64 flags;
    const u32* features;
    u32 n_features, app, engine;
    const char *engine_version, *project;
    u32 api;
};
struct SlAdapter { SlHead head; const void* luid; u32 bytes; void* vk; };
struct SlView { SlHead head; u32 id; };
struct SlTex { SlHead head; char type; void *r, *memory, *view; u32 state, w, h, format, mips, layers; u64 address; u32 flags, usage; u16 inner, reserved; };
struct SlTag { SlHead head; SlTex* tex; u32 type, life, top, left, w, h; };
struct SlConst {
    SlHead head;
    float proj[16], back[16], lens[16], to_before[16], from_before[16], jitter[2], motion[2], pinhole[2], pos[3], up[3], right[3], fwd[3], near_, far_, fov, aspect, invalid;
    char inverted, camera, motion_3d, reset, flat, dilated, jittered;
    float separation;
};
struct SlDlss { SlHead head; u32 mode, w, h; float sharp, exposure, scale; char hdr, flip_x, flip_y; u32 preset[6]; char automatic, alpha; };
struct SlSizes { SlHead head; u32 w, h; float sharp; u32 w0, h0, w1, h1; };
struct SlGen { SlHead head; u32 mode, n, flags, dyn[2], buffers, motion[2], color[2], formats[5]; void* say; char reserved; u32 queues; char compose; float rate; };
struct SlGenState { SlHead head; u64 memory; u32 status, least, shown, most; char a, b; void* fence; u64 value; char c; };
struct SlReflex { SlHead head; int mode; u32 limit; bool markers; u16 key; u32 thread; };
static const GUID SL_SETUP = {0x1ca10965, 0xbf8e, 0x432b, {0x8d, 0xa1, 0x67, 0x16, 0xd8, 0x79, 0xfb, 0x14}},
    SL_ADAPTER = {0x677315f, 0xa746, 0x4492, {0x9f, 0x42, 0xcb, 0x61, 0x42, 0xc9, 0xc3, 0xd4}}, SL_VIEW = {0x171b6435, 0x9b3c, 0x4fc8, {0x99, 0x94, 0xfb, 0xe5, 0x25, 0x69, 0xaa, 0xa4}},
    SL_TEX = {0x3a9d70cf, 0x2418, 0x4b72, {0x83, 0x91, 0x13, 0xf8, 0x72, 0x1c, 0x72, 0x61}}, SL_TAG = {0x4c6a5aad, 0xb445, 0x496c, {0x87, 0xff, 0x1a, 0xf3, 0x84, 0x5b, 0xe6, 0x53}},
    SL_CONST = {0xdcd35ad7, 0x4e4a, 0x4bad, {0xa9, 0xc, 0xe0, 0xc4, 0x9e, 0xb2, 0x3a, 0xfe}}, SL_DLSS = {0x6ac826e4, 0x4c61, 0x4101, {0xa9, 0x2d, 0x63, 0x8d, 0x42, 0x10, 0x57, 0xb8}},
    SL_SIZES = {0xef1d0957, 0xfd58, 0x4df7, {0xb5, 0x4, 0x8b, 0x69, 0xd8, 0xaa, 0x6b, 0x76}}, SL_GEN = {0xfac5f1cb, 0x2dfd, 0x4f36, {0xa1, 0xe6, 0x3a, 0x9e, 0x86, 0x52, 0x56, 0xc5}},
    SL_GENSTATE = {0xcc8ac8e1, 0xa179, 0x44f5, {0x97, 0xfa, 0xe7, 0x41, 0x12, 0xf9, 0xbc, 0x61}}, SL_REFLEX = {0xf03af81a, 0x6d0b, 0x4902, {0xa6, 0x51, 0xc4, 0x96, 0x5e, 0x21, 0x54, 0x34}};
enum { SL_F_DLSS = 0, SL_F_REFLEX = 3, SL_F_PCL = 4, SL_F_GEN = 1000 };
static struct {
    int (*init)(const SlSetup&, u64);
    int (*supported)(u32, const SlAdapter&);
    int (*evaluate)(u32, void*, const void**, u32, void*);
    int (*tag)(void*, const SlView&, const SlTag*, u32, void*);
    int (*constants)(const SlConst&, void*, const SlView&);
    int (*upgrade)(void**);
    int (*native)(void*, void**);
    int (*function)(u32, const char*, void*&);
    int (*token)(void*&, const u32*);
    int (*device)(void*);
    int (*sizes)(const SlDlss&, SlSizes&);
    int (*dlss)(const SlView&, const SlDlss&);
    int (*gen)(const SlView&, const SlGen&);
    int (*gen_state)(const SlView&, SlGenState&, const SlGen*);
    int (*reflex)(const SlReflex&);
    int (*sleep)(void*);
    int (*marker)(u32, void*);
    int state;            // 1 running, -1 not here
    bool can_up, can_gen;
    void* now;            // the picture in the making
    IUnknown* queue;      // as the library wants it for the window
} sl;
static const SlView g_view = {{0, SL_VIEW, 1}, 0};
static void sl_say(u32 type, const char* m) { if (type) logf("Streamline %s: %s", type > 1 ? "error" : "warning", m); }
template <class F> static bool sl_take(u32 feature, F& f, const char* name) {
    void* p = 0;
    int e = sl.function(feature, name, p);
    f = (F)p;
    if (e || !p) logf("upscaling: %s is missing (%d)\n", name, e);
    return !e && p;
}
static bool sl_open() {
    if (sl.state) return sl.state > 0;
    sl.state = -1;
    HMODULE m = open_dll("sl.interposer.dll");
    if (!m || !take(m, sl.init, "slInit") || !take(m, sl.supported, "slIsFeatureSupported") || !take(m, sl.evaluate, "slEvaluateFeature") || !take(m, sl.tag, "slSetTagForFrame") ||
        !take(m, sl.constants, "slSetConstants") || !take(m, sl.upgrade, "slUpgradeInterface") || !take(m, sl.native, "slGetNativeInterface") || !take(m, sl.function, "slGetFeatureFunction") ||
        !take(m, sl.token, "slGetNewFrameToken") || !take(m, sl.device, "slSetD3DDevice")) return false;
    static wchar_t where[MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, folder().c_str(), -1, where, MAX_PATH);
    const wchar_t* folders[] = {where};
    const u32 features[] = {SL_F_DLSS, SL_F_REFLEX, SL_F_PCL, SL_F_GEN};
    SlSetup s = {{0, SL_SETUP, 1}};
    s.folders = folders;
    s.n_folders = 1;
    s.say = sl_say;
    s.flags = 1 | 4 | 32 | 128;  // no tracking of our lists, attached by hand, a factory of its own, data by picture; and nothing is fetched from the internet
    s.features = features;
    s.n_features = g_set.framegen == UP_DLSS ? 4 : 1;
    s.engine_version = "1";
    s.project = "5f2c9b1e-64f0-4c0f-9a53-d1c1a5a7e0d4";
    s.api = 1;
    int e = sl.init(s, 2ull << 48 | 14ull << 32 | 16 << 16 | 0xfedc);
    if (!e) e = sl.device(g_12.dev);
    if (e) { logf("Streamline cannot start (%d)\n", e); return false; }
    LUID id = g_12.dev->GetAdapterLuid();
    SlAdapter a = {{0, SL_ADAPTER, 1}, &id, sizeof id, 0};
    int up = sl.supported(SL_F_DLSS, a), gen = s.n_features > 1 ? sl.supported(SL_F_GEN, a) : -1;
    logf("Streamline: DLSS %s (%d), generated pictures %s (%d)\n", up ? "no" : "yes", up, gen ? "no" : "yes", gen);
    sl.can_up = !up && sl_take(SL_F_DLSS, sl.sizes, "slDLSSGetOptimalSettings") && sl_take(SL_F_DLSS, sl.dlss, "slDLSSSetOptions");
    sl.can_gen = !gen && sl_take(SL_F_GEN, sl.gen, "slDLSSGSetOptions") && sl_take(SL_F_GEN, sl.gen_state, "slDLSSGGetState") && sl_take(SL_F_REFLEX, sl.reflex, "slReflexSetOptions") &&
                 sl_take(SL_F_REFLEX, sl.sleep, "slReflexSleep") && sl_take(SL_F_PCL, sl.marker, "slPCLSetMarker");
    sl.state = 1;
    return true;
}
ID3D12CommandQueue* up_queue(const D3D12_COMMAND_QUEUE_DESC& q) {
    ID3D12CommandQueue* queue = 0;
    if (g_set.framegen == UP_DLSS && sl_open() && sl.can_gen) {  // the library wants to know the queue
        ID3D12Device* d = g_12.dev;
        d->AddRef();
        if (!sl.upgrade((void**)&d) && SUCCEEDED(d->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue), (void**)&sl.queue)) && !sl.native(sl.queue, (void**)&queue) && queue) return queue;
        logf("Streamline: no queue\n");
        sl.can_gen = false;
    }
    return SUCCEEDED(g_12.dev->CreateCommandQueue(&q, __uuidof(ID3D12CommandQueue), (void**)&queue)) ? queue : 0;
}
static SlTex sl_tex(const Shared& s, u32 state) {
    SlTex t = {{0, SL_TEX, 1}, 0, s.r};
    t.state = state;
    t.w = s.t.w;
    t.h = s.t.h;
    return t;
}
static SlTag sl_tag(SlTex& t, u32 type, u32 life) { return {{0, SL_TAG, 1}, &t, type, life, 0, 0, t.w, t.h}; }
static void mul44(const float* a, const float* b, float* o) {  // row vectors: first a, then b
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) o[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
}
static void turned(const float m[3][4], float* o) {  // column vectors, three rows -> row vectors, 4x4
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) o[i * 4 + j] = j < 3 ? m[j][i] : i == 3;
}
static void sl_begin() {
    static u32 n;
    sl.now = 0;
    sl.token(sl.now, &++n);
}
static bool sl_constants() {  // once for every picture with a scene
    const Lens &l = g_up.lens, &b = g_up.before;
    SlConst c = {{0, SL_CONST, 2}};
    memcpy(c.proj, l.proj, 64);
    memcpy(c.back, l.back, 64);
    for (int i = 0; i < 4; i++) c.lens[i * 5] = 1;
    float now[16], then[16], view[3][4], t[16], u[16];
    auto way = [&](const Lens& from, const Lens& to, float* o) {  // picture -> view -> world -> the other view -> the other picture
        turned(from.pose, now);
        if (!invert(to.pose, view)) return;
        turned(view, then);
        mul44(from.back, now, t);
        mul44(t, then, u);
        mul44(u, to.proj, o);
    };
    way(l, g_up.reset ? l : b, c.to_before);
    way(g_up.reset ? l : b, l, c.from_before);
    memcpy(c.jitter, g_up.jitter, 8);
    c.motion[0] = c.motion[1] = 1;
    for (int i = 0; i < 3; i++) { c.pos[i] = l.pose[i][3]; c.right[i] = l.pose[i][0]; c.up[i] = l.pose[i][1]; c.fwd[i] = -l.pose[i][2]; }
    c.near_ = l.near_;
    c.far_ = l.far_;
    c.fov = l.fov;
    c.aspect = l.aspect;
    c.invalid = 3.40282346638528859811704183484516925440e38f;
    c.camera = 1;
    c.reset = g_up.reset;
    c.separation = 40;
    static int last;
    int e = sl.now ? sl.constants(c, sl.now, g_view) : -1;
    if (e != last) logf("Streamline: camera %d\n", last = e);
    return !e;
}
static bool dlss_run(ID3D12GraphicsCommandList* cmd, bool fresh) {
    static bool ok;
    if (fresh) {
        SlDlss o = {{0, SL_DLSS, 3}};
        o.w = g_up.out.t.w;
        o.h = g_up.out.t.h;
        o.exposure = o.scale = 1;
        ok = false;
        for (u32 mode : {6, 3, 2, 1, 4}) {  // DLAA, quality, balanced, performance, ultra performance: the first that takes this size
            SlSizes s = {{0, SL_SIZES, 1}};
            o.mode = mode;
            if (sl.sizes(o, s)) continue;
            u32 w = g_up.color.t.w, h = g_up.color.t.h;
            if ((mode == 6 && w == o.w) || (mode != 6 && w >= s.w0 && w <= s.w1 && h >= s.h0 && h <= s.h1)) { ok = true; break; }
        }
        int e = ok ? sl.dlss(g_view, o) : -1;
        ok = !e;
        logf("upscaling: DLSS mode %u, %dx%d -> %dx%d (%d)\n", o.mode, g_up.color.t.w, g_up.color.t.h, o.w, o.h, e);
    }
    if (!ok || !sl.now) return false;
    SlTex t[4] = {sl_tex(g_up.color, READ), sl_tex(g_up.out, WRITE), sl_tex(g_up.depth, READ), sl_tex(g_up.motion, READ)};
    SlTag tags[4] = {sl_tag(t[0], 3, 1), sl_tag(t[1], 4, 1), sl_tag(t[2], 0, 1), sl_tag(t[3], 1, 1)};
    const void* in[] = {&g_view};
    static int last;
    int e = sl.tag(sl.now, g_view, tags, 4, cmd);
    if (!e) e = sl.evaluate(SL_F_DLSS, sl.now, in, 1, cmd);
    if (e != last) logf("DLSS: result %d\n", last = e);
    return !e;
}

// ---------------------------------------------------------------- upscaling, for render.cpp
bool up_open() {
    g_kind = g_set.upscale;
    if ((g_kind == UP_FSR || g_kind == UP_FSR3) && !ffx_open()) g_kind = 0;
    if (g_kind == UP_XESS && !xess_open()) g_kind = 0;
    if (g_kind == UP_DLSS && !(sl_open() && sl.can_up)) g_kind = 0;
    if (g_kind != g_set.upscale) logf("upscaling is off: the chosen one does not work here\n");
    return g_kind != 0;
}
bool up_on() { return g_kind != 0; }
void up_jitter(int from_w, int to_w, float* xy) {
    static u32 turn;
    u32 n = (u32)ceilf(8.0f * to_w / from_w * to_w / from_w), i = turn++ % n + 1;
    for (int a = 0; a < 2; a++) {  // Halton's evenly spread numbers
        float f = 1, r = 0;
        for (u32 k = i, b = a + 2; k; k /= b) r += (f /= b) * (k % b);
        xy[a] = r - 0.5f;
    }
}
bool up_run() {
    static int size[4];
    int now[4] = {g_up.color.t.w, g_up.color.t.h, g_up.out.t.w, g_up.out.t.h};
    bool fresh = memcmp(size, now, sizeof now) != 0;
    memcpy(size, now, sizeof now);
    if (fresh) g_up.reset = true;
    if (sl.state > 0) sl_constants();
    ID3D12GraphicsCommandList* cmd = begin_12();
    bool ok = g_kind == UP_XESS ? xess_run(cmd, fresh) : g_kind == UP_DLSS ? dlss_run(cmd, fresh) : fsr_run(cmd, fresh);
    end_12();
    if (!ok) { logf("upscaling stopped\n"); g_kind = 0; }
    return ok;
}

// ---------------------------------------------------------------- generated pictures
struct FfxGenVersion { FfxHead head; u32 version; };
struct FfxWindow { FfxHead head; IDXGISwapChain4** swap; DXGI_SWAP_CHAIN_DESC* desc; IDXGIFactory* fa; ID3D12CommandQueue* queue; };
struct FfxGenCreate { FfxHead head; u32 flags; FfxSize out, render; u32 format; };
struct FfxGen {
    FfxHead head;
    void* swap;
    void *present, *present_with;
    u32 (*draw)(FfxHead*, void*);
    void* draw_with;
    bool on, async;
    FfxTex bare;
    u32 flags;
    bool only;
    int rect[4];
    u64 id;
};
struct FfxPrepare {
    FfxHead head;
    u64 id;
    u32 flags;
    void* cmd;
    FfxSize render;
    float jitter[2], motion_scale[2], ms;
    bool reset;
    float near_, far_, fov, meters;
    FfxTex depth, motion;
    float pos[3], up[3], right[3], fwd[3];
};
struct XfInit { void* swap; u32 flags, most, node, nodes; void* heap0; u64 at0; void* heap1; u64 at1; void* library; int ui; };
struct XfTex { int type, life; u32 x, y, w, h; void* r; int state; };
struct XfConst { float view[16], proj[16], jitter[2], motion[2]; u32 reset; float ms; };
struct XfStatus { u32 shown; int result; u32 on; };
struct XlSleep { u32 least_us, bits; };
static struct {
    void *window, *gen;  // FSR
    int (*xl_create)(ID3D12Device*, void**);
    int (*xl_mode)(void*, const XlSleep*);
    int (*xl_sleep)(void*, u32);
    int (*xl_marker)(void*, u32, int);
    int (*create)(ID3D12Device*, void**);
    int (*latency)(void*, void*);
    int (*init)(void*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const void*, ID3D12CommandQueue*, IDXGIFactory2*, const XfInit*);
    int (*get)(void*, const GUID&, void**);
    int (*tag)(void*, ID3D12CommandList*, u32, const XfTex*);
    int (*constants)(void*, u32, const XfConst*);
    int (*enable)(void*, u32);
    int (*id)(void*, u32);
    int (*status)(void*, XfStatus*);
    void *xl, *xf;
    u32 n;
    bool on;  // the last picture was one to go on from
} fg;
static bool xefg_open(const DXGI_SWAP_CHAIN_DESC& sd, IDXGIFactory* fa, IDXGISwapChain** swap) {
    HMODULE l = open_dll("libxell.dll"), m = l ? open_dll("libxess_fg.dll") : 0;
    if (!m || !take(l, fg.xl_create, "xellD3D12CreateContext") || !take(l, fg.xl_mode, "xellSetSleepMode") || !take(l, fg.xl_sleep, "xellSleep") || !take(l, fg.xl_marker, "xellAddMarkerData") ||
        !take(m, fg.create, "xefgSwapChainD3D12CreateContext") || !take(m, fg.latency, "xefgSwapChainSetLatencyReduction") || !take(m, fg.init, "xefgSwapChainD3D12InitFromSwapChainDesc") ||
        !take(m, fg.get, "xefgSwapChainD3D12GetSwapChainPtr") || !take(m, fg.tag, "xefgSwapChainD3D12TagFrameResource") || !take(m, fg.constants, "xefgSwapChainTagFrameConstants") ||
        !take(m, fg.enable, "xefgSwapChainSetEnabled") || !take(m, fg.id, "xefgSwapChainSetPresentId") || !take(m, fg.status, "xefgSwapChainGetLastPresentStatus")) return false;
    XlSleep sleep = {0, 1};
    DXGI_SWAP_CHAIN_DESC1 d = {sd.BufferDesc.Width, sd.BufferDesc.Height, sd.BufferDesc.Format, FALSE, sd.SampleDesc, sd.BufferUsage, sd.BufferCount, DXGI_SCALING_STRETCH, sd.SwapEffect, DXGI_ALPHA_MODE_UNSPECIFIED, 0};
    XfInit i = {};
    i.most = 1;
    IDXGIFactory2* f2 = 0;
    int e = fg.xl_create(g_12.dev, &fg.xl), step = 0;
    if (!e && ++step) e = fg.xl_mode(fg.xl, &sleep);
    if (!e && ++step) e = fg.create(g_12.dev, &fg.xf);
    if (e >= 0 && ++step) e = fg.latency(fg.xf, fg.xl);
    if (e >= 0 && SUCCEEDED(fa->QueryInterface(__uuidof(IDXGIFactory2), (void**)&f2)) && ++step) e = fg.init(fg.xf, sd.OutputWindow, &d, 0, g_12.queue, f2, &i);
    if (e >= 0 && ++step) e = fg.get(fg.xf, __uuidof(IDXGISwapChain), (void**)swap);
    if (f2) f2->Release();
    if (e < 0) logf("XeSS frame generation cannot start (step %d: %d)\n", step, e);
    return e >= 0 && *swap;
}
bool fg_open(const DXGI_SWAP_CHAIN_DESC& sd, IDXGIFactory* fa, IDXGISwapChain** swap) {
    bool ok = false;
    if (g_set.framegen == UP_FSR && ffx_open()) {
        IDXGISwapChain4* s4 = 0;
        DXGI_SWAP_CHAIN_DESC d = sd;
        FfxGenVersion v = {{0x3000b, 0}, 4 << 22};
        FfxWindow w = {{0x30005, &v}, &s4, &d, fa, g_12.queue};
        u32 e = ffx.create(&fg.window, &w.head, 0);
        ok = !e && s4;
        *swap = s4;
        if (!ok) logf("FSR frame generation cannot start (%u)\n", e);
    } else if (g_set.framegen == UP_XESS) ok = xefg_open(sd, fa, swap);
    else if (g_set.framegen == UP_DLSS && sl.can_gen) {
        IDXGIFactory* own = fa;
        own->AddRef();
        DXGI_SWAP_CHAIN_DESC d = sd;
        ok = !sl.upgrade((void**)&own) && SUCCEEDED(own->CreateSwapChain(sl.queue, &d, swap));
        SlReflex r = {{0, SL_REFLEX, 1}, 1};
        if (ok) sl.reflex(r);
    }
    g_gen = ok ? g_set.framegen : 0;
    logf("generated pictures: %s\n", g_gen == UP_FSR ? "FSR" : g_gen == UP_XESS ? "XeSS" : g_gen == UP_DLSS ? "DLSS" : "off, the chosen one does not work here");
    return ok;
}
bool fg_on() { return g_gen != 0; }
static void marker(u32 m) {
    if (g_gen == UP_XESS) fg.xl_marker(fg.xl, fg.n, (int)m);
    if (g_gen == UP_DLSS && sl.now) sl.marker(m, sl.now);
}
void fg_begin() {
    fg.n++;
    if (sl.state > 0) sl_begin();
    if (g_gen == UP_XESS) fg.xl_sleep(fg.xl, fg.n);
    if (g_gen == UP_DLSS && sl.now) sl.sleep(sl.now);
    marker(0);
    marker(1);
    marker(2);
}
static u32 ffx_draw(FfxHead* params, void* with) { return ffx.dispatch((void**)with, params); }
static void ffx_present(IDXGISwapChain* swap, const int* rect, DXGI_FORMAT f, bool scene) {
    static int size[4];
    int now[4] = {g_up.bare.t.w, g_up.bare.t.h, g_up.depth.t.w, g_up.depth.t.h};
    if (scene && (!fg.gen || memcmp(size, now, sizeof now))) {
        fg_resize();
        memcpy(size, now, sizeof now);
        FfxDevice d = {{2, 0}, g_12.dev};
        FfxGenVersion v = {{0x2000e, &d}, 4 << 22 | 2};
        FfxGenCreate c = {{0x20001, &v}, 0, {(u32)now[0], (u32)now[1]}, {(u32)now[2], (u32)now[3]}, f == DXGI_FORMAT_R8G8B8A8_UNORM ? 10u : 4u};
        u32 e = ffx.create(&fg.gen, &c.head, 0);
        FfxVersion n = {{6, 0}};
        if (e) fg.gen = 0;
        else ffx.query(&fg.gen, &n.head);
        logf("generated pictures: FSR %s, %dx%d (%u)\n", n.name ? n.name : "?", now[0], now[1], e);
        if (e) { g_gen = 0; return; }
    }
    if (!fg.gen) return;
    FfxGen g = {{0x20002, 0}, swap};
    g.draw = ffx_draw;
    g.draw_with = &fg.gen;
    g.on = scene;
    if (scene) g.bare = ffx_tex(g_up.bare);
    memcpy(g.rect, rect, sizeof g.rect);
    g.id = fg.n;
    static u32 last;
    u32 e = ffx.configure(&fg.gen, &g.head);
    if (scene && !e) {
        FfxPrepare p = {{0x2000c, 0}, fg.n, 0, begin_12(), {(u32)now[2], (u32)now[3]}};
        memcpy(p.jitter, g_up.jitter, 8);
        p.motion_scale[0] = (float)now[2];
        p.motion_scale[1] = (float)now[3];
        p.ms = g_up.ms;
        p.reset = g_up.reset || !fg.on;
        p.near_ = g_up.lens.near_;
        p.far_ = g_up.lens.far_;
        p.fov = g_up.lens.fov;
        p.meters = 1;
        p.depth = ffx_tex(g_up.depth);
        p.motion = ffx_tex(g_up.motion);
        for (int i = 0; i < 3; i++) { const float* r = g_up.lens.pose[i]; p.pos[i] = r[3]; p.right[i] = r[0]; p.up[i] = r[1]; p.fwd[i] = -r[2]; }
        e = ffx.dispatch(&fg.gen, &p.head);
        end_12();
    }
    if (e != last) logf("FSR frame generation: result %u\n", last = e);
}
static void xefg_present(const int* rect, bool scene) {
    static int last;
    int e = 0;
    if (scene != fg.on) e = fg.enable(fg.xf, scene);
    if (scene && e >= 0) {
        ID3D12GraphicsCommandList* cmd = begin_12();
        u32 x = rect[0], y = rect[1], w = rect[2], h = rect[3];
        XfTex t[] = {{0, 0, x, y, w, h, g_up.bare.r, READ}, {1, 0, 0, 0, (u32)g_up.depth.t.w, (u32)g_up.depth.t.h, g_up.depth.r, READ},
                     {2, 0, 0, 0, (u32)g_up.motion.t.w, (u32)g_up.motion.t.h, g_up.motion.r, READ}, {4, 0, x, y, w, h}};
        for (auto& r : t) if (e >= 0) e = fg.tag(fg.xf, cmd, fg.n, &r);
        end_12();
        XfConst c = {};
        turned(g_up.lens.pose, c.view);
        float view[3][4];
        if (invert(g_up.lens.pose, view)) turned(view, c.view);
        memcpy(c.proj, g_up.lens.proj, 64);
        memcpy(c.jitter, g_up.jitter, 8);
        c.motion[0] = (float)g_up.motion.t.w;
        c.motion[1] = (float)g_up.motion.t.h;
        c.reset = g_up.reset;
        c.ms = g_up.ms;
        if (e >= 0) e = fg.constants(fg.xf, fg.n, &c);
    }
    int i = fg.id(fg.xf, fg.n);
    if (e >= 0 && i < 0) e = i;
    if (e != last) logf("XeSS frame generation: result %d\n", last = e);
}
static void slfg_present(const int* rect, bool scene) {
    static int on = -1, last;
    int e = 0;
    if (on != (int)scene) {
        SlGen g = {{0, SL_GEN, 5}, scene, 1};
        g.reserved = 2;
        e = sl.gen(g_view, g);
        on = scene;
    }
    if (scene && !e && sl.now) {
        if (!up_on()) sl_constants();
        SlTex t[3] = {sl_tex(g_up.bare, READ), sl_tex(g_up.depth, READ), sl_tex(g_up.motion, READ)};
        SlTag tags[4] = {sl_tag(t[0], 2, 1), sl_tag(t[1], 0, 1), sl_tag(t[2], 1, 1), {{0, SL_TAG, 1}, 0, 53, 1}};
        for (int i : {0, 3}) { tags[i].top = rect[1]; tags[i].left = rect[0]; tags[i].w = rect[2]; tags[i].h = rect[3]; }
        ID3D12GraphicsCommandList* cmd = begin_12();
        e = sl.tag(sl.now, g_view, tags, 4, cmd);
        end_12();
    }
    if (e != last) logf("DLSS frame generation: result %d\n", last = e);
}
void fg_present(IDXGISwapChain* swap, UINT vsync, const float* rect, DXGI_FORMAT f) {
    bool scene = g_up.scene;
    int r[4] = {(int)ceilf(rect[0]), (int)ceilf(rect[1]), (int)rect[2], (int)rect[3]};
    if (g_gen == UP_FSR) ffx_present(swap, r, f, scene);
    if (g_gen == UP_XESS) xefg_present(r, scene);
    if (g_gen == UP_DLSS) slfg_present(r, scene);
    fg.on = scene;
    marker(3);
    marker(4);
    swap->Present(vsync, 0);
    marker(5);
    static u32 pictures, shown, asked;
    pictures++;
    if (g_gen == UP_XESS) { XfStatus s = {}; if (!fg.status(fg.xf, &s)) shown += s.shown; }
    if (g_gen == UP_DLSS) { SlGenState s = {{0, SL_GENSTATE, 4}}; if (!sl.gen_state(g_view, s, 0)) shown += s.shown; }
    if (g_gen == UP_FSR) shown += 1 + scene;
    if (++asked % 1024 == 0) { logf("generated pictures: %u drawn, %u shown\n", pictures, shown); pictures = shown = 0; }
}
void fg_resize() {
    ctx->Flush();
    if (g_gen == UP_FSR && fg.gen) {
        FfxGen g = {{0x20002, 0}, 0};
        IDXGISwapChain* s = g_12.swap;
        g.swap = s;
        g.id = fg.n;
        ffx.configure(&fg.gen, &g.head);  // waits for the pictures under way
        wait_12();
        ffx.destroy(&fg.gen, 0);
        fg.gen = 0;
    }
    if (g_gen == UP_XESS && fg.on) fg.enable(fg.xf, 0);
    if (g_gen == UP_DLSS) slfg_present(0, false);
    fg.on = false;
    wait_12();
}
