# Own NAVTEX transmitter for the host test: text -> 7-unit code with letter/figure shifts -> SITOR-B
# (every signal again five slots later, phasing signals before, idle signals after) -> 100 baud
# continuous-phase FSK as 48 kHz float32 audio, as a USB receiver tuned 1000 Hz below the assigned
# frequency hears it. The code below is written out separately from the app's decoder, from table 1
# of Rec. ITU-R M.625-4 (B = higher radio frequency), so that a mistake is not shared by both.
# Usage: gen_navtex.py <out.f32> <ref.txt> [key=value ...]
#   shift=170 center=1000   signal
#   tune=<Hz>      tuning error: both tones that much higher
#   bauderr=<%>    the transmitter's baud rate that much off
#   reverse=1      B is the lower tone (receiver in LSB)
#   weak=<dB>      the B tone that much weaker than the Y tone
#   burst=<ms>     every 2 s the signal is gone for that long (static crashes)
#   phasing=<s>    phasing signals before each message;  lead=<s>, tail=<s>  nothing on air before / after
#   messages=<n>   that many of the messages below, one after the other;  repeat=<n>  the messages n times
#   parts=phasing|carrier|none   endless phasing, a steady carrier or silence;  seconds=<s>  their length
import sys

import numpy as np

FS = 48000
opt = dict(a.split("=", 1) for a in sys.argv[3:])
BAUD = 100 * (1 + float(opt.get("bauderr", 0)) / 100)
SHIFT = float(opt.get("shift", 170))
CENTER = float(opt.get("center", 1000)) + float(opt.get("tune", 0))
PARTS = opt.get("parts", "text")

CODE = """
A - BBBYYYB  B ? YBYYBBB  C : BYBBBYY  D  BBYYBYB  E 3 YBBYBYB  F  BBYBBYY  G  BYBYBBY  H  BYYBYBB  I 8 BYBBYYB
J  BBBYBYY  K ( YBBBBYY  L ) BYBYYBB  M . BYYBBBY  N , BYYBBYB  O 9 BYYYBBB  P 0 BYBBYBY  Q 1 YBBBYBY  R 4 BYBYBYB
S ' BBYBYYB  T 5 YYBYBBB  U 7 YBBBYYB  V = YYBBBBY  W 2 BBBYYBY  X / YBYBBBY  Y 6 BBYBYBY  Z + BBYYYBB
"""
letters, figures = {}, {}
for entry in CODE.replace("\n", "  ").split("  "):
    p = entry.split()
    if len(p) >= 2 and len(p[0]) == 1:
        letters[p[0]] = p[-1]
        if len(p) == 3:
            figures[p[1]] = p[-1]
# entries without a figure have two spaces between letter and code
import re
for l, c in re.findall(r"\b([DFGHJ])  ([BY]{7})", CODE):
    letters[l] = c
assert len(letters) == 26 and len(figures) == 21, (len(letters), len(figures))
CR, LF, LTRS, FIGS, SPACE = "YYYBBBB", "YYBBYBB", "YBYBBYB", "YBBYBBY", "YYBBBYB"
PH1, PH2 = "BBBBYYY", "YBBYYBB"

MESSAGES = [
    "ZCZC SA47\r\n"
    "301130 UTC DEC 26\r\n"
    "GERMAN BIGHT. NAVIGATIONAL WARNING NO. 512\r\n"
    "LIGHTBUOY 'E3' 54-04.5N 007-25.8E UNLIT AND 0.4 NM OFF POSITION.\r\n"
    "WIDE BERTH REQUESTED (5 CABLES), VHF CH 16/79.\r\n"
    "NNNN\r\n\n",
    "ZCZC SE12\r\n"
    "301200 UTC DEC\r\n"
    "WEATHER FORECAST NORTH SEA AND BALTIC\r\n"
    "FISHER: SOUTHWEST 6 TO 7, SHOWER SQUALLS, SEA 3 METRE.\r\n"
    "PRESSURE 987 = LOW + MOVING E. QUESTIONS?\r\n"
    "NNNN\r\n\n",
]


def codes(text):
    out, shown, figs = [LTRS], "", False
    for ch in text:
        if ch in "\r\n ":
            out.append({"\r": CR, "\n": LF, " ": SPACE}[ch])
            shown += "" if ch == "\r" else ch
            continue
        want = ch not in letters
        if want != figs:
            out.append(FIGS if want else LTRS)
            figs = want
        out.append(figures[ch] if want else letters[ch])
        shown += ch
    return out, shown


def fec(info, phasing):
    """DX and RX slots: phasing pairs, then every signal and, five slots later, its copy."""
    dx = [PH2] * phasing + info + [PH1] * 30   # idle signals alpha end the emission
    first = phasing
    s = []
    for i, c in enumerate(dx):
        j = i - 2                              # the RX slot after DX slot i repeats DX slot i - 2
        s.append(c)
        s.append(dx[j] if j >= first else PH1)
    return s


out, ref = sys.argv[1], sys.argv[2]
shown = ""
if PARTS in ("text", "phasing"):
    pairs = int(float(opt.get("phasing", 10)) / 0.14)
    slots = []
    if PARTS == "phasing":
        slots = [PH2, PH1] * int(float(opt.get("seconds", 60)) / 0.14)
    else:
        for m in MESSAGES[:int(opt.get("messages", 2))] * int(opt.get("repeat", 1)):
            c, t = codes(m)
            slots += fec(c, pairs)
            shown += t
    bits = np.array([b == "B" for s in slots for b in s])
    lead, tail = float(opt.get("lead", 1)), float(opt.get("tail", 1))
    n = int((lead + len(bits) / BAUD + tail) * FS)
    tt = np.arange(n) / FS - lead
    k = np.clip(np.floor(tt * BAUD).astype(np.int64), 0, len(bits) - 1)
    b = bits[k]
    upper = b != (opt.get("reverse", "0") == "1")
    phase = 2 * np.pi * np.cumsum((CENTER + np.where(upper, SHIFT / 2, -SHIFT / 2)) / FS)
    amp = np.where(b, 0.8 * 10 ** (-float(opt.get("weak", 0)) / 20), 0.8)
    amp[(tt < 0) | (tt * BAUD >= len(bits))] = 0
    if "burst" in opt:
        amp[(tt % 2.0) < float(opt["burst"]) / 1000] = 0
    audio = amp * np.sin(phase)
else:
    n = int(float(opt.get("seconds", 60)) * FS)
    audio = 0.8 * np.sin(2 * np.pi * CENTER * np.arange(n) / FS) if PARTS == "carrier" else np.zeros(n)
open(ref, "w").write(shown)
audio.astype("<f4").tofile(out)
print("%.0f s" % (len(audio) / FS))
