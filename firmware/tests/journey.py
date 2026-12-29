"""A band's life, from the first pairing to a night's sleep: the band's whole firmware (whole_band.c) on one side, the Python kit on the
other, a made-up wearer and radio in between. The app and the firmware update go the same way in app/phone/test/whole_band_test.dart.
    make whole && python3 journey.py [name ...]
    python3 journey.py chaos 0 24      random faults, hours of them, a different day for each number
    python3 journey.py fifty_days      ten minutes
Nothing here was measured on a person or over the air."""
import asyncio, math, os, re, struct, sys, tempfile, time, traceback
from pathlib import Path
from whole import HERE, Whole
sys.path.insert(0, str(HERE / '../../sdk/python'))
import loop0
from loop0 import protocol as P, stages as S
from loop0.scores import night as sleep_of
T0 = 1766700000  # a clock time to set
CASES = []
def case(f): CASES.append(f); return f
def near(a, b, by, what): assert abs(a - b) <= by, f'{what}: {a}, wanted {b} within {by}'
async def fails(code, coro):
    try: await coro
    except loop0.BandError as e: assert e.code == code or code == '*', f'{e.code}, wanted {code}'; return e
    except PermissionError as e: assert code == 'PAIR', e; return e
    raise AssertionError(f'worked, but should fail with {code}')
async def take(gen, seconds, band_seconds=None):
    out, t0 = [], None
    async for v in gen:
        out.append(v); t = getattr(v, 'time', None) or v.uptime_ms / 1000; t0 = t0 or t
        if t - t0 >= seconds: break
    await gen.aclose()
    return out
async def healthy(w, **want):
    s = await w.status()
    for k in 'afe_bad afe_late afe_frames nand_broke dropped'.split(): assert s[k] == 0, f'{k} = {s[k]}'
    assert s['dark_ma'] == 0, 'a light was on that should be dark'
    for k, v in want.items(): assert s[k] == v, f'{k} = {s[k]}, wanted {v}'
    return s
async def learned(w):
    """on the pack for a moment, as every new band is: it learns what 'nothing touches me' looks like. An ECG is refused before"""
    await w.world('wear', 0); await w.world('pack', 1); await w.world('skip', 15); await w.world('pack', 0); await w.world('wear', 1); await w.world('skip', 60)


@case
async def pairing(w):
    await w.world('skip', 3)
    stranger = loop0.Band(w.phone(who=7, pair=False))
    async with stranger as b: await fails('PAIR', b._t.send(loop0.client.encode(1, 1)))   # no health data, no command without pairing
    async with loop0.Band(w.phone(who=1)) as b:
        i = await b.info(); assert i.protocol == P.VERSION and i.time < T0, i
        await b.set_time(T0, 330); near((await b.info()).time, T0, 3, 'clock')
    try:
        async with loop0.Band(w.phone(who=2)): raise AssertionError('a second phone got in')
    except PermissionError: pass
    async with loop0.Band(w.phone(who=1)) as b: assert (await b.info()).time >= T0, 'the first phone still gets in'
    for _ in range(4): await w.world('tap', 2); await w.world('skip', 1.5)
    assert (await w.status())['bond'] == 1, 'four double taps on the arm forget nothing'
    await w.world('pack', 1); await w.world('skip', 12)
    for _ in range(4): await w.world('tap', 2); await w.world('skip', 1.5)
    assert (await w.status())['bond'] == -1, 'on the pack they free the band'
    await w.world('pack', 0); await w.world('skip', 2)
    async with loop0.Band(w.phone(who=2)) as b: await b.info()
    await healthy(w, bond=2)
    return 'one phone only, encrypted, freed by four double taps on the pack'

async def restarted(w, why, wall=20):
    """waits until the band has started again for that reason. Look at `w.known` for how many it has seen"""
    for _ in range(int(wall / .02)):
        if len(w.restarts) > w.known: break
        await asyncio.sleep(.02)
    else: raise AssertionError(f'no restart: {why}')
    got = w.restarts[w.known]; w.known += 1; assert got == why, f'{got}, not {why}'; w.waiting.pop('T', None)
async def next_start(w, why, within):
    """lets time pass until the band starts again. Returns how many seconds it had run"""
    s = await w.status(); n = len(w.restarts); w.put('t', f'skip {within}'.encode())
    for _ in range(1000):
        if len(w.restarts) > n: break
        await asyncio.sleep(.02)
    else: raise AssertionError(f'did not start again within {within} s')
    w.waiting.clear(); assert w.restarts[n:] == [why], w.restarts[n:]   # the answer to the skip is lost with the restart
    await w.world('skip', 2)   # it has started the radio, or failed to
    t = await w.status(); return (t['world'] - t['uptime']) - (s['world'] - s['uptime'])
async def link(w, who):
    """a phone that only connects, and stays"""
    p = w.phone(who=who, pair=False); await p.open(lambda *_: None); return p

@case
async def a_stranger_stays(w):
    """somebody connects and never pairs. There is one link: the owner's phone must get in all the same, and the stranger learns nothing"""
    await w.world('wear', 1); await w.world('skip', 60); w.hr.clear(); w.battery.clear()
    await link(w, 7); await w.world('skip', 110); assert w.gone == 0, 'a new band leaves time to pair'
    assert not w.hr and not w.battery, f'over an open link: {len(w.hr)} heart rates, {len(w.battery)} battery figures'
    await w.world('skip', 15); assert w.gone == 1, 'a stranger keeps a new band for ever'
    async with loop0.Band(w.phone(who=1)) as b: await b.set_time(T0, 0); await take(b.vitals(), 3); assert w.hr, 'the paired phone gets the heart rate'
    await w.world('skip', 2); w.hr.clear(); w.gone = 0; await link(w, 7); await w.world('skip', 28); assert w.gone == 0; await w.world('skip', 5)
    assert w.gone == 1 and not w.hr, 'a stranger keeps the owner out'
    async with loop0.Band(w.phone(who=1)) as b: await b.info(); await w.world('skip', 600); await b.info()
    await healthy(w, bond=1)
    return 'sent off after 30 s when a phone is stored, after two minutes when none is, and saw no pulse'

@case
async def a_small_link(w):
    """a phone that never asks for more than 20 bytes at a time: told so, not left waiting. Nothing is lost once it asks for more"""
    await learned(w)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); await w.world('skip', 600); await w.world('mtu', 23)
        await fails('BUSY', b.info()); await fails('BUSY', b.ecg(10).__anext__()); await b.set_alarm(0)
        await w.world('mtu', 185); log = await b.sync(); assert len(log) >= 10 and not b.missing, len(log); await b.info()
    await healthy(w)
    return 'BUSY for what does not fit, the rest works, and all of it from 72 up'

@case
async def the_radio_does_not_start(w):
    """nobody can reach the band then, so it has to help itself: again after 30 s, then after 10 minutes, and nothing stored gets lost"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await w.world('skip', 600); before = {r.index: r.time for r in await b.sync()}; pages = [p.seq async for p in b.raw_sync()]
    for how in (1, 2, 3):   # it says so at once, a moment later, never
        await w.world('radio', how); await w.world('hang', 100); await next_start(w, 'processor watchdog', 7)
        for wait in (30, 600): near(await next_start(w, 'by itself', wait + 60), wait, 3, f'radio fault {how}: seconds until it starts again')
        await w.world('radio', 0); near(await next_start(w, 'by itself', 3660), 3600, 3, 'third try'); await w.world('skip', 5); assert (await w.status())['advertising'] == 1, how
    async with loop0.Band(w.phone()) as b: after = {r.index: r.time for r in await b.sync()}; more = [p.seq async for p in b.raw_sync()]
    assert before.items() <= after.items() and set(pages) <= set(more), 'minutes or raw pages are gone'
    await w.world('skip', 7200); await healthy(w, bond=1, restarts=12)
    return f'back on its third try, still paired, all {len(before)} minutes and {len(pages)} raw pages there, and quiet afterwards'

@case
async def pairing_memory_unreadable(w):
    """Zephyr does not start the radio then. The band erases that memory and can be paired again; the minutes are elsewhere and stay"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await w.world('skip', 300); before = {r.index: r.time for r in await b.sync()}
    await w.world('settings'); await w.world('hang', 100); await next_start(w, 'processor watchdog', 7); await w.world('skip', 5)
    s = await w.status(); assert s['advertising'] == 1 and s['bond'] == -1, s
    async with loop0.Band(w.phone()) as b: after = {r.index: r.time for r in await b.sync()}
    assert before.items() <= after.items(); await healthy(w, bond=1, restarts=1)
    return 'pair it again and everything is there'

@case
async def pulse(w):
    await w.world('wear', 1); worst = 0
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0)
        for bpm in (45, 62, 90, 135, 170):
            await w.world('heart', bpm, 15); await w.world('skip', 40); w.hr.clear()
            v = []; n = 0; g = b.vitals()   # against the beats of the last 8 s: this heart is never quite steady
            async for x in g:
                n += 1; assert n < 90, f'{bpm}: {len(v)} readings with a pulse in {n} s'
                if x.hr_x10: v.append(abs(x.hr_x10 / 10 - (await w.status())['rate']))
                if len(v) >= 20: break
            await g.aclose(); e = max(v); worst = max(worst, e); assert e < 4, f'{bpm}: off by {e:.1f}'
            assert w.hr and max(abs(h - bpm) for h in w.hr) < 5, 'the standard heart rate service, for gym machines'
        await w.world('wear', 0); await w.world('skip', 30); v = await take(b.vitals(), 5); assert all(x.hr_x10 == 0 for x in v[1:]), 'no old number once it is off the arm'
    await healthy(w)
    return f'45 to 170 bpm through the light chip, worst single reading off by {worst:.1f}'

@case
async def variability(w):
    await w.world('wear', 1); o = []
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0)
        for j in (20, 40, 80):   # beat times wander by j ms: true RMSSD is j times the square root of 2
            await w.world('heart', 60, j); await w.world('skip', 90); h = [x.rmssd_x10 / 10 for x in await take(b.hrv(), 300) if x.rmssd_x10]
            m = sum(h) / len(h); o.append((round(j * 2 ** .5), round(m))); near(m, j * 2 ** .5, max(6, .2 * j * 2 ** .5), 'RMSSD')
    await healthy(w)
    return 'true and read, ms: ' + ', '.join(f'{a} and {b}' for a, b in o)

@case
async def moving(w):
    """arm noise: rather no number than a wrong one, and the steps count"""
    await w.world('wear', 1); await w.world('heart', 75, 15); await w.world('skip', 60)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); await w.world('move', .3); await w.world('skip', 20)
        v = await take(b.vitals(), 30); assert all(x.flags & P.Flag.MOVING for x in v[2:]), 'moving'
        wrong = [x.hr_x10 / 10 for x in v if x.hr_x10 and abs(x.hr_x10 / 10 - 75) > 10]; assert len(wrong) <= len(v) * .1, f'{len(wrong)} of {len(v)} wrong: {wrong[:5]}'
        g = await take(b.motion(), 4); near(len(g), 100, 6, 'motion samples in 4 s'); near(sum(math.sqrt(x.x ** 2 + x.y ** 2 + x.z ** 2) for x in g) / len(g), 1, .15, 'gravity')
        await w.world('move', .003); await w.world('skip', 40); v = [x.hr_x10 / 10 for x in await take(b.vitals(), 10) if x.hr_x10]; near(sum(v) / len(v), 75, 3, 'back to rest')
    await healthy(w)
    return 'at most one reading in ten wrong while the arm shakes, right again at rest'

@case
async def raw_signals(w):
    """what a study needs: every sample of light and motion, from the memory chip, without a gap"""
    await w.world('wear', 1); await w.world('heart', 60, 10)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 1800)
    async with loop0.Band(w.phone()) as b:
        pages = [p async for p in b.raw_sync()]
    ppg = [s for p in pages for s in p.ppg]; acc = [s for p in pages for s in p.acc]; t = [x[0] for x in ppg]; d = [b - a for a, b in zip(t, t[1:])]
    assert len(pages) > 20 and [p.seq for p in pages] == list(range(pages[0].seq, pages[0].seq + len(pages))), 'every page, in order'
    assert len(ppg) > 25 * 1600 and max(d) < .5, f'{len(ppg)} samples of light, longest gap {max(d)}'
    near(len(ppg) / (t[-1] - t[0]), 25, .1, 'samples a second'); near(len(acc), len(ppg), 200, 'samples of motion')
    x = [v[1] for v in ppg[5000:5000 + 25 * 60]]; m = sum(x) / len(x); near(sum(1 for a, c in zip(x, x[1:]) if a >= m > c), 60, 14, 'dips of the light in a minute')
    await healthy(w)
    return f'{len(ppg)} samples of light and {len(acc)} of motion in 30 minutes, {len(pages)} pages, none missing'

@case
async def ecg(w):
    await w.world('wear', 1); await w.world('skip', 30)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0)
        first = (await fails('NO_SENSOR', b.ecg(10).__anext__())).code
    await learned(w); await w.world('heart', 70, 20)
    async with loop0.Band(w.phone()) as b:
        async for _ in b.ecg(10): pass
        assert b.ecg_end == 'NO_FINGER', b.ecg_end
        async def finger(at, on): await asyncio.sleep(at / w.speed); await w.world('finger', int(on))
        k = asyncio.create_task(finger(3, 1)); x = []
        async for s in b.ecg(30): x += s
        await k; assert b.ecg_end == 'FINISHED' and b.ecg_missing == 0 and abs(len(x) - 7500) <= 64, (b.ecg_end, b.ecg_missing, len(x))
        r = loop0.ecg.analyse(x) if hasattr(loop0, 'ecg') and hasattr(loop0.ecg, 'analyse') else None
        top = max(x); beats = [i for i in range(1, len(x) - 1) if x[i] > .6 * top and x[i] >= x[i - 1] and x[i] > x[i + 1]]; near(len(beats), 35, 3, 'heart beats in 30 s'); near(top, 900, 150, 'height in microvolts')
        await fails('FRAME_ON_SKIN', b.ecg(10).__anext__()); await w.world('finger', 0); await w.world('skip', 2)
        k = asyncio.gather(finger(3, 1), finger(9, 0)); n = 0
        async for s in b.ecg(30): n += len(s)
        await k; assert b.ecg_end == 'FINGER_LIFTED' and n < 2500, (b.ecg_end, n)
        await w.world('pack', 1); await w.world('skip', 5); await fails('REFUSED_CHARGING', b.ecg(10).__anext__()); await w.world('pack', 0); await w.world('skip', 5)
        pages = [p async for p in b.raw_sync()]; raw = [v for p in pages for v in p.ecg]; assert len(raw) >= 7400, 'the band keeps the recording too'
    await healthy(w)
    return f'30 s without a gap, {len(beats)} beats, {top} uV high; never on the charger. Before its first charge: {first}'

@case
async def blood_oxygen(w):
    await w.world('wear', 1); await w.world('heart', 65, 15); await w.world('skip', 60)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); steps = []; r = await b.spo2(steps.append); assert r, b.spo2_end; near(r.ratio, .52, .04, 'ratio'); assert steps == sorted(steps) and steps[-1] > 80, steps
        async def shake(): await asyncio.sleep(15 / w.speed); await w.world('move', .3)
        k = asyncio.create_task(shake()); assert await b.spo2() is None and b.spo2_end == 'MOVED', b.spo2_end; await k
        await w.world('move', .003); await w.world('wear', 0); await w.world('skip', 5); assert await b.spo2() is None, 'nobody wears it'
    await healthy(w)
    return f'ratio {r.ratio:.3f} for a true 0.520, refused when moving or not worn. An estimate, not calibrated'

@case
async def taps_and_alarm(w):
    await w.world('wear', 1); await w.world('battery', 60); await w.world('skip', 12)   # the gauge is read every 10 s
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await b.set_alarm(T0 + 600)
    await w.world('lamps'); await w.world('tap', 1); await w.world('skip', 1); assert set((await w.world('lamps')).split()) == {'0'}, 'one tap does nothing'
    await w.world('tap', 2); await w.world('skip', 1); l = [int(x) for x in (await w.world('lamps')).split()]; assert sum(v > 0 for v in l) in (2, 3), f'60 % on four lights: {l}'
    await w.world('skip', 8); await w.world('lamps'); s = await w.status(); assert s['lamps'] == s['motor'] == s['buzz'] == 0, 'both drivers sleep again'
    await w.world('skip', 600); s = await w.status(); assert s['buzz'] >= 1, 'the alarm rings without a phone'
    
    for _ in range(3): await w.world('tap', 2); await w.world('skip', 2)   # a tap during a buzz does not count: the motor shakes the sensor. A person taps again
    n = (await w.status())['buzz']; await w.world('skip', 60); assert (await w.status())['buzz'] == n, 'a double tap stops it'
    await healthy(w, motor=0)
    return 'one tap: nothing. Two: battery on the lights, or the alarm stops'

@case
async def alarms_for_a_week(w):
    """the phone is there once. Then two days and a half alone: the band finds each alarm by itself, and a reset clears them"""
    await w.world('battery', 90); await w.world('skip', 5); day = 86400; monday = 1766966400   # 29 December 2025, 00:00 UTC
    async with loop0.Band(w.phone()) as b:
        await b.set_time(monday + 22 * 3600, 60)   # 23:00 on Monday, an hour east
        a = await b.set_alarms([(405, 0b0011111), (570, 0b1100000, 1), (30, 0)]); assert a.next == monday + 23 * 3600 + 1800 and not a.rings and a.list[0] == (405, 31, 14), a
        await fails('BAD_ARGUMENT', b.set_alarms([(1440, 1)])); assert (await b.alarms()).list == a.list, 'a wrong list changes nothing'
    async def rang_until(hours):
        """how often it buzzed until so many hours after Monday 23:00"""
        nonlocal t; n = (await w.status())['buzz']; await w.world('skip', hours * 3600 - t); t = hours * 3600; return (await w.status())['buzz'] - n
    t = 0; seen = [round(await rang_until(h)) for h in (1.4, 1.7, 7.6, 7.9, 31.6, 31.9, 55.6, 55.9)]; assert all((x > 20) == bool(i % 2) for i, x in enumerate(seen)), seen
    async with loop0.Band(w.phone()) as b:
        a = await b.alarms(); assert a.next == monday + 4 * day + 5 * 3600 + 45 * 60 and [x.minute for x in a.list] == [405, 570], a   # the one without days is gone
        await b.set_time(a.next - 5, 60); await b.set_alarms(a.list); await w.world('skip', 8); assert (await b.alarms()).rings, 'the clock is put right just before it'
        await b.set_alarms(a.list); assert (await b.alarms()).rings, 'the list comes with every connection, and that must not end an alarm'
        await b.set_time(a.next - 5, 60); await b.set_alarm(None); s = await b.alarms(); assert not s.rings and s.next == monday + 5 * day + 8 * 3600 + 1800, s   # Saturday's
    n = (await w.status())['buzz']; await w.world('skip', 120); assert (await w.status())['buzz'] == n, 'put back a little: not a second time'
    await w.world('hang', 100); w.put('t', b'skip 3'); await asyncio.sleep(1.0); assert w.restarts == ['processor watchdog'], w.restarts; w.waiting.clear(); await w.world('skip', 5)
    async with loop0.Band(w.phone()) as b: a = await b.alarms(); assert not a.list and not a.next, a
    await healthy(w, dog=1)
    return 'four times on time without a phone, once with one, never at another time, and none left after a reset'

@case
async def one_night(w):
    """eight hours through light chip, motion chip, sleep code, log, radio and the kit's stages"""
    await w.world('wear', 1); await w.world('skip', 5)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('night'); s0 = await w.status(); await w.world('skip', 491 * 60); s1 = await w.status(); lit = (s1['lit'] - s0['lit']) / (491 * 60); assert lit > .97, f'the light rested {100 - 100 * lit:.0f} % of the night'
    async with loop0.Band(w.phone()) as b: log = await b.sync(); assert not b.missing
    r = [x for x in log if x.time >= T0]; assert len(r) >= 489 and max(b.time - a.time for a, b in zip(r, r[1:])) <= 61, 'every minute is in the log'
    n = sleep_of(r); start, st = S.stages(r); o = []
    for k in range(len(st)):
        m = round((start - T0 - 5) / 60) + k - 10; c = m % 90; o.append(S.AWAKE if m < 12 or 200 <= m < 209 or 330 <= m < 334 else S.DEEP if 20 < c < 60 and m < 200 else S.REM if c > 66 and m > 90 else S.LIGHT)
    same = sum(a == b for a, b in zip(o, st)) / len(st); assert 430 <= n['asleep_min'] <= 478, n; assert same > .65, f'{same:.2f}'
    await healthy(w, restarts=0)
    return f'{n["asleep_min"]} minutes asleep of 454 made, stages: {100 * same:.0f} % of the minutes as made, light on {100 * lit:.0f} % of the time'

@case
async def on_a_table(w):
    await w.world('skip', 60); a = await w.status(); await w.world('skip', 7200); b = await w.status(); share = (b['lit'] - a['lit']) / 7200; assert share < .15, share
    await w.world('wear', 1); await w.world('move', .1); await w.world('skip', 3); await w.world('move', .003); await w.world('skip', 25)
    async with loop0.Band(w.phone()) as c: await c.set_time(T0, 0); v = await take(c.vitals(), 5); assert v[-1].hr_x10, 'a pulse half a minute after it is put on'
    await healthy(w)
    return f'light on {100 * share:.0f} % of the time on a table, back with the first movement'

@case
async def weak_link(w):
    """three of ten meetings fail, then the phone walks away in the middle of a download"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 3600); await w.world('weak', .3)
    async with loop0.Band(w.phone()) as b:
        log = await b.sync(); assert len(log) >= 59 and not b.missing, len(log); pages = [p.seq async for p in b.raw_sync()]; last = (await b.raw_info()).next; assert len(pages) >= .95 * (last - 1), (len(pages), last)
        async def away(): await asyncio.sleep(3 / w.speed); await w.world('weak', 1)
        k = asyncio.create_task(away()); got = []
        async def pull():
            async for p in b.raw_sync(): got.append(p.seq)
        e = await fails('DISCONNECTED', pull()); await k
    await w.world('weak', 0); await w.world('skip', 2)
    async with loop0.Band(w.phone()) as b: more = [p.seq async for p in b.raw_sync(got[-1] + 1 if got else 0)]; assert more and more == list(range(more[0], more[0] + len(more))), 'goes on where it stopped'
    await healthy(w, restarts=0)
    return 'log and raw data arrive whole over a bad link, and go on after a lost one'

@case
async def a_hang(w):
    """the main program stops for ever: the light goes out within a second, the band starts again and still knows its phone"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 600); a = await w.status(); await w.world('hang', 100); await w.world('skip', 3); b = await w.status(); dark = b['uptime'] - a['uptime'] - (b['lit'] - a['lit']); assert dark > 1.5, f'the light stayed on: dark for {dark:.1f} s'
    w.put('t', b'skip 3'); await asyncio.sleep(1.0); assert w.restarts == ['processor watchdog'], w.restarts; w.waiting.clear()
    await w.world('skip', 5)
    async with loop0.Band(w.phone()) as c: log = await c.sync(); i = await c.info(); assert len(log) >= 9 and i.uptime_s < 60 and i.time < T0, (len(log), i)
    await healthy(w, dog=1, bond=1)
    return 'dark after a second, restarted after four, pairing and log kept, the phone sets the clock again'

@case
async def restart_command(w):
    """the phone asks for it: refused when it must not be, then the answer comes first, and minutes and pairing stay"""
    await w.world('wear', 1); await w.world('battery', 20); await w.world('skip', 60)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); await fails('BUSY', b.restart()); await w.world('battery', 60); await w.world('skip', 600)
        k = asyncio.create_task(b.spo2()); await asyncio.sleep(5 / w.speed); await fails('BUSY', b.restart()); assert await k, b.spo2_end
        assert (await w.status())['restarts'] == 0; before = {r.index: r.time for r in await b.sync()}; up = (await b.info()).uptime_s; pages = {p.seq async for p in b.raw_sync()}
        await b.restart()   # comes back only when the band has answered
        for _ in range(200):
            if w.restarts: break
            await asyncio.sleep(.02)
        assert w.restarts == ['the RESTART command'], w.restarts; await fails('DISCONNECTED', b.info())
    async with loop0.Band(w.phone()) as c: i = await c.info(); after = {r.index: r.time for r in await c.sync()}; await w.world('skip', 5); more = {p.seq async for p in c.raw_sync()}
    assert pages < more, 'the raw page that was not full is gone'
    assert up > 600 > 60 > i.uptime_s and i.time < T0, (up, i); assert len(before) >= 10 and before.items() <= after.items(), (before, after)
    await healthy(w, restarts=1, dog=0, pak=0, bond=1)
    return f'refused under 30 % and during a reading, then one restart. All {len(before)} minutes, the raw signals up to the last moment and the pairing stay'

@case
async def damaged_minutes(w):
    """seven damaged minutes at the start of the log, then a restart: every other minute still reaches the phone, and the numbers go on"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 1200)
    async with loop0.Band(w.phone()) as b: before = {r.index: r.time for r in await b.sync()}
    assert len(before) >= 19 and min(before) == 0, before
    await w.world('spoil', 7); await w.world('hang', 100); w.put('t', b'skip 7'); await asyncio.sleep(1.0); assert w.restarts == ['processor watchdog'], w.restarts; w.waiting.clear()
    await w.world('skip', 130)
    async with loop0.Band(w.phone()) as c: after = {r.index: r.time for r in await c.sync()}
    good = {i: t for i, t in before.items() if i >= 7}; lost = [i for i, t in good.items() if after.get(i) != t]; assert not lost, f'lost {len(lost)} of {len(good)} good minutes'
    assert max(after) > max(before) and not set(range(7)) & set(after), sorted(after)
    await healthy(w, dog=1, bond=1)
    return f'{len(good)} good minutes behind 7 damaged ones, all on the phone after a restart'

@case
async def the_radio_hangs(w):
    """the call that starts the radio does not come back, or Zephyr stops the processor because the radio is silent. The watchdog restarts the band, and the fourth start goes on without the radio"""
    for how in (4, 5):
        n = len(w.restarts); await w.world('wear', 1); await w.world('radio', how); await w.world('hang', 100); w.put('t', b'skip 70')
        for _ in range(500):
            if len(w.restarts) >= n + 4: break
            await asyncio.sleep(.02)
        w.waiting.clear(); await w.world('skip', 21); s = await w.status(); assert w.restarts[n:] == ['processor watchdog'] * 4 and s['uptime'] > 20 and s['led_ma'] > 0 and not s['advertising'], (how, w.restarts, s)
        await w.world('radio', 0); await next_start(w, 'by itself', 60); await w.world('skip', 5); s = await w.status(); assert s['advertising'] == 1, s
        async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    return 'three starts end in it, the fourth measures without a radio, and half a minute later it tries again'

@case
async def memory_full_of_rubbish(w):
    """the search for the end of the log then takes 11 s, and the watchdog allows 4: the band must start all the same, with its minutes"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 600)
    async with loop0.Band(w.phone()) as b: before = {r.index: r.time for r in await b.sync()}
    await w.world('rubbish'); await w.world('hang', 100); w.put('t', b'skip 7'); await asyncio.sleep(3.0); assert w.restarts == ['processor watchdog'], f'{len(w.restarts)} restarts'; w.waiting.clear()
    await w.world('skip', 90); s = await healthy(w, dog=1, pak=0, bond=1)
    async with loop0.Band(w.phone()) as c: after = {r.index: r.time for r in await c.sync()}
    assert len(before) >= 9 and before.items() <= after.items() and len(before) < len(after) <= len(before) + 3, (before, after)
    return f'one restart and no more, all {len(before)} minutes still there, new ones follow'

@case
async def light_that_stays_on(w):
    """the command that ends red, infrared or the ECG gets lost once: it must still end, and nobody is told a fault"""
    await learned(w)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0)
        for reg in (0x10, 0x0D):                                    # the first write of the command, and a later one
            todo = [reg]
            def half(pct):
                if pct > 50 and todo: asyncio.ensure_future(w.world('light_chip', 1, todo.pop()))
            r = await b.spo2(progress=half); assert r and not todo, (r, b.spo2_end, todo, reg)
            await w.world('skip', 5); s = await w.status()
            assert s['red_ma'] == s['ir_ma'] == 0 and s['afe_runs'] and s['led_ma'] > 0, f'after blood oxygen: {s}'
        async def finger(): await asyncio.sleep(3 / w.speed); await w.world('finger', 1)
        k = asyncio.create_task(finger()); n = 0
        async for x in b.ecg(5):
            n += 1
            if n == 30: await w.world('light_chip', 1, 0x10)
        await k; assert b.ecg_end == 'FINISHED', b.ecg_end; await w.world('finger', 0); await w.world('skip', 5); s = await w.status(); assert s['afe_mode'] == 1, f'the ECG runs on: {s}'
        assert not (await b.info()).flags & P.Flag.SENSOR_FAULT, 'one lost message is no fault'
    await healthy(w)
    return 'red, infrared and the ECG end, also when the command is lost once'

async def weight(b): return [(m.x ** 2 + m.y ** 2 + m.z ** 2) ** .5 for m in await take(b.motion(), 1)]
async def shows_battery(w): await w.world('lamps'); await w.world('tap', 2); await w.world('skip', 1); return any(int(x) for x in (await w.world('lamps')).split())
@case
async def from_power_on(w):
    """setting up the motion chip takes longer than the watchdog allows, so the rest must run meanwhile"""
    await w.world('skip', 2); s = await w.status(); assert s['advertising'] and not w.restarts, 'found by a phone after 2 s'
    async with loop0.Band(w.phone()) as b:
        assert not (await b.info()).flags & P.Flag.SENSOR_FAULT; await w.world('skip', 3); i = await b.info(); assert i.uptime_s < 6 and not i.flags & P.Flag.SENSOR_FAULT, 'being set up is no fault'
        await w.world('skip', 4); g = await weight(b); assert all(.9 < x < 1.1 for x in g), g
    assert await shows_battery(w), 'and it feels taps'
    await healthy(w, restarts=0)
    return 'a phone finds it within 2 s, motion and taps follow 6 s after the start, no restart'

@case
async def motion_chip_dead(w):
    await w.world('wear', 1); await w.world('skip', 5); await w.world('motion', 0); await w.world('hang', 100); await next_start(w, 'processor watchdog', 7)
    await w.world('skip', 40)
    async with loop0.Band(w.phone()) as b: i = await b.info(); assert i.flags & P.Flag.SENSOR_FAULT and i.flags & P.Flag.WORN, i
    assert not await shows_battery(w); await w.world('motion', 1); await w.world('hang', 100); await next_start(w, 'processor watchdog', 7)
    await w.world('skip', 40)
    async with loop0.Band(w.phone()) as b: i = await b.info(); assert not i.flags & P.Flag.SENSOR_FAULT, i
    assert await shows_battery(w); await healthy(w, restarts=2)
    return 'the phone is told, the pulse works without it, and all is well at the next start with a good chip'

async def fault(w):
    async with loop0.Band(w.phone()) as b: return bool((await b.info()).flags & P.Flag.SENSOR_FAULT)
@case
async def motion_chip_restarts(w):
    """it resets itself, falls silent for ten minutes, or its bus gives errors: the band sets it up again, without a restart of its own"""
    await w.world('wear', 1); await w.world('skip', 20); took = []
    for how, lasts, within in (1, 0, 60), (2, 600, 700), (3, 120, 660):
        await w.world('motion_chip', how); await w.world('skip', 35); assert await fault(w), f'the phone is told, {how}'
        assert not await shows_battery(w), 'it feels no taps meanwhile'
        if lasts: await w.world('skip', lasts); assert await fault(w), how; await w.world('motion_chip', 0)
        t = 0
        while await fault(w): await w.world('skip', 5); t += 5; assert t < within, how
        async with loop0.Band(w.phone()) as b: g = await weight(b); assert all(.9 < x < 1.1 for x in g), (how, g)
        assert await shows_battery(w), 'and it feels taps again'; took.append(t); await w.world('skip', 700)   # well for ten minutes: the next fault is a new one
    await healthy(w, restarts=0)
    return f'motion, weight and taps are back by themselves, {took[0] + 35} s after a reset at most, no restart'

@case
async def motion_chip_wakes_late(w):
    """dead when the band starts, and well five minutes later"""
    await w.world('motion', 0); await w.world('hang', 100); await next_start(w, 'processor watchdog', 7); await w.world('skip', 300); assert await fault(w)
    await w.world('motion', 1); await w.world('motion_chip', 0); await w.world('skip', 620); assert not await fault(w) and await shows_battery(w)
    await healthy(w, restarts=1)
    return 'found at the next try, without a restart'

@case
async def motion_thread_hangs(w):
    """the band starts again after 30 s, but not before an alarm that is set has rung"""
    await w.world('wear', 1); await w.world('skip', 20); await w.world('motion_chip', 4); await w.world('skip', 25); assert (await w.status())['restarts'] == 0 and await fault(w)
    await next_start(w, 'by itself', 15); await w.world('skip', 40); assert not await fault(w) and await shows_battery(w)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await b.set_alarm(T0 + 1800)
    await w.world('motion_chip', 4); await w.world('skip', 1780); s = await w.status(); assert s['restarts'] == 1 and s['buzz'] == 0, 'it waits for the alarm'
    await w.world('skip', 40); assert (await w.status())['buzz'] >= 1, 'which rings'; await next_start(w, 'by itself', 120); await w.world('skip', 40); assert not await fault(w)
    await healthy(w, restarts=2)
    return 'a restart after 30 s, and an alarm that is set still rings first'

@case
async def night_with_a_motion_fault(w):
    """as one_night, but the motion chip resets itself in the middle"""
    await w.world('wear', 1); await w.world('skip', 5)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('night'); await w.world('skip', 240 * 60); await w.world('motion_chip', 1); await w.world('skip', 251 * 60)
    async with loop0.Band(w.phone()) as b: log = await b.sync(); assert not b.missing
    r = [x for x in log if x.time >= T0]; n = sleep_of(r); assert len(r) >= 489 and 430 <= n['asleep_min'] <= 478, n
    await healthy(w, restarts=0)
    return f'{n["asleep_min"]} minutes asleep of 454 made'

@case
async def greenpak_watches(w):
    """the watchdog chip from its real file, with the slowest and the fastest clock it may have (p.26). The wire with the signs of life breaks"""
    o = []
    for hz in 1900, 2093:
        w.put('t', f'gpak {hz}'.encode()); await w.p.stdin.drain(); await restarted(w, 'power cut'); await w.world('wear', 1); await w.world('skip', 30); a = await w.status(); assert a['light_on'] == 1, 'light'
        n = len(w.restarts); await w.world('kicks', 0); await w.world('skip', 1.3); assert (await w.status())['light_on'] == 0, 'dark within 1.3 s'
        await w.world('skip', 5.5); assert len(w.restarts) == n, 'not yet'; w.put('t', b'skip 3'); await restarted(w, 'GreenPAK'); o.append(hz)
        await w.world('skip', 30); assert (await w.status())['light_on'] == 1, 'the wire is well again'
    await healthy(w)
    return 'dark after 1 s, a reset after 7 to 9, with its clock at both ends'
@case
async def greenpak_wire_open(w):
    """that wire is open from the start: no light, and no endless restart either"""
    await w.world('kicks', 0, 1); w.put('t', b'cut 0'); await restarted(w, 'power cut'); n = len(w.restarts); await w.world('wear', 1); await w.world('skip', 600); s = await w.status()
    assert s['lit'] == 0 and len(w.restarts) == n, s
    async with loop0.Band(w.phone()) as b: assert (await b.info()).flags & P.Flag.SENSOR_FAULT; assert len(await b.sync()) >= 9
    await healthy(w); return 'dark, the phone is told, minutes go on, no restart'
@case
async def greenpak_blank(w):
    """a chip nobody has programmed"""
    w.put('t', b'gpak 0'); await restarted(w, 'power cut'); await w.world('wear', 1); await w.world('skip', 600); s = await w.status(); assert s['lit'] == 0 and len(w.restarts) == 1, s
    async with loop0.Band(w.phone()) as b: assert (await b.info()).flags & P.Flag.SENSOR_FAULT; assert len(await b.sync()) >= 9
    await healthy(w); return 'dark, the phone is told, the rest works'
@case
async def slow_boot_loader(w):
    """the boot loader checks and swaps images and sends no sign of life meanwhile. The GreenPAK may reset it once, never for ever"""
    for s in 2, 6, 20, 60:
        await w.world('boot', s); await w.world('wear', 1); await w.world('skip', 20); a = await w.status()
        async with loop0.Band(w.phone()) as b: await b.restart()
        await restarted(w, 'the RESTART command'); await w.world('skip', 30); z = await w.status(); assert z['pak'] - a['pak'] == (s > 7), (s, z['pak'] - a['pak']); assert z['light_on'] == 1 and z['restarts'] == a['restarts'] + 1, z
    await healthy(w); return 'one reset at most, with 2 to 60 s in the boot loader'

PARTS = 'temp gauge motor lights charger'.split()
async def works(w, *without):
    """what a wearer notices"""
    n = len(w.restarts); await w.world('wear', 1); await w.world('move', .1); await w.world('skip', 3); await w.world('move', .003); await w.world('skip', 40); s = await w.status()   # nobody puts a band on without moving; assert len(w.restarts) == n, w.restarts
    async with loop0.Band(w.phone()) as b:
        v = await take(b.vitals(), 5); assert v[-1].hr_x10, 'pulse'
        assert 'temp' in without or v[-1].temp_c100 > 3000, 'temperature'; assert 'gauge' in without or v[-1].battery_pct, 'battery'
        if 'motor' not in without: k = (await w.status())['buzz']; await b.haptic(1); await w.world('skip', 2); assert (await w.status())['buzz'] == k + 1, 'it buzzes'
    if 'lights' not in without: await w.world('skip', 6); assert await shows_battery(w), 'lights'
@case
async def a_small_part_is_dead(w):
    """one at a time, already when the band starts. The rest works, and the part comes back by itself once it answers"""
    for p in PARTS:
        await w.world(p, 1); w.put('t', b'cut 0'); await restarted(w, 'power cut'); await works(w, p); await w.world('skip', 300); await works(w, p)
        await w.world(p, 0); await w.world('skip', 700); await works(w)
    await healthy(w); return 'temperature, battery, motor, lights, charger: each alone costs only itself, and comes back'
@case
async def a_small_part_dies(w):
    """the same while the band runs"""
    await works(w)
    for p in PARTS: await w.world(p, 1); await w.world('skip', 60); await works(w, p); await w.world(p, 0); await w.world('skip', 700); await works(w)
    await healthy(w, restarts=0); return 'each comes back without a restart'
@case
async def alarm_after_a_bad_start(w):
    """the motor's chip does not answer at the start, and is well a minute later. The alarm next morning must ring"""
    await w.world('motor', 1); w.put('t', b'cut 0'); await restarted(w, 'power cut'); await w.world('skip', 60); await w.world('motor', 0)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await b.set_alarm(T0 + 8 * 3600)
    await w.world('skip', 8 * 3600 + 20); s = await w.status(); assert s['buzz'] >= 3, 'a silent alarm'
    await w.world('motor', 1); w.put('t', b'cut 0'); await restarted(w, 'power cut')   # and dead until a minute before: by then it is tried only once an hour
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); await b.set_alarm(T0 + 5 * 3600)
    await w.world('skip', 5 * 3600 - 60 - (await w.status())['uptime']); await w.world('motor', 0); await w.world('skip', 90); assert (await w.status())['buzz'] >= 3, 'a silent alarm, the motor was well for a minute'
    return 'it rings, also if the chip is well only since a minute'
@case
async def supply_dips(w):
    """the motor and the light driver hang on the cell itself: a dip resets them, and nobody tells the processor"""
    await works(w); await w.world('motor', 2); await w.world('lights', 2); await w.world('skip', 90); await works(w); s = await healthy(w, restarts=0); assert s['weak'] == 0, 'a buzz with the wrong settings'
    return 'full buzz and lights again'
@case
async def wires_stuck(w):
    """one part holds the shared I2C wires down. Nine clocks free them, or nothing does"""
    await works(w); await w.world('wires', 1); await w.world('skip', 120); await works(w)
    await w.world('wires', 2); await w.world('skip', 3600); await works(w, *PARTS); w.put('t', b'cut 0'); await restarted(w, 'power cut'); s = await w.status(); assert s['stood'] <= 2, f"{s['stood']:.0f} requests of half a second each before the band runs"
    await works(w, *PARTS); await w.world('skip', 3600)
    n = (await w.status())['stood']; await w.world('pack', 1); await w.world('skip', 900); await w.world('pack', 0); assert len(w.restarts) == 1, w.restarts
    n = (await w.status())['stood'] - n; assert n <= 4, f'{n:.0f} requests of half a second each on stuck wires, in a quarter of an hour'
    await w.world('wires', 0); await w.world('skip', 3700); await works(w); await healthy(w, restarts=1)
    return 'freed within two minutes. If not, pulse and log go on, also after a new start and on the pack'
@case
async def raw_memory_fails(w):
    """it does not answer at the start, or dies while the band runs"""
    async def pages():
        async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0); return (await b.raw_info()).next
    await w.world('nand', 0); w.put('t', b'cut 0'); await restarted(w, 'power cut'); await works(w); await w.world('nand', 1); await w.world('skip', 4200); n = await pages(); assert n > 0, 'it stays without'
    await w.world('nand', 0); await w.world('skip', 900); await works(w); await w.world('nand', 1); await w.world('skip', 4200); m = await pages(); assert m > n, (n, m)
    await healthy(w, restarts=1); return f'pulse and minutes go on, raw data comes back'
@case
async def everything_dead(w):
    """every part but the radio"""
    for p in PARTS + ['motion', 'nand', 'nor']: await w.world(p, 1 if p in PARTS else 0)
    w.put('t', b'cut 0'); await restarted(w, 'power cut'); await w.world('skip', 7200); assert len(w.restarts) == 1, w.restarts
    async with loop0.Band(w.phone()) as b: await b.info()
    for p in PARTS + ['motion', 'nand', 'nor']: await w.world(p, 0 if p in PARTS else 1)
    await w.world('motion_chip', 0); await w.world('skip', 4000); await works(w); assert not await fault(w); assert len(w.restarts) == 1
    return 'a phone still gets in, and when the parts answer everything comes back without a restart'
@case
async def power_cuts(w):
    """no more power at any moment, also in the middle of a write"""
    seen = {}; now = T0; lost = 0
    for i in range(24):
        await w.world('wear', 1)
        async with loop0.Band(w.phone()) as b: await b.set_time(now, 0)
        await w.world('skip', 200)
        if i % 3 == 0: w.put('t', b'cut %d' % (i * 7 % 50))
        elif i % 3 == 1: await w.world('cut_write', 1); w.put('t', b'skip 100')
        else: await w.world('cut_raw', 1); w.put('t', b'skip 400')
        await restarted(w, 'power cut', 60)
        now += 1000; await w.world('skip', 8)
        async with loop0.Band(w.phone()) as b: log = {r.index: r for r in await b.sync(0)}
        for k, r in seen.items(): assert log.get(k) == r, f'minute {k} is gone after cut {i}'
        seen = log
    await works(w); await healthy(w); assert len(seen) >= 24 * 3
    return f'24 cuts, {len(seen)} minutes, none that was stored is lost'
LONG = []   # only when asked for by name: ten minutes
@LONG.append
async def fifty_days(w):
    """the system counts milliseconds in 32 bits: after 49.7 days they start again at 0. Lived through in full, on a table"""
    full = 2 ** 32 / 1000
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    for d in range(49): await w.world('battery', 90); await w.world('skip', 86400)
    await w.world('skip', full - 900 - (await w.status())['uptime'])
    async with loop0.Band(w.phone()) as b: await b.set_alarm(T0 + int(full))
    for _ in range(3): await works(w); await w.world('skip', 150)
    k = (await w.status())['buzz']; await w.world('skip', full - (await w.status())['uptime'] + 45); assert (await w.status())['buzz'] > k, 'the alarm that rings while the counter turns over'
    for _ in range(4): await works(w); await w.world('skip', 300)
    async with loop0.Band(w.phone()) as b: log = await b.sync(); up = (await w.status())['uptime']; near((await b.info()).time, T0 + up, 5, 'clock')
    r = [x for x in log if x.time >= T0 + full - 800]; assert len(r) > 30 and max(b.time - a.time for a, b in zip(r, r[1:])) <= 61, 'every minute'; assert sum(x.hr_x10 > 0 for x in r) > len(r) - 4
    await w.world('motion_chip', 1); await w.world('skip', 60); assert not await fault(w); await w.world('pack', 1); await w.world('skip', 100); s = await w.status(); assert s['charge_ma'] == 50, s
    await healthy(w, restarts=0); return f'{up / 86400:.1f} days without a restart: pulse, alarm, minutes, repairs and charging go on as before'

async def chaos(w, seed):
    """six hours in which something breaks or happens every few minutes. Afterwards all parts are well, and so must be the band"""
    import random
    q = random.Random(seed); real = {}; said = []; await learned(w); now = T0
    async with loop0.Band(w.phone()) as b: await b.set_time(now, 0)
    broken = {}
    def breaks():
        k = q.choice(PARTS + ['wires', 'nand', 'nor', 'motion_chip', 'light_chip', 'supply', 'kicks', 'weak', 'hang', 'cut', 'cut_write', 'cut_raw', 'boot'])
        if k in PARTS: return [(k, 1)], [(k, 0)]
        if k in ('nand', 'nor', 'kicks'): return [(k, 0)], [(k, 1)]
        if k == 'motion_chip': return [(k, q.choice([1, 2, 3, 4]))], [(k, 0)]
        return {'wires': ([(k, q.choice([1, 2]))], [(k, 0)]), 'light_chip': ([(k, 2)], []), 'supply': ([('motor', 2), ('lights', 2)], []), 'weak': ([(k, .4)], [(k, 0)]), 'hang': ([(k, q.choice([.2, 1, 3, 100]))], []),
                'cut': ([(k, q.random() * 60)], []), 'cut_write': ([(k, 1)], []), 'cut_raw': ([(k, 1)], []), 'boot': ([(k, q.choice([1, 10, 30]))], [('boot', 0)])}[k]
    async def world(*a):   # the band may start again while it is asked
        for _ in range(3):
            n = len(w.restarts); t = asyncio.ensure_future(w.world(*a))
            while not t.done():
                await asyncio.sleep(.01)
                if len(w.restarts) > n and not t.done(): t.cancel(); w.waiting.pop('T', None); break
            else: return t.result()
            if a[0] not in ('skip', 'status', 'lamps'): return   # it was told already
    end = 6 * 3600; at = 0
    while at < end:
        x = q.random()
        if x < .45: on, off = breaks(); said.append(on); [await world(*a) for a in on]; broken[at + q.choice([20, 200, 2000])] = off
        elif x < .6: await world('wear', q.choice([0, 1])); await world('move', q.choice([.003, .1, .4]))
        elif x < .7: await world('pack', q.choice([0, 1]))
        elif x < .75: await world('battery', q.choice([0, 3, 50, 100]))
        elif x < .85:
            try:
                async with asyncio.timeout(8), loop0.Band(w.phone()) as b:
                    r = await b.info(); c = q.choice([P.Cmd.ECG_START, P.Cmd.SPO2_START, P.Cmd.RAW_INFO]); await b.request(c, bytes([20]) if c == P.Cmd.ECG_START else b'')
            except Exception: pass
        t = q.choice([5, 30, 120, 600]); await world('skip', t); at += t
        for k in [k for k in broken if k <= at]: [await world(*a) for a in broken.pop(k)]
        s = {}
        for _ in range(5):
            x = await world('status')
            if x: s = {k: float(v) for k, v in (y.split('=') for y in x.split())}; break
        assert not s or (s['dark_ma'] == 0 and s['nand_broke'] == 0), (said[-4:], s)
    for off in broken.values(): [await world(*a) for a in off]
    for a in ('kicks', 1), ('cut_write', 0), ('weak', 0), ('boot', 0), ('pack', 0), ('battery', 80), ('finger', 0), ('nor', 1), ('nand', 1), ('wires', 0), ('motion_chip', 0): await world(*a)
    await world('skip', 4000)
    n = len(w.restarts); await works(w); await w.world('skip', 600); await works(w); assert not await fault(w), 'a fault that stays'
    assert len(w.restarts) == n, ('restarts for no reason', w.restarts[n:])
    return f'{len(said)} faults, {len(w.restarts)} restarts'
@case
async def charging_with_faults(w):
    """on the pack: no temperature, no answer from the charger chip, no gauge"""
    await w.world('battery', 30); await w.world('skip', 15); await w.world('pack', 1); await w.world('skip', 60); assert (await w.status())['charge_ma'] == 50
    await w.world('temp', 1); await w.world('skip', 120); s = await w.status(); assert s['charge_ma'] <= 10, f'{s["charge_ma"]} mA into a cell of unknown temperature'
    await w.world('temp', 0); await w.world('skip', 60); assert (await w.status())['charge_ma'] == 50
    await w.world('charger', 1); await w.world('skip', 120); assert (await w.status())['charge_ma'] <= 10, 'its own watchdog'; await w.world('charger', 0); await w.world('skip', 60); assert (await w.status())['charge_ma'] == 50
    await w.world('gauge', 1); await w.world('skip', 120); await w.world('gauge', 0); await healthy(w, restarts=0)
    return 'the slow current until everything answers again'
@case
async def faults_in_an_ecg(w):
    """something breaks in the middle of a recording. It must end, the light must rest or go on, and the next one works"""
    await learned(w); o = []
    for name, a in ('light_chip', (2,)), ('motion_chip', (1,)), ('nand', (0,)), ('wires', (1,)), ('motor', (1,)):
        async with loop0.Band(w.phone()) as b:
            await b.request(P.Cmd.ECG_START, bytes([30])); await w.world('skip', 3); await w.world('finger', 1); await w.world('skip', 5); await w.world(name, *a); await w.world('skip', 60)
        await w.world('finger', 0); await w.world('finger' if 'chip' in name else name, int(name == 'nand')); await w.world('skip', 90); s = await w.status(); assert s['red_ma'] == s['ir_ma'] == 0, s; o.append(name)
        assert await steady(w), f'no pulse after {name}'
    s = await w.status(); assert s['dark_ma'] == 0
    return ', '.join(o).replace('_', ' ')
async def steady(w):
    await w.world('skip', 30)
    async with loop0.Band(w.phone()) as b: return (await take(b.vitals(), 3))[-1].hr_x10 > 0

@case
async def light_chip_restarts(w):
    await w.world('wear', 1); await w.world('skip', 60)
    async with loop0.Band(w.phone()) as b:
        assert (await b.info()).flags & P.Flag.WORN
        await w.world('light_chip', 2); await w.world('skip', 6); s = await w.status()
        assert (await b.info()).flags & P.Flag.SENSOR_FAULT and s['led_ma'] == 0, 'the phone is told, the light is off'
        await w.world('skip', 40); i = await b.info(); assert i.flags & P.Flag.WORN and not i.flags & P.Flag.SENSOR_FAULT, i
    await healthy(w, restarts=0)
    return 'the light sensor resets itself: told after 2 s, a pulse again within 40'

async def pause_in_ecg(w): await asyncio.sleep(3 / w.speed); await w.world('finger', 1); await asyncio.sleep(9 / w.speed); await w.world('hang', 1.2)

@case
async def slow_moments(w):
    """the main loop stops for one to four seconds, whatever the reason: the pulse is back soon, and nothing is a fault"""
    await learned(w); await w.world('wear', 1)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); await w.world('skip', 60)
        for s in (.3, 1.5, 2.5, 3.5):
            await w.world('hang', s); await w.world('skip', s + 25); v = await take(b.vitals(), 10)
            assert all(x.hr_x10 and abs(x.hr_x10 / 10 - 62) < 4 and not x.flags & P.Flag.SENSOR_FAULT for x in v), (s, v)
        w.hr.clear()
        for _ in range(40): await w.world('hang', .3); await w.world('skip', 1)       # a third of the time gone, for 40 s: lost samples must not make the pulse fast
        v = [x.hr_x10 / 10 for x in (await take(b.vitals(), 3)) if x.hr_x10]; assert v and max(abs(x - 62) for x in v) < 5 and max(abs(h - 62) for h in w.hr) < 8, (v, w.hr)
        await w.world('skip', 5); k = asyncio.create_task(pause_in_ecg(w)); n = 0
        async for s in b.ecg(20): n += len(s)
        await k; assert b.ecg_end == 'FINISHED' and b.ecg_missing and abs(n + b.ecg_missing - 5000) <= 64, (b.ecg_end, b.ecg_missing, n)
    await w.world('finger', 0); await healthy(w, restarts=0)
    return f'pauses of 0.3 to 3.5 s: the pulse is back within 25 s, right even with a pause every second. An ECG keeps its time: {n} samples and a hole of {b.ecg_missing}'

@case
async def erase_while_worn(w):
    """a month of minutes is erased, a sector every second, and each stops the main loop for 50 ms: the pulse must stay right"""
    await w.world('wear', 1); await w.world('skip', 60); await w.world('rubbish', 60)
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0); await b.erase_log(); v = [x.hr_x10 / 10 for x in await take(b.vitals(), 90)]
        assert all(v) and max(abs(x - 62) for x in v) < 4, (min(v), max(v))
        await w.world('skip', 60); assert (await b.info()).flags & P.Flag.WORN
    await healthy(w, restarts=0)
    return f'60 sectors erased while worn, pulse {min(v):.1f} to {max(v):.1f} for a true 62'

@case
async def log_memory_dies(w):
    """the chip of the minute log stops answering, and then does not answer at the start: one restart, and the band goes on without its log. Later it is back"""
    await w.world('wear', 1); await w.world('skip', 3)
    async with loop0.Band(w.phone()) as b: await b.set_time(T0, 0)
    await w.world('skip', 300)
    async with loop0.Band(w.phone()) as b: before = await b.sync()
    await w.world('nor', 0); w.put('t', b'skip 70'); await asyncio.sleep(6); assert w.restarts == ['processor watchdog'], w.restarts; w.waiting.clear()
    await w.world('skip', 130); s = await w.status(); assert s['restarts'] == 1, s
    async with loop0.Band(w.phone()) as b:
        assert [x for x in await take(b.vitals(), 5) if abs(x.hr_x10 / 10 - 62) < 5]; assert (await fails('NO_SENSOR', b.sync()))
        await w.world('nor', 1); await w.world('skip', 130); after = {r.index: r.time for r in await b.sync()}
    assert len(before) >= 4 and all(after.get(r.index) == r.time for r in before) and len(after) > len(before), (before, after)
    return f'one restart, pulse without the log, and all {len(before)} old minutes when the chip answers again'

@case
async def calm_heart(w):
    """a steady heart: the light chip's clock runs a little faster or slower than ours, and no sample may get lost over it"""
    await w.world('wear', 1); await w.world('heart', 60, 10); out = []
    async with loop0.Band(w.phone()) as b:
        await b.set_time(T0, 0)
        for drift in (.998, 1, 1.002):
            await w.world('light_chip', 3, drift); await w.world('skip', 90)
            h = [x.rmssd_x10 / 10 for x in await take(b.hrv(), 420) if x.rmssd_x10]; assert len(h) >= 5, h
            m = sum(h) / len(h); near(m, 14.1, 2, f'variability with the clock at {drift}'); out.append(f'{m:.1f}')
    await healthy(w)
    return f'variability 14.1 ms read as {", ".join(out)} with the clock 0.2 % slow, right and fast'

@case
async def charging(w):
    await w.world('wear', 1); await w.world('battery', 40); await w.world('skip', 60); await w.world('pack', 1); await w.world('skip', 2.5); s = await w.status(); quiet = s['charge_ma']; assert quiet <= 10 and not s['lamps'], 'the pack looks for metal in its first 2 s'
    await w.world('skip', 60); s = await w.status(); assert s['charge_ma'] == 50 and s['lamps'] and s['battery'] < 42, s; assert s['led_ma'] == 0, 'no pulse light on the pack'
    await w.world('skip', 5400); s = await w.status(); assert 90 < s['battery'] <= 100, f'{s["battery"]:.0f} % after an hour and a half'
    await w.world('pack', 0); await w.world('skip', 60); s = await healthy(w); assert s['charge_ma'] == 0
    return f'{quiet:g} mA while the pack looks for metal, then 50 mA'


async def run(names):
    # the numbers in the stand-ins must be those of the real build
    conf = (HERE / '../app/prj.conf').read_text(); k = (HERE / '../app/Kconfig').read_text(); h = (HERE / 'whole/whole.h').read_text(); val = lambda n: int(re.search(rf'#define CONFIG_{n} (\d+)', h)[1])
    for n in ('BT_PERIPHERAL_PREF_LATENCY', 'BT_PERIPHERAL_PREF_TIMEOUT'): assert f'CONFIG_{n}={val(n)}\n' in conf + '\n', n
    for n in ('LOOP0_CHARGE_MA', 'LOOP0_CHARGE_MV'): assert re.search(rf'config {n}\n(?:\t.*\n)*?\tdefault {val(n)}\n', k), n
    assert 'CONFIG_MCUMGR_GRP_IMG_ALLOW_CONFIRM_NON_ACTIVE_SLOT=n\n' in (HERE / '../app/update.conf').read_text(), 'a phone could keep firmware that never ran'
    assert 'CONFIG_REBOOT=y\n' in conf, 'the plain build has no restart of its own'
    if names and names[0] == 'chaos':   # journey.py chaos FROM TO
        def seeded(k):
            async def f(w): return await chaos(w, k)
            f.__name__ = f'chaos_{k}'; return f
        CASES[:] = map(seeded, range(int(names[1]), int(names[2]))); names = []
    todo = [c for c in CASES + LONG if c.__name__ in names] if names else CASES; gate = asyncio.Semaphore(min(6, os.cpu_count() or 2)); bad = 0
    async def one(c):
        nonlocal bad
        async with gate:
            t = time.time()
            with tempfile.TemporaryDirectory() as d:
                try:
                    async with Whole(d, speed=60 if c in (variability, calm_heart) else 20, loud=len(todo) == 1) as w:
                        try: r = await asyncio.wait_for(c(w), 1200 if c in LONG else int(os.environ.get('LOOP0_WAIT', 240)))
                        except Exception:
                            if len(todo) == 1: print('the band then:', await asyncio.wait_for(w.world('status'), 5), '\nits restarts:', w.restarts)
                            raise
                    print(f'  ok    {c.__name__.replace("_", " "):16} {r}  ({time.time() - t:.0f} s)', flush=True)
                except Exception as e:
                    if len(todo) == 1: traceback.print_exc()
                    bad += 1; tb = traceback.extract_tb((e.__cause__ or e).__traceback__); at = [f.lineno for f in tb if f.name == c.__name__] or [f.lineno for f in tb if 'journey' in f.filename]
                    print(f'  FAIL  {c.__name__.replace("_", " "):16} line {at[-1] if at else "?"}: {type(e).__name__} {e}', flush=True)
    await asyncio.gather(*map(one, todo)); print(f'whole band: {len(todo) - bad} of {len(todo)} passed'); return bad
if __name__ == '__main__': sys.exit(1 if asyncio.run(run(sys.argv[1:])) else 0)
