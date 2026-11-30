# Own radiofax transmitter for the host test: a synthetic weather chart sent at 120 lines per
# minute, IOC 576, as 48 kHz float32 audio (what a USB receiver tuned 1.9 kHz below the assigned
# frequency hears): black 1500 Hz, white 2300 Hz, phase continuous.
#   start tone   5 s   black/white alternating at 300 Hz (IOC 288: 675 Hz)
#   phasing      30 s  black lines, the first 5 % of each white
#   picture      2 lines per second
#   stop tone    5 s   alternating at 450 Hz, then 3 s black (on air: 10 s)
# Usage: gen_fax.py <out.f32> <ref.pgm> [lines=120] [ppm=0] [tune=0] [skip=0] [parts=tpis] [ioc=576]
#   ppm    clock error of the receiver: it counts (1 + ppm/1e6) samples where there should be one
#   tune   tuning error of the receiver in Hz: all audio frequencies come out that much higher
#   skip   seconds left out at the beginning (reception starts in the middle)
#   parts  what is sent: t start tone, p phasing, i picture, s stop tone and black; a missing part is silence
import sys

import numpy as np

FS = 48000
W = 1810

out, ref = sys.argv[1], sys.argv[2]
opt = dict(a.split("=") for a in sys.argv[3:])
LINES = int(opt.get("lines", 120))
PPM = float(opt.get("ppm", 0))
TUNE = float(opt.get("tune", 0))
SKIP = float(opt.get("skip", 0))
PARTS = opt.get("parts", "tpis")
IOC = int(opt.get("ioc", 576))


def chart(lines):
    """White sheet with a frame, isobars, a front, text-like blocks and a grey wedge."""
    rng = np.random.default_rng(576)
    y, x = np.mgrid[0:lines, 0:W].astype(np.float32)
    img = np.full((lines, W), 255, np.float32)
    img[(x > 80) & (x < 86) | (x > 1730) & (x < 1736)] = 0                      # frame, left and right
    img[(y < 3) & (x > 80) & (x < 1736)] = 0
    for k in range(7):                                                          # isobars
        c = lines * (0.15 + 0.12 * k) + 18 * np.sin(x / (90 + 25 * k) + k)
        img[(np.abs(y - c) < 1.6) & (x > 86) & (x < 1730)] = 0
    img[(np.abs(x - 400 - 3.0 * y) < 2.5) & (y > 8)] = 0                        # a front: straight and slanted
    for _ in range(40):                                                         # "text"
        bx, by = rng.integers(120, 1650), rng.integers(6, max(7, lines - 12))
        for i in range(rng.integers(3, 9)):
            img[by:by + 7, bx + i * 9:bx + i * 9 + rng.integers(3, 7)] = 0
    wy = slice(int(lines * 0.82), int(lines * 0.95))                            # grey wedge, 8 steps
    for s in range(8):
        img[wy, 1000 + s * 80:1080 + s * 80] = s * 255 / 7
    img[wy, 600:900] = 128                                                      # mid grey field
    return np.clip(img, 0, 255).astype(np.uint8)


img = chart(LINES)
with open(ref, "wb") as f:
    f.write(b"P5\n%d %d\n255\n" % (W, LINES))
    f.write(img.tobytes())
if IOC == 288:  # half the pixels in a line of the same duration
    img = np.repeat(img[:, ::2], 2, axis=1)[:, :W]

# the transmission as picture level (0 black .. 1 white) on the transmitter's own time axis;
# -1 = nothing on air
rate = FS * (1 + PPM * 1e-6)   # receiver samples per transmitter second
sections = []                  # (seconds, function of time within the section -> level)


def tone(hz):
    return lambda t: (np.floor(2 * hz * t) % 2 == 0).astype(np.float32)


def lines_of(rows):
    px = rows.astype(np.float32) / 255.0
    return lambda t: px[np.minimum((t * 2).astype(np.int64), len(px) - 1), np.minimum(((t * 2) % 1 * W).astype(np.int64), W - 1)]


phasing = np.zeros((60, W), np.uint8)
phasing[:, :W * 5 // 100] = 255
for key, secs, fn in (("t", 5, tone(675 if IOC == 288 else 300)), ("p", 30, lines_of(phasing)), ("i", LINES / 2, lines_of(img)),
                      ("s", 5, tone(450)), ("s", 3, lambda t: np.zeros_like(t, np.float32))):
    sections.append((secs, fn if key in PARTS else None))

total = sum(s for s, _ in sections)
n = int((total - SKIP) * rate)
t = (np.arange(n, dtype=np.float64) / rate + SKIP)
level = np.zeros(n, np.float32)
on = np.zeros(n, bool)
t0 = 0.0
for secs, fn in sections:
    m = (t >= t0) & (t < t0 + secs)
    if fn is not None:
        level[m] = fn(t[m] - t0)
        on[m] = True
    t0 += secs
freq = 1500.0 + 800.0 * level.astype(np.float64) + TUNE
phase = 2 * np.pi * np.cumsum(freq / rate)
audio = np.where(on, 0.8 * np.sin(phase), 0.0).astype("<f4")
audio.tofile(out)
print("%.0f s, %d Zeilen" % (n / FS, LINES))
