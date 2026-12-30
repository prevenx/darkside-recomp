// Builds the HLSL pixel shader for one TEV configuration (integer maths, as the hardware does it).
#include "gx_shaders.h"
#include <stdarg.h>
#include <stdio.h>

static std::string s;
static void out(const char* fmt, ...) {
    char b[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    s += b;
}

static const char* CIN[] = {"prev.rgb", "prev.aaa", "c0.rgb", "c0.aaa", "c1.rgb", "c1.aaa", "c2.rgb", "c2.aaa",
                            "tx.rgb", "tx.aaa", "ras.rgb", "ras.aaa", "int3(255,255,255)", "int3(128,128,128)", "kc.rgb", "int3(0,0,0)"};
static const char* AIN[] = {"prev.a", "c0.a", "c1.a", "c2.a", "tx.a", "ras.a", "kc.a", "0"};
static const char* REG[] = {"prev", "c0", "c1", "c2"};
static const int FRAC[] = {255, 223, 191, 159, 128, 96, 64, 32};

static std::string konst(u32 sel, bool alpha) {
    char b[64];
    if (sel < 8) sprintf(b, "%d", FRAC[sel]);
    else if (sel >= 12 && sel < 16 && !alpha) sprintf(b, "mixc(K0[%u], K[%u]).rgb", sel - 12, sel - 12);
    else if (sel >= 16) sprintf(b, "mixc(K0[%u], K[%u]).%c", sel & 3, sel & 3, "rgba"[(sel - 16) >> 2]);
    else sprintf(b, "0");
    return b;
}

static void combine(const char* dst, const char* sw, bool alpha, u32 env, const std::string& a, const std::string& b, const std::string& c, const std::string& d) {
    const char* ty = alpha ? "int" : "int3";
    u32 bias = env >> 16 & 3, op = env >> 18 & 1, clamp = env >> 19 & 1, shift = env >> 20 & 3;
    out("{ %s a = %s & 255, b = %s & 255, c = %s & 255, d = %s, r;\n", ty, a.c_str(), b.c_str(), c.c_str(), d.c_str());
    if (bias != 3) {
        static const char* sh[] = {"", " << 1", " << 2", " >> 1"};
        out("c += c >> 7; r = (a * (256 - c) + b * c + 128) >> 8; r = (d %c r + %d)%s;\n", op ? '-' : '+', bias == 1 ? 128 : bias == 2 ? -128 : 0, sh[shift]);
    } else {
        const char* cmp = op ? "==" : ">";
        if (shift == 3) {
            if (alpha) out("r = d + (a %s b ? c : 0);\n", cmp);
            else out("r = d + int3(a.r %s b.r ? c.r : 0, a.g %s b.g ? c.g : 0, a.b %s b.b ? c.b : 0);\n", cmp, cmp, cmp);
        } else {  // the packed compares always look at the colour inputs
            static const char* w[] = {"dot(%s, int3(1, 0, 0))", "dot(%s, int3(1, 256, 0))", "dot(%s, int3(1, 256, 65536))"};
            char x[64], y[64];
            sprintf(x, w[shift], "ca");
            sprintf(y, w[shift], "cb");
            out("r = d + (%s %s %s ? c : 0);\n", x, cmp, y);
        }
    }
    out("%s.%s = clamp(r, %s); }\n", dst, sw, clamp ? "0, 255" : "-1024, 1023");
}

static std::string swz(const PsKey& k, u32 table) {
    std::string r;
    u32 a = k.swap[table * 2], b = k.swap[table * 2 + 1];
    r += "rgba"[a & 3];
    r += "rgba"[a >> 2 & 3];
    r += "rgba"[b & 3];
    r += "rgba"[b >> 2 & 3];
    return r;
}

std::string gen_ps(const PsKey& k) {
    s.clear();
    u32 stages = (k.genmode >> 10 & 15) + 1, nind = k.genmode >> 16 & 7, ntex = k.genmode & 15;
    out("cbuffer P : register(b0) { int4 C[4]; int4 K[4]; float4 dim[8]; float4 su[8]; int4 IM[6]; float4 fog; int4 fogc; int4 misc; int4 C0[4]; int4 K0[4]; };\n"
        "cbuffer V : register(b1) { float alpha; float surf; float relief; float gloss; float2 vscale; float2 voffset; float4 sunv; };\n"
        "Texture2D tex[8] : register(t0);\nSamplerState smp[8] : register(s0);\n"
        "struct I { float4 pos : SV_Position; float4 c0 : C0; float4 c1 : C1; float3 t[8] : T; float3 p : P; float3 n : N; };\n"
        "struct O { float4 c : SV_Target0; float4 a : SV_Target1;%s };\n"
        "int4 q(float4 v) { return int4(round(v * 255)); }\n"
        "int4 mixc(int4 a, int4 b) { return int4(round(lerp(float4(a), float4(b), alpha))); }\n"
        "float2 at(float2 uv, float4 d) { return uv * d.xy * d.zw + 0.5 * (1 - d.zw); }\n"
        "O main(I i) {\nint4 prev = mixc(C0[0], C[0]), c0 = mixc(C0[1], C[1]), c1 = mixc(C0[2], C[2]), c2 = mixc(C0[3], C[3]), tx = 0, ras = 0, kc = 0;\n"
        "int2 tc = 0; int abump = 0; int3 ca, cb;\n", k.ztex >> 2 & 3 ? " float z : SV_Depth;" : "");
    for (u32 t = 0; t < 8; t++)
        if (t < ntex) out("float2 uv%u = (i.t[%u].z != 0 ? i.t[%u].xy / i.t[%u].z : i.t[%u].xy) * su[%u].xy;\n", t, t, t, t, t, t);
        else out("float2 uv%u = 0;\n", t);
    for (u32 n = 0; n < nind; n++) {
        u32 ref = k.iref >> (n * 6), sc = k.iscale[n >> 1] >> (n & 1 ? 8 : 0);
        out("int3 ind%u = q(tex[%u].Sample(smp[%u], at(uv%u * float2(%g, %g), dim[%u]))).abg;\n", n, ref & 7, ref & 7, ref >> 3 & 7,
            1.0 / (1 << (sc & 15)), 1.0 / (1 << (sc >> 4 & 15)), ref & 7);
    }
    for (u32 n = 0; n < stages; n++) {
        u32 tr = k.tref[n >> 1] >> (n & 1 ? 12 : 0), map = tr & 7, coord = tr >> 3 & 7, chan = tr >> 7 & 7;
        u32 ce = k.cenv[n], ae = k.aenv[n], ic = k.icmd[n], ks = k.ksel[n >> 1] >> (n & 1 ? 14 : 4);
        bool indirect = nind && ic;
        out("// stage %u\n", n);
        if (indirect) {
            u32 bt = ic & 3, fmt = ic >> 2 & 3, bias = ic >> 4 & 7, bs = ic >> 7 & 3, mid = ic >> 9 & 3, mt = ic >> 11 & 3, sw = ic >> 13 & 7, tw = ic >> 16 & 7;
            static const int mask[] = {255, 31, 15, 7}, amask[] = {0xF8, 0xE0, 0xF0, 0xF8};
            const char* src = bt < nind ? "" : "0; //";
            if (bs) out("abump = (%sind%u.%c) & %d;\n", src, bt, "?xyz"[bs], amask[fmt]);
            out("{ int3 d = (%sind%u) & %d; d += int3(%d, %d, %d);\nint2 f = int2(floor(uv%u * 128)), o = 0;\n", src, bt, mask[fmt],
                bias & 1 ? (fmt ? 1 : -128) : 0, bias & 2 ? (fmt ? 1 : -128) : 0, bias & 4 ? (fmt ? 1 : -128) : 0, coord);
            if (mid) {
                u32 m = (mid - 1) * 2;
                if (mt == 0) out("o = int2(dot(IM[%u].xyz, d), dot(IM[%u].xyz, d)) >> 3;\n", m, m + 1);
                else out("o = (f * d.%s) >> 8;\n", mt == 1 ? "xx" : "yy");
                out("int sh = IM[%u].w; o = sh >= 0 ? o >> sh : o << -sh;\n", m);
            }
            auto wrap = [](u32 w, char c) {
                char b[64];
                if (w == 0) sprintf(b, "f.%c", c);
                else if (w >= 6) sprintf(b, "0");
                else sprintf(b, "f.%c & %d", c, (256 >> (w - 1)) * 128 - 1);
                return std::string(b);
            };
            out("tc = %sint2(%s, %s) + o; }\n", ic >> 20 & 1 ? "tc + " : "", wrap(sw, 'x').c_str(), wrap(tw, 'y').c_str());
        }
        if (tr & 0x40) {
            std::string sw = swz(k, ae >> 2 & 3);
            if (indirect) out("tx = q(tex[%u].Sample(smp[%u], at(float2(tc) / 128, dim[%u]))).%s;\n", map, map, map, sw.c_str());
            else out("tx = q(tex[%u].Sample(smp[%u], at(uv%u, dim[%u]))).%s;\n", map, map, coord, map, sw.c_str());
        } else out("tx = 255;\n");
        std::string rsw = swz(k, ae & 3);
        if (chan < 2) out("ras = q(i.c%u).%s;\n", chan, rsw.c_str());
        else if (chan == 5) out("ras = abump;\n");
        else if (chan == 6) out("ras = abump | abump >> 5;\n");
        else out("ras = 0;\n");
        out("kc = int4(%s", ((ks & 31) < 12 || (ks & 31) >= 16) ? "" : "");
        std::string kc = konst(ks & 31, false), ka = konst(ks >> 5 & 31, true);
        if ((ks & 31) >= 12 && (ks & 31) < 16) out("%s, %s);\n", kc.c_str(), ka.c_str());
        else out("%s, %s, %s, %s);\n", kc.c_str(), kc.c_str(), kc.c_str(), ka.c_str());
        out("ca = %s & 255; cb = %s & 255;\n", CIN[ce >> 12 & 15], CIN[ce >> 8 & 15]);
        // both combiners read the registers as they were before the stage
        out("int4 r%u = 0;\n", n);
        char rn[8];
        sprintf(rn, "r%u", n);
        combine(rn, "rgb", false, ce, CIN[ce >> 12 & 15], CIN[ce >> 8 & 15], CIN[ce >> 4 & 15], CIN[ce & 15]);
        combine(rn, "a", true, ae, AIN[ae >> 13 & 7], AIN[ae >> 10 & 7], AIN[ae >> 7 & 7], AIN[ae >> 4 & 7]);
        out("%s.rgb = %s.rgb; %s.a = %s.a;\n", REG[ce >> 22 & 3], rn, REG[ae >> 22 & 3], rn);
        if (n == stages - 1) out("prev = int4(%s.rgb, %s.a) & 255;\n", REG[ce >> 22 & 3], REG[ae >> 22 & 3]);
    }
    if (k.cross) out("prev.rgb = q(tex[0].Sample(smp[0], uv0 * dim[0].xy)).rgb;\n");  // own crosshair colour instead of the game's
    static const char* cmp[] = {"false", "prev.a < %s", "prev.a == %s", "prev.a <= %s", "prev.a > %s", "prev.a != %s", "prev.a >= %s", "true"};
    if (k.alpha != 0x3F) {
        char a[64], b[64];
        sprintf(a, cmp[k.alpha & 7], "misc.x");
        sprintf(b, cmp[k.alpha >> 3 & 7], "misc.y");
        static const char* logic[] = {"(%s) && (%s)", "(%s) || (%s)", "(%s) != (%s)", "(%s) == (%s)"};
        char e[160];
        sprintf(e, logic[k.alpha >> 6 & 3], a, b);
        out("if (!(%s)) discard;\n", e);
    }
    // relief: the texture's own light and dark, read as height, shifts how the light falls on it
    u32 t0 = k.tref[0];
    bool textured = t0 & 0x40 && !(nind && k.icmd[0]);
    out("float3 sx = ddx(i.p), sy = ddy(i.p), nrm = dot(i.n, i.n) > 0.1 ? normalize(i.n) : normalize(cross(sx, sy) + 1e-9);\n"
        "if (dot(nrm, i.p) > 0) nrm = -nrm;\nfloat3 bump = nrm;\n");
    if (textured) out("float2 bu = uv%u * dim[%u].xy, bx = ddx(bu), by = ddy(bu);\n", t0 >> 3 & 7, t0 & 7);
    out("if (surf > 0 && relief + gloss > 0) {\n");
    if (textured)
        out("if (dim[%u].x < 0.021 && dim[%u].y < 0.021) {\nfloat2 e = dim[%u].xy;\n"
            "#define H(o) dot(tex[%u].SampleGrad(smp[%u], bu + o, bx, by).rgb, float3(0.3, 0.59, 0.11))\n"
            "float2 g = float2(H(float2(e.x, 0)) - H(float2(-e.x, 0)), H(float2(0, e.y)) - H(float2(0, -e.y))) / (2 * e);\n"
            "float3 r1 = cross(sy, nrm), r2 = cross(nrm, sx);\nfloat det = dot(sx, r1), unit = sqrt(dot(sx, sx) + dot(sy, sy)) / max(length(float4(bx / e, by / e)), 1e-5);\n"
            "bump = normalize(abs(det) * nrm - sign(det) * (dot(g, bx) * r1 + dot(g, by) * r2) * relief * unit * 1.6);\n}\n", t0 & 7, t0 & 7, t0 & 7, t0 & 7, t0 & 7);
    out("float3 ld = sunv.w > 0 ? sunv.xyz : float3(-0.32, 0.64, 0.70), c = prev.rgb / 255.0;\n"
        "float s = pow(saturate(dot(bump, normalize(ld - normalize(i.p)))), 28) * saturate(dot(nrm, ld) * 4) * gloss;\n"
        "c = c * (1 + (dot(bump, ld) - dot(nrm, ld)) * 1.1) + s * (c * 1.2 + 0.05);\n"
        "prev.rgb = int3(round(saturate(c) * 255));\n}\n");
    out("O o;\nfloat zc = i.pos.z * 16777215;\n");
    if (k.ztex >> 2 & 3) {
        static const char* zs[] = {"tx.a", "tx.a * 256 + tx.r", "tx.r * 65536 + tx.g * 256 + tx.b", "0"};
        out("int zt = %s + misc.w%s; zt &= 0xFFFFFF; zc = zt; o.z = zt / 16777215.0;\n", zs[k.ztex & 3], (k.ztex >> 2 & 3) == 1 ? " + int(zc)" : "");
    }
    u32 ft = k.fog >> 1 & 7;
    if (ft) {
        if (k.fog & 1) out("float ze = fog.x * zc / 16777216;\n");
        else out("float ze = fog.x * 16777216 / (fog.y - floor(zc / fog.w));\n");
        out("float f = saturate(ze - fog.z);\n");
        if (ft == 4) out("f = 1 - exp2(-8 * f);\n");
        else if (ft == 5) out("f = 1 - exp2(-8 * f * f);\n");
        else if (ft == 6) out("f = exp2(-8 * (1 - f));\n");
        else if (ft == 7) out("f = 1 - f; f = exp2(-8 * f * f);\n");
        out("int fi = int(round(f * 256)); prev.rgb = (prev.rgb * (256 - fi) + fogc.rgb * fi) >> 8;\n");
    }
    out("o.c = prev / 255.0; o.a = surf >= 1 ? float4(bump * 0.5 + 0.5, surf / 3) : o.c.a;\n%sreturn o;\n}\n", k.dstalpha ? "o.c.a = misc.z / 255.0;\n" : "");
    return s;
}
