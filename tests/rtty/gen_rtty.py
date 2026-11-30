# Own RTTY transmitter for the host test: text -> ITA2 with letters/figures shifts -> one start
# bit, five data bits (element 1 first), stop bits -> continuous-phase two-tone FSK as 48 kHz
# float32 audio, as a USB receiver tuned 1000 Hz below the centre frequency hears it.
# The ITA2 table below is written out separately from the app's decoder, from the "International
# telegraphy alphabet No. 2" table of the Wikipedia article "Baudot code" (column "LSB on left,
# code elements 12·345", ITA2 standard), so that a mistake is not shared by both.
# Usage: gen_rtty.py <out.f32> <ref.txt> [key=value ...]
#   baud=45.45 shift=170 stop=1.5 center=1000   signal
#   tune=<Hz>      tuning error: both tones that much higher
#   bauderr=<%>    the transmitter's baud rate that much off
#   reverse=1      mark is the lower tone (default: mark higher, as amateurs send it)
#   weak=<dB>      the mark tone that much weaker than the space tone
#   fade=<dB>      the mark tone fades down by up to that much and back, every 3.7 s (selective fading)
#   usos=1         the sender relies on "unshift on space" (sends FIGS again after a space in figures)
#   repeat=<n>     the text n times;  lead=<s>  idle mark before the text;  tail=<s>  nothing on air after it
#   parts=carrier  a steady carrier at the centre instead;  parts=none  silence (only the receiver's noise)
#   seconds=<s>    length for carrier/none
import sys

import numpy as np

FS = 48000
opt = dict(a.split("=", 1) for a in sys.argv[3:])
BAUD = float(opt.get("baud", 45.45)) * (1 + float(opt.get("bauderr", 0)) / 100)
SHIFT = float(opt.get("shift", 170))
STOP = float(opt.get("stop", 1.5))
CENTER = float(opt.get("center", 1000)) + float(opt.get("tune", 0))
REVERSE = opt.get("reverse", "0") == "1"
WEAK = float(opt.get("weak", 0))
FADE = float(opt.get("fade", 0))
USOS = opt.get("usos", "1") == "1"
REPEAT = int(opt.get("repeat", 1))
LEAD = float(opt.get("lead", 2))
TAIL = float(opt.get("tail", 1))
PARTS = opt.get("parts", "text")

# code elements 1..5 as sent (1 = mark), letters column, figures column (None: not used here)
ITA2 = [
    ("11101", "Q", "1"), ("11001", "W", "2"), ("10000", "E", "3"), ("01010", "R", "4"), ("00001", "T", "5"),
    ("10101", "Y", "6"), ("11100", "U", "7"), ("01100", "I", "8"), ("00011", "O", "9"), ("01101", "P", "0"),
    ("11000", "A", "-"), ("10100", "S", "'"), ("10010", "D", None), ("10110", "F", "!"), ("01011", "G", "&"),
    ("00101", "H", None), ("11010", "J", None), ("11110", "K", "("), ("01001", "L", ")"), ("10001", "Z", "+"),
    ("10111", "X", "/"), ("01110", "C", ":"), ("01111", "V", "="), ("10011", "B", "?"), ("00110", "N", ","),
    ("00111", "M", "."),
]
SPACE, LF, CR, FIGS, LTRS = "00100", "01000", "00010", "11011", "11111"
letters = {l: c for c, l, _ in ITA2}
figures = {f: c for c, _, f in ITA2 if f}

TEXT = ("ZCZC\r\n"
        "FQEN70 EDZW 301200\r\n"
        "SEEWETTERBERICHT FUER NORD- UND OSTSEE\r\n"
        "DEUTSCHE BUCHT: WEST 5 BIS 6, ZEITWEISE 7. SEEGANG 2,5 METER.\r\n"
        "LUFTDRUCK 1012 HPA (FALLEND) - 18/24 = 3+4? 'OK'\r\n"
        "CQ CQ DE DL0XYZ DL0XYZ PSE K\r\n"
        "NNNN\r\n")


def encode(text):
    """Codes for the text, starting in letters; returns the codes and the text a receiver prints."""
    codes, shown, figs = [LTRS, LTRS], [], False
    for ch in text:
        if ch == " ":
            codes.append(SPACE)
            shown.append(" ")
            if USOS:
                figs = False
        elif ch in "\r\n":
            codes.append(CR if ch == "\r" else LF)
            if ch == "\n":
                shown.append("\n")
        elif ch in letters:
            if figs:
                codes.append(LTRS)
                figs = False
            codes.append(letters[ch])
            shown.append(ch)
        else:
            if not figs:
                codes.append(FIGS)
                figs = True
            codes.append(figures[ch])
            shown.append(ch)
    return codes, "".join(shown)


out, ref = sys.argv[1], sys.argv[2]
if PARTS == "text":
    codes, shown = encode(TEXT * REPEAT)
    # one element per bit: 0 start (space), 1..5 data, then STOP bits of mark; idle mark before and after
    bounds = [0.0]
    levels = [1]
    t = LEAD
    for c in codes:
        for b in [0] + [int(x) for x in c]:
            levels.append(b)
            bounds.append(t)
            t += 1 / BAUD
        levels.append(1)
        bounds.append(t)
        t += STOP / BAUD
    total = t + TAIL
    n = int(total * FS)
    tt = np.arange(n) / FS
    idx = np.searchsorted(np.array(bounds), tt, side="right") - 1
    mark = np.array(levels, np.int8)[idx] == 1
    upper = mark != REVERSE
    freq = CENTER + np.where(upper, SHIFT / 2, -SHIFT / 2)
    phase = 2 * np.pi * np.cumsum(freq / FS)
    amp = np.full(n, 0.8)
    mark_db = -WEAK - FADE * 0.5 * (1 - np.cos(2 * np.pi * tt / 3.7))
    amp = np.where(mark, amp * 10 ** (mark_db / 20), amp)
    audio = amp * np.sin(phase)
    open(ref, "w").write(shown)
elif PARTS == "carrier":
    n = int(float(opt.get("seconds", 60)) * FS)
    audio = 0.8 * np.sin(2 * np.pi * CENTER * np.arange(n) / FS)
    open(ref, "w").write("")
else:
    n = int(float(opt.get("seconds", 60)) * FS)
    audio = np.zeros(n)
    open(ref, "w").write("")
audio.astype("<f4").tofile(out)
print("%.0f s" % (n / FS))
