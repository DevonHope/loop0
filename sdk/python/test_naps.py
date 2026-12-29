"""Naps, nights in parts, and the day a sleep belongs to: python3 test_naps.py. With --write it renews ../naps.json, which the JavaScript and Dart kits must reproduce.
--random N prints N random logs with the answers of this kit; the Dart test asks for them."""
import json, os, random, subprocess, sys, time
from pathlib import Path
from types import SimpleNamespace as Rec
from loop0.scores import need_after_naps, night, sleep, sleep_days, sleeps
HERE = Path(__file__).resolve().parent; FIX = HERE.parent / 'naps.json'; MON = 1766966400      # Monday 29 December 2025, 00:00 UTC
NAMES = ('start', 'end', 'asleep_min', 'in_bed_min', 'hrv_ms', 'rest_bpm')
def minutes(runs):
    """a log from [time, minutes, pulse x 10, variability, flags]. Pulse and variability go up and down a little"""
    return [Rec(time=t + 60 * k, hr_x10=h and h + k * 7 % 11, rmssd_ms=v and v + k % 5, flags=f) for t, n, h, v, f in runs for k in range(n)]
def zone_of(steps): return lambda t: next(z for a, z in reversed(steps) if a <= t)      # [[from, minutes east of UTC], ...]
def clock(text, day=0): h, m = text.split(':'); return 60 * (1440 * day + 60 * int(h) + int(m))
def worn(*asleep, t0=MON - 86400, days=3, off=(), zone=0):
    """days of minutes on the wrist, asleep from and to these times. The band sees a sleep 5 minutes late, so the flag starts 5 minutes in"""
    out = []; at = lambda x: t0 - 60 * zone + x
    for m in range(days * 1440):
        t = at(60 * m)
        if any(at(a) <= t < at(b) for a, b in off): continue
        f = 2 | (64 if any(at(a) + 300 <= t < at(b) for a, b in asleep) else 0); h = 520 if f & 64 else 700
        if out and out[-1][4] == f and t == out[-1][0] + 60 * out[-1][1]: out[-1][1] += 1
        else: out.append([t, 1, h, 45, f])
    return out
def cases():
    c = clock; UTC = [[0, 0]]
    yield 'the issue: 00:00 to 05:00, and a nap from 14:00 to 15:30', worn((c('0:00', 1), c('5:00', 1)), (c('14:00', 1), c('15:30', 1)), (c('23:00', 1), c('5:15', 2))), UTC
    yield 'the issue: 23:00 to 03:00 and 05:00 to 08:00', worn((c('23:00'), c('3:00', 1)), (c('5:00', 1), c('8:00', 1))), UTC
    yield 'the issue: 15:00 to 23:00', worn((c('15:00', 1), c('23:00', 1))), UTC
    yield 'the second part is the longer one', worn((c('23:00'), c('1:30', 1)), (c('3:30', 1), c('8:00', 1))), UTC
    yield 'asleep on the sofa before midnight, then in bed', worn((c('21:00'), c('22:30')), (c('0:10', 1), c('7:00', 1))), UTC
    yield 'a nap after midnight, long before the night', worn((c('0:30', 1), c('2:30', 1)), (c('6:30', 1), c('12:00', 1))), UTC
    yield 'two naps', worn((c('0:00', 1), c('6:00', 1)), (c('11:00', 1), c('12:10', 1)), (c('16:00', 1), c('17:30', 1)), (c('23:30', 1), c('4:00', 2))), UTC
    yield 'naps longer than the need: the floor', worn((c('0:00', 1), c('7:30', 1)), (c('11:00', 1), c('18:20', 1)), (c('22:00', 1), c('23:30', 1))), UTC
    yield 'two sleeps of the same length', worn((c('0:00', 1), c('4:00', 1)), (c('12:00', 1), c('16:00', 1)), (c('23:00', 1), c('4:00', 2))), UTC
    yield 'the same length, two hours apart', worn((c('0:00', 1), c('4:00', 1)), (c('6:00', 1), c('10:00', 1))), UTC
    yield 'on shift: asleep 09:00 to 16:00, a nap in the evening', worn((c('9:00'), c('16:00')), (c('20:00'), c('21:15')), (c('9:30', 1), c('15:00', 1))), UTC
    yield 'a nap, then no night: not kept for the one after', worn((c('0:00'), c('7:00')), (c('14:00'), c('15:30')), (c('23:00', 1), c('6:00', 2)), off=[(c('18:00'), c('20:00', 1))]), UTC
    yield 'a nap that still goes on when the log ends', worn((c('0:00'), c('7:00')), (c('14:00'), c('16:00')), days=1, off=[(c('15:20'), c('24:00'))]), UTC
    yield 'an hour on the charger in the night, band off for the asleep flag', worn((c('23:00'), c('2:00', 1)), (c('3:30', 1), c('7:00', 1)), off=[(c('2:00', 1), c('3:20', 1))]), UTC
    yield 'a nap of 59 minutes', worn((c('0:00'), c('7:00')), (c('14:00'), c('14:59'))), UTC
    yield 'just under and just over three hours apart', worn((c('0:00'), c('5:00')), (c('7:59'), c('9:30')), (c('0:00', 1), c('5:00', 1)), (c('8:01', 1), c('9:30', 1))), UTC
    yield 'ends at midnight', worn((c('16:00'), c('24:00'))), UTC
    # New York 2026: 8 March 07:00 UTC an hour forward, 1 November 06:00 UTC an hour back
    for name, change, a, b in (('forward', 1772953200, -300, -240), ('back', 1793512800, -240, -300)):
        yield f'the night the clocks go {name}, and a nap', worn((c('4:00'), c('12:00')), (c('19:00'), c('20:30')), (c('4:00', 1), c('11:00', 1)), t0=change // 86400 * 86400), [[0, a], [change, b]]
    yield 'up at half past midnight on the day after the clocks went forward', worn((c('24:00'), c('4:30', 1)), t0=1772953200 // 86400 * 86400), [[0, -300], [1772953200, -240]]
    yield 'a flight from Tokyo to Los Angeles: two sleeps end on the same date', worn((c('14:00'), c('22:00')), (c('12:00', 1), c('17:00', 1)), t0=MON - 86400), [[0, 540], [MON, -480]]
    yield 'restarted in the night, clock set again two hours later', [[MON - 7200, 240, 520, 45, 66], [0, 120, 520, 45, 66], [MON - 7200 + 60 * 360, 180, 520, 45, 66]], UTC
    yield 'clock set back two hours in the night', [[MON - 7200, 240, 520, 45, 66], [MON - 7200 + 7200, 200, 520, 45, 66]], UTC
    yield 'never told the time', [[0, 400, 520, 45, 66]], UTC
    yield 'no pulse', [[MON, 300, 0, 0, 66]], UTC
    yield 'empty', [], UTC
def brief(n): return n and [n[k] for k in NAMES]
def answer(runs, steps, need):
    rec = minutes(runs)
    return dict(night=brief(night(rec)), sleeps=[brief(n) for n in sleeps(rec)],
        days=[dict(d, **{k: [brief(n) for n in d[k]] for k in ('parts', 'naps', 'naps_before')}, night=brief(d['night'])) for d in sleep_days(rec, need, zone_of(steps))])
def chance(count, seed):
    """random logs: sleeps and pauses of any length, the band off, restarts, a clock that jumps back, minutes without a pulse, journeys"""
    g = random.Random(seed)
    for i in range(count):
        t = MON + 60 * g.randrange(3000); runs = []; need = g.choice((300, 465, 465, 540, 660))
        for _ in range(g.randrange(1, 40)):
            n = g.choice((g.randrange(1, 90), g.randrange(50, 75), g.randrange(100, 560))); kind = g.random()
            if kind < .5: runs.append([t, n, g.choice((0, 480, 530, 610)), g.choice((0, 30, 55)), 66])
            elif kind < .85: runs.append([t, n, 720, 0, 2])
            elif kind > .98: t -= 60 * g.randrange(1, 300); continue
            t += 60 * n + g.choice((0, 0, 0, 20))
            if g.random() < .03: runs.append([0, g.randrange(20, 200), 500, 40, 66])
        steps = [[0, g.choice((-480, -300, 0, 330, 345, 540))]] + sorted([MON + 60 * g.randrange(20000), g.choice((-480, 60, 330, 720))] for _ in range(g.randrange(3)))
        yield dict(name=f'random {i}', log=runs, zone=steps, need=need, **answer(runs, steps, need))
def check():
    out = [dict(name=n, log=r, zone=z, need=465, **answer(r, z, 465)) for n, r, z in cases()]; by = {o['name']: o['days'] for o in out}
    def see(start): return [(d['day'][5:], d['asleep_min'], d['need_min'], d['score'], [x[2] for x in d['parts']], [x[2] for x in d['naps']], [x[2] for x in d['naps_before']]) for d in next(v for k, v in by.items() if k.startswith(start))]
    assert see('the issue: 00:00') == [('12-29', 300, 465, 72, [300], [90], []), ('12-30', 375, 375, 100, [375], [], [90])], see('the issue: 00:00')
    assert see('the issue: 23:00') == [('12-29', 420, 465, 92, [240, 180], [], [])], see('the issue: 23:00')
    assert see('the issue: 15:00') == [('12-29', 480, 465, 100, [480], [], [])]
    assert see('the second part') == [('12-29', 420, 465, 92, [150, 270], [], [])] and by['the second part is the longer one'][0]['night'][2] == 270
    assert see('asleep on the sofa') == [('12-29', 500, 465, 100, [90, 410], [], [])]
    assert see('a nap after midnight') == [('12-29', 330, 345, 97, [330], [120], [120])]
    assert see('two naps') == [('12-29', 360, 465, 82, [360], [70, 90], []), ('12-30', 270, 305, 91, [270], [], [70, 90])]
    assert see('naps longer') == [('12-29', 450, 465, 97, [450], [440, 90], [])], see('naps longer')
    assert see('two sleeps of the same') == [('12-29', 240, 465, 61, [240], [240], []), ('12-30', 300, 225, 100, [300], [], [240])]
    assert see('the same length') == [('12-29', 480, 465, 100, [240, 240], [], [])] and by['the same length, two hours apart'][0]['night'][0] == MON
    assert see('on shift') == [('12-28', 420, 465, 92, [420], [75], []), ('12-29', 330, 390, 88, [330], [], [75])]
    assert see('a nap, then no night') == [('12-28', 420, 465, 92, [420], [90], []), ('12-30', 420, 465, 92, [420], [], [])]
    assert see('a nap that still') == [('12-28', 420, 465, 92, [420], [80], [])]
    assert see('an hour on') == [('12-29', 390, 465, 87, [180, 210], [], [])]
    assert see('a nap of 59') == [('12-28', 420, 465, 92, [420], [], [])]
    assert see('just under') == [('12-28', 391, 465, 87, [300, 91], [], []), ('12-29', 300, 465, 72, [300], [89], [])]
    assert see('ends at midnight') == [('12-28', 480, 465, 100, [480], [], [])]
    assert see('the night the clocks go forward') == [('03-08', 480, 465, 100, [480], [90], []), ('03-09', 420, 375, 100, [420], [], [90])]
    assert see('the night the clocks go back') == [('11-01', 480, 465, 100, [480], [90], []), ('11-02', 420, 375, 100, [420], [], [90])]
    assert see('up at half past') == [('03-09', 270, 465, 66, [270], [], [])], see('up at half past')      # 23:30 on the 8th by the old clock
    assert see('a flight') == [('12-29', 480, 465, 100, [480], [300], [])] and see('clock set back') == [('12-29', 440, 465, 96, [240, 200], [], [])]
    assert see('restarted in')[0][1] == 420 and len(by['restarted in the night, clock set again two hours later']) == 1
    assert not by['never told the time'] and not by['empty'] and next(o for o in out if o['name'] == 'never told the time')['night'][2] == 400
    for o in out + list(chance(400, 5)): rules(o)
    assert [need_after_naps(465, x) for x in (0, 90, 404, 405, 406, 5000)] == [465, 375, 61, 60, 60, 60] and need_after_naps(30, 90) == 30
    if '--write' in sys.argv: FIX.write_text(json.dumps(dict(about='minute logs with naps, nights in parts, shifts and journeys. log: [time, minutes, bpm x 10, variability, flags]; minute k has bpm x 10 + k * 7 % 11 and variability + k % 5, where they are not 0. '
        'zone: [from, minutes east of UTC]. Then what night(), sleeps() and sleep_days() must give; a sleep is ' + ', '.join(NAMES) + '. Written by sdk/python/test_naps.py --write', cases=out), separators=(',', ':')))
    assert json.loads(FIX.read_text())['cases'] == json.loads(json.dumps(out)), 'the shared examples'
    return len(out)
def rules(o):
    """what must hold for every log"""
    s, d, need = o['sleeps'], o['days'], o['need']; told = [n for n in s if n[0] >= 1700000000]
    assert o['night'] == (max(s, key=lambda n: n[2]) if s else None) and all(n[2] >= 60 for n in s), o['name']
    assert sorted(n for x in d for n in x['parts'] + x['naps']) == sorted(told), 'every sleep is on one day, once'
    kept = [n for x in d for n in x['naps_before']]; naps = [n for x in d for n in x['naps']]; assert all(kept.count(n) <= naps.count(n) for n in kept), 'no nap counts twice'
    assert len({x['day'] for x in d}) == len(d)
    for x in d:
        assert x['night'] in x['parts'] and x['night'][2] == max(n[2] for n in x['parts'] + x['naps']) and 0 <= x['score'] <= 100 and min(60, need) <= x['need_min'] <= need, x
        assert x['asleep_min'] == sum(n[2] for n in x['parts']) and all(0 <= x['night'][0] - n[1] <= 86400 for n in x['naps_before'])
        assert x['score'] >= sleep(x['night'][2], need, x['night'][3]), 'other sleep never makes the score lower than that of the night alone'
        if x['asleep_min'] + sum(n[2] for n in x['naps_before']) >= need: assert x['score'] >= 80, 'who slept enough in all has every point for length'
JS = """import { night, sleeps, sleepDays } from './scores.js'; let t = ''; for await (const c of process.stdin) t += c;
const brief = (n) => n && [n.start, n.end, n.asleepMin, n.inBedMin, n.hrvMs, n.restBpm], all = (v) => v.map(brief);
console.log(JSON.stringify(JSON.parse(t).map((c) => { const log = c.log.flatMap(([a, n, h, v, f]) => Array.from({ length: n }, (_, k) => ({ time: a + 60 * k, hr_x10: h && h + (k * 7) % 11, rmssd_ms: v && v + (k % 5), flags: f })));
  return { night: brief(night(log)), sleeps: all(sleeps(log)), days: sleepDays(log, c.need, (u) => c.zone.findLast((z) => z[0] <= u)[1]).map((d) => ({ day: d.day, night: brief(d.night), parts: all(d.parts), naps: all(d.naps), naps_before: all(d.napsBefore), asleep_min: d.asleepMin, in_bed_min: d.inBedMin, need_min: d.needMin, score: d.score })) }; })))"""
if __name__ == '__main__':
    if '--random' in sys.argv: print(json.dumps(list(chance(int(sys.argv[sys.argv.index('--random') + 1]), 11)))); sys.exit()
    n = check(); logs = list(chance(400, 3))
    p = subprocess.run(['node', '--input-type=module', '-e', JS], input=json.dumps(logs), capture_output=True, text=True, cwd=HERE.parent / 'js'); assert p.returncode == 0, p.stderr[-900:]
    for c, q in zip(logs, json.loads(p.stdout), strict=True): assert {k: c[k] for k in q} == q, (c['name'], q)
    long = minutes(worn(*[(clock('23:00', d), clock('6:30', d + 1)) for d in range(199)], *[(clock('14:00', d), clock('15:30', d)) for d in range(0, 199, 3)], days=200)); a = time.perf_counter(); d = sleep_days(long, 465, 0); a = time.perf_counter() - a
    assert (len(d), sum(len(x['naps_before']) for x in d)) == (200, 66) and a < 10, (len(d), a)      # the nap of the first day has no night beside it, so it is the longest sleep of that day
    assert [x['day'] for x in sleep_days(minutes([[MON, 100, 520, 45, 66]]), 465, 0)] == ['2025-12-29'] == [x['day'] for x in sleep_days(minutes([[MON + 43200, 100, 520, 45, 66]]), 465)], 'a zone may be one number, or left out for that of this computer'
    print(f'naps: passed. {n} days with naps, nights in parts, shifts, clock changes and journeys; Python and JavaScript agree on {len(logs)} random logs; 200 days take {a:.2f} s')
