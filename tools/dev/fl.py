import sys
from an import *
lo, hi = int(sys.argv[1], 16), int(sys.argv[2], 16)
for a, b in funcs:
    if lo <= a < hi:
        ext = {fn(x)[0] for x in callers.get(a, ())}
        print(f"{a:08X} size {b-a:5} callers {len(ext):3}", " ".join(f"{x:08X}" for x in sorted(ext)[:6]))
