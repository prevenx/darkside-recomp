// Flipper/Hollywood GPU: parses the GP command stream and records it as frames for render.cpp to draw.
#include "gfx.h"
#include "gx_shaders.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// ---------------------------------------------------------------- GPU registers
static u32 bp[256], bp_mask = 0xFFFFFF;
static u32 cp[256];
static u32 xf[0x1060];
static bool xf_dirty = true, ps_dirty = true, state_dirty = true, tex_dirty = true;
static u32 g_frame, g_tex_epoch;
static u8 g_tlut[1024 * 512 + 0x8000];
static std::atomic<int> g_cap;  // DC_CAP=guest second: log the next whole frame and the one before it

static u32 be32(const u8* p) { return _byteswap_ulong(*(const u32*)p); }
static u32 be16(const u8* p) { return _byteswap_ushort(*(const u16*)p); }
static float f32(u32 v) { float f; memcpy(&f, &v, 4); return f; }

// ---------------------------------------------------------------- vertices
static Frame* cur;                 // being recorded
static u32 batch_v, batch_i;       // where the drawing being collected starts
static int g_topo;  // 0 triangles, 1 lines, 2 points

struct Attr { u32 kind, fmt, count; float scale; u32 array; };  // kind: 0 none, 1 direct, 2 index8, 3 index16
struct VFmt { u32 lo, hi, a, b, c; bool valid; u32 size; u32 mtx_mask; Attr pos, nrm, col[2], tex[8]; bool nbt3; };
static VFmt g_vfmt[8];

static u32 comp_size(u32 fmt) { static const u32 s[] = {1, 1, 2, 2, 4, 4, 4, 4}; return s[fmt]; }
static u32 col_size(u32 fmt) { static const u32 s[] = {2, 3, 4, 2, 3, 4, 4, 4}; return s[fmt]; }

static VFmt& vfmt(u32 n) {
    VFmt& f = g_vfmt[n];
    u32 lo = cp[0x50], hi = cp[0x60], a = cp[0x70 + n], b = cp[0x80 + n], c = cp[0x90 + n];
    if (f.valid && f.lo == lo && f.hi == hi && f.a == a && f.b == b && f.c == c) return f;
    f = {lo, hi, a, b, c, true};
    f.mtx_mask = lo & 0x1FF;
    bool dequant = a >> 30 & 1;
    auto attr = [&](u32 kind, u32 fmt, u32 count, u32 shift, u32 array) {
        float s = fmt >= 4 || (fmt < 2 && !dequant) ? 1.0f : 1.0f / (1u << shift);
        return Attr{kind, fmt, count, s, array};
    };
    f.pos = attr(lo >> 9 & 3, a >> 1 & 7, 2 + (a & 1), a >> 4 & 31, 0);
    u32 nf = a >> 10 & 7;
    f.nrm = {lo >> 11 & 3, nf, a >> 9 & 1 ? 9u : 3u, nf == 1 ? 1 / 64.0f : nf == 3 ? 1 / 16384.0f : 1.0f, 1};
    f.nbt3 = a >> 31 && a >> 9 & 1;
    f.col[0] = {lo >> 13 & 3, a >> 14 & 7, 1, 1, 2};
    f.col[1] = {lo >> 15 & 3, a >> 18 & 7, 1, 1, 3};
    u32 t[8] = {a >> 21 & 0x1FF, b & 0x1FF, b >> 9 & 0x1FF, b >> 18 & 0x1FF,
                (b >> 27 & 15) | (c & 31) << 4, c >> 5 & 0x1FF, c >> 14 & 0x1FF, c >> 23 & 0x1FF};
    for (u32 i = 0; i < 8; i++) f.tex[i] = attr(hi >> (i * 2) & 3, t[i] >> 1 & 7, 1 + (t[i] & 1), t[i] >> 4, 4 + i);
    f.size = _mm_popcnt_u32(f.mtx_mask);
    auto add = [&](const Attr& at, u32 direct) { f.size += at.kind == 0 ? 0 : at.kind == 1 ? direct : at.kind - 1; };
    add(f.pos, f.pos.count * comp_size(f.pos.fmt));
    if (f.nrm.kind > 1 && f.nbt3) f.size += (f.nrm.kind - 1) * 3;
    else add(f.nrm, f.nrm.count * comp_size(nf));
    for (auto& k : f.col) add(k, col_size(k.fmt));
    for (auto& k : f.tex) add(k, k.count * comp_size(k.fmt));
    return f;
}

static const u8* fetch(const Attr& at, const u8*& p, u32 direct) {
    if (at.kind == 1) { const u8* r = p; p += direct; return r; }
    u32 i = at.kind == 2 ? *p : be16(p);
    p += at.kind - 1;
    return gptr(cp[0xA0 + at.array]) + i * (cp[0xB0 + at.array] & 0xFF);
}
static void comps(const u8* s, u32 fmt, u32 n, float k, float* out) {
    for (u32 i = 0; i < n; i++) switch (fmt) {
        case 0: out[i] = s[i] * k; break;
        case 1: out[i] = (s8)s[i] * k; break;
        case 2: out[i] = be16(s + i * 2) * k; break;
        case 3: out[i] = (s16)be16(s + i * 2) * k; break;
        default: out[i] = f32(be32(s + i * 4));
    }
}
static u32 color(const u8* s, u32 fmt) {
    u32 r, g, b, a = 255, v;
    switch (fmt) {
    case 0: v = be16(s); r = (v >> 11) * 255 / 31; g = (v >> 5 & 63) * 255 / 63; b = (v & 31) * 255 / 31; break;
    case 1: case 2: r = s[0]; g = s[1]; b = s[2]; break;
    case 3: v = be16(s); r = (v >> 12) * 17; g = (v >> 8 & 15) * 17; b = (v >> 4 & 15) * 17; a = (v & 15) * 17; break;
    case 4: v = s[0] << 16 | s[1] << 8 | s[2]; r = (v >> 18) * 255 / 63; g = (v >> 12 & 63) * 255 / 63; b = (v >> 6 & 63) * 255 / 63; a = (v & 63) * 255 / 63; break;
    default: r = s[0]; g = s[1]; b = s[2]; a = s[3];
    }
    return r | g << 8 | b << 16 | a << 24;
}

static void flush();

static void draw(u32 cmd, u32 count, const u8* p, const VFmt& f) {
    static const int topo[] = {0, 0, 0, 0, 0, 1, 1, 2};
    u32 prim = cmd >> 3 & 7;
    if (topo[prim] != g_topo || cur->v.size() - batch_v > 60000) flush();
    g_topo = topo[prim];
    std::vector<u32>& g_idx = cur->idx;
    u32 at = (u32)cur->v.size(), base = at - batch_v;
    cur->v.resize(at + count);
    // The transform unit's own registers count, not the command processor's copy: materials with textures projected from the
    // position (all water) only set these, and with the other index their picture of the screen slides about.
    u32 ma = xf[0x1018], mb = xf[0x1019];
    for (u32 n = 0; n < count; n++) {
        Vtx& v = cur->v[at + n];
        memset(&v, 0, sizeof v);
        v.col[0] = v.col[1] = 0xFFFFFFFF;
        v.mtx = f.mtx_mask & 1 ? *p++ & 63 : ma & 63;
        for (u32 i = 0; i < 8; i++)
            v.tmtx[i] = f.mtx_mask >> (i + 1) & 1 ? *p++ & 63 : i < 4 ? ma >> (6 + i * 6) & 63 : mb >> (i * 6 - 24) & 63;
        if (f.pos.kind) comps(fetch(f.pos, p, f.pos.count * comp_size(f.pos.fmt)), f.pos.fmt, f.pos.count, f.pos.scale, v.pos);
        if (f.nrm.kind > 1 && f.nbt3) {
            u32 cs = comp_size(f.nrm.fmt);
            for (int i = 0; i < 3; i++) comps(fetch(f.nrm, p, 0) + i * 3 * cs, f.nrm.fmt, 3, f.nrm.scale, v.nrm[i]);
        } else if (f.nrm.kind)
            comps(fetch(f.nrm, p, f.nrm.count * comp_size(f.nrm.fmt)), f.nrm.fmt, f.nrm.count, f.nrm.scale, v.nrm[0]);
        for (int i = 0; i < 2; i++)
            if (f.col[i].kind) v.col[i] = color(fetch(f.col[i], p, col_size(f.col[i].fmt)), f.col[i].fmt);
        for (int i = 0; i < 8; i++) {
            const Attr& t = f.tex[i];
            if (t.kind) comps(fetch(t, p, t.count * comp_size(t.fmt)), t.fmt, t.count, t.scale, v.uv[i]);
        }
    }
    auto tri = [&](u32 a, u32 b, u32 c) { g_idx.push_back(base + a); g_idx.push_back(base + b); g_idx.push_back(base + c); };
    switch (prim) {
    case 0: case 1: for (u32 i = 0; i + 3 < count; i += 4) { tri(i, i + 1, i + 2); tri(i, i + 2, i + 3); } break;
    case 2: for (u32 i = 0; i + 2 < count; i += 3) tri(i, i + 1, i + 2); break;
    case 3: for (u32 i = 0; i + 2 < count; i++) i & 1 ? tri(i + 1, i, i + 2) : tri(i, i + 1, i + 2); break;
    case 4: for (u32 i = 1; i + 1 < count; i++) tri(0, i, i + 1); break;
    case 5: for (u32 i = 0; i + 1 < count; i += 2) { g_idx.push_back(base + i); g_idx.push_back(base + i + 1); } break;
    case 6: for (u32 i = 0; i + 1 < count; i++) { g_idx.push_back(base + i); g_idx.push_back(base + i + 1); } break;
    case 7: for (u32 i = 0; i < count; i++) g_idx.push_back(base + i); break;
    }
}

// ---------------------------------------------------------------- textures
struct Tex { ID3D11ShaderResourceView* srv; u64 hash, name; u32 frame, epoch, mean, still; };  // still: frames without a change
static u32 g_mean;  // average colour of the texture looked up last
static std::unordered_map<u64, Tex> g_tex;
static std::unordered_map<u32, CopyRef> g_copies, g_xfb;  // by guest address

u64 hash_bytes(const u8* p, u32 n) {
    u64 a = 0x9E3779B97F4A7C15ull, b = n;
    for (; n >= 16; p += 16, n -= 16) { a = _mm_crc32_u64(a, *(u64*)p); b = _mm_crc32_u64(b, *(u64*)(p + 8)) + (b << 7); }
    for (; n; p++, n--) a = _mm_crc32_u8((u32)a, *p);
    return a << 32 ^ b * 0x100000001B3ull;
}
struct TFmt { u8 bw, bh, bits; };
static TFmt tfmt(u32 f) {
    switch (f) {
    case 0: case 8: case 14: return {8, 8, 4};
    case 1: case 2: case 9: return {8, 4, 8};
    case 6: return {4, 4, 32};
    default: return {4, 4, 16};
    }
}
static u32 level_bytes(u32 f, u32 w, u32 h) {
    TFmt t = tfmt(f);
    return (w + t.bw - 1) / t.bw * ((h + t.bh - 1) / t.bh) * (t.bw * t.bh * t.bits / 8);
}
static u32 rgb565(u32 v) { u32 r = v >> 11, g = v >> 5 & 63, b = v & 31; return (r << 3 | r >> 2) | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2) << 16 | 0xFF000000; }
static u32 rgb5a3(u32 v) {
    if (v & 0x8000) { u32 r = v >> 10 & 31, g = v >> 5 & 31, b = v & 31; return (r << 3 | r >> 2) | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2) << 16 | 0xFF000000; }
    u32 a = v >> 12 & 7;
    return (v >> 8 & 15) * 17 | (v >> 4 & 15) * 17 << 8 | (v & 15) * 17 << 16 | (a << 5 | a << 2 | a >> 1) << 24;
}
static u32 ia8(u32 v) { return (v & 0xFF) * 0x010101 | (v >> 8) << 24; }
static u32 pal(const u8* t, u32 fmt, u32 i) {
    u32 v = be16(t + i * 2);
    return fmt == 0 ? ia8(v) : fmt == 1 ? rgb565(v) : rgb5a3(v);
}
static void decode(const u8* s, u32 f, u32 w, u32 h, const u8* tl, u32 tlf, u32* out) {
    TFmt t = tfmt(f);
    auto put = [&](u32 x, u32 y, u32 c) { if (x < w && y < h) out[y * w + x] = c; };
    for (u32 by = 0; by < h; by += t.bh)
        for (u32 bx = 0; bx < w; bx += t.bw) {
            if (f == 14) {
                for (u32 sub = 0; sub < 4; sub++, s += 8) {
                    u32 c0 = be16(s), c1 = be16(s + 2), c[4] = {rgb565(c0), rgb565(c1)}, bits = be32(s + 4);
                    for (int k = 0; k < 24; k += 8) {
                        u32 p = c[0] >> k & 255, q = c[1] >> k & 255;
                        c[2] |= (c0 > c1 ? (p * 5 + q * 3) >> 3 : (p + q) >> 1) << k;
                        c[3] |= (c0 > c1 ? (p * 3 + q * 5) >> 3 : (p + q) >> 1) << k;
                    }
                    c[2] |= 0xFF000000;
                    if (c0 > c1) c[3] |= 0xFF000000;
                    for (u32 i = 0; i < 16; i++) put(bx + (sub & 1) * 4 + (i & 3), by + (sub >> 1) * 4 + (i >> 2), c[bits >> (30 - i * 2) & 3]);
                }
                continue;
            }
            for (u32 y = 0; y < t.bh; y++)
                for (u32 x = 0; x < t.bw; x++) {
                    u32 i = y * t.bw + x, c = 0, n = s[i >> 1] >> (i & 1 ? 0 : 4) & 15;
                    switch (f) {
                    case 0: c = n * 0x11111111u; break;
                    case 1: c = s[i] * 0x01010101u; break;
                    case 2: c = (s[i] & 15) * 0x111111u | (s[i] >> 4) * 17u << 24; break;
                    case 3: c = ia8(be16(s + i * 2)); break;
                    case 4: c = rgb565(be16(s + i * 2)); break;
                    case 5: c = rgb5a3(be16(s + i * 2)); break;
                    case 6: c = s[i * 2 + 1] | s[i * 2 + 32] << 8 | s[i * 2 + 33] << 16 | (u32)s[i * 2] << 24; break;
                    case 8: c = pal(tl, tlf, n); break;
                    case 9: c = pal(tl, tlf, s[i]); break;
                    case 10: c = pal(tl, tlf, be16(s + i * 2) & 0x3FFF); break;
                    }
                    put(bx + x, by + y, c);
                }
            s += t.bw * t.bh * t.bits / 8;
        }
}

static u32 tex_reg(u32 base, u32 i) { return bp[base + (i & 3) + (i & 4 ? 0x20 : 0)]; }

// Pictures of the menus that may be drawn wider: 1 backgrounds, frames and scan lines; 2 a button that the player points at; 3 a part that always moves alone;
// 4 the HOME menu's hand; 5 a remote to be waved.
static u8 g_art;  // the most special one bound now
static u8 wide_art(u64 hash) {
    static const std::unordered_map<u64, u8> ART = {
        {0x33E7987CB6FDAD12ULL, 1},  // BG, archives
        {0xBFE9A70DFE7D6380ULL, 1},  // cl_flame_03, archives
        {0x5BF527F65A1680AEULL, 1},  // cl_flame_04, archives
        {0x822EEC1B167B781FULL, 1},  // cl_flame_05, archives
        {0x2CB719BC4D5E5F21ULL, 1},  // cl_flame_06, archives
        {0x72E53F6143C3C2BFULL, 1},  // cl_flame_08, archives
        {0xF6FC430BFCD7F618ULL, 1},  // maku, archives
        {0x092A8968BE21BF3AULL, 1},  // scanline, archives
        {0xA84E56DC19E31B5DULL, 1},  // BG2, attachItem
        {0x17F8011EA1D36F15ULL, 3},  // back_off, archives
        {0x9E70EB3182636EEEULL, 3},  // back_on, archives
        {0x7B702BBCAF05768AULL, 3},  // back_off, archives
        {0xF1BE582A1AAC5C59ULL, 3},  // back_on, archives
        {0xA1272447017A9DCDULL, 4},  // defcursor_final64_a
        {0xCAC9407D8C86C533ULL, 4},  // defcursor_final64_b
        {0x3FDC54AF8561FA5DULL, 4},  // defcursor_final64_c
        {0xAB9F212F6BCBB7A4ULL, 4},  // defcursor_final_p0
        {0xB3193A1B1EA044AEULL, 4},  // defcursor_final_p1
        {0x3E54A62045DBB0B6ULL, 4},  // defcursor_final_p2
        {0x9F874A0C95664A0AULL, 4},  // defcursor_final_p3
        {0xE8D0D991B556A040ULL, 4},  // defcursor_final_p4
        {0xBFD328BC4D23CD11ULL, 4},  // defcursor_sd_a
        {0x063E971CCDB4AD94ULL, 4},  // defcursor_sd_b
        {0xD336FED3229C684EULL, 4},  // defcursor_sd_c
        {0xA079361282BA2DFDULL, 5},  // cont, cockpit
        {0x00AA3C5C767273C6ULL, 5},  // nunchaku, cockpit
        {0x5212D3718B51B41DULL, 2},  // ABbutton, cockpit
        {0xA3B328E78CCB180CULL, 2},  // Abutton, cockpit
        {0xB2D2F84556598761ULL, 1},  // BG, cockpit
        {0x3677ADD9EC5B0031ULL, 1},  // maku02, cockpit
        {0x48B228AD4099BC32ULL, 1},  // pause_flame_01_a, cockpit
        {0x18596FD232886FB4ULL, 1},  // pause_flame_01_b, cockpit
        {0x8D96647E19AC5863ULL, 1},  // blackback, commonDialog
        {0xE19D35B2AC6DFD05ULL, 1},  // pause_flame_02_a, commonDialog
        {0x7C5F5E46F14B2F97ULL, 1},  // pause_flame_02_c, commonDialog
        {0xF604734562F615B1ULL, 1},  // cl_flame_08, resultGetItem
        {0xB9926191A096F185ULL, 1},  // cl_flame_03, saveload
        {0xC9DE06DA2CD91843ULL, 1},  // cl_flame_04, saveload
        {0x0894079312F113D5ULL, 1},  // cl_flame_05, saveload
        {0xAD5A39D064B08A18ULL, 1},  // cl_flame_06, saveload
        {0x1539F456F56B097BULL, 1},  // maku03, stageSelectInfo
        {0xF73FE0414825805CULL, 1},  // back, title
        {0xBF26D2849BC71EECULL, 1},  // BG, title
        {0x82FD07C70D0C2FF4ULL, 1},  // moya_smoke, title
    };
    auto a = ART.find(hash);
    return a == ART.end() ? 0 : a->second;
}

// The game's crosshair art, by content: 1 ring, 2 ticks, 3 both in one, 4 shadow drawn below 3, 0 anything else.
static ID3D11ShaderResourceView* g_cross_srv[5];
static int g_cross;  // the texture bound to unit 0 is a crosshair part
static u64 g_cross_new;
static int cross_part(u32 f, u32 w, u32 h, u64 hash) {
    static const bool list = getenv("DC_CROSS") != 0;
    if (list && w == h && w > 32 && w < 130) {  // every square texture once, with its picture
        static std::unordered_map<u64, bool> seen;
        if (!seen[hash]) { seen[hash] = true; logf("square f%u %ux%u hash %llX field %u\n", f, w, h, hash, g_frame); g_cross_new = hash; }
    }
    switch (hash) {
    case 0x323DAE8CBD88735B: return 1;
    case 0x6B5F3AAC3046126F: return 2;
    case 0x1C680A1B955C063D: case 0xE438C614AF15CC56: return 3;  // over a target, menu pointer
    case 0xC45A2E7C443BCFD4: return 4;
    }
    return 0;
}
static ID3D11ShaderResourceView* cross_art(int part) {
    ID3D11ShaderResourceView*& v = g_cross_srv[part];
    if (v) return v;
    const u32 n = 256;
    std::vector<u32> px(n * n);
    crosshair_pixels(part, n, px.data());
    D3D11_TEXTURE2D_DESC d = {n, n, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA sub = {px.data(), n * 4};
    ID3D11Texture2D* tex;
    HR(dev->CreateTexture2D(&d, &sub, &tex));
    HR(dev->CreateShaderResourceView(tex, 0, &v));
    tex->Release();
    return v;
}

static ID3D11ShaderResourceView* texture(u32 i, float* dim, Copy*& copy, u64& id) {
    u32 im = tex_reg(0x88, i), m0 = tex_reg(0x80, i), m1 = tex_reg(0x84, i), tl = tex_reg(0x98, i);
    u32 addr = (tex_reg(0x94, i) & 0xFFFFFF) << 5, w = (im & 0x3FF) + 1, h = (im >> 10 & 0x3FF) + 1, f = im >> 20 & 15;
    dim[0] = 1.0f / w;
    dim[1] = 1.0f / h;
    copy = 0;
    auto cpy = g_copies.find(addr);
    if (cpy != g_copies.end()) {
        CopyRef& c = cpy->second;
        if (c->ram ? f == 1 && w == c->w && h == c->h : !memcmp(c->tag, gptr(addr), 32)) {
            if (cur->used.empty() || cur->used.back() != c) cur->used.push_back(c);
            copy = c.get();
            id = addr;
            return 0;
        }
        g_copies.erase(cpy);  // the CPU has since written something else there
    }
    u32 levels = 1;
    if ((m0 >> 5 & 3) != 0) {
        u32 max = ((m1 >> 8 & 0xFF) + 15) / 16 + 1, big = w > h ? w : h;
        while (levels < max && big >> levels) levels++;
    }
    u32 bytes = 0;
    for (u32 l = 0; l < levels; l++) bytes += level_bytes(f, w >> l ? w >> l : 1, h >> l ? h >> l : 1);
    if (!guest_range_ok(addr, bytes)) return 0;
    const u8* tlut = g_tlut + ((tl & 0x3FF) << 9);
    bool paletted = f >= 8 && f <= 10;
    u64 th = paletted ? hash_bytes(tlut, f == 8 ? 32 : f == 9 ? 512 : 0x8000) : 0;
    u64 key = ((u64)addr >> 5 | (u64)(im & 0xFFFFFF) << 24 | (u64)levels << 48) ^ th * 31 ^ (paletted ? (u64)(tl >> 10 & 3) << 52 : 0);
    Tex& t = g_tex[key];
    auto pick = [&]() {
        id = t.hash;
        g_mean = t.mean;
        if (u8 a = wide_art(t.hash)) g_art = a;
        int part = i == 0 ? cross_part(f, w, h, t.hash) : 0;
        if (g_cross_new) {
            char name[64];
            ID3D11Resource* r = 0;
            sprintf(name, "tex_%llX.bmp", g_cross_new);
            t.srv->GetResource(&r);
            save_bmp((ID3D11Texture2D*)r, name);
            r->Release();
            g_cross_new = 0;
        }
        if (!part) return t.srv;
        g_cross = part;
        return g_set.cross_style ? cross_art(part) : t.srv;
    };
    if (i == 0) g_cross = 0;
    if (t.srv && t.frame == g_frame && t.epoch == g_tex_epoch) return pick();
    const u8* src = gptr(addr);
    u64 hash = hash_bytes(src, bytes);
    t.frame = g_frame;
    t.epoch = g_tex_epoch;
    if (t.srv && t.hash == hash) {
        // Films and other pictures that change all the time are not worth improving.
        if (++t.still == 6 && (g_set.tex_hd || g_set.tex_dump) && w >= 16 && h >= 16 && !(i == 0 && cross_part(f, w, h, hash))) {
            t.name = (hash ^ th * 31) + (u64)(im & 0xFFFFFF) * 0x9E3779B97F4A7C15ull;
            HdJob j = {key, t.name, w, h, (m0 & 3) != 0, (m0 >> 2 & 3) != 0, levels > 1, std::vector<u32>(w * h)};
            decode(src, f, w, h, tlut, tl >> 10 & 3, j.px.data());
            hd_request(std::move(j));
        }
        return pick();
    }
    if (t.srv) t.srv->Release();
    t.hash = hash;
    t.name = t.still = 0;
    std::vector<std::vector<u32>> px(levels);
    D3D11_SUBRESOURCE_DATA sub[12] = {};
    for (u32 l = 0; l < levels; l++) {
        u32 lw = w >> l ? w >> l : 1, lh = h >> l ? h >> l : 1;
        px[l].resize(lw * lh);
        decode(src, f, lw, lh, tlut, tl >> 10 & 3, px[l].data());
        src += level_bytes(f, lw, lh);
        sub[l] = {px[l].data(), lw * 4};
    }
    u32 sum[3] = {}, some = 0;
    for (u32 i = 0; i < w * h; i += w * h / 256 + 1, some++) for (int k = 0; k < 3; k++) sum[k] += px[0][i] >> (k * 8) & 255;
    t.mean = sum[0] / some | sum[1] / some << 8 | sum[2] / some << 16;
    if ((t.srv = levels == 1 ? prompt_art(hash, w, h, f, px[0]) : 0)) { t.still = 99; return pick(); }  // already as large as it gets
    D3D11_TEXTURE2D_DESC d = {w, h, levels, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D* tex;
    HR(dev->CreateTexture2D(&d, sub, &tex));
    HR(dev->CreateShaderResourceView(tex, 0, &t.srv));
    tex->Release();
    return pick();
}

static ID3D11SamplerState* sampler(u32 i) {
    static std::unordered_map<u64, ID3D11SamplerState*> cache;
    u32 m0 = tex_reg(0x80, i) & 0x1FFFF, m1 = tex_reg(0x84, i) & 0xFFFF;
    ID3D11SamplerState*& s = cache[(u64)m1 << 32 | m0];
    if (s) return s;
    static const D3D11_TEXTURE_ADDRESS_MODE wrap[] = {D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_WRAP};
    D3D11_SAMPLER_DESC d = {};
    bool mag = m0 >> 4 & 1, min = m0 >> 7 & 1;
    u32 mip = m0 >> 5 & 3;
    bool one = g_set.tex_hd && !mip && min;  // nearly all originals have a single level. Enlarged ones have more and would flicker far away without them
    if (one) mip = 2;
    d.Filter = (D3D11_FILTER)((min ? 0x10 : 0) | (mag ? 4 : 0) | (mip == 2 || (mip && g_set.trilinear) ? 1 : 0));
    if (g_set.aniso > 1 && mip && min && mag) d.Filter = D3D11_FILTER_ANISOTROPIC;
    d.AddressU = wrap[m0 & 3];
    d.AddressV = wrap[m0 >> 2 & 3];
    d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    d.MipLODBias = mip_bias + (one ? 0 : (s8)(m0 >> 9 & 0xFF) / 32.0f);
    d.MinLOD = mip && !one ? (m1 & 0xFF) / 16.0f : 0;
    d.MaxLOD = !mip ? 0 : one || (g_set.tex_hd && m1 >> 8 & 0xF0) ? 100 : (m1 >> 8 & 0xFF) / 16.0f;  // enlarged textures have more levels
    d.MaxAnisotropy = g_set.aniso;
    HR(dev->CreateSamplerState(&d, &s));
    return s;
}

// ---------------------------------------------------------------- fixed-function state
static bool efb_has_alpha() { return (bp[0x43] & 7) == 1; }

static void bind_state(Draw& out) {
    static std::unordered_map<u32, ID3D11BlendState*> blends;
    static std::unordered_map<u32, ID3D11DepthStencilState*> depths;
    static ID3D11RasterizerState* raster[4];
    u32 bm = bp[0x41];
    bool alpha = efb_has_alpha();
    u32 key = (bm & 0xFFFB) | (u32)alpha << 16;
    ID3D11BlendState*& b = blends[key];
    if (!b) {
        // factors use SV_Target1 so the constant destination alpha does not disturb blending
        static const D3D11_BLEND src[] = {D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_DEST_COLOR, D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_INV_DEST_ALPHA};
        static const D3D11_BLEND dst[] = {D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_SRC_COLOR, D3D11_BLEND_INV_SRC_COLOR, D3D11_BLEND_SRC1_ALPHA, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_INV_DEST_ALPHA};
        auto noalpha = [&](D3D11_BLEND x) { return alpha ? x : x == D3D11_BLEND_DEST_ALPHA ? D3D11_BLEND_ONE : x == D3D11_BLEND_INV_DEST_ALPHA ? D3D11_BLEND_ZERO : x; };
        auto toalpha = [](D3D11_BLEND x) {
            return x == D3D11_BLEND_DEST_COLOR ? D3D11_BLEND_DEST_ALPHA : x == D3D11_BLEND_INV_DEST_COLOR ? D3D11_BLEND_INV_DEST_ALPHA
                 : x == D3D11_BLEND_SRC_COLOR ? D3D11_BLEND_SRC1_ALPHA : x == D3D11_BLEND_INV_SRC_COLOR ? D3D11_BLEND_INV_SRC1_ALPHA : x; };
        D3D11_BLEND_DESC d = {};
        auto& r = d.RenderTarget[0];
        bool sub = bm >> 11 & 1;
        r.BlendEnable = bm & 1 || sub;
        r.SrcBlend = sub ? D3D11_BLEND_ONE : noalpha(src[bm >> 8 & 7]);
        r.DestBlend = sub ? D3D11_BLEND_ONE : noalpha(dst[bm >> 5 & 7]);
        r.BlendOp = r.BlendOpAlpha = sub ? D3D11_BLEND_OP_REV_SUBTRACT : D3D11_BLEND_OP_ADD;
        r.SrcBlendAlpha = toalpha(r.SrcBlend);
        r.DestBlendAlpha = toalpha(r.DestBlend);
        if (!(bm & 1) && bm & 2 && !sub) {  // logic ops: the ones with a blending equivalent
            u32 op = bm >> 12 & 15;
            r.BlendEnable = op != 3;
            r.SrcBlend = r.SrcBlendAlpha = op == 0 || op == 5 ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
            r.DestBlend = r.DestBlendAlpha = op == 5 || op == 7 ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO;
        }
        r.RenderTargetWriteMask = (bm >> 3 & 1 ? 7 : 0) | (bm >> 4 & 1 && alpha ? 8 : 0);
        if (!r.BlendEnable) {  // the second target takes the surface's direction, see gen_ps
            d.IndependentBlendEnable = TRUE;
            d.RenderTarget[1].RenderTargetWriteMask = 15;
        }
        HR(dev->CreateBlendState(&d, &b));
    }
    out.blend = b;
    out.blended = bm & 1 || bm >> 11 & 1;
    u32 zm = bp[0x40] & 31;
    ID3D11DepthStencilState*& z = depths[zm];
    if (!z) {
        D3D11_DEPTH_STENCIL_DESC d = {BOOL(zm & 1), zm & 1 && zm & 16 ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO, (D3D11_COMPARISON_FUNC)((zm >> 1 & 7) + 1)};
        HR(dev->CreateDepthStencilState(&d, &z));
    }
    out.depth = z;
    out.zwrite = (zm & 17) == 17;
    u32 cull = bp[0] >> 14 & 3;
    if (!raster[cull]) {
        D3D11_RASTERIZER_DESC d = {D3D11_FILL_SOLID, cull == 1 ? D3D11_CULL_BACK : cull == 2 ? D3D11_CULL_FRONT : D3D11_CULL_NONE};
        d.ScissorEnable = TRUE;
        HR(dev->CreateRasterizerState(&d, &raster[cull]));
    }
    out.raster = raster[cull];
    s32 ox = (s32)(bp[0x59] & 0x3FF) * 2 - 342, oy = (s32)(bp[0x59] >> 10 & 0x3FF) * 2 - 342;
    s32 x0 = (s32)(bp[0x20] >> 12 & 0x7FF) - 342 - ox, y0 = (s32)(bp[0x20] & 0x7FF) - 342 - oy;
    s32 x1 = (s32)(bp[0x21] >> 12 & 0x7FF) - 341 - ox, y1 = (s32)(bp[0x21] & 0x7FF) - 341 - oy;
    auto cl = [](s32 v, s32 hi) { return v < 0 ? 0 : v > hi ? hi : v; };
    out.scissor[0] = cl(x0, EFB_W); out.scissor[1] = cl(y0, EFB_H); out.scissor[2] = cl(x1, EFB_W); out.scissor[3] = cl(y1, EFB_H);
}

static void fill_vs(VsConst& c) {
    memcpy(c.tex, xf, sizeof c.tex);
    for (int i = 0; i < 32; i++) memcpy(c.nrm[i], xf + 0x400 + i * 3, 12);
    memcpy(c.post, xf + 0x500, sizeof c.post);
    memcpy(c.light, xf + 0x600, sizeof c.light);
    memcpy(c.reg, xf + 0x1000, sizeof c.reg);
    float ox = (float)((s32)(bp[0x59] & 0x3FF) * 2), oy = (float)((s32)(bp[0x59] >> 10 & 0x3FF) * 2);
    c.vp[0] = f32(xf[0x101A]) * 2 / EFB_W;
    c.vp[1] = -f32(xf[0x101B]) * 2 / EFB_H;
    c.vp[2] = (f32(xf[0x101D]) - ox) * 2 / EFB_W - 1;
    c.vp[3] = 1 - (f32(xf[0x101E]) - oy) * 2 / EFB_H;
    c.depth[0] = f32(xf[0x101C]) / 16777216.0f;
    c.depth[1] = f32(xf[0x101F]) / 16777216.0f;
}

static s32 s11(u32 v) { return (s32)(v << 21) >> 21; }
static u32 g_tevreg[2][8];  // colour registers and konst share BP addresses 0xE0-0xE7

static float fog_float(u32 v) {
    u32 m = v & 0x7FF, e = v >> 11 & 0xFF, s = v >> 19 & 1;
    return f32(s << 31 | e << 23 | m << 12);
}
static void fill_ps(PsConst& c, const float dim[8][4]) {
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 4; i++) {
        u32 l = g_tevreg[0][i * 2], h = g_tevreg[0][i * 2 + 1];
        s32 v[4] = {s11(l), s11(h >> 12), s11(h), s11(l >> 12)};
        memcpy(c.col[i], v, 16);
        l = g_tevreg[1][i * 2], h = g_tevreg[1][i * 2 + 1];
        s32 k[4] = {(s32)(l & 255), (s32)(h >> 12 & 255), (s32)(h & 255), (s32)(l >> 12 & 255)};
        memcpy(c.konst[i], k, 16);
    }
    memcpy(c.dim, dim, sizeof c.dim);
    for (int i = 0; i < 8; i++) {
        c.su[i][0] = (float)((bp[0x30 + i * 2] & 0xFFFF) + 1);
        c.su[i][1] = (float)((bp[0x31 + i * 2] & 0xFFFF) + 1);
    }
    for (int i = 0; i < 3; i++) {
        u32 a = bp[6 + i * 3], b = bp[7 + i * 3], d = bp[8 + i * 3];
        s32 sh = 17 - (s32)((a >> 22 & 3) | (b >> 22 & 3) << 2 | (d >> 22 & 3) << 4);
        s32 r0[4] = {s11(a), s11(b), s11(d), sh}, r1[4] = {s11(a >> 11), s11(b >> 11), s11(d >> 11), sh};
        memcpy(c.ind[i * 2], r0, 16);
        memcpy(c.ind[i * 2 + 1], r1, 16);
    }
    c.fog[0] = fog_float(bp[0xEE]);
    c.fog[1] = (float)bp[0xEF];
    c.fog[2] = fog_float(bp[0xF1]);
    c.fog[3] = (float)(1u << (bp[0xF0] & 31));
    c.fogc[0] = bp[0xF2] >> 16 & 255; c.fogc[1] = bp[0xF2] >> 8 & 255; c.fogc[2] = bp[0xF2] & 255;
    c.misc[0] = bp[0xF3] & 255; c.misc[1] = bp[0xF3] >> 8 & 255; c.misc[2] = bp[0x42] & 255; c.misc[3] = (s32)(bp[0xF4] & 0xFFFFFF);
}

// Compiling a new material takes some 30 ms. It happens beside the game, several at a time; only the drawing waits for it.
static const std::shared_future<ID3D11PixelShader*>* pixel_shader() {
    static std::unordered_map<std::string, std::shared_future<ID3D11PixelShader*>> cache;
    PsKey k;
    memset(&k, 0, sizeof k);
    u32 stages = (bp[0] >> 10 & 15) + 1, ind = bp[0] >> 16 & 7;
    k.genmode = bp[0] & 0x73C0F;
    for (u32 i = 0; i < stages; i++) {
        k.cenv[i] = bp[0xC0 + i * 2];
        k.aenv[i] = bp[0xC1 + i * 2];
        k.icmd[i] = bp[0x10 + i];
        k.tref[i >> 1] = bp[0x28 + (i >> 1)];
        k.ksel[i >> 1] = bp[0xF6 + (i >> 1)] & 0xFFFFF0;
    }
    for (int i = 0; i < 8; i++) k.swap[i] = (u8)(bp[0xF6 + i] & 15);
    if (ind) { k.iref = bp[0x27]; k.iscale[0] = bp[0x25]; k.iscale[1] = bp[0x26]; }
    k.alpha = bp[0xF3] >> 16 & 0xFF;
    k.fog = bp[0xF1] >> 20 & 15;
    k.dstalpha = efb_has_alpha() && bp[0x42] >> 8 & 1;
    k.ztex = bp[0xF5] & 15;
    k.cross = g_cross && g_set.cross_tint;
    auto& s = cache[std::string((char*)&k, sizeof k)];
    if (!s.valid()) s = std::async(std::launch::async, make_ps, gen_ps(k), "main");
    return &s;
}

// Resizes the crosshair: every four vertices are one quad, scaled about its middle.
static void scale_crosshair() {
    for (size_t q = batch_v; q + 4 <= cur->v.size(); q += 4)
        for (int a = 0; a < 2; a++) {
            float mid = 0;
            for (int i = 0; i < 4; i++) mid += cur->v[q + i].pos[a] / 4;
            for (int i = 0; i < 4; i++) cur->v[q + i].pos[a] = mid + (cur->v[q + i].pos[a] - mid) * g_set.cross_size / 100;
        }
}
// The key for waving is a square picture on the tall, narrow place of a remote: wider and higher, and raised a little so that the words stay below it.
static void grow_wave() {
    for (size_t q = batch_v; q + 4 <= cur->v.size(); q += 4) {
        float x = 0, low = 1e9f, top = -1e9f;
        for (int i = 0; i < 4; i++) { const float* p = cur->v[q + i].pos; x += p[0] / 4; low = fminf(low, p[1]); top = fmaxf(top, p[1]); }
        for (int i = 0; i < 4; i++) { float* p = cur->v[q + i].pos; p[0] = x + (p[0] - x) * 1.72f; p[1] = low + (p[1] - low) * 1.35f + (top - low) * 0.15f; }
    }
}

static float dot4(const float* m, const float* p) { return m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3]; }

// Decides how a drawing behaves when the screen has another shape than the console's.
static void classify(Draw& d) {
    const VsConst& c = cur->vs[d.vs];
    float P[6];
    memcpy(P, c.reg[8], 16);
    memcpy(P + 4, c.reg[9], 8);
    d.flat = c.reg[9][2] != 0;
    bool whole = fabsf(f32(xf[0x101A])) * 2 >= 600;  // viewport as wide as the picture
    d.kind = whole ? K_WORLD : K_OFF;
    if (!whole || (!d.flat && d.nv > 8)) return;
    float b[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    for (u32 i = 0; i < d.nv; i++) {
        const Vtx& v = cur->v[d.v0 + i];
        float p[3] = {dot4(c.tex[v.mtx & 63], v.pos), dot4(c.tex[(v.mtx + 1) & 63], v.pos), dot4(c.tex[(v.mtx + 2) & 63], v.pos)};
        float w = d.flat ? 1 : -p[2];
        if (w <= 0) return;  // reaches behind the camera
        float x = d.flat ? P[0] * p[0] + P[1] : (P[0] * p[0] + P[1] * p[2]) / w, y = d.flat ? P[2] * p[1] + P[3] : (P[2] * p[1] + P[3] * p[2]) / w;
        x = (x * c.vp[0] + c.vp[2] + 1) * EFB_W / 2;
        y = (1 - (y * c.vp[1] + c.vp[3])) * EFB_H / 2;
        b[0] = fminf(b[0], x); b[1] = fminf(b[1], y); b[2] = fmaxf(b[2], x); b[3] = fmaxf(b[3], y);
    }
    memcpy(d.box, b, sizeof b);
    bool part = b[2] - b[0] >= 300 && b[3] - b[1] >= 200 && (b[0] <= 2 || b[2] >= EFB_W - 2) && (b[1] <= 2 || b[3] >= 450);  // a quarter of a full-screen effect
    bool full = b[0] <= 2 && b[1] <= 2 && b[2] >= EFB_W - 2 && b[3] >= 440;
    bool picture = d.srv[0] && 1 / cur->ps[d.ps].dim[0][0] >= 300;  // a film or a painted background keeps its shape
    bool from_copy = false, art = false;
    for (int i = 0; i < 8; i++) if (d.copy[i]) from_copy = true; else if (d.srv[i]) art = true;
    if (full) d.kind = picture ? K_HUD : K_FULL;
    else if (d.flat) d.kind = from_copy ? art ? K_FULL : K_OFF : part ? K_FULL : K_HUD;  // copy and own texture: blood or water on the lens, bending the picture
}

static void flush() {
    u32 nv = (u32)cur->v.size() - batch_v, ni = (u32)cur->idx.size() - batch_i;
    if (!ni) { cur->v.resize(batch_v); return; }
    if ((bp[0] >> 14 & 3) == 3 && !g_topo) {  // both sides culled
        cur->v.resize(batch_v);
        cur->idx.resize(batch_i);
        return;
    }
    static float dim[8][4];
    static const std::shared_future<ID3D11PixelShader*>* ps;
    static Draw d;  // state carries over from the last drawing
    if (state_dirty) { bind_state(d); state_dirty = false; }
    if (tex_dirty) {
        g_cross = g_art = 0;
        memset(d.srv, 0, sizeof d.srv);
        memset(d.smp, 0, sizeof d.smp);
        memset(d.copy, 0, sizeof d.copy);
        d.tex_id = 0;
        d.mean = 0xFFFFFF;
        u32 used = 0, stages = (bp[0] >> 10 & 15) + 1;
        for (u32 i = 0; i < stages; i++) {
            u32 t = bp[0x28 + (i >> 1)] >> (i & 1 ? 12 : 0);
            if (t & 0x40) used |= 1u << (t & 7);
        }
        for (u32 i = 0; i < (bp[0] >> 16 & 7); i++) used |= 1u << (bp[0x27] >> (i * 6) & 7);
        for (u32 i = 0; i < 8; i++)
            if (used >> i & 1) {
                u64 id = 0;
                d.srv[i] = texture(i, dim[i], d.copy[i], id);
                d.smp[i] = sampler(i);
                d.tex_id = d.tex_id * 31 + id;
                if (d.srv[i] && d.mean == 0xFFFFFF) d.mean = g_mean;
                if (d.srv[i]) { d.srv[i]->AddRef(); cur->held.push_back(d.srv[i]); }
            }
        d.shadow_gen = 255;
        for (u32 i = 0; i < stages; i++) {
            u32 t = bp[0x28 + (i >> 1)] >> (i & 1 ? 12 : 0);
            const Copy* c = t & 0x40 ? d.copy[t & 7] : 0;
            if (c && !c->wide && c->w >= 256 && c->w == c->h) d.shadow_gen = (u8)(t >> 3 & 7);
        }
        tex_dirty = false;
        ps_dirty = true;
    }
    if (g_cross && g_set.cross_size != 100) scale_crosshair();
    if (g_art == 5) grow_wave();
    if (xf_dirty) { cur->vs.emplace_back(); fill_vs(cur->vs.back()); xf_dirty = false; }
    if (ps_dirty) { ps = pixel_shader(); cur->ps.emplace_back(); fill_ps(cur->ps.back(), dim); ps_dirty = false; }
    d.v0 = batch_v; d.nv = nv; d.i0 = batch_i; d.ni = ni;
    d.topo = g_topo;
    d.vs = (int)cur->vs.size() - 1;
    d.ps = (int)cur->ps.size() - 1;
    d.shader = ps;
    d.cross = g_art == 4 ? 5 : (u8)g_cross;  // the hand of the HOME menu follows the mouse in the same way
    d.art = g_art;
    d.cutout = (bp[0xF3] >> 16 & 0x3F) != 0x3F;
    d.moving = false;
    d.old = d.button = -1;
    d.side[0] = d.side[1] = 0;
    d.mid[0] = d.mid[1] = 0;
    classify(d);
    cur->ops.push_back({false, (u32)cur->draws.size()});
    cur->draws.push_back(d);
    batch_v = (u32)cur->v.size();
    batch_i = (u32)cur->idx.size();
}

static void new_frame() {
    for (HdResult& r : hd_ready()) {
        Tex& t = g_tex[r.key];
        if (t.srv && t.name == r.name) std::swap(t.srv, r.srv);
        rel(r.srv);
    }
    cur = render_recycle();
    batch_v = batch_i = 0;
    xf_dirty = ps_dirty = state_dirty = tex_dirty = true;  // constants and textures are kept per frame
}

// ---------------------------------------------------------------- EFB copies
static void efb_copy(u32 v) {
    CopyOp c = {};
    c.x = bp[0x49] & 0x3FF; c.y = bp[0x49] >> 10 & 0x3FF; c.w = (bp[0x4A] & 0x3FF) + 1; c.h = (bp[0x4A] >> 10 & 0x3FF) + 1;
    u32 addr = (bp[0x4B] & 0xFFFFFF) << 5;
    bool half = v >> 9 & 1, intensity = v >> 15 & 1;
    c.xfb = v >> 14 & 1;
    c.depth = (bp[0x43] & 7) == 3 && !c.xfb;
    u32 fmt = (v >> 4 & 7) | (v >> 3 & 1) << 3;
    u32 tw = half ? c.w / 2 : c.w, th = half ? c.h / 2 : c.h;
    if (guest_range_ok(addr, 32)) {
        CopyRef& r = (c.xfb ? g_xfb : g_copies)[addr];
        bool wide = c.x == 0 && c.y == 0 && c.w >= 600 && c.h >= 400;
        // shortcut: only small 8-bit copies reach guest memory, widen this if the CPU reads another kind
        bool ram = !c.xfb && tw * th <= 4096 && (fmt == 1 || (fmt >= 7 && fmt <= 10)) && guest_range_ok(addr, level_bytes(1, tw, th));
        if (!r || r->w != tw || r->h != th || r->wide != wide || r->ram != ram) {
            r = std::make_shared<Copy>();
            r->addr = addr; r->w = tw; r->h = th; r->wide = wide; r->ram = ram;
        }
        c.to = r;
        c.mode = c.xfb ? 0 : c.depth ? 32 + (s32)fmt : (intensity ? 16 : 0) + 1 + (s32)fmt;
        c.opaque = !c.xfb && !c.depth && !efb_has_alpha();  // the EFB has no alpha channel: reads as opaque
        if (!c.xfb && !ram) {  // tag guest memory so that later CPU writes are noticed
            static u32 serial;
            for (int i = 0; i < 8; i++) swn((u32)(gptr(addr) - MEM) + i * 4, 0xEFBC0000u + ++serial * 0x9E3779B1u);
            memcpy(r->tag, gptr(addr), 32);
        }
        if (c.xfb) { cur->out = r; cur->pic_h = c.h; }
    }
    c.clear = v >> 11 & 1;
    if (c.clear) {
        static std::unordered_map<u32, ID3D11BlendState*> bs;
        static ID3D11DepthStencilState* ds[2];
        u32 mask = (bp[0x41] >> 3 & 1 ? 7 : 0) | (bp[0x41] >> 4 & 1 ? 8 : 0), zw = bp[0x40] >> 4 & 1;
        if (!bs[mask]) {
            D3D11_BLEND_DESC d = {};
            d.RenderTarget[0].RenderTargetWriteMask = (UINT8)mask;
            HR(dev->CreateBlendState(&d, &bs[mask]));
        }
        if (!ds[zw]) {
            D3D11_DEPTH_STENCIL_DESC d = {TRUE, zw ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS};
            HR(dev->CreateDepthStencilState(&d, &ds[zw]));
        }
        c.cblend = bs[mask];
        c.cdepth = ds[zw];
        u32 ar = bp[0x4F], gb = bp[0x50];
        float col[4] = {(ar & 255) / 255.f, (gb >> 8 & 255) / 255.f, (gb & 255) / 255.f, (ar >> 8 & 255) / 255.f};
        memcpy(c.color, col, sizeof col);
        c.z = (bp[0x51] & 0xFFFFFF) / 16777215.f;
    }
    cur->ops.push_back({true, (u32)cur->copies.size()});
    cur->copies.push_back(c);
    tex_dirty = true;
}

// ---------------------------------------------------------------- interface
// The game tests its own places for the parts of a menu, so the pointer has to go back by as much as the part under it was moved.
struct Moved { float b[4], mid[2]; };
static std::mutex g_moved_lock;
static std::vector<Moved> g_moved;
static bool g_spread;      // a menu is drawn wider than the game knows
static float g_spread_h;
void pointer_to_game(float& x, float& y) {
    std::lock_guard<std::mutex> lk(g_moved_lock);
    if (!g_spread) return;
    float p[2] = {x * EFB_W / 2, y * g_spread_h / 2}, best = 1e9f, by[2] = {p[0] - p[0] / g_shape[0], p[1] - p[1] / g_shape[1]};
    for (const Moved& m : g_moved) {
        float to[2] = {m.mid[0] * (g_shape[0] - 1), m.mid[1] * (g_shape[1] - 1)}, size = (m.b[2] - m.b[0]) * (m.b[3] - m.b[1]);
        bool on = size < best;
        for (int a = 0; a < 2; a++) { float half = a ? g_spread_h / 2 : EFB_W / 2; on &= p[a] >= m.b[a] - half + to[a] && p[a] <= m.b[a + 2] - half + to[a]; }
        if (on) { best = size; by[0] = to[0]; by[1] = to[1]; }
    }
    x = (p[0] - by[0]) * 2 / EFB_W;
    y = (p[1] - by[1]) * 2 / g_spread_h;
}
// Pieces of the interface that touch, such as the parts of a line of text, form a group and move to an edge together.
static void group_hud(Frame& f) {
    struct Group { float b[4]; bool stay, alone; };  // stay: the player points at it, and the game knows only its own place for it
    static std::vector<Group> g;
    static std::vector<int> hud;
    static std::vector<u8> prompt;  // for each entry of hud: a button to point at, or its words
    std::vector<int> buttons;
    bool words = false;
    prompt.clear();
    g.clear();
    hud.clear();
    u32 world = 0;
    for (const Draw& d : f.draws) if (d.kind == K_WORLD && d.zwrite) world += d.ni;
    f.menu = world < 12000;
    f.boxed = f.film = false;
    if (f.menu)
        for (Draw& d : f.draws) {
            bool screen = false;  // passes that work on a picture of the whole screen still have to cover it
            for (Copy* k : d.copy) screen |= k && k->wide;
            if (d.kind == K_FULL && !screen) { d.kind = K_HUD; d.side[0] = d.side[1] = 2; }
            else if (d.kind == K_HUD && d.art == 1) d.side[0] = d.side[1] = 2;
            else if (d.kind == K_HUD && d.box[0] <= 2 && d.box[1] <= 2 && d.box[2] >= EFB_W - 2 && d.box[3] >= 440) {
                float w = 1 / f.ps[d.ps].dim[0][0];
                if (d.srv[0] && w >= 600) f.boxed = true;  // a film, a logo, a warning
                else d.side[0] = d.side[1] = 2;
                if (f.boxed && fabsf(w - 640) < 1) { d.side[0] = d.side[1] = 3; f.film = true; }  // stills are 853 wide
            }
        }
    for (size_t i = 0; i < f.draws.size(); i++) {  // the marks and the flash of a shot are drawn right before and after the crosshair, on the same spot; the trail of the laser before it
        const Draw& c = f.draws[i];
        if (!c.cross || c.cross == 5) continue;
        for (size_t k = i > 2 ? i - 2 : 0; k <= i + 2 && k < f.draws.size(); k++) {
            Draw& d = f.draws[k];
            if (d.cross || d.kind != K_HUD || !d.flat) continue;
            if (d.nv > 24 ? k < i : fabsf(d.box[0] + d.box[2] - c.box[0] - c.box[2]) < 6 && fabsf(d.box[1] + d.box[3] - c.box[1] - c.box[3]) < 6) d.cross = 5;
        }
    }
    for (size_t i = 0; i < f.draws.size(); i++) {
        const Draw& d = f.draws[i];
        if (d.kind != K_HUD || d.cross || !d.flat || d.side[0]) continue;
        bool across = d.box[0] <= 2 && d.box[2] >= EFB_W - 2, down = d.box[1] <= 2 && d.box[3] >= f.pic_h - 2;
        if (f.menu && across && down) continue;  // a still keeps its shape
        if (across || down) {  // a bar at the top or bottom, or along a side
            f.draws[i].side[0] = across ? 2 : d.box[0] + d.box[2] < EFB_W * 0.72f ? -1 : d.box[0] + d.box[2] > EFB_W * 1.28f;
            f.draws[i].side[1] = down ? 2 : d.box[1] + d.box[3] < f.pic_h * 0.72f ? -1 : d.box[1] + d.box[3] > f.pic_h * 1.28f;
            if (f.menu) f.draws[i].mid[1] = down ? 0 : (d.box[1] + d.box[3] - f.pic_h) / 2;
            continue;
        }
        hud.push_back((int)i);
        Group n;
        memcpy(n.b, d.box, sizeof n.b);
        // The words are drawn after the buttons, below them. Whatever comes next, such as the health, only passes by.
        if (d.art == 2) { buttons.push_back((int)i); words = true; }
        else if (words) {
            words = false;
            float near_ = 240;
            for (int k : buttons) {
                const float* o = f.draws[k].box, off = fabsf(d.box[0] + d.box[2] - o[0] - o[2]);
                if (d.box[1] > o[3] - 12 && d.box[3] < o[3] + 80 && off < near_) { words = true; near_ = off; if (!f.menu) f.draws[i].button = k; }
            }
        }
        n.stay = d.art == 2 || words;
        prompt.push_back(n.stay);
        n.alone = d.art == 3;
        for (size_t k = 0; k < g.size();) {
            const float* o = g[k].b;
            if (n.alone == g[k].alone && (f.menu || n.stay == g[k].stay) && n.b[0] - 14 < o[2] && o[0] - 14 < n.b[2] && n.b[1] - 6 < o[3] && o[1] - 6 < n.b[3]) {
                n = {{fminf(n.b[0], o[0]), fminf(n.b[1], o[1]), fmaxf(n.b[2], o[2]), fmaxf(n.b[3], o[3])}, n.stay || g[k].stay, n.alone};
                g[k] = g.back();
                g.pop_back();
                k = 0;  // the grown group may touch others now
            } else k++;
        }
        g.push_back(n);
    }
    auto side = [](float a, float b, float size) { float m = (a + b) / 2 / size; return (s8)(b - a > size * 0.6f ? 0 : m < 0.36f ? -1 : m > 0.64f ? 1 : 0); };
    for (size_t h = 0; h < hud.size(); h++) {
        Draw& d = f.draws[hud[h]];
        float x = (d.box[0] + d.box[2]) / 2, y = (d.box[1] + d.box[3]) / 2;
        for (const Group& k : g)
            if (k.alone == (d.art == 3) && (f.menu || k.stay == (prompt[h] != 0)) && x >= k.b[0] && x <= k.b[2] && y >= k.b[1] && y <= k.b[3]) {
                if (f.menu) { d.mid[0] = (k.b[0] + k.b[2] - EFB_W) / 2; d.mid[1] = (k.b[1] + k.b[3] - f.pic_h) / 2; break; }
                if (k.stay) break;
                d.side[0] = side(k.b[0], k.b[2], EFB_W);
                d.side[1] = side(k.b[1], k.b[3], (float)f.pic_h);
                break;
            }
    }
    std::lock_guard<std::mutex> lk(g_moved_lock);
    g_spread = f.menu && !f.boxed;
    g_spread_h = (float)f.pic_h;
    g_moved.clear();
    if (g_spread) for (const Group& k : g) g_moved.push_back({{k.b[0], k.b[1], k.b[2], k.b[3]}, {(k.b[0] + k.b[2] - EFB_W) / 2, (k.b[1] + k.b[3] - f.pic_h) / 2}});
}

// ---------------------------------------------------------------- matching a frame with the one before
// A drawing is recognised by its shader, textures and size. What fits best is taken as "the same thing, a moment earlier",
// so that render.cpp can show it in between. Whatever has no match follows the camera.
typedef float M34[3][4];
static void mul(const M34 a, const M34 b, M34 o) {
    M34 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + (j == 3 ? a[i][3] : 0);
    memcpy(o, r, sizeof r);
}
bool invert(const float m[3][4], float o[3][4]) {
    float c[3][3], d;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int a = (j + 1) % 3, b = (j + 2) % 3, e = (i + 1) % 3, f = (i + 2) % 3;
            c[i][j] = m[a][e] * m[b][f] - m[a][f] * m[b][e];
        }
    d = m[0][0] * c[0][0] + m[0][1] * c[1][0] + m[0][2] * c[2][0];
    if (fabsf(d) < 1e-12f) return false;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) o[i][j] = c[i][j] / d;
        o[i][3] = -(o[i][0] * m[0][3] + o[i][1] * m[1][3] + o[i][2] * m[2][3]);
    }
    return true;
}
static void eye(const Frame& f, const Draw& d, u32 i, float* o) {  // view-space position of a vertex
    const Vtx& v = f.v[d.v0 + i];
    const VsConst& c = f.vs[d.vs];
    for (u32 k = 0; k < 3; k++) o[k] = dot4(c.tex[(v.mtx + k) & 63], v.pos);
}
static float dist(const float* a, const float* b) { return sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }

static void match(const Frame* a, Frame* b) {
    static const M34 one = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    memcpy(b->cam, one, sizeof one);
    b->cut = true;
    b->old.resize(b->v.size());
    for (size_t i = 0; i < b->v.size(); i++) { memcpy(b->old[i].pos, b->v[i].pos, 12); b->old[i].col = b->v[i].col[0]; }
    // The second round goes by shape alone: some textures, such as the small ones with a character's lighting, are made anew each frame.
    auto sig = [](const Draw& d, int round) {
        u64 look = round ? 0 : d.tex_id ^ (u64)d.shader * 0x9E3779B97F4A7C15ull;
        return look * 31 + ((u64)d.ni << 34 ^ (u64)d.nv << 8 ^ d.kind << 4 ^ d.topo ^ d.zwrite << 7);
    };
    std::vector<u8> taken(a ? a->draws.size() : 0);
    u32 near_ = 0, far_ = 0;
    for (int round = 0; a && round < 2; round++) {
        std::unordered_map<u64, std::vector<int>> have;
        for (size_t i = 0; i < a->draws.size(); i++) if (!taken[i]) have[sig(a->draws[i], round)].push_back((int)i);
        for (Draw& d : b->draws) {
            if (d.kind == K_OFF || d.cross || d.old >= 0 || (round && d.nv <= 8)) continue;
            auto it = have.find(sig(d, round));
            if (it == have.end()) { if (g_cap && round) logf("match %d: nothing alike, ni %u nv %u tex %llX\n", (int)(&d - &b->draws[0]), d.ni, d.nv, d.tex_id); continue; }
            int best = -1;
            float best_d = 1e30f, p[3], q[3];
            bool world = !d.flat;
            float by[2] = {0, 0};  // words go where their button goes: alone, small letters are lost in a fast turn
            if (d.button >= 0) {
                const Draw& n = b->draws[d.button];
                if (n.old < 0) continue;
                for (int i = 0; i < 2; i++) by[i] = n.box[i] + n.box[i + 2] - a->draws[n.old].box[i] - a->draws[n.old].box[i + 2];
            }
            if (world) eye(*b, d, 0, p);
            for (int k : it->second) {
                if (taken[k]) continue;
                float e;
                if (world) {  // where it was, or where it would be if the camera kept turning as before: a fast turn is not a cut
                    eye(*a, a->draws[k], 0, q);
                    float r[3];
                    for (int i = 0; i < 3; i++) r[i] = dot4(a->cam[i], q);
                    e = fminf(dist(p, q), dist(p, r));
                }
                else { const float* c = a->draws[k].box; e = hypotf(c[0] + c[2] + by[0] - d.box[0] - d.box[2], c[1] + c[3] + by[1] - d.box[1] - d.box[3]) / 2; }
                if (e < best_d) { best_d = e; best = k; }
            }
            if (best < 0) continue;
            bool ok = world ? best_d < 0.25f * fabsf(p[2]) + 0.05f * sqrtf(p[0] * p[0] + p[1] * p[1]) + 1e-3f : best_d < (d.button >= 0 ? 10 : 80);
            if (world) (ok ? near_ : far_) += d.ni;
            if (!ok) { if (g_cap) logf("match %d: too far, %g at %g %g %g\n", (int)(&d - &b->draws[0]), best_d, p[0], p[1], p[2]); continue; }
            taken[best] = 1;
            d.old = best;
        }
    }
    b->cut = !a || near_ < far_;
    if (b->cut) for (Draw& d : b->draws) if (!d.flat) d.old = -1;

    // vertices that the game itself moved
    struct Still { M34 m; u32 weight; };
    std::vector<Still> still;
    for (Draw& d : b->draws) {
        if (d.old < 0) continue;
        const Draw& o = a->draws[d.old];
        const Vtx *vn = &b->v[d.v0], *vo = &a->v[o.v0];
        bool same = true, one_mtx = true;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, move = 0;
        for (u32 i = 0; i < d.nv; i++) {
            if (memcmp(vn[i].pos, vo[i].pos, 12)) { same = false; move = fmaxf(move, dist(vn[i].pos, vo[i].pos)); }
            one_mtx &= vn[i].mtx == vn[0].mtx;
            for (int k = 0; k < 3; k++) { lo[k] = fminf(lo[k], vn[i].pos[k]); hi[k] = fmaxf(hi[k], vn[i].pos[k]); }
        }
        if (d.button >= 0 && b->draws[d.button].old < 0) { d.old = -1; continue; }
        if (!same && d.button < 0 && move > (d.flat ? 1.0f : 0.5f) * dist(lo, hi)) { if (g_cap) logf("match %d: vertices %g of %g\n", (int)(&d - &b->draws[0]), move, dist(lo, hi)); d.old = -1; continue; }  // other things under the same name, such as sparks
        for (u32 i = 0; i < d.nv; i++) { memcpy(b->old[d.v0 + i].pos, vo[i].pos, 12); b->old[d.v0 + i].col = vo[i].col[0]; }
        if (same && one_mtx && !d.flat && d.kind == K_WORLD && d.nv > 2) {
            M34 n, p, pi;
            u32 r = vn[0].mtx, q = vo[0].mtx;
            for (u32 k = 0; k < 3; k++) { memcpy(n[k], b->vs[d.vs].tex[(r + k) & 63], 16); memcpy(p[k], a->vs[o.vs].tex[(q + k) & 63], 16); }
            Still s;
            if (invert(p, pi)) { mul(n, pi, s.m); s.weight = d.ni; still.push_back(s); }
        }
    }
    // The camera's own movement is the one most of the unmoving geometry agrees on.
    float best = 0;
    size_t step = still.size() / 24 + 1;
    for (size_t i = 0; i < still.size(); i += step) {
        float w = 0;
        for (const Still& s : still) {
            float e = 0;
            for (int k = 0; k < 12; k++) e = fmaxf(e, fabsf(s.m[0][k] - still[i].m[0][k]) / (k % 4 == 3 ? 0.05f + 0.01f * fabsf(s.m[0][k]) : 0.002f));
            if (e < 1) w += s.weight;
        }
        if (w > best) { best = w; memcpy(b->cam, still[i].m, sizeof(M34)); }
    }
    if (b->cut) memcpy(b->cam, one, sizeof one);
    else {  // now that the camera's movement is known: things that look alike, such as planks of a fence, get their own partner back
        std::unordered_map<u64, std::vector<int>> alike;
        for (size_t i = 0; i < a->draws.size(); i++) { const Draw& o = a->draws[i]; if (o.kind == K_WORLD && !o.flat) alike[(u64)o.ni << 32 | o.nv].push_back((int)i); }
        for (Draw& d : b->draws) {
            if (d.kind != K_WORLD || d.flat || d.nv < 3) continue;
            float p[3], q[3], e[3];
            eye(*b, d, 0, p);
            float tol = 0.02f + 0.001f * fabsf(p[2]);
            auto off = [&](int k) { eye(*a, a->draws[k], 0, q); for (int i = 0; i < 3; i++) e[i] = dot4(b->cam[i], q); return dist(e, p); };
            if (d.old >= 0 && off(d.old) < tol) continue;
            auto it = alike.find((u64)d.ni << 32 | d.nv);
            if (it == alike.end()) continue;
            for (int k : it->second) {
                const Vtx *vn = &b->v[d.v0], *vo = &a->v[a->draws[k].v0];
                if (memcmp(vn->pos, vo->pos, 12) || memcmp(vn[d.nv - 1].pos, vo[d.nv - 1].pos, 12) || off(k) >= tol) continue;
                d.old = k;
                for (u32 i = 0; i < d.nv; i++) { memcpy(b->old[d.v0 + i].pos, vo[i].pos, 12); b->old[d.v0 + i].col = vo[i].col[0]; }
                break;
            }
        }
    }

    // one constant block for every combination of "now" and "before"
    if (a) { b->vs_old = a->vs; b->ps_old = a->ps; } else { b->vs_old.clear(); b->ps_old.clear(); }
    b->vpairs.clear();
    b->ppairs.clear();
    std::unordered_map<u64, int> vk, pk;
    auto pair = [](std::unordered_map<u64, int>& m, std::vector<Pair>& v, int now, int before, bool cam) {
        auto r = m.insert({(u64)(u32)now << 32 | (u32)(before + 1) << 1 | (u32)cam, (int)v.size()});
        if (r.second) v.push_back({now, before, cam, 0});
        return r.first->second;
    };
    for (Draw& d : b->draws) {
        int ov = d.old < 0 ? -1 : a->draws[d.old].vs, op = d.old < 0 ? -1 : a->draws[d.old].ps;
        bool cam = d.old < 0 && !d.flat && d.kind == K_WORLD && !b->cut;
        d.vblock = pair(vk, b->vpairs, d.vs, ov, cam);
        d.pblock = pair(pk, b->ppairs, d.ps, op, false);
        u64& rows = b->vpairs[d.vblock].rows;
        for (u32 i = 0; i < d.nv; i++) rows |= 7ull << (b->v[d.v0 + i].mtx & 63);
    }
}

// ---------------------------------------------------------------- the scene, for the added lighting
// Finds out what moves, where up is and where the light comes from. The light's direction is hidden in the way the game lays
// its shadow picture over the scene.
static void scene(const Frame* a, Frame& f) {
    static std::vector<float> eye_now, eye_before;
    struct Mover { u32 last, times; };
    static std::unordered_map<u64, Mover> moved;  // by shape: when it moved last and how often around then
    struct Shape { u64 id; Draw* d; bool one_mtx; };
    static std::vector<Shape> shapes;
    shapes.clear();
    u32 moves = 0, single = 0;
    static float light[3];                      // in the scene's space
    static bool have_light;
    eye_before.swap(eye_now);
    eye_now.assign(f.v.size() * 3, 0);
    f.eye_old.assign(f.v.size() * 3, 0);
    f.fx_at = -1;
    f.world = false;
    memset(f.sun, 0, sizeof f.sun);
    if (f.menu) return;
    struct Cam { M34 m; u32 weight; };
    static std::vector<Cam> cams;
    cams.clear();
    u32 heavy = 0;
    for (size_t n = 0; n < f.ops.size(); n++) {
        if (f.ops[n].copy) continue;
        Draw& d = f.draws[f.ops[n].at];
        if (d.kind != K_WORLD || d.flat) continue;
        bool one_mtx = true;
        for (u32 i = 0; i < d.nv; i++) {
            eye(f, d, i, &eye_now[(d.v0 + i) * 3]);
            one_mtx &= f.v[d.v0 + i].mtx == f.v[d.v0].mtx;
        }
        u64 shape = (u64)d.ni << 40 ^ (u64)d.nv << 20 ^ (u32)(s32)(f.v[d.v0].uv[0][0] * 1000);
        if (d.old >= 0) {
            const Draw& o = a->draws[d.old];
            memcpy(&f.eye_old[d.v0 * 3], &eye_before[o.v0 * 3], d.nv * 12);
            for (u32 i = 0; i < d.nv && !d.moving; i += d.nv / 16 + 1) {
                const float *p = &eye_now[(d.v0 + i) * 3], *q = &f.eye_old[(d.v0 + i) * 3];
                float e[3];
                for (int k = 0; k < 3; k++) e[k] = dot4(f.cam[k], q);
                d.moving = dist(e, p) > 0.02f + 0.001f * fabsf(p[2]);
                if (g_cap && d.moving) logf("moves by %.3f at %.1f, ni %u\n", dist(e, p), p[2], d.ni);
            }
        }
        if (d.moving && one_mtx) moves += d.ni;
        if (one_mtx) single += d.ni;
        shapes.push_back({shape, &d, one_mtx});
        if (d.blended || !d.zwrite) continue;
        f.fx_at = (int)n + 1;
        if (d.ni > heavy) { heavy = d.ni; f.lens = d.vs; f.lens_ps = d.ps; }
        if (!one_mtx) continue;
        Cam c;
        for (u32 k = 0; k < 3; k++) memcpy(c.m[k], f.vs[d.vs].tex[(f.v[d.v0].mtx + k) & 63], 16);
        c.weight = d.ni;
        bool found = false;
        for (Cam& o : cams) if (!memcmp(o.m, c.m, sizeof c.m)) { o.weight += d.ni; found = true; }
        if (!found) cams.push_back(c);
    }
    bool sure = moves * 2 < single;  // otherwise the camera's own movement was misjudged, as it can be around a cut
    for (Shape& s : shapes) {
        Mover& m = moved[s.id];
        if (s.d->moving && (sure || !s.one_mtx)) {
            if (f.id - m.last > 30) m.times = 0;
            m.times += s.one_mtx ? 1 : 3;
            m.last = f.id;
        }
        s.d->moving = m.times >= 3 && f.id - m.last < 90;
    }
    u32 best = 0;
    for (const Cam& c : cams) {
        bool rigid = true;
        for (int i = 0; i < 3; i++) rigid &= fabsf(c.m[i][0] * c.m[i][0] + c.m[i][1] * c.m[i][1] + c.m[i][2] * c.m[i][2] - 1) < 0.02f;
        if (rigid && c.weight > best) { best = c.weight; memcpy(f.view, c.m, sizeof f.view); f.world = true; }
    }
    if (!f.world) return;
    for (const Draw& d : f.draws) {
        if (d.kind != K_WORLD || d.flat || d.shadow_gen > 7) continue;
        const u32* r = &f.vs[d.vs].reg[0][0];
        u32 info = r[0x40 + d.shadow_gen];
        if ((info >> 4 & 7) || (info >> 7 & 31)) continue;  // not made from the position
        const Vtx& v = f.v[d.v0];
        M34 tm, obj, inv, st;
        for (u32 k = 0; k < 3; k++) {
            memcpy(tm[k], f.vs[d.vs].tex[(v.tmtx[d.shadow_gen] + k) & 63], 16);
            memcpy(obj[k], f.vs[d.vs].tex[(v.mtx + k) & 63], 16);
        }
        if (!(info >> 1 & 1)) { tm[2][0] = tm[2][1] = tm[2][2] = 0; tm[2][3] = 1; }
        if (r[0x12] & 1) {
            M34 post;
            for (u32 k = 0; k < 3; k++) memcpy(post[k], f.vs[d.vs].post[((r[0x50 + d.shadow_gen] & 63) + k) & 63], 16);
            mul(post, tm, tm);
        }
        if (!invert(obj, inv)) continue;
        mul(tm, inv, st);
        if (fabsf(st[2][0]) + fabsf(st[2][1]) + fabsf(st[2][2]) > 1e-4f * fabsf(st[2][3])) continue;  // a lamp, not a sun
        float l[3] = {st[0][1] * st[1][2] - st[0][2] * st[1][1], st[0][2] * st[1][0] - st[0][0] * st[1][2], st[0][0] * st[1][1] - st[0][1] * st[1][0]};
        float n = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]);
        if (n < 1e-12f) continue;
        float up = (f.view[0][1] * l[0] + f.view[1][1] * l[1] + f.view[2][1] * l[2]) / n;
        if (fabsf(up) < 0.1f) continue;
        if (up < 0) n = -n;
        for (int k = 0; k < 3; k++) light[k] = (f.view[0][k] * l[0] + f.view[1][k] * l[1] + f.view[2][k] * l[2]) / n;
        have_light = true;
        break;
    }
    if (have_light) for (int k = 0; k < 3; k++) f.sun[k] = f.view[k][0] * light[0] + f.view[k][1] * light[1] + f.view[k][2] * light[2];
    if (g_set.rt_shadows || g_set.rt_reflect) bvh_build(f, eye_now, true);
    if (g_cap) logf("scene: fx at %d, up %.2f %.2f %.2f, eye at %.1f %.1f %.1f, light %.2f %.2f %.2f, triangles %u moving + %u leaves, %zu moved\n", f.fx_at, f.view[0][1], f.view[1][1], f.view[2][1],
                    -(f.view[0][0] * f.view[0][3] + f.view[1][0] * f.view[1][3] + f.view[2][0] * f.view[2][3]), -(f.view[0][1] * f.view[0][3] + f.view[1][1] * f.view[1][3] + f.view[2][1] * f.view[2][3]),
                    -(f.view[0][2] * f.view[0][3] + f.view[1][2] * f.view[1][3] + f.view[2][2] * f.view[2][3]), light[0], light[1], light[2], f.leaves[0], f.leaves[1], f.prevs.size() / 12);
}

static void log_frame(const Frame& f) {
    static const char* kinds[] = {"world", "full", "off", "hud"};
    logf("frame %u%s: %zu drawings, %zu vertices, %zu/%zu constants, cut %d cam %g %g %g\n", f.id, f.menu ? " (menu)" : "", f.draws.size(), f.v.size(), f.vs.size(), f.ps.size(), f.cut, f.cam[0][3], f.cam[1][3], f.cam[2][3]);
    for (const Op& o : f.ops)
        if (o.copy) {
            const CopyOp& c = f.copies[o.at];
            logf("cap copy %d,%d %dx%d -> %08X %ux%u mode %d clear %d wide %d ram %d\n", c.x, c.y, c.w, c.h, c.to ? c.to->addr : 0, c.to ? c.to->w : 0, c.to ? c.to->h : 0, c.mode, c.clear, c.to && c.to->wide, c.to && c.to->ram);
        } else {
            const Draw& d = f.draws[o.at];
            logf("cap draw %u idx %u %s%s flat %d zw %d bl %d old %d box %.0f,%.0f-%.0f,%.0f vs %d tex", o.at, d.ni, kinds[d.kind], d.moving ? " moving" : "", d.flat, d.zwrite, d.blended, d.old, d.box[0], d.box[1], d.box[2], d.box[3], d.vs);
            for (int i = 0; i < 8; i++) if (d.srv[i] || d.copy[i]) logf(" %.0fx%.0f%s", 1 / f.ps[d.ps].dim[i][0], 1 / f.ps[d.ps].dim[i][1], d.copy[i] ? "C" : "");
            float p[3];
            eye(f, d, 0, p);
            const VsConst& c = f.vs[d.vs];
            float P[6];
            memcpy(P, c.reg[8], 16);
            memcpy(P + 4, c.reg[9], 8);
            logf(" at %.2f %.2f %.2f vp %.3f %.3f %.3f %.3f sc %d,%d-%d,%d proj %.3f %.3f %.3f %.3f %.4f %.3f\n", p[0], p[1], p[2], c.vp[0], c.vp[1], c.vp[2], c.vp[3],
                 d.scissor[0], d.scissor[1], d.scissor[2], d.scissor[3], P[0], P[1], P[2], P[3], P[4], P[5]);
        }
}

static float g_job_aim[4];
// Comparing a finished frame with the one before it and sorting its triangles for the ray tracing can take 20 ms. The game waits for
// its drawing to be done, so this happens on a thread of its own; otherwise the game falls below 30 fps.
static std::mutex g_seal_lock;
static std::condition_variable g_seal_new, g_seal_taken;
static std::deque<Frame*> g_sealing;  // the first one is being worked on
static void seal_thread() {
    Frame* last = 0;  // stays readable: render_recycle keeps the newest frame alive
    for (;;) {
        std::unique_lock<std::mutex> lk(g_seal_lock);
        g_seal_new.wait(lk, [] { return !g_sealing.empty(); });
        Frame* f = g_sealing.front();
        lk.unlock();
        match(last, f);
        scene(last, *f);
        if (g_cap && last) { log_frame(*last); logf("-- next\n"); log_frame(*f); g_cap = 0; }
        last = f;
        render_push(f);
        lk.lock();
        g_sealing.pop_front();
        lk.unlock();
        g_seal_taken.notify_one();
    }
}
static void seal() {
    static bool started;
    if (!started) std::thread(seal_thread).detach();
    started = true;
    static u32 cap_at = getenv("DC_CAP") ? atoi(getenv("DC_CAP")) : 0;
    if (cap_at && now_seconds() >= cap_at) { g_cap = 1; cap_at = 0; }
    flush();
    cur->id = g_frame;
    memcpy(cur->aim, g_job_aim, sizeof cur->aim);
    group_hud(*cur);
    {
        std::unique_lock<std::mutex> lk(g_seal_lock);
        g_seal_taken.wait(lk, [] { return g_sealing.size() < 2; });
        g_sealing.push_back(cur);
    }
    g_seal_new.notify_one();
    new_frame();
}

// ---------------------------------------------------------------- command stream
static u32 g_done_count;
static void load_bp(u32 v) {
    u32 r = v >> 24, d = (bp[r] & ~bp_mask) | (v & bp_mask);
    bp_mask = 0xFFFFFF;
    if (r == 0xFE) { bp_mask = v & 0xFFFFFF; return; }
    if (r >= 0xE0 && r <= 0xE7) {
        u32& t = g_tevreg[d >> 23 & 1][r - 0xE0];
        bp[r] = d;
        if (t == d) return;
        flush();
        t = d;
        ps_dirty = true;
        return;
    }
    bool trigger = r == 0x45 || r == 0x47 || r == 0x48 || r == 0x52 || r == 0x65 || r == 0x66;
    if (bp[r] == d && !trigger) return;
    if (r != 0x47 && r != 0x48 && r != 0x66) flush();
    bp[r] = d;
    switch (r) {
    case 0x45: if (d & 2) { flush(); g_done_count++; pe_finish(); } return;
    case 0x47: pe_token(d & 0xFFFF, false); return;
    case 0x48: pe_token(d & 0xFFFF, true); return;
    case 0x52:
        efb_copy(d);
        if (d >> 14 & 1) { seal(); g_frame++; }
        return;
    case 0x65: {
        u32 src = (bp[0x64] & 0xFFFFFF) << 5, dst = (d & 0x3FF) << 9, n = (d >> 10 & 0x7FF) * 32;
        if (dst + n <= sizeof g_tlut && guest_range_ok(src, n)) memcpy(g_tlut + dst, gptr(src), n);
        tex_dirty = true;
        return;
    }
    case 0x66: g_tex_epoch++; tex_dirty = true; return;
    }
    if (r == 0x59) xf_dirty = state_dirty = true;
    if (r == 0 || (r >= 0x20 && r <= 0x22) || (r >= 0x40 && r <= 0x43)) state_dirty = true;
    if (r >= 0x80 && r < 0xC0 || r == 0 || (r >= 0x27 && r < 0x30)) tex_dirty = true;
    ps_dirty = true;
}

static void load_xf(u32 addr, const u8* p, u32 n) {
    bool same = true;
    for (u32 i = 0; i < n && same; i++) same = addr + i < 0x1060 && xf[addr + i] == be32(p + i * 4);
    if (same) return;
    flush();
    for (u32 i = 0; i < n; i++) if (addr + i < 0x1060) xf[addr + i] = be32(p + i * 4);
    xf_dirty = true;
}

// Runs whole commands from p; returns how many bytes were consumed.
static u32 run(const u8* p, u32 n, bool list) {
    u32 at = 0;
    while (at < n) {
        const u8* q = p + at;
        u32 left = n - at, c = q[0];
        if (c == 0 || c == 0x48) { at++; continue; }
        if (c == 0x08) {
            if (left < 6) break;
            u32 r = q[1], v = be32(q + 2);
            cp[r] = v;
            at += 6;
        } else if (c == 0x10) {
            if (left < 5) break;
            u32 h = be32(q + 1), cnt = (h >> 16 & 15) + 1;
            if (left < 5 + cnt * 4) break;
            load_xf(h & 0xFFFF, q + 5, cnt);
            at += 5 + cnt * 4;
        } else if (c == 0x20 || c == 0x28 || c == 0x30 || c == 0x38) {
            if (left < 5) break;
            u32 v = be32(q + 1), arr = 12 + (c - 0x20) / 8;
            load_xf(v & 0xFFF, gptr(cp[0xA0 + arr]) + (v >> 16) * (cp[0xB0 + arr] & 0xFF), (v >> 12 & 15) + 1);
            at += 5;
        } else if (c == 0x40) {
            if (left < 9) break;
            u32 a = be32(q + 1), len = be32(q + 5);
            if (list || !guest_range_ok(a, len)) die("bad display list %08X+%X", a, len);
            u32 used = run(gptr(a), len, true);
            if (used != len) logf("gx: display list %08X stopped at %X of %X\n", a, used, len);
            at += 9;
        } else if (c == 0x61) {
            if (left < 5) break;
            load_bp(be32(q + 1));
            at += 5;
        } else if (c & 0x80) {
            if (left < 3) break;
            VFmt& f = vfmt(c & 7);
            u32 cnt = be16(q + 1);
            if (left < 3 + cnt * f.size) break;
            if (cnt) draw(c, cnt, q + 3, f);
            at += 3 + cnt * f.size;
        } else {
            logf("gx: unknown opcode %02X at +%X of %X (%s)\n", c, at, n, list ? "list" : "fifo");
            for (u32 i = at > 32 ? at - 32 : 0; i < at + 32 && i < n; i++) logf("%02X ", p[i]);
            die("GP command stream out of sync");
        }
    }
    return at;
}

static std::vector<u8> pending;  // start of a command whose end has not arrived yet
void gx_dump() {
    logf("GPU: %u draw-done events, %zu bytes of an unfinished command:", g_done_count, pending.size());
    for (size_t i = 0; i < pending.size() && i < 48; i++) logf(" %02X", pending[i]);
    logf("\n");
}
// The GPU runs on its own thread, as the real one runs beside the CPU. The CPU thread hands over
// copies of the FIFO contents; draw-done and token events travel back through pe_finish/pe_token.
struct Job { std::vector<u8> bytes; float aim[4]; };
static std::mutex g_job_lock;
static std::condition_variable g_job_new, g_job_taken;
static std::deque<Job> g_jobs;
static u32 g_job_bytes;
static bool g_gpu_busy;

static void gpu_thread() {
    new_frame();
    std::unique_lock<std::mutex> lk(g_job_lock);
    for (;;) {
        g_gpu_busy = false;
        g_job_new.wait(lk, [] { return !g_jobs.empty(); });
        g_gpu_busy = true;
        Job j = std::move(g_jobs.front());
        g_jobs.pop_front();
        g_job_bytes -= (u32)j.bytes.size();
        lk.unlock();
        g_job_taken.notify_one();
        memcpy(g_job_aim, j.aim, sizeof g_job_aim);
        pending.insert(pending.end(), j.bytes.begin(), j.bytes.end());
        u32 used = run(pending.data(), (u32)pending.size(), false);
        pending.erase(pending.begin(), pending.begin() + used);
        lk.lock();
    }
}
static void submit(std::unique_lock<std::mutex>& lk) {
    static bool started;
    if (!started) std::thread(gpu_thread).detach();
    started = true;
    lk.unlock();
    g_job_new.notify_one();
}
void gx_burst(const u8* data, u32 len) {
    std::unique_lock<std::mutex> lk(g_job_lock);
    g_job_taken.wait(lk, [] { return g_job_bytes < 4 << 20; });  // the CPU may not run away from the GPU
    if (g_jobs.empty()) g_jobs.push_back(Job{});
    g_jobs.back().bytes.insert(g_jobs.back().bytes.end(), data, data + len);
    g_job_bytes += len;
    memcpy(g_jobs.back().aim, g_aim, sizeof g_aim);
    submit(lk);
}
bool gx_idle() {
    std::lock_guard<std::mutex> lk(g_job_lock);
    return g_jobs.empty() && !g_gpu_busy;
}
