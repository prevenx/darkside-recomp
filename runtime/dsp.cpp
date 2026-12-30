// High-level DSP: boot ROM handshake and the AX mixer's mailbox protocol.
#include "runtime.h"
#include <deque>

struct Mail { u32 v; bool irq; };
static std::deque<Mail> g_out;
static u32 g_last_mail;
static enum { ROM, AX } g_ucode;
static u32 g_rom_param;     // pending 80F3xxxx parameter
static bool g_cmdlist_next;  // next mail is a command list address

static void push(u32 v, bool irq) {
    g_out.push_back({v, irq});
    if (irq && g_out.size() == 1) dsp_set_irq(0x80);
}
u32 dsp_mail_peek() { return g_out.empty() ? g_last_mail & 0x7FFFFFFF : g_out.front().v; }
u32 dsp_mail_pop() {
    if (g_out.empty()) return g_last_mail;
    g_last_mail = g_out.front().v;
    g_out.pop_front();
    if (!g_out.empty() && g_out.front().irq) dsp_set_irq(0x80);
    return g_last_mail;
}

void dsp_control_start(bool rom) {
    g_out.clear();
    g_ucode = ROM;
    g_rom_param = 0;
    push(rom ? 0x8071FEED : 0x80544348, false);
}

void ax_run(u32 list);

void dsp_mail_from_cpu(u32 m) {
    if (g_ucode == ROM) {
        if (!g_rom_param) { g_rom_param = m; return; }
        if (g_rom_param == 0x80F3D001) {  // start vector: the uploaded microcode is running now
            g_ucode = AX;
            g_cmdlist_next = false;
            push(0xDCD10000, true);
        }
        g_rom_param = 0;
        return;
    }
    if (g_cmdlist_next) {
        g_cmdlist_next = false;
        ax_run(m);
        push(0xDCD10002, true);
    } else if (m >> 16 == 0xBABE) g_cmdlist_next = true;
    else if (m == 0xCDD10000) push(0xDCD10001, true);
    else if (m == 0xCDD10001 || m == 0xCDD10002) { g_ucode = ROM; g_rom_param = 0; if (m & 2) push(0x8071FEED, false); }
    else if (m != 0xCDD10003) logf("dsp: unexpected mail %08X\n", m);
}

// ---------------------------------------------------------------- AX mixer: 96 samples (3 ms) per command list
enum { N = 96 };
enum { MAIN_L, MAIN_R, MAIN_S, AUXA_L, AUXA_R, AUXA_S, AUXB_L, AUXB_R, AUXB_S, AUXC_L, AUXC_R, AUXC_S, BUSES };
static s32 g_bus[BUSES][N];

static u32 rd16(u32 a) { return lhzn(a & 0x3FFFFFFF); }
static void wr16(u32 a, u32 v) { shn(a & 0x3FFFFFFF, v); }
static u32 rd32(u32 a) { return rd16(a) << 16 | rd16(a + 2); }
static void wr32(u32 a, u32 v) { wr16(a, v >> 16); wr16(a + 2, v & 0xFFFF); }
static s32 clamp16(s64 v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : (s32)v; }

// Parameter block fields, in halfwords.
enum { PB_NEXT = 0, PB_SRC_TYPE = 4, PB_MIX_CTRL = 6, PB_RUNNING = 8, PB_STREAM = 9, PB_MIX = 10, PB_DPOP = 41, PB_VOL = 53,
       PB_LOOPING = 55, PB_FORMAT = 56, PB_LOOP = 57, PB_END = 59, PB_CUR = 61, PB_COEF = 63, PB_PRED = 80, PB_YN1 = 81, PB_YN2 = 82,
       PB_RATIO = 83, PB_FRAC = 85, PB_LAST = 86, PB_LOOP_PRED = 90, PB_LPF = 93 };

struct Voice {
    u32 pb, cur, end, fmt, pred;
    s32 y1, y2;
    bool running;
    u32 g(u32 i) const { return rd16(pb + i * 2); }
    s32 gs(u32 i) const { return (s16)g(i); }
    void s(u32 i, u32 v) { wr16(pb + i * 2, v & 0xFFFF); }

    u8 byte(u32 a) const { a &= 0x1FFFFFFF; return guest_range_ok(a, 1) ? MEM[a] : 0; }
    s32 next() {  // one decoded source sample
        if (!running) return 0;
        s32 v;
        if (fmt == 0) {
            if (!(cur & 15)) { pred = byte(cur >> 1); cur += 2; }
            s32 n = (s32)((u32)byte(cur >> 1) << (cur & 1 ? 28 : 24)) >> 28;
            u32 ci = PB_COEF + (pred >> 4 & 7) * 2;
            v = clamp16(((s64)(n * (1 << (pred & 15))) * 2048 + 1024 + gs(ci) * y1 + gs(ci + 1) * y2) >> 11);
        } else if (fmt == 0x0A) v = (s16)(byte(cur * 2) << 8 | byte(cur * 2 + 1));
        else v = (s8)byte(cur) << 8;
        y2 = y1;
        y1 = v;
        if (cur++ == end) {  // the address wraps to the loop start even without looping: NW4R detects the end of a stream by that
            cur = rd32(pb + PB_LOOP * 2);
            if (g(PB_LOOPING)) {
                pred = g(PB_LOOP_PRED);
                if (!g(PB_STREAM)) { y1 = gs(PB_LOOP_PRED + 1); y2 = gs(PB_LOOP_PRED + 2); }
            } else running = false;
        }
        return v;
    }
};

static void process_voice(u32 pb) {
    Voice v;
    v.pb = pb;
    static const char* trace_from = getenv("DC_AX");  // DC_AX=t logs starts, stops and new end points of voices from guest second t on
    if (trace_from && now_seconds() > atof(trace_from)) {
        static u32 seen[256][5];
        static int used;
        int i = 0;
        while (i < used && seen[i][0] != pb) i++;
        if (i < 256) {
            if (i == used) used++;
            u32 now[5] = {pb, v.g(PB_RUNNING), v.g(PB_LOOPING), rd32(pb + PB_LOOP * 2), rd32(pb + PB_END * 2)};
            if (memcmp(now, seen[i], sizeof now)) logf("ax %.2f pb %08X run %X loop %X stream %X fmt %X cur %08X loop@ %08X end %08X ratio %08X vol %04X\n", now_seconds(), pb, now[1], now[2], v.g(PB_STREAM), v.g(PB_FORMAT), rd32(pb + PB_CUR * 2), now[3], now[4], rd32(pb + PB_RATIO * 2), v.g(PB_VOL));
            memcpy(seen[i], now, sizeof now);
        }
    }
    if (v.g(PB_RUNNING) != 1) return;
    v.running = true;
    v.cur = rd32(pb + PB_CUR * 2);
    v.end = rd32(pb + PB_END * 2);
    v.fmt = v.g(PB_FORMAT);
    v.pred = v.g(PB_PRED);
    v.y1 = v.gs(PB_YN1);
    v.y2 = v.gs(PB_YN2);
    s32 in[N], a = v.gs(PB_LAST + 2), b = v.gs(PB_LAST + 3);
    u32 ratio = v.g(PB_SRC_TYPE) == 2 ? 0x10000 : rd32(pb + PB_RATIO * 2), frac = v.g(PB_FRAC);
    // shortcut: linear interpolation for every source type, use the polyphase filter if highs sound dull
    for (s32& out : in) {
        for (frac += ratio; frac >= 0x10000; frac -= 0x10000) { a = b; b = v.next(); }
        out = a + (s32)(((s64)(b - a) * frac) >> 16);
    }
    v.s(PB_LAST + 2, a);
    v.s(PB_LAST + 3, b);
    v.s(PB_FRAC, frac);
    s32 vol = v.g(PB_VOL), dvol = v.gs(PB_VOL + 1);
    for (s32& x : in) { x = clamp16((s64)x * vol >> 15); vol = vol + dvol & 0xFFFF; }
    v.s(PB_VOL, vol);
    if (v.g(PB_LPF)) {
        s32 y = v.gs(PB_LPF + 1), a0 = (s32)v.g(PB_LPF + 2), b0 = (s32)v.g(PB_LPF + 3);
        for (s32& x : in) x = y = clamp16(((s64)a0 * x + (s64)b0 * y) >> 15);
        v.s(PB_LPF + 1, y);
    }
    // which buses to feed; "ramp" bits enable the per-sample volume delta
    static const struct { u8 bus, slot; u32 on, ramp; } mix[] = {
        {MAIN_L, 0, 1u << 0, 1u << 2}, {MAIN_R, 1, 1u << 1, 1u << 2}, {AUXA_L, 2, 1u << 16, 1u << 18}, {AUXA_R, 3, 1u << 17, 1u << 18},
        {AUXB_L, 4, 1u << 21, 1u << 23}, {AUXB_R, 5, 1u << 22, 1u << 23}, {AUXC_L, 6, 1u << 26, 1u << 28}, {AUXC_R, 7, 1u << 27, 1u << 28},
        {MAIN_S, 8, 1u << 3, 1u << 4}, {AUXA_S, 9, 1u << 19, 1u << 20}, {AUXB_S, 10, 1u << 24, 1u << 25}, {AUXC_S, 11, 1u << 29, 1u << 30}};
    u32 ctrl = rd32(pb + PB_MIX_CTRL * 2);
    for (auto& m : mix) {
        if (!(ctrl & m.on)) continue;
        u32 at = PB_MIX + m.slot * 2;
        s32 gain = v.g(at), d = ctrl & m.ramp ? v.gs(at + 1) : 0, x = 0;
        for (int i = 0; i < N; i++) { x = clamp16((s64)in[i] * gain >> 15); g_bus[m.bus][i] += x; gain = gain + d & 0xFFFF; }
        v.s(at, gain);
        v.s(PB_DPOP + m.slot, x);
    }
    wr32(pb + PB_CUR * 2, v.cur);
    v.s(PB_PRED, v.pred);
    v.s(PB_YN1, v.y1);
    v.s(PB_YN2, v.y2);
    if (!v.running) v.s(PB_RUNNING, 0);
}

static void store_bus(int bus, u32 at) { if (guest_range_ok(at, N * 4)) for (int i = 0; i < N; i++) wr32(at + i * 4, g_bus[bus][i]); }
static void mix_bus(int bus, u32 at, u32 vol) {
    if (guest_range_ok(at, N * 4)) for (int i = 0; i < N; i++) g_bus[bus][i] += (s32)((s64)(s32)rd32(at + i * 4) * vol >> 15);
}

void ax_run(u32 list) {
    u32 p = list;
    auto h = [&]() { u32 v = rd16(p); p += 2; return v; };
    auto addr = [&]() { u32 v = rd32(p); p += 4; return v; };
    for (int guard = 0; guard < 256; guard++) {
        u32 cmd = h();
        switch (cmd) {
        case 0: {  // start buses at the residual level left by stopped voices
            u32 a = addr();
            for (int b = 0; b < BUSES; b++, a += 6) {
                s32 v = (s32)rd32(a), d = (s16)rd16(a + 4);
                for (int i = 0; i < N; i++, v += d) g_bus[b][i] = v;
            }
            break;
        }
        case 1: case 2: case 3: {  // add/subtract an external stereo mix
            u32 a = addr();
            for (int i = 0; i < N * 2; i++) {
                s32 v = (s32)rd32(a + i * 4);
                g_bus[i / N][i % N] += cmd == 2 ? -v : v;
            }
            break;
        }
        case 4:
            for (u32 pb = addr(), n = 0; pb && n < 256 && guest_range_ok(pb, 0x140); n++) { u32 next = rd32(pb); process_voice(pb); pb = next; }
            break;
        case 5: case 6: case 7: {
            u32 vol = h(), wr = addr(), rd = addr();
            for (int i = 0; i < 3; i++) if (wr) store_bus(AUXA_L + (cmd - 5) * 3 + i, wr + i * N * 4);
            for (int i = 0; i < 3; i++) if (rd) mix_bus(MAIN_L + i, rd + i * N * 4, vol);
            break;
        }
        case 8: case 9: {
            u32 vol = h(), a[6];
            for (u32& x : a) x = addr();
            int b = cmd == 8 ? AUXA_L : AUXB_L;
            store_bus(b, a[0]);
            store_bus(b + 1, a[0] + N * 4);
            store_bus(b + 2, a[1]);
            mix_bus(MAIN_L, a[2], vol);
            mix_bus(MAIN_R, a[3], vol);
            mix_bus(MAIN_S, a[4], vol);
            mix_bus(AUXC_L, a[5], vol);
            break;
        }
        case 0xA: addr(); addr(); break;  // compressor tables
        case 0xB: case 0xC: {
            u32 vol = h(), sur = addr(), lr = addr();
            store_bus(MAIN_S, sur);
            if (guest_range_ok(lr, N * 4))
                for (int i = 0; i < N; i++) {
                    wr16(lr + i * 4, (u32)clamp16((s64)g_bus[MAIN_R][i] * vol >> 15) & 0xFFFF);
                    wr16(lr + i * 4 + 2, (u32)clamp16((s64)g_bus[MAIN_L][i] * vol >> 15) & 0xFFFF);
                }
            break;
        }
        case 0xD: for (int i = 0; i < 4; i++) addr(); break;  // Wii Remote speakers
        case 0xE: return;
        default: {
            static bool told;
            if (!told) logf("ax: unknown command %04X in list %08X\n", cmd, list);
            told = true;
            return;
        }
        }
    }
}