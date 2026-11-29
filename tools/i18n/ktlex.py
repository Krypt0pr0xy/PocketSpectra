# Minimal Kotlin lexer for the i18n tools: finds string literals (with templates) and skips comments.
import re

class Lit:
    def __init__(s, start, end, parts, raw):
        s.start, s.end, s.parts, s.raw = start, end, parts, raw  # parts: list of ('t', text) / ('e', exprsrc, start, end)
    def text(s):
        return ''.join(p[1] if p[0] == 't' else '{}' for p in s.parts)

def _skip_ws_comments(src, i):
    return i

def scan(src, i=0, end=None, stop_at_brace=False):
    """Returns (list of Lit, index). Stops at an unmatched '}' when stop_at_brace."""
    n = len(src) if end is None else end
    lits = []
    depth = 0
    while i < n:
        c = src[i]
        if src.startswith('//', i):
            j = src.find('\n', i); i = n if j < 0 else j
        elif src.startswith('/*', i):
            d = 1; i += 2
            while i < n and d:
                if src.startswith('/*', i): d += 1; i += 2
                elif src.startswith('*/', i): d -= 1; i += 2
                else: i += 1
        elif c == "'":
            j = i + 1
            while src[j] != "'":
                j += 2 if src[j] == '\\' else 1
            i = j + 1
        elif src.startswith('"""', i):
            lit, i = _string(src, i, raw=True); lits.append(lit)
        elif c == '"':
            lit, i = _string(src, i, raw=False); lits.append(lit)
        elif c == '{':
            depth += 1; i += 1
        elif c == '}':
            if depth == 0 and stop_at_brace:
                return lits, i
            depth -= 1; i += 1
        else:
            i += 1
    return lits, i

def _string(src, i, raw):
    start = i
    q = '"""' if raw else '"'
    i += len(q)
    parts = []
    buf = ''
    while True:
        if raw and src.startswith('"""', i) and not src.startswith('""""', i):
            i += 3; break
        c = src[i]
        if not raw and c == '"':
            i += 1; break
        if not raw and c == '\\':
            buf += src[i:i+2]; i += 2; continue
        if c == '$' and i + 1 < len(src) and src[i+1] == '{':
            if buf: parts.append(('t', buf)); buf = ''
            es = i + 2
            inner, j = scan(src, es, stop_at_brace=True)
            parts.append(('e', src[es:j], es, j, inner))
            i = j + 1; continue
        if c == '$' and i + 1 < len(src) and (src[i+1].isalpha() or src[i+1] == '_'):
            m = re.match(r'[A-Za-z_][A-Za-z0-9_]*', src[i+1:])
            if buf: parts.append(('t', buf)); buf = ''
            parts.append(('e', m.group(0), i + 1, i + 1 + len(m.group(0)), []))
            i += 1 + len(m.group(0)); continue
        buf += c; i += 1
    if buf: parts.append(('t', buf))
    return Lit(start, i, parts, raw), i

def all_lits(src):
    """Outermost literals plus, recursively, the ones inside template expressions."""
    out = []
    def rec(lits):
        for l in lits:
            out.append(l)
            for p in l.parts:
                if p[0] == 'e': rec(p[4])
    rec(scan(src)[0])
    return out
