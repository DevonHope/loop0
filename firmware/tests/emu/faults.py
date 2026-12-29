#!/usr/bin/env python3
"""Every part dead, one at a time and together, on the real drivers: the band must reach its main loop, keep it turning and never restart for ever.
faults.py [NAME of a build] [only these words]. Some faults may cost restarts, but a counted number: see MAY."""
import re, sys
from concurrent.futures import ThreadPoolExecutor
from run import run
SPI = 'afe', 'nand', 'nor', 'imu'; I2C = 'gauge', 'temp', 'motor', 'light'
CASES = [(f'{p} {m}', f'0:fault {p} {m}', True) for p in SPI for m in ('ones', 'zeros', 'nack')] + [(f'{p} {m}', f'0:fault {p} {m}', True) for p in I2C for m in ('nack', 'ones', 'zeros')]
CASES += [('charger nack, on the pack', '0:pack 1;0:fault charger nack', True), ('charger zeros, on the pack', '0:pack 1;0:fault charger zeros', True), ('charger ones, on the pack', '0:pack 1;0:fault charger ones', True),
          ('I2C clock held for ever', '0:fault temp stuck', True), ('I2C data held', '0:fault temp held', True), ('I2C clock held, on the pack', '0:pack 1;0:fault temp stuck', True),
          ('all ones', '0:fault afe,nand,nor,imu ones;0:fault gauge,temp,motor,light,charger nack', True), ('all zeros', '0:fault afe,nand,nor,imu,gauge,temp,motor,light,charger zeros', True),
          ('all SPI errors, I2C held', '0:fault afe,nand,nor,imu nack;0:fault temp stuck', True),
          ('log full of rubbish', '0:rubbish', True), ('log all zeros', '0:logzeros', True), ('pairing memory rubbish', '0:mram -1', True), ('pairing memory zeros', '0:mram 0', True), ('pairing memory not writable', '0:fault mram nack', True)]
LATER = [(f'{p} {m}, after 20 s', f'20:fault {p} {m}', True) for p, m in [(p, m) for p in SPI for m in ('ones', 'zeros', 'nack')] + [('temp', 'stuck'), ('temp', 'held'), ('gauge', 'nack'), ('motor', 'nack')]]
P = '4:call;6:order 3 7;'
LATER += [(f'I2C {m}, lights on', f'{P}10:order 11;10.5:fault temp {m}', True) for m in ('stuck', 'held')] + [('I2C stuck, buzz and lights', f'{P}10:fault temp stuck;12:order 6 1;12.5:order 11;14:pack 1;17:order 6 1', True)]
RADIO = [('radio never gets ready', '0:fault radio silent', True), ('radio says nothing', '0:fault radio hangs', True)]
MAY = {'pairing memory not writable': 1, 'nor ones, after 20 s': 1, 'radio never gets ready': 7, 'radio says nothing': 4} # in 60 to 80 s; the waits between tries grow to a day (revive() in ble.c)
least = {}
def one(c):
    n, s, _ = c; late = 'after' in n; end = 40 if 'I2C' in n or 'stuck' in n or 'held' in n else 80 if late or 'radio' in n else 60
    o = run(NAME, f'{s};{end - 10}:stat;{end - .3}:stacks;{end - .1}:stat;{end}:end', 58)
    for t, size, left in re.findall(r'stack (.+) size (\d+) left (\d+)', o): least[t] = min(least.get(t, (9e9,)), (int(left), int(size), n))
    resets = re.findall(r'RESET \d+, because: (.*)', o); main = re.search(r'the main loop runs, up (\d+)', o); adv = re.search(r'([\d.]+) ADVERTISING', o)
    a = re.findall(r'turns (\d+), longest gap (\d+)', o); rate = (int(a[-1][0]) - int(a[-2][0])) / 9.9 if len(a) > 1 else 0
    gap = max([int(x) for x in re.findall(r'longest without a feed (\d+)', o)] or [9999]) # before main; the watchdog bites after 4000 ms
    good = len(resets) <= MAY.get(n, 0) and main and gap < 2000 and (adv or n in MAY) and (rate > 20 or 'says nothing' in n) and ('FATAL' not in o or n in MAY) and 'TIME IS UP' not in o
    return f"{'ok  ' if good else 'FAIL'} {n:32} main loop at {int(main[1]) / 1000 if main else -1:6.1f} s, advertising {float(adv[1]) if adv else -1:6.1f} s, {rate:4.1f} turns/s, longest gap {max([int(x[1]) for x in a] or [-1])} ms, resets {len(resets)}" + (f"\n       {resets[0][:330]}" if resets else '') + ('\n       ' + re.search(r'FATAL.*', o)[0][:300] if 'FATAL' in o else '') + (' TIME IS UP' if 'TIME IS UP' in o else '')
if __name__ == '__main__':
    NAME = sys.argv[1] if len(sys.argv) > 1 else 'now'; w = sys.argv[2:]
    with ThreadPoolExecutor(2) as p:
        bad = 0
        for l in p.map(one, [c for c in CASES + LATER + RADIO if not w or any(x in c[0] for x in w)]): print(l, flush=True); bad += l.startswith('FAIL')
    print('least stack left over all of these:')
    for t, (left, size, n) in sorted(least.items(), key=lambda x: x[1][0] / x[1][1]): print(f'  {t:18} {left:5} of {size:5} free, {100 * left // size:3} %   ({n})')
    print(f'{bad} of them fail'); sys.exit(bad > 0)
