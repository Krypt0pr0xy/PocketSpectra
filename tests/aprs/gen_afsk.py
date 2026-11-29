#!/usr/bin/env python3
# APRS test transmitter: builds AX.25 UI frames (flags, bit stuffing, NRZI, CRC-16/X.25) and
# modulates them as Bell 202 AFSK (1200 Bd, 1200/2200 Hz) at 22050 Hz s16 mono, like the
# discriminator tap of the app delivers it. Optional white noise.
# Usage: gen_afsk.py out.raw noise "SRC>DST,PATH:payload" ...
import math, random, struct, sys

RATE = 22050

def addr(call, last):
    c, _, ssid = call.partition('-')
    b = bytes((ord(ch) << 1) for ch in c.ljust(6)[:6])
    return b + bytes([0x60 | ((int(ssid or 0) & 15) << 1) | (1 if last else 0)])

def frame(text):
    hdr, _, info = text.partition(':')
    src, _, rest = hdr.partition('>')
    parts = rest.split(',')
    calls = [parts[0], src] + parts[1:]
    data = b''.join(addr(c, i == len(calls) - 1) for i, c in enumerate(calls)) + b'\x03\xf0' + info.encode('latin-1')
    crc = 0xffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    crc ^= 0xffff
    return data + struct.pack('<H', crc)

def bits(fr):
    out = [int(b) for b in '01111110' * 40]  # preamble flags (TX delay)
    ones = 0
    for byte in fr:
        for i in range(8):
            b = (byte >> i) & 1
            out.append(b)
            ones = ones + 1 if b else 0
            if ones == 5:
                out.append(0)
                ones = 0
    out += [int(b) for b in '01111110' * 4]
    return out

def main():
    path, noise = sys.argv[1], float(sys.argv[2])
    samples, phase, tone = [], 0.0, 1200
    for _ in range(RATE // 2):
        samples.append(0.0)
    for text in sys.argv[3:]:
        # exact 1200 Bd: bit boundaries on a fractional clock (22050 / 1200 = 18.375 samples)
        start = len(samples)
        for k, b in enumerate(bits(frame(text))):
            if b == 0:  # NRZI: 0 = change tone
                tone = 2200 if tone == 1200 else 1200
            end = start + round((k + 1) * RATE / 1200)
            while len(samples) < end:
                phase += 2 * math.pi * tone / RATE
                samples.append(math.sin(phase))
        samples += [0.0] * (RATE // 3)
    with open(path, 'wb') as f:
        for s in samples:
            v = 0.5 * s + random.gauss(0, noise)
            f.write(struct.pack('<h', max(-32767, min(32767, int(v * 32767)))))

main()
