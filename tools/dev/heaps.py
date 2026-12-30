# list every NW4R/SDK MEM heap in a RAM dump and its free space
import struct, sys
d = open(sys.argv[1], "rb").read()
def off(a): return a - 0x80000000 if a < 0x81800000 else a - 0x90000000 + 0x1800000 if 0x90000000 <= a < 0x94000000 else None
def w(a):
    o = off(a); return struct.unpack_from(">I", d, o)[0] if o is not None and 0 <= o < len(d) - 4 else 0
def addr(o): return 0x80000000 + o if o < 0x1800000 else 0x90000000 + o - 0x1800000
for sig in (b"EXPH", b"FRMH", b"UNTH"):
    o = d.find(sig)
    while o >= 0:
        h = addr(o)
        if o % 4 == 0:
            start, end, attr = w(h + 0x18), w(h + 0x1C), w(h + 0x38)
            if off(start) and off(end) and start < end:
                line = f"{sig.decode()} {h:08X} range {start:08X}-{end:08X} size {end-start:#x} attr {attr:X}"
                if sig == b"EXPH":
                    b, free, big, n = w(h + 0x3C), 0, 0, 0
                    while b and n < 100000: s = w(b + 4); free += s; big = max(big, s); n += 1; b = w(b + 0xC)
                    b, used, m = w(h + 0x44), 0, 0
                    while b and m < 200000: used += w(b + 4); m += 1; b = w(b + 0xC)
                    line += f" free {free:#x} largest {big:#x} in {n}; used {used:#x} in {m}"
                elif sig == b"FRMH": line += f" free {w(h+0x40)-w(h+0x3C):#x}"
                print(line)
        o = d.find(sig, o + 1)
for a in sys.argv[2:]:
    a = int(a, 16); print(f"{a:08X}:", " ".join(f"{w(a+i):08X}" for i in range(0, 64, 4)))
