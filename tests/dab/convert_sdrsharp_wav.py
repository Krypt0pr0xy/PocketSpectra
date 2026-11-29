# Converts an SDR# I/Q WAV recording (16 bit, 2.5 MS/s) to cu8 at 2.048 MS/s for the DAB host test.
import sys, numpy as np
from scipy.signal import resample_poly
raw = np.fromfile(sys.argv[1], dtype='<i2', offset=44).astype(np.float32)
x = raw[0::2] + 1j * raw[1::2]
y = resample_poly(x, 512, 625)
y /= np.percentile(np.abs(np.concatenate([y.real, y.imag])), 99.9)
u = np.empty(2 * len(y), dtype=np.uint8)
u[0::2] = np.clip(np.round(127.4 + 100 * y.real), 0, 255)
u[1::2] = np.clip(np.round(127.4 + 100 * y.imag), 0, 255)
u.tofile(sys.argv[2])
print(len(y) / 2048000, "s at 2.048 MS/s")
