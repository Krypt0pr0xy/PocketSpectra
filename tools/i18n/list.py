import sys, os, re
sys.path.insert(0, os.path.dirname(__file__))
from ktlex import scan
root = sys.argv[1]
for dp, _, fs in os.walk(root):
    for f in sorted(fs):
        if not f.endswith('.kt'): continue
        p = os.path.join(dp, f); src = open(p, encoding='utf-8').read()
        def rec(lits, depth):
            for l in lits:
                t = l.text()
                line = src.count('\n', 0, l.start) + 1
                ctx = src[max(0, l.start-30):l.start].replace('\n', ' ')
                print(f"{os.path.relpath(p, root)}:{line}\t{'  '*depth}{ctx[-30:]!s:>30} | {t!r}")
                for q in l.parts:
                    if q[0] == 'e': rec(q[4], depth+1)
        rec(scan(src)[0], 0)
