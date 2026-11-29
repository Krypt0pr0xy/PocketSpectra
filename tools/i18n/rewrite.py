# Wraps user-visible string literals in tr("…{0}…", args) and collects the keys.
# usage: rewrite.py <src root> <keys out> [--dry]
import sys, os, re, json
sys.path.insert(0, os.path.dirname(__file__))
from ktlex import scan
from classify import decide as base_decide, walk

UNITS = set('MHz kHz Hz GHz dB dBFS dBm km cm mm ms kn ft min hPa bar lx ppm GB MB KB kB Mbit sym bps Baud mbit dBc'.split())
NEUTRAL_EXACT = {'osmdroid API', 'ProduceStateDoesNotAssignValue', 'application/json', 'text/plain', 'audio/*',
                 'application/octet-stream', 'audio/wav', 'Pocket Spectra', 'PocketSpectra-Android'}

def neutral(t):
    if t in NEUTRAL_EXACT or t.startswith('PocketSpectra'): return True
    if '\\\\s' in t or '\\\\d' in t or '\\\\(' in t: return True          # regex
    if re.fullmatch(r'[a-z0-9{}/_.*-]+', t): return True                  # slugs, paths, keys
    words = re.findall(r'[A-Za-zÄÖÜäöüßµλ]{2,}', t.replace('{}', ' '))
    return all(w in UNITS or not re.search(r'[a-zäöüß]', w) or re.fullmatch(r'[A-Z]+[a-z]?[A-Z0-9]*', w) and len(w) <= 4 and w not in ('Ton', 'Aus', 'Alle', 'Auto', 'Code', 'Wind', 'Port', 'Mal') for w in words)

def decide(rel, src, l):
    return base_decide(rel, src, l) and not neutral(l.text())

def unesc(s):
    return re.sub(r'\\(.)', lambda m: {'n': '\n', 't': '\t', 'r': '\r'}.get(m.group(1), m.group(1)), s)

def render(rel, src, lits_group, keys):
    """lits_group: consecutive literals joined with '+'. Returns replacement code."""
    text, args = '', []
    for l in lits_group:
        for p in l.parts:
            if p[0] == 't':
                text += p[1]
            else:
                text += '{%d}' % len(args)
                args.append(rewrite_range(rel, src, p[2], p[3], p[4], keys))
    key = unesc(text)
    keys.setdefault(key, f'{rel}:{src.count(chr(10), 0, lits_group[0].start)+1}')
    return 'tr("' + text + '"' + ''.join(', ' + a.strip() for a in args) + ')'

def rewrite_range(rel, src, a, b, lits, keys):
    """Source between a and b with the given literals (sorted) rewritten."""
    out, pos, i = [], a, 0
    while i < len(lits):
        l = lits[i]
        if l.raw or not decide(rel, src, l):
            # keep the literal, but its template expressions may hold texts
            out.append(src[pos:l.start]); out.append(rewrite_lit_inner(rel, src, l, keys)); pos = l.end; i += 1
            continue
        group = [l]
        while i + 1 < len(lits) and re.fullmatch(r'\s*\+\s*', src[group[-1].end:lits[i+1].start]) \
                and not lits[i+1].raw and decide(rel, src, lits[i+1]):
            i += 1; group.append(lits[i])
        out.append(src[pos:l.start]); out.append(render(rel, src, group, keys)); pos = group[-1].end; i += 1
    out.append(src[pos:b])
    return ''.join(out)

def rewrite_lit_inner(rel, src, l, keys):
    s, pos = [], l.start
    for p in l.parts:
        if p[0] == 'e' and p[4]:
            s.append(src[pos:p[2]]); s.append(rewrite_range(rel, src, p[2], p[3], p[4], keys)); pos = p[3]
    s.append(src[pos:l.end])
    return ''.join(s)

if __name__ == '__main__':
    root, keysOut = sys.argv[1], sys.argv[2]
    dry = '--dry' in sys.argv
    keys = {}
    for rel, p in walk(root):
        src = open(p, encoding='utf-8').read()
        lits = scan(src)[0]
        before = len(keys)
        n0 = sum(1 for _ in keys)
        new = rewrite_range(rel, src, 0, len(src), lits, keys)
        if new != src:
            if 'import app.pocketspectra.i18n.tr' not in new and not rel.startswith('i18n/'):
                new = re.sub(r'^(package [^\n]+\n)', r'\1\nimport app.pocketspectra.i18n.tr\n', new, count=1, flags=re.M)
            if not dry: open(p, 'w', encoding='utf-8').write(new)
    json.dump(keys, open(keysOut, 'w', encoding='utf-8'), ensure_ascii=False, indent=0)
    print(len(keys), 'keys')
