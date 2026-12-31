// HLSL for the GX transform unit, the generated TEV pixel shaders and EFB copies.
#pragma once
#include "guest.h"
#include <string>

static const char VS_GX[] = R"(
cbuffer C : register(b0) { float4 T[64]; float4 N[32]; float4 PT[64]; uint4 L[32]; uint4 R[24]; float4 vp; float4 dz;
                         float4 T0[64]; float4 PT0[64]; float4 PR0[2]; };  // the same, one game frame earlier
cbuffer V : register(b1) { float alpha; float surf; float relief; float gloss; float2 vscale; float2 voffset; float4 sunv; float4 lightm[3]; float lit; float was; float2 jitter; };  // see View in gfx.h
struct I { float3 pos : POS; uint mtx : MTX; float3 n0 : NRM0; float3 n1 : NRM1; float3 n2 : NRM2; float4 c0 : COL0; float4 c1 : COL1;
           float4 uv0 : UV0; float4 uv1 : UV1; float4 uv2 : UV2; float4 uv3 : UV3; uint4 t0 : TMTX0; uint4 t1 : TMTX1; float3 pos0 : POS1; float4 col0 : COL2; };
struct O { float4 pos : SV_Position; float4 c0 : C0; float4 c1 : C1; float3 t[8] : T; float3 p : P; float3 n : N; float2 clip : SV_ClipDistance; float4 here : HERE; float4 was : WAS; };
uint reg(uint r) { return R[r >> 2][r & 3]; }
float4 rgba(uint v) { return float4(v >> 24, v >> 16 & 255, v >> 8 & 255, v & 255) / 255.0; }
float3 xform(float4 v, uint row, float k) { return float3(dot(lerp(T0[row & 63], T[row & 63], k), v), dot(lerp(T0[row + 1 & 63], T[row + 1 & 63], k), v), dot(lerp(T0[row + 2 & 63], T[row + 2 & 63], k), v)); }
float3 nrmx(float3 n, uint row) { return float3(dot(N[row & 31].xyz, n), dot(N[row + 1 & 31].xyz, n), dot(N[row + 2 & 31].xyz, n)); }
float4 light(uint ctl, float4 mat, float4 amb, float3 p, float3 n) {
    if (!(ctl & 2)) return mat;
    float4 acc = amb;
    uint mask = (ctl >> 2 & 15) | (ctl >> 7 & 0xF0), dif = ctl >> 7 & 3, att = ctl >> 9 & 3;
    [loop] for (uint i = 0; i < 8; i++) {
        if (!(mask >> i & 1)) continue;
        float4 col = rgba(L[i * 4][3]);
        float3 cosa = asfloat(L[i * 4 + 1].xyz), dist = float3(asfloat(L[i * 4 + 1].w), asfloat(L[i * 4 + 2].xy));
        float3 lp = float3(asfloat(L[i * 4 + 2].zw), asfloat(L[i * 4 + 3].x)), ld = asfloat(L[i * 4 + 3].yzw), dir;
        float a = 1;
        if (att == 3) {
            dir = lp - p;
            float d2 = dot(dir, dir), d = sqrt(d2);
            dir = d > 0 ? dir / d : float3(0, 0, 0);
            a = max(0, dot(dir, ld));
            a = max(0, cosa.x + cosa.y * a + cosa.z * a * a) / dot(dist, float3(1, d, d2));
        } else if (att == 1) {
            dir = normalize(lp);
            a = dot(n, dir) >= 0 ? max(0, dot(n, ld)) : 0;
            float3 v = float3(1, a, a * a), k = dif == 0 ? dist : normalize(dist);
            a = max(0, dot(cosa, v)) / dot(k, v);
        } else {
            dir = lp - p;
            dir = dot(dir, dir) > 0 ? normalize(dir) : n;
        }
        float dn = dif == 0 ? 1 : dot(dir, n);
        if (dif == 2) dn = max(0, dn);
        acc += a * dn * col;
    }
    return mat * saturate(acc);
}
float4 project(float3 p, float k) {
    float4 pa = lerp(PR0[0], asfloat(R[8]), k);
    float P0 = pa.x, P1 = pa.y, P2 = pa.z, P3 = pa.w, P4 = asfloat(reg(0x24)), P5 = asfloat(reg(0x25));
    if (reg(0x26) == 0) return float4(P0 * p.x + P1 * p.z, P2 * p.y + P3 * p.z, P4 * p.z + P5, -p.z);
    return float4(P0 * p.x + P1, P2 * p.y + P3, P4 * p.z + P5, 1);
}
float4 place(float4 c) {
    float4 q = float4(c.x * vp.x + c.w * vp.z, c.y * vp.y + c.w * vp.w, c.z * dz.x + c.w * dz.y, c.w);
    q.xy = q.xy * vscale + q.w * voffset;
    return q;
}
O main(I v) {
    O o;
    o.was = place(project(xform(float4(lerp(v.pos0, v.pos, was), 1), v.mtx, was), was));
    v.pos = lerp(v.pos0, v.pos, alpha);
    v.c0 = lerp(v.col0, v.c0, alpha);
    float3 p = xform(float4(v.pos, 1), v.mtx, alpha);
    float3 n = nrmx(v.n0, v.mtx);
    n = dot(n, n) > 0 ? normalize(n) : n;
    float4 c = project(p, alpha);
    o.clip = float2(c.z + c.w, -c.z);
    o.pos = o.here = place(c);
    o.pos.xy += o.pos.w * jitter;
    o.p = p;
    o.n = n;
    if (lit > 0) {
        float4 h = float4(p, 1);
        o.pos = float4(dot(lightm[0], h) * 2 - 1, 1 - dot(lightm[1], h) * 2, dot(lightm[2], h), 1);
        o.clip = 1;
    }
    float4 vc[2] = {v.c0, v.c1}, oc[2];
    [unroll] for (uint i = 0; i < 2; i++) {
        uint cc = reg(0xE + i), ac = reg(0x10 + i);
        float4 mr = rgba(reg(0xC + i)), ar = rgba(reg(0xA + i));
        float4 mat = float4(cc & 1 ? vc[i].rgb : mr.rgb, ac & 1 ? vc[i].a : mr.a);
        float4 amb = float4(cc >> 6 & 1 ? vc[i].rgb : ar.rgb, ac >> 6 & 1 ? vc[i].a : ar.a);
        oc[i] = float4(light(cc, mat, amb, p, n).rgb, light(ac, mat, amb, p, n).a);
    }
    o.c0 = oc[0];
    o.c1 = oc[1];
    float2 uv[8] = {v.uv0.xy, v.uv0.zw, v.uv1.xy, v.uv1.zw, v.uv2.xy, v.uv2.zw, v.uv3.xy, v.uv3.zw};
    uint tm[8] = {v.t0.x, v.t0.y, v.t0.z, v.t0.w, v.t1.x, v.t1.y, v.t1.z, v.t1.w};
    uint num = reg(0x3F);
    float3 ot[8];
    { [unroll] for (uint k = 0; k < 8; k++) ot[k] = float3(0, 0, 1); }
    [loop] for (uint g = 0; g < 8; g++) {
        if (g >= num) continue;
        uint info = reg(0x40 + g), type = info >> 4 & 7, src = info >> 7 & 31;
        float3 t;
        if (type == 0) {
            float3 s = src == 0 ? v.pos : src == 1 ? v.n0 : src == 3 ? v.n1 : src == 4 ? v.n2 : src >= 5 ? float3(uv[min(src - 5, 7)], 1) : float3(0, 0, 0);
            if (!(info >> 2 & 1)) s.z = 1;
            t = xform(float4(s, 1), tm[g], alpha);
            if (!(info >> 1 & 1)) t.z = 1;
        } else if (type == 1) {
            float3 lp = float3(asfloat(L[(info >> 15 & 7) * 4 + 2].zw), asfloat(L[(info >> 15 & 7) * 4 + 3].x));
            float3 d = normalize(lp - p);
            t = ot[info >> 12 & 7] + float3(dot(d, nrmx(v.n1, v.mtx)), dot(d, nrmx(v.n2, v.mtx)), 0);
        } else t = float3(type == 2 ? oc[0].rg : oc[1].rg, 1);
        if (reg(0x12) & 1 && type == 0) {
            uint pi = reg(0x50 + g);
            if (pi >> 8 & 1) t = dot(t, t) > 0 ? normalize(t) : t;
            float4 h = float4(t, 1);
            t = float3(dot(lerp(PT0[pi & 63], PT[pi & 63], alpha), h), dot(lerp(PT0[pi + 1 & 63], PT[pi + 1 & 63], alpha), h), dot(lerp(PT0[pi + 2 & 63], PT[pi + 2 & 63], alpha), h));
        }
        ot[g] = t;
    }
    { [unroll] for (uint m = 0; m < 8; m++) o.t[m] = ot[m]; }
    return o;
}
)";

static const char HLSL_MOTION[] = R"(
struct O { float4 pos : SV_Position; float4 c0 : C0; float4 c1 : C1; float3 t[8] : T; float3 p : P; float3 n : N; float2 clip : SV_ClipDistance; float4 here : HERE; float4 was : WAS; };
float2 ps_motion(O i) : SV_Target { return i.was.w > 0 ? (i.was.xy / i.was.w - i.here.xy / i.here.w) * float2(0.5, -0.5) : 0; }  // in pictures, downwards
)";
static const char HLSL_QUAD[] = R"(
cbuffer Q : register(b0) { float4 src; float4 color; float depth; int mode; int opaque; int pad; float4 extra; float4 wide; float4 look; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct O { float4 pos : SV_Position; float2 uv : UV; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 p = float2(id << 1 & 2, id & 2);
    o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, depth, 1);
    o.uv = src.xy + p * src.zw;
    return o;
}
float4 ps_clear() : SV_Target { return color; }
float ps_depth(O i) : SV_Target { return tex.Load(int3(i.pos.xy, 0)).r; }
// Final picture: scaling, edge smoothing, sharpening and colour. color = brightness, contrast, 1/gamma, saturation;
// extra = source texel size, sharpening; opaque = hard pixels; pad = edge smoothing; mode = frame rate or -1.
float3 px(float2 uv, float2 foot) {  // average over the area one screen pixel covers
    if (opaque) return tex.SampleLevel(smp, (floor(uv / extra.xy) + 0.5) * extra.xy, 0).rgb;
    float2 d = foot * 0.25;
    return (tex.SampleLevel(smp, uv + d, 0).rgb + tex.SampleLevel(smp, uv - d, 0).rgb
          + tex.SampleLevel(smp, uv + float2(d.x, -d.y), 0).rgb + tex.SampleLevel(smp, uv + float2(-d.x, d.y), 0).rgb) / 4;
}
float luma(float3 c) { return dot(c, float3(0.3, 0.59, 0.11)); }
bool digit(int n, int2 p) {  // 3x5 font
    static const int font[10] = {31599, 11415, 29671, 29647, 23497, 31183, 31215, 29257, 31727, 31695};
    return p.x >= 0 && p.x < 3 && p.y >= 0 && p.y < 5 && (font[n] >> (14 - p.y * 3 - p.x) & 1);
}
float4 ps_present(O i) : SV_Target {
    float2 foot = float2(ddx(i.uv.x), ddy(i.uv.y)), e = max(foot, extra.xy);
    float3 c = px(i.uv, foot);
    float2 in43 = (i.uv - 0.5) * wide.xy + 0.5;  // a menu keeps its shape; beside it goes its edge, dark and blurred
    if (any(in43 < 0) || any(in43 > 1)) {
        float2 m = in43 < 0 ? -in43 * 0.08 : in43 > 1 ? 1 - (in43 - 1) * 0.08 : in43;  // only its outermost strip, or logos would show up again
        c = 0;
        [unroll] for (int k = 0; k < 24; k++) {
            float a = k * 2.4;
            c += tex.SampleLevel(smp, (clamp(m + float2(cos(a), sin(a)) * sqrt(k + 0.5) * 0.02, 0.004, 0.996) - 0.5) / wide.xy + 0.5, 0).rgb / 24;
        }
        float2 far = max(-in43, in43 - 1);
        return float4(c * 0.45 * saturate(1 - max(far.x, far.y) * 0.8), 1);
    }
    if (pad || extra.z > 0) {
        float3 n = px(i.uv - float2(0, e.y), foot), s = px(i.uv + float2(0, e.y), foot), w = px(i.uv - float2(e.x, 0), foot), o = px(i.uv + float2(e.x, 0), foot);
        float ln = luma(n), ls = luma(s), lw = luma(w), lo = luma(o), lc = luma(c);
        float hi = max(lc, max(max(ln, ls), max(lw, lo))), lowest = min(lc, min(min(ln, ls), min(lw, lo)));
        float3 sharp = c + (c - (n + s + w + o) / 4) * extra.z * 1.5;
        if (pad && hi - lowest > max(0.06, hi * 0.15)) {  // blur along the edge, not across it
            float2 along = float2(ls - ln, lw - lo);
            along /= max(max(abs(along.x), abs(along.y)), 0.02);
            c = (c * 2 + px(i.uv + along * e * 0.75, foot) + px(i.uv - along * e * 0.75, foot)) / 4;
        } else c = sharp;
    }
    c = (c - 0.5) * color.y + 0.5 + color.x;
    c = saturate(lerp(luma(c).xxx, c, color.w));
    c = pow(c, color.z);
    c *= 1 + look.z * float3(0.10, 0.01, -0.14);  // warmer or colder
    if (look.x > 0) { float2 m = (i.uv - 0.5) * float2(1.15, 1); c *= 1 - look.x * smoothstep(0.12, 0.75, dot(m, m) * 1.6); }
    if (look.y > 0) {  // film grain, strongest in the middle tones
        float2 at = floor(i.pos.xy / 1.5) + look.w * float2(37.31, 17.77);
        float r = frac(sin(dot(at, float2(12.9898, 78.233))) * 43758.5453) + frac(sin(dot(at, float2(39.346, 11.135))) * 24634.6345) - 1;
        c += r * look.y * 0.16 * sqrt(saturate(luma(c))) * (1.15 - luma(c));
    }
    c = saturate(c);
    if (mode >= 0) {
        int2 p = int2(i.uv / foot) / 4 - int2(4, 4);
        int m = min(mode, 999);
        if (all(p >= -1) && p.x < 12 && p.y < 6) c = digit(m / 100, p) || digit(m / 10 % 10, p - int2(4, 0)) || digit(m % 10, p - int2(8, 0)) ? float3(0.4, 1, 0.5) : c * 0.3;
    }
    if (wide.z > 0) {  // HDR: the picture as before at the chosen white; only what the game showed as glaring goes beyond
        float glare = smoothstep(0.62, 1.0, lerp(luma(c), max(c.r, max(c.g, c.b)), 0.3));
        c = pow(max(c, 0), 2.2) * (1 + (wide.w - 1) * glare * glare) * wide.z;
    }
    return float4(c, 1);
}
float4 ps_copy(O i) : SV_Target {
    float4 c = tex.Sample(smp, i.uv);
    if (mode >= 32) {
        uint z = (uint)(c.r * 16777215.0 + 0.5);
        float hi = (z >> 16) / 255.0, mid = (z >> 8 & 255) / 255.0, lo = (z & 255) / 255.0;
        switch (mode - 32) {
        case 3: case 11: return float4(hi, hi, hi, mid);
        case 6: return float4(hi, mid, lo, 1);
        case 9: return mid;
        case 10: return lo;
        case 12: return float4(mid, mid, mid, lo);
        }
        return hi;
    }
    if (mode == 0) return float4(c.rgb, 1);
    if (opaque) c.a = 1;
    if (mode > 16) c.rgb = dot(c.rgb, float3(0.257, 0.504, 0.098)) + 16 / 255.0;
    switch ((mode - 1) & 15) {
    case 0: case 1: case 8: return c.r;
    case 2: case 3: return c.rrra;
    case 4: return float4(c.rgb, 1);
    case 7: return c.a;
    case 9: return c.g;
    case 10: return c.b;
    case 11: return c.rrrg;
    case 12: return c.gggb;
    }
    return c;
}
)";

struct PsKey { u32 genmode, cenv[16], aenv[16], icmd[16], tref[8], ksel[8], iref, iscale[2], alpha, fog, dstalpha, ztex, cross; u8 swap[8]; };
std::string gen_ps(const PsKey& k);
