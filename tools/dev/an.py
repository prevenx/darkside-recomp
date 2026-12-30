"""shared, cached analysis for the probe scripts"""
import sys, os, pickle
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import recomp
from bisect import bisect_right
from collections import defaultdict
DOL = os.path.join(ROOT, "..", "Game", "game", "DATA", "sys", "main.dol")
C = os.path.join(ROOT, "build", "analysis.pkl")
dol = recomp.Dol(DOL)
if os.path.exists(C) and os.path.getmtime(C) > os.path.getmtime(recomp.__file__):
    funcs, entries, callers = pickle.load(open(C, "rb"))
else:
    funcs, entries = recomp.analyze(dol)
    st = [f[0] for f in funcs]
    callers = defaultdict(set)
    for a, w in dol.code.items():
        b = recomp.branch(a, w)
        if b and b[0] in dol.code: callers[b[0]].add(a)
    pickle.dump((funcs, entries, callers), open(C, "wb"))
starts = [f[0] for f in funcs]
def fn(a): return funcs[bisect_right(starts, a) - 1]
e = recomp.Emitter(dol, funcs, entries)
def dis(a, n):
    import re
    for a in range(a, a + 4 * n, 4):
        if a not in dol.code: break
        t = re.sub(r"if \(\(pc = f_\w+\(c, 0x(\w+)u\)\) != \w+\) return pc;", r"CALL \1", e.insn(a, dol.code[a], *fn(a))).replace("c->", "")
        print(f"{a:08X} {t}")
