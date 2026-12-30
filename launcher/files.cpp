#include "launcher.h"
#include <thread>

int cores() { int n = std::thread::hardware_concurrency(); return n < 1 ? 1 : n; }
void parallel(size_t n, int threads, const std::function<void(size_t)>& f) {
    std::atomic<size_t> next(0);
    std::exception_ptr err;
    std::mutex m;
    std::vector<std::thread> t;
    for (int k = 0; k < threads && (size_t)k < n; k++)
        t.emplace_back([&] {
            for (size_t i; (i = next++) < n;)
                try { f(i); } catch (...) { std::lock_guard<std::mutex> l(m); if (!err) err = std::current_exception(); next = n; }
        });
    for (auto& x : t) x.join();
    if (err) std::rethrow_exception(err);
}
std::wstring wide(const std::string& s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], (int)w.size());
    return w;
}
std::string narrow(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), 0, 0, 0, 0), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], (int)s.size(), 0, 0);
    return s;
}
bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
Bytes read_file(const std::wstring& p) {
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) throw Fail("cannot open " + narrow(p));
    _fseeki64(f, 0, SEEK_END);
    Bytes b((size_t)_ftelli64(f));
    rewind(f);
    size_t n = fread(b.data(), 1, b.size(), f);
    fclose(f);
    if (n != b.size()) throw Fail("cannot read " + narrow(p));
    return b;
}
void write_changed(const std::wstring& p, const std::string& text) {
    if (exists(p)) { Bytes b = read_file(p); if (b.size() == text.size() && !memcmp(b.data(), text.data(), b.size())) return; }
    FILE* f = _wfopen(p.c_str(), L"wb");
    bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) ok &= !fclose(f);
    if (!ok) throw Fail("cannot write " + narrow(p));
}
void make_dirs(const std::wstring& p) {
    if (exists(p)) return;
    size_t k = p.find_last_of(L"\\/");
    if (k != std::wstring::npos && k > 2) make_dirs(p.substr(0, k));
    if (!CreateDirectoryW(p.c_str(), 0) && GetLastError() != ERROR_ALREADY_EXISTS) throw Fail("cannot create folder " + narrow(p));
}

static u32 rol(u32 v, int n) { return v << n | v >> (32 - n); }
static u32 ror(u32 v, int n) { return v >> n | v << (32 - n); }
// Runs `block` over the message with its padding, as both hashes below want it.
template <class Block> static void padded(const u8* p, size_t n, Block block) {
    size_t i = 0;
    for (; i + 64 <= n; i += 64) block(p + i);
    u8 end[128] = {};
    size_t left = n - i, len = left < 56 ? 64 : 128;
    memcpy(end, p + i, left);
    end[left] = 0x80;
    for (int k = 0; k < 8; k++) end[len - 1 - k] = (u8)((u64)n * 8 >> (k * 8));
    block(end);
    if (len == 128) block(end + 64);
}
void sha1(const u8* p, size_t n, u8 out[20]) {
    u32 h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    padded(p, n, [&](const u8* b) {
        u32 w[80], a = h[0], c = h[1], d = h[2], e = h[3], g = h[4];
        for (int i = 0; i < 80; i++) {
            w[i] = i < 16 ? (u32)b[i * 4] << 24 | b[i * 4 + 1] << 16 | b[i * 4 + 2] << 8 | b[i * 4 + 3] : rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            u32 f = i < 20 ? ((c & d) | (~c & e)) + 0x5A827999 : i < 40 ? (c ^ d ^ e) + 0x6ED9EBA1 : i < 60 ? ((c & d) | (c & e) | (d & e)) + 0x8F1BBCDC : (c ^ d ^ e) + 0xCA62C1D6;
            u32 t = rol(a, 5) + f + g + w[i];
            g = e; e = d; d = rol(c, 30); c = a; a = t;
        }
        h[0] += a; h[1] += c; h[2] += d; h[3] += e; h[4] += g;
    });
    for (int i = 0; i < 20; i++) out[i] = (u8)(h[i / 4] >> (24 - i % 4 * 8));
}
std::string sha256(const u8* p, size_t n) {
    static u32 k[64], h0[8];
    if (!k[0]) {  // fractional parts of the cube and square roots of the first primes, worked out in whole numbers
        auto root = [](u32 prime, int power) {  // floor(prime^(1/power) * 2^32), low 32 bits
            unsigned __int128 lo = 0, hi = (unsigned __int128)1 << 36;
            while (hi - lo > 1) {
                unsigned __int128 m = (lo + hi) / 2;
                bool less;
                if (power == 2) less = m * m <= (unsigned __int128)prime << 64;
                else { unsigned __int128 q = m * m; less = (q >> 32) * m + (((q & 0xFFFFFFFF) * m) >> 32) < (unsigned __int128)prime << 64; }  // m^3 / 2^32
                (less ? lo : hi) = m;
            }
            return (u32)lo;
        };
        int c = 0;
        for (u32 v = 2; c < 64; v++) {
            bool prime = true;
            for (u32 q = 2; q * q <= v; q++) prime &= v % q != 0;
            if (!prime) continue;
            if (c < 8) h0[c] = root(v, 2);
            k[c++] = root(v, 3);
        }
    }
    u32 h[8];
    memcpy(h, h0, sizeof h);
    padded(p, n, [&](const u8* b) {
        u32 w[64], s[8];
        memcpy(s, h, sizeof s);
        for (int i = 0; i < 64; i++) {
            if (i < 16) w[i] = (u32)b[i * 4] << 24 | b[i * 4 + 1] << 16 | b[i * 4 + 2] << 8 | b[i * 4 + 3];
            else w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
            u32 t1 = s[7] + (ror(s[4], 6) ^ ror(s[4], 11) ^ ror(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
            u32 t2 = (ror(s[0], 2) ^ ror(s[0], 13) ^ ror(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            for (int j = 7; j; j--) s[j] = s[j - 1];
            s[4] += t1;
            s[0] = t1 + t2;
        }
        for (int i = 0; i < 8; i++) h[i] += s[i];
    });
    char o[65];
    for (int i = 0; i < 8; i++) sprintf(o + i * 8, "%08x", h[i]);
    return o;
}
