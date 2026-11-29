# Decides which string literals are user-visible text. Prints kept ones (file:line | text).
import sys, os, re
sys.path.insert(0, os.path.dirname(__file__))
from ktlex import scan

SKIP_CALL = re.compile(r'(AppLog\.[iwed]|Log\.[iwed]|Regex|SimpleDateFormat|File|SuppressLint|OptIn|startsWith|endsWith|contains|removePrefix|removeSuffix|setRequestProperty|getAttributeValue|thread|getSharedPreferences|getString|getInt|getLong|getBoolean|getFloat|putString|putInt|putLong|putBoolean|putFloat|optString|optInt|optDouble|optLong|optBoolean|optJSONArray|optJSONObject|has|getJSONObject|getJSONArray|put|split|replace|loadLibrary|Diagnostics\.record|setType|MediaSession|newWakeLock|createWifiLock|equals|indexOf|substringAfter|substringBefore|toRegex|Uri\.parse|parse|getColumnIndex|query)\s*\(\s*(\w+\s*=\s*)?$')
SKIP_FILES = {'AppLog.kt', 'Diagnostics.kt', 'sdr/UsbConnector.kt', 'sdr/ToolProcess.kt', 'sdr/Calibration.kt', 'sat/Sgp4.kt', 'data/OfflineData.kt', 'PocketSpectraApp.kt'}

def ui_like(t):
    words = re.findall(r'[A-Za-zÄÖÜäöüß]{2,}', t.replace('{}', ' '))
    if not words: return False
    if re.fullmatch(r'[a-z_][A-Za-z0-9_.]*', t): return False
    if re.fullmatch(r'[A-Z0-9_]+', t): return False
    if re.match(r'(https?://|--|-[a-zA-Z]$|\.|lib\{\}|%)', t) and ' ' not in t.strip(): return False
    if re.fullmatch(r'[\w.{}-]+\.(json|png|txt|bmp|so|cu8|wav|tsv|bin|raw|iq)', t): return False
    return True

def in_log(src, pos):
    # inside an AppLog/Log call (possibly nested in a template): find enclosing call names
    depth = 0; i = pos - 1
    while i >= 0 and pos - i < 2000:
        c = src[i]
        if c == ')': depth += 1
        elif c == '(':
            if depth == 0:
                m = re.search(r'(AppLog\.[iwed]|Log\.[iwed]|Diagnostics\.record)\s*$', src[max(0, i-30):i])
                if m: return True
            else: depth -= 1
        elif c == '\n' and src[max(0,i-1)] == '\n': break
        i -= 1
    return False

def decide(rel, src, l):
    t = l.text()
    if rel in SKIP_FILES: return False
    if not ui_like(t): return False
    before = src[max(0, l.start-80):l.start]
    if SKIP_CALL.search(before): return False
    after = src[l.end:l.end+200]
    if re.match(r'\s*(,\s*"[^"\n]*"\s*)*->', after): return False   # when-branch condition
    if re.search(r'(==|!=)\s*$', before) or re.match(r'\s*(==|!=)', after): return False
    if re.search(r'\b(const val \w+|TAG)\s*=\s*$', before): return False
    if in_log(src, l.start): return False
    return True

def walk(root):
    for dp, _, fs in os.walk(root):
        for f in sorted(fs):
            if f.endswith('.kt'):
                p = os.path.join(dp, f)
                yield os.path.relpath(p, root), p

if __name__ == '__main__':
    root = sys.argv[1]
    for rel, p in walk(root):
        src = open(p, encoding='utf-8').read()
        def rec(lits):
            for l in lits:
                if decide(rel, src, l):
                    print(f"{rel}:{src.count(chr(10), 0, l.start)+1} | {l.text()}")
                for q in l.parts:
                    if q[0] == 'e': rec(q[4])
        rec(scan(src)[0])
