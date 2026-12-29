import 'dart:io';

import 'package:flutter/foundation.dart' show debugPrint;
import 'package:flutter_test/flutter_test.dart';
import 'package:loop0/loop0.dart';
import 'package:loop0_app/model/app_model.dart';
import 'package:loop0_app/model/demo_radio.dart';
import 'package:loop0_app/model/history.dart';
import 'package:loop0_app/model/store.dart';
import 'package:loop0_app/screens/ready.dart';
import 'package:loop0_app/screens/sleep.dart';
import 'package:loop0_app/words.dart';

import 'walk.dart';

/// Naps, a night in parts, and sleeps that cross 18:00: which day they are shown on, what they do to the scores, and how the screens say it.
/// The rules themselves are tested in sdk/dart/test/naps_test.dart.

final today = DateTime(2026, 12, 23);

/// hours after midnight of [today]; before it they are negative
int time(double hour) => unixOf(DateTime(2026, 12, 23, 0, (hour * 60).round()));

/// Minutes on the wrist from [from] to [to], asleep in between as given. The band sees a sleep five minutes late.
List<LogRecord> log(List<(double, double)> asleep, {double from = -48, double to = 18.5, List<(double, double)> off = const []}) {
  final start = time(from), n = (time(to) - start) ~/ 60, still = List.filled(n, false), flag = List.filled(n, false), on = List.filled(n, true);
  void fill(List<bool> v, int a, int b, bool x) {
    for (var i = (a - start) ~/ 60; i < (b - start) ~/ 60; i++) {
      if (i >= 0 && i < n) v[i] = x;
    }
  }

  for (final (a, b) in asleep) {
    fill(still, time(a), time(b), true);
    fill(flag, time(a) + 300, time(b), true);
  }
  for (final (a, b) in off) {
    fill(on, time(a), time(b), false);
  }
  return [
    for (var i = 0; i < n; i++)
      if (on[i])
        LogRecord(
          index: i,
          time: start + 60 * i,
          hrX10: (still[i] ? 520 : 700) + 6 * (i ~/ 12 % 9) + i % 7,
          rmssdMs: 45,
          tempC100: 3340,
          steps: 0,
          confidence: 90,
          flags: Flag.worn | (flag[i] ? Flag.asleep : 0) | (still[i] && i % 53 > 1 ? 0 : Flag.moving),
        ),
  ];
}

DayView day(List<(double, double)> asleep, {int need = 465, double to = 18.5, List<(double, double)> off = const []}) =>
    History(log(asleep, to: to, off: off), Goals(need: need)).dayView(today);

const oneNap = [(-24.0, -17.0), (-10.0, -8.5), (-1.0, 5.5), (13.0, 14.25)], split = [(-1.0, 3.0), (5.0, 8.0)], plain = [(-1.25, 6.5)];

void main() {
  group('days', () {
    test('the three from the issue', () {
      final a = day(const [(0, 5), (14, 15.5)]);
      expect((a.night!.night.asleep, a.slept!.naps.single.asleep, a.slept!.need, a.sleep), (300, 90, 465, 72));
      final h = History(log(const [(0, 5), (14, 15.5), (23, 29.25)], to: 30), const Goals()), next = h.dayView(addDays(today, 1));
      expect((next.night!.night.asleep, next.slept!.need, next.sleep), (375, 375, 100), reason: 'the nap of 90 minutes: 6 h 15 min instead of 7 h 45 min');
      final b = day(split);
      expect((b.night!.night.asleep, b.slept!.asleep, b.slept!.need, b.slept!.naps.length, b.sleep), (240, 420, 465, 0, 92));
      final c = History(log(const [(15, 23)], to: 30), const Goals());
      expect((c.nightOf(today)!.night.asleep, c.nightOf(addDays(today, 1))), (480, null), reason: 'whole, on the day it ends');
    });

    test('Ready does not see naps or a second part', () {
      List<(double, double)> week(List<(double, double)> more) => [for (var d = -9; d <= 0; d++) (d * 24.0 - 1, d * 24.0 + 5), ...more];
      DayView of(List<(double, double)> more) => History(log(week(more), from: -240), const Goals()).dayView(today);
      final alone = of(const []), nap = of(const [(-10, -8.5)]), part = of(const [(7, 9)]);
      expect(alone.readyScore, isNotNull);
      for (final d in [nap, part]) {
        expect(
          (d.readyScore!.score, d.readyScore!.sleep, d.night!.night.hrv, d.night!.night.rest),
          (alone.readyScore!.score, alone.readyScore!.sleep, alone.night!.night.hrv, alone.night!.night.rest),
        );
        expect(d.sleep, greaterThan(alone.sleep!));
      }
      expect(todaySentence(alone, hasBand: true), startsWith('You slept less than you need'));
      expect(todaySentence(nap, hasBand: true), startsWith('Your longest sleep was shorter than your full need'));
    });

    test('while the log grows, a sleep that goes on is never cut or counted twice', () {
      const sleeps = [(-1.0, 6.0), (21.0, 30.0)];
      DayView at(double now) => History(log(sleeps, to: now), const Goals()).dayView(dayOf(DateTime.fromMillisecondsSinceEpoch((time(now) - 60) * 1000)));
      expect(at(21.5).slept!.naps, isEmpty, reason: 'not an hour yet');
      expect((at(23).slept!.naps.single.asleep, at(23).sleep), (120, 92), reason: 'it may still be a nap');
      final after = at(25);
      expect((after.night!.night.asleep, after.slept!.naps.length, after.slept!.need), (240, 0, 465), reason: 'past midnight it is the next night');
      expect(at(30).night!.night.asleep, 540);
      expect(History(log(sleeps, to: 30), const Goals()).dayView(today).slept!.naps, isEmpty);
    });

    test('today before the night has come, and a day without the band', () {
      final d = History(log(const [(-24, -17), (-10, -8.5)], to: .5), const Goals()).dayView(today);
      expect((d.night, d.slept, d.sleep), (null, null, null));
      expect(todaySentence(d, hasBand: true), startsWith('There is no sleep from last night'));
      final gap = History(log(const [(-48, -41), (-34, -32.5), (-1, 6)], from: -72, off: const [(-30, -2)]), const Goals()).dayView(today);
      expect(gap.slept!.need, 465, reason: 'the nap was for the night that is missing');
    });

    test('minutes that come late change the day they belong to', () async {
      final folder = Directory.systemTemp.createTempSync('loop0_naps'), s = Store(folder), all = log(const [(-24, -17), (-10, -8.5), (-1, 5.5)]);
      addTearDown(() => folder.deleteSync(recursive: true));
      await s.load();
      bool late(LogRecord r) => r.time >= time(-11) && r.time < time(-8);
      DayView now() => History(s.minutes, const Goals(), zone: s.zoneAt).dayView(today);
      await s.add([
        for (final r in all)
          if (!late(r)) r,
      ], now: time(19));
      expect((now().slept!.need, now().sleep), (465, 87));
      await s.add(all.where(late).toList(), now: time(19));
      expect((now().slept!.need, now().sleep), (375, 100));
      final older = Store(folder);
      await older.load();
      expect(
        History(older.minutes, const Goals(), zone: older.zoneAt).dayView(today).slept!.need,
        375,
        reason: 'only minutes are stored, so an older file has its naps too',
      );
    });

    test('200 days of minutes', () {
      final long = log([
        for (var d = -199; d <= 0; d++) ...[(d * 24.0 - 1, d * 24.0 + 6), (d * 24.0 + 14, d * 24.0 + 15.5)],
      ], from: -200 * 24);
      final w = Stopwatch()..start(), d = History(long, const Goals()).dayView(today);
      expect((long.length > 280000, d.slept!.need, d.before.length), (true, 375, 14));
      expect(w.elapsedMilliseconds, lessThan(3000));
      debugPrint('200 days: ${w.elapsedMilliseconds} ms');
    });
  });

  test('words', () {
    final nap = day(oneNap);
    expect(needWords(nap), 'You needed 1 h 30 min less than your usual 7 h 45 min, because you napped yesterday from 14:00 to 15:30.');
    expect(napWords(nap), 'Naps count for your next night. It needs 6 h 30 min instead of 7 h 45 min.');
    expect(nightWords(nap), 'Last night, 23:00 to 05:30');
    expect((needWords(day(plain)), napWords(day(plain)), partWords(day(plain))), (null, null, null));
    expect(
      needWords(day(const [(-24, -17), (-13, -11.5), (-8, -7), (.5, 2.5), (6, 12)])),
      'You needed 4 h 30 min less than your usual 7 h 45 min, because you napped yesterday from 11:00 to 12:30, from 16:00 to 17:00 and today from 00:30 to 02:30.',
    );
    expect(nightWords(day(split)), 'Last night, in two parts');
    expect(partWords(day(split)), 'You slept in two parts, and both count. Heart, movement and stages are from the longer one.');
    expect(
      partWords(day(const [(-2, 0), (1.5, 4), (6, 7.5)])),
      'You slept in three parts, and all of them count. Heart, movement and stages are from the longest one.',
    );
    expect(nightWords(day(const [(9, 16)])), 'Longest sleep today, 09:00 to 16:00');
  });

  group('the Sleep screen', () {
    Future<AppModel> open(WidgetTester t, List<(double, double)> asleep, String name, {double text = 1, bool ready = false}) async {
      t.platformDispatcher.textScaleFactorTestValue = text;
      addTearDown(t.platformDispatcher.clearAllTestValues);
      final folder = Directory.systemTemp.createTempSync('loop0_naps'), s = Store(folder);
      late AppModel m;
      await t.runAsync(() async {
        await s.load();
        await s.add(log([for (var d = -9; d <= -2; d++) (d * 24.0 - 1, d * 24.0 + 6), ...asleep], from: -240), now: time(19));
        m = AppModel(radio: DemoRadio(), store: s, clock: () => DateTime(2026, 12, 23, 18, 30), awake: (_) {});
      });
      addTearDown(m.dispose);
      await showScreen(t, m, ready ? const ReadyScreen() : const SleepScreen(), name);
      return m;
    }

    for (final (size, scale) in [('', 1.0), ('-large-text', 1.6)]) {
      testWidgets('with one nap$size', (t) async {
        final h = t.ensureSemantics();
        await open(t, oneNap, 'sleep-nap$size', text: scale);
        expect(find.text('Last night, 23:00 to 05:30'), findsOneWidget);
        expect(find.textContaining('because you napped yesterday from 14:00 to 15:30'), findsOneWidget);
        expect(find.text('6:15'), findsOneWidget, reason: 'needed');
        expect(find.text('Naps'), findsOneWidget);
        expect(find.bySemanticsLabel(RegExp(r'^13:00 to 14:15\s+1 h 15 min$')), findsOneWidget);
        expect(find.textContaining('It needs 6 h 30 min instead of 7 h 45 min'), findsOneWidget);
        await t.ensureVisible(find.text('Naps'));
        await wait(t);
        await save(t, 'sleep-nap$size-below');
        h.dispose();
      });
      testWidgets('with a night in two parts$size', (t) async {
        final h = t.ensureSemantics();
        await open(t, split, 'sleep-split$size', text: scale);
        expect(find.text('Last night, in two parts'), findsOneWidget);
        expect(find.text('7:00'), findsOneWidget, reason: 'asleep, both together');
        expect(find.text('7:45'), findsOneWidget, reason: 'needed');
        expect(find.bySemanticsLabel(RegExp(r'^23:00 to 03:00\s+4 h 0 min$')), findsOneWidget);
        expect(find.bySemanticsLabel(RegExp(r'^05:00 to 08:00\s+3 h 0 min$')), findsOneWidget);
        expect(find.text('Naps'), findsNothing);
        h.dispose();
      });
      testWidgets('without a nap it is as before$size', (t) async {
        await open(t, plain, 'sleep-none$size', text: scale);
        expect(find.text('Last night, 22:45 to 06:30'), findsOneWidget);
        expect(find.text('Naps'), findsNothing);
        expect(find.textContaining('because'), findsNothing);
        expect(find.textContaining('parts'), findsNothing);
      });
    }
    testWidgets('and Ready says that naps do not count there', (t) async {
      await open(t, oneNap, 'ready-nap', ready: true);
      expect(find.text('Naps do not count here. You need 7 h 45 min'), findsOneWidget);
      await open(t, split, 'ready-split', ready: true);
      expect(find.text('Longest sleep 4 h 0 min'), findsOneWidget);
      expect(find.text('Only the longest part counts here. You need 7 h 45 min'), findsOneWidget);
    });
  });
}
