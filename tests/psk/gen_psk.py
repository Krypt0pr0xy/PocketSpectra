# Own PSK31 transmitter for the host test: text -> Varicode -> differential BPSK with cosine shaped
# reversals -> 48 kHz float32 audio, as a USB receiver tuned 1000 Hz below the signal hears it.
# The Varicode below is written out separately from the app's decoder, from the tables of the
# Wikipedia article "Varicode" (after ITU-R M.2034), so that a mistake is not shared by both.
# Usage: gen_psk.py <out.f32> <ref.txt> [key=value ...]
#   baud=31.25 center=1000   signal
#   tune=<Hz>      tuning error: the signal that much higher
#   drift=<Hz>     it drifts up by that much from start to end
#   bauderr=<%>    the transmitter's baud rate that much off
#   fade=<dB>      fades by up to that much and back, every 7.3 s
#   other=<Hz>     a second PSK signal with other text that far away, equally strong
#   repeat=<n>     the text n times;  lead=<s>  idle (reversals) before the text;  tail=<s>  nothing on air after it
#   parts=carrier|idle|none  a steady carrier, endless reversals, or silence instead;  seconds=<s>  their length
import sys

import numpy as np

FS = 48000
opt = dict(a.split("=", 1) for a in sys.argv[3:])
BAUD = float(opt.get("baud", 31.25)) * (1 + float(opt.get("bauderr", 0)) / 100)
CENTER = float(opt.get("center", 1000)) + float(opt.get("tune", 0))
DRIFT = float(opt.get("drift", 0))
FADE = float(opt.get("fade", 0))
PARTS = opt.get("parts", "text")

VARICODE = {
    "\n": "11101", "\r": "11111", " ": "1", "!": "111111111", '"': "101011111", "#": "111110101", "$": "111011011",
    "%": "1011010101", "&": "1010111011", "'": "101111111", "(": "11111011", ")": "11110111", "*": "101101111",
    "+": "111011111", ",": "1110101", "-": "110101", ".": "1010111", "/": "110101111", "0": "10110111", "1": "10111101",
    "2": "11101101", "3": "11111111", "4": "101110111", "5": "101011011", "6": "101101011", "7": "110101101",
    "8": "110101011", "9": "110110111", ":": "11110101", ";": "110111101", "<": "111101101", "=": "1010101",
    ">": "111010111", "?": "1010101111", "@": "1010111101", "A": "1111101", "B": "11101011", "C": "10101101",
    "D": "10110101", "E": "1110111", "F": "11011011", "G": "11111101", "H": "101010101", "I": "1111111", "J": "111111101",
    "K": "101111101", "L": "11010111", "M": "10111011", "N": "11011101", "O": "10101011", "P": "11010101",
    "Q": "111011101", "R": "10101111", "S": "1101111", "T": "1101101", "U": "101010111", "V": "110110101",
    "W": "101011101", "X": "101110101", "Y": "101111011", "Z": "1010101101", "_": "101101101", "a": "1011",
    "b": "1011111", "c": "101111", "d": "101101", "e": "11", "f": "111101", "g": "1011011", "h": "101011", "i": "1101",
    "j": "111101011", "k": "10111111", "l": "11011", "m": "111011", "n": "1111", "o": "111", "p": "111111",
    "q": "110111111", "r": "10101", "s": "10111", "t": "101", "u": "110111", "v": "1111011", "w": "1101011",
    "x": "11011111", "y": "1011101", "z": "111010101",
}

TEXT = ("CQ CQ CQ de DL0XYZ DL0XYZ DL0XYZ pse k\r\n"
        "HB9XYZ de DL0XYZ = Guten Tag! UR RST 599 599, QTH Musterstadt (JN47), name is Max.\r\n"
        "The quick brown fox jumps over 1234567890 lazy dogs; 14.070 MHz, 5 W @ dipole? 73 + tnx \"QSO\"\r\n")
OTHER = "test test other station de EA0ABC EA0ABC "


def signal(bits, center, t):
    """Shaped BPSK: 1 keeps the phase, 0 turns it round with the amplitude following a cosine."""
    sign = np.cumprod(np.where(np.array([1] + bits) == 1, 1.0, -1.0))
    x = np.clip(t * BAUD, 0, len(sign) - 1.001)
    k = x.astype(np.int64)
    f = x - k
    up = 0.5 * (1 - np.cos(np.pi * f))
    amp = sign[k] * (1 - up) + sign[k + 1] * up
    amp[t * BAUD > len(sign) - 1] = 0
    phase = 2 * np.pi * (center * t + (0.5 * DRIFT * t * t / t[-1] if DRIFT else 0))
    return amp * np.sin(phase)


def encode(text):
    return [int(b) for c in text for b in VARICODE[c] + "00"]


out, ref = sys.argv[1], sys.argv[2]
shown = ""
if PARTS == "text":
    text = TEXT * int(opt.get("repeat", 1))
    shown = text.replace("\r\n", "\n")
    bits = [0] * int(float(opt.get("lead", 3)) * BAUD) + encode(text) + [1] * 32
    t = np.arange(int((len(bits) / BAUD + float(opt.get("tail", 1))) * FS)) / FS
    audio = 0.8 * signal(bits, CENTER, t)
    if FADE:
        audio *= 10 ** (-FADE * 0.5 * (1 - np.cos(2 * np.pi * t / 7.3)) / 20)
    if "other" in opt:
        audio = audio + 0.8 * signal(encode(OTHER * (len(bits) // len(encode(OTHER)) + 1)), CENTER + float(opt["other"]), t)
        audio *= 0.5
else:
    t = np.arange(int(float(opt.get("seconds", 60)) * FS)) / FS
    if PARTS == "carrier":
        audio = 0.8 * np.sin(2 * np.pi * CENTER * t)
    elif PARTS == "idle":
        audio = 0.8 * signal([0] * int(t[-1] * BAUD + 2), CENTER, t)
    else:
        audio = np.zeros(len(t))
open(ref, "w").write(shown)
audio.astype("<f4").tofile(out)
print("%.0f s" % (len(audio) / FS))
