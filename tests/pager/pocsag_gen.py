# Generates a POCSAG alphanumeric page as FM-modulated cu8 IQ (1.92 MS/s, carrier at +offset Hz).
# Usage: pocsag_gen.py out.cu8 ADDRESS FUNCTION "TEXT" [baud] [offset]
import sys, numpy as np

SYNC, IDLE = 0x7CD215D8, 0x7A89C197

def bch(data21):
    gen, reg = 0x769, data21 << 10
    for i in range(30, 9, -1):
        if reg & (1 << i):
            reg ^= gen << (i - 10)
    cw = (data21 << 10) | reg
    return (cw << 1) | (bin(cw).count('1') & 1)

def encode(addr, func, text):
    bits = []
    for ch in text + '\x04':  # EOT
        c = ord(ch)
        bits += [(c >> i) & 1 for i in range(7)]  # 7 bit, LSB first
    while len(bits) % 20: bits.append(0)
    msg = [bch((1 << 20) | int(''.join(map(str, bits[i:i+20])), 2)) for i in range(0, len(bits), 20)]
    frame = addr & 7
    cws = [IDLE] * (frame * 2) + [bch(((addr >> 3) << 2) | func)] + msg
    while len(cws) % 16: cws.append(IDLE)
    out = [1, 0] * 288  # 576 bit preamble
    for b in range(0, len(cws), 16):
        for cw in [SYNC] + cws[b:b+16]:
            out += [(cw >> (31 - i)) & 1 for i in range(32)]
    return out

def main():
    out, addr, func, text = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    baud = int(sys.argv[5]) if len(sys.argv) > 5 else 1200
    off = float(sys.argv[6]) if len(sys.argv) > 6 else 250000
    fs = 1920000
    bits = [1, 0] * 200 + encode(addr, func, text) + [1, 0] * 50
    sps = fs / baud
    n = int(len(bits) * sps) + fs // 4
    idx = np.minimum((np.arange(n) / sps).astype(int), len(bits) - 1)
    sym = np.where(np.array(bits)[idx] == 1, -1.0, 1.0)  # POCSAG: 1 = -dev
    sym[:fs // 8] = 0
    freq = off + 4500 * sym
    ph = 2 * np.pi * np.cumsum(freq) / fs
    rng = np.random.default_rng(1)
    i = 0.6 * np.cos(ph) + rng.normal(0, 0.05, n)
    q = 0.6 * np.sin(ph) + rng.normal(0, 0.05, n)
    u = np.empty(2 * n, np.uint8)
    u[0::2] = np.clip(np.round(127.4 + 100 * i), 0, 255)
    u[1::2] = np.clip(np.round(127.4 + 100 * q), 0, 255)
    u.tofile(out)

main()
