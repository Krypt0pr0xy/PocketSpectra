# Lists the translation keys in the app sources: first string argument of tr(...) and N(...).
# usage: keys.py <src root>  -> prints JSON list [[key, "file:line"], ...] in source order
import sys, os, re, json
sys.path.insert(0, os.path.dirname(__file__))
from ktlex import all_lits
from rewrite import unesc

def keys(root):
    out, seen = [], set()
    for dp, _, fs in sorted(os.walk(root)):
        for f in sorted(fs):
            if not f.endswith('.kt'): continue
            p = os.path.join(dp, f); src = open(p, encoding='utf-8').read()
            for l in sorted(all_lits(src), key=lambda l: l.start):
                if re.search(r'(?<![\w.])(tr|N)\(\s*$', src[max(0, l.start-6):l.start]) and not l.raw:
                    if any(q[0] == 'e' for q in l.parts):
                        raise SystemExit(f'template in key at {p}:{src.count(chr(10),0,l.start)+1}')
                    k = unesc(l.text())
                    if k not in seen:
                        seen.add(k); out.append([k, f'{os.path.relpath(p, root)}:{src.count(chr(10),0,l.start)+1}'])
    return out

if __name__ == '__main__':
    json.dump(keys(sys.argv[1]), sys.stdout, ensure_ascii=False, indent=0)
