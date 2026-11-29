# Resamples a 2.0 MS/s cu8 ADS-B recording (antirez dump1090 testfile) to 2.4 MS/s for dump1090-fa.
import sys, numpy as np
from scipy.signal import resample_poly
u = np.fromfile(sys.argv[1], dtype=np.uint8).astype(np.float32) - 127.5
x = u[0::2] + 1j * u[1::2]
y = resample_poly(x, 6, 5)
o = np.empty(2 * len(y), dtype=np.uint8)
o[0::2] = np.clip(np.round(127.5 + y.real), 0, 255)
o[1::2] = np.clip(np.round(127.5 + y.imag), 0, 255)
o.tofile(sys.argv[2])
print(len(y) / 2.4e6, "s")
