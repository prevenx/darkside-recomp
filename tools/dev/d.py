import sys
from an import *
for q in sys.argv[1:]:
    a, _, n = q.partition(":")
    a = int(a, 16); print("==", q, "func %08X-%08X" % fn(a)); dis(a, int(n or 40))
