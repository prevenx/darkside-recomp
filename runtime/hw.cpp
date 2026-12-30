// Memory-mapped hardware: PI, CP/PE front end, VI, DSP interface, AI, EXI, SI and the IOS mailbox.
#include "runtime.h"
#include <windows.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <time.h>
#include <vector>

static u16 g_reg[0x8000];  // plain storage for 0xCC000000-0xCC00FFFF, one entry per halfword
static u32 g_holly[0x100];  // 0xCD000000-0xCD0003FF
static u32 g_pi_status, g_pi_mask;

static u16& R16(u32 a) { return g_reg[(a & 0xFFFF) >> 1]; }
static u32 R32(u32 a) { return (u32)R16(a) << 16 | R16(a + 2); }
static void W32(u32 a, u32 v) { R16(a) = (u16)(v >> 16); R16(a + 2) = (u16)v; }

static void set_irq(int n, bool on) {
    u32 old = g_pi_status;
    g_pi_status = on ? old | 1u << n : old & ~(1u << n);
    if (g_pi_status & ~old & g_pi_mask && g_cpu->msr & 0x8000) g_cpu->budget = 0;
}
bool irq_pending() { return (g_pi_status & g_pi_mask) != 0; }

// ---------------------------------------------------------------- write-gather pipe and CP FIFO
static u8 g_wg[64];
static u32 g_wg_len;
static u32 g_fifo_base, g_fifo_end, g_fifo_wptr;  // PI side: where the CPU's bursts go
static u32 cp32(u32 a) { return ((u32)R16(a + 2) << 16 | R16(a)) & 0x3FFFFFFF; }  // CP registers are lo, hi
static void set_cp32(u32 a, u32 v) { R16(a) = (u16)v; R16(a + 2) = (u16)(v >> 16); }

static void gp_run() {
    if (!(R16(2) & 1)) return;  // GP FIFO read disabled
    static bool busy;
    if (busy) return;
    busy = true;
    u32 base = cp32(0x20), end = cp32(0x24) & ~31u, rptr = cp32(0x38), wptr = cp32(0x34), dist = cp32(0x30);
    while (dist) {
        u32 n = rptr < wptr ? wptr - rptr : end + 32 - rptr;
        if (n > dist) n = dist;
        if (!guest_range_ok(rptr, n)) die("GP FIFO out of memory: rptr %08X len %X", rptr, n);
        gx_burst(gptr(rptr), n);
        dist -= n;
        rptr += n;
        if (rptr > end) rptr = base;
    }
    set_cp32(0x38, rptr);
    set_cp32(0x30, 0);
    busy = false;
}

static void wg_flush() {
    while (g_wg_len >= 32) {
        u32 at = g_fifo_wptr & 0x1FFFFFE0;
        if (!guest_range_ok(at, 32)) die("write-gather target %08X is not memory", at);
        memcpy(gptr(at), g_wg, 32);
        g_wg_len -= 32;
        memmove(g_wg, g_wg + 32, g_wg_len);
        g_fifo_wptr = at == g_fifo_end ? g_fifo_base | 0x20000000 : (g_fifo_wptr & 0x20000000) | (at + 32);
        if (R16(2) & 0x10) {  // CPU FIFO linked to the GP
            set_cp32(0x34, g_fifo_wptr & 0x1FFFFFE0);
            u32 dist = cp32(0x30) + 32;
            set_cp32(0x30, dist);
            if (dist >= 0x8000) gp_run();
        }
    }
}
static void wg_write(u32 v, u32 size) {
    for (u32 i = size; i--;) g_wg[g_wg_len++] = (u8)(v >> (i * 8));
    if (g_wg_len >= 32) wg_flush();
}

// ---------------------------------------------------------------- pixel engine events
static void pe_update() {
    u16 c = R16(0x100A);
    set_irq(IRQ_PE_TOKEN, (c & 5) == 5);
    set_irq(IRQ_PE_FINISH, (c & 10) == 10);
}
// The GPU thread reports events here; the CPU thread applies them to the registers in pe_drain.
struct PeEvent { bool finish, irq; u32 token; };
static std::mutex g_pe_lock;
static std::vector<PeEvent> g_pe_events;
static std::atomic<bool> g_pe_any;
static HANDLE g_pe_wake = CreateEventA(0, FALSE, FALSE, 0);
static void pe_post(PeEvent e) {
    { std::lock_guard<std::mutex> lk(g_pe_lock); g_pe_events.push_back(e); g_pe_any = true; }
    SetEvent(g_pe_wake);
}
void pe_finish() { pe_post({true, true, 0}); }
void pe_token(u32 token, bool irq) { pe_post({false, irq, token}); }
static void pe_drain() {
    if (!g_pe_any) return;
    std::lock_guard<std::mutex> lk(g_pe_lock);
    for (auto& e : g_pe_events) {
        if (e.finish) R16(0x100A) |= 8;
        else { R16(0x100E) = (u16)e.token; if (e.irq) R16(0x100A) |= 4; }
    }
    g_pe_events.clear();
    g_pe_any = false;
    pe_update();
}
void hw_idle() { if (!g_pe_any) WaitForSingleObject(g_pe_wake, 1); }

// ---------------------------------------------------------------- video interface
static double g_vi_last;
static u32 vi_lines() { return R16(0x206C) & 1 ? 1050 : 525; }
static const double FRAME = 2.0 / 59.94;
static u32 vi_line() { return 1 + (u32)(fmod(now_seconds(), FRAME) / FRAME * vi_lines()); }
static void vi_update() {
    bool on = false;
    for (u32 a = 0x2030; a < 0x2040; a += 4) on |= (R16(a) & 0x9000) == 0x9000;
    set_irq(IRQ_VI, on);
}
static void vi_tick() {
    double t = now_seconds() / FRAME * vi_lines();  // absolute line number
    double lines = vi_lines();
    if (t < g_vi_last || t - g_vi_last > lines) g_vi_last = t - 1;
    bool fired = false;
    for (u32 a = 0x2030; a < 0x2040; a += 4) {
        double vct = (R16(a) & 0x7FF) - 1.0;
        if (floor((t - vct) / lines) > floor((g_vi_last - vct) / lines) && R16(a) & 0x1000) {
            R16(a) |= 0x8000;
            fired = true;
        }
    }
    // each field start puts the current XFB on screen
    double field = lines / 2;
    if (floor(t / field) > floor(g_vi_last / field)) {
        u32 hi = R16(0x201C), fb = (hi & 0xFF) << 16 | R16(0x201E);
        if (hi & 0x1000) fb <<= 5;
        gp_run();
        gx_present(fb);
    }
    g_vi_last = t;
    if (fired) vi_update();
}

// ---------------------------------------------------------------- DSP interface and audio DMA
static double g_aid_end;
static u32 g_aid_addr, g_aid_len;  // DMA block being played
static void dsp_update() {
    u16 c = R16(0x500A);
    set_irq(IRQ_DSP, (c & 0x18) == 0x18 || (c & 0x60) == 0x60 || (c & 0x180) == 0x180);
}
void dsp_set_irq(u32 bit) { R16(0x500A) |= (u16)bit; dsp_update(); }
static u32 aid_rate() { return R32(0x6C00) & 0x40 ? 32000 : 48000; }
static void aid_start(double at) {
    g_aid_addr = R32(0x5030) & 0x1FFFFFE0;
    g_aid_len = (R16(0x5036) & 0x7FFF) * 32;
    g_aid_end = at + g_aid_len / 4.0 / aid_rate();
    if (g_aid_len && guest_range_ok(g_aid_addr, g_aid_len))
        audio_push((const s16*)gptr(g_aid_addr), g_aid_len / 4, aid_rate());
}
static void aid_tick() {
    if (!(R16(0x5036) & 0x8000)) return;
    double t = now_seconds();
    if (t < g_aid_end) return;
    aid_start(t - g_aid_end > 0.1 ? t : g_aid_end);
    dsp_set_irq(8);
}
static void dsp_control(u16 v) {
    u16 old = R16(0x500A);
    u16 status = old & 0xA8 & ~v;                    // writing 1 acknowledges an interrupt
    R16(0x500A) = (u16)((v & ~0x6A9) | status);      // reset and busy bits always read back done
    if (old & 4 && !(v & 4)) dsp_control_start((v & 0x800) != 0);
    dsp_update();
}

// ---------------------------------------------------------------- audio streaming counter (used for calibration)
static double g_ai_start;
static u32 ai_counter() {
    if (!(R32(0x6C00) & 1)) return R32(0x6C08);
    return R32(0x6C08) + (u32)((now_seconds() - g_ai_start) * (R32(0x6C00) & 2 ? 48000 : 32000));
}

// ---------------------------------------------------------------- EXI: only the RTC/SRAM/UART device exists
static struct { u32 cmd; u32 pos; bool have_cmd; } g_exi;
static u8 g_sram[64] = {0x00, 0x04, 0xFF, 0xF8};
static u32 exi_byte_read() {
    u32 i = g_exi.pos++;
    if ((g_exi.cmd & 0xFFFFFF00) == 0x20000000) {
        u32 rtc = (u32)(_time64(0) - 946684800);
        return i < 4 ? rtc >> (24 - i * 8) & 0xFF : 0;
    }
    if (g_exi.cmd >= 0x20000100 && g_exi.cmd < 0x20001100) return g_sram[((g_exi.cmd - 0x20000100) >> 6) + i & 63];
    return 0;
}
static void exi_write(u32 a, u32 v) {
    u32 ch = (a - 0x6800) / 0x14, reg = (a - 0x6800) % 0x14, base = 0x6800 + ch * 0x14;
    if (reg == 0) {
        u32 old = R32(a), status = old & 0x80A & ~v;
        if ((v ^ old) & 0x380) g_exi.have_cmd = false;
        W32(a, (v & ~0x180Au) | status);
    } else W32(a, v);
    if (reg == 0xC && v & 1) {
        bool ipl = ch == 0 && (R32(base) & 0x380) == 0x100;
        u32 rw = v >> 2 & 3;
        if (v & 2) {
            if (rw == 0) {
                u32 to = R32(base + 4) & 0x1FFFFFE0, n = R32(base + 8);
                if (guest_range_ok(to, n))
                    for (u32 i = 0; i < n; i++) gptr(to)[i] = ipl ? (u8)exi_byte_read() : 0;
            }
        } else {
            u32 n = (v >> 4 & 3) + 1, d = R32(base + 0x10);
            if (rw != 0 && ipl && !g_exi.have_cmd && n == 4) { g_exi = {d, 0, true}; }
            else if (rw == 0) {
                u32 r = 0;
                for (u32 i = 0; i < n; i++) r |= (ipl ? exi_byte_read() : 0) << (24 - i * 8);
                W32(base + 0x10, r);
            }
        }
        W32(base + 0xC, v & ~1u);
        W32(base, R32(base) | 8);
    }
    bool on = false;
    for (u32 i = 0; i < 3; i++) { u32 s = R32(0x6800 + i * 0x14); on |= (s & 0xC) == 0xC || (s & 3) == 3; }
    set_irq(IRQ_EXI, on);
}

// ---------------------------------------------------------------- SI: no GameCube controllers connected
static void si_write(u32 a, u32 v) {
    if (a == 0x6434) {
        u32 status = R32(a) & 0x80000000 & ~v;
        if (v & 1) { status = 0xA0000000; W32(0x6438, 0x08080808); }
        W32(a, (v & 0x5FFFFFFE) | status);
        set_irq(IRQ_SI, (R32(a) & 0xC0000000) == 0xC0000000);
    } else if (a == 0x6438) W32(a, R32(a) & ~(v & 0x0F0F0F0F));
    else W32(a, v);
}

// ---------------------------------------------------------------- IOS mailbox
static u32 g_ipc_ctrl;  // X1 1, Y2 2, Y1 4, X2 8, IY1 0x10, IY2 0x20
static std::deque<u32> g_ipc_in, g_ipc_done;
static void ipc_update() {
    if ((g_ipc_ctrl & 0x14) == 0x14 || (g_ipc_ctrl & 0x22) == 0x22) g_holly[0x30 >> 2] |= 0x40000000;
    set_irq(IRQ_IPC, (g_holly[0x30 >> 2] & g_holly[0x34 >> 2]) != 0);
}
void ipc_reply(u32 addr, s32 result) {
    u8* p = gptr(addr);
    u32 a = (u32)(p - MEM);
    swn(a + 4, (u32)result);
    swn(a + 8, lwn(a));
    swn(a, 8);
    g_ipc_done.push_back(addr);
}
static void ipc_tick() {
    if (g_ipc_ctrl & 6 || g_holly[0x30 >> 2] & 0x40000000) return;
    if (!g_ipc_in.empty()) {
        u32 r = g_ipc_in.front();
        g_ipc_in.pop_front();
        g_ipc_ctrl |= 2;
        ios_request(r);
        ipc_update();
    } else if (!g_ipc_done.empty()) {
        g_holly[8 >> 2] = g_ipc_done.front();
        g_ipc_done.pop_front();
        g_ipc_ctrl |= 4;
        ipc_update();
    }
}
static u32 holly_read(u32 a) {
    if (a == 4) return g_ipc_ctrl;
    if (a == 0x10) return (u32)(now_seconds() * 1898437.5);  // Starlet timer
    if (a == 0x1D0 || a == 0x180) return g_holly[a >> 2];
    return a < 0x400 ? g_holly[a >> 2] : 0;
}
static void holly_write(u32 a, u32 v) {
    if (a >= 0x400) return;
    if (a == 4) {
        g_ipc_ctrl = (g_ipc_ctrl & ~(v & 6) & ~0x30u) | (v & 0x30);
        if (v & 1) g_ipc_in.push_back(g_holly[0]);
    } else if (a == 0x30) g_holly[a >> 2] &= ~v;
    else g_holly[a >> 2] = v;
    ipc_update();
}

// ---------------------------------------------------------------- bus
static u32 read16(u32 a) {
    switch (a) {
    case 0x0000: gp_run(); return gx_idle() ? 0xC : 0;
    case 0x0030: case 0x0032: case 0x0038: case 0x003A: gp_run(); return R16(a);
    case 0x100E: gp_run(); pe_drain(); return R16(a);
    case 0x100A: return R16(a) & 3;  // the status bits are write-only: reading them back would make handlers acknowledge both events
    case 0x202C: return vi_line();
    case 0x202E: return 1;
    case 0x5000: return 0;  // the DSP takes mail at once
    case 0x5002: return R16(a);
    case 0x5004: return dsp_mail_peek() >> 16;
    case 0x5006: return dsp_mail_pop() & 0xFFFF;
    case 0x503A: {
        double left = (g_aid_end - now_seconds()) * aid_rate() / 8;
        return left > 0 ? (u32)left : 0;
    }
    }
    return R16(a);
}
static void write16(u32 a, u16 v) {
    switch (a) {
    case 0x0002: R16(a) = v; gp_run(); return;
    case 0x0004: return;
    case 0x100A: {
        u16 keep = R16(a) & 0xC & ~v;
        R16(a) = (v & 3) | keep;
        pe_update();
        return;
    }
    case 0x5002: R16(a) = v; dsp_mail_from_cpu((u32)R16(0x5000) << 16 | v); return;
    case 0x500A: dsp_control(v); return;
    case 0x5036: {
        bool start = v & 0x8000 && !(R16(a) & 0x8000);
        R16(a) = v;
        if (start) { aid_start(now_seconds()); dsp_set_irq(8); }
        return;
    }
    }
    R16(a) = v;
    if (a >= 0x2030 && a < 0x2040) vi_update();
}

u32 mmio_read(u32 ea, u32 size) {
    u32 a = ea & 0xFFFF;
    if (ea >> 24 == 0xCD && a < 0x1000) return holly_read(a & ~3u) >> (8 * (4 - size - (a & 3)));
    if (size == 4) {
        switch (a) {
        case 0x3000: gp_run(); pe_drain(); return g_pi_status | 0x10000;
        case 0x3004: return g_pi_mask;
        case 0x300C: return g_fifo_base;
        case 0x3010: return g_fifo_end;
        case 0x3014: return g_fifo_wptr;
        case 0x302C: return 0x20000000;  // chip revision
        case 0x6C08: return ai_counter();
        }
        if (a >= 0x3000 && a < 0x4000) return R32(a);
        if (a >= 0x6000) return R32(a);
        u32 hi = read16(a);
        return hi << 16 | read16(a + 2);
    }
    if (size == 2) return a >= 0x3000 && a < 0x4000 ? mmio_read(ea & ~3u, 4) >> (a & 2 ? 0 : 16) & 0xFFFF : read16(a);
    return read16(a & ~1u) >> (a & 1 ? 0 : 8) & 0xFF;
}

void mmio_write(u32 ea, u32 v, u32 size) {
    u32 a = ea & 0xFFFF;
    if (ea >> 24 == 0xCD && a < 0x1000) { holly_write(a, v); return; }
    if (a >= 0x8000) { wg_write(v, size); return; }
    if (size == 4) {
        switch (a) {
        case 0x3000: g_pi_status &= ~(v & 3); return;
        case 0x3004: g_pi_mask = v; if (irq_pending()) g_cpu->budget = 0; return;
        case 0x300C: g_fifo_base = v & 0x1FFFFFE0; return;
        case 0x3010: g_fifo_end = v & 0x1FFFFFE0; return;
        case 0x3014: g_fifo_wptr = v & 0x3FFFFFE0; return;
        case 0x6C00:
            if (v & 0x20) { W32(0x6C08, 0); g_ai_start = now_seconds(); }
            else if ((v ^ R32(a)) & 1) {
                if (v & 1) g_ai_start = now_seconds();
                else W32(0x6C08, ai_counter());
            }
            W32(a, v & ~0x28u);
            return;
        case 0x5028:  // ARAM DMA finishes at once; Wii titles only use it to reset the DSP
            W32(a, v);
            dsp_set_irq(0x20);
            return;
        }
        if (a >= 0x6800 && a < 0x683C) { exi_write(a, v); return; }
        if (a >= 0x6400 && a < 0x6440) { si_write(a, v); return; }
        if (a >= 0x3000 && a < 0x4000 || a >= 0x6000) { W32(a, v); return; }
        write16(a, (u16)(v >> 16));
        write16(a + 2, (u16)v);
        return;
    }
    if (size == 2) { write16(a, (u16)v); return; }
    logf("byte write to hardware %08X = %02X\n", ea, v);
}

void hw_dump() {
    logf("PI status %08X mask %08X | PE ctrl %04X token %04X | CP ctrl %04X base %08X end %08X wptr %08X rptr %08X dist %X\n", g_pi_status, g_pi_mask,
         R16(0x100A), R16(0x100E), R16(2), cp32(0x20), cp32(0x24), cp32(0x34), cp32(0x38), cp32(0x30));
    logf("CPU fifo base %08X end %08X wptr %08X, %u bytes in the pipe | DSP ctrl %04X | AI DMA %04X\n", g_fifo_base, g_fifo_end, g_fifo_wptr, g_wg_len,
         R16(0x500A), R16(0x5036));
    gx_dump();
}

void hw_tick() {
    vi_tick();
    aid_tick();
    ipc_tick();
    gp_run();
    pe_drain();
}
