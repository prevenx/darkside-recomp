# level per second of a raw big-endian 32 kHz stereo dump
import sys, array
d = array.array("h"); b = open(sys.argv[1], "rb").read(); d.frombytes(b[:len(b) // 4 * 4]); d.byteswap()
rate = int(sys.argv[2]) if len(sys.argv) > 2 else 32000
n = rate * 2; print(f"{len(d)/n:.1f} s of audio; peak per second:")
print(" ".join(str(max(map(abs, d[i:i+n]))) for i in range(0, len(d), n)))
clip = sum(1 for x in d if abs(x) >= 32767); print("clipped samples:", clip)
