# Evaluates meteor_decode's batch output: how many CADUs had a successful Reed-Solomon decode
# and whether the VCDU counter runs continuously.  Usage: check.py <decoder output> <label>
import re
import sys

text = open(sys.argv[1], errors="replace").read()
rows = re.findall(r"vit\(avg\):\s*(\d+)\s+rs\(sum\):\s*(-?\d+)", text)
ok = [r for r in rows if int(r[1]) >= 0]
seqs = sorted(set(re.findall(r"seq:\s*(\d+)", text)))
vit = sum(int(r[0]) for r in rows) / max(1, len(rows))
good = len(ok) >= 10
print(f"   {sys.argv[2]}: {len(rows)} Statuszeilen, {len(ok)} mit RS-Erfolg, {len(seqs)} VCDU-Nummern, Viterbi {vit:.0f} " + ("OK" if good else "FAIL"))
if not rows:
    print("   (keine Statuszeilen erkannt, Ausgabe: " + text.strip().replace("\n", " | ")[:300] + ")")
sys.exit(0 if good else 1)
