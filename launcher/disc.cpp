// Reads the player's own disc image: ISO, WBFS (also split) and RVZ. Only the game partition matters here.
// No key is included: RVZ images are stored decrypted, for the other two the player picks a file that holds their console's key.
#include "launcher.h"
#include <algorithm>
#include <wmmintrin.h>

static u32 be(const u8* p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u64 be64(const u8* p) { return (u64)be(p) << 32 | be(p + 4); }
static u32 le(const u8* p, int n) { u32 v = 0; for (int i = 0; i < n; i++) v |= (u32)p[i] << (i * 8); return v; }

// ---- zstd (RFC 8878), decoding only ----
namespace {
struct Bad {};  // damaged data; turned into a message for the player further up
void need(bool ok) { if (!ok) throw Bad(); }

struct Back {  // bits read from the end towards the start
    const u8* p;
    s64 pos;  // bits left
    Back(const u8* b, size_t n) : p(b) {
        need(n && b[n - 1]);
        pos = (s64)n * 8 - 8 + (31 - __builtin_clz(b[n - 1]));
    }
    u64 word(s64 at) const { u64 v; memcpy(&v, p + (at >> 3), 8); return v >> (at & 7); }  // the input is followed by spare bytes
    u32 peek(int n) const {  // up to 32 bits; zeros before the start
        if (!n) return 0;
        s64 at = pos - n;
        if (at >= 0) return (u32)(word(at) & ((1ull << n) - 1));
        return n + at <= 0 ? 0 : (u32)((word(0) & ((1ull << (n + at)) - 1)) << -at);
    }
    u32 read(int n) { u32 v = peek(n); pos -= n; return v; }
};
struct Fse {
    struct Cell { u16 base; u8 sym, bits; };
    std::vector<Cell> t;
    int log = 0;
    void build(const s16* prob, int count, int lg) {
        int size = 1 << lg, high = size - 1, at = 0, step = (size >> 1) + (size >> 3) + 3;
        t.assign(size, {});
        log = lg;
        u16 next[256];
        for (int s = 0; s < count; s++) if (prob[s] == -1) { t[high--].sym = (u8)s; next[s] = 1; } else next[s] = prob[s];
        for (int s = 0; s < count; s++)
            for (int i = 0; i < prob[s]; i++) {
                t[at].sym = (u8)s;
                do at = (at + step) & (size - 1); while (at > high);
            }
        need(at == 0);
        for (Cell& c : t) {
            u32 n = next[c.sym]++;
            c.bits = (u8)(lg - (31 - __builtin_clz(n)));
            c.base = (u16)((n << c.bits) - size);
        }
    }
    void single(u8 sym) { t.assign(1, {0, sym, 0}); log = 0; }
    size_t read(const u8* p, size_t n, int max_log, int max_sym) {  // returns the bytes used
        need(n > 0);
        u64 bit = 0;
        auto peek = [&](int k) { need(bit <= n * 8); u64 v; memcpy(&v, p + (bit >> 3), 8); return (u32)(v >> (bit & 7) & ((1u << k) - 1)); };
        int lg = peek(4) + 5, left, s = 0;
        bit = 4;
        need(lg <= max_log);
        left = (1 << lg) + 1;
        s16 prob[256];
        while (left > 1) {
            need(s <= max_sym);
            int k = 32 - __builtin_clz(left), low = (1 << k) - 1 - left;
            int v = peek(k - 1);
            if (v < low) bit += k - 1;
            else { v = peek(k); if (v >= 1 << (k - 1)) v -= low; bit += k; }
            prob[s++] = (s16)(v - 1);
            left -= v == 0 ? 1 : v - 1;
            if (v == 1)
                for (;;) {
                    int r = peek(2);
                    bit += 2;
                    for (int i = 0; i < r; i++) { need(s <= max_sym); prob[s++] = 0; }
                    if (r < 3) break;
                }
        }
        need(left == 1 && bit <= n * 8);
        build(prob, s, lg);
        return (size_t)((bit + 7) / 8);
    }
};
const s16 LL_P[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
const s16 ML_P[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
const s16 OF_P[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};
const u8 LL_B[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
const u8 ML_B[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

struct Zstd {
    u8 *out, *at, *end;
    std::vector<u16> huf;  // symbol | bits << 8
    int huf_bits = 0;
    Fse tab[3];
    bool have[3] = {};
    u32 rep[3];
    std::vector<u8> lit;

    size_t tree(const u8* p, size_t n) {
        need(n > 1);
        u8 w[256] = {};
        int count = 0;
        size_t used;
        if (p[0] < 128) {
            used = 1 + p[0];
            need(used <= n);
            Fse f;
            size_t h = f.read(p + 1, p[0], 6, 255);
            need(h < p[0]);
            Back b(p + 1 + h, p[0] - h);
            u32 s[2];
            s[0] = b.read(f.log);
            s[1] = b.read(f.log);
            need(b.pos >= 0);
            for (int i = 0;; i ^= 1) {
                need(count < 254);
                Fse::Cell c = f.t[s[i]];
                w[count++] = c.sym;
                if (b.pos < c.bits) { w[count++] = f.t[s[i ^ 1]].sym; break; }
                s[i] = c.base + b.read(c.bits);
            }
        } else {
            count = p[0] - 127;
            used = 1 + (count + 1) / 2;
            need(used <= n);
            for (int i = 0; i < count; i++) w[i] = i & 1 ? p[1 + i / 2] & 15 : p[1 + i / 2] >> 4;
        }
        u32 sum = 0;
        for (int i = 0; i < count; i++) { need(w[i] <= 11); sum += w[i] ? 1u << (w[i] - 1) : 0; }
        need(sum && count < 256);
        int bits = 32 - __builtin_clz(sum);
        u32 rest = (1u << bits) - sum;
        need(bits <= 11 && !(rest & (rest - 1)));
        w[count++] = (u8)(32 - __builtin_clz(rest));
        huf.assign((size_t)1 << bits, 0);
        huf_bits = bits;
        u32 pos = 0;
        for (int k = 1; k <= bits; k++)
            for (int i = 0; i < count; i++)
                if (w[i] == k) for (int j = 0; j < 1 << (k - 1); j++) { need(pos < huf.size()); huf[pos++] = (u16)(i | (bits + 1 - k) << 8); }
        need(pos == huf.size());
        return used;
    }
    void stream(const u8* p, size_t n, u8* to, size_t count) {
        Back b(p, n);
        const u16* h = huf.data();
        int k = huf_bits;
        u8* e = to + count;
        while (e - to >= 4 && b.pos >= 64) {
            u64 v = b.word(b.pos - 56) << 8;  // the next 56 bits at the top
            s64 used = 0;
            for (int i = 0; i < 4; i++) { u16 c = h[v >> (64 - k)]; *to++ = (u8)c; v <<= c >> 8; used += c >> 8; }
            b.pos -= used;
        }
        while (to < e) { u16 c = h[b.peek(k)]; *to++ = (u8)c; b.pos -= c >> 8; }
        need(b.pos == 0);
    }
    size_t literals(const u8* p, size_t n) {
        need(n > 0);
        int type = p[0] & 3, sf = p[0] >> 2 & 3;
        if (type < 2) {
            size_t h = sf == 1 ? 2 : sf == 3 ? 3 : 1, size;
            need(n >= h);
            size = le(p, (int)h) >> (h == 1 ? 3 : 4);
            need(size <= 131072 && h + (type ? 1 : size) <= n);
            lit.resize(size + 32);
            if (type) memset(lit.data(), p[h], size); else memcpy(lit.data(), p + h, size);
            lit.resize(size);
            return h + (type ? 1 : size);
        }
        size_t h = sf < 2 ? 3 : sf + 2;
        need(n >= h);
        u64 v = 0;
        for (size_t i = 0; i < h; i++) v |= (u64)p[i] << (i * 8);
        int k = sf < 2 ? 10 : sf == 2 ? 14 : 18;
        size_t size = v >> 4 & ((1u << k) - 1), packed = v >> (4 + k) & ((1u << k) - 1), all = h + packed;
        need(all <= n && size <= 131072);
        p += h;
        if (type == 2) { size_t t = tree(p, packed); p += t; packed -= t; }
        need(!huf.empty());
        lit.resize(size);
        if (sf == 0) stream(p, packed, lit.data(), size);
        else {
            need(packed > 6);
            size_t a = le(p, 2), b = le(p + 2, 2), c = le(p + 4, 2), part = (size + 3) / 4;
            need(6 + a + b + c < packed && part * 3 <= size);
            p += 6;
            stream(p, a, &lit[0], part);
            stream(p + a, b, &lit[part], part);
            stream(p + a + b, c, &lit[part * 2], part);
            stream(p + a + b + c, packed - 6 - a - b - c, lit.data() + part * 3, size - part * 3);
        }
        return all;
    }
    void block(const u8* p, size_t n) {
        const u8* e = p + n;
        p += literals(p, n);
        need(p < e);
        u32 count = *p++;
        if (count == 255) { need(e - p >= 2); count = le(p, 2) + 0x7F00; p += 2; }
        else if (count >= 128) { need(p < e); count = (count - 128) << 8 | *p++; }
        const u8 *l = lit.data(), *le_ = l + lit.size();
        if (count) {
            need(p < e);
            int modes = *p++;
            static const s16* const P[3] = {LL_P, OF_P, ML_P};
            static const int N[3] = {36, 29, 53}, LG[3] = {6, 5, 6}, MAXLG[3] = {9, 8, 9}, MAXS[3] = {35, 31, 52};
            for (int i = 0; i < 3; i++) {
                int m = modes >> (6 - i * 2) & 3;
                if (m == 0) tab[i].build(P[i], N[i], LG[i]);
                else if (m == 1) { need(p < e && *p <= MAXS[i]); tab[i].single(*p++); }
                else if (m == 2) p += tab[i].read(p, e - p, MAXLG[i], MAXS[i]);
                else need(have[i]);
                have[i] = true;
            }
            static u32 LL[36], ML[53];
            static const bool ready = [] { u32 v = 0; for (int i = 0; i < 36; i++) { LL[i] = v; v += 1u << LL_B[i]; } v = 3; for (int i = 0; i < 53; i++) { ML[i] = v; v += 1u << ML_B[i]; } return true; }();
            (void)ready;
            need(p < e);
            Back b(p, e - p);
            u32 sl = b.read(tab[0].log), so = b.read(tab[1].log), sm = b.read(tab[2].log);
            for (u32 i = 0; i < count; i++) {
                Fse::Cell cl = tab[0].t[sl], co = tab[1].t[so], cm = tab[2].t[sm];
                u32 off = (co.sym ? 1u << co.sym : 1u) + b.read(co.sym), ml = ML[cm.sym] + b.read(ML_B[cm.sym]), ll = LL[cl.sym] + b.read(LL_B[cl.sym]);
                if (off > 3) { off -= 3; rep[2] = rep[1]; rep[1] = rep[0]; rep[0] = off; }
                else {
                    u32 k = off - 1 + (ll == 0);
                    off = k == 3 ? rep[0] - 1 : rep[k];
                    if (k >= 2) rep[2] = rep[1];
                    if (k >= 1) rep[1] = rep[0];
                    rep[0] = off;
                }
                if (i + 1 < count) { sl = cl.base + b.read(cl.bits); sm = cm.base + b.read(cm.bits); so = co.base + b.read(co.bits); }
                need(ll <= (size_t)(le_ - l) && (size_t)ll + ml <= (size_t)(end - at));
                memcpy(at, l, ll);
                at += ll;
                l += ll;
                need(off && off <= (size_t)(at - out));
                const u8* from = at - off;
                if (off >= ml) memcpy(at, from, ml); else for (u32 k = 0; k < ml; k++) at[k] = from[k];
                at += ml;
            }
            need(b.pos == 0);
        }
        need((size_t)(le_ - l) <= (size_t)(end - at));
        memcpy(at, l, le_ - l);
        at += le_ - l;
    }
};
}  // namespace

Bytes unzstd(const u8* src, size_t n, size_t limit) {
    Bytes in(n + 16), out(limit + 16);
    memcpy(in.data(), src, n);
    const u8 *p = in.data(), *e = p + n;
    Zstd z;
    z.out = z.at = out.data();
    z.end = z.out + limit;
    while (p < e) {
        need(e - p >= 6);
        u32 magic = le(p, 4);
        if ((magic & ~15u) == 0x184D2A50) { need(e - p >= 8 && le(p + 4, 4) <= (size_t)(e - p - 8)); p += 8 + le(p + 4, 4); continue; }
        need(magic == 0xFD2FB528);
        int d = p[4];
        p += 5 + !(d & 32) + (d & 3 ? 1 << ((d & 3) - 1) : 0) + (d >> 6 ? 1 << (d >> 6) : d >> 5 & 1);
        z.rep[0] = 1; z.rep[1] = 4; z.rep[2] = 8;
        z.huf.clear();
        memset(z.have, 0, sizeof z.have);
        z.out = z.at;
        for (bool last = false; !last;) {
            need(e - p >= 3);
            u32 h = le(p, 3), size = h >> 3, type = h >> 1 & 3;
            last = h & 1;
            p += 3;
            need(type < 3 && (type == 1 ? 1 : size) <= (size_t)(e - p));
            if (type == 2) z.block(p, size);
            else {
                need(size <= (size_t)(z.end - z.at));
                if (type) memset(z.at, *p, size); else memcpy(z.at, p, size);
                z.at += size;
            }
            p += type == 1 ? 1 : size;
        }
        if (d & 4) { need(e - p >= 4); p += 4; }
    }
    out.resize(z.at - out.data());
    return out;
}

// ---- raw access ----
struct File {
    std::vector<std::pair<FILE*, u64>> parts;  // file and where it starts
    u64 size = 0;
    void add(const std::wstring& p) {
        FILE* f = _wfopen(p.c_str(), L"rb");
        if (!f) throw Fail("cannot open " + narrow(p));
        parts.push_back({f, size});
        _fseeki64(f, 0, SEEK_END);
        size += _ftelli64(f);
    }
    ~File() { for (auto& p : parts) fclose(p.first); }
    void read(u64 off, u8* to, size_t n) {
        while (n) {
            size_t i = parts.size() - 1;
            while (i && parts[i].second > off) i--;
            u64 stop = i + 1 < parts.size() ? parts[i + 1].second : size;
            size_t k = (size_t)std::min<u64>(n, stop > off ? stop - off : 0);
            if (!k || _fseeki64(parts[i].first, off - parts[i].second, SEEK_SET) || fread(to, 1, k, parts[i].first) != k) throw Fail("the dump is cut off or cannot be read");
            to += k;
            off += k;
            n -= k;
        }
    }
};

struct Rvz : Disc {
    File f;
    int comp;
    u32 chunk, group_data, first;
    struct Seg { u32 sector, count, group; } seg[2];
    std::vector<u32> groups;
    Bytes data;
    u64 have = ~0ull;
    explicit Rvz(const std::wstring& path) {
        f.add(path);
        u8 head[0x48], d[0xDC];
        f.read(0, head, sizeof head);
        if (be(head + 0xC) < 0xDC) throw Fail("unknown kind of RVZ file");
        f.read(0x48, d, sizeof d);
        format = "RVZ";
        comp = be(d + 4);
        chunk = be(d + 0xC);
        id.assign((char*)d + 0x10, 6);
        version = d[0x17];
        title.assign((char*)d + 0x30, strnlen((char*)d + 0x30, 0x40));
        if (be(d) != 2) throw Fail("this is not a Wii disc");
        if (comp != 0 && comp != 5) throw Fail("this RVZ is not compressed with Zstandard. Convert it in Dolphin to RVZ (Zstandard) or ISO first.");
        if (!chunk || chunk % 0x8000 || chunk > 0x4000000) throw Fail("the RVZ file is damaged");
        u32 parts = be(d + 0x90), size = be(d + 0x94), n = be(d + 0xC4), packed = be(d + 0xD0);
        u64 off = be64(d + 0x98), table = be64(d + 0xC8);
        if (size < 0x30 || size > 0x1000 || !parts || parts > 64 || n > 0x1000000 || packed > 0x10000000) throw Fail("the RVZ file is damaged");
        // shortcut: the game partition is taken to be the largest one, check the partition table if a disc breaks this
        u64 most = 0;
        for (u32 i = 0; i < parts; i++) {
            u8 p[0x30];
            f.read(off + (u64)i * size, p, sizeof p);
            u64 sectors = (u64)be(p + 0x14) + be(p + 0x24);
            if (sectors <= most) continue;
            most = sectors;
            for (int k = 0; k < 2; k++) seg[k] = {be(p + 0x10 + k * 16), be(p + 0x14 + k * 16), be(p + 0x18 + k * 16)};
        }
        if (!most) throw Fail("the RVZ file is damaged");
        first = seg[0].sector;
        group_data = chunk / 0x8000 * 0x7C00;
        Bytes t(packed);
        f.read(table, t.data(), packed);
        if (comp) t = unzstd(t.data(), t.size(), (size_t)n * 12);
        if (t.size() < (size_t)n * 12) throw Fail("the RVZ file is damaged");
        groups.resize((size_t)n * 3);
        for (size_t i = 0; i < groups.size(); i++) groups[i] = be(&t[i * 4]);
    }
    // Lagged Fibonacci padding generator (xor, 32, 521) that RVZ leaves out of the file.
    static void junk(const u8* seed, u64 offset, u8* to, size_t n) {
        u32 b[521];
        for (int i = 0; i < 17; i++) b[i] = be(seed + i * 4);
        for (int i = 17; i < 521; i++) b[i] = b[i - 17] << 23 ^ b[i - 16] >> 9 ^ b[i - 1];
        auto step = [&] { for (int i = 0; i < 32; i++) b[i] ^= b[i + 489]; for (int i = 32; i < 521; i++) b[i] ^= b[i - 32]; };
        for (int i = 0; i < 4; i++) step();
        size_t at = offset % 0x8000;
        while (at >= 521 * 4) { step(); at -= 521 * 4; }
        while (n--) {
            u32 w = b[at / 4];
            static const int sh[4] = {24, 18, 8, 0};
            *to++ = (u8)(w >> sh[at & 3]);
            if (++at == 521 * 4) { step(); at = 0; }
        }
    }
    void group(u32 index, u64 offset, size_t size) {
        if (index * 3ull + 2 >= groups.size()) throw Fail("the RVZ file is damaged");
        u32 raw = groups[index * 3 + 1], packed = groups[index * 3 + 2], n = raw & 0x7FFFFFFF;
        if (!n) { data.assign(size, 0); return; }
        if (n > chunk * 2 + 0x10000) throw Fail("the RVZ file is damaged");
        Bytes d(n);
        f.read((u64)groups[index * 3] * 4, d.data(), n);
        bool zipped = raw >> 31;
        u32 lists = std::max(1u, chunk / 0x200000);
        if (zipped) d = unzstd(d.data(), n, (size_t)chunk + lists * 65536 + 65536);
        size_t p = 0;
        for (u32 i = 0; i < lists; i++) { need(p + 2 <= d.size()); p += 2 + 22 * (d[p] << 8 | d[p + 1]); }  // exceptions to the hashes
        if (!zipped) p = (p + 3) & ~(size_t)3;
        need(p <= d.size());
        if (!packed) { need(d.size() - p >= size); data.assign(d.begin() + p, d.begin() + p + size); return; }
        need(packed <= d.size() - p);
        data.assign(size, 0);
        size_t e = p + packed, at = 0;
        while (p < e && at < size) {
            need(p + 4 <= e);
            u32 k = be(&d[p]);
            p += 4;
            size_t len = k & 0x7FFFFFFF, take = std::min(len, size - at);
            if (k >> 31) { need(p + 68 <= e); junk(&d[p], offset + at, &data[at], take); p += 68; }
            else { need(p + len <= e); memcpy(&data[at], &d[p], take); p += len; }
            at += take;
        }
        need(at == size);
    }
    void read(u64 off, u8* to, size_t n) override {
        while (n) {
            int k = 0;
            u64 start, end;
            for (;; k++) {
                if (k == 2) throw Fail("the dump points outside the game partition");
                start = (u64)(seg[k].sector - first) * 0x7C00;
                end = start + (u64)seg[k].count * 0x7C00;
                if (off >= start && off < end) break;
            }
            u64 i = (off - start) / group_data, g = start + i * group_data, tag = seg[k].group + i;
            if (have != tag) {
                have = ~0ull;
                try { group((u32)tag, g, (size_t)std::min<u64>(group_data, end - g)); } catch (Bad&) { throw Fail("the RVZ file is damaged (data group " + std::to_string(tag) + ")"); }
                have = tag;
            }
            size_t at = (size_t)(off - g), take = std::min(n, data.size() - at);
            memcpy(to, &data[at], take);
            to += take;
            off += take;
            n -= take;
        }
    }
};

struct Aes {  // decryption with a 128 bit key; every CPU that can run the game has these instructions
    __m128i k[11];
    explicit Aes(const u8* key) {
        __m128i e[11];
        e[0] = _mm_loadu_si128((const __m128i*)key);
        #define ROUND(i, rc) { __m128i t = _mm_shuffle_epi32(_mm_aeskeygenassist_si128(e[i - 1], rc), 0xFF), s = e[i - 1]; \
            s = _mm_xor_si128(s, _mm_slli_si128(s, 4)); s = _mm_xor_si128(s, _mm_slli_si128(s, 8)); e[i] = _mm_xor_si128(s, t); }
        ROUND(1, 1) ROUND(2, 2) ROUND(3, 4) ROUND(4, 8) ROUND(5, 16) ROUND(6, 32) ROUND(7, 64) ROUND(8, 128) ROUND(9, 0x1B) ROUND(10, 0x36)
        #undef ROUND
        k[0] = e[10];
        k[10] = e[0];
        for (int i = 1; i < 10; i++) k[i] = _mm_aesimc_si128(e[10 - i]);
    }
    void cbc(const u8* iv, const u8* in, u8* out, size_t n) const {
        __m128i last = _mm_loadu_si128((const __m128i*)iv);
        for (size_t i = 0; i < n; i += 16) {
            __m128i c = _mm_loadu_si128((const __m128i*)(in + i)), v = _mm_xor_si128(c, k[0]);
            for (int r = 1; r < 10; r++) v = _mm_aesdec_si128(v, k[r]);
            _mm_storeu_si128((__m128i*)(out + i), _mm_xor_si128(_mm_aesdeclast_si128(v, k[10]), last));
            last = c;
        }
    }
};

struct Iso : Disc {  // also WBFS, which leaves out unused blocks of the same image
    File f;
    std::vector<u16> blocks;
    u32 shift = 0;
    u64 data_at = 0;
    u8 ticket[0x2A4];
    bool plain = false;
    std::unique_ptr<Aes> aes;
    Bytes cluster = Bytes(0x8000), data = Bytes(0x7C00);
    u64 have = ~0ull;

    void raw(u64 off, u8* to, size_t n) {
        if (blocks.empty()) return f.read(off, to, n);
        while (n) {
            u64 i = off >> shift, in = off & ((1ull << shift) - 1);
            size_t k = (size_t)std::min<u64>(n, (1ull << shift) - in);
            if (i < blocks.size() && blocks[i]) f.read(((u64)blocks[i] << shift) + in, to, k); else memset(to, 0, k);
            off += k;
            to += k;
            n -= k;
        }
    }
    explicit Iso(const std::wstring& path) {
        f.add(path);
        u8 h[0x400];
        f.read(0, h, sizeof h);
        format = "ISO";
        if (!memcmp(h, "WBFS", 4)) {
            format = "WBFS";
            if (path.size() > 5) for (int i = 1; i < 10; i++) { std::wstring next = path.substr(0, path.size() - 1) + (wchar_t)('0' + i); if (!exists(next)) break; f.add(next); }
            u32 sector = h[8];
            shift = h[9];
            if (sector < 9 || sector > 12 || shift < 15 || shift > 30) throw Fail("the WBFS file is damaged");
            blocks.resize((143432ull * 2 * 0x8000) >> shift);
            Bytes t(blocks.size() * 2);
            f.read((1ull << sector) + 0x100, t.data(), t.size());
            for (size_t i = 0; i < blocks.size(); i++) blocks[i] = (u16)(t[i * 2] << 8 | t[i * 2 + 1]);
            raw(0, h, sizeof h);
        }
        if (be(h + 0x18) != 0x5D1C9EA3) throw Fail(be(h + 0x1C) == 0xC2339F3D ? "this is a GameCube disc, not a Wii disc" : "this file is not a Wii disc dump (ISO, WBFS or RVZ)");
        if (!memcmp(h + 0x200, "NKIT", 4)) throw Fail("this is a trimmed NKit dump. Convert it in Dolphin to RVZ or a full ISO first.");
        id.assign((char*)h, 6);
        version = h[7];
        title.assign((char*)h + 0x20, strnlen((char*)h + 0x20, 0x40));
        plain = h[0x61] != 0;
        u8 t[0x20], e[8];
        raw(0x40000, t, sizeof t);
        u64 part = 0;
        for (int g = 0; g < 4 && !part; g++) {
            u32 n = be(t + g * 8);
            for (u32 i = 0; i < n && i < 16 && !part; i++) { raw((u64)be(t + g * 8 + 4) * 4 + i * 8, e, 8); if (!be(e + 4)) part = (u64)be(e) * 4; }
        }
        if (!part) throw Fail("there is no game partition in this dump");
        raw(part, ticket, sizeof ticket);
        raw(part + 0x2B8, e, 4);
        data_at = part + (u64)be(e) * 4;
        needs_key = !plain;
    }
    bool try_keys(const Bytes& file) override {
        if (plain) return true;
        Bytes head(0x800);
        raw(data_at, head.data(), 0x400);
        auto fits = [&](const u8* key) {
            u8 iv[16] = {}, title_key[16], o[16];
            memcpy(iv, ticket + 0x1DC, 8);
            Aes(key).cbc(iv, ticket + 0x1BF, title_key, 16);
            auto a = std::make_unique<Aes>(title_key);
            a->cbc(&head[0x260], &head[0x270], o, 16);  // always zero in a decoded hash block
            for (u8 v : o) if (v) return false;
            aes = std::move(a);
            have = ~0ull;
            try { u8 b[16]; read(0, b, 16); } catch (Fail&) { aes.reset(); return false; }
            needs_key = false;
            return true;
        };
        if (file.size() > 0x400000) return false;
        for (size_t i = 0; i + 16 <= file.size(); i++) if (fits(&file[i])) return true;
        for (size_t i = 0; i + 32 <= file.size(); i++) {  // written out as 32 hexadecimal digits
            u8 k[16] = {};
            size_t j = 0;
            for (; j < 32 && isxdigit(file[i + j]); j++) { u8 c = file[i + j]; k[j / 2] = (u8)(k[j / 2] << 4 | (c <= '9' ? c - '0' : (c | 32) - 'a' + 10)); }
            if (j == 32 && fits(k)) return true;
        }
        return false;
    }
    void read(u64 off, u8* to, size_t n) override {
        if (!plain && !aes) throw Fail("this dump is encrypted; choose your key file first");
        while (n) {
            u64 i = off / 0x7C00;
            if (have != i) {
                have = ~0ull;
                raw(data_at + i * 0x8000, cluster.data(), 0x8000);
                u8 hashes[0x400], zero[16] = {}, h[20];
                if (plain) { memcpy(hashes, cluster.data(), 0x400); memcpy(data.data(), &cluster[0x400], 0x7C00); }
                else { aes->cbc(zero, cluster.data(), hashes, 0x400); aes->cbc(&cluster[0x3D0], &cluster[0x400], data.data(), 0x7C00); }
                for (int k = 0; k < 31; k++) {
                    sha1(&data[k * 0x400], 0x400, h);
                    if (memcmp(h, hashes + k * 20, 20)) throw Fail("the dump is damaged: the disc contents do not match their checksums (block " + std::to_string(i) + ")");
                }
                have = i;
            }
            size_t at = (size_t)(off - i * 0x7C00), take = std::min(n, (size_t)0x7C00 - at);
            memcpy(to, &data[at], take);
            to += take;
            off += take;
            n -= take;
        }
    }
};

std::unique_ptr<Disc> open_disc(const std::wstring& path) {
    u8 m[4] = {};
    { File f; f.add(path); if (f.size < 0x50000) throw Fail("this file is too small to be a disc dump"); f.read(0, m, 4); }
    try {
        if (!memcmp(m, "RVZ\1", 4)) return std::make_unique<Rvz>(path);
    } catch (Bad&) { throw Fail("the RVZ file is damaged"); }
    if (!memcmp(m, "WIA\1", 4) || !memcmp(m, "CISO", 4) || be(m) == 0x01C00BB1 || !memcmp(m, "PK\3\4", 4) || !memcmp(m, "7z\xBC\xAF", 4))
        throw Fail("this format is not supported. Use ISO, WBFS or RVZ. Dolphin can convert it, and zip or 7z archives have to be extracted first.");
    return std::make_unique<Iso>(path);
}

// Writes the partition out as sys/ and files/. A file that is already there with the same contents stays; a different one is replaced
// by a new file instead of being overwritten, because the old one may be a hard link to somebody's other copy.
u64 extract(Disc& d, const std::wstring& dir, const Extract& how) {
    u8 boot[0x440], app[0x20], dh[0x100];
    d.read(0, boot, sizeof boot);
    if (be(boot + 0x18) != 0x5D1C9EA3) throw Fail("the game partition of this dump cannot be read");
    u64 dol = (u64)be(boot + 0x420) * 4, fst_off = (u64)be(boot + 0x424) * 4, fst_size = (u64)be(boot + 0x428) * 4, dol_size = 0;
    if (fst_size < 12 || fst_size > 0x2000000) throw Fail("the file list in this dump is damaged");
    d.read(0x2440, app, sizeof app);
    d.read(dol, dh, sizeof dh);
    for (int i = 0; i < 18; i++) dol_size = std::max<u64>(dol_size, (u64)be(dh + i * 4) + be(dh + 0x90 + i * 4));
    Bytes fst((size_t)fst_size + 1);
    d.read(fst_off, fst.data(), (size_t)fst_size);
    struct Item { std::wstring name; u64 off, size; };
    std::vector<Item> items = {{L"sys\\boot.bin", 0, 0x440}, {L"sys\\bi2.bin", 0x440, 0x2000}, {L"sys\\apploader.img", 0x2440, 0x20 + (u64)be(app + 0x14) + be(app + 0x18)}, {L"sys\\fst.bin", fst_off, fst_size}};
    u32 count = be(&fst[8]);
    if (!count || (u64)count * 12 > fst_size) throw Fail("the file list in this dump is damaged");
    std::vector<std::pair<u32, std::wstring>> stack = {{count, L"files"}};
    for (u32 i = 1; i < count; i++) {
        while (i >= stack.back().first) stack.pop_back();
        const u8* e = &fst[i * 12];
        u64 s = (u64)count * 12 + (be(e) & 0xFFFFFF);
        if (s >= fst_size) throw Fail("the file list in this dump is damaged");
        const char* n = (const char*)&fst[(size_t)s];
        wchar_t w[512];
        if (!MultiByteToWideChar(932, 0, n, -1, w, 512)) throw Fail("the file list in this dump is damaged");
        std::wstring name = w;
        if (name.empty() || name == L"." || name == L".." || name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos) throw Fail("this dump contains unsafe file names");
        name = stack.back().second + L"\\" + name;
        if (e[0]) { if (be(e + 8) <= i || be(e + 8) > stack.back().first) throw Fail("the file list in this dump is damaged"); stack.push_back({be(e + 8), name}); items.push_back({name, ~0ull, 0}); }
        else items.push_back({name, (u64)be(e + 4) * 4, be(e + 8)});
    }
    // In the order of the disc, which is fastest; main.dol last, because it marks a complete extraction.
    std::stable_sort(items.begin() + 4, items.end(), [](const Item& a, const Item& b) { return a.off + 1 < b.off + 1; });
    items.push_back({L"sys\\main.dol", dol, dol_size});
    u64 total = 0, done = 0, changed = 0;
    for (Item& i : items) total += i.size;
    if (!how.only_compare) {
        make_dirs(dir + L"\\sys");
        make_dirs(dir + L"\\files");
        ULARGE_INTEGER free;
        u64 missing = 0;
        for (Item& i : items) {
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (i.off != ~0ull && (!GetFileAttributesExW((dir + L"\\" + i.name).c_str(), GetFileExInfoStandard, &a) || a.nFileSizeLow != (DWORD)i.size)) missing += i.size;
        }
        if (GetDiskFreeSpaceExW(dir.c_str(), &free, 0, 0) && free.QuadPart < missing + (1ull << 30)) throw Fail("not enough disk space: about " + std::to_string((missing >> 30) + 2) + " GB are needed");
    }
    Bytes a(1 << 20), b(1 << 20);
    for (Item& i : items) {
        std::wstring path = dir + L"\\" + i.name, fresh = path + L".new";
        if (i.off == ~0ull) { if (!how.only_compare) make_dirs(path); continue; }
        FILE *old = _wfopen(path.c_str(), L"rb"), *out = 0;
        if (old) { _fseeki64(old, 0, SEEK_END); if ((u64)_ftelli64(old) != i.size) { fclose(old); old = 0; } else rewind(old); }
        bool ok = true;
        auto start = [&](u64 upto) {  // begin a new file with the part that was the same so far
            if (how.only_compare || out) return;
            out = _wfopen(fresh.c_str(), L"wb");
            if (!out) { ok = false; return; }
            for (u64 p = 0; ok && p < upto; p += b.size()) {
                size_t k = (size_t)std::min<u64>(b.size(), upto - p);
                _fseeki64(old, p, SEEK_SET);
                ok = fread(b.data(), 1, k, old) == k && fwrite(b.data(), 1, k, out) == k;
            }
        };
        bool same = old != 0;
        if (!same) start(0);
        for (u64 p = 0; ok && p < i.size;) {
            if (how.cancel && *how.cancel) { if (old) fclose(old); if (out) { fclose(out); DeleteFileW(fresh.c_str()); } throw Cancelled(); }
            size_t k = (size_t)std::min<u64>(a.size(), i.size - p);
            d.read(i.off + p, a.data(), k);
            if (same && (fread(b.data(), 1, k, old) != k || memcmp(a.data(), b.data(), k))) { same = false; start(p); }
            if (out) ok &= fwrite(a.data(), 1, k, out) == k;
            p += k;
            done += k;
            if (how.progress) how.progress(done, total, narrow(i.name));
        }
        if (old) fclose(old);
        if (out) {
            ok &= !fclose(out);
            ok = ok && MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
            if (!ok) DeleteFileW(fresh.c_str());
        }
        if (!ok) throw Fail("cannot write " + narrow(path) + " (disk full or file in use?)");
        changed += !same;
    }
    return changed;
}
