# Keeps the key numbering stable: new keys from the sources are appended to keys-order.json.
import sys, os, json
sys.path.insert(0, os.path.dirname(__file__))
from keys import keys
here = os.path.dirname(os.path.abspath(__file__))
order = json.load(open(os.path.join(here, 'keys-order.json'), encoding='utf-8'))
known = {k for k, _ in order}
cur = keys(sys.argv[1])
for k, loc in cur:
    if k not in known: order.append([k, loc]); known.add(k)
json.dump(order, open(os.path.join(here, 'keys-order.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=0)
live = {k for k, _ in cur}
for i, (k, loc) in enumerate(order):
    if len(sys.argv) > 2 and i < int(sys.argv[2]): continue
    print(f'#{i} [{loc}]{"" if k in live else " (UNUSED)"} ' + k.replace('\n', '\\n'))
