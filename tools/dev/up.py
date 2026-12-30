import sys
from an import *
seen=set()
def up(a, d=0):
    for x in sorted(callers.get(a, ())):
        f = fn(x)[0]
        print("  "*d + f"{a:08X} <- {x:08X} in {f:08X}")
        if f not in seen and d < 4: seen.add(f); up(f, d+1)
for q in sys.argv[1:]: up(int(q,16))
