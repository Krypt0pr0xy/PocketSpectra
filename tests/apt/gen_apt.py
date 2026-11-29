# Own NOAA APT encoder for the host test: synthetic channel A/B pictures in the real APT line
# format (sync A/B, spaces, telemetry wedges), AM on a 2400 Hz subcarrier.
# Writes  apt_11025.wav  (16 bit, like typical recordings)  and  apt_48k.f32 (for the FM radio path)
# plus the reference pictures refA.pgm / refB.pgm.   Usage: gen_apt.py <out dir> [lines]
import math
import struct
import sys
import wave

out = sys.argv[1]
N = int(sys.argv[2]) if len(sys.argv) > 2 else 240
W = 909


def pic_a(x, y):  # "visible": bands, a bright disc and a dark square
    v = 60 + 120 * (x / W)
    if (x - 300) ** 2 + (y - N / 2) ** 2 < (N / 4) ** 2:
        v = 235
    if 600 < x < 780 and N * 0.2 < y < N * 0.45:
        v = 20
    return v


def pic_b(x, y):  # "infrared": vertical gradient with stripes
    v = 40 + 180 * (y / N)
    if (x // 60) % 2 == 0:
        v = 255 - v
    return v


refA = [[int(pic_a(x, y)) for x in range(W)] for y in range(N)]
refB = [[int(pic_b(x, y)) for x in range(W)] for y in range(N)]
for name, img in (("refA", refA), ("refB", refB)):
    with open(f"{out}/{name}.pgm", "wb") as f:
        f.write(f"P5\n{W} {N}\n255\n".encode() + bytes(v for row in img for v in row))

LOW, HIGH = 11, 244


def line_words(y):
    w = [LOW] * 4 + [HIGH, HIGH, LOW, LOW] * 7 + [LOW] * 7          # sync A, 39
    w += [30] * 47                                                    # space A
    w += refA[y]                                                      # image A
    w += [min(255, (y // 8 % 16 + 1) * 16)] * 45                      # telemetry A
    w += [LOW] * 4 + [HIGH, HIGH, HIGH, LOW, LOW] * 7                 # sync B, 39
    w += [230] * 47                                                   # space B
    w += refB[y]                                                      # image B
    w += [min(255, (y // 8 % 16 + 1) * 16)] * 45                      # telemetry B
    assert len(w) == 2080
    return w


words = []
for y in range(N):
    words += line_words(y)


def render(fs):
    out = [0.0] * int(fs * 1.5)                     # silence before
    total = int(len(words) / 4160 * fs)
    for i in range(total):
        t = i / fs
        a = words[min(len(words) - 1, int(t * 4160))] / 255.0
        out.append(0.7 * (0.13 + 0.87 * a) * math.sin(2 * math.pi * 2400 * t))
    out += [0.0] * int(fs * 1.0)
    return out


s11 = render(11025)
with wave.open(f"{out}/apt_11025.wav", "wb") as wv:
    wv.setnchannels(1)
    wv.setsampwidth(2)
    wv.setframerate(11025)
    wv.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, v)) * 32000)) for v in s11))
s48 = render(48000)
with open(f"{out}/apt_48k.f32", "wb") as f:
    f.write(struct.pack(f"<{len(s48)}f", *s48))
print(f"   APT-Testbild: {N} Zeilen, {len(words) / 4160:.0f} s")
