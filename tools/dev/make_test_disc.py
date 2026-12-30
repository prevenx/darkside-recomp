"""Makes small encrypted Wii test discs (ISO, WBFS, split WBFS) out of a few extracted files, with a made-up key.

usage: python3 tools/dev/make_test_disc.py game/DATA outdir      needs the openssl program
"""
import hashlib
import os
import struct
import subprocess
import sys
from pathlib import Path

src, out = Path(sys.argv[1]), Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)


def enc(key, iv, data):
    return subprocess.run(["openssl", "enc", "-aes-128-cbc", "-nopad", "-K", key.hex(), "-iv", iv.hex()], input=data, capture_output=True, check=True).stdout


files = sorted((p for p in (src / "files").rglob("*") if p.is_file()), key=lambda p: p.stat().st_size)
files = files[:12] + [p for p in files if 3 << 20 < p.stat().st_size < 9 << 20][:2]
part = bytearray(0x440)
boot = bytearray((src / "sys/boot.bin").read_bytes())
apploader, dol = (src / "sys/apploader.img").read_bytes(), (src / "sys/main.dol").read_bytes()
part = boot + (src / "sys/bi2.bin").read_bytes() + apploader
part += bytes(-len(part) % 256)
dol_at = len(part)
part += dol + bytes(-len(dol) % 256)
fst_at = len(part)
names, entries, blobs = b"\0", [], []
count = 2 + len(files)
names += b"test\0"
entries.append(struct.pack(">III", 1 << 24 | 1, 0, count))
at = fst_at + 0x1000
for p in files:
    blob = p.read_bytes()
    entries.append(struct.pack(">III", len(names), at // 4, len(blob)))
    names += p.name.encode() + b"\0"
    blobs.append((at, blob))
    at += len(blob) + (-len(blob) % 64)
fst = struct.pack(">III", 1 << 24, 0, count) + b"".join(entries) + names
assert len(fst) <= 0x1000
struct.pack_into(">III", part, 0x420, dol_at // 4, fst_at // 4, (len(fst) + 3) // 4)
part += fst + bytes(at - len(part) - len(fst))
for o, blob in blobs:
    part[o:o + len(blob)] = blob
part += bytes(-len(part) % 0x7C00)

common, title, tid = hashlib.md5(b"made up").digest(), hashlib.md5(b"also made up").digest(), b"\0\1\0\0SBDE"
ticket = bytearray(0x2A4)
ticket[0x1DC:0x1E4] = tid
ticket[0x1BF:0x1CF] = enc(common, tid + bytes(8), title)
clusters = []
for i in range(0, len(part), 0x7C00):
    data = bytes(part[i:i + 0x7C00])
    h = b"".join(hashlib.sha1(data[k:k + 0x400]).digest() for k in range(0, 0x7C00, 0x400))
    h = enc(title, bytes(16), h + bytes(0x400 - len(h)))
    clusters.append(h + enc(title, h[0x3D0:0x3E0], data))
iso = bytearray(0x50000)
iso[:0x400] = boot[:0x400]
iso[0x60:0x62] = b"\0\0"
iso[0x40000:0x40010] = struct.pack(">IIII", 1, 0x40020 // 4, 0, 0)
iso[0x40020:0x40028] = struct.pack(">II", 0x50000 // 4, 0)
head = ticket + bytes(0x2B8 - len(ticket)) + struct.pack(">II", 0x20000 // 4, len(clusters) * 0x8000 // 4)
iso += head + bytes(0x20000 - len(head)) + b"".join(clusters)
(out / "test.iso").write_bytes(iso)

size = 1 << 21
used = [i for i in range(-(-len(iso) // size))]
table = bytearray(143432 * 2 * 0x8000 // size * 2)
order = used[::-1]  # out of order on purpose
for n, i in enumerate(order):
    struct.pack_into(">H", table, i * 2, n + 1)
w = bytearray(size)
w[:12] = b"WBFS" + struct.pack(">I", (len(order) + 1) * size // 512) + bytes((9, 21, 1, 0))
w[12] = 1
w[512:512 + 0x100] = iso[:0x100]
w[512 + 0x100:512 + 0x100 + len(table)] = table
for i in order:
    b = iso[i * size:(i + 1) * size]
    w += b + bytes(size - len(b))
(out / "test.wbfs").write_bytes(w)
cut = 5 * size + 12345
(out / "split.wbfs").write_bytes(w[:cut])
(out / "split.wbf1").write_bytes(w[cut:])
(out / "key.bin").write_bytes(os.urandom(777) + common + os.urandom(99))  # somewhere inside a bigger file
(out / "key.txt").write_text("my key: " + common.hex() + "\n")
(out / "wrong.bin").write_bytes(os.urandom(1024))
bad = bytearray(iso)
bad[-0x8000 * 20 + 0x500] ^= 1
(out / "damaged.iso").write_bytes(bad)
print(len(iso) >> 20, "MB,", len(files), "files")
