// Between the recorder (gx.cpp), which turns the GP command stream into frames, and the drawing side (render.cpp),
// which replays each frame as often as the screen wants, moving everything smoothly from the previous frame to it.
#pragma once
#include "runtime.h"
#include <windows.h>
#include <d3d11.h>
#include <future>
#include <memory>
#include <string>
#include <vector>

extern HWND g_window;
extern ID3D11Device* dev;  // free-threaded: both sides create objects with it; only render.cpp touches the context
#define HR(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) die("D3D11 error %08X at %s:%d", (u32)hr_, __FILE__, __LINE__); } while (0)

enum { EFB_W = 640, EFB_H = 528 };

struct Vtx {
    float pos[3];
    u32 mtx;             // position matrix row
    float nrm[3][3];     // normal, tangent, binormal
    u32 col[2];
    float uv[8][2];
    u8 tmtx[8];
};
struct Prev { float pos[3]; u32 col; };  // the same vertex one game frame earlier

struct VsConst { float tex[64][4], nrm[32][4], post[64][4]; u32 light[32][4], reg[24][4]; float vp[4], depth[4]; };
struct PsConst { s32 col[4][4], konst[4][4]; float dim[8][4], su[8][4]; s32 ind[6][4]; float fog[4]; s32 fogc[4]; s32 misc[4]; };

// Memory on the graphics card for one kind of data of a frame. It is kept and filled again: making it anew every frame is slow, with DirectX 12 above all.
struct Store { ID3D11Buffer* b = 0; u32 room = 0; };
extern float mip_bias;  // the upscalers want the finer textures of the large picture
void bind_vs(const Store& s, u32 block);
void bind_ps(const Store& s, u32 block);
bool store(Store& s, u32 bind, const void* data, size_t bytes);  // true if the buffer is a new one
struct Target { ID3D11Texture2D* tex; ID3D11RenderTargetView* rtv; ID3D11ShaderResourceView* srv; int w, h; };

// A copy of the EFB. Drawing alternates between two pictures, so that effects which read last frame's copy see the same one in every replay.
struct Copy {
    u32 addr = 0, w = 0, h = 0;
    bool wide = false;   // holds the whole picture, so it widens with the screen shape
    bool ram = false;    // the game's CPU reads this one
    u8 tag[32] = {};
    Target t[2] = {};
    int front = 0;
    bool fresh = false;  // written during the current replay
    ~Copy();
};
typedef std::shared_ptr<Copy> CopyRef;

enum Kind : u8 { K_WORLD, K_FULL, K_OFF, K_HUD };  // seen through the camera, covers the picture, off-screen work, interface
struct Draw {
    u32 v0, nv, i0, ni;
    int topo;            // 0 triangles, 1 lines, 2 points
    int vs, ps;          // index into the frame's constants
    int vblock, pblock;  // pairs of constants, now and before
    const std::shared_future<ID3D11PixelShader*>* shader;  // may still be compiling
    ID3D11ShaderResourceView* srv[8];
    ID3D11SamplerState* smp[8];
    Copy* copy[8];       // instead of srv
    ID3D11BlendState* blend;
    ID3D11DepthStencilState* depth;
    ID3D11RasterizerState* raster;
    s32 scissor[4];      // EFB pixels
    float box[4];        // EFB pixels, for flat drawings
    s8 side[2];          // interface: which edge its group belongs to, -1 left or top, 0 middle, 1 right or bottom, 2 from edge to edge, 3 a film
    float mid[2];        // interface of a menu: middle of its group, from the middle of the picture
    u8 art;              // see wide_art()
    u64 tex_id;          // content of the first textures
    Kind kind;
    u8 cross;            // crosshair part
    bool flat, zwrite, blended;
    bool cutout;         // has holes made by an alpha test
    bool moving;         // not part of the still scenery
    u8 shadow_gen;       // texture coordinate that lays the game's shadow picture over it, or 255
    u32 mean;            // average colour of its first texture
    int old;             // the same drawing in the previous frame, or -1
    int button;          // for the words below a button to point at: that button's drawing, otherwise -1
};
struct CopyOp {
    s32 x, y, w, h;
    CopyRef to;          // null when only clearing
    int mode;            // see ps_copy
    bool opaque, depth, clear, xfb;
    ID3D11BlendState* cblend;
    ID3D11DepthStencilState* cdepth;
    float color[4], z;
};
struct Op { bool copy; u32 at; };
struct Pair { int now, before; bool cam; u64 rows; };  // before -1: hold still, or follow the camera when cam

struct Frame {
    std::vector<Vtx> v;
    std::vector<Prev> old;
    std::vector<u32> idx;
    std::vector<VsConst> vs;
    std::vector<PsConst> ps;
    std::vector<VsConst> vs_old;  // what the previous frame used, copied for the pairs
    std::vector<PsConst> ps_old;
    std::vector<Draw> draws;
    std::vector<CopyOp> copies;
    std::vector<Op> ops;
    std::vector<Pair> vpairs, ppairs;
    std::vector<ID3D11ShaderResourceView*> held;  // released when the frame is recycled
    std::vector<CopyRef> used;
    CopyRef out;                  // the finished picture
    u32 id = 0, pic_h = 456;
    float cam[3][4];              // view space of the previous frame -> this frame
    bool menu = false;            // no 3D scene
    bool boxed = false;           // a film or a still: keeps the console's shape
    bool film = false;
    bool cut = true;              // nothing to move from: first frame or a change of camera
    // for the added lighting, see fx.cpp; all in this frame's view space
    int fx_at = -1;               // number of the operation it comes before, -1 = none
    int lens = 0, lens_ps = 0;    // constants of the drawing whose projection and fog stand for the scene
    bool world = false;           // view is known
    float view[3][4];             // the scene's space -> view space
    float sun[3];                 // towards the light, all 0 = unknown
    std::vector<float> eye_old;   // where the vertices were in the previous frame's view space
    std::vector<float> nodes, tris, prevs;
    u32 leaves[2] = {0, 0}, node1 = 0, tri1 = 0;
    float aim[4] = {};            // pointer position the game used, and where the player really pointed
    double came = 0;              // when it was ready to be drawn
    // drawing side
    bool ready = false;
    Store vb, vb_old, ib;
    Store ray_b[3];
    ID3D11ShaderResourceView* ray[3] = {};
    Store vcb, pcb;  // the constants of all draws, one block after the other
    float fit[2] = {0, 0};        // screen shape the pixel constants were made for
};

void render_start();
void render_push(Frame* f);              // takes over the frame; blocks while drawing is behind
Frame* render_recycle();                 // an old frame to fill again, or a new one
void render_idle_wait();
void save_bmp(ID3D11Texture2D* src, const char* path);
Target make_target(int w, int h, DXGI_FORMAT f);
ID3D11PixelShader* make_ps(const std::string& src, const char* entry);
ID3DBlob* compile(const std::string& src, const char* entry, const char* target);
void rel(IUnknown* p);
u64 hash_bytes(const u8* p, u32 n);

// hdtex.cpp
struct HdJob { u64 key, name; u32 w, h; bool wrap_x, wrap_y, mips; std::vector<u32> px; };
struct HdResult { u64 key, name; ID3D11ShaderResourceView* srv; };
void hd_request(HdJob&& j);
std::vector<HdResult> hd_ready();
std::vector<u32> hd_enlarge(const std::vector<u32>& px, int w, int h);  // twice the size

// prompts.cpp
ID3D11ShaderResourceView* prompt_art(u64 hash, u32 w, u32 h, u32 format, const std::vector<u32>& px);

void bvh_build(Frame& f, const std::vector<float>& eye, bool still);

// fx.cpp
extern ID3D11DeviceContext* ctx;
extern ID3D11VertexShader* vs_gx;
extern ID3D11InputLayout* layout;
struct View {        // cbuffer V of the scene's shaders
    float alpha;     // 0 the previous game frame, 1 this one
    float surf;      // 1 still scenery, 2 something that moves, 0.5 see-through, 0 not part of the scene
    float relief, gloss, scale[2], offset[2], sun[4], light[3][4];
    float lit;       // draw as seen by the light
    float was;       // alpha of the picture shown before, below 0 if that was in an earlier game frame
    float jitter[2]; // small shift of the camera, for the upscalers
};
bool invert(const float m[3][4], float o[3][4]);
void fx_prepare(Frame& f);                                        // once per frame
void fx_run(Frame& f, const View& v, Target& efb, ID3D11ShaderResourceView* depth, Target& normals, int divide);
bool fx_wanted();
extern int fx_layer;
