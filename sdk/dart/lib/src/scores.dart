import 'dart:math' as math;

import 'protocol.dart';

// Three daily scores, 0 to 100. Same formulas as the Python and JavaScript SDKs. The weights are our own choice and untested.

(double, double) _spread(List<double> v, double floor) {
  final m = v.reduce((a, b) => a + b) / v.length;
  return (m, math.max(floor, math.sqrt(v.fold(0.0, (a, x) => a + (x - m) * (x - m)) / v.length)));
}

class ReadyScore {
  const ReadyScore(this.score, {required this.start, required this.variability, required this.restingHeart, required this.sleep});
  final int score;
  final double start, variability, restingHeart, sleep;
}

/// How rested you look against your own last nights. null until there are 7 nights.
ReadyScore? ready({
  required double hrv,
  required List<double> hrvNights,
  required double rest,
  required List<double> restNights,
  required int asleep,
  required int need,
}) {
  if (hrvNights.length < 7 || restNights.length < 7 || hrv <= 0 || hrvNights.any((x) => x <= 0)) return null;
  final (m, s) = _spread([for (final x in hrvNights) math.log(x)], 0.08);
  final (r, q) = _spread(restNights, 1.5);
  final v = 14 * ((math.log(hrv) - m) / s).clamp(-2.0, 2.0), h = -8 * ((rest - r) / q).clamp(-2.0, 2.0), z = 40 * (math.min(1.0, asleep / need) - 0.9);
  return ReadyScore((60 + v + h + z).clamp(0.0, 100.0).round(), start: 60, variability: v, restingHeart: h, sleep: z);
}

/// Minutes at 50-60, 60-70, 70-80, 80-90 and 90-100% of the highest heart rate.
List<int> zones(Iterable<double> bpm, double highest) {
  final z = [0, 0, 0, 0, 0];
  for (final b in bpm) {
    if (b >= 0.5 * highest) z[math.min(4, ((b / highest - 0.5) * 10 + 1e-9).floor())]++;
  }
  return z;
}

/// Zone minutes weighted 1 to 5, then bent so 100 is never quite reached.
int effort(List<int> zones) {
  var points = 0;
  for (var i = 0; i < zones.length; i++) {
    points += (i + 1) * zones[i];
  }
  return (100 * (1 - math.exp(-points / 180))).round();
}

/// 80 points for length, 20 for how much of the time in bed was asleep.
int? sleepScore({required int asleep, required int need, required int inBed}) =>
    inBed == 0 ? null : (80 * math.min(1.0, asleep / need) + 20 * math.min(1.0, asleep / inBed)).round();

class Night {
  const Night({required this.start, required this.end, required this.asleep, required this.inBed, this.hrv, this.rest});

  /// Unix seconds
  final int start, end;

  /// minutes
  final int asleep, inBed;

  /// ms, middle of the good minutes
  final int? hrv;

  /// bpm, lowest average of 5 minutes in a row
  final double? rest;
}

/// Splits a log where the time does not go on: the band has started again, or its clock was set back. How the parts lie to each other is not known.
List<List<LogRecord>> stretches(List<LogRecord> log) {
  final out = <List<LogRecord>>[];
  for (final r in log) {
    if (out.isEmpty || r.time < out.last.last.time) out.add([]);
    out.last.add(r);
  }
  return out;
}

/// Minutes. A shorter sleep does not count: an arm that lies still can pass for one.
const int _shortest = 60;

/// Sleeps less than this many minutes apart are one night's rest, in parts.
const int _sameNight = 180;

/// A nap counts for the next night if that begins within this many minutes.
const int _napKeeps = 1440;

/// An earlier time is seconds since the band started: nobody had told it the time.
const int _told = 1700000000;

/// Times, minutes and heart values of the sleep made of the minutes [at] in [rec].
Night _measure(List<LogRecord> rec, List<int> at) {
  final hrv = [
    for (final i in at)
      if (rec[i].rmssdMs > 0) rec[i].rmssdMs,
  ]..sort();
  double? rest;
  for (var k = 4; k < at.length; k++) {
    final q = at.sublist(k - 4, k + 1);
    if (q.any((i) => rec[i].hrX10 == 0) || rec[q[4]].time - rec[q[0]].time >= 330) continue;
    final m = q.fold(0, (a, i) => a + rec[i].hrX10) / 50;
    if (rest == null || m < rest) rest = m;
  }
  return Night(
    start: rec[at.first].time,
    end: rec[at.last].time + 60,
    asleep: at.length,
    inBed: ((rec[at.last].time - rec[at.first].time) / 60).round() + 1,
    hrv: hrv.isEmpty ? null : hrv[hrv.length >> 1],
    rest: rest == null ? null : (rest * 10).round() / 10,
  );
}

/// Every sleep of an hour or more in the minute log (oldest first), in the order of the log. Same rules as [night].
List<Night> sleeps(List<LogRecord> log, {int delay = 5, int gap = 60}) {
  final out = <Night>[];
  for (final part in stretches(log)) {
    final keep = List.filled(part.length, false);
    for (var i = 0; i < part.length; i++) {
      if (part[i].flags & Flag.asleep == 0) continue;
      for (var k = i; k >= 0 && part[i].time - part[k].time <= 60 * delay + 30; k--) {
        keep[k] = true;
      }
    }
    var now = <int>[];
    void close() {
      if (now.length >= _shortest) out.add(_measure(part, now));
      now = [];
    }

    for (var i = 0; i < part.length; i++) {
      if (!keep[i]) continue;
      if (now.isNotEmpty && part[i].time - part[now.last].time > 60 * gap) close();
      now.add(i);
    }
    close();
  }
  return out;
}

/// The longest sleep in the minute log (oldest first), or null below one hour. The first one if two are equally long. Same rules as night() in the Python SDK:
/// the 5 still minutes before the flag are added back, pauses under an hour belong to the night, lying still but awake counts as asleep.
/// A night never reaches over a restart of the band, see [stretches]. A start below 1700000000 is seconds since the band started: nobody had told it the time.
/// For a log of many days, with naps, see [sleepDays].
Night? night(List<LogRecord> log, {int delay = 5, int gap = 60}) {
  Night? best;
  for (final n in sleeps(log, delay: delay, gap: gap)) {
    if (best == null || n.asleep > best.asleep) best = n;
  }
  return best;
}

/// The sleep a night needs after naps: less by their length, but not below an hour. No night is shorter than that, so whoever slept enough in all gets every point for length.
int needAfterNaps(int need, int naps) => math.max(math.min(need, _shortest), need - naps);

/// A day with a sleep in it, from [sleepDays].
class SleepDay {
  const SleepDay({required this.day, required this.night, required this.parts, required this.naps, required this.napsBefore, required this.need});

  /// as in 2026-12-24: the day the night ends, by the clock where it was
  final String day;

  /// The longest sleep of the day. Variability and resting heart rate are its own.
  final Night night;

  /// The whole rest of that night, oldest first, the night itself among them. A shorter sleep less than three hours before or after a longer one is part of the same rest, and of its day.
  final List<Night> parts;

  /// every other sleep of the day
  final List<Night> naps;

  /// The naps since the night before that lower the need of this one. A nap counts once, for the next night, if that begins within 24 hours.
  final List<Night> napsBefore;

  /// minutes this night needs, after [napsBefore]
  final int need;

  /// minutes, all parts together
  int get asleep => parts.fold(0, (a, n) => a + n.asleep);
  int get inBed => parts.fold(0, (a, n) => a + n.inBed);

  /// The Sleep score. Another part never makes it lower than the night alone.
  int get score => math.max(sleepScore(asleep: asleep, need: need, inBed: inBed)!, sleepScore(asleep: night.asleep, need: need, inBed: night.inBed)!);
}

/// The minute log (oldest first) as days, oldest first. Only days with a sleep. Same rules as sleep_days() in the Python SDK.
/// A sleep stays whole and belongs to the day it ends, by the clock where it was: [zone] gives minutes east of UTC. Left out, it is that of this computer.
/// [ready] does not look at naps: give it the night's own minutes and the full [need].
/// Sleeps from before the band was told the time are left out: nobody can say on which day they were.
List<SleepDay> sleepDays(List<LogRecord> log, {required int need, int Function(int unix)? zone}) {
  final east = zone ?? (t) => DateTime.fromMillisecondsSinceEpoch(t * 1000).timeZoneOffset.inMinutes;
  int order(Night a, Night b) => a.start != b.start ? a.start.compareTo(b.start) : a.end.compareTo(b.end);
  final s = [
    for (final n in sleeps(log))
      if (n.start >= _told) n,
  ]..sort(order);
  // of two equal sleeps the first is the longer one, as in night()
  bool longer(int a, int b) => s[a].asleep > s[b].asleep || s[a].asleep == s[b].asleep && a < b;
  // climbs from a sleep to the longest one of its rest
  int main(int i) {
    while (true) {
      int? up;
      for (final k in [i - 1, i + 1]) {
        if (k < 0 || k >= s.length || s[math.max(i, k)].start - s[math.min(i, k)].end >= 60 * _sameNight) continue;
        if (longer(k, up ?? i)) up = k;
      }
      if (up == null) return i;
      i = up;
    }
  }

  final days = <int, List<(int, int)>>{};
  for (var i = 0; i < s.length; i++) {
    final m = main(i), t = s[m].end - 60; // the last minute asleep: a sleep that ends at midnight belongs to the day before it
    (days[(t + east(t) * 60) ~/ 86400] ??= []).add((m, i));
  }
  final found = [
    for (final e in days.entries)
      () {
        final n = e.value.map((x) => x.$1).reduce((a, b) => longer(b, a) ? b : a);
        return (
          day: DateTime.utc(1970, 1, 1 + e.key).toIso8601String().substring(0, 10),
          night: s[n],
          parts: [
            for (final (m, i) in e.value)
              if (m == n) s[i],
          ],
          naps: [
            for (final (m, i) in e.value)
              if (m != n) s[i],
          ],
          before: <Night>[],
        );
      }(),
  ]..sort((a, b) => order(a.night, b.night));
  for (final p in [for (final d in found) ...d.naps]..sort(order)) {
    final d = found.where((d) => d.night.start >= p.end).firstOrNull;
    if (d != null && d.night.start - p.end <= 60 * _napKeeps) d.before.add(p);
  }
  return [
    for (final d in found)
      SleepDay(
        day: d.day,
        night: d.night,
        parts: d.parts,
        naps: d.naps,
        napsBefore: d.before,
        need: needAfterNaps(need, d.before.fold(0, (a, p) => a + p.asleep)),
      ),
  ];
}

/// Beats a minute in an ECG recording (microvolts, 250 a second), or null when the beats are not clear enough. Counts beats only; it says nothing about rhythm.
/// null in [uv] is a sample that was lost: no beat is looked for in a gap, and no time between beats is measured across one.
int? ecgRate(List<int?> uv, {int hz = 250}) {
  // steepness over 16 ms, summed over 80 ms: tall for the sharp main peak, small for slow waves and drift
  final n = uv.length, k = hz ~/ 60, w = hz * 2 ~/ 25, parts = <(int, int)>[];
  for (var i = 0; i < n; i++) {
    if (uv[i] == null) continue;
    if (i > 0 && uv[i - 1] != null) {
      parts.last = (parts.last.$1, i + 1);
    } else {
      parts.add((i, i + 1));
    }
  }
  if (parts.fold(0, (a, p) => a + p.$2 - p.$1) < hz * 4) return null;
  final e = List.filled(n, 0.0), sum = List.filled(n + 1, 0.0);
  for (final (from, to) in parts) {
    for (var i = from; i < to; i++) {
      final d = i < from + k ? 0.0 : (uv[i]! - uv[i - k]!).toDouble();
      sum[i + 1] = sum[i] + d * d;
    }
    for (var i = from; i < to; i++) {
      e[i] = sum[math.min(to, i + w)] - sum[i];
    }
  }
  final tops = [
    for (var i = 0; i + hz * 2 <= n; i += hz * 2)
      if (uv.sublist(i, i + hz * 2).where((x) => x == null).length <= hz) e.sublist(i, i + hz * 2).reduce(math.max),
  ]..sort();
  if (tops.isEmpty) return null;
  final limit = tops[tops.length ~/ 2] * 0.3;
  if (limit < 2500) return null;
  final gaps = <int>[];
  var count = 0;
  for (final (from, to) in parts) {
    final beats = <int>[];
    // next to a gap a beat may be cut in two
    for (var i = math.max(1, from == 0 ? 0 : from + k), end = to == n ? n - 1 : to - w; i < end; i++) {
      if (e[i] < limit || e[i] < e[i - 1] || e[i] <= e[i + 1]) continue;
      if (beats.isEmpty || i - beats.last > hz ~/ 4) {
        beats.add(i);
      } else if (e[i] > e[beats.last]) {
        beats.last = i;
      }
    }
    count += beats.length;
    gaps.addAll([for (var i = 1; i < beats.length; i++) beats[i] - beats[i - 1]]);
  }
  if (count < 4 || gaps.length < 3) return null;
  final sorted = [...gaps]..sort(), middle = sorted[sorted.length ~/ 2];
  // unclear when a third of the gaps are far from the middle one, or a beat longer than 3 s is missing
  if (gaps.where((g) => (g - middle).abs() > middle * 0.25).length > gaps.length / 3 || sorted.last > hz * 3) return null;
  final rate = (60 * hz / middle).round();
  return rate < 25 || rate > 230 ? null : rate;
}
