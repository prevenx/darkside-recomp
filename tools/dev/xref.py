"""xref.py DOL regex...  : code referencing strings that match; xref.py DOL @ADDR : callers / users of an address"""
import sys, re, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import recomp
from bisect import bisect_right
from collections import Counter
dol = recomp.Dol(sys.argv[1])
funcs, _ = recomp.analyze(dol)
st = [f[0] for f in funcs]
fn = lambda a: st[bisect_right(st, a) - 1]
R13, R2 = 0x8086B8C0, 0x80872240
def refs():
    hi = {}
    for a, w in dol.code.items():
        op, d, s = w >> 26, w >> 21 & 31, w >> 16 & 31
        im = recomp.sx(w & 0xFFFF, 16)
        if op == 15 and s == 0: hi[d] = ((w & 0xFFFF) << 16)
        elif op == 14 or 32 <= op <= 55:
            b = R13 if s == 13 else R2 if s == 2 else hi.get(s)
            if b is not None:
                yield a, (b + im) & 0xFFFFFFFF, op
                if op == 14 and s not in (2, 13): hi[d] = (b + im) & 0xFFFFFFFF; continue
            if op < 36 or op in (40, 41, 42, 43, 14): hi.pop(d, None)
        elif op in (31, 24) and op == 31 and (w >> 16 & 31) in hi: hi.pop(w >> 16 & 31, None)
        if recomp.ends_flow(w): hi.clear()
def text(a):
    for b, blob in dol.data:
        if b <= a < b + len(blob):
            e = blob.find(b"\0", a - b)
            return blob[a - b:e][:90]
def next_call(a):
    for x in range(a, a + 80, 4):
        b = recomp.branch(x, dol.code.get(x, 0))
        if b and b[1]: return f"{b[0]:08X}"
R = list(refs())
for q in sys.argv[2:]:
    print("==", q)
    if q[0] == "@":
        t = int(q[1:], 16)
        c = Counter(fn(a) for a, w in dol.code.items() if (b := recomp.branch(a, w)) and b[0] == t)
        print(" called by", len(c), " ".join(f"{k:08X}" for k in list(c)[:40]))
        for a, v, op in R:
            if v == t: print(f"  {'store' if 36 <= op <= 39 or op in (44,45,47,52,53,54,55) else 'use'} at {a:08X} in {fn(a):08X}")
        for b, blob in dol.data:
            for o in range(0, len(blob) - 3, 4):
                if int.from_bytes(blob[o:o + 4], "big") == t: print(f"  pointer at {b + o:08X}")
        continue
    n = 0
    for a, v, op in R:
        if op != 14: continue
        s = text(v)
        if s and re.search(q.encode(), s):
            print(f"  {a:08X} in {fn(a):08X} -> {next_call(a)}  {s!r}")
            n += 1
            if n > 25: break
