# Lists literals that look German but are neither tr()/N() keys nor log/diagnostics texts.
import sys, os, re
sys.path.insert(0, os.path.dirname(__file__))
from ktlex import all_lits
from classify import in_log
STOP = set('und der die das mit nicht ein eine für von auf ist zu im bei oder wird werden kein keine aus nach vor über unter noch nur auch alle zum zur den dem des sich sind ohne wie mehr bis gerade zuletzt etwa ca empfangen'.split())
root = sys.argv[1]
for dp, _, fs in sorted(os.walk(root)):
    for f in sorted(fs):
        if not f.endswith('.kt') or f in ('Diagnostics.kt', 'AppLog.kt'): continue
        p = os.path.join(dp, f); src = open(p, encoding='utf-8').read()
        for l in all_lits(src):
            if re.search(r'(?<![\w.])(tr|N)\(\s*$', src[max(0, l.start-6):l.start]): continue
            t = l.text()
            words = re.findall(r'[A-Za-zÄÖÜäöüß]+', t)
            if not words: continue
            if re.search(r'[äöüÄÖÜß]', t) or any(w.lower() in STOP for w in words) or re.fullmatch(r'[a-zäöü]{4,}(end|t|en|ung|lich)', t):
                if in_log(src, l.start) or re.search(r'Regex\(\s*$', src[max(0,l.start-10):l.start]): continue
                print(f'{os.path.relpath(p, root)}:{src.count(chr(10),0,l.start)+1} | {t}')
