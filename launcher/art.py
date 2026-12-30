"""Draws the launcher's own artwork into launcher/assets: logo.png, icon.ico, strip.png, fog.png.

usage: python3 launcher/art.py      needs numpy, Pillow and the Liberation Serif font
Everything is generated from shapes and noise; nothing comes from the game or its publisher.
"""
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

OUT = Path(__file__).parent / "assets"
FONT = "/usr/share/fonts/liberation/LiberationSerif-Regular.ttf"  # for the small line only
rng = np.random.default_rng(7)


def noise(h, w, cell):
    """Smooth random field, about 0..1, that repeats at its edges."""
    gh, gw = max(2, round(h / cell)), max(2, round(w / cell))
    g = np.pad(rng.random((gh, gw)).astype("f4"), 3, mode="wrap")
    return np.asarray(Image.fromarray(g).resize((w, h), Image.BICUBIC, box=(3, 3, 3 + gw, 3 + gh)))


def fbm(h, w, cell, octaves=5, gain=0.5):
    out, amp, total = np.zeros((h, w), "f4"), 1.0, 0.0
    for _ in range(octaves):
        out += noise(h, w, cell) * amp
        total += amp
        amp *= gain
        cell = max(cell / 2, 1.5)
    out /= total
    lo, hi = np.percentile(out, (0.5, 99.5))
    return np.clip((out - lo) / (hi - lo), 0, 1)


def warp(a, dx, dy):
    h, w = a.shape
    y, x = np.mgrid[0:h, 0:w]
    return a[(y + dy).astype(int) % h, (x + dx).astype(int) % w]


def blur(a, r):
    return np.asarray(Image.fromarray(a.astype("f4")).filter(ImageFilter.GaussianBlur(r))) if r < 0 else \
        np.asarray(Image.fromarray(np.uint8(np.clip(a, 0, 1) * 255)).filter(ImageFilter.GaussianBlur(r))).astype("f4") / 255


def cracks(h, w, cell, width):
    """Thin lines where two noise fields cross their middle value."""
    n = warp(fbm(h, w, cell, 4), (fbm(h, w, cell / 2, 3) - 0.5) * cell * 0.7, (fbm(h, w, cell / 2, 3) - 0.5) * cell * 0.7)
    gy, gx = np.gradient(n)
    d = np.abs(n - 0.5) / (np.hypot(gx, gy) + 1e-3)
    return np.clip(1.2 - d / width, 0, 1)


def smooth(a, lo, hi):
    t = np.clip((a - lo) / (hi - lo), 0, 1)
    return t * t * (3 - 2 * t)


def crosshair(size):
    """The launcher's default crosshair: a ring, a dot and four ticks."""
    y, x = (np.mgrid[0:size, 0:size] + 0.5) / size * 2 - 1
    r = np.hypot(x, y)
    big, low = np.maximum(abs(x), abs(y)), np.minimum(abs(x), abs(y))
    d = np.minimum(np.minimum(abs(r - 0.68) - 0.10, r - 0.13), np.maximum(abs(big - 0.80) - 0.2, low - 0.055))
    return np.clip(0.5 - d * size / 2, 0, 1)


# Tall, narrow letters, drawn here: x runs from 0 to the width, y from 0 (top) to 1000. "+" adds a shape, "-" cuts one out.
def rounded(x0, y0, x1, y1, corners, r):
    """Rectangle whose corners (tl, tr, br, bl) are rounded where asked."""
    p = []
    for on, cx, cy, a0 in ((corners[0], x0 + r, y0 + r, 180), (corners[1], x1 - r, y0 + r, 270), (corners[2], x1 - r, y1 - r, 0), (corners[3], x0 + r, y1 - r, 90)):
        if on:
            p += [(cx + r * np.cos(np.radians(a0 + t)), cy + r * np.sin(np.radians(a0 + t))) for t in range(0, 91, 9)]
        else:
            p.append((x0 if a0 in (180, 90) else x1, y0 if a0 in (180, 270) else y1))
    return p


T, W1 = 168, 400  # thickness of a stem, width of most letters
LETTERS = {
    "D": (W1, [("+", rounded(0, 0, W1, 1000, (0, 1, 1, 0), 120)), ("-", rounded(T, 118, W1 - T, 882, (0, 1, 1, 0), 30))]),
    "O": (W1, [("+", rounded(0, 0, W1, 1000, (1, 1, 1, 1), 120)), ("-", rounded(T, 118, W1 - T, 882, (1, 1, 1, 1), 30))]),
    "C": (W1, [("+", rounded(0, 0, W1, 1000, (1, 1, 1, 1), 120)), ("-", rounded(T, 118, W1 - T, 882, (1, 1, 1, 1), 30)), ("-", [(W1 - T - 4, 372), (W1 + 9, 372), (W1 + 9, 636), (W1 - T - 4, 636)])]),
    "R": (W1 + 6, [("+", rounded(0, 0, W1, 560, (0, 1, 1, 0), 110)), ("+", rounded(0, 500, W1 + 6, 1000, (0, 1, 0, 0), 70)), ("-", rounded(T, 118, W1 - T, 452, (0, 1, 1, 0), 28)),
                   ("-", rounded(T, 566, W1 - T, 1010, (0, 1, 0, 0), 28)), ("-", [(W1 + 10, 470), (W1 - 26, 515), (W1 + 10, 560)])]),
    "P": (W1, [("+", rounded(0, 0, W1, 590, (0, 1, 1, 0), 120)), ("+", [(0, 0), (T, 0), (T, 1000), (0, 1000)]), ("-", rounded(T, 118, W1 - T, 474, (0, 1, 1, 0), 28))]),
    "E": (330, [("+", [(0, 0), (330, 0), (330, 128), (T, 128), (T, 418), (300, 418), (300, 546), (T, 546), (T, 872), (330, 872), (330, 1000), (0, 1000)])]),
    "I": (T, [("+", [(0, 0), (T, 0), (T, 1000), (0, 1000)])]),
    "K": (430, [("+", [(0, 0), (T, 0), (T, 372), (262, 0), (424, 0), (294, 430), (436, 1000), (264, 1000), (190, 640), (T, 700), (T, 1000), (0, 1000)])]),
    "A": (452, [("+", [(118, 0), (334, 0), (452, 1000), (288, 1000), (270, 800), (182, 800), (164, 1000), (0, 1000)]), ("-", [(226, 190), (256, 676), (196, 676)])]),
    "M": (580, [("+", [(0, 0), (212, 0), (290, 560), (368, 0), (580, 0), (580, 1000), (422, 1000), (422, 330), (342, 1000), (238, 1000), (158, 330), (158, 1000), (0, 1000)])]),
    "S": (W1, [("+", rounded(0, 0, W1, 1000, (1, 1, 1, 1), 120)), ("-", rounded(T, 118, W1 - T, 420, (1, 1, 0, 0), 28)), ("-", rounded(T, 590, W1 - T, 882, (0, 0, 1, 1), 28)),
               ("-", [(W1 - T - 2, 338), (W1 + 9, 338), (W1 + 9, 505), (W1 - T - 2, 418)]), ("-", [(T + 2, 662), (-9, 662), (-9, 495), (T + 2, 590)]),
               ("-", [(T, 412), (T, 330), (W1 - T, 330), (W1 - T, 425)]), ("+", [(T - 60, 330), (T + 2, 372), (W1 - 30, 500), (W1 - 60, 640), (W1 - T - 2, 602), (30, 480)])]),
}


def headline(text, h, W, H, x0, y0, width):
    """The words as a mask, `width` wide and h high, and where each letter stands."""
    gap, space = 62, 230
    total = sum(space if c == " " else LETTERS[c][0] + gap for c in text) - gap
    k, sx, boxes, x = 2, width / total, [], 0.0
    im = Image.new("L", (W * k, H * k))
    for ch in text:
        if ch == " ":
            x += space - gap
            continue
        w, shapes = LETTERS[ch]
        one = Image.new("L", im.size)
        d = ImageDraw.Draw(one)
        for sign, pts in shapes:
            d.polygon([((x0 + (x + px) * sx) * k, (y0 + py * h / 1000) * k) for px, py in pts], fill=255 if sign == "+" else 0)
        im.paste(255, (0, 0), one)
        boxes.append((x0 + x * sx, x0 + (x + w) * sx))
        x += w + gap
    return np.asarray(im.resize((W, H), Image.LANCZOS)).astype("f4") / 255, boxes


def twigs(W, H, starts, k=2):
    """Black thorny growth: short crooked branches from the given points."""
    im = Image.new("L", (W * k, H * k))
    d = ImageDraw.Draw(im)

    def grow(x, y, a, size, length, depth):
        bend = rng.normal(0, 0.10)
        n = max(3, int(length / 3))
        for i in range(n):
            nx, ny = x + np.cos(a) * 3, y + np.sin(a) * 3
            w = size * (1 - 0.75 * i / n)
            d.line([(x * k, y * k), (nx * k, ny * k)], fill=255, width=max(1, round(w * k)))
            if w > 1.2:
                d.ellipse([(nx - w / 2) * k, (ny - w / 2) * k, (nx + w / 2) * k, (ny + w / 2) * k], fill=255)
            if rng.random() < 0.20:  # thorn
                t = a + rng.choice((-1, 1)) * rng.uniform(0.9, 1.6)
                q = rng.uniform(3, 7)
                d.line([(nx * k, ny * k), ((nx + np.cos(t) * q) * k, (ny + np.sin(t) * q) * k)], fill=255, width=max(1, round(w * 0.6 * k)))
            if depth and rng.random() < 0.13:
                grow(nx, ny, a + rng.choice((-1, 1)) * rng.uniform(0.5, 1.2), w * 0.8, length * rng.uniform(0.4, 0.75), depth - 1)
            x, y, a = nx, ny, a + bend + rng.normal(0, 0.22)

    for s in starts:
        grow(*s, 3)
    return np.asarray(im.resize((W, H), Image.LANCZOS)).astype("f4") / 255


def ink(W, H, spots, steps=150):
    """Ink in water: threads carried along by a swirling current. Returns how much ink lies at each point."""
    out = np.zeros(W * H, "f4")
    cur = [fbm(H, W, c, 2) * g for c, g in ((150, 1.0), (64, 0.50), (30, 0.20))]
    gy, gx = np.gradient(sum(cur))
    s = 1 / (np.hypot(gx, gy).mean() + 1e-6)
    vx, vy = gy * s, -gx * s
    for cx, cy, r, n, dx, dy in spots:
        a, q = rng.uniform(0, 6.283, n), r * np.sqrt(rng.random(n))
        # the threads start in a few small drops, so that they stay together and draw curls
        drops = rng.integers(0, 90, n)
        ox, oy = rng.normal(0, r * 0.5, 90), rng.normal(0, r * 0.5, 90)
        x = (cx + ox[drops] + np.cos(a) * q * 0.16).astype("f4")
        y = (cy + oy[drops] + np.sin(a) * q * 0.16).astype("f4")
        life = rng.uniform(0.25, 1, n)
        for i in range(steps):
            ix, iy = np.clip(x, 0, W - 1).astype(int), np.clip(y, 0, H - 1).astype(int)
            t = i / steps
            x += vx[iy, ix] * 0.9 + dx * (1 - t)
            y += vy[iy, ix] * 0.9 + dy * (1 - t)
            on = (t < life) & (x > 1) & (x < W - 2) & (y > 1) & (y < H - 2)
            np.add.at(out, iy[on] * W + ix[on], 1 - t * 0.8)
    out = out.reshape(H, W)
    return np.clip(1 - np.exp(-out / 42), 0, 1)


def over(rgb, a, color, cover):
    """Puts a colour on top of (rgb, a)."""
    cover = np.clip(cover, 0, 1)
    na = cover + a * (1 - cover)
    out = (np.asarray(color, "f4") * cover[..., None] + rgb * (a * (1 - cover))[..., None]) / np.maximum(na, 1e-4)[..., None]
    return out, na


def logo():
    W, H = 2300, 760
    x0, y0, width, h = 190, 150, 1920, 330
    yy, xx = np.mgrid[0:H, 0:W].astype("f4")
    clean, boxes = headline("DARKSIDE RECOMP", h, W, H, x0, y0, width)

    # torn rims: coarse bites and fine teeth
    soft = blur(clean, 2.2)
    rim = (fbm(H, W, 9, 3, 0.7) - 0.5) * 0.75 + (fbm(H, W, 34, 3) - 0.5) * 0.45
    mask = smooth(soft + rim * (1 - abs(soft * 2 - 1)) * 1.5, 0.42, 0.58)
    starts = []
    for a, b in boxes:  # growth out of the gaps beside each letter, and up from the ground
        for x, way in ((a - 4, 0), (b + 4, np.pi)):
            for _ in range(rng.integers(4, 7)):
                starts.append((x, y0 + h * rng.beta(1.6, 1.1), way + rng.normal(0, 0.7), rng.uniform(2.2, 4.6), rng.uniform(12, 38)))
        for _ in range(3):
            starts.append((rng.uniform(a, b), y0 + h + 4, -np.pi / 2 + rng.normal(0, 0.8), rng.uniform(2.6, 5), rng.uniform(18, 46)))
    growth = twigs(W, H, starts)
    line = Image.new("L", (W * 2, H * 2))
    d = ImageDraw.Draw(line)
    for ax, ay, bx, by in ((205, 330, 800, 356), (860, 300, 1370, 226), (1240, 392, 1730, 404), (1500, 300, 2080, 262)):  # scratches
        d.line([(ax * 2, ay * 2), (bx * 2, by * 2)], fill=200, width=3)
    scratch = np.asarray(line.resize((W, H), Image.LANCZOS)).astype("f4") / 255 * smooth(fbm(H, W, 60, 3), 0.25, 0.5)
    spots = [(205, 190, 80, 26000, -0.5, -0.55), (196, 440, 70, 20000, -0.75, 0.05), (2090, 200, 92, 34000, 0.55, -0.5), (2112, 330, 70, 20000, 0.6, 0.15), (1262, 420, 52, 15000, 0.2, 0.2), (1330, 150, 46, 11000, 0.1, -0.5)]
    blob = lambda cx, cy, r: np.exp(-((xx - cx) ** 2 + (yy - cy) ** 2) / (r * r))
    eaten = sum(blob(cx, cy, r * 0.8) for cx, cy, r, *_ in spots)
    speck = smooth(fbm(H, W, 11, 3, 0.8) * 0.6 + fbm(H, W, 40, 3) * 0.4 + eaten * 0.33, 0.80, 0.86)  # letters dissolve where the ink starts
    mask = mask * (1 - np.clip(growth * 1.3, 0, 1)) * (1 - speck * np.clip(eaten * 1.4, 0, 1)) * (1 - 0.8 * scratch)

    # ice: white to pale blue, cloudy, running down in fine streaks, bluer towards the ground
    y = np.clip((yy - y0) / h, 0, 1)
    cloud = fbm(H, W, 120, 6, 0.62)
    cells = 1 - np.abs(fbm(H, W, 64, 3) * 2 - 1)
    streak = np.asarray(Image.fromarray(fbm(8, W, 7, 3, 0.8)).resize((W, H), Image.BICUBIC))
    deep = 0.16 + 0.52 * y ** 1.4 + 0.52 * (smooth(cloud, 0.25, 0.9) - 0.4) + 0.16 * (smooth(cells, 0.8, 1) - 0.3) + 0.20 * (streak - 0.5) * (0.4 + y) + (fbm(H, W, 5, 2) - 0.5) * 0.10
    deep = np.clip(deep, 0, 1)[..., None]
    white, pale, blue = np.array([246, 251, 255], "f4"), np.array([176, 208, 244], "f4"), np.array([84, 118, 196], "f4")
    ice = np.where(deep < 0.45, white + (pale - white) * deep / 0.45, pale + (blue - pale) * (deep - 0.45) / 0.55)

    rgb, a = np.zeros((H, W, 3), "f4"), np.zeros((H, W), "f4")
    rgb, a = over(rgb, a, [4, 6, 14], blur(blur(clean, 14), 10) * 0.85)  # keeps the words readable on a bright picture
    curls = ink(W, H, spots)
    cloudy = blur(curls, 9)
    rgb, a = over(rgb, a, [44, 58, 140], cloudy * 0.8 * smooth(cloud, 0.1, 0.8))
    glow = curls * (0.35 + 0.65 * smooth(fbm(H, W, 70, 5), 0.2, 0.7))
    tint = np.array([62, 84, 176], "f4") + (np.array([168, 192, 246], "f4") - np.array([62, 84, 176], "f4")) * (glow ** 1.5)[..., None]
    rgb, a = over(rgb, a, tint, glow * 0.92)
    band = smooth(yy, y0 - 6, y0 + 12) * (1 - smooth(yy, y0 + h - 4, y0 + h + 4)) * (xx > boxes[0][0]) * (xx < boxes[-1][1])
    rgb, a = over(rgb, a, [30, 34, 92], band * smooth(np.minimum(xx - boxes[0][0], boxes[-1][1] - xx), 30, 170) * smooth(fbm(H, W, 90, 5) + 0.25 * y, 0.62, 0.95) * 0.8)  # blue haze between the letters

    # the ground mirrors the letters
    below = np.zeros((H, W), "f4")
    g = y0 + h
    below[g:g + 130] = mask[g - 130:g][::-1]
    fade = 1 - smooth(yy, g + 6, g + 118)
    rgb, a = over(rgb, a, [40, 58, 82], blur(below, 1) * fade * (yy >= g) * 0.75)

    rgb, a = over(rgb, a, ice, mask)
    rgb, a = over(rgb, a, np.array([190, 212, 252], "f4"), glow * np.clip(eaten, 0, 1) * 0.35 * smooth(cloud, 0.3, 0.7))  # ink in front of the letters

    # second line: thin metal serifs, bright below, blue above, with a crack through the middle
    text, size, sub = "THE NATIVE PC RECOMPILATION", 118, Image.new("L", (W * 2, H * 2))
    f = ImageFont.truetype(FONT, size * 2)
    d = ImageDraw.Draw(sub)
    x, room = 0.0, []
    for i, ch in enumerate(text):
        big = i == 0 or text[i - 1] == " " or text[max(0, i - 2):i + 1] == " PC"
        ff = f if big else f.font_variant(size=int(size * 2 * 0.86))
        room.append((x, ch, ff))
        x += ff.getlength(ch) + (4 if ch != " " else -14)
    k = width * 2 / (x - 4)
    lay = Image.new("L", (int(x) + 20, size * 3))
    dl = ImageDraw.Draw(lay)
    for px, ch, ff in room:
        dl.text((px, size * 2), ch, fill=255, font=ff, anchor="ls", stroke_width=1)
    top = lay.getbbox()[1]
    lay = lay.crop((0, top, lay.width, size * 2 + 4))
    lh = 84
    sub = np.asarray(lay.resize((width, lh), Image.LANCZOS)).astype("f4") / 255
    m = np.zeros((H, W), "f4")
    ty = g + 38
    m[ty:ty + lh, x0:x0 + width] = sub
    m = smooth(blur(m, 1.0) + (fbm(H, W, 7, 2) - 0.5) * 0.34 * (blur(m, 2) < 0.9), 0.40, 0.60)
    t = np.clip((yy - ty) / lh, 0, 1)
    crack = np.exp(-((t - 0.47 - 0.05 * (fbm(H, W, 90, 3) - 0.5)) * lh / 1.6) ** 2) * smooth(fbm(H, W, 30, 3), 0.3, 0.6)
    shine = np.clip(0.50 - 0.22 * np.sin(t * 3.1) + 0.55 * smooth(t, 0.55, 1) + 0.3 * (fbm(H, W, 40, 4) - 0.5), 0, 1)[..., None]
    metal = np.array([92, 124, 188], "f4") + (np.array([252, 253, 255], "f4") - np.array([92, 124, 188], "f4")) * shine
    rgb, a = over(rgb, a, [5, 7, 12], blur(m, 7) * 1.1)
    rgb, a = over(rgb, a, metal, m * (1 - 0.8 * crack))

    edge = smooth(np.minimum(np.minimum(xx, W - xx) / 60, np.minimum(yy, H - yy) / 40), 0, 1)
    img = Image.fromarray(np.uint8(np.dstack([np.clip(rgb, 0, 255), np.clip(a * edge, 0, 1) * 255])), "RGBA")
    img.crop((60, 20, W - 60, 680)).resize((1484, 449), Image.LANCZOS).save(OUT / "logo.png", optimize=True)


def icon():
    n = 512
    y, x = np.mgrid[0:n, 0:n].astype("f4")
    edge = np.clip(24.5 - np.maximum(np.hypot(np.maximum(abs(x - 255.5) - 208, 0), np.maximum(abs(y - 255.5) - 208, 0)), 0) + 24, 0, 1)
    d, _ = headline("DR", 330, n, n, 96, 91, 320)
    m = d
    ragged = smooth(blur(m, 4) + (fbm(n, n, 30, 5, 0.6) - 0.5) * 0.35, 0.44, 0.56) * (1 - 0.85 * cracks(n, n, 120, 2.5))
    tone = np.clip(1 - 0.4 * smooth(fbm(n, n, 120, 5), 0.4, 0.95), 0, 1)[..., None]
    rgb = np.array([13, 20, 33], "f4") + 14 * fbm(n, n, 90, 5)[..., None]
    rgb = rgb * (1 - ragged[..., None]) + (np.array([60, 104, 168]) + (np.array([228, 239, 250]) - np.array([60, 104, 168])) * tone) * ragged[..., None]
    c = np.zeros((n, n))
    c[156:356, 170:370] = crosshair(200)
    ring = blur(c, 9)[..., None] * 0.9
    rgb = rgb * (1 - np.clip(ring * 1.3, 0, 1)) + np.array([8, 13, 22]) * np.clip(ring * 1.3, 0, 1)
    rgb = rgb * (1 - c[..., None]) + np.array([214, 60, 48]) * c[..., None]
    img = Image.fromarray(np.uint8(np.dstack([np.clip(rgb, 0, 255), edge * 255])), "RGBA")
    img.save(OUT / "icon.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])
    return img


def strip():
    """The torn strip of ice behind the main button."""
    W, H = 720, 168
    yy, xx = np.mgrid[0:H, 0:W].astype("f4")
    m = ((xx > 42) & (xx < W - 42) & (yy > 34) & (yy < H - 34)).astype("f4")
    soft = blur(m, 5)
    m = smooth(soft + ((fbm(H, W, 12, 3, 0.7) - 0.5) * 0.9 + (fbm(H, W, 46, 3) - 0.5) * 0.7) * (1 - abs(soft * 2 - 1)) * 1.4, 0.42, 0.58)
    starts = [(x, y, way + rng.normal(0, 0.6), rng.uniform(2, 4), rng.uniform(12, 34)) for x, y, way in
              [(rng.uniform(60, W - 60), 32, np.pi / 2) for _ in range(9)] + [(rng.uniform(60, W - 60), H - 32, -np.pi / 2) for _ in range(9)]]
    m = m * (1 - np.clip(twigs(W, H, starts) * 1.3, 0, 1))
    cloud = fbm(H, W, 90, 6, 0.62)
    deep = np.clip(0.12 + 0.5 * (yy / H) ** 1.4 + 0.5 * (smooth(cloud, 0.25, 0.9) - 0.4) + (fbm(H, W, 5, 2) - 0.5) * 0.1, 0, 1)[..., None]
    white, pale, blue = np.array([246, 251, 255], "f4"), np.array([176, 208, 244], "f4"), np.array([84, 118, 196], "f4")
    ice = np.where(deep < 0.45, white + (pale - white) * deep / 0.45, pale + (blue - pale) * (deep - 0.45) / 0.55)
    rgb, a = np.zeros((H, W, 3), "f4"), np.zeros((H, W), "f4")
    rgb, a = over(rgb, a, [4, 6, 14], blur(m, 9) * 0.7)
    curls = ink(W, H, [(52, 60, 30, 5000, -0.4, -0.2), (W - 52, 104, 30, 5000, 0.4, 0.15)], 90)
    rgb, a = over(rgb, a, np.array([96, 124, 206], "f4"), curls * 0.8)
    rgb, a = over(rgb, a, ice, m)
    edge = smooth(np.minimum(np.minimum(xx, W - xx) / 14, np.minimum(yy, H - yy) / 14), 0, 1)
    Image.fromarray(np.uint8(np.dstack([np.clip(rgb, 0, 255), np.clip(a * edge, 0, 1) * 255])), "RGBA").save(OUT / "strip.png", optimize=True)


def fog():
    n = 512
    f = warp(fbm(n, n, 128, 6, 0.55), (fbm(n, n, 128, 3) - 0.5) * 120, (fbm(n, n, 128, 3) - 0.5) * 120)
    Image.fromarray(np.uint8(smooth(f, 0.25, 1) * 255)).save(OUT / "fog.png", optimize=True)


if __name__ == "__main__":
    OUT.mkdir(exist_ok=True)
    logo(), icon(), strip(), fog()
