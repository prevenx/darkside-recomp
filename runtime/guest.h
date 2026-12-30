// Guest CPU state and the inline helpers used by the generated code.
#pragma once
#include <immintrin.h>
#include <intrin.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

struct alignas(16) PS { double a, b; };  // paired single: ps0 (also the plain FPR), ps1

struct Ctx {
    u32 r[32];
    PS f[32];
    u32 cr[8];  // one field each: LT 8, GT 4, EQ 2, SO 1
    u32 lr, ctr, ca, so, ov, msr, fpscr;
    s32 budget;  // loop iterations left before the dispatcher polls the hardware
    u32 gqr[8];
    u32 srr0, srr1;
    u32 sr[16];
    u32 spr[1024];
};

typedef u32 (*GuestFn)(Ctx*, u32);
struct FuncRange { u32 start, end; GuestFn fn; };
extern const FuncRange g_funcs[];
extern const u32 g_func_count, g_entry;

// Guest address X lives at host address MEM + X; MEM1/MEM2 are mapped at every guest mirror.
#define MEM ((u8*)0x200000000ull)
#define INL static __forceinline

u32 call(Ctx* c, u32 pc);
u32 bad_entry(Ctx* c, u32 pc);
u32 bad_insn(Ctx* c, u32 pc, u32 w);
u32 rfi(Ctx* c);
void set_msr(Ctx* c, u32 v);
u32 mfspr(Ctx* c, u32 n);
void mtspr(Ctx* c, u32 n, u32 v);
u32 tbl();
u32 tbu();
u32 mmio_read(u32 ea, u32 size);
void mmio_write(u32 ea, u32 v, u32 size);

INL bool is_mmio(u32 ea) { return (ea >> 26) == 0x33; }  // 0xCC000000-0xCFFFFFFF

// --- memory. The "n" versions are for addresses that cannot be hardware registers.
INL u32 lwn(u32 ea) { return _byteswap_ulong(*(u32*)(MEM + ea)); }
INL u32 lhzn(u32 ea) { return _byteswap_ushort(*(u16*)(MEM + ea)); }
INL u32 lhan(u32 ea) { return (u32)(s32)(s16)lhzn(ea); }
INL u32 lbzn(u32 ea) { return MEM[ea]; }
INL void swn(u32 ea, u32 v) { *(u32*)(MEM + ea) = _byteswap_ulong(v); }
INL void shn(u32 ea, u32 v) { *(u16*)(MEM + ea) = _byteswap_ushort((u16)v); }
INL void sbn(u32 ea, u32 v) { MEM[ea] = (u8)v; }
INL u64 ldn(u32 ea) { return _byteswap_uint64(*(u64*)(MEM + ea)); }
INL void sdn(u32 ea, u64 v) { *(u64*)(MEM + ea) = _byteswap_uint64(v); }
INL u32 lw(u32 ea) { return is_mmio(ea) ? mmio_read(ea, 4) : lwn(ea); }
INL u32 lhz(u32 ea) { return is_mmio(ea) ? mmio_read(ea, 2) : lhzn(ea); }
INL u32 lha(u32 ea) { return (u32)(s32)(s16)lhz(ea); }
INL u32 lbz(u32 ea) { return is_mmio(ea) ? mmio_read(ea, 1) : lbzn(ea); }
INL void sw(u32 ea, u32 v) { if (is_mmio(ea)) mmio_write(ea, v, 4); else swn(ea, v); }
INL void sh(u32 ea, u32 v) { if (is_mmio(ea)) mmio_write(ea, v & 0xFFFF, 2); else shn(ea, v); }
INL void sb(u32 ea, u32 v) { if (is_mmio(ea)) mmio_write(ea, v & 0xFF, 1); else sbn(ea, v); }
INL u32 lwbr(u32 ea) { return _byteswap_ulong(lw(ea)); }
INL u32 lhbr(u32 ea) { return _byteswap_ushort((u16)lhz(ea)); }
INL void swbr(u32 ea, u32 v) { sw(ea, _byteswap_ulong(v)); }
INL void shbr(u32 ea, u32 v) { sh(ea, _byteswap_ushort((u16)v)); }
INL void dcbz(u32 ea) { memset(MEM + (ea & ~31u), 0, 32); }

// --- integer
INL u32 cmps(Ctx* c, u32 a, u32 b) { return ((s32)a < (s32)b ? 8 : a == b ? 2 : 4) | c->so; }
INL u32 cmpu(Ctx* c, u32 a, u32 b) { return (a < b ? 8 : a == b ? 2 : 4) | c->so; }
INL void rc0(Ctx* c, u32 v) { c->cr[0] = cmps(c, v, 0); }
INL u32 addc(Ctx* c, u32 a, u32 b, u32 ca) {
    u64 t = (u64)a + b + ca;
    c->ca = (u32)(t >> 32);
    return (u32)t;
}
INL u32 divwu(u32 a, u32 b) { return b ? a / b : 0; }
INL u32 divw(u32 a, u32 b) {
    if (!b || (a == 0x80000000u && b == 0xFFFFFFFFu)) return (s32)a < 0 ? 0xFFFFFFFFu : 0;
    return (u32)((s32)a / (s32)b);
}
INL u32 shl(u32 v, u32 n) { return n & 32 ? 0 : v << (n & 31); }
INL u32 shr(u32 v, u32 n) { return n & 32 ? 0 : v >> (n & 31); }
INL u32 sraw(Ctx* c, u32 v, u32 n) {
    n &= 63;
    if (n > 31) { c->ca = v >> 31; return (u32)((s32)v >> 31); }
    c->ca = (s32)v < 0 && (v & ((1u << n) - 1));
    return (u32)((s32)v >> n);
}
INL u32 crbit(Ctx* c, u32 n) { return c->cr[n >> 2] >> (3 - (n & 3)) & 1; }
INL void crset(Ctx* c, u32 n, u32 v) {
    u32 m = 8 >> (n & 3);
    c->cr[n >> 2] = (c->cr[n >> 2] & ~m) | (v ? m : 0);
}
INL u32 getcr(Ctx* c) {
    u32 v = 0;
    for (int i = 0; i < 8; i++) v = v << 4 | c->cr[i];
    return v;
}
INL void setcr(Ctx* c, u32 v, u32 mask) {
    for (int i = 0; i < 8; i++)
        if (mask & (0x80 >> i)) c->cr[i] = v >> (28 - i * 4) & 15;
}

// --- floating point
INL u64 bits(double d) { return (u64)_mm_cvtsi128_si64(_mm_castpd_si128(_mm_set_sd(d))); }
INL double from_bits(u64 v) { return _mm_cvtsd_f64(_mm_castsi128_pd(_mm_cvtsi64_si128((s64)v))); }
INL void sets(PS& d, double v) { d.a = d.b = (double)(float)v; }
INL double fmadd(double a, double c, double b) {
    return _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(a), _mm_set_sd(c), _mm_set_sd(b)));
}
INL double rsqrte(double v) { return 1.0 / _mm_cvtsd_f64(_mm_sqrt_pd(_mm_set1_pd(v))); }
INL u32 fcmp(double a, double b) { return a < b ? 8 : a > b ? 4 : a == b ? 2 : 1; }

// Single <-> double moves must be bit exact even for NaNs and denormals: the SDK copies integers
// through FPRs, and the host runs with denormals flushed.
INL double f2d(u32 v) {
    if (((v >> 23) + 1 & 0xFF) > 1) return (double)_mm_cvtss_f32(_mm_castsi128_ps(_mm_cvtsi32_si128((int)v)));
    u64 s = (u64)(v & 0x80000000u) << 32, m = v & 0x7FFFFF;
    if ((v >> 23 & 0xFF) == 0xFF) return from_bits(s | 0x7FF0000000000000ull | m << 29);
    if (!m) return from_bits(s);
    int z = (int)_lzcnt_u32((u32)m) - 8;
    return from_bits(s | (u64)(897 - z) << 52 | (m << (z + 29) & 0xFFFFFFFFFFFFFull));
}
INL u32 d2f(double d) {
    u64 v = bits(d);
    u32 e = (u32)(v >> 52) & 0x7FF;
    if (e > 896 && e < 0x7FF) return (u32)_mm_cvtsi128_si32(_mm_castps_si128(_mm_cvtpd_ps(_mm_set_sd(d))));
    u32 s = (u32)(v >> 32) & 0x80000000u;
    if (e == 0x7FF) return s | 0x7F800000u | (u32)(v >> 29 & 0x7FFFFF);
    if (e < 874) return s;
    return s | (u32)((v & 0xFFFFFFFFFFFFFull | 0x10000000000000ull) >> (926 - e));
}
INL void lfs(u32 ea, PS& d) { d.a = d.b = f2d(lw(ea)); }
INL void stfs(u32 ea, const PS& s) { sw(ea, d2f(s.a)); }
INL void lfd(u32 ea, PS& d) { d.a = from_bits(ldn(ea)); }
INL void stfd(u32 ea, const PS& s) {
    u64 v = bits(s.a);
    if (is_mmio(ea)) { mmio_write(ea, (u32)(v >> 32), 4); mmio_write(ea + 4, (u32)v, 4); }
    else sdn(ea, v);
}
INL void stfiwx(u32 ea, const PS& s) { sw(ea, (u32)bits(s.a)); }
INL void fctiw(PS& d, double v, int trunc) {
    s32 r;
    if (v != v) r = (s32)0x80000000;
    else if (v >= 2147483647.0) r = 0x7FFFFFFF;
    else if (v <= -2147483648.0) r = (s32)0x80000000;
    else r = trunc ? _mm_cvttsd_si32(_mm_set_sd(v)) : _mm_cvtsd_si32(_mm_set_sd(v));
    d.a = from_bits(0xFFF8000000000000ull | (u32)r);
}
INL void mffs(Ctx* c, PS& d) { d.a = from_bits(0xFFF8000000000000ull | c->fpscr); }
INL void mtfsf(Ctx* c, u32 fm, const PS& b) {
    u32 m = 0;
    for (int i = 0; i < 8; i++) if (fm & (0x80 >> i)) m |= 0xF0000000u >> (i * 4);
    c->fpscr = (c->fpscr & ~m) | ((u32)bits(b.a) & m);
}
INL void mtfsb(Ctx* c, u32 n, int v) {
    u32 m = 0x80000000u >> n;
    c->fpscr = v ? c->fpscr | m : c->fpscr & ~m;
}

// --- paired singles
INL __m128d P(const PS& s) { return _mm_load_pd(&s.a); }
INL void setp(PS& d, __m128d v) { _mm_store_pd(&d.a, _mm_cvtps_pd(_mm_cvtpd_ps(v))); }  // round to single
INL void movp(PS& d, __m128d v) { _mm_store_pd(&d.a, v); }
INL __m128d both(double v) { return _mm_set1_pd(v); }
INL __m128d negp(__m128d v) { return _mm_xor_pd(v, _mm_set1_pd(-0.0)); }
INL void ps_add(PS& d, const PS& a, const PS& b, const PS&) { setp(d, _mm_add_pd(P(a), P(b))); }
INL void ps_sub(PS& d, const PS& a, const PS& b, const PS&) { setp(d, _mm_sub_pd(P(a), P(b))); }
INL void ps_div(PS& d, const PS& a, const PS& b, const PS&) { setp(d, _mm_div_pd(P(a), P(b))); }
INL void ps_mul(PS& d, const PS& a, const PS&, const PS& m) { setp(d, _mm_mul_pd(P(a), P(m))); }
INL void ps_muls0(PS& d, const PS& a, const PS&, const PS& m) { setp(d, _mm_mul_pd(P(a), both(m.a))); }
INL void ps_muls1(PS& d, const PS& a, const PS&, const PS& m) { setp(d, _mm_mul_pd(P(a), both(m.b))); }
INL void ps_madd(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_fmadd_pd(P(a), P(m), P(b))); }
INL void ps_msub(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_fmsub_pd(P(a), P(m), P(b))); }
INL void ps_nmadd(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, negp(_mm_fmadd_pd(P(a), P(m), P(b)))); }
INL void ps_nmsub(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, negp(_mm_fmsub_pd(P(a), P(m), P(b)))); }
INL void ps_madds0(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_fmadd_pd(P(a), both(m.a), P(b))); }
INL void ps_madds1(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_fmadd_pd(P(a), both(m.b), P(b))); }
INL void ps_sum0(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_set_pd(m.b, a.a + b.b)); }
INL void ps_sum1(PS& d, const PS& a, const PS& b, const PS& m) { setp(d, _mm_set_pd(a.a + b.b, m.a)); }
INL void ps_res(PS& d, const PS&, const PS& b, const PS&) { setp(d, _mm_div_pd(both(1.0), P(b))); }
INL void ps_rsqrte(PS& d, const PS&, const PS& b, const PS&) { setp(d, _mm_div_pd(both(1.0), _mm_sqrt_pd(P(b)))); }
INL void ps_sel(PS& d, const PS& a, const PS& b, const PS& m) {
    movp(d, _mm_blendv_pd(P(b), P(m), _mm_cmpge_pd(P(a), _mm_setzero_pd())));
}
INL void ps_neg(PS& d, const PS&, const PS& b) { movp(d, negp(P(b))); }
INL void ps_mr(PS& d, const PS&, const PS& b) { movp(d, P(b)); }
INL void ps_abs(PS& d, const PS&, const PS& b) { movp(d, _mm_andnot_pd(_mm_set1_pd(-0.0), P(b))); }
INL void ps_nabs(PS& d, const PS&, const PS& b) { movp(d, _mm_or_pd(_mm_set1_pd(-0.0), P(b))); }
INL void ps_merge00(PS& d, const PS& a, const PS& b) { movp(d, _mm_set_pd(b.a, a.a)); }
INL void ps_merge01(PS& d, const PS& a, const PS& b) { movp(d, _mm_set_pd(b.b, a.a)); }
INL void ps_merge10(PS& d, const PS& a, const PS& b) { movp(d, _mm_set_pd(b.a, a.b)); }
INL void ps_merge11(PS& d, const PS& a, const PS& b) { movp(d, _mm_set_pd(b.b, a.b)); }

void psq_l_quant(u32 ea, PS& d, u32 one, u32 gqr);
void psq_st_quant(u32 ea, const PS& s, u32 one, u32 gqr);
INL void psq_l(Ctx* c, u32 ea, PS& d, u32 one, u32 q) {
    u32 g = c->gqr[q];
    if (g & 0x70000) return psq_l_quant(ea, d, one, g);
    d.a = f2d(lw(ea));
    d.b = one ? 1.0 : f2d(lw(ea + 4));
}
INL void psq_st(Ctx* c, u32 ea, const PS& s, u32 one, u32 q) {
    u32 g = c->gqr[q];
    if (g & 7) return psq_st_quant(ea, s, one, g);
    sw(ea, d2f(s.a));
    if (!one) sw(ea + 4, d2f(s.b));
}
