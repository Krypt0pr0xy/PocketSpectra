# Tone signalling end to end, as the app runs it: the test transmitter (tone_gen.py) -> AnalogRx NFM
# -> PCM tap into one FIFO per tone system (tap_multi) -> one multimon-ng per system with the app's
# arguments (ToneSignals.kt, toneArgs). Every system must print exactly what was sent, at two noise
# levels; a carrier without modulation must give no line in any of them. With the selcall/DTMF
# squelch closed (the app's call squelch before the own call) every system must print the same
# while the speaker stays silent.
# Usage: check.py multimon-ng tap_multi workdir
import os, subprocess, sys, time

MM, TAP, D = sys.argv[1], sys.argv[2], sys.argv[3]
GEN = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'tone_gen.py')
OFFSET = 20000
SYSTEMS = ['DTMF', 'ZVEI1', 'ZVEI2', 'ZVEI3', 'DZVEI', 'PZVEI', 'CCIR', 'EEA', 'EIA', 'DUALTONE']
ALL16 = '0123456789ABCDEF'
# what each system is sent: all 16 tones of its table; PZVEI has 2400 Hz twice (0 and E), so
# multimon-ng never decides between them and neither can be sent
SENT = {s: ALL16 for s in SYSTEMS[1:9]}
SENT['PZVEI'] = '123456789ABCDF'
DTMF_KEYS = '123A456B789C*0#D'


def run(name, noise, segments, closed=False):
    sig = os.path.join(D, name + '.cu8')
    subprocess.run([sys.executable, '-I', GEN, sig, str(OFFSET), str(noise)] + segments, check=True)
    procs, outs, fifos = [], {}, []
    for s in SYSTEMS:
        fifo = os.path.join(D, f'{name}-{s}.fifo')
        if os.path.exists(fifo):
            os.remove(fifo)
        os.mkfifo(fifo)
        fifos.append(fifo)
        out = open(os.path.join(D, f'{name}-{s}.txt'), 'w')
        procs.append(subprocess.Popen([MM, '-q', '-t', 'raw', '-a', s, fifo], stdout=out, stderr=subprocess.DEVNULL))
        outs[s] = out
    time.sleep(0.3)
    tap = subprocess.run([TAP, sig, str(OFFSET)] + (['--closed'] if closed else []) + fifos, capture_output=True, text=True)
    for p in procs:
        p.wait(timeout=30)
    for o in outs.values():
        o.close()
    if tap.returncode != 0:
        print('   FAIL ' + tap.stdout.strip())
        sys.exit(1)
    res = {}
    for s in SYSTEMS:
        with open(os.path.join(D, f'{name}-{s}.txt')) as f:
            res[s] = [l.strip() for l in f if l.strip()]
    return tap.stdout.strip(), res


def main():
    fails = 0
    segments = ['DTMF:' + DTMF_KEYS] + [f'{s}:{SENT[s]}' for s in SYSTEMS[1:9]] + ['DUALTONE:5', 'DUALTONE:7']
    for noise in (0.05, 0.25):
        audio, res = run(f'all{noise}', noise, segments)
        print(f'   noise {noise}: {audio}')
        for s in SYSTEMS:
            lines = res[s]
            if s == 'DTMF':
                got = ''.join(l[len('DTMF: '):] for l in lines if l.startswith('DTMF: '))
                ok = got == DTMF_KEYS and len(lines) == len(DTMF_KEYS)
                want = DTMF_KEYS
            elif s == 'DUALTONE':
                got = ' '.join(lines)
                ok = lines == ['DUALTONE: fs4,fs5', 'DUALTONE: fs4,fs7']
                want = 'DUALTONE: fs4,fs5 DUALTONE: fs4,fs7'
            else:
                # the other sets hear tones of this one too (ZVEI1/2/3 and PZVEI share their digits):
                # the sequence sent in this set must be there as one whole line
                got = ' | '.join(lines)
                ok = f'{s}: {SENT[s]}' in lines
                want = f'{s}: {SENT[s]}'
            print(f'   {"OK  " if ok else "FAIL"} {s:8} {want}' + ('' if ok else f'   got: {got}'))
            fails += not ok
        if noise == 0.05:
            audio_c, res_c = run('closed', noise, segments, closed=True)
            same = res_c == res
            print(f'   {"OK  " if same else "FAIL"} call squelch closed: {audio_c}, every system prints the same' + ('' if same else f'   got: {res_c}'))
            fails += not same
    _, res = run('carrier', 0.05, ['NOISE:', 'NOISE:'])
    quiet = all(not v for v in res.values())
    print(f'   {"OK  " if quiet else "FAIL"} carrier without tones: ' + ('no line' if quiet else str({k: v for k, v in res.items() if v})))
    fails += not quiet
    if fails:
        print(f'   TONE SIGNALLING FAIL ({fails})')
        sys.exit(1)
    print('   OK   DTMF, ZVEI1/2/3, DZVEI, PZVEI, CCIR, EEA, EIA, dual tones through the NFM tap')


main()
