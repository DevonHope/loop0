#!/usr/bin/env python3
"""The band's real firmware in QEMU, all of it: builds, cold start, the 0.13.0 fault as proof that the rig can fail, pairing to ECG through the
real Bluetooth host, the clock's three turns, every dead part (faults.py). About 20 minutes, two at a time. Needs what run.py needs."""
import re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from run import build, host, run
bad = 0
def check(n, ok, more=''):
    global bad; bad += not ok; print('ok  ' if ok else 'FAIL', n, more, flush=True)
WRAP = {'2147410': 'signed 32-bit ms, 24.9 days', '4194230': '32-bit ticks, 48.5 days', '4294890': '32-bit ms, 49.7 days', '5184000': '60 days'}
if 'only-run' not in sys.argv:
    build('now'); build('old', True); host()
    for s in WRAP: build('c' + s, False, [f'-DCONFIG_RIG_CLOCK_S={s}'])
o = run('old', '25:end'); check('the 0.13.0 order restarts for ever, and the rig sees it', o.count('RESET') >= 5 and 'main loop' not in o, f"{o.count('RESET')} restarts in 25 s")
S = '0:worn 0;0:pack 1;4:call;20:pack 0;21:worn 1;23:time;24:order 3 7;66:ecg;67.5:finger 1;98:order 6 1;99:order 11;110:stat;110.1:events;110.2:end'
def story(b):
    o = run(b, S, 100); got = re.search(r'phone got:(.*)', o); ecg = re.search(r' 23:(\d+)', got[1] if got else '')
    return o, 'RESET' not in o and 'FATAL' not in o and 'PAIRED' in o and 'command 4: 0' in o and 'motor plays' in o and ecg and int(ecg[1]) == 156, (got[1] if got else o[-300:])
with ThreadPoolExecutor(2) as p: R = list(p.map(story, ['now'] + ['c' + s for s in WRAP]))
t = {k: float(re.search(r'([\d.]+) +' + w, R[0][0])[1]) for k, w in {'main': 'main starts', 'advertising': 'ADVERTISING', 'light': 'first light', 'motion': 'first motion'}.items()}
check('cold start', t['advertising'] < 4 and t['motion'] < 10, str(t)); check('pairing, streams, 20 s ECG, buzz, lights', R[0][1], R[0][2])
for (o, ok, m), n in zip(R[1:], WRAP.values()): check('the same over the turn of ' + n if 'days' in n and n != '60 days' else 'the same after ' + n, ok, m)
bad += subprocess.run([sys.executable, str(Path(__file__).with_name('faults.py')), 'now']).returncode
print('all passed' if not bad else 'NOT all passed'); sys.exit(bad > 0)
