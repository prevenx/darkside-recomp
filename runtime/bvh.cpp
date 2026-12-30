// Turns the scene of a frame into two trees of triangles for the ray tracing shaders (fx_shaders.h):
// one with what moves, which casts the shadows, and one with everything else.
#include "gfx.h"
#include <algorithm>
#include <unordered_set>

// Runs work(from, to) over 0..n on four threads; the parts begin at multiples of four, a leaf's worth of triangles.
template <class F> static void split(u32 n, F work) {
    u32 part = n / 16 * 4 + 4;
    std::future<void> rest[3];
    for (u32 i = 0; i < 3; i++) rest[i] = std::async(std::launch::async, work, std::min(n, part * (i + 1)), std::min(n, part * (i + 2)));
    work(0, std::min(n, part));
    for (auto& r : rest) r.get();
}

static void append(Frame& f, const std::vector<float>& eye, bool moving, u32& leaves) {
    struct Key { u32 code, tri; };
    static std::vector<Key> keys, tmp;
    static std::vector<u32> corner;           // vertex numbers, three per triangle
    static std::vector<const Draw*> owner;
    static std::unordered_set<u64> seen;      // the game draws parts of the scene in two passes
    keys.clear(); corner.clear(); owner.clear(); seen.clear();
    leaves = 0;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const Draw& d : f.draws) {
        if (d.kind != K_WORLD || d.flat || d.blended || !d.zwrite || d.topo || d.moving != moving) continue;
        const float* first = &eye[d.v0 * 3];
        u32 key[4] = {d.ni};
        memcpy(key + 1, first, 12);
        if (!seen.insert(hash_bytes((u8*)key, 16)).second) continue;
        for (u32 i = 0; i + 2 < d.ni; i += 3) {
            u32 c[3];
            bool ok = true;
            for (int k = 0; k < 3; k++) {
                c[k] = d.v0 + f.idx[d.i0 + i + k];
                const float* p = &eye[c[k] * 3];
                ok &= fabsf(p[0]) < 3000 && fabsf(p[1]) < 3000 && fabsf(p[2]) < 3000;  // not the sky
            }
            if (!ok || c[0] == c[1] || c[1] == c[2] || c[0] == c[2]) continue;
            for (int k = 0; k < 3; k++) {
                corner.push_back(c[k]);
                for (int a = 0; a < 3; a++) { float v = eye[c[k] * 3 + a]; lo[a] = std::min(lo[a], v); hi[a] = std::max(hi[a], v); }
            }
            owner.push_back(&d);
        }
    }
    u32 n = (u32)owner.size();
    if (!n) return;
    auto spread = [](u32 v) { v = (v | v << 16) & 0x030000FF; v = (v | v << 8) & 0x0300F00F; v = (v | v << 4) & 0x030C30C3; return (v | v << 2) & 0x09249249; };
    keys.resize(n);
    split(n, [&](u32 from, u32 to) { for (u32 t = from; t < to; t++) {
        u32 code = 0;
        for (int a = 0; a < 3; a++) {
            float m = (eye[corner[t * 3] * 3 + a] + eye[corner[t * 3 + 1] * 3 + a] + eye[corner[t * 3 + 2] * 3 + a]) / 3;
            code |= spread((u32)std::min(1023.0f, (m - lo[a]) / (hi[a] - lo[a] + 1e-6f) * 1024)) << a;
        }
        keys[t] = {code, t};
    } });
    tmp.resize(n);
    for (int shift = 0; shift < 30; shift += 10) {  // radix sort
        u32 count[1025] = {};
        for (auto& k : keys) count[(k.code >> shift & 1023) + 1]++;
        for (int i = 0; i < 1024; i++) count[i + 1] += count[i];
        for (auto& k : keys) tmp[count[k.code >> shift & 1023]++] = k;
        keys.swap(tmp);
    }
    leaves = 1;
    while (leaves * 4 < n) leaves *= 2;
    size_t node0 = f.nodes.size(), tri0 = f.tris.size();
    f.nodes.resize(node0 + leaves * 2 * 8);
    f.tris.resize(tri0 + leaves * 4 * 12);
    float* N = f.nodes.data() + node0;
    for (u32 i = 0; i < leaves * 2; i++) for (int a = 0; a < 3; a++) { N[i * 8 + a] = 1e30f; N[i * 8 + 4 + a] = -1e30f; }
    auto fill = [&](u32 from, u32 to) { for (u32 s = from; s < to; s++) {
        u32 t = keys[s].tri;
        const Draw& d = *owner[t];
        float* o = f.tris.data() + tri0 + s * 12;
        float* box = N + (leaves + s / 4) * 8;
        const float* p[3];
        u32 rgb[3] = {};
        for (int k = 0; k < 3; k++) {
            p[k] = &eye[corner[t * 3 + k] * 3];
            u32 c = f.v[corner[t * 3 + k]].col[0];
            for (int a = 0; a < 3; a++) { rgb[a] += c >> (a * 8) & 255; box[a] = std::min(box[a], p[k][a]); box[4 + a] = std::max(box[4 + a], p[k][a]); }
        }
        u32 colour = 0xFF000000;
        for (int a = 0; a < 3; a++) colour |= std::min(255u, rgb[a] / 3 * (d.mean >> (a * 8) & 255) / 255) << (a * 8);
        for (int a = 0; a < 3; a++) { o[a] = p[0][a]; o[4 + a] = p[1][a] - p[0][a]; o[8 + a] = p[2][a] - p[0][a]; }
        memcpy(o + 3, &colour, 4);
        o[7] = 0;
        if (moving && d.old >= 0) {  // where its corners were, seen from today's camera
            float q[3][3];
            for (int k = 0; k < 3; k++) {
                const float* e = &f.eye_old[corner[t * 3 + k] * 3];
                for (int a = 0; a < 3; a++) {
                    q[k][a] = f.cam[a][0] * e[0] + f.cam[a][1] * e[1] + f.cam[a][2] * e[2] + f.cam[a][3];
                    box[a] = std::min(box[a], q[k][a]);
                    box[4 + a] = std::max(box[4 + a], q[k][a]);
                }
            }
            for (int k = 0; k < 3; k++) for (int a = 0; a < 4; a++) f.prevs.push_back(a == 3 ? 0 : k ? q[k][a] - q[0][a] : q[0][a]);
            o[7] = (float)(f.prevs.size() / 12);
        }
    } };
    if (moving) fill(0, n);  // adds to f.prevs in order
    else split(n, fill);
    for (u32 i = leaves - 1; i; i--)
        for (int a = 0; a < 3; a++) {
            N[i * 8 + a] = std::min(N[i * 16 + a], N[i * 16 + 8 + a]);
            N[i * 8 + 4 + a] = std::max(N[i * 16 + 4 + a], N[i * 16 + 12 + a]);
        }
}

void bvh_build(Frame& f, const std::vector<float>& eye, bool still) {
    f.nodes.clear(); f.tris.clear(); f.prevs.clear();
    append(f, eye, true, f.leaves[0]);
    f.leaves[1] = 0;
    f.node1 = (u32)f.nodes.size() / 8;
    f.tri1 = (u32)f.tris.size() / 12;
    if (still) append(f, eye, false, f.leaves[1]);
}
