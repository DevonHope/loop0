import 'dart:convert';
import 'dart:io';

import 'package:loop0/loop0.dart';
import 'package:test/test.dart';

/// The log of a case in ../naps.json, minute by minute.
List<LogRecord> minutes(Map<String, dynamic> c) {
  final out = <LogRecord>[];
  for (final r in (c['log'] as List).cast<List<dynamic>>()) {
    final [t, n, h, v, f] = r.cast<int>();
    for (var k = 0; k < n; k++) {
      out.add(
        LogRecord(
          index: out.length,
          time: t + 60 * k,
          hrX10: h == 0 ? 0 : h + k * 7 % 11,
          rmssdMs: v == 0 ? 0 : v + k % 5,
          tempC100: 0,
          steps: 0,
          confidence: 0,
          flags: f,
        ),
      );
    }
  }
  return out;
}

List<num?>? brief(Night? n) => n == null ? null : [n.start, n.end, n.asleep, n.inBed, n.hrv, n.rest];

void same(Map<String, dynamic> c) {
  final log = minutes(c), zone = (c['zone'] as List).cast<List<dynamic>>();
  expect(brief(night(log)), c['night'], reason: '${c['name']}');
  expect(sleeps(log).map(brief), c['sleeps'], reason: '${c['name']}');
  expect(
    [
      for (final d in sleepDays(log, need: c['need'] as int, zone: (t) => zone.lastWhere((z) => (z[0] as int) <= t)[1] as int))
        {
          'day': d.day,
          'night': brief(d.night),
          'parts': [...d.parts.map(brief)],
          'naps': [...d.naps.map(brief)],
          'naps_before': [...d.napsBefore.map(brief)],
          'asleep_min': d.asleep,
          'in_bed_min': d.inBed,
          'need_min': d.need,
          'score': d.score,
        },
    ],
    c['days'],
    reason: '${c['name']}',
  );
}

void main() {
  test('naps, nights in parts and days, as in the Python SDK', () {
    final cases = ((jsonDecode(File('../naps.json').readAsStringSync()) as Map)['cases'] as List).cast<Map<String, dynamic>>();
    expect(cases.length, greaterThan(20));
    cases.forEach(same);
  });

  test('the same on 400 random logs', () async {
    final p = await Process.run('python3', ['test_naps.py', '--random', '400'], workingDirectory: '../python');
    expect(p.exitCode, 0, reason: '${p.stderr}');
    final cases = (jsonDecode(p.stdout as String) as List).cast<Map<String, dynamic>>();
    expect(cases.length, 400);
    cases.forEach(same);
  });

  test('the need never falls below an hour, and a zone may be left out', () {
    expect(
      [
        for (final n in [0, 90, 404, 405, 406, 5000]) needAfterNaps(465, n),
      ],
      [465, 375, 61, 60, 60, 60],
    );
    expect(needAfterNaps(30, 90), 30);
    final noon = DateTime(2026, 12, 24, 12).millisecondsSinceEpoch ~/ 1000;
    final log = minutes({
      'log': [
        [noon, 100, 520, 45, 66],
      ],
    });
    expect(sleepDays(log, need: 465).single.day, '2026-12-24');
  });
}
