// HLSL for the added lighting: ambient occlusion, ray traced shadows and reflections, light shafts.
#pragma once
static const char HLSL_FX[] = R"(
cbuffer F : register(b0) {
    float4 un;       // screen -> view: x = w * (ndc.x * un.x + un.z), y = w * (ndc.y * un.y + un.w), z = -w
    float4 zz;       // w = zz.x / (depth - zz.y); zz.z = distance where effects end; zz.w = size of a person
    float4 back[3];  // view space of this very moment -> view space of the game's frame, where the triangles are
    float4 sun;      // towards the light; w = 0: none known
    float4 up;
    float4 amount;   // occlusion, shadows, reflections, shafts
    float4 lm[3];    // view space -> light map
    uint4 tree;      // leaves of the moving tree and of the still one; then where the latter's nodes and triangles start
    float4 px;       // texel of the effect picture, texel of the full picture
    float4 more;     // alpha, layer to look at (tests)
    float4 fogc;
    float4 re[3];    // view space of this moment -> view space of the previous picture
    float4 un0;      // un of the previous picture
    float4 keep;     // how much of it stays: still things, moving things; z = shifts the dither pattern
    float4 fwd[3];   // the frame of the game -> this moment, the other way round than back
};
Texture2D zt : register(t0);
Texture2D nt : register(t1);      // normal; a = 0 nothing, 1/3 still, 2/3 moving
Texture2D ct : register(t2);
Texture2D ft : register(t3);
Texture2D rt : register(t4);
Texture2D lt : register(t5);
Buffer<float4> nodes : register(t6);  // two per node: low, high; heap order, root at 1
Buffer<float4> tris : register(t7);   // three per triangle: corner + colour, edge + place in prevs, edge
Buffer<float4> prevs : register(t8);
Texture2D h0 : register(t9);      // the previous picture's light (a = distance) and reflections
Texture2D h1 : register(t10);
SamplerState smp : register(s0);
SamplerState near_ : register(s1);
struct O { float4 pos : SV_Position; float2 uv : UV; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 p = float2(id << 1 & 2, id & 2);
    o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
    o.uv = p;
    return o;
}
float wat(float2 uv) { return zz.x / (zt.SampleLevel(near_, uv, 0).r - zz.y); }
float3 pos(float2 uv, float w) { float2 n = float2(uv.x * 2 - 1, 1 - uv.y * 2); return float3(w * (n * un.xy + un.zw), -w); }
float3 screen(float3 p) { float2 n = (p.xy / -p.z - un.zw) / un.xy; return float3(n.x * 0.5 + 0.5, 0.5 - n.y * 0.5, -p.z); }
float3 now(float3 p) { return float3(dot(back[0], float4(p, 1)), dot(back[1], float4(p, 1)), dot(back[2], float4(p, 1))); }
float3 turn(float3 p) { return float3(dot(back[0].xyz, p), dot(back[1].xyz, p), dot(back[2].xyz, p)); }
float noise(float2 p) { return frac(52.9829189 * frac(dot(floor(p), float2(0.06711056, 0.00583715))) + keep.z); }

// ---- rays against the triangles of the scene
bool box(float3 lo, float3 hi, float3 o, float3 inv, float tmax) {
    float3 a = (lo - o) * inv, b = (hi - o) * inv, m = min(a, b), n = max(a, b);
    float t0 = max(max(m.x, m.y), max(m.z, 0)), t1 = min(min(n.x, n.y), min(n.z, tmax));
    return t0 <= t1;
}
// nearest hit, or any hit; x = distance or -1, y = triangle
float2 trace(uint leaves, uint n0, uint t0, float3 o, float3 d, float tmax, bool any_) {
    float2 best = float2(-1, 0);
    if (!leaves) return best;
    float3 inv = 1 / (abs(d) < 1e-6 ? float3(1e-6, 1e-6, 1e-6) : d);
    uint i = 1;
    [loop] for (int guard = 0; guard < 400; guard++) {
        float4 lo = nodes[(n0 + i) * 2], hi = nodes[(n0 + i) * 2 + 1];
        if (box(lo.xyz, hi.xyz, o, inv, tmax)) {
            if (i < leaves) { i *= 2; continue; }
            [loop] for (uint k = 0; k < 4; k++) {
                uint t = t0 + (i - leaves) * 4 + k;
                float4 a = tris[t * 3], b = tris[t * 3 + 1], c = tris[t * 3 + 2];
                if (b.w > 0) {  // moves: where it is at this moment
                    uint p = (uint)b.w - 1;
                    a.xyz = lerp(prevs[p * 3].xyz, a.xyz, more.x);
                    b.xyz = lerp(prevs[p * 3 + 1].xyz, b.xyz, more.x);
                    c.xyz = lerp(prevs[p * 3 + 2].xyz, c.xyz, more.x);
                }
                float3 h = cross(d, c.xyz);
                float det = dot(b.xyz, h);
                if (abs(det) < 1e-9) continue;
                float3 s = o - a.xyz, q = cross(s, b.xyz);
                float u = dot(s, h) / det, v = dot(d, q) / det, r = dot(c.xyz, q) / det;
                if (u >= 0 && v >= 0 && u + v <= 1 && r > 0 && r < tmax) {
                    tmax = r;
                    best = float2(r, t);
                    if (any_) return best;
                }
            }
        }
        i++;
        i >>= firstbitlow(i);
        if (i <= 1) break;
    }
    return best;
}

// ---- x occlusion, y shadow, z light in the air
// Each part is a function with a single way out: Wine's shader compiler loses values that are changed inside nested branches.
float occlusion(float2 uv, float3 p, float3 n, float w, float dither) {
    float radius = zz.w * 0.28, size = min(radius / (w * abs(un.y)) * 0.5, 0.2), sum = 0;
    [unroll] for (int k = 0; k < 12; k++) {
        float a = (k + dither) * 2.39996, d = sqrt((k + 0.5) / 12.0) * size;
        float2 to = uv + float2(cos(a) * abs(un.y / un.x), sin(a)) * d;
        float3 v = pos(to, wat(to)) - p;
        float l = dot(v, v);
        sum += max(0.0, dot(v, n) / sqrt(l + 1e-6) - 0.08) * saturate(1.0 - l / (radius * radius));
    }
    return max(0.35, 1.0 - sum * 0.22);
}
float shadow(float3 q, float3 m, float w, float dither, float moves) {
    float a = dither * 6.2832, e = sqrt(frac(dither * 7.13)) * 0.02, off = 0.004 * w + zz.w * 0.004;  // the sun is a small disc
    float3 s = normalize(cross(sun.xyz, float3(0.37, 0.81, 0.45))), t = cross(sun.xyz, s), dir = normalize(sun.xyz + (s * cos(a) + t * sin(a)) * e);
    // a body does not shade itself close by: its few large triangles would show
    float hit = trace(tree.x, 0, 0, q + m * off + dir * (off + moves * zz.w * 0.12), dir, zz.w * 40, true).x, dim = 1;
    // the scenery's own shade is painted in: there a second shadow would turn it black
    [branch] if (hit > 0) dim = trace(tree.y, tree.z, tree.w, q + m * off * 4 + dir * zz.w * 0.1, dir, zz.w * 40, true).x > 0 ? 0.35 : 1.0;
    return hit > 0 ? dim * (1 - 0.5 * moves) : 0.0;
}
float shafts(float3 ray, float end, float dither) {  // ray: per unit of depth
    float3 eye = now(float3(0, 0, 0));
    float sum = 0;
    [unroll] for (int k = 0; k < 14; k++) {
        float s = (k + dither) / 14.0;
        float4 c = float4(eye + ray * (s * s * end), 1);
        float3 u = float3(dot(lm[0], c), dot(lm[1], c), dot(lm[2], c));
        float open = lt.SampleLevel(near_, u.xy, 0).r > u.z - 0.004 ? 1.0 : 0.0;
        float2 in_ = step(abs(u.xy - 0.5), 0.5);
        sum += open * in_.x * in_.y * s;
    }
    float c2 = saturate(dot(normalize(ray), sun.xyz) * 0.5 + 0.5);
    return sum / 7.0 * (1.0 - exp(-end / (zz.w * 14))) * (0.4 + 0.9 * pow(c2, 6.0));
}
float4 ps_light(O i) : SV_Target {
    float w = wat(i.uv), z = zt.SampleLevel(near_, i.uv, 0).r, dither = noise(i.pos.xy), fade = saturate(2 - 2 * w / zz.z);
    float4 g = nt.SampleLevel(near_, i.uv, 0);
    float3 p = pos(i.uv, w), n = normalize(g.xyz * 2 - 1), q = now(p), m = turn(n);
    float solid = g.a > 0.1 && z < 1 ? fade : 0.0, facing = saturate(dot(m, sun.xyz) * 4) * sun.w;
    float x = 1, y = 0, l = 0;
    [branch] if (solid * amount.x > 0) x = occlusion(i.uv, p, n, w, dither);
    [branch] if (solid * amount.y * facing > 0.02 && tree.x > 0) y = shadow(q, m, w, dither, g.a > 0.5 ? 1.0 : 0.0);
    [branch] if (amount.w * sun.w > 0) l = shafts(turn(p) / w, min(z < 1 ? w : zz.z, zz.z * 0.8), dither) * lerp(0.2, 1.0, fade);  // the sky, drawn as a far away thing, has its haze painted in
    return float4(lerp(1.0, x, solid), y * facing * solid, l, 1);
}

float4 ps_reflect(O i) : SV_Target {
    float w = wat(i.uv), z = zt.SampleLevel(near_, i.uv, 0).r;
    float4 g = nt.SampleLevel(near_, i.uv, 0);
    if (g.a < 0.1 || z >= 1 || w > zz.z) return 0;
    float3 p = pos(i.uv, w), n = turn(normalize(g.xyz * 2 - 1)), q = now(p), v = normalize(q - now(float3(0, 0, 0)));
    float flat_ = smoothstep(0.75, 0.95, dot(n, up.xyz));
    // how dark the floor is around here; point by point, the texture's own pattern would show in the reflection
    float3 base = 0;
    float a = noise(i.pos.xy) * 6.2832, wide = min(zz.w * 0.2 / (w * abs(un.y)) * 0.5, 0.04);
    [unroll] for (int j = 0; j < 8; j++) {
        float2 to = i.uv + float2(cos(a + j * 2.39996) * abs(un.y / un.x), sin(a + j * 2.39996) * 0.5) * sqrt((j + 0.5) / 8.0) * wide;
        base += ct.SampleLevel(smp, to, 0).rgb / 8;
    }
    float dark = 1 - smoothstep(0.35, 0.8, dot(base, float3(0.3, 0.59, 0.11)));
    float graze = pow(1 - saturate(dot(-v, n)), 4), k = flat_ * dark * (0.10 + 0.9 * graze) * saturate(2 - 2 * w / zz.z);
    if (k < 0.02) return 0;
    float3 dir = reflect(v, normalize(n + float3(cos(a), 0, sin(a)) * 0.012));
    float3 o = q + n * (0.004 * w + 0.01);
    float2 s = trace(tree.y, tree.z, tree.w, o, dir, zz.z, false), m = trace(tree.x, 0, 0, o, dir, s.x > 0 ? s.x : zz.z, false);
    if (m.x > 0) s = m;
    float3 c = fogc.rgb;
    if (s.x > 0) {
        uint packed = asuint(tris[(uint)s.y * 3].w);
        c = float3(packed & 255, packed >> 8 & 255, packed >> 16 & 255) / 255 * 0.7;
    }
    // where the hit is on screen, its real colour is there too
    float3 hit = q + dir * (s.x > 0 ? s.x : zz.z), e = screen(float3(dot(fwd[0], float4(hit, 1)), dot(fwd[1], float4(hit, 1)), dot(fwd[2], float4(hit, 1))));
    if (e.z > 0 && all(e.xy > 0.01) && all(e.xy < 0.99)) {
        float there = wat(e.xy);
        float2 edge = smoothstep(0, 0.15, min(e.xy, 1 - e.xy));
        float room = 0.02 * e.z + zz.w * 0.1, sure = s.x > 0 ? 1 - smoothstep(room, room * 3, abs(there - e.z)) : smoothstep(0.7, 1.0, there / zz.z);
        c = lerp(c, ct.SampleLevel(smp, e.xy, 0).rgb, edge.x * edge.y * sure);
    }
    return float4(c * k, k);
}

// The dither pattern repeats every four pixels or so: average it away without crossing edges.
float4 ps_blur(O i) : SV_Target {
    float w = wat(i.uv), sum = 0;
    float4 c = 0;
    [unroll] for (int y = 0; y < 4; y++) [unroll] for (int x = 0; x < 4; x++) {
        float2 at = i.uv + (float2(x, y) - 1.5) * px.xy;
        float k = 1 / (0.02 + abs(wat(at) - w) / w);
        c += ft.SampleLevel(near_, at, 0) * k;
        sum += k;
    }
    return c / sum;
}

// Mixes in the previous picture, found where the camera had each surface then: one ray per point is too few and flickers.
struct Two { float4 l : SV_Target0; float4 r : SV_Target1; };
Two ps_settle(O i) {
    Two o;
    float w = wat(i.uv);
    float3 p = pos(i.uv, w);
    float4 l = ft.SampleLevel(near_, i.uv, 0), r = rt.SampleLevel(near_, i.uv, 0), l0 = l, l1 = l, r0 = r, r1 = r;
    [unroll] for (int k = 0; k < 9; k++) {
        float2 at = i.uv + (float2(k % 3, k / 3) - 1) * px.xy;
        float4 a = ft.SampleLevel(near_, at, 0), b = rt.SampleLevel(near_, at, 0);
        l0 = min(l0, a); l1 = max(l1, a); r0 = min(r0, b); r1 = max(r1, b);
    }
    float3 b = float3(dot(re[0], float4(p, 1)), dot(re[1], float4(p, 1)), dot(re[2], float4(p, 1)));
    float d = max(-b.z, 1e-3);
    float2 n = (b.xy / d - un0.zw) / un0.xy, u = float2(n.x * 0.5 + 0.5, 0.5 - n.y * 0.5), in_ = step(abs(u - 0.5), 0.5);
    float same = 1 - smoothstep(0.03, 0.08, abs(h0.SampleLevel(near_, u, 0).a - d) / d);
    float old = (nt.SampleLevel(near_, i.uv, 0).a > 0.5 ? keep.y : keep.x) * in_.x * in_.y * same;
    o.l = float4(lerp(l.xyz, clamp(h0.SampleLevel(smp, u, 0).xyz, l0.xyz - 0.05, l1.xyz + 0.05), old), w);
    o.r = lerp(r, clamp(h1.SampleLevel(smp, u, 0), r0 - 0.02, r1 + 0.02), old);
    return o;
}

float4 ps_compose(O i) : SV_Target {
    float4 c = ct.SampleLevel(near_, i.uv, 0);
    float w = wat(i.uv), sum = 0;
    float4 l = 0, r = 0;
    float2 f = frac(i.uv / px.xy - 0.5), b = (floor(i.uv / px.xy - 0.5) + 0.5) * px.xy;
    [unroll] for (int k = 0; k < 4; k++) {
        float2 o = float2(k & 1, k >> 1), at = b + o * px.xy, m = lerp(1 - f, f, o);
        float e = (m.x * m.y + 0.001) / (0.01 + abs(wat(at) - w) / w);
        l += ft.SampleLevel(near_, at, 0) * e;
        r += rt.SampleLevel(near_, at, 0) * e;
        sum += e;
    }
    l /= sum;
    r /= sum;
    if (more.y > 0) {
        float4 g = nt.SampleLevel(near_, i.uv, 0);
        return float4(more.y == 1 ? g.rgb : more.y == 2 ? l.xxx : more.y == 3 ? l.yyy : more.y == 4 ? r.rgb : more.y == 5 ? l.zzz : more.y == 6 ? g.aaa : more.y == 7 ? lt.SampleLevel(near_, i.uv, 0).rrr : frac(w / 50).xxx, 1);
    }
    c.rgb *= lerp(1, l.x, amount.x);
    c.rgb *= lerp(float3(1, 1, 1), float3(0.44, 0.48, 0.56), l.y * amount.y);
    c.rgb = c.rgb * (1 - r.a * amount.z) + r.rgb * amount.z;
    float air = saturate(l.z * amount.w);
    c.rgb += float3(1, 0.93, 0.80) * air * (1 - c.rgb * 0.6);
    return c;
}
)";
