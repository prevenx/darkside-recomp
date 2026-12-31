// Guest memory, dispatcher, exceptions and boot.
#include "runtime.h"
#include <windows.h>
#include <float.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>

static const u32 TEXT_LO = 0x80004000, TEXT_HI = 0x80800000;
static GuestFn g_table[(TEXT_HI - TEXT_LO) >> 2];
static Ctx g_ctx;
Ctx* g_cpu = &g_ctx;
std::string g_data_dir, g_nand_dir;
static bool g_fpu_saved;  // FPRs were already stored to their owner when an exception was taken
static u64 g_dec_at;      // timebase at which the decrementer underflows
static bool g_dec_armed;
static const s32 BUDGET = 3000;

// ---------------------------------------------------------------- logging
void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
}

bool guest_range_ok(u32 a, u32 len) {
    u32 p = a & 0x3FFFFFFF;
    u64 e = (u64)p + len;
    return e <= 0x01800000 || (p >= 0x10000000 && e <= 0x14000000);
}

static void backtrace(u32 sp) {
    for (int i = 0; i < 24 && sp >= 0x80000000 && guest_range_ok(sp, 8); i++) {
        u32 next = lwn(sp);
        logf(" %08X", guest_range_ok(next, 8) ? lwn(next + 4) : 0);
        if (next <= sp) break;
        sp = next;
    }
    logf("\n");
}

// Every guest thread: state (1 ready, 2 running, 4 waiting), priority, wait queue and call stack.
static void dump_threads() {
    u32 t = lwn(0x800000DC);
    for (int i = 0; i < 64 && t >= 0x80000000 && guest_range_ok(t, 0x310); i++, t = lwn(t + 0x2FC)) {
        logf("thread %08X state %u suspend %d prio %d queue %08X pc %08X lr %08X:", t, lhzn(t + 0x2C8), lwn(t + 0x2CC), lwn(t + 0x2D0),
             lwn(t + 0x2DC), lwn(t + 0x198), lwn(t + 0x84));
        backtrace(lwn(t + 4));
    }
}

void dump_guest(const char* why) {
    Ctx* c = g_cpu;
    logf("\n*** %s\nlr %08X ctr %08X msr %08X srr0 %08X\n", why, c->lr, c->ctr, c->msr, c->srr0);
    for (int i = 0; i < 32; i++) logf("r%-2d %08X%s", i, c->r[i], i % 8 == 7 ? "\n" : "  ");
    logf("stack:");
    backtrace(c->r[1]);
    dump_threads();
    logf("low memory:");
    for (u32 a = 0x800000C0; a < 0x80000100; a += 4) logf(" %08X", lwn(a));
    logf("\n");
    hw_dump();
    if (FILE* f = getenv("DC_RAM") ? fopen(getenv("DC_RAM"), "wb") : 0) {  // MEM1 followed by MEM2
        fwrite(gptr(0x80000000), 1, 0x01800000, f);
        fwrite(gptr(0x90000000), 1, 0x04000000, f);
        fclose(f);
    }
}

void die(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    dump_guest(buf);
    TerminateProcess(GetCurrentProcess(), 1);
    abort();
}

// DC_WATCH=hexaddr logs every write that changes a guest word, using the CPU's debug registers.
static u32 g_watch, g_watch_old;
static void watch_start() {
    if (!g_watch) return;
    CONTEXT x = {};
    x.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    u32 p = g_watch & 0x3FFFFFFC;
    x.Dr0 = (u64)MEM + (0x80000000 | p);
    x.Dr1 = (u64)MEM + p;
    x.Dr2 = (u64)MEM + (0xC0000000 | p);
    x.Dr7 = 0x0DDD0015;  // three 4-byte write watches
    if (!SetThreadContext(GetCurrentThread(), &x)) logf("cannot set the watchpoint\n");
}

static LONG WINAPI on_fault(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && g_watch) {
        u32 v = lwn(g_watch);
        e->ContextRecord->Dr6 = 0;
        if (v != g_watch_old) {
            logf("watch %08X: %08X -> %08X, host rva %llX, lr %08X r1 %08X r3 %08X r4 %08X r5 %08X:", g_watch, g_watch_old, v,
                 e->ContextRecord->Rip - (u64)GetModuleHandleA(0), g_cpu->lr, g_cpu->r[1], g_cpu->r[3], g_cpu->r[4], g_cpu->r[5]);
            backtrace(g_cpu->r[1]);
        }
        g_watch_old = v;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        u64 a = e->ExceptionRecord->ExceptionInformation[1] - (u64)MEM;
        die("bad memory %s at guest %08llX (host rip %p, exe base %p)",
            e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read", a,
            (void*)e->ContextRecord->Rip, (void*)GetModuleHandleA(0));
    }
    // C++ exceptions and debugger notifications are usually handled further up (drivers use them internally)
    if (e->ExceptionRecord->ExceptionCode == 0xE06D7363 || e->ExceptionRecord->ExceptionCode >> 30 != 3) return EXCEPTION_CONTINUE_SEARCH;
    die("host exception %08X at %p (exe base %p)", e->ExceptionRecord->ExceptionCode,
        (void*)e->ContextRecord->Rip, (void*)GetModuleHandleA(0));
}
static LONG WINAPI on_unhandled(EXCEPTION_POINTERS* e) {
    die("unhandled host exception %08X at %p (exe base %p)", e->ExceptionRecord->ExceptionCode,
        (void*)e->ContextRecord->Rip, (void*)GetModuleHandleA(0));
}

// ---------------------------------------------------------------- time
static u64 qpc() { LARGE_INTEGER v; QueryPerformanceCounter(&v); return (u64)v.QuadPart; }
std::string g_root;
static u64 g_qpc_hz, g_qpc0;
static u32 g_speed = 1;  // DC_SPEED=n[:t] runs the guest clock n times faster (until guest second t), to get through long tests
static u64 g_fast_until = ~0ull;
static u64 ticks() {
    u64 d = qpc() - g_qpc0;
    return d * g_speed <= g_fast_until ? d * g_speed : g_fast_until + d - g_fast_until / g_speed;
}
double now_seconds() { return (double)ticks() / (double)g_qpc_hz; }
double real_seconds() { return (double)(qpc() - g_qpc0) / (double)g_qpc_hz; }
u64 timebase() {  // 243 MHz bus / 4
    u64 d = ticks();
    return d / g_qpc_hz * 60750000ull + d % g_qpc_hz * 60750000ull / g_qpc_hz + 0x1000000;
}
u32 tbl() { return (u32)timebase(); }
u32 tbu() { return (u32)(timebase() >> 32); }

// ---------------------------------------------------------------- special registers
u32 mfspr(Ctx* c, u32 n) {
    switch (n) {
    case 1: return c->so << 31 | c->ov << 30 | c->ca << 29;
    case 22: return (u32)(g_dec_at - timebase());
    case 26: return c->srr0;
    case 27: return c->srr1;
    case 268: return tbl();
    case 269: return tbu();
    case 287: return 0x00087102;  // PVR: Broadway
    }
    if (n >= 912 && n < 920) return c->gqr[n - 912];
    return c->spr[n];
}

void mtspr(Ctx* c, u32 n, u32 v) {
    switch (n) {
    case 1: c->so = v >> 31; c->ov = v >> 30 & 1; c->ca = v >> 29 & 1; return;
    case 22: g_dec_at = timebase() + (s32)v; g_dec_armed = (s32)v >= 0; return;
    case 26: c->srr0 = v; return;
    case 27: c->srr1 = v; return;
    }
    if (n >= 912 && n < 920) { c->gqr[n - 912] = v; return; }
    c->spr[n] = v;
    if (n == 923 && v & 2) {  // DMAL trigger: locked cache <-> memory
        u32 mem = c->spr[922] & ~31u, lc = v & ~31u;
        u32 blocks = (c->spr[922] & 31) << 2 | (v >> 2 & 3);
        if (!blocks) blocks = 128;
        if (v & 0x10) memcpy(MEM + lc, gptr(mem), blocks * 32);
        else memcpy(gptr(mem), MEM + lc, blocks * 32);
        c->spr[923] = v & ~2u;
    }
}

// ---------------------------------------------------------------- quantized paired singles
static double load_q(u32 ea, u32 type, u32& size) {
    switch (type) {
    case 4: size = 1; return lbz(ea);
    case 5: size = 2; return lhz(ea);
    case 6: size = 1; return (s8)lbz(ea);
    case 7: size = 2; return (s16)lhz(ea);
    }
    size = 4;
    return f2d(lw(ea));
}
static float scale_of(u32 s) { return ldexpf(1.0f, (s32)(s << 26) >> 26); }
void psq_l_quant(u32 ea, PS& d, u32 one, u32 g) {
    u32 type = g >> 16 & 7, size;
    double k = 1.0 / scale_of(g >> 24 & 63);
    d.a = load_q(ea, type, size) * k;
    d.b = one ? 1.0 : load_q(ea + size, type, size) * k;
}
void psq_st_quant(u32 ea, const PS& s, u32 one, u32 g) {
    double k = scale_of(g >> 8 & 63);
    for (int i = 0; i < (one ? 1 : 2); i++) {
        double v = (i ? s.b : s.a) * k;
        if (v != v) v = 0;
#define CLAMP(lo, hi) (s32)(v < lo ? lo : v > hi ? hi : v)
        switch (g & 7) {
        case 4: sb(ea++, (u32)CLAMP(0.0, 255.0)); break;
        case 5: sh(ea, (u32)CLAMP(0.0, 65535.0)); ea += 2; break;
        case 6: sb(ea++, (u32)CLAMP(-128.0, 127.0)); break;
        case 7: sh(ea, (u32)CLAMP(-32768.0, 32767.0)); ea += 2; break;
        default: sw(ea, d2f(i ? s.b : s.a)); ea += 4;
        }
    }
}

// ---------------------------------------------------------------- FPU ownership
// The guest OS switches FPU state lazily through the "FP unavailable" exception. Translated code
// never raises it, so the switch is done here whenever the current context changes.
enum { CUR_CTX = 0x800000D4, FPU_CTX = 0x800000D8 };
static void fpu_save(Ctx* c, u32 ctx) {
    for (int i = 0; i < 32; i++) {
        sdn(ctx + 0x90 + i * 8, bits(c->f[i].a));
        sdn(ctx + 0x1C8 + i * 8, bits(c->f[i].b));
    }
    swn(ctx + 0x194, c->fpscr);
    shn(ctx + 0x1A2, lhzn(ctx + 0x1A2) | 1);
}
static void fpu_load(Ctx* c, u32 ctx) {
    if (!(lhzn(ctx + 0x1A2) & 1)) return;
    for (int i = 0; i < 32; i++) {
        c->f[i].a = from_bits(ldn(ctx + 0x90 + i * 8));
        c->f[i].b = from_bits(ldn(ctx + 0x1C8 + i * 8));
    }
    c->fpscr = lwn(ctx + 0x194);
}

u32 rfi(Ctx* c) {
    u32 next = lwn(CUR_CTX), owner = lwn(FPU_CTX);
    if (next && (g_fpu_saved || owner != next)) {
        if (!g_fpu_saved && owner) fpu_save(c, owner);
        fpu_load(c, next);
        swn(FPU_CTX, next);
        g_fpu_saved = false;
    }
    set_msr(c, c->srr1);
    return c->srr0 | 0x80000000;  // real-mode code runs at its cached address
}

void set_msr(Ctx* c, u32 v) {
    c->msr = v;
    if (v & 0x8000 && irq_pending()) c->budget = 0;
}

static u32 deliver(Ctx* c, u32 exc, u32 pc) {
    u32 handler = lwn(0x80003000 + exc * 4), ctx = lwn(CUR_CTX);
    if (!handler || !ctx) return pc;
    swn(ctx + 0xC, c->r[3]);
    swn(ctx + 0x10, c->r[4]);
    swn(ctx + 0x14, c->r[5]);
    shn(ctx + 0x1A2, lhzn(ctx + 0x1A2) | 2);
    swn(ctx + 0x80, getcr(c));
    swn(ctx + 0x84, c->lr);
    swn(ctx + 0x88, c->ctr);
    swn(ctx + 0x8C, mfspr(c, 1));
    swn(ctx + 0x198, pc);
    swn(ctx + 0x19C, c->msr);
    u32 owner = lwn(FPU_CTX);
    if (!g_fpu_saved) {
        if (!owner) swn(FPU_CTX, owner = ctx);
        fpu_save(c, owner);
        g_fpu_saved = true;
    }
    c->srr0 = pc;
    c->srr1 = c->msr;
    c->msr = c->msr & ~0x0000EF32u | 0x30;
    c->r[3] = exc;
    c->r[4] = ctx;
    return handler;
}

// ---------------------------------------------------------------- dispatcher
u32 call(Ctx* c, u32 pc) {
    u32 i = (pc - TEXT_LO) >> 2;
    if (i < (TEXT_HI - TEXT_LO) >> 2 && g_table[i]) return g_table[i](c, pc);
    return bad_entry(c, pc);
}
u32 bad_entry(Ctx*, u32 pc) { die("jump to %08X, which is not a known code entry", pc); }
u32 bad_insn(Ctx*, u32 pc, u32 w) { die("untranslated instruction %08X at %08X", w, pc); }

static const u32 OS_IDLE = 0x8037ED50;  // SelectThread's wait loop
static u32 poll(Ctx* c, u32 pc) {
    hw_tick();
    static const double every = getenv("DC_STATE") ? atof(getenv("DC_STATE")) : 0;  // debugging aid: where is the game now?
    static double next = every;
    if (every > 0 && now_seconds() >= next) {
        next += every;
        char why[64];
        sprintf(why, "state at %.1f s: pc %08X", now_seconds(), pc);
        dump_guest(why);
    }
    static const char* poke = getenv("DC_POKE");  // DC_POKE=hexaddr=hexvalue: holds one guest word at a value
    if (poke) swn(strtoul(poke, 0, 16), strtoul(strchr(poke, '=') + 1, 0, 16));
    static const char* rams = getenv("DC_RAMS");  // DC_RAMS=second,...: writes MEM1 and MEM2 to ram_<second>.bin at those guest times
    if (rams && now_seconds() >= atof(rams)) {
        char name[64];
        sprintf(name, "ram_%g.bin", atof(rams));
        if (FILE* f = fopen(name, "wb")) { fwrite(MEM + 0x80000000u, 1, 24 << 20, f); fwrite(MEM + 0x90000000u, 1, 64 << 20, f); fclose(f); }
        rams = strchr(rams, ',') ? strchr(rams, ',') + 1 : 0;
    }
    static const char* peek = getenv("DC_PEEK");  // DC_PEEK=hexaddr,...: prints those guest words, as hex and float, twice a second
    static double peek_at;
    if (peek && now_seconds() >= peek_at) {
        peek_at = now_seconds() + 0.5;
        logf("peek %.2f:", now_seconds());
        for (const char* p = peek; p; p = strchr(p, ',') ? strchr(p, ',') + 1 : 0) {
            u32 v = lwn(strtoul(p, 0, 16));
            float f;
            memcpy(&f, &v, 4);
            logf("  %08X %g", v, f);
        }
        logf("\n");
    }
    if (c->msr & 0x8000) {
        if (irq_pending()) return deliver(c, 4, pc);
        if (g_dec_armed && (s64)(timebase() - g_dec_at) >= 0) {
            g_dec_armed = false;
            return deliver(c, 8, pc);
        }
        if (pc == OS_IDLE && (g_speed == 1 || ticks() > g_fast_until)) hw_idle();  // no guest thread can run until the next interrupt
    }
    return pc;
}

static DWORD WINAPI cpu_thread(void*) {
    Ctx* c = g_cpu;
    _mm_setcsr(_mm_getcsr() | 0x8040);  // flush denormals, as the game sets FPSCR[NI]
    u32 pc = g_entry;
    if (getenv("DC_WATCH")) { g_watch = strtoul(getenv("DC_WATCH"), 0, 16); watch_start(); }
    for (;;) {
        if (--c->budget < 0) {
            c->budget = BUDGET;
            pc = poll(c, pc);
        }
        pc = call(c, pc);
    }
}

// DC_PROF=t samples the CPU thread from guest second t on and keeps profile.txt (code offset, hits) up to date.
static DWORD WINAPI profiler(void* thread) {
    static std::unordered_map<u64, u32> hits;
    double from = atof(getenv("DC_PROF"));
    for (u32 n = 1;; n++) {
        Sleep(1);
        if (now_seconds() < from) continue;
        CONTEXT x = {};
        x.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(thread) == (DWORD)-1) return 0;
        bool ok = GetThreadContext(thread, &x);
        ResumeThread(thread);
        if (ok) hits[x.Rip - (u64)GetModuleHandleA(0)]++;
        if (n % 4000) continue;
        if (FILE* f = fopen("profile.txt", "w")) {
            for (auto& h : hits) {
                HMODULE m = 0;
                char name[MAX_PATH] = "?";
                u64 at = h.first + (u64)GetModuleHandleA(0);
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m);
                if (m) GetModuleFileNameA(m, name, MAX_PATH);
                fprintf(f, "%llX %u %s\n", h.first, h.second, strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name);
            }
            fclose(f);
        }
    }
}

// ---------------------------------------------------------------- boot
static std::vector<u8> read_file(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path.c_str()); exit(1); }
    _fseeki64(f, 0, SEEK_END);
    std::vector<u8> v((size_t)_ftelli64(f));
    rewind(f);
    size_t n = fread(v.data(), 1, v.size(), f);
    fclose(f);
    if (n != v.size()) { fprintf(stderr, "short read: %s\n", path.c_str()); exit(1); }
    return v;
}

static void map_memory() {
    HANDLE h = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0, 0x05810000, 0);
    struct { u32 guest, off, size; } views[] = {
        {0x00000000, 0, 0x01800000}, {0x80000000, 0, 0x01800000}, {0xC0000000, 0, 0x01800000},
        {0x10000000, 0x01800000, 0x04000000}, {0x90000000, 0x01800000, 0x04000000},
        {0xD0000000, 0x01800000, 0x04000000}, {0xE0000000, 0x05800000, 0x00010000},
    };
    for (auto& v : views)
        if (!MapViewOfFileEx(h, FILE_MAP_ALL_ACCESS, 0, v.off, v.size, MEM + v.guest)) {
            fprintf(stderr, "cannot map guest memory at %08X (error %lu)\n", v.guest, GetLastError());
            exit(1);
        }
}

static void boot() {
    std::vector<u8> dol = read_file(g_data_dir + "/sys/main.dol");
    auto be = [](const std::vector<u8>& v, size_t o) { return _byteswap_ulong(*(const u32*)&v.at(o)); };
    for (int i = 0; i < 18; i++) {
        u32 off = be(dol, i * 4), addr = be(dol, 0x48 + i * 4), size = be(dol, 0x90 + i * 4);
        if (!size) continue;
        if ((u64)off + size > dol.size() || !guest_range_ok(addr, size)) die("bad DOL section %d", i);
        memcpy(gptr(addr), &dol[off], size);
    }
    std::vector<u8> hdr = read_file(g_data_dir + "/sys/boot.bin"), bi2 = read_file(g_data_dir + "/sys/bi2.bin"),
                    fst = read_file(g_data_dir + "/sys/fst.bin");
    u32 fst_at = (0x81800000 - (u32)fst.size()) & ~31u, bi2_at = fst_at - 0x2000;
    memcpy(gptr(fst_at), fst.data(), fst.size());
    memcpy(gptr(bi2_at), bi2.data(), 0x2000);
    memcpy(gptr(0), hdr.data(), 0x20);
    // What the disc loader leaves in low memory for the SDK. The MEM2 layout is the one of IOS55, which the disc asks for.
    static const u32 low[][2] = {
        {0x20, 0x0D15EA5E}, {0x24, 1}, {0x28, 0x01800000}, {0x2C, 0x23}, {0xF0, 0x01800000},
        {0xF8, 243000000}, {0xFC, 729000000},
        {0x3100, 0x01800000}, {0x3104, 0x01800000}, {0x3108, 0x81800000}, {0x310C, 0},
        {0x3118, 0x04000000}, {0x311C, 0x04000000}, {0x3120, 0x93600000}, {0x3124, 0x90000800},
        {0x3128, 0x935E0000}, {0x3130, 0x935E0000}, {0x3134, 0x93600000}, {0x3138, 0x11},
        {0x3140, 0x0037161F}, {0x3144, 0x00030110}, {0x3148, 0x93600000}, {0x314C, 0x93620000},
        {0x3158, 0xFF16}, {0x3184, 0x80000000}, {0x3188, 0x0037161F},
    };
    for (auto& e : low) swn(0x80000000 + e[0], e[1]);
    swn(0x80000034, bi2_at);
    swn(0x80003110, bi2_at);
    swn(0x80000038, fst_at);
    swn(0x8000003C, (u32)fst.size());
    swn(0x800000F4, bi2_at);
    memcpy(gptr(0x3180), hdr.data(), 4);
    for (u32 i = 0; i < g_func_count; i++)
        for (u32 a = g_funcs[i].start; a < g_funcs[i].end; a += 4) g_table[(a - TEXT_LO) >> 2] = g_funcs[i].fn;
    g_cpu->msr = 0x2032;
}

int main(int argc, char** argv) {
    LARGE_INTEGER hz;
    QueryPerformanceFrequency(&hz);
    g_qpc_hz = (u64)hz.QuadPart;
    g_qpc0 = qpc();
    if (const char* s = getenv("DC_SPEED")) {
        g_speed = atoi(s) > 0 ? atoi(s) : 1;
        if (strchr(s, ':')) g_fast_until = (u64)(atof(strchr(s, ':') + 1) * g_qpc_hz);
    }
    char exe[MAX_PATH * 4];
    GetModuleFileNameA(0, exe, sizeof exe);
    std::string root = exe;
    root.resize(root.find_last_of("\\/"));
    g_root = root;
    settings_load();
    hd_init(root + "\\textures");
    g_data_dir = argc > 1 ? argv[1] : root + "/game/DATA";
    g_nand_dir = getenv("DC_NAND") ? getenv("DC_NAND") : g_data_dir + "/../nand";
    AddVectoredExceptionHandler(1, on_fault);
    SetUnhandledExceptionFilter(on_unhandled);
    map_memory();
    boot();
    patches_load();
    ios_init();
    if (!window_init() || !gx_init()) return 1;
    timeBeginPeriod(1);
    // guest calls nest on the host stack, so give it plenty
    HANDLE t = CreateThread(0, 256 << 20, cpu_thread, 0, STACK_SIZE_PARAM_IS_A_RESERVATION, 0);
    if (!t) return 1;
    if (getenv("DC_PROF")) CreateThread(0, 0, profiler, t, 0, 0);
    window_pump();
    return 0;
}
