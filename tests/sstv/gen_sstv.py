# Own SSTV encoder for the host test (no third-party code): writes a colour test card in
# Robot 36, Martin 1, Scottie 1 and PD 120 as 48 kHz float32 mono audio plus the reference image.
# Timings and VIS codes follow the published mode specifications (JL Barber, "Proposal for SSTV
# mode specifications", Dayton 2000).  Usage: gen_sstv.py <out dir>
import math
import struct
import sys

from PIL import Image, ImageDraw

FS = 48000
out = sys.argv[1]


class Tone:
    """Phase-continuous FM tone generator with fractional sample timing."""

    def __init__(self):
        self.samples = []
        self.phase = 0.0
        self.t = 0.0  # ideal time in samples

    def tone(self, freq, ms):
        self.t += ms * FS / 1000.0
        while len(self.samples) < round(self.t):
            self.phase += 2 * math.pi * freq / FS
            self.samples.append(0.8 * math.sin(self.phase))

    def scan(self, values, ms):
        """Pixel values 0..255 over ms milliseconds (1500..2300 Hz)."""
        per = ms / len(values)
        for v in values:
            self.tone(1500 + v * 800 / 255.0, per)

    def silence(self, ms):
        n = int(ms * FS / 1000)
        self.samples += [0.0] * n
        self.t = len(self.samples)


def vis(g, code):
    g.tone(1900, 300); g.tone(1200, 10); g.tone(1900, 300); g.tone(1200, 30)
    parity = 0
    for i in range(7):
        bit = (code >> i) & 1
        parity ^= bit
        g.tone(1100 if bit else 1300, 30)
    g.tone(1100 if parity else 1300, 30)
    g.tone(1200, 30)


def yuv(p):
    r, g, b = p
    y = 16 + (65.738 * r + 129.057 * g + 25.064 * b) / 256
    v = 128 + (112.439 * r - 94.154 * g - 18.285 * b) / 256   # R-Y
    u = 128 + (-37.945 * r - 74.494 * g + 112.439 * b) / 256  # B-Y
    return y, u, v


def robot36(img, g):
    w, h = img.size
    px = img.load()
    vis(g, 8)
    for y in range(h):
        row = [yuv(px[x, y]) for x in range(w)]
        g.tone(1200, 9); g.tone(1500, 3)
        g.scan([c[0] for c in row], 88)
        if y % 2 == 0:  # R-Y averaged over this and the next line
            nxt = [yuv(px[x, min(y + 1, h - 1)]) for x in range(w)]
            g.tone(1500, 4.5); g.tone(1900, 1.5)
            g.scan([(a[2] + b[2]) / 2 for a, b in zip(row, nxt)], 44)
        else:
            prv = [yuv(px[x, y - 1]) for x in range(w)]
            g.tone(2300, 4.5); g.tone(1900, 1.5)
            g.scan([(a[1] + b[1]) / 2 for a, b in zip(row, prv)], 44)


def martin1(img, g):
    w, h = img.size
    px = img.load()
    vis(g, 44)
    for y in range(h):
        g.tone(1200, 4.862); g.tone(1500, 0.572)
        for ch in (1, 2, 0):  # G, B, R
            g.scan([px[x, y][ch] for x in range(w)], 146.432)
            g.tone(1500, 0.572)


def scottie1(img, g):
    w, h = img.size
    px = img.load()
    vis(g, 60)
    g.tone(1200, 9)  # first sync
    for y in range(h):
        g.tone(1500, 1.5); g.scan([px[x, y][1] for x in range(w)], 138.240)
        g.tone(1500, 1.5); g.scan([px[x, y][2] for x in range(w)], 138.240)
        g.tone(1200, 9); g.tone(1500, 1.5); g.scan([px[x, y][0] for x in range(w)], 138.240)


def pd120(img, g):
    w, h = img.size
    px = img.load()
    vis(g, 95)
    for y in range(0, h, 2):
        a = [yuv(px[x, y]) for x in range(w)]
        b = [yuv(px[x, y + 1]) for x in range(w)]
        g.tone(1200, 20); g.tone(1500, 2.08)
        g.scan([c[0] for c in a], 121.6)
        g.scan([(p[2] + q[2]) / 2 for p, q in zip(a, b)], 121.6)
        g.scan([(p[1] + q[1]) / 2 for p, q in zip(a, b)], 121.6)
        g.scan([c[0] for c in b], 121.6)


MODES = {"robot36": (robot36, 320, 240), "martin1": (martin1, 320, 256), "scottie1": (scottie1, 320, 256), "pd120": (pd120, 640, 496)}


def card(w, h):
    im = Image.new("RGB", (w, h))
    d = ImageDraw.Draw(im)
    bars = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0), (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
    bw = w / len(bars)
    for i, c in enumerate(bars):
        d.rectangle([i * bw, 0, (i + 1) * bw, h * 0.6], fill=c)
    for x in range(w):
        gr = int(255 * x / (w - 1))
        d.line([x, h * 0.6, x, h * 0.8], fill=(gr, gr, gr))
    d.rectangle([0, h * 0.8, w, h], fill=(20, 40, 90))
    d.ellipse([w * 0.35, h * 0.82, w * 0.65, h * 0.98], fill=(250, 200, 40))
    return im


for name, (enc, w, h) in MODES.items():
    im = card(w, h)
    im.save(f"{out}/{name}_ref.png")
    g = Tone()
    g.silence(1000)
    enc(im, g)
    g.silence(1000)
    with open(f"{out}/{name}.f32", "wb") as f:
        f.write(struct.pack(f"<{len(g.samples)}f", *g.samples))
    print(f"   {name}: {w}x{h}, {len(g.samples) / FS:.0f} s")
