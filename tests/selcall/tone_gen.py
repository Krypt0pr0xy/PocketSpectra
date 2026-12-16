# Tone signalling test transmitter: DTMF, the five-tone sets of multimon-ng (selcall) and the TR-BOS
# dual tones, one after the other on an FM carrier, as cu8 IQ at 240 kS/s (AnalogRx's narrow input).
# The tone tables are those of third_party/multimon-ng (demod_*.c): index = the hex digit it prints.
# Usage: tone_gen.py out.cu8 offset_hz noise SET:SEQ ...   (SET DTMF, ZVEI1 ... EIA, DUALTONE; SEQ for
#        DUALTONE is 5 or 7, for the others the digits; NOISE alone = 2 s of carrier without modulation)
import sys, numpy as np

SELCALL = {  # Hz per index 0..F, and the tone length the standard uses (ms)
    'ZVEI1': ([2400, 1060, 1160, 1270, 1400, 1530, 1670, 1830, 2000, 2200, 2800, 810, 970, 885, 2600, 680], 70),
    'ZVEI2': ([2400, 1060, 1160, 1270, 1400, 1530, 1670, 1830, 2000, 2200, 885, 825, 740, 680, 970, 2600], 70),
    'ZVEI3': ([2400, 1060, 1160, 1270, 1400, 1530, 1670, 1830, 2000, 2200, 885, 810, 2800, 680, 970, 2600], 70),
    'DZVEI': ([2200, 970, 1060, 1160, 1270, 1400, 1530, 1670, 1830, 2000, 825, 740, 2600, 885, 2400, 680], 70),
    'PZVEI': ([2400, 1060, 1160, 1270, 1400, 1530, 1670, 1830, 2000, 2200, 970, 810, 2800, 885, 2400, 680], 70),
    'CCIR': ([1981, 1124, 1197, 1275, 1358, 1446, 1540, 1640, 1747, 1860, 2400, 930, 2247, 991, 2110, 1055], 100),
    'EEA': ([1981, 1124, 1197, 1275, 1358, 1446, 1540, 1640, 1747, 1860, 1055, 930, 2400, 991, 2110, 2247], 40),
    'EIA': ([600, 741, 882, 1023, 1164, 1305, 1446, 1587, 1728, 1869, 2151, 2433, 2010, 2292, 459, 1091], 33),
}
DTMF_KEYS = "123A456B789C*0#D"  # demod_dtmf.c: index = column + 4 * row
DTMF_COL, DTMF_ROW = [1209, 1336, 1477, 1633], [697, 770, 852, 941]
FS_AUDIO, FS = 48000, 240000
DEV = 3000.0  # peak deviation of one tone (Hz); a DTMF pair shares it


def tones(freqs, ms, amp=1.0):
    t = np.arange(int(FS_AUDIO * ms / 1000)) / FS_AUDIO
    return amp * sum(np.sin(2 * np.pi * f * t) for f in freqs) / len(freqs)


def silence(ms):
    return np.zeros(int(FS_AUDIO * ms / 1000))


def segment(name, seq):
    if name == 'NOISE':
        return silence(2000)
    if name == 'DTMF':  # 70 ms tone, 70 ms pause per key
        return np.concatenate([np.concatenate([tones([DTMF_COL[DTMF_KEYS.index(k) % 4], DTMF_ROW[DTMF_KEYS.index(k) // 4]], 70), silence(70)]) for k in seq])
    if name == 'DUALTONE':  # fs4 675 Hz with fs5 825 Hz or fs7 1240 Hz, 3 s (the decoder waits 2 s)
        return tones([675, {'5': 825, '7': 1240}[seq]], 3000)
    table, ms = SELCALL[name]
    return np.concatenate([tones([table[int(c, 16)]], ms) for c in seq])  # tone after tone, no gap


def main():
    out, off, noise = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
    parts = [silence(300)]
    for arg in sys.argv[4:]:
        name, _, seq = arg.partition(':')
        parts += [segment(name, seq), silence(600)]
    audio = np.concatenate(parts)
    # 48 kHz audio -> 240 kS/s FM (sample and hold is enough for tones far below 24 kHz)
    a = np.repeat(audio, FS // FS_AUDIO)
    ph = 2 * np.pi * np.cumsum(off + DEV * a) / FS
    rng = np.random.default_rng(7)
    n = len(a)
    i = 0.6 * np.cos(ph) + rng.normal(0, noise, n)
    q = 0.6 * np.sin(ph) + rng.normal(0, noise, n)
    u = np.empty(2 * n, np.uint8)
    u[0::2] = np.clip(np.round(127.4 + 100 * i), 0, 255)
    u[1::2] = np.clip(np.round(127.4 + 100 * q), 0, 255)
    u.tofile(out)


main()
