"""Three daily scores, 0 to 100. The formulas are open and short on purpose.
The weights are our own choice. They have not been tested against any health outcome."""
from datetime import date, datetime, timedelta
from math import exp, log, sqrt
SHORTEST_MIN = 60      # a shorter sleep does not count: an arm that lies still can pass for one
SAME_NIGHT_MIN = 180   # sleeps less than this apart are one night's rest, in parts
NAP_KEEPS_MIN = 1440   # a nap counts for the next night if that begins within a day
TOLD = 1700000000      # an earlier time is seconds since the band started: nobody had told it the time
def _round(x):
    """halves go up, as in JavaScript and Dart. Python's own round() sends them to the even number, and 62.5 would be 62 here and 63 there"""
    n = int(x)
    return n + (x - n >= .5)
def _sum(v):
    """plain adding, as in the other two: Python's own sum() has corrected the last digits since 3.12"""
    t = 0.0
    for x in v:
        t += x
    return t
def _spread(v, floor):
    m = _sum(v) / len(v)
    return m, max(floor, sqrt(_sum((x - m) * (x - m) for x in v) / len(v)))
def _clip(x, lo, hi):
    return min(hi, max(lo, x))
def ready(hrv_ms, hrv_nights, rest_bpm, rest_nights, asleep_min, need_min):
    """How rested you look against your own last nights. None until there are 7 nights.
    Returns (score, parts): the parts add up to the score before rounding and limits."""
    if len(hrv_nights) < 7 or len(rest_nights) < 7 or min(hrv_nights) <= 0 or hrv_ms <= 0:
        return None
    m, s = _spread([log(x) for x in hrv_nights], 0.08)
    r, q = _spread(rest_nights, 1.5)
    parts = {"start": 60.0,
             "variability": 14 * _clip((log(hrv_ms) - m) / s, -2, 2),
             "resting_heart": -8 * _clip((rest_bpm - r) / q, -2, 2),
             "sleep": 40 * (min(1.0, asleep_min / need_min) - 0.9)}
    return _round(_clip(_sum(parts.values()), 0, 100)), parts
def zones(bpm_per_minute, max_bpm):
    """Minutes at 50-60, 60-70, 70-80, 80-90 and 90-100% of the highest heart rate."""
    z = [0] * 5
    for b in bpm_per_minute:
        if b >= 0.5 * max_bpm:
            z[min(4, int((b / max_bpm - 0.5) * 10 + 1e-9))] += 1
    return z
def effort(z):
    """Zone minutes weighted 1 to 5 (Edwards' method), then bent so 100 is never quite reached."""
    return _round(100 * (1 - exp(-sum((i + 1) * m for i, m in enumerate(z)) / 180)))
def sleep(asleep_min, need_min, in_bed_min):
    """80 points for length, 20 for how much of the time in bed was asleep."""
    return _round(80 * min(1.0, asleep_min / need_min) + 20 * min(1.0, asleep_min / in_bed_min)) if in_bed_min else None
def stretches(records):
    """Splits a log where the time does not go on: the band has started again, or its clock was set back. How the parts lie to each other is not known."""
    out = []
    for r in records:
        if not out or r.time < out[-1][-1].time:
            out.append([])
        out[-1].append(r)
    return out
def kept(rec, asleep_flag=64, delay_min=5):
    """the minutes of one stretch that count as asleep: the flag, and the 5 still minutes before it"""
    keep = set()
    for i, r in enumerate(rec):
        if r.flags & asleep_flag:
            k = i
            while k >= 0 and r.time - rec[k].time <= 60 * delay_min + 30:
                keep.add(k)
                k -= 1
    return keep
def _measure(n):
    """times, minutes and heart values of one sleep"""
    hrv = sorted(r.rmssd_ms for r in n if r.rmssd_ms)
    low = [sum(r.hr_x10 for r in q) / 50 for q in zip(n, n[1:], n[2:], n[3:], n[4:]) if all(r.hr_x10 for r in q) and q[4].time - q[0].time < 330]
    return {"start": n[0].time, "end": n[-1].time + 60, "asleep_min": len(n),
            "in_bed_min": _round((n[-1].time - n[0].time) / 60) + 1,
            "hrv_ms": hrv[len(hrv) // 2] if hrv else None, "rest_bpm": _round(min(low) * 10) / 10 if low else None}
def sleeps(records, asleep_flag=64, delay_min=5, gap_min=60):
    """Every sleep of an hour or more in the minute log (LogRecord objects, oldest first), in the order of the log. Each looks like the result of night(), and follows the same rules."""
    out = []
    for rec in stretches(records):
        last = None
        for i in sorted(kept(rec, asleep_flag, delay_min)):
            if last is None or rec[i].time - last > 60 * gap_min:
                out.append([])
            out[-1].append(rec[i])
            last = rec[i].time
    return [_measure(n) for n in out if len(n) >= SHORTEST_MIN]
def night(records, asleep_flag=64, delay_min=5, gap_min=60):
    """The longest sleep in the minute log (LogRecord objects, oldest first), or None below one hour. The first one if two are equally long.
    The band marks a minute as asleep once the arm has been still for 5 minutes, so those 5 are added back.
    Pauses shorter than an hour belong to the same night. Lying still but awake counts as asleep.
    A night never reaches over a restart of the band, see stretches(). A start below 1700000000 is seconds since the band started: nobody had told it the time.
    hrv_ms is the middle value of the good minutes; rest_bpm the lowest average of 5 minutes in a row. None if there are none.
    For a log of many days, with naps, see sleep_days()."""
    return max(sleeps(records, asleep_flag, delay_min, gap_min), key=lambda n: n["asleep_min"], default=None)
def need_after_naps(need_min, nap_min):
    """The sleep a night needs after naps: less by their length, but not below an hour. No night is shorter than that, so whoever slept enough in all gets every point for length."""
    return max(min(need_min, SHORTEST_MIN), need_min - nap_min)
def _local(t):
    return datetime.fromtimestamp(t).astimezone().utcoffset().total_seconds() / 60
def sleep_days(records, need_min, zone=None):
    """The minute log as days, oldest first: the night of each day, its naps, and the Sleep score. Only days with a sleep.
    A sleep stays whole and belongs to the day it ends, by the clock where it was. zone gives minutes east of UTC: a number, or a function of the unix time. Left out, it is that of this computer.
    night      the longest sleep of the day. Variability and resting heart rate are its own
    parts      the whole rest of that night, oldest first, the night itself among them. A shorter sleep less than three hours before or after a longer one is part of the same rest, and of its day
    naps       every other sleep of the day
    naps_before  the naps since the night before that lower the need of this one. A nap counts once, for the next night, if that begins within 24 hours
    asleep_min, in_bed_min  all parts together. need_min  the need after naps_before. score  sleep() of these three; another part never makes it lower than the night alone
    ready() does not look at naps: give it the night's own asleep_min and the full need.
    Sleeps from before the band was told the time are left out: nobody can say on which day they were."""
    east = _local if zone is None else zone if callable(zone) else lambda t: zone
    s = sorted((n for n in sleeps(records) if n["start"] >= TOLD), key=lambda n: (n["start"], n["end"]))
    size = lambda i: (s[i]["asleep_min"], -i)      # of two equal sleeps the first is the longer one, as in night()
    def main(i):
        """climbs from a sleep to the longest one of its rest"""
        while True:
            near = [k for k in (i - 1, i + 1) if 0 <= k < len(s) and s[max(i, k)]["start"] - s[min(i, k)]["end"] < 60 * SAME_NIGHT_MIN and size(k) > size(i)]
            if not near:
                return i
            i = max(near, key=size)
    days = {}
    for i in range(len(s)):
        m = main(i)
        t = s[m]["end"] - 60      # the last minute asleep: a sleep that ends at midnight belongs to the day before it
        days.setdefault(int((t + east(t) * 60) // 86400), []).append((m, i))
    out = []
    for day, v in days.items():
        n = max((m for m, _ in v), key=size)
        out.append({"day": (date(1970, 1, 1) + timedelta(day)).isoformat(), "night": s[n], "parts": [s[i] for m, i in v if m == n],
                    "naps": [s[i] for m, i in v if m != n], "naps_before": []})
    out.sort(key=lambda d: d["night"]["start"])
    for p in sorted((p for d in out for p in d["naps"]), key=lambda p: p["start"]):
        d = next((d for d in out if d["night"]["start"] >= p["end"]), None)
        if d and d["night"]["start"] - p["end"] <= 60 * NAP_KEEPS_MIN:
            d["naps_before"].append(p)
    for d in out:
        n = d["night"]
        d["asleep_min"], d["in_bed_min"] = sum(p["asleep_min"] for p in d["parts"]), sum(p["in_bed_min"] for p in d["parts"])
        d["need_min"] = need_after_naps(need_min, sum(p["asleep_min"] for p in d["naps_before"]))
        d["score"] = max(sleep(d["asleep_min"], d["need_min"], d["in_bed_min"]), sleep(n["asleep_min"], d["need_min"], n["in_bed_min"]))
    return out
