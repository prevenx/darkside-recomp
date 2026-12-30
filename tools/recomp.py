"""Static recompiler: Wii main.dol (PowerPC Broadway) -> C++ shards.

usage: py -3.14 recomp.py main.dol outdir            translate everything
       py -3.14 recomp.py main.dol --dump ADDR [N]   print N translated instructions

Every guest function becomes `u32 f_XXXXXXXX(Ctx* c, u32 pc)`: it starts at any labelled pc and
returns the next guest pc to run. A guest call is a host call; if the callee comes back anywhere
other than the return address (context switch, interrupt, longjmp) the host stack simply unwinds
to the dispatcher, which continues at that pc.
"""
import re
import struct
import sys
from bisect import bisect_right
from concurrent.futures import ProcessPoolExecutor
from itertools import groupby
from pathlib import Path

SHARDS = 192


class Dol:
    def __init__(self, path):
        d = self.raw = Path(path).read_bytes()
        off, addr, size = (struct.unpack_from(">18I", d, x) for x in (0, 0x48, 0x90))
        self.text = [(addr[i], d[off[i]:off[i] + size[i]]) for i in range(7) if size[i]]
        self.data = [(addr[i], d[off[i]:off[i] + size[i]]) for i in range(7, 18) if size[i]]
        self.entry = struct.unpack_from(">I", d, 0xE0)[0]
        self.code = {}
        for a, blob in self.text:
            for i, (w,) in enumerate(struct.iter_unpack(">I", blob[:len(blob) & ~3])):
                self.code[a + i * 4] = w


def sx(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def branch(a, w):
    """(target, is_call, is_unconditional) of a direct branch, or None."""
    op = w >> 26
    if op == 18:
        t = sx(w & 0x3FFFFFC, 26)
        cond = False
    elif op == 16:
        t = sx(w & 0xFFFC, 16)
        cond = (w >> 21 & 0x14) != 0x14
    else:
        return None
    return (t if w & 2 else a + t) & 0xFFFFFFFF, w & 1, not cond


def ends_flow(w):
    op, x = w >> 26, w >> 1 & 0x3FF
    if op == 19 and x in (16, 528) and not w & 1:
        return (w >> 21 & 0x14) == 0x14
    return (op == 18 and not w & 1) or w == 0x4C000064


def analyze(dol):
    code = dol.code
    entries, starts, pointers = set(), {a for a, _ in dol.text} | {dol.entry}, set()
    for _, blob in dol.data:
        for (v,) in struct.iter_unpack(">I", blob[:len(blob) & ~3]):
            if v in code:
                pointers.add(v)
    hi = {}
    for a, w in code.items():
        op, d, s = w >> 26, w >> 21 & 31, w >> 16 & 31
        b = branch(a, w)
        if b:
            t, call, _ = b
            if t in code:
                if call:
                    starts.add(t)
                if call or t <= a:
                    entries.add(t)
        if (op in (16, 18) or (op == 19 and w >> 1 & 0x3FF in (16, 528))) and w & 1:
            entries.add(a + 4)
        if op == 17:
            entries.add(a + 4)
        # code addresses built with lis + addi/ori
        if op == 15 and s == 0:
            hi[d] = (w & 0xFFFF) << 16
        elif op == 14 and s in hi:
            v = (hi[s] + sx(w & 0xFFFF, 16)) & 0xFFFFFFFF
            if v in code:
                pointers.add(v)
        elif op == 24 and d in hi and hi[d] | (w & 0xFFFF) in code:
            pointers.add(hi[d] | (w & 0xFFFF))
        if ends_flow(w):
            hi.clear()
    # Code that neither falls through nor is the target of a branch is only reachable through a pointer,
    # also when the pointer is built in a way the scan above does not follow.
    targets, prev = {b[0] for b in map(branch, code, code.values()) if b}, 0
    for a, w in code.items():
        if w == 0:
            continue  # padding
        if prev and ends_flow(prev) and a not in targets and simple(a, w):
            pointers.add(a)
        prev = w
    entries |= pointers
    # A pointer target opens a new function only if nothing before it branches past it. Merging two
    # functions by mistake is harmless; splitting one costs speed, so doubtful cases are merged.
    addrs = sorted(code)
    reach, seen_bctr, final = 0, False, []
    for a in addrs:
        w = code[a]
        if a in starts:
            final.append(a)
            reach, seen_bctr = 0, False
        elif a in pointers and reach < a and code.get(a - 4) is not None \
                and (ends_flow(code[a - 4]) or code[a - 4] == 0) \
                and (not seen_bctr or w >> 16 == 0x9421):
            final.append(a)
            reach, seen_bctr = 0, False
        b = branch(a, w)
        if b and not b[1]:
            reach = max(reach, b[0] if b[0] - a < 0x8000 else 0)
        if w == 0x4E800420:
            seen_bctr = True
    funcs = []
    for i, a in enumerate(final):
        end = final[i + 1] if i + 1 < len(final) else addrs[-1] + 4
        while end - 4 not in code:  # gap between text sections
            end = max(x + len(b) for x, b in dol.text if x + len(b) <= end)
        funcs.append((a, end))
    # branches that cross functions need an entry at their target
    fstart = [f[0] for f in funcs]
    for a, w in code.items():
        b = branch(a, w)
        if b and b[0] in code and bisect_right(fstart, a) != bisect_right(fstart, b[0]):
            entries.add(b[0])
    return funcs, entries


CMP = {0: "cmps", 32: "cmpu"}
LOAD = {32: "lw", 34: "lbz", 40: "lhz", 42: "lha"}
STORE = {36: "sw", 38: "sb", 44: "sh"}
XLOAD = {23: "lw", 87: "lbz", 279: "lhz", 343: "lha", 534: "lwbr", 790: "lhbr"}
XSTORE = {151: "sw", 215: "sb", 407: "sh", 662: "swbr", 918: "shbr"}
XLOADU = {55: "lw", 119: "lbz", 311: "lhz", 375: "lha"}
XSTOREU = {183: "sw", 247: "sb", 439: "sh"}
ALU = {266: "{a} + {b}", 40: "{b} - {a}", 235: "(u32)((s32){a} * (s32){b})",
       75: "(u32)(((s64)(s32){a} * (s32){b}) >> 32)", 11: "(u32)(((u64){a} * {b}) >> 32)",
       104: "0u - {a}", 459: "divwu({a}, {b})", 491: "divw({a}, {b})",
       10: "addc(c, {a}, {b}, 0)", 138: "addc(c, {a}, {b}, c->ca)", 202: "addc(c, {a}, 0, c->ca)",
       234: "addc(c, {a}, 0xFFFFFFFFu, c->ca)", 8: "addc(c, ~{a}, {b}, 1)",
       136: "addc(c, ~{a}, {b}, c->ca)", 200: "addc(c, ~{a}, 0, c->ca)",
       232: "addc(c, ~{a}, 0xFFFFFFFFu, c->ca)"}
LOGIC = {28: "{s} & {b}", 60: "{s} & ~{b}", 124: "~({s} | {b})", 284: "~({s} ^ {b})",
         316: "{s} ^ {b}", 412: "{s} | ~{b}", 444: "{s} | {b}", 476: "~({s} & {b})",
         24: "shl({s}, {b})", 536: "shr({s}, {b})", 792: "sraw(c, {s}, {b})",
         26: "(u32)_lzcnt_u32({s})", 922: "(u32)(s32)(s16){s}", 954: "(u32)(s32)(s8){s}"}
CRL = {33: "!({a} | {b})", 129: "{a} & !{b}", 193: "{a} ^ {b}", 225: "!({a} & {b})", 257: "{a} & {b}",
       289: "!({a} ^ {b})", 417: "{a} | !{b}", 449: "{a} | {b}"}
FARITH = {18: "{a} / {b}", 20: "{a} - {b}", 21: "{a} + {b}", 25: "{a} * {c}",
          28: "fmadd({a}, {c}, -{b})", 29: "fmadd({a}, {c}, {b})",
          30: "-fmadd({a}, {c}, -{b})", 31: "-fmadd({a}, {c}, {b})"}
PS5 = {10: "ps_sum0", 11: "ps_sum1", 12: "ps_muls0", 13: "ps_muls1", 14: "ps_madds0", 15: "ps_madds1",
       18: "ps_div", 20: "ps_sub", 21: "ps_add", 23: "ps_sel", 24: "ps_res", 25: "ps_mul",
       26: "ps_rsqrte", 28: "ps_msub", 29: "ps_madd", 30: "ps_nmsub", 31: "ps_nmadd"}
PS10 = {40: "ps_neg", 72: "ps_mr", 136: "ps_nabs", 264: "ps_abs",
        528: "ps_merge00", 560: "ps_merge01", 592: "ps_merge10", 624: "ps_merge11"}
NOPS = {54, 86, 246, 278, 470, 598, 854, 982}  # cache hints, sync, eieio, icbi


def mask(mb, me):
    m = (0xFFFFFFFF >> mb) ^ (0x7FFFFFFF >> me)
    return m if mb <= me else ~m & 0xFFFFFFFF


def simple(a, w):
    """Translate one non-branch instruction; None if it is not a known instruction."""
    op, d, s, t, k = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31, w >> 6 & 31
    x, rc = w >> 1 & 0x3FF, w & 1
    imm, uimm = sx(w & 0xFFFF, 16), w & 0xFFFF
    R, F = "c->r[{}]".format, "c->f[{}]".format
    simm = f"{imm & 0xFFFFFFFF:#x}u"
    base = "0u" if s == 0 else R(s)

    def rec(reg):
        return f" rc0(c, {R(reg)});" if rc else ""

    def ea(off):
        return f"{base} + {off}" if s else off

    # r1/r2/r13 only ever address the stack and small data, never hardware
    n = "n" if s in (1, 2, 13) else ""
    if op == 7: return f"{R(d)} = {R(s)} * {simm};"
    if op == 8: return f"{R(d)} = addc(c, ~{R(s)}, {simm}, 1);"
    if op in (10, 11):
        return f"c->cr[{d >> 2}] = {'cmpu' if op == 10 else 'cmps'}(c, {R(s)}, {uimm if op == 10 else simm});"
    if op in (12, 13):
        return f"{R(d)} = addc(c, {R(s)}, {simm}, 0);" + (f" rc0(c, {R(d)});" if op == 13 else "")
    if op == 14: return f"{R(d)} = {ea(simm)};"
    if op == 15: return f"{R(d)} = {ea(f'{uimm << 16:#x}u')};"
    if op in (20, 21, 23):
        rot = f"_rotl({R(d)}, {t})" if op != 23 else f"_rotl({R(d)}, {R(t)} & 31)"
        if op != 23 and t == 0: rot = R(d)
        m = mask(k, w >> 1 & 31)
        if op == 20: return f"{R(s)} = ({R(s)} & {~m & 0xFFFFFFFF:#x}u) | ({rot} & {m:#x}u);" + rec(s)
        return f"{R(s)} = {rot}" + (f" & {m:#x}u" if m != 0xFFFFFFFF else "") + ";" + rec(s)
    if op in (24, 25): return ";" if w == 0x60000000 else f"{R(s)} = {R(d)} | {uimm << 16 * (op & 1):#x}u;"
    if op in (26, 27): return f"{R(s)} = {R(d)} ^ {uimm << 16 * (op & 1):#x}u;"
    if op in (28, 29): return f"{R(s)} = {R(d)} & {uimm << 16 * (op & 1):#x}u; rc0(c, {R(s)});"
    if op in LOAD: return f"{R(d)} = {LOAD[op]}{n}({ea(simm)});"
    if op in STORE: return f"{STORE[op]}{n}({ea(simm)}, {R(d)});"
    if op - 1 in LOAD: return f"{{ u32 ea = {ea(simm)}; {R(d)} = {LOAD[op - 1]}{n}(ea); {R(s)} = ea; }}"
    if op - 1 in STORE: return f"{{ u32 ea = {ea(simm)}; {STORE[op - 1]}{n}(ea, {R(d)}); {R(s)} = ea; }}"
    if op == 46: return f"{{ u32 ea = {ea(simm)}; for (int i = {d}; i < 32; i++, ea += 4) c->r[i] = lwn(ea); }}"
    if op == 47: return f"{{ u32 ea = {ea(simm)}; for (int i = {d}; i < 32; i++, ea += 4) swn(ea, c->r[i]); }}"
    if 48 <= op <= 55:
        fn = ("lfs", "lfd", "stfs", "stfd")[op - 48 >> 1]
        upd = f" {R(s)} = ea;" if op & 1 else ""
        return f"{{ u32 ea = {ea(simm)}; {fn}(ea, {F(d)});{upd} }}"
    if op in (56, 57, 60, 61):
        off = f"{sx(w & 0xFFF, 12) & 0xFFFFFFFF:#x}u"
        upd = f" {R(s)} = ea;" if op & 1 else ""
        return f"{{ u32 ea = {ea(off)}; {'psq_l' if op < 60 else 'psq_st'}(c, ea, {F(d)}, {w >> 15 & 1}, {w >> 12 & 7});{upd} }}"
    if op == 19:
        if x == 150: return ";"
        if x == 0: return f"c->cr[{d >> 2}] = c->cr[{s >> 2}];"
        if x in CRL: return f"crset(c, {d}, {CRL[x].format(a=f'crbit(c, {s})', b=f'crbit(c, {t})')});"
        return None
    if op == 31:
        if x in CMP: return f"c->cr[{d >> 2}] = {CMP[x]}(c, {R(s)}, {R(t)});"
        if x in ALU: return f"{R(d)} = {ALU[x].format(a=R(s), b=R(t))};" + rec(d)
        if x in LOGIC: return f"{R(s)} = {LOGIC[x].format(s=R(d), b=R(t))};" + rec(s)
        if x == 824: return f"{R(s)} = sraw(c, {R(d)}, {t});" + rec(s)
        xe = ea(R(t))
        if x in XLOAD: return f"{R(d)} = {XLOAD[x]}({xe});"
        if x in XSTORE: return f"{XSTORE[x]}({xe}, {R(d)});"
        if x in XLOADU: return f"{{ u32 ea = {xe}; {R(d)} = {XLOADU[x]}(ea); {R(s)} = ea; }}"
        if x in XSTOREU: return f"{{ u32 ea = {xe}; {XSTOREU[x]}(ea, {R(d)}); {R(s)} = ea; }}"
        if x in (535, 567, 599, 631, 663, 695, 727, 759):
            fn = ("lfs", "lfd", "stfs", "stfd")[x - 535 >> 6]
            return f"{{ u32 ea = {xe}; {fn}(ea, {F(d)});" + (f" {R(s)} = ea;" if x & 32 else "") + " }"
        if x == 983: return f"stfiwx({xe}, {F(d)});"
        if x in NOPS: return ";"
        if x == 1014: return f"dcbz({xe});"
        if x == 19: return f"{R(d)} = getcr(c);"
        if x == 144: return f"setcr(c, {R(d)}, {w >> 12 & 0xFF:#x});"
        if x == 83: return f"{R(d)} = c->msr;"
        if x == 146: return f"set_msr(c, {R(d)});"
        if x == 371: return f"{R(d)} = {'tbu' if s == 13 else 'tbl'}();"
        if x == 595: return f"{R(d)} = c->sr[{s & 15}];"
        if x == 210: return f"c->sr[{s & 15}] = {R(d)};"
        n = s | t << 5
        if x == 339: return f"{R(d)} = " + {8: "c->lr", 9: "c->ctr"}.get(n, f"mfspr(c, {n})") + ";"
        if x == 467:
            return {8: f"c->lr = {R(d)};", 9: f"c->ctr = {R(d)};"}.get(n, f"mtspr(c, {n}, {R(d)});")
        return None
    A, B, C, D = f"{F(s)}.a", f"{F(t)}.a", f"{F(k)}.a", F(d)
    if op == 4:
        if x == 1014: return f"dcbz({ea(R(t))});"
        if x & 63 in (6, 7, 38, 39):
            fn = "psq_st" if x & 1 else "psq_l"
            upd = f" {R(s)} = ea;" if x & 32 else ""
            return f"{{ u32 ea = {ea(R(t))}; {fn}(c, ea, {D}, {w >> 10 & 1}, {w >> 7 & 7});{upd} }}"
        if x in PS10: return f"{PS10[x]}({D}, {F(s)}, {F(t)});"
        if x in (0, 32): return f"c->cr[{d >> 2}] = fcmp({A}, {B});"
        if x in (64, 96): return f"c->cr[{d >> 2}] = fcmp({F(s)}.b, {F(t)}.b);"
        if x & 31 in PS5: return f"{PS5[x & 31]}({D}, {F(s)}, {F(t)}, {F(k)});"
        return None
    if op in (59, 63):
        y = x & 31
        dst = (lambda e: f"sets({D}, {e});") if op == 59 else (lambda e: f"{D}.a = {e};")
        if y in FARITH and (op == 59 or x & 31 == y): return dst(FARITH[y].format(a=A, b=B, c=C))
        if op == 59 and y == 24: return dst(f"1.0 / {B}")
        if op == 59: return None
        if y == 23: return f"{D}.a = {A} >= 0.0 ? {C} : {B};"
        if y == 26: return f"{D}.a = rsqrte({B});"
        if x in (0, 32): return f"c->cr[{d >> 2}] = fcmp({A}, {B});"
        if x == 12: return f"sets({D}, {B});"
        if x in (14, 15): return f"fctiw({D}, {B}, {x & 1});"
        if x == 40: return f"{D}.a = -{B};"
        if x == 72: return f"{D}.a = {B};"
        if x == 136: return f"{D}.a = -fabs({B});"
        if x == 264: return f"{D}.a = fabs({B});"
        if x == 583: return f"mffs(c, {D});"
        if x == 711: return f"mtfsf(c, {w >> 17 & 0xFF:#x}, {F(t)});"
        if x in (38, 70): return f"mtfsb(c, {d}, {int(x == 38)});"
    return None


def cond(w):
    """C expression for a conditional branch, '' when it always branches."""
    bo, bi = w >> 21 & 31, w >> 16 & 31
    parts = []
    if not bo & 4: parts.append(f"--c->ctr {'==' if bo & 2 else '!='} 0")
    if not bo & 16: parts.append(f"{'' if bo & 8 else '!'}(c->cr[{bi >> 2}] & {8 >> (bi & 3)})")
    # ctr must be decremented even when the cr test fails, so it is evaluated first
    return " && ".join(parts)


def load_hooks(starts):
    hooks = {}
    for line in (Path(__file__).parent / "hooks.txt").read_text().splitlines():
        if line and line[0] != "#":
            a, name = line.split(None, 1)
            hooks[int(a, 16)] = name
    bad = [f"{a:08X}" for a in hooks if a not in starts]
    if bad:
        raise SystemExit(f"hooks.txt: not the start of a function: {bad}")
    return hooks


class Emitter:
    def __init__(self, dol, funcs, entries):
        self.code, self.funcs, self.entries = dol.code, funcs, entries
        self.starts = {f[0] for f in funcs}
        self.hooks = load_hooks(self.starts)

    def function(self, start, end):
        code, out = self.code, []
        if start in self.hooks:
            h = self.hooks[start]
            if h.startswith("return "):
                return f"u32 f_{start:08X}(Ctx* c, u32) {{ c->r[3] = {h[7:]}; return c->lr & ~3u; }}"
            return f"void {h}(Ctx*);\nu32 f_{start:08X}(Ctx* c, u32) {{ {h}(c); return c->lr & ~3u; }}"
        labels = {a for a in range(start, end, 4) if a in self.entries} | {start}
        cases = sorted(labels)
        for a in range(start, end, 4):
            b = branch(a, code[a])
            if b and start <= b[0] < end:
                labels.add(b[0])
        out.append(f"u32 f_{start:08X}(Ctx* c, u32 pc) {{")
        if len(cases) > 1:
            out.append("switch (pc) {")
            out += [f"case {a:#x}u: goto L{a:08X};" for a in cases]
            out.append("default: return bad_entry(c, pc); }")
        dead = False
        for a in range(start, end, 4):
            if a in labels:
                out.append(f"L{a:08X}:")
                dead = False
            if dead:  # unreachable padding or data between functions
                continue
            out.append(self.insn(a, code[a], start, end))
            dead = ends_flow(code[a])
        out.append(f"return {end:#x}u; }}" if not dead else "}")
        return "\n".join(out)

    def insn(self, a, w, start, end):
        op, x, link, nxt = w >> 26, w >> 1 & 0x3FF, w & 1, f"{a + 4:#x}u"
        if op == 17: return f"return {nxt};"  # sc: the SDK handler only syncs
        if w == 0x4C000064: return "return rfi(c);"
        b = branch(a, w)
        if b:
            t = b[0]
            local = start <= t < end
            if link:
                if t in self.starts:
                    body = f"c->lr = {nxt}; if ((pc = f_{t:08X}(c, {t:#x}u)) != {nxt}) return pc;"
                elif local:
                    body = f"c->lr = {nxt}; goto L{t:08X};"
                else:
                    body = f"c->lr = {nxt}; return {t:#x}u;"
            elif local:
                body = f"goto L{t:08X};"
                if t <= a:  # loops give the dispatcher a chance to deliver interrupts
                    body = f"if (--c->budget < 0) return {t:#x}u; " + body
            else:
                body = f"return {t:#x}u;"
            test = cond(w) if op == 16 else ""
            return f"if ({test}) {{ {body} }}" if test else body
        if op == 19 and x in (16, 528):
            reg = "c->lr" if x == 16 else "c->ctr"
            if link:
                body = f"u32 t = {reg} & ~3u; c->lr = {nxt}; if ((pc = call(c, t)) != {nxt}) return pc;"
            else:
                body = f"return {reg} & ~3u;"
            test = cond(w)
            return f"if ({test}) {{ {body} }}" if test else f"{{ {body} }}"
        return simple(a, w) or f"return bad_insn(c, {a:#x}u, {w:#x}u);"


_e = None


def _init(path):
    global _e
    dol = Dol(path)
    _e = Emitter(dol, *analyze(dol))


def _shard(job):
    path, funcs = job
    text = "\n".join(_e.function(*f) for f in funcs) + "\n"
    # declare only what this file calls, so that a newly found function does not rebuild every file
    text = '#include "guest.h"\n' + "".join(f"u32 {n}(Ctx*, u32);\n" for n in sorted(set(re.findall(r"\bf_[0-9A-F]{8}\b", text)))) + text
    write_if_changed(path, text)
    return text.count("bad_insn(")


def write_if_changed(path, text):
    path = Path(path)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main():
    path = sys.argv[1]
    dol = Dol(path)
    funcs, entries = analyze(dol)
    if sys.argv[2] == "--dump":
        a, e = int(sys.argv[3], 16), Emitter(dol, funcs, entries)
        for a in range(a, a + 4 * int(sys.argv[4] if len(sys.argv) > 4 else 40), 4):
            f = funcs[bisect_right([x[0] for x in funcs], a) - 1]
            print(f"{'>' if a == f[0] else ' '}{a:08X} {dol.code[a]:08X}  {e.insn(a, dol.code[a], *f)}")
        return
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    total = sum(e - s for s, e in funcs)
    assert total == 4 * len(dol.code), "functions must cover every instruction exactly once"
    base, step = funcs[0][0], (funcs[-1][1] - funcs[0][0]) // SHARDS + 1
    jobs = [list(g) for _, g in groupby(funcs, lambda f: (f[0] - base) // step)]  # split by address: stable between runs
    with ProcessPoolExecutor(initializer=_init, initargs=(path,)) as ex:
        bad = sum(ex.map(_shard, [(str(out / f"code_{i:03}.cpp"), j) for i, j in enumerate(jobs)]))
    for old in out.glob("code_*.cpp"):  # shards of an earlier run with more files
        if int(old.stem[5:]) >= len(jobs):
            old.unlink()
    write_if_changed(out / "funcs.h", "#pragma once\n" + "".join(f"u32 f_{s:08X}(Ctx*, u32);\n" for s, _ in funcs))
    write_if_changed(out / "table.cpp", '#include "guest.h"\n#include "funcs.h"\nconst FuncRange g_funcs[] = {\n'
                     + "".join(f"{{{s:#x}, {e:#x}, f_{s:08X}}},\n" for s, e in funcs)
                     + f"}};\nconst u32 g_func_count = {len(funcs)};\nconst u32 g_entry = {dol.entry:#x};\n")
    print(f"{len(dol.code)} instructions, {len(funcs)} functions, {len(jobs)} shards, "
          f"largest {max(e - s for s, e in funcs) // 4} insns, {len(entries)} entries, {bad} untranslated words")


if __name__ == "__main__":
    main()
