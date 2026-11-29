# PSNR of a decoded SSTV picture against the reference card, after aligning a small horizontal
# shift (a few pixels of line-start offset are normal for SSTV).  Usage: compare.py <ref.png> <dec.ppm>
import math
import sys

from PIL import Image, ImageChops

ref = Image.open(sys.argv[1]).convert("RGB")
try:
    dec = Image.open(sys.argv[2]).convert("RGB").resize(ref.size)
except Exception:
    print("FAIL no picture")
    sys.exit(1)


def psnr(a, b):
    x, y = a.tobytes(), b.tobytes()
    mse = sum((p - q) ** 2 for p, q in zip(x, y)) / len(x)
    return 99 if mse == 0 else 10 * math.log10(255 ** 2 / mse)


best = max((psnr(ref, ImageChops.offset(dec, s, 0)), s) for s in range(-4, 5))
ok = best[0] > 20
print(f"PSNR {best[0]:.1f} dB (Versatz {best[1]:+d} px) " + ("OK" if ok else "FAIL"))
sys.exit(0 if ok else 1)
