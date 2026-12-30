// The translator (PowerPC of the game's main.dol -> C++) as part of the launcher. Same output, byte for byte, as tools/recomp.py,
// which explains the method; tools/dev/check_launcher.sh compares the two.
#include "launcher.h"
#include <algorithm>
#include <map>
#include <set>
#include <thread>
#include <unordered_set>

typedef std::string S;
static const int SHARDS = 192;

static S fmt(const char* f, ...) {
    char b[512];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return b;
}
static u32 be(const u8* p) { return p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u32 sx(u32 v, int bits) { return v >> (bits - 1) & 1 ? v - (1u << bits) : v; }

struct Dol {
    struct Part { u32 addr; const u8* p; u32 size; };
    std::vector<Part> text, data;
    std::vector<u32> order;  // instruction addresses in the order of the file
    std::vector<u32> word;   // by (address - lo) / 4
    std::vector<bool> is;
    u32 entry, lo = ~0u, hi = 0;
    bool has(u32 a) const { return a >= lo && a < hi && !(a & 3) && is[(a - lo) / 4]; }
    u32 at(u32 a) const { return word[(a - lo) / 4]; }
    explicit Dol(const Bytes& d) {
        if (d.size() < 0x100) throw Fail("main.dol is too short");
        for (int i = 0; i < 18; i++) {
            u32 off = be(&d[i * 4]), addr = be(&d[0x48 + i * 4]), size = be(&d[0x90 + i * 4]);
            if (!size) continue;
            if ((u64)off + size > d.size() || size > 0x4000000 || (addr & 3)) throw Fail("main.dol is damaged");
            (i < 7 ? text : data).push_back({addr, &d[off], size});
            if (i < 7) { lo = std::min(lo, addr); hi = std::max(hi, addr + (size & ~3u)); }
        }
        if (text.empty() || hi - lo > 0x4000000) throw Fail("main.dol is damaged");
        entry = be(&d[0xE0]);
        word.resize((hi - lo) / 4);
        is.resize(word.size());
        for (Part& t : text) for (u32 i = 0; i + 4 <= t.size; i += 4) { u32 k = (t.addr + i - lo) / 4; word[k] = be(t.p + i); is[k] = true; order.push_back(t.addr + i); }
    }
};

struct Branch { bool is, call, always; u32 to; };
static Branch branch(u32 a, u32 w) {
    u32 op = w >> 26, t;
    bool cond = false;
    if (op == 18) t = sx(w & 0x3FFFFFC, 26);
    else if (op == 16) { t = sx(w & 0xFFFC, 16); cond = (w >> 21 & 0x14) != 0x14; }
    else return {};
    return {true, (w & 1) != 0, !cond, w & 2 ? t : a + t};
}
static bool ends_flow(u32 w) {
    u32 op = w >> 26, x = w >> 1 & 0x3FF;
    if (op == 19 && (x == 16 || x == 528) && !(w & 1)) return (w >> 21 & 0x14) == 0x14;
    return (op == 18 && !(w & 1)) || w == 0x4C000064;
}

// ---- one instruction ----
typedef std::map<int, const char*> Table;
static const char* in(const Table& t, int k) { auto i = t.find(k); return i == t.end() ? 0 : i->second; }
static const Table LOAD = {{32, "lw"}, {34, "lbz"}, {40, "lhz"}, {42, "lha"}}, STORE = {{36, "sw"}, {38, "sb"}, {44, "sh"}},
    XLOAD = {{23, "lw"}, {87, "lbz"}, {279, "lhz"}, {343, "lha"}, {534, "lwbr"}, {790, "lhbr"}}, XSTORE = {{151, "sw"}, {215, "sb"}, {407, "sh"}, {662, "swbr"}, {918, "shbr"}},
    XLOADU = {{55, "lw"}, {119, "lbz"}, {311, "lhz"}, {375, "lha"}}, XSTOREU = {{183, "sw"}, {247, "sb"}, {439, "sh"}},
    ALU = {{266, "{a} + {b}"}, {40, "{b} - {a}"}, {235, "(u32)((s32){a} * (s32){b})"}, {75, "(u32)(((s64)(s32){a} * (s32){b}) >> 32)"}, {11, "(u32)(((u64){a} * {b}) >> 32)"},
           {104, "0u - {a}"}, {459, "divwu({a}, {b})"}, {491, "divw({a}, {b})"}, {10, "addc(c, {a}, {b}, 0)"}, {138, "addc(c, {a}, {b}, c->ca)"}, {202, "addc(c, {a}, 0, c->ca)"},
           {234, "addc(c, {a}, 0xFFFFFFFFu, c->ca)"}, {8, "addc(c, ~{a}, {b}, 1)"}, {136, "addc(c, ~{a}, {b}, c->ca)"}, {200, "addc(c, ~{a}, 0, c->ca)"}, {232, "addc(c, ~{a}, 0xFFFFFFFFu, c->ca)"}},
    LOGIC = {{28, "{s} & {b}"}, {60, "{s} & ~{b}"}, {124, "~({s} | {b})"}, {284, "~({s} ^ {b})"}, {316, "{s} ^ {b}"}, {412, "{s} | ~{b}"}, {444, "{s} | {b}"}, {476, "~({s} & {b})"},
             {24, "shl({s}, {b})"}, {536, "shr({s}, {b})"}, {792, "sraw(c, {s}, {b})"}, {26, "(u32)_lzcnt_u32({s})"}, {922, "(u32)(s32)(s16){s}"}, {954, "(u32)(s32)(s8){s}"}},
    CRL = {{33, "!({a} | {b})"}, {129, "{a} & !{b}"}, {193, "{a} ^ {b}"}, {225, "!({a} & {b})"}, {257, "{a} & {b}"}, {289, "!({a} ^ {b})"}, {417, "{a} | !{b}"}, {449, "{a} | {b}"}},
    FARITH = {{18, "{a} / {b}"}, {20, "{a} - {b}"}, {21, "{a} + {b}"}, {25, "{a} * {c}"}, {28, "fmadd({a}, {c}, -{b})"}, {29, "fmadd({a}, {c}, {b})"}, {30, "-fmadd({a}, {c}, -{b})"}, {31, "-fmadd({a}, {c}, {b})"}},
    PS5 = {{10, "ps_sum0"}, {11, "ps_sum1"}, {12, "ps_muls0"}, {13, "ps_muls1"}, {14, "ps_madds0"}, {15, "ps_madds1"}, {18, "ps_div"}, {20, "ps_sub"}, {21, "ps_add"}, {23, "ps_sel"}, {24, "ps_res"},
           {25, "ps_mul"}, {26, "ps_rsqrte"}, {28, "ps_msub"}, {29, "ps_madd"}, {30, "ps_nmsub"}, {31, "ps_nmadd"}},
    PS10 = {{40, "ps_neg"}, {72, "ps_mr"}, {136, "ps_nabs"}, {264, "ps_abs"}, {528, "ps_merge00"}, {560, "ps_merge01"}, {592, "ps_merge10"}, {624, "ps_merge11"}};
static const std::set<u32> NOPS = {54, 86, 246, 278, 470, 598, 854, 982};
static const char* const FMEM[] = {"lfs", "lfd", "stfs", "stfd"};

static S fill(const char* t, const S& a, const S& b, const S& c = "") {  // {a} or {s}, {b}, {c}
    S o;
    for (; *t; t++) {
        if (*t == '{' && t[1] && t[2] == '}') { o += t[1] == 'b' ? b : t[1] == 'c' ? c : a; t += 2; }
        else o += *t;
    }
    return o;
}
static S R(u32 n) { return fmt("c->r[%u]", n); }
static S F(u32 n) { return fmt("c->f[%u]", n); }
static S hx(u32 v) { return fmt("0x%xu", v); }

static S simple(u32 w) {  // "" when it is not a known instruction
    u32 op = w >> 26, d = w >> 21 & 31, s = w >> 16 & 31, t = w >> 11 & 31, k = w >> 6 & 31, x = w >> 1 & 0x3FF, rc = w & 1, uimm = w & 0xFFFF;
    S simm = hx(sx(uimm, 16)), rd = R(d), rs = R(s), rt = R(t), fd = F(d);
    auto rec = [&](const S& r) { return rc ? " rc0(c, " + r + ");" : S(); };
    auto ea = [&](const S& off) { return s ? rs + " + " + off : off; };
    S n = s == 1 || s == 2 || s == 13 ? "n" : "", q;
    const char* o;
    switch (op) {
    case 7: return rd + " = " + rs + " * " + simm + ";";
    case 8: return rd + " = addc(c, ~" + rs + ", " + simm + ", 1);";
    case 10: return fmt("c->cr[%u] = cmpu(c, ", d >> 2) + rs + fmt(", %u);", uimm);
    case 11: return fmt("c->cr[%u] = cmps(c, ", d >> 2) + rs + ", " + simm + ");";
    case 12: return rd + " = addc(c, " + rs + ", " + simm + ", 0);";
    case 13: return rd + " = addc(c, " + rs + ", " + simm + ", 0); rc0(c, " + rd + ");";
    case 14: return rd + " = " + ea(simm) + ";";
    case 15: return rd + " = " + ea(hx(uimm << 16)) + ";";
    case 20: case 21: case 23: {
        S rot = op != 23 ? (t ? "_rotl(" + rd + fmt(", %u)", t) : rd) : "_rotl(" + rd + ", " + rt + " & 31)";
        u32 mb = k, me = w >> 1 & 31, m = (0xFFFFFFFFu >> mb) ^ (0x7FFFFFFFu >> me);
        if (mb > me) m = ~m;
        if (op == 20) return rs + " = (" + rs + " & " + hx(~m) + ") | (" + rot + " & " + hx(m) + ");" + rec(rs);
        return rs + " = " + rot + (m != 0xFFFFFFFF ? " & " + hx(m) : "") + ";" + rec(rs);
    }
    case 24: case 25: return w == 0x60000000 ? ";" : rs + " = " + rd + " | " + hx(uimm << 16 * (op & 1)) + ";";
    case 26: case 27: return rs + " = " + rd + " ^ " + hx(uimm << 16 * (op & 1)) + ";";
    case 28: case 29: return rs + " = " + rd + " & " + hx(uimm << 16 * (op & 1)) + "; rc0(c, " + rs + ");";
    case 46: return "{ u32 ea = " + ea(simm) + fmt("; for (int i = %u; i < 32; i++, ea += 4) c->r[i] = lwn(ea); }", d);
    case 47: return "{ u32 ea = " + ea(simm) + fmt("; for (int i = %u; i < 32; i++, ea += 4) swn(ea, c->r[i]); }", d);
    case 56: case 57: case 60: case 61:
        return "{ u32 ea = " + ea(hx(sx(w & 0xFFF, 12))) + "; " + (op < 60 ? "psq_l" : "psq_st") + "(c, ea, " + fd + fmt(", %u, %u);", w >> 15 & 1, w >> 12 & 7) + (op & 1 ? " " + rs + " = ea;" : "") + " }";
    case 19:
        if (x == 150) return ";";
        if (x == 0) return fmt("c->cr[%u] = c->cr[%u];", d >> 2, s >> 2);
        if ((o = in(CRL, x))) return fmt("crset(c, %u, ", d) + fill(o, fmt("crbit(c, %u)", s), fmt("crbit(c, %u)", t)) + ");";
        return "";
    }
    if ((o = in(LOAD, op))) return rd + " = " + o + n + "(" + ea(simm) + ");";
    if ((o = in(STORE, op))) return o + n + "(" + ea(simm) + ", " + rd + ");";
    if ((o = in(LOAD, op - 1))) return "{ u32 ea = " + ea(simm) + "; " + rd + " = " + o + n + "(ea); " + rs + " = ea; }";
    if ((o = in(STORE, op - 1))) return "{ u32 ea = " + ea(simm) + "; " + o + n + "(ea, " + rd + "); " + rs + " = ea; }";
    if (op >= 48 && op <= 55) return "{ u32 ea = " + ea(simm) + "; " + FMEM[(op - 48) >> 1] + "(ea, " + fd + ");" + (op & 1 ? " " + rs + " = ea;" : "") + " }";
    if (op == 31) {
        if (x == 0 || x == 32) return fmt("c->cr[%u] = %s(c, ", d >> 2, x ? "cmpu" : "cmps") + rs + ", " + rt + ");";
        if ((o = in(ALU, x))) return rd + " = " + fill(o, rs, rt) + ";" + rec(rd);
        if ((o = in(LOGIC, x))) return rs + " = " + fill(o, rd, rt) + ";" + rec(rs);
        if (x == 824) return rs + " = sraw(c, " + rd + fmt(", %u);", t) + rec(rs);
        S xe = ea(rt);
        if ((o = in(XLOAD, x))) return rd + " = " + o + "(" + xe + ");";
        if ((o = in(XSTORE, x))) return S(o) + "(" + xe + ", " + rd + ");";
        if ((o = in(XLOADU, x))) return "{ u32 ea = " + xe + "; " + rd + " = " + o + "(ea); " + rs + " = ea; }";
        if ((o = in(XSTOREU, x))) return "{ u32 ea = " + xe + "; " + o + "(ea, " + rd + "); " + rs + " = ea; }";
        if (x >= 535 && x <= 759 && (x - 535) % 32 == 0) return "{ u32 ea = " + xe + "; " + FMEM[(x - 535) >> 6] + "(ea, " + fd + ");" + (x & 32 ? " " + rs + " = ea;" : "") + " }";
        if (x == 983) return "stfiwx(" + xe + ", " + fd + ");";
        if (NOPS.count(x)) return ";";
        if (x == 1014) return "dcbz(" + xe + ");";
        if (x == 19) return rd + " = getcr(c);";
        if (x == 144) return "setcr(c, " + rd + fmt(", 0x%x);", w >> 12 & 0xFF);
        if (x == 83) return rd + " = c->msr;";
        if (x == 146) return "set_msr(c, " + rd + ");";
        if (x == 371) return rd + (s == 13 ? " = tbu();" : " = tbl();");
        if (x == 595) return rd + fmt(" = c->sr[%u];", s & 15);
        if (x == 210) return fmt("c->sr[%u] = ", s & 15) + rd + ";";
        u32 spr = s | t << 5;
        if (x == 339) return rd + " = " + (spr == 8 ? "c->lr" : spr == 9 ? "c->ctr" : fmt("mfspr(c, %u)", spr)) + ";";
        if (x == 467) return spr == 8 ? "c->lr = " + rd + ";" : spr == 9 ? "c->ctr = " + rd + ";" : fmt("mtspr(c, %u, ", spr) + rd + ");";
        return "";
    }
    S fs = F(s), ft = F(t), fk = F(k), A = fs + ".a", B = ft + ".a", C = fk + ".a";
    if (op == 4) {
        if (x == 1014) return "dcbz(" + ea(rt) + ");";
        u32 y = x & 63;
        if (y == 6 || y == 7 || y == 38 || y == 39)
            return "{ u32 ea = " + ea(rt) + "; " + (x & 1 ? "psq_st" : "psq_l") + "(c, ea, " + fd + fmt(", %u, %u);", w >> 10 & 1, w >> 7 & 7) + (x & 32 ? " " + rs + " = ea;" : "") + " }";
        if ((o = in(PS10, x))) return S(o) + "(" + fd + ", " + fs + ", " + ft + ");";
        if (x == 0 || x == 32) return fmt("c->cr[%u] = fcmp(", d >> 2) + A + ", " + B + ");";
        if (x == 64 || x == 96) return fmt("c->cr[%u] = fcmp(", d >> 2) + fs + ".b, " + ft + ".b);";
        if ((o = in(PS5, x & 31))) return S(o) + "(" + fd + ", " + fs + ", " + ft + ", " + fk + ");";
        return "";
    }
    if (op == 59 || op == 63) {
        u32 y = x & 31;
        auto dst = [&](const S& e) { return op == 59 ? "sets(" + fd + ", " + e + ");" : fd + ".a = " + e + ";"; };
        if ((o = in(FARITH, y))) return dst(fill(o, A, B, C));
        if (op == 59) return y == 24 ? dst("1.0 / " + B) : "";
        if (y == 23) return fd + ".a = " + A + " >= 0.0 ? " + C + " : " + B + ";";
        if (y == 26) return fd + ".a = rsqrte(" + B + ");";
        switch (x) {
        case 0: case 32: return fmt("c->cr[%u] = fcmp(", d >> 2) + A + ", " + B + ");";
        case 12: return "sets(" + fd + ", " + B + ");";
        case 14: case 15: return "fctiw(" + fd + ", " + B + fmt(", %u);", x & 1);
        case 40: return fd + ".a = -" + B + ";";
        case 72: return fd + ".a = " + B + ";";
        case 136: return fd + ".a = -fabs(" + B + ");";
        case 264: return fd + ".a = fabs(" + B + ");";
        case 583: return "mffs(c, " + fd + ");";
        case 711: return fmt("mtfsf(c, 0x%x, ", w >> 17 & 0xFF) + ft + ");";
        case 38: case 70: return fmt("mtfsb(c, %u, %d);", d, x == 38);
        }
    }
    return "";
}

// ---- functions ----
struct Program {
    const Dol& dol;
    std::vector<std::pair<u32, u32>> funcs;
    std::unordered_set<u32> entries, starts;
    std::map<u32, S> hooks;

    Program(const Dol& d, const S& hook_text) : dol(d) {
        analyze();
        for (auto& f : funcs) starts.insert(f.first);
        size_t p = 0;
        while (p < hook_text.size()) {
            size_t e = hook_text.find('\n', p);
            S line = hook_text.substr(p, e == S::npos ? e : e - p);
            p = e == S::npos ? hook_text.size() : e + 1;
            while (!line.empty() && isspace((u8)line.back())) line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            size_t sp = line.find(' ');
            u32 a = strtoul(line.c_str(), 0, 16);
            if (sp == S::npos || !starts.count(a)) throw Fail("hooks.txt does not match main.dol: " + line);
            hooks[a] = line.substr(line.find_first_not_of(' ', sp));
        }
    }

    void analyze() {
        std::unordered_set<u32> pointers, targets;
        for (auto& t : dol.text) starts.insert(t.addr);
        starts.insert(dol.entry);
        for (auto& s : dol.data) for (u32 i = 0; i + 4 <= s.size; i += 4) if (dol.has(be(s.p + i))) pointers.insert(be(s.p + i));
        u32 hi[32];
        bool set[32] = {};
        for (u32 a : dol.order) {
            u32 w = dol.at(a), op = w >> 26, d = w >> 21 & 31, s = w >> 16 & 31, x = w >> 1 & 0x3FF;
            Branch b = branch(a, w);
            if (b.is) {
                targets.insert(b.to);
                if (dol.has(b.to)) {
                    if (b.call) starts.insert(b.to);
                    if (b.call || b.to <= a) entries.insert(b.to);
                }
            }
            if ((op == 16 || op == 18 || (op == 19 && (x == 16 || x == 528))) && w & 1) entries.insert(a + 4);
            if (op == 17) entries.insert(a + 4);
            if (op == 15 && s == 0) { hi[d] = w << 16; set[d] = true; }
            else if (op == 14 && set[s]) { u32 v = hi[s] + sx(w & 0xFFFF, 16); if (dol.has(v)) pointers.insert(v); }
            else if (op == 24 && set[d] && dol.has(hi[d] | (w & 0xFFFF))) pointers.insert(hi[d] | (w & 0xFFFF));
            if (ends_flow(w)) memset(set, 0, sizeof set);
        }
        u32 prev = 0;
        for (u32 a : dol.order) {
            u32 w = dol.at(a);
            if (!w) continue;
            if (prev && ends_flow(prev) && !targets.count(a) && !simple(w).empty()) pointers.insert(a);
            prev = w;
        }
        entries.insert(pointers.begin(), pointers.end());
        std::vector<u32> addrs = dol.order, final;
        std::sort(addrs.begin(), addrs.end());
        u32 reach = 0;
        bool seen_bctr = false;
        for (u32 a : addrs) {
            u32 w = dol.at(a);
            if (starts.count(a) || (pointers.count(a) && reach < a && dol.has(a - 4) && (ends_flow(dol.at(a - 4)) || !dol.at(a - 4)) && (!seen_bctr || w >> 16 == 0x9421))) {
                final.push_back(a);
                reach = 0;
                seen_bctr = false;
            }
            Branch b = branch(a, w);
            if (b.is && !b.call) reach = std::max(reach, (s64)b.to - a < 0x8000 ? b.to : 0);
            if (w == 0x4E800420) seen_bctr = true;
        }
        for (size_t i = 0; i < final.size(); i++) {
            u32 end = i + 1 < final.size() ? final[i + 1] : addrs.back() + 4;
            while (!dol.has(end - 4)) {
                u32 best = 0;
                for (auto& t : dol.text) if (t.addr + t.size <= end) best = std::max(best, t.addr + t.size);
                if (best >= end || !best) throw Fail("main.dol cannot be analysed");
                end = best;
            }
            funcs.push_back({final[i], end});
        }
        auto index = [&](u32 a) { return std::upper_bound(final.begin(), final.end(), a) - final.begin(); };
        for (u32 a : dol.order) {
            Branch b = branch(a, dol.at(a));
            if (b.is && dol.has(b.to) && index(a) != index(b.to)) entries.insert(b.to);
        }
    }

    static S cond(u32 w) {
        u32 bo = w >> 21 & 31, bi = w >> 16 & 31;
        S o;
        if (!(bo & 4)) o = S("--c->ctr ") + (bo & 2 ? "==" : "!=") + " 0";
        if (!(bo & 16)) o += S(o.empty() ? "" : " && ") + (bo & 8 ? "" : "!") + fmt("(c->cr[%u] & %u)", bi >> 2, 8 >> (bi & 3));
        return o;
    }

    S insn(u32 a, u32 w, u32 start, u32 end) const {
        u32 op = w >> 26, x = w >> 1 & 0x3FF, link = w & 1;
        S nxt = hx(a + 4), body, test;
        if (op == 17) return "return " + nxt + ";";
        if (w == 0x4C000064) return "return rfi(c);";
        Branch b = branch(a, w);
        if (b.is) {
            u32 t = b.to;
            bool local = start <= t && t < end;
            if (link) {
                body = "c->lr = " + nxt + "; ";
                if (starts.count(t)) body += fmt("if ((pc = f_%08X(c, 0x%xu)) != ", t, t) + nxt + ") return pc;";
                else body += local ? fmt("goto L%08X;", t) : fmt("return 0x%xu;", t);
            } else if (local) body = (t <= a ? fmt("if (--c->budget < 0) return 0x%xu; ", t) : S()) + fmt("goto L%08X;", t);
            else body = fmt("return 0x%xu;", t);
            test = op == 16 ? cond(w) : "";
            return test.empty() ? body : "if (" + test + ") { " + body + " }";
        }
        if (op == 19 && (x == 16 || x == 528)) {
            S reg = x == 16 ? "c->lr" : "c->ctr";
            body = link ? "u32 t = " + reg + " & ~3u; c->lr = " + nxt + "; if ((pc = call(c, t)) != " + nxt + ") return pc;" : "return " + reg + " & ~3u;";
            test = cond(w);
            return test.empty() ? "{ " + body + " }" : "if (" + test + ") { " + body + " }";
        }
        S o = simple(w);
        return o.empty() ? fmt("return bad_insn(c, 0x%xu, 0x%xu);", a, w) : o;
    }

    void function(u32 start, u32 end, S& out) const {
        auto h = hooks.find(start);
        if (h != hooks.end()) {
            if (!h->second.compare(0, 7, "return ")) out += fmt("u32 f_%08X(Ctx* c, u32) { c->r[3] = %s; return c->lr & ~3u; }", start, h->second.c_str() + 7);
            else out += fmt("void %s(Ctx*);\nu32 f_%08X(Ctx* c, u32) { %s(c); return c->lr & ~3u; }", h->second.c_str(), start, h->second.c_str());
            return;
        }
        std::vector<bool> label((end - start) / 4);
        std::vector<u32> cases;
        for (u32 a = start; a < end; a += 4) if (a == start || entries.count(a)) { label[(a - start) / 4] = true; cases.push_back(a); }
        for (u32 a = start; a < end; a += 4) {
            if (!dol.has(a)) throw Fail("main.dol cannot be analysed");
            Branch b = branch(a, dol.at(a));
            if (b.is && start <= b.to && b.to < end) label[(b.to - start) / 4] = true;
        }
        out += fmt("u32 f_%08X(Ctx* c, u32 pc) {\n", start);
        if (cases.size() > 1) {
            out += "switch (pc) {\n";
            for (u32 a : cases) out += fmt("case 0x%xu: goto L%08X;\n", a, a);
            out += "default: return bad_entry(c, pc); }\n";
        }
        bool dead = false;
        for (u32 a = start; a < end; a += 4) {
            if (label[(a - start) / 4]) { out += fmt("L%08X:\n", a); dead = false; }
            if (dead) continue;
            u32 w = dol.at(a);
            out += insn(a, w, start, end);
            out += '\n';
            dead = ends_flow(w);
        }
        out += dead ? "}" : fmt("return 0x%xu; }", end);
    }
};

std::vector<std::wstring> translate(const Bytes& dol_file, const S& hook_text, const std::wstring& out, const std::function<void(float)>& progress) {
    Dol dol(dol_file);
    Program p(dol, hook_text);
    u32 base = p.funcs[0].first, step = (p.funcs.back().second - base) / SHARDS + 1;
    std::vector<std::vector<std::pair<u32, u32>>> jobs;
    u32 last = ~0u;
    for (auto& f : p.funcs) {
        if ((f.first - base) / step != last) jobs.push_back({});
        last = (f.first - base) / step;
        jobs.back().push_back(f);
    }
    std::vector<std::wstring> files(jobs.size());
    parallel(jobs.size(), cores(), [&](size_t i) {
        S text;
        for (auto& f : jobs[i]) { p.function(f.first, f.second, text); text += '\n'; }
        std::set<S> calls;
        for (size_t k = text.find("f_"); k != S::npos; k = text.find("f_", k + 2)) {
            auto word = [&](size_t q) { return q < text.size() && (isalnum((u8)text[q]) || text[q] == '_'); };
            if ((k && word(k - 1)) || word(k + 10)) continue;
            bool ok = true;
            for (int j = 2; j < 10; j++) ok &= k + j < text.size() && strchr("0123456789ABCDEF", text[k + j]) != 0;
            if (ok) calls.insert(text.substr(k, 10));
        }
        S head = "#include \"guest.h\"\n";
        for (auto& c : calls) head += "u32 " + c + "(Ctx*, u32);\n";
        wchar_t name[32];
        swprintf(name, 32, L"\\code_%03d.cpp", (int)i);
        files[i] = out + name;
        write_changed(files[i], head + text);
        if (progress) progress((float)(i + 1) / jobs.size());
    });
    S h = "#pragma once\n", t = "#include \"guest.h\"\n#include \"funcs.h\"\nconst FuncRange g_funcs[] = {\n";
    for (auto& f : p.funcs) {
        h += fmt("u32 f_%08X(Ctx*, u32);\n", f.first);
        t += fmt("{0x%x, 0x%x, f_%08X},\n", f.first, f.second, f.first);
    }
    t += fmt("};\nconst u32 g_func_count = %u;\nconst u32 g_entry = 0x%x;\n", (u32)p.funcs.size(), dol.entry);
    write_changed(out + L"\\funcs.h", h);
    write_changed(out + L"\\table.cpp", t);
    files.push_back(out + L"\\table.cpp");
    return files;
}
