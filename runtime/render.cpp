// Drawing side: owns the Direct3D context and the window. Replays recorded frames, moved smoothly between two game frames.
#include "upscale.h"
#include "gx_shaders.h"
#include <d3d11_1.h>
#include <d3d11on12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

ID3D11Device* dev;
ID3D11DeviceContext* ctx;
static ID3D11DeviceContext1* ctx1;
static IDXGISwapChain* swap;
static ID3D11RenderTargetView* back_rtv;
static int back_w, back_h;
float mip_bias;
static int S = 2;             // internal resolution
static float ex = 1, ey = 1;  // how much wider or taller the picture is than the console's

// DirectX 12: everything is still drawn by the same DirectX 11 calls, which Windows' own D3D11On12 turns into DirectX 12 work.
// Only the window is served directly: its pictures belong to the DirectX 12 queue and are lent to the DirectX 11 side one at a time.
Twelve g_12;
static bool hdr;  // the window takes light values beyond white

// ---------------------------------------------------------------- Direct3D objects
void rel(IUnknown* p) { if (p) p->Release(); }
static void rel(Target& t) { rel(t.tex); rel(t.rtv); rel(t.srv); t = {}; }
Copy::~Copy() { rel(t[0]); rel(t[1]); }

// Compiled shaders are kept next to the game, so that a scene seen before does not stutter while its shaders are built.
ID3DBlob* compile(const std::string& src, const char* entry, const char* target) {
    ID3DBlob *code = 0, *err = 0;
    std::string all = src + entry + target;
    char name[64];
    sprintf(name, "\\shader_cache\\%016llX.cso", hash_bytes((const u8*)all.data(), (u32)all.size()));
    std::string path = g_root + name;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        rewind(f);
        bool ok = n > 32 && SUCCEEDED(D3DCreateBlob(n, &code)) && fread(code->GetBufferPointer(), 1, n, f) == (size_t)n && !memcmp(code->GetBufferPointer(), "DXBC", 4) && ((u32*)code->GetBufferPointer())[6] == (u32)n;
        fclose(f);
        if (ok) return code;
        rel(code);
        code = 0;
    }
    if (FAILED(D3DCompile(src.data(), src.size(), 0, 0, 0, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &err))) {
        logf("%s\n%s\n", src.c_str(), err ? (char*)err->GetBufferPointer() : "?");
        die("shader does not compile");
    }
    rel(err);
    CreateDirectoryA((g_root + "\\shader_cache").c_str(), 0);
    if (FILE* f = fopen(path.c_str(), "wb")) { fwrite(code->GetBufferPointer(), 1, code->GetBufferSize(), f); fclose(f); }
    return code;
}
ID3D11PixelShader* make_ps(const std::string& src, const char* entry) {
    ID3DBlob* b = compile(src, entry, "ps_5_0");
    ID3D11PixelShader* s;
    HR(dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), 0, &s));
    b->Release();
    return s;
}
Target make_target(int w, int h, DXGI_FORMAT f) {
    Target t = {0, 0, 0, w, h};
    D3D11_TEXTURE2D_DESC d = {(UINT)w, (UINT)h, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
    HR(dev->CreateTexture2D(&d, 0, &t.tex));
    HR(dev->CreateRenderTargetView(t.tex, 0, &t.rtv));
    HR(dev->CreateShaderResourceView(t.tex, 0, &t.srv));
    return t;
}
static ID3D11Buffer* make_buffer(u32 bytes, u32 bind, const void* data, D3D11_USAGE usage) {
    D3D11_BUFFER_DESC d = {bytes, usage, bind, usage == D3D11_USAGE_DYNAMIC ? (UINT)D3D11_CPU_ACCESS_WRITE : 0u};
    D3D11_SUBRESOURCE_DATA s = {data};
    ID3D11Buffer* b;
    HR(dev->CreateBuffer(&d, data ? &s : 0, &b));
    return b;
}
static void upload(ID3D11Buffer* b, const void* data, u32 bytes) {
    D3D11_MAPPED_SUBRESOURCE m;
    HR(ctx->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    memcpy(m.pData, data, bytes);
    ctx->Unmap(b, 0);
}

static const DXGI_FORMAT COLOR = DXGI_FORMAT_R8G8B8A8_UNORM;
static Target efb;
static ID3D11Texture2D* depth_tex;
static ID3D11DepthStencilView* depth_dsv;
static ID3D11ShaderResourceView* depth_srv;
ID3D11VertexShader* vs_gx;
static ID3D11VertexShader* vs_quad;
static ID3D11PixelShader *ps_copy, *ps_clear, *ps_present;
ID3D11InputLayout* layout;
static ID3D11Buffer *cb_quad, *cb_view[5];  // 0 console's screen, 1 see-through parts of the scene, 2 crosshair, 3 still and 4 moving parts
static Target normals;       // direction of the visible surfaces
static ID3D11SamplerState* smp_linear;
static ID3D11RasterizerState* rs_quad;

struct VsBlock { VsConst now; float tex[64][4], post[64][4], proj[2][4]; };
struct PsBlock { PsConst now; s32 col[4][4], konst[4][4]; };

static bool open_12() {
    HMODULE d12 = LoadLibraryA("d3d12.dll");
    auto create = d12 ? (PFN_D3D12_CREATE_DEVICE)GetProcAddress(d12, "D3D12CreateDevice") : 0;
    auto bridge = (decltype(&D3D11On12CreateDevice))GetProcAddress(GetModuleHandleA("d3d11.dll"), "D3D11On12CreateDevice");
    D3D12_COMMAND_QUEUE_DESC q = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0;
    if (create && bridge && SUCCEEDED(create(0, want, __uuidof(ID3D12Device), (void**)&g_12.dev)) &&
        (g_12.queue = up_queue(q)) &&
        SUCCEEDED(g_12.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&g_12.fence)) &&
        SUCCEEDED(bridge(g_12.dev, 0, &want, 1, (IUnknown**)&g_12.queue, 1, 0, &dev, &ctx, 0)) &&
        SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11On12Device), (void**)&g_12.on))) {
        g_12.idle = CreateEventA(0, FALSE, FALSE, 0);
        return true;
    }
    rel(g_12.on); rel(ctx); rel(dev); rel(g_12.fence); rel(g_12.queue); rel(g_12.dev);
    g_12 = {};
    dev = 0;
    ctx = 0;
    return false;
}
static int large_size();
static bool open_device(DXGI_SWAP_CHAIN_DESC& sd) {
    if (g_set.api == 1) {
        IDXGIFactory* fa;
        if (open_12()) {
            logf("graphics: DirectX 12\n");
            if (g_set.framegen != UP_XESS && g_set.framegen != UP_DLSS) sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;  // those two keep their own time
            HR(CreateDXGIFactory1(__uuidof(IDXGIFactory), (void**)&fa));
            if (!g_set.framegen || !fg_open(sd, fa, &swap)) {
                sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
                HR(fa->CreateSwapChain(g_12.queue, &sd, &swap));
            }
            g_12.flags = sd.Flags;
            fa->Release();
            if (g_set.upscale && up_open()) {
                S = g_set.scale;
                back_h = g_set.fullscreen ? GetSystemMetrics(SM_CYSCREEN) : g_set.height;
                mip_bias -= log2f((float)large_size() / S);
                back_h = 0;
            }
            return true;
        }
        logf("DirectX 12 is not available, DirectX 11 is used\n");
    }
    D3D_FEATURE_LEVEL want = D3D_FEATURE_LEVEL_11_0;
    UINT flags = getenv("DC_D3DDEBUG") ? D3D11_CREATE_DEVICE_DEBUG : 0;
    if (FAILED(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0, flags, &want, 1, D3D11_SDK_VERSION, &sd, &swap, &dev, 0, &ctx))) return false;
    char from[MAX_PATH] = "";
    GetModuleFileNameA(GetModuleHandleA("d3d11.dll"), from, sizeof from);
    logf("graphics: %s, %s\n", _strnicmp(from, g_root.c_str(), g_root.size()) ? "DirectX 11" : "Vulkan by DXVK", from);
    return true;
}
bool gx_init() {
    mip_bias = g_set.tex_bias * -0.5f;
    if (g_set.framegen && g_set.api == 1 && g_set.hdr) { logf("HDR is off: it does not go with generated pictures\n"); g_set.hdr = 0; }
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 3;
    sd.BufferDesc.Format = g_set.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_window;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D11_FEATURE_DATA_D3D11_OPTIONS can11 = {};
    if (!open_device(sd) || FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&ctx1)) ||
        FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &can11, sizeof can11)) || !can11.ConstantBufferOffsetting) {
        MessageBoxA(g_window, "This game needs a DirectX 11 graphics card.", "Darkside Chronicles", MB_ICONERROR);
        return false;
    }
    if (g_set.hdr) {
        IDXGISwapChain3* s3;
        const DXGI_COLOR_SPACE_TYPE linear = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
        UINT can = 0;
        if (SUCCEEDED(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3))) {
            hdr = SUCCEEDED(s3->CheckColorSpaceSupport(linear, &can)) && can & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT && SUCCEEDED(s3->SetColorSpace1(linear));
            s3->Release();
        }
        logf("HDR %s\n", hdr ? "on" : "is not available on this screen");
        if (!hdr) {
            IDXGIFactory* fa;
            HR(swap->GetParent(__uuidof(IDXGIFactory), (void**)&fa));
            swap->Release();
            sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            HR(fa->CreateSwapChain(g_12.queue ? (IUnknown*)g_12.queue : dev, &sd, &swap));
            fa->Release();
        }
    }
    if (g_12.on) {
        HR(swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&g_12.swap));
        if (g_12.flags) {
            HR(g_12.swap->SetMaximumFrameLatency(1));
            g_12.turn = g_12.swap->GetFrameLatencyWaitableObject();
        }
    }
    IDXGIDevice1* dx;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&dx))) { dx->SetMaximumFrameLatency(1); dx->Release(); }
    IDXGIFactory* fac;
    if (SUCCEEDED(swap->GetParent(__uuidof(IDXGIFactory), (void**)&fac))) { fac->MakeWindowAssociation(g_window, DXGI_MWA_NO_ALT_ENTER); fac->Release(); }

    ID3DBlob* b = compile(VS_GX, "main", "vs_5_0");
    HR(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), 0, &vs_gx));
    D3D11_INPUT_ELEMENT_DESC e[] = {
        {"POS", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0}, {"MTX", 0, DXGI_FORMAT_R32_UINT, 0, 12},
        {"NRM", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 16}, {"NRM", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28},
        {"NRM", 2, DXGI_FORMAT_R32G32B32_FLOAT, 0, 40}, {"COL", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 52},
        {"COL", 1, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 56}, {"UV", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 60},
        {"UV", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 76}, {"UV", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 92},
        {"UV", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 108}, {"TMTX", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 124},
        {"TMTX", 1, DXGI_FORMAT_R8G8B8A8_UINT, 0, 128},
        {"POS", 1, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0}, {"COL", 2, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 12}};
    static_assert(sizeof(Vtx) == 132 && sizeof(Prev) == 16, "input layout matches Vtx and Prev");
    HR(dev->CreateInputLayout(e, _countof(e), b->GetBufferPointer(), b->GetBufferSize(), &layout));
    b->Release();
    b = compile(HLSL_QUAD, "vs", "vs_5_0");
    HR(dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), 0, &vs_quad));
    b->Release();
    ps_copy = make_ps(HLSL_QUAD, "ps_copy");
    ps_clear = make_ps(HLSL_QUAD, "ps_clear");
    ps_present = make_ps(HLSL_QUAD, "ps_present");
    cb_quad = make_buffer(96, D3D11_BIND_CONSTANT_BUFFER, 0, D3D11_USAGE_DYNAMIC);
    for (auto& c : cb_view) c = make_buffer(sizeof(View), D3D11_BIND_CONSTANT_BUFFER, 0, D3D11_USAGE_DYNAMIC);
    D3D11_SAMPLER_DESC s = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
    s.MaxLOD = 100;
    HR(dev->CreateSamplerState(&s, &smp_linear));
    D3D11_RASTERIZER_DESC d = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    HR(dev->CreateRasterizerState(&d, &rs_quad));
    render_start();
    return true;
}

// ---------------------------------------------------------------- full-screen passes
struct QuadConst { float src[4]; float color[4]; float depth; s32 mode, opaque, soft; float extra[4], wide[4], look[4]; };
static void quad(ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv, float x, float y, float w, float h,
                 ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, const QuadConst& q) {
    upload(cb_quad, &q, sizeof q);
    ID3D11ShaderResourceView* none[8] = {};
    ctx->PSSetShaderResources(0, 8, none);
    ctx->OMSetRenderTargets(1, &rtv, dsv);
    D3D11_VIEWPORT vp = {x, y, w, h, 0, 1};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(rs_quad);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->IASetInputLayout(0);
    ctx->VSSetShader(vs_quad, 0, 0);
    ctx->VSSetConstantBuffers(0, 1, &cb_quad);
    ctx->PSSetShader(ps, 0, 0);
    ctx->PSSetConstantBuffers(0, 1, &cb_quad);
    ctx->PSSetShaderResources(0, 1, &srv);
    ctx->PSSetSamplers(0, 1, &smp_linear);
    ctx->Draw(3, 0);
    ctx->PSSetShaderResources(0, 1, none);
}

// ---------------------------------------------------------------- replaying a frame
float g_shape[2] = {1, 1};  // for the game's side of things, see hook_aim_clamp
static u32 g_draws;

static int large_size() {  // as sharp as the window, but no more than three times the scene
    int n = (int)ceilf(back_h / 456.0f / ey - 0.25f), top = S * 3 < 6 ? S * 3 : 6;
    return n < S ? S : n > top ? top : n;
}
// With an upscaler the scene is drawn small and everything after it, above all the interface, into a second, large set of these.
static struct { Target efb; ID3D11Texture2D* depth_tex; ID3D11DepthStencilView* depth_dsv; ID3D11ShaderResourceView* depth_srv; int S; } g_large;
static bool on_large;
static void ensure_targets();
static void use_large(bool yes) {
    if (yes == on_large) return;
    on_large = yes;
    if (yes) g_large.S = large_size();
    std::swap(efb, g_large.efb);
    std::swap(depth_tex, g_large.depth_tex);
    std::swap(depth_dsv, g_large.depth_dsv);
    std::swap(depth_srv, g_large.depth_srv);
    std::swap(S, g_large.S);
    if (yes) {
        ensure_targets();
        ctx->ClearDepthStencilView(depth_dsv, D3D11_CLEAR_DEPTH, 1, 0);
    }
}
static void ensure_targets() {
    int w = (int)(EFB_W * S * ex + 0.5f), h = (int)(EFB_H * S * ey + 0.5f);
    if (efb.w == w && efb.h == h) return;
    rel(efb);
    rel(depth_tex); rel(depth_dsv); rel(depth_srv);
    efb = make_target(w, h, COLOR);
    if (!on_large) {
        rel(normals);
        normals = make_target(w, h, DXGI_FORMAT_R10G10B10A2_UNORM);
    }
    D3D11_TEXTURE2D_DESC dd = {UINT(w), UINT(h), 1, 1, DXGI_FORMAT_R24G8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
    HR(dev->CreateTexture2D(&dd, 0, &depth_tex));
    D3D11_DEPTH_STENCIL_VIEW_DESC dv = {DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_DSV_DIMENSION_TEXTURE2D};
    HR(dev->CreateDepthStencilView(depth_tex, &dv, &depth_dsv));
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {DXGI_FORMAT_R24_UNORM_X8_TYPELESS, D3D11_SRV_DIMENSION_TEXTURE2D};
    sv.Texture2D.MipLevels = 1;
    HR(dev->CreateShaderResourceView(depth_tex, &sv, &depth_srv));
    float black[4] = {};
    ctx->ClearRenderTargetView(efb.rtv, black);
    ctx->ClearDepthStencilView(depth_dsv, D3D11_CLEAR_DEPTH, 1, 0);
}

static Target& copy_target(Copy& c, int side) {
    int w = (int)(c.w * S * (c.wide ? ex : 1) + 0.5f), h = (int)(c.h * S * (c.wide ? ey : 1) + 0.5f);
    Target& t = c.t[side];
    if (t.w != w || t.h != h) {
        rel(t);
        t = make_target(w, h, COLOR);
        float black[4] = {};
        ctx->ClearRenderTargetView(t.rtv, black);
    }
    return t;
}
static ID3D11ShaderResourceView* copy_srv(Copy& c) {
    Target& t = c.t[c.fresh ? !c.front : c.front];
    if (t.srv) return t.srv;  // drawn with the other set, perhaps
    return copy_target(c, c.fresh ? !c.front : c.front).srv;
}

// Constants of all draws in one buffer, sent at once: hundreds of small ones take too long.
template <class T> constexpr UINT step() { return (sizeof(T) + 255) / 256 * 256; }
template <class T> static T& block(std::vector<u8>& all, size_t i) { return *(T*)(all.data() + i * step<T>()); }
static void store_blocks(Store& s, const std::vector<u8>& all) {
    if (all.empty()) return;
    if (all.size() > s.room) {
        rel(s.b);
        s.room = (u32)all.size() * 5 / 4 / 256 * 256 + 256;
        s.b = make_buffer(s.room, D3D11_BIND_CONSTANT_BUFFER, 0, D3D11_USAGE_DYNAMIC);
    }
    upload(s.b, all.data(), (u32)all.size());
}
void bind_vs(const Store& s, u32 at) { UINT from = at * step<VsBlock>() / 16, n = step<VsBlock>() / 16; ctx1->VSSetConstantBuffers1(0, 1, &s.b, &from, &n); }
void bind_ps(const Store& s, u32 at) { UINT from = at * step<PsBlock>() / 16, n = step<PsBlock>() / 16; ctx1->PSSetConstantBuffers1(0, 1, &s.b, &from, &n); }

bool store(Store& s, u32 bind, const void* data, size_t bytes) {
    bool grow = bytes > s.room;
    if (grow) {
        rel(s.b);
        s.room = (u32)(bytes + bytes / 4 + 0xFFFF) & ~0xFFFFu;
        s.b = make_buffer(s.room, bind, 0, D3D11_USAGE_DEFAULT);
    }
    D3D11_BOX part = {0, 0, 0, (UINT)bytes, 1, 1};
    if (bytes) ctx->UpdateSubresource(s.b, 0, &part, data, 0, 0);
    return grow;
}

// First use of a frame: hands its vertices and constants to the graphics card. After that a replay only binds them.
static void prepare(Frame& f) {
    static std::vector<u8> all;
    if (!f.ready) {
        store(f.vb, D3D11_BIND_VERTEX_BUFFER, f.v.data(), f.v.size() * sizeof(Vtx));
        store(f.vb_old, D3D11_BIND_VERTEX_BUFFER, f.old.data(), f.old.size() * sizeof(Prev));
        store(f.ib, D3D11_BIND_INDEX_BUFFER, f.idx.data(), f.idx.size() * 4);
        float back[3][4];  // this frame's view space -> the previous frame's
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) back[i][j] = f.cam[j][i];  // the camera's movement is a rotation and a shift
        for (int i = 0; i < 3; i++) back[i][3] = -(back[i][0] * f.cam[0][3] + back[i][1] * f.cam[1][3] + back[i][2] * f.cam[2][3]);
        all.resize(f.vpairs.size() * step<VsBlock>());
        for (size_t i = 0; i < f.vpairs.size(); i++) {
            VsBlock& b = block<VsBlock>(all, i);
            const Pair& p = f.vpairs[i];
            b.now = f.vs[p.now];
            const VsConst& o = p.before >= 0 ? f.vs_old[p.before] : b.now;
            memcpy(b.tex, o.tex, sizeof b.tex);
            memcpy(b.post, o.post, sizeof b.post);
            memcpy(b.proj, o.reg[8], sizeof b.proj);
            if (p.before >= 0) {  // texture movement that wrapped around, or rows that hold something else now
                for (int r = 0; r < 64; r++) {
                    if (!(p.rows >> r & 1) && fabsf(b.tex[r][3] - b.now.tex[r][3]) > 0.4f) memcpy(b.tex[r], b.now.tex[r], 16);
                    if (fabsf(b.post[r][3] - b.now.post[r][3]) > 0.4f) memcpy(b.post[r], b.now.post[r], 16);
                }
                if (memcmp(&b.proj[1][2], &b.now.reg[9][2], 4)) memcpy(b.proj, b.now.reg[8], sizeof b.proj);
            } else if (p.cam)
                for (int r = 0; r < 62; r++) {
                    if (!(p.rows >> r & 1) || (r && p.rows >> (r - 1) & 1 && r % 3)) continue;
                    float m[3][4];
                    for (int y = 0; y < 3; y++)
                        for (int x = 0; x < 4; x++) m[y][x] = back[y][0] * b.now.tex[r][x] + back[y][1] * b.now.tex[r + 1][x] + back[y][2] * b.now.tex[r + 2][x] + (x == 3 ? back[y][3] : 0);
                    memcpy(b.tex[r], m, sizeof m);
                    r += 2;
                }
        }
        store_blocks(f.vcb, all);
    }
    if (!f.ready || f.fit[0] != ex || f.fit[1] != ey) {
        std::vector<const Draw*> user(f.ppairs.size());
        for (const Draw& d : f.draws) user[d.pblock] = &d;
        all.resize(f.ppairs.size() * step<PsBlock>());
        for (size_t i = 0; i < f.ppairs.size(); i++) {
            PsBlock& b = block<PsBlock>(all, i);
            const Pair& p = f.ppairs[i];
            b.now = f.ps[p.now];
            const PsConst& o = p.before >= 0 ? f.ps_old[p.before] : b.now;
            memcpy(b.col, o.col, sizeof b.col);
            memcpy(b.konst, o.konst, sizeof b.konst);
            for (int t = 0; t < 8; t++) {  // the world looks up pictures of the screen by the console's screen position
                bool w = user[i] && (user[i]->kind == K_WORLD || user[i]->kind == K_HUD) && user[i]->copy[t] && user[i]->copy[t]->wide;
                b.now.dim[t][2] = w ? 1 / ex : 1;
                b.now.dim[t][3] = w ? 1 / ey : 1;
            }
        }
        store_blocks(f.pcb, all);
        f.fit[0] = ex;
        f.fit[1] = ey;
    }
    if (!f.ready && fx_wanted()) fx_prepare(f);
    f.ready = true;
}

// The game measures the picture's brightness from a small copy; its CPU gets that one frame later.
struct Readback { CopyRef c; ID3D11Texture2D* t; int s; };
static std::vector<Readback> g_reads;
static void read_later(const CopyRef& c, ID3D11Texture2D* src) {
    D3D11_TEXTURE2D_DESC d;
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Readback r = {c, 0, S};
    HR(dev->CreateTexture2D(&d, 0, &r.t));
    ctx->CopyResource(r.t, src);
    g_reads.push_back(r);
}
static void finish_reads() {
    for (auto& r : g_reads) {
        const int S = r.s;
        D3D11_MAPPED_SUBRESOURCE m;
        HR(ctx->Map(r.t, 0, D3D11_MAP_READ, 0, &m));
        u8* out = gptr(r.c->addr);
        for (u32 by = 0; by < r.c->h; by += 4)
            for (u32 bx = 0; bx < r.c->w; bx += 8)
                for (u32 i = 0; i < 32; i++) {
                    u32 x = bx + (i & 7), y = by + (i >> 3), sum = 0, n = S * S;
                    if (x < r.c->w && y < r.c->h)
                        for (u32 k = 0; k < n; k++) sum += ((u8*)m.pData)[(y * S + k / S) * m.RowPitch + (x * S + k % S) * 4];
                    *out++ = (u8)(sum / n);
                }
        ctx->Unmap(r.t, 0);
        r.t->Release();
    }
    g_reads.clear();
}

static void run_copy(Frame& f, const CopyOp& c, bool first) {
    // where the copied part of the console's screen lies on ours
    float x = (float)c.x * S, y = (float)c.y * S, w = (float)c.w * S, h = (float)c.h * S;
    if (c.x == 0 && c.y == 0) { if (c.w >= 600 && c.h >= 400) { w *= ex; h *= ey; } }
    else { x += (ex - 1) * EFB_W / 2 * S; y += (ey - 1) * f.pic_h / 2 * S; }
    if (c.to) {
        Copy& k = *c.to;
        Target& t = copy_target(k, !k.front);
        QuadConst q = {{x / efb.w, y / efb.h, w / efb.w, h / efb.h}};
        q.mode = c.mode;
        q.opaque = c.opaque;
        ctx->OMSetBlendState(0, 0, 0xFFFFFFFF);
        ctx->OMSetDepthStencilState(0, 0);
        quad(t.rtv, 0, 0, 0, (float)t.w, (float)t.h, ps_copy, c.depth ? depth_srv : efb.srv, q);
        k.fresh = true;
        if (k.ram && first) read_later(c.to, t.tex);
    }
    if (c.clear) {
        ctx->OMSetBlendState(c.cblend, 0, 0xFFFFFFFF);
        ctx->OMSetDepthStencilState(c.cdepth, 0);
        QuadConst q = {{0, 0, 1, 1}};
        memcpy(q.color, c.color, sizeof q.color);
        q.depth = c.z;
        quad(efb.rtv, depth_dsv, x, y, w, h, ps_clear, 0, q);
    }
}

// How far each point of the scene has moved since the picture before: the drawings that left their depth, once more.
static ID3D11PixelShader *ps_motion, *ps_depth;
static void draw_motion(Frame& f, int end, ID3D11Buffer** vbs) {
    static ID3D11DepthStencilState* shown;
    if (!shown) {
        D3D11_DEPTH_STENCIL_DESC d = {TRUE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_LESS_EQUAL};
        HR(dev->CreateDepthStencilState(&d, &shown));
        ps_motion = make_ps(HLSL_MOTION, "ps_motion");
        ps_depth = make_ps(HLSL_QUAD, "ps_depth");
    }
    float none[4] = {};
    UINT stride[2] = {sizeof(Vtx), sizeof(Prev)}, off[2] = {0, 0};
    ctx->ClearRenderTargetView(g_up.motion.t.rtv, none);
    ctx->OMSetRenderTargets(1, &g_up.motion.t.rtv, depth_dsv);
    ctx->OMSetBlendState(0, 0, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(shown, 0);
    ctx->IASetVertexBuffers(0, 2, vbs, stride, off);
    ctx->IASetIndexBuffer(f.ib.b, DXGI_FORMAT_R32_UINT, 0);
    ctx->IASetInputLayout(layout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_gx, 0, 0);
    ctx->VSSetConstantBuffers(1, 1, &cb_view[3]);
    ctx->PSSetShader(ps_motion, 0, 0);
    D3D11_VIEWPORT vp = {0, 0, (float)efb.w, (float)efb.h, 0, 1};
    D3D11_RECT all = {0, 0, efb.w, efb.h};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetScissorRects(1, &all);
    const Draw* p = 0;
    for (int n = 0; n < end; n++) {
        if (f.ops[n].copy) continue;
        const Draw& d = f.draws[f.ops[n].at];
        if (d.kind != K_WORLD || d.flat || d.topo || (d.blended && !d.zwrite)) continue;
        if (!p || p->vblock != d.vblock) bind_vs(f.vcb, d.vblock);
        if (!p || p->raster != d.raster) ctx->RSSetState(d.raster);
        ctx->DrawIndexed(d.ni, d.i0, (s32)d.v0);
        p = &d;
    }
    ctx->OMSetRenderTargets(0, 0, 0);
}
static void follow_camera(const Frame& f, float alpha) {
    static float at[3][4];  // of the game's frame, in the world
    static u32 id;
    const VsConst& c = f.vs[f.lens];
    float P[6];
    memcpy(P, c.reg[8], 16);
    memcpy(P + 4, c.reg[9], 8);
    Lens& l = g_up.lens;
    g_up.before = l;
    l = {P[5] / (P[4] - 1), P[5] / P[4], 2 * atanf(ey / fabsf(P[2])), efb.w / (float)efb.h};
    float px = P[0] / ex, py = P[2] / ey, z = P[4] * c.depth[0] - c.depth[1], w = P[5] * c.depth[0];
    float proj[16] = {px, 0, 0, 0, 0, py, 0, 0, P[1] / ex, P[3] / ey, z, -1, 0, 0, w, 0};
    float back[16] = {1 / px, 0, 0, 0, 0, 1 / py, 0, 0, 0, 0, 0, 1 / w, P[1] / P[0], P[3] / P[2], -1, z / w};
    memcpy(l.proj, proj, 64);
    memcpy(l.back, back, 64);
    auto join = [](const float a[3][4], const float b[3][4], float o[3][4]) {
        for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0);
    };
    float to[3][4], m[3][4], t[3][4];
    if (!id) for (int i = 0; i < 3; i++) at[i][i] = 1;
    if (id != f.id && !f.cut && invert(f.cam, to)) { join(at, to, t); memcpy(at, t, sizeof t); }
    id = f.id;
    if (!invert(f.cam, to)) return;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++) m[i][j] = to[i][j] * (1 - alpha) + (i == j) * alpha;
    if (invert(m, t)) join(at, t, l.pose);
}
// The scene is complete: it goes to the upscaler, and all that follows is drawn on the large picture.
static bool g_scene_before;
static void enlarge(Frame& f, int end, ID3D11Buffer** vbs) {
    const D3D12_RESOURCE_STATES in = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    int n = large_size(), w = (int)(EFB_W * n * ex + 0.5f), h = (int)(EFB_H * n * ey + 0.5f);
    if (g_up.color.t.w != efb.w || g_up.color.t.h != efb.h) {
        make_shared(g_up.color, efb.w, efb.h, COLOR, in);
        make_shared(g_up.depth, efb.w, efb.h, DXGI_FORMAT_R32_FLOAT, in);
        make_shared(g_up.motion, efb.w, efb.h, DXGI_FORMAT_R16G16_FLOAT, in);
    }
    if (g_up.out.t.w != w || g_up.out.t.h != h) make_shared(g_up.out, w, h, COLOR, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    for (Shared* s : {&g_up.color, &g_up.depth, &g_up.motion}) lend(*s);
    draw_motion(f, end, vbs);
    QuadConst q = {{0, 0, 1, 1}};
    ctx->OMSetDepthStencilState(0, 0);
    quad(g_up.depth.t.rtv, 0, 0, 0, (float)efb.w, (float)efb.h, ps_depth, depth_srv, q);
    ctx->OMSetRenderTargets(0, 0, 0);
    if (up_on()) ctx->CopyResource(g_up.color.t.tex, efb.tex);
    for (Shared* s : {&g_up.color, &g_up.depth, &g_up.motion}) give_back(*s);
    ctx->Flush();
    if (!up_on()) return;
    bool ok = up_run();
    Target small = efb;
    ID3D11DepthStencilView* small_depth = depth_dsv;
    use_large(true);
    if (ok) {
        lend(g_up.out);
        ctx->CopyResource(efb.tex, g_up.out.t.tex);
        give_back(g_up.out);
    } else quad(efb.rtv, 0, 0, 0, (float)efb.w, (float)efb.h, ps_copy, small.srv, q);
    for (size_t n = end; n < f.ops.size(); n++) {  // the game empties the picture at its end, which the small one will not see
        if (!f.ops[n].copy || !f.copies[f.ops[n].at].clear) continue;
        const CopyOp& c = f.copies[f.ops[n].at];
        ctx->ClearRenderTargetView(small.rtv, c.color);
        ctx->ClearDepthStencilView(small_depth, D3D11_CLEAR_DEPTH, c.z, 0);
        break;
    }
}

static void draw_window(Frame& f, ID3D11RenderTargetView* to, ID3D11ShaderResourceView* from, int w0, int h0, int fps);
static void draw_bare(Frame& f) {  // what the window would show without the interface
    float black[4] = {};
    if (g_up.bare.t.w != back_w || g_up.bare.t.h != back_h)
        make_shared(g_up.bare, back_w, back_h, g_set.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    lend(g_up.bare);
    ctx->ClearRenderTargetView(g_up.bare.t.rtv, black);
    ctx->OMSetRenderTargets(0, 0, 0);
    draw_window(f, g_up.bare.t.rtv, efb.srv, efb.w, efb.h, -1);
    ctx->OMSetRenderTargets(0, 0, 0);
    give_back(g_up.bare);
}
static int light_size() {  // how many of the picture's points one of the added lighting covers
    static const int by[4][7] = {{1, 1, 2, 3, 4, 5, 6}, {1, 1, 2, 2, 3, 3, 4}, {1, 1, 1, 2, 2, 2, 3}, {1, 1, 1, 1, 1, 1, 1}};
    return by[g_set.fx_res][S];
}
static float film_zoom(const Frame& f) { return f.film && g_set.film_fill ? fminf(fmaxf(ex, ey), 1.4f) : 1; }  // not more, or too much would be cut off
static void replay(Frame& f, float alpha, bool first) {
    if (g_12.on) fg_begin();
    use_large(false);
    if (g_set.scale != S) S = g_set.scale;
    ensure_targets();
    int scene_end = 0;  // number of the operation after the last one of the 3D scene
    if ((up_on() || fg_on()) && !f.menu && f.fx_at >= 0)
        for (int n = (int)f.ops.size(); n-- && !scene_end;) if (!f.ops[n].copy && f.draws[f.ops[n].at].kind == K_WORLD) scene_end = n + 1;
    static struct { u32 id; float alpha; double at; } before;
    float was = alpha;
    if (scene_end) {
        double now = real_seconds();
        g_up.reset = !g_scene_before || f.cut || f.id < before.id || f.id - before.id > 2;
        if (!g_up.reset) was = before.alpha - (float)(f.id - before.id);
        g_up.ms = (float)(now - before.at) * 1000;
        g_up.ms = g_up.ms < 1 ? 1 : g_up.ms > 100 ? 100 : g_up.ms;
        before = {f.id, alpha, now};
        if (up_on()) up_jitter(EFB_W * S, EFB_W * large_size(), g_up.jitter);
        else g_up.jitter[0] = g_up.jitter[1] = 0;
        follow_camera(f, alpha);
    }
    g_scene_before = g_up.scene = scene_end;
    bool bare = !scene_end || !fg_on();
    if (up_on() && !scene_end) use_large(true);  // menus and films
    if (first) finish_reads();
    prepare(f);
    for (auto& c : f.used) c->fresh = false;
    for (auto& c : f.copies) if (c.to) c.to->fresh = false;
    float fx = (ex - 1) * EFB_W / 2, fy = (ey - 1) * f.pic_h / 2;  // extra picture on each side, in console pixels
    View v = {alpha, 0, 0, 0, {1, 1}};
    v.was = alpha;
    upload(cb_view[0], &v, sizeof v);
    v.was = was;
    if (scene_end) { v.jitter[0] = 2 * g_up.jitter[0] / efb.w; v.jitter[1] = -2 * g_up.jitter[1] / efb.h; }
    v.scale[0] = 1 / ex;
    v.scale[1] = 1 / ey;
    v.offset[1] = (1 - 1 / ey) * (1 - f.pic_h / (float)EFB_H);
    memcpy(v.sun, f.sun, 12);
    v.sun[3] = f.sun[0] || f.sun[1] || f.sun[2] ? 1.0f : 0;
    v.relief = f.menu ? 0 : g_set.relief / 100.0f;
    v.gloss = f.menu ? 0 : g_set.gloss / 100.0f;
    v.surf = 0.5f;
    upload(cb_view[1], &v, sizeof v);
    v.surf = 1;
    upload(cb_view[3], &v, sizeof v);
    v.surf = 2;
    upload(cb_view[4], &v, sizeof v);
    const View scene = v;
    bool lighting = fx_wanted() && f.fx_at >= 0;
    if (lighting) { float none[4] = {}; ctx->ClearRenderTargetView(normals.rtv, none); }
    int targets = 0;
    float ax = f.aim[2], ay = f.aim[3];
    if (!getenv("DC_AUTO") && GetForegroundWindow() == g_window) pointer_now(ax, ay);
    v = {1, 0, 0, 0, {1 / ex, 1 / ey}, {(ax - f.aim[0]) / ex, v.offset[1] - (ay - f.aim[1]) * f.pic_h / EFB_H / ey}};  // the crosshair does not wait for the game
    upload(cb_view[2], &v, sizeof v);

    UINT stride[2] = {sizeof(Vtx), sizeof(Prev)}, off[2] = {0, 0};
    ID3D11Buffer* vbs[2] = {f.vb.b, f.vb_old.b};
    static const D3D11_PRIMITIVE_TOPOLOGY topo[] = {D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D11_PRIMITIVE_TOPOLOGY_LINELIST, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST};
    const Draw* p = 0;
    for (size_t n = 0; n < f.ops.size(); n++) {
        const Op& o = f.ops[n];
        if (scene_end && (int)n == scene_end) { enlarge(f, scene_end, vbs); p = 0; }
        if (!bare && (int)n >= scene_end && (o.copy ? n + 1 == f.ops.size() : f.draws[o.at].kind == K_HUD || f.draws[o.at].cross)) { draw_bare(f); bare = true; p = 0; }
        if (lighting && (int)n == f.fx_at) { fx_run(f, scene, efb, depth_srv, normals, light_size()); p = 0; }
        if (o.copy) { run_copy(f, f.copies[o.at], first); p = 0; continue; }
        const Draw& d = f.draws[o.at];
        if (lighting && g_set.rt_shadows && scene.sun[3] && d.kind == K_OFF && d.zwrite && !d.blended) continue;  // the game's own shadows make room
        int want = lighting && d.kind == K_WORLD && !d.blended && !d.flat ? 2 : 1;
        if (!p || want != targets) {
            ID3D11RenderTargetView* rt[2] = {efb.rtv, normals.rtv};
            ctx->OMSetRenderTargets(want, rt, depth_dsv);
            targets = want;
        }
        if (!p) {
            ctx->IASetVertexBuffers(0, 2, vbs, stride, off);
            ctx->IASetIndexBuffer(f.ib.b, DXGI_FORMAT_R32_UINT, 0);
            ctx->IASetInputLayout(layout);
            ctx->VSSetShader(vs_gx, 0, 0);
        }
        if (!p || p->vblock != d.vblock) bind_vs(f.vcb, d.vblock);
        if (!p || p->pblock != d.pblock) bind_ps(f.pcb, d.pblock);
        if (!p || p->shader != d.shader) ctx->PSSetShader(d.shader->get(), 0, 0);
        if (!p || p->topo != d.topo) ctx->IASetPrimitiveTopology(topo[d.topo]);
        if (!p || p->blend != d.blend) ctx->OMSetBlendState(d.blend, 0, 0xFFFFFFFF);
        if (!p || p->depth != d.depth) ctx->OMSetDepthStencilState(d.depth, 0);
        if (!p || p->raster != d.raster) ctx->RSSetState(d.raster);
        if (!p || memcmp(p->srv, d.srv, sizeof d.srv) || memcmp(p->copy, d.copy, sizeof d.copy)) {
            ID3D11ShaderResourceView* srv[8];
            for (int i = 0; i < 8; i++) srv[i] = d.copy[i] ? copy_srv(*d.copy[i]) : d.srv[i];
            ctx->PSSetShaderResources(0, 8, srv);
        }
        if (!p || memcmp(p->smp, d.smp, sizeof d.smp)) ctx->PSSetSamplers(0, 8, d.smp);
        if (!p || p->kind != d.kind || p->blended != d.blended || p->moving != d.moving || d.kind == K_HUD || p->cross || d.cross || memcmp(p->scissor, d.scissor, sizeof d.scissor)) {
            float sx = 0, sy = 0;
            D3D11_VIEWPORT vp = {0, 0, (float)(EFB_W * S), (float)(EFB_H * S), 0, 1};
            if (d.kind == K_WORLD || d.kind == K_FULL || d.cross) { vp.Width = (float)efb.w; vp.Height = (float)efb.h; sx = fx; sy = fy; }
            else if (d.kind == K_HUD) {
                float k = f.menu || !d.flat ? 0 : g_set.hud / 100.0f;
                if (d.side[0] == 3) k = 0;
                sx = fx + k * fx * d.side[0];
                sy = fy + k * fy * d.side[1];
                if (f.menu && !f.boxed) { sx += d.mid[0] * (ex - 1); sy += d.mid[1] * (ey - 1); }  // the menu spreads out, its parts keep their shape
                if (d.side[0] == 2) { vp.Width *= ex; sx = 0; }  // a bar across the whole width keeps reaching both sides
                if (d.side[1] == 2) { vp.Height *= ey; sy = 0; }
                if (d.side[0] == 3) {
                    float z = film_zoom(f);
                    vp.Width *= z; vp.Height *= z;
                    sx = fx - (z - 1) * EFB_W / 2;
                    sy = fy - (z - 1) * f.pic_h / 2;
                }
                vp.TopLeftX = sx * S;
                vp.TopLeftY = sy * S;
            }
            ctx->RSSetViewports(1, &vp);
            const s32* c = d.scissor;
            D3D11_RECT r = {LONG((c[0] + sx) * S), LONG((c[1] + sy) * S), LONG((c[2] + sx) * S), LONG((c[3] + sy) * S)};
            if (d.kind == K_HUD && d.side[0] == 2) { r.left = 0; r.right = efb.w; }
            if (d.kind == K_HUD && d.side[1] == 2) { r.top = 0; r.bottom = efb.h; }
            if (d.kind != K_OFF && c[0] <= 0 && c[1] <= 0 && c[2] >= EFB_W && c[3] >= (s32)f.pic_h) r = {0, 0, efb.w, efb.h};
            ctx->RSSetScissorRects(1, &r);
            ID3D11Buffer* view = cb_view[d.cross ? 2 : d.kind != K_WORLD ? 0 : d.blended || d.flat ? 1 : d.moving ? 4 : 3];
            ctx->VSSetConstantBuffers(1, 1, &view);
            ctx->PSSetConstantBuffers(1, 1, &view);
        }
        ctx->DrawIndexed(d.ni, d.i0, (s32)d.v0);
        g_draws++;
        p = &d;
    }
    ID3D11ShaderResourceView* none[8] = {};
    ctx->PSSetShaderResources(0, 8, none);
}

// ---------------------------------------------------------------- the window
void save_bmp(ID3D11Texture2D* src, const char* path) {
    D3D11_TEXTURE2D_DESC d;
    src->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* t;
    HR(dev->CreateTexture2D(&d, 0, &t));
    ctx->CopyResource(t, src);
    D3D11_MAPPED_SUBRESOURCE m;
    HR(ctx->Map(t, 0, D3D11_MAP_READ, 0, &m));
    if (FILE* f = fopen(path, "wb")) {
        BITMAPFILEHEADER fh = {0x4D42, 54 + d.Width * d.Height * 4, 0, 0, 54};
        BITMAPINFOHEADER ih = {40, (LONG)d.Width, -(LONG)d.Height, 1, 32};
        fwrite(&fh, 14, 1, f);
        fwrite(&ih, 40, 1, f);
        std::vector<u32> row(d.Width);
        for (u32 y = 0; y < d.Height; y++) {
            const u32* s = (const u32*)((u8*)m.pData + y * m.RowPitch);
            if (d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT)  // as seen on an ordinary screen, brighter parts clipped
                for (u32 x = 0; x < d.Width; x++) {
                    row[x] = 0xFF000000;
                    for (int k = 0; k < 3; k++) {
                        u16 h = ((const u16*)(s + x * 2))[k];
                        float v = h & 0x8000 ? 0 : ldexpf((h & 1023) / 1024.0f + (h >> 10 ? 1 : 0), (h >> 10 ? h >> 10 : 1) - 15);
                        row[x] |= (u32)(powf(fminf(1, v * 80 / g_set.hdr_white), 1 / 2.2f) * 255) << (16 - k * 8);
                    }
                }
            else for (u32 x = 0; x < d.Width; x++) row[x] = (s[x] & 0xFF00FF00) | (s[x] >> 16 & 255) | (s[x] & 255) << 16;
            fwrite(row.data(), 4, d.Width, f);
        }
        fclose(f);
    }
    ctx->Unmap(t, 0);
    t->Release();
}

static u32 g_pictures;  // shown so far
static bool fit_window() {  // false while the window is minimised
    RECT rc;
    GetClientRect(g_window, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return false;
    float x, y, w, h;
    picture_rect((float)rc.right, (float)rc.bottom, x, y, w, h, ex, ey);
    g_shape[0] = ex;
    g_shape[1] = ey;
    if (rc.right == back_w && rc.bottom == back_h && back_rtv) return true;
    ctx->OMSetRenderTargets(0, 0, 0);
    if (g_12.on) {
        for (int i = 0; i < 3; i++) { rel(g_12.rtv[i]); rel(g_12.tex[i]); }
        ctx->Flush();
        if (fg_on()) fg_resize();
        wait_12();  // the old pictures may still be in use
        HR(swap->ResizeBuffers(3, rc.right, rc.bottom, DXGI_FORMAT_UNKNOWN, g_12.flags));
        D3D11_RESOURCE_FLAGS use = {D3D11_BIND_RENDER_TARGET};
        for (int i = 0; i < 3; i++) {
            ID3D12Resource* r;
            HR(swap->GetBuffer(i, __uuidof(ID3D12Resource), (void**)&r));
            HR(g_12.on->CreateWrappedResource(r, &use, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT, __uuidof(ID3D11Resource), (void**)&g_12.tex[i]));
            HR(dev->CreateRenderTargetView(g_12.tex[i], 0, &g_12.rtv[i]));
            r->Release();
        }
        back_rtv = g_12.rtv[0];  // show() takes the one whose turn it is
    } else {
        rel(back_rtv);
        back_rtv = 0;
        HR(swap->ResizeBuffers(3, rc.right, rc.bottom, DXGI_FORMAT_UNKNOWN, 0));
        ID3D11Texture2D* bb;
        HR(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb));
        HR(dev->CreateRenderTargetView(bb, 0, &back_rtv));
        bb->Release();
    }
    back_w = rc.right;
    back_h = rc.bottom;
    return true;
}
// The finished picture on the window, with the player's picture settings.
static void draw_window(Frame& f, ID3D11RenderTargetView* to, ID3D11ShaderResourceView* from, int w0, int h0, int fps) {
    float x, y, w, h, a, b;
    picture_rect((float)back_w, (float)back_h, x, y, w, h, a, b);
    QuadConst q = {{0, 0, 1, 1}, {g_set.brightness / 100.0f, g_set.contrast / 100.0f, 100.0f / g_set.gamma, g_set.saturation / 100.0f}};
    q.mode = fps;
    q.opaque = g_set.pixelated;
    q.soft = g_set.fxaa && !up_on();
    q.extra[0] = 1.0f / w0;
    q.extra[1] = 1.0f / h0;
    q.extra[2] = g_set.sharpen / 100.0f;
    q.look[0] = g_set.vignette / 100.0f;
    q.look[1] = g_set.grain / 100.0f;
    q.look[2] = g_set.warmth / 100.0f;
    q.look[3] = g_pictures % 256 + 1.0f;
    q.wide[0] = f.boxed ? fmaxf(1, ex / film_zoom(f)) : 1;
    q.wide[1] = f.boxed ? fmaxf(1, ey / film_zoom(f)) : 1;
    q.wide[2] = hdr ? g_set.hdr_white / 80.0f : 0;
    q.wide[3] = fmaxf(1, (float)g_set.hdr_peak / g_set.hdr_white);
    ctx->OMSetBlendState(0, 0, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(0, 0);
    quad(to, 0, x, y, w, h, ps_present, from, q);
}
static void show(Frame& f, int fps, const char* shot) {
    float black[4] = {};
    UINT turn = g_12.on ? g_12.swap->GetCurrentBackBufferIndex() : 0;
    if (g_12.on) { g_12.on->AcquireWrappedResources(&g_12.tex[turn], 1); back_rtv = g_12.rtv[turn]; }
    ctx->ClearRenderTargetView(back_rtv, black);
    if (f.out) {
        Target& t = copy_target(*f.out, f.out->fresh ? !f.out->front : f.out->front);
        draw_window(f, back_rtv, t.srv, t.w, t.h, g_set.show_fps ? fps : -1);
    }
    if (shot) {  // what the player sees, after the picture settings
        ID3D11Texture2D* bb;
        if (g_12.on) HR(g_12.tex[turn]->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&bb));
        else HR(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb));
        save_bmp(bb, shot);
        bb->Release();
    }
    if (g_12.on) {
        ctx->OMSetRenderTargets(0, 0, 0);
        g_12.on->ReleaseWrappedResources(&g_12.tex[turn], 1);
        ctx->Flush();
    }
    if (fg_on()) {
        float r[4], a, b;
        picture_rect((float)back_w, (float)back_h, r[0], r[1], r[2], r[3], a, b);
        fg_present(swap, g_set.vsync, r, g_set.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM);
    } else swap->Present(g_set.vsync, 0);
    if (g_12.turn) WaitForSingleObject(g_12.turn, 100);  // DirectX 11 waits by itself (SetMaximumFrameLatency)
    static const char* smoke = getenv("DC_SMOKE");  // the launcher's test of a fresh build: hidden, over after so many pictures
    if (++g_pictures == (smoke ? (u32)atoi(smoke) : 0)) { logf("smoke test passed\n"); TerminateProcess(GetCurrentProcess(), 0); }
}

// ---------------------------------------------------------------- pacing
static std::mutex g_lock;
static std::condition_variable g_taken, g_pushed;
static std::deque<Frame*> g_queue;   // recorded, not drawn yet
static std::vector<Frame*> g_done;
static u32 g_newest;

Frame* render_recycle() {
    std::lock_guard<std::mutex> lk(g_lock);
    Frame* f = 0;
    for (size_t i = 0; i < g_done.size(); i++)
        if (g_done[i]->id != g_newest) { f = g_done[i]; g_done.erase(g_done.begin() + i); break; }  // the recorder still compares with the newest
    if (!f) return new Frame;
    for (auto* s : f->held) s->Release();
    f->held.clear(); f->used.clear(); f->v.clear(); f->old.clear(); f->idx.clear(); f->vs.clear(); f->ps.clear();
    f->draws.clear(); f->copies.clear(); f->ops.clear();
    f->out.reset();
    f->ready = false;
    f->nodes.clear(); f->tris.clear(); f->prevs.clear();
    f->leaves[0] = f->leaves[1] = 0;
    return f;
}
void render_push(Frame* f) {
    std::unique_lock<std::mutex> lk(g_lock);
    g_taken.wait(lk, [] { return g_queue.size() < 3; });
    f->came = real_seconds();
    g_queue.push_back(f);
    g_newest = f->id;
    lk.unlock();
    g_pushed.notify_one();
}
static void render_thread() {
    Frame* f = 0;
    double began = 0, span = 1 / 30.0, period = span, came = 0, next = 0, log_at = 0, fps_at = 0;
    u32 log_pics = 0, log_games = 0, log_draws = 0, games = 0, fps_pics = 0;
    int fps = 0, shot_every = getenv("DC_SHOTS") ? atoi(getenv("DC_SHOTS")) : 0, burst_at = 0, burst_n = 0;
    double t_replay = 0, t_show = 0;
    if (const char* b = getenv("DC_BURST")) sscanf(b, "%d:%d", &burst_at, &burst_n);  // DC_BURST=guest second:n saves n game frames from there on, in four steps each
    u32 shot_at = shot_every;
    float last_alpha = -1, last_aim[2] = {0, 0};
    for (;;) {
        bool first = false;
        {
            std::unique_lock<std::mutex> lk(g_lock);
            // The next frame starts when the way to this one is over, or when newer ones are already waiting.
            auto due = [&] { return !g_queue.empty() && (!g_set.fps || g_queue.size() > 1 || real_seconds() >= began + span); };
            if (!f || last_alpha >= 1) g_pushed.wait_for(lk, std::chrono::milliseconds(!f ? 100 : 4), due);
            if (due()) {
                Frame* n = g_queue.front();
                g_queue.pop_front();
                // The game's frames come unevenly, but must move evenly: they take the average time, corrected a little so that the next one is ready 4 ms before its turn.
                double now = real_seconds(), turn = began + span, gap = n->came - came, early = turn - n->came;
                came = n->came;
                if (gap > 0.008 && gap < 0.1) period += 0.05 * (gap - period);
                began = early < 0 || now < turn || now - turn > 0.1 ? now : turn;
                early = early < 0 ? 0 : early > 0.1 ? 0.1 : early;
                span = period - 0.1 * (early - 0.004);
                if (f) {
                    for (auto& c : f->copies) if (c.to && c.to->fresh) { c.to->front = !c.to->front; c.to->fresh = false; }
                    g_done.push_back(f);
                }
                f = n;
                first = true;
                games++;
                g_taken.notify_one();
            }
        }
        if (!f || !fit_window()) { Sleep(5); continue; }
        double t = real_seconds();
        float alpha = !g_set.fps || f->cut ? 1 : (float)((t - began) / span);
        alpha = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
        float aim[2] = {0, 0};
        pointer_now(aim[0], aim[1]);
        if (!first && last_alpha >= 1 && alpha >= 1 && !memcmp(aim, last_aim, sizeof aim)) continue;  // nothing would change
        memcpy(last_aim, aim, sizeof aim);
        if (g_set.fps && !g_set.vsync) {  // wait for the next turn; the last millisecond without sleeping, for even steps
            double step = (fg_on() && g_up.scene ? 2.0 : 1.0) / g_set.fps;  // every other picture is generated
            if (next < t - step) next = t;
            while ((t = real_seconds()) < next) { if (next - t > 0.0015) Sleep(1); else YieldProcessor(); }
            next += step;
            if (!f->cut) { alpha = (float)((t - began) / span); alpha = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha; }
        }
        double t0 = real_seconds();
        replay(*f, alpha, first);
        double t1 = real_seconds();
        char shot[64] = "";
        if (shot_every && f->id >= shot_at) { sprintf(shot, "shot_%06u.bmp", f->id); shot_at = (f->id / shot_every + 1) * shot_every; }
        if (first && burst_n > 0 && now_seconds() >= burst_at) {
            burst_n--;
            if (getenv("DC_LOOKS")) {  // the same picture without, with each and with all of the extra effects; again DC_LOOKS seconds later
                burst_at += atoi(getenv("DC_LOOKS"));
                Settings keep = g_set;
                replay(*f, 1, true);
                for (int k = 0; k < 7; k++) {
                    g_set.ao = k == 1 || k == 6 ? keep.ao : 0;
                    g_set.rt_shadows = k == 2 || k == 6 ? keep.rt_shadows : 0;
                    g_set.rt_reflect = k == 3 || k == 6 ? keep.rt_reflect : 0;
                    g_set.shafts = k == 4 || k == 6 ? keep.shafts : 0;
                    g_set.relief = k == 5 || k == 6 ? keep.relief : 0;
                    g_set.gloss = k == 5 || k == 6 ? keep.gloss : 0;
                    sprintf(shot, "burst_%06u_%03d.bmp", f->id, k);
                    replay(*f, 1, false);
                    show(*f, fps, shot);
                    if (getenv("DC_COST")) {  // time on the graphics card for one picture
                        static ID3D11Query* q;
                        D3D11_QUERY_DESC qd = {D3D11_QUERY_EVENT};
                        if (!q) HR(dev->CreateQuery(&qd, &q));
                        auto wait = [&] { ctx->End(q); BOOL done = 0; while (ctx->GetData(q, &done, sizeof done, 0) != S_OK) YieldProcessor(); };
                        wait();
                        double t = real_seconds();
                        for (int i = 0; i < 40; i++) replay(*f, 1, false);
                        wait();
                        logf("cost of look %d: %.2f ms\n", k, (real_seconds() - t) * 25);
                    }
                }
                g_set = keep;
                for (fx_layer = 1; fx_layer < 9; fx_layer++) {
                    if (fx_layer == 8) g_set.relief = g_set.gloss = 0, fx_layer = 11;
                    int layer = fx_layer;
                    if (layer == 11) fx_layer = 1;
                    sprintf(shot, "burst_%06u_%03d.bmp", f->id, 100 + layer);
                    replay(*f, 1, false);
                    show(*f, fps, shot);
                    fx_layer = layer;
                }
                fx_layer = 0;
                g_set = keep;
            } else if (getenv("DC_SHAPES")) {  // one picture in every screen shape, then again DC_SHAPES seconds later
                burst_at += atoi(getenv("DC_SHAPES"));
                int keep = g_set.aspect;
                for (int k : {0, 3, 1, 4, 5, 6}) {
                    g_set.aspect = k;
                    fit_window();
                    sprintf(shot, "burst_%06u_%03d.bmp", f->id, k);
                    replay(*f, 1, true);
                    show(*f, fps, shot);
                }
                g_set.aspect = keep;
                fit_window();
            } else for (int k = 1; k <= 4; k++) {
                sprintf(shot, "burst_%06u_%03d.bmp", f->id, k * 25);
                replay(*f, k / 4.0f, k == 1);
                show(*f, fps, shot);
            }
            *shot = 0;
        }
        show(*f, fps, *shot ? shot : 0);
        t_replay += t1 - t0;
        t_show += real_seconds() - t1;
        last_alpha = alpha;
        t = real_seconds();
        if (t - fps_at >= 0.5) { fps = (int)((g_pictures - fps_pics) * (fg_on() && g_up.scene ? 2 : 1) / (t - fps_at) + 0.5); fps_at = t; fps_pics = g_pictures; }
        if (t - log_at >= 5) {
            logf("[%6.1f s] %.1f fps, game %.1f fps, %u draws/picture, %.2f + %.2f ms\n", now_seconds(), (g_pictures - log_pics) / (t - log_at), (games - log_games) / (t - log_at),
                 g_pictures != log_pics ? (g_draws - log_draws) / (g_pictures - log_pics) : 0, t_replay * 1000 / (g_pictures - log_pics + 1), t_show * 1000 / (g_pictures - log_pics + 1));
            t_replay = t_show = 0;
            log_at = t; log_pics = g_pictures; log_games = games; log_draws = g_draws;
        }
    }
}
void render_start() { std::thread(render_thread).detach(); }
