// Three daily scores, 0 to 100. Same formulas as the Python SDK. Weights are our own choice and untested.
const SHORTEST = 60, SAME_NIGHT = 180, NAP_KEEPS = 1440, TOLD = 1700000000; // minutes, and the first time that can be a date. Why: scores.py
const clip = (x, lo, hi) => Math.min(hi, Math.max(lo, x));
const spread = (v, floor) => { const m = v.reduce((a, b) => a + b, 0) / v.length; return [m, Math.max(floor, Math.sqrt(v.reduce((a, x) => a + (x - m) ** 2, 0) / v.length))]; };
export function ready(hrv, hrvNights, rest, restNights, asleep, need) {
  if (hrvNights.length < 7 || restNights.length < 7 || Math.min(...hrvNights) <= 0 || hrv <= 0) return null;
  const [m, s] = spread(hrvNights.map(Math.log), 0.08), [r, q] = spread(restNights, 1.5);
  const parts = { start: 60, variability: 14 * clip((Math.log(hrv) - m) / s, -2, 2), restingHeart: -8 * clip((rest - r) / q, -2, 2), sleep: 40 * (Math.min(1, asleep / need) - 0.9) };
  return { score: Math.round(clip(Object.values(parts).reduce((a, b) => a + b), 0, 100)), parts };
}
export function zones(bpm, max) { const z = [0, 0, 0, 0, 0]; for (const b of bpm) if (b >= 0.5 * max) z[Math.min(4, Math.floor((b / max - 0.5) * 10 + 1e-9))]++; return z; }
export const effort = (z) => Math.round(100 * (1 - Math.exp(-z.reduce((a, m, i) => a + (i + 1) * m, 0) / 180)));
export const sleep = (asleep, need, inBed) => inBed ? Math.round(80 * Math.min(1, asleep / need) + 20 * Math.min(1, asleep / inBed)) : null;
/** Splits a log where the time does not go on: the band has started again, or its clock was set back. How the parts lie to each other is not known. */
export function stretches(rec) { const out = []; for (const r of rec) { if (!out.length || r.time < out.at(-1).at(-1).time) out.push([]); out.at(-1).push(r); } return out; }
function measure(n) {
  const hrv = n.map((r) => r.rmssd_ms).filter(Boolean).sort((a, b) => a - b), low = [];
  for (let k = 4; k < n.length; k++) { const q = n.slice(k - 4, k + 1); if (q.every((r) => r.hr_x10) && q[4].time - q[0].time < 330) low.push(q.reduce((a, r) => a + r.hr_x10, 0) / 50); }
  return { start: n[0].time, end: n.at(-1).time + 60, asleepMin: n.length, inBedMin: Math.round((n.at(-1).time - n[0].time) / 60) + 1,
    hrvMs: hrv.length ? hrv[hrv.length >> 1] : null, restBpm: low.length ? Math.round(Math.min(...low) * 10) / 10 : null };
}
/** Every sleep of an hour or more in the minute log (records from sync, oldest first), in the order of the log. Each looks like the result of night(), and follows the same rules. */
export function sleeps(records, flag = 64, delay = 5, gap = 60) {
  const out = [];
  for (const rec of stretches(records)) {
    const keep = new Set(); let last = null;
    rec.forEach((r, i) => { if (r.flags & flag) for (let k = i; k >= 0 && r.time - rec[k].time <= 60 * delay + 30; k--) keep.add(k); });
    for (const i of [...keep].sort((a, b) => a - b)) { if (last === null || rec[i].time - last > 60 * gap) out.push([]); out.at(-1).push(rec[i]); last = rec[i].time; }
  }
  return out.filter((n) => n.length >= SHORTEST).map(measure);
}
/** The longest sleep in the minute log (records from sync, oldest first), or null below one hour. Same rules as night() in the Python SDK:
 * the 5 still minutes before the flag are added back, pauses under an hour belong to the night, lying still but awake counts as asleep.
 * A night never reaches over a restart of the band, see stretches(). A start below 1700000000 is seconds since the band started: nobody had told it the time.
 * For a log of many days, with naps, see sleepDays(). */
export const night = (records, flag = 64, delay = 5, gap = 60) => sleeps(records, flag, delay, gap).reduce((a, b) => (a && a.asleepMin >= b.asleepMin ? a : b), null);
/** The sleep a night needs after naps: less by their length, but not below an hour, the shortest night there is. */
export const needAfterNaps = (need, naps) => Math.max(Math.min(need, SHORTEST), need - naps);
/** The minute log as days, oldest first: { day: '2026-12-24', night, parts, naps, napsBefore, asleepMin, inBedMin, needMin, score }. Only days with a sleep. Same rules as sleep_days() in the Python SDK:
 * a sleep stays whole and belongs to the day it ends, by the clock where it was. zone gives minutes east of UTC: a number, or a function of the unix time. Left out, it is that of this computer.
 * night is the longest sleep of the day, with its own heart values. parts is the whole rest of that night, the night itself among them: a shorter sleep less than three hours from a longer one is part of it.
 * naps are the other sleeps of the day. napsBefore are the naps since the night before: they lower the need of this one. ready() does not look at naps: give it night.asleepMin and the full need. */
export function sleepDays(records, need, zone = (t) => -new Date(t * 1000).getTimezoneOffset()) {
  const east = typeof zone === 'function' ? zone : () => zone, sum = (v, k) => v.reduce((a, n) => a + n[k], 0);
  const s = sleeps(records).filter((n) => n.start >= TOLD).sort((a, b) => a.start - b.start || a.end - b.end);
  const longer = (a, b) => s[a].asleepMin > s[b].asleepMin || (s[a].asleepMin === s[b].asleepMin && a < b), longest = (v) => v.reduce((a, b) => (longer(b, a) ? b : a));
  const main = (i) => { for (;;) { const near = [i - 1, i + 1].filter((k) => s[k] && s[Math.max(i, k)].start - s[Math.min(i, k)].end < 60 * SAME_NIGHT && longer(k, i)); if (!near.length) return i; i = longest(near); } };
  const days = new Map();
  s.forEach((_, i) => { const m = main(i), t = s[m].end - 60, day = Math.floor((t + east(t) * 60) / 86400); if (!days.has(day)) days.set(day, []); days.get(day).push([m, i]); });
  const out = [...days].map(([day, v]) => { const n = longest(v.map(([m]) => m));
    return { day: new Date(day * 86400e3).toISOString().slice(0, 10), night: s[n], parts: v.filter(([m]) => m === n).map(([, i]) => s[i]), naps: v.filter(([m]) => m !== n).map(([, i]) => s[i]), napsBefore: [] }; });
  out.sort((a, b) => a.night.start - b.night.start);
  for (const p of out.flatMap((d) => d.naps).sort((a, b) => a.start - b.start)) { const d = out.find((x) => x.night.start >= p.end); if (d && d.night.start - p.end <= 60 * NAP_KEEPS) d.napsBefore.push(p); }
  for (const d of out) {
    d.asleepMin = sum(d.parts, 'asleepMin'); d.inBedMin = sum(d.parts, 'inBedMin'); d.needMin = needAfterNaps(need, sum(d.napsBefore, 'asleepMin'));
    d.score = Math.max(sleep(d.asleepMin, d.needMin, d.inBedMin), sleep(d.night.asleepMin, d.needMin, d.night.inBedMin)); // another part never makes it lower than the night alone
  }
  return out;
}
