#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Decodes recordings of FT8/FT4 slots with ft8_file and compares them with the lists WSJT-X
gave for them (same name, .txt, lines "HHMMSS SNR DT FREQ ~ TEXT"), as the samples of ft8_lib
(test/wav) come. The recordings are not part of this repository.
Usage: compare.py <ft8_file program> <folder> [-ft4] [-radio]"""
import pathlib
import statistics
import subprocess
import sys

tool, folder, flags = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3:]


def rows(text):
    out = {}
    for line in text.splitlines():
        head, sep, msg = line.partition("~")
        f = head.split()
        if not sep or len(f) < 4:
            continue
        # the lists carry the country after the message, separated by several blanks
        msg = msg.strip().split("   ")[0].strip()
        out[msg] = (float(f[1]), float(f[2]), float(f[3]))
    return out


want = got = hit = 0
d_snr, d_dt, d_f, extra = [], [], [], []
for txt in sorted(folder.rglob("*.txt")):
    wav = txt.with_suffix(".wav")
    if not wav.exists():
        continue
    exp = rows(txt.read_text(errors="replace"))
    dec = rows(subprocess.run([tool, *flags, str(wav)], capture_output=True, text=True).stdout)
    want += len(exp)
    got += len(dec)
    for msg, (snr, dt, f) in dec.items():
        if msg in exp:
            hit += 1
            d_snr.append(snr - exp[msg][0])
            d_dt.append(dt - exp[msg][1])
            d_f.append(f - exp[msg][2])
        else:
            extra.append(f"{wav.name}: {msg}")
    print(f"{wav.relative_to(folder)}: {sum(m in exp for m in dec)} of {len(exp)}, {sum(m not in exp for m in dec)} not in the list")
print(f"total: {hit} of {want} ({100 * hit / max(want, 1):.1f} %), decoded {got}, not in the lists {len(extra)}")
if hit > 1:
    print(f"SNR against the list: mean {statistics.mean(d_snr):+.1f} dB, deviation {statistics.pstdev(d_snr):.1f} dB")
    print(f"DT: mean {statistics.mean(d_dt):+.2f} s, deviation {statistics.pstdev(d_dt):.2f} s; "
          f"frequency: mean {statistics.mean(d_f):+.1f} Hz, deviation {statistics.pstdev(d_f):.1f} Hz")
for e in extra:
    print("  not in the list:", e)
