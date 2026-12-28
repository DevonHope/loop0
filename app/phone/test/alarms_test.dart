import 'dart:io';
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:loop0/loop0.dart';
import 'package:loop0_app/model/alarms.dart';
import 'package:loop0_app/model/app_model.dart';
import 'package:loop0_app/model/history.dart';
import 'package:loop0_app/model/store.dart';
import 'package:loop0_app/screens/alarms.dart';
import 'package:loop0_app/screens/band.dart';
import 'package:loop0_app/widgets.dart';
import 'package:loop0_app/words.dart';

import 'fake_band.dart';
import 'walk.dart' show save, showScreen;

/// Friday
final DateTime noon = DateTime(2026, 12, 25, 12);
int unix(DateTime t) => t.millisecondsSinceEpoch ~/ 1000;

/// what the band holds: minute:days of each
String held(FakeBand r) => [for (var i = 1; i < r.list.length; i += 4) '${r.list[i] | r.list[i + 1] << 8}:${r.list[i + 2]}'].join(' ');

/// The contrast of every text on the screen, from the colours it is given: its own, and that of the nearest surface behind it.
List<double> contrasts(WidgetTester t) {
  final all = <double>[];
  for (final e in find.byType(RichText).evaluate()) {
    final text = e.widget as RichText;
    if (text.text.toPlainText().trim().isEmpty) continue;
    Color? behind;
    e.visitAncestorElements((a) {
      final c = switch (a.widget) {
        ColoredBox(:final color) => color,
        DecoratedBox(decoration: BoxDecoration(:final color?)) => color,
        Material(:final color?) => color,
        _ => null,
      };
      if (c != null && c.a == 1) behind = c;
      if (a.widget case Opacity(:final opacity) when opacity < 1) all.add(0); // paler than its colour says
      return behind == null;
    });
    final ink = text.text.style!.color!, l = [ink.computeLuminance(), behind!.computeLuminance()]..sort();
    all.add(ink.a < 1 ? 0 : (l[1] + .05) / (l[0] + .05));
  }
  return all;
}

void main() {
  late Directory home;
  setUp(() => home = Directory.systemTemp.createTempSync('loop0_alarms'));
  tearDown(() => home.deleteSync(recursive: true));

  Future<AppModel> model(FakeBand r, {Map<String, Object?> kept = const {}, bool start = true}) async {
    final s = Store(Directory('${home.path}/a'));
    await s.load();
    if (kept.isNotEmpty) await s.set(kept);
    final m = AppModel(radio: r, store: s, clock: () => at(r.now), retry: const Duration(milliseconds: 30), firmware: () async => null);
    addTearDown(() async {
      await m.shut();
      m.dispose();
    });
    if (start) await m.pair('x', r.band('x'));
    return m;
  }

  Future<void> until(bool Function() ok) async {
    for (var i = 0; !ok(); i++) {
      if (i > 2000) fail('waited 10 s');
      await Future<void>.delayed(const Duration(milliseconds: 5));
    }
  }

  Future<void> settled(AppModel m) => until(() => m.link == LinkState.connected && m.syncing == null && (m.alarmOnBand || !m.alarmOn));

  group('the next ring', () {
    test('as a calendar says, for 3,000 lists, moments and zones', () {
      final dice = math.Random(14);
      for (var k = 0; k < 3000; k++) {
        final now = DateTime.fromMillisecondsSinceEpoch((1700000000 + dice.nextInt(400000000)) * 1000, isUtc: true), zone = (dice.nextInt(109) - 48) * 15;
        final all = [
          for (var i = dice.nextInt(9); i > 0; i--) Alarm(dice.nextInt(1440), days: dice.nextInt(3) == 0 ? dice.nextInt(128) : 1 << dice.nextInt(7)),
        ];
        var t = unix(now) ~/ 60 * 60 + 60, left = 9 * 1440;
        for (; left > 0; t += 60, left--) {
          final here = t ~/ 60 + zone, day = (here ~/ 1440 + 3) % 7;
          if (all.any((a) => a.minute == here % 1440 && (a.days == 0 || a.days >> day & 1 == 1))) break;
        }
        expect(bandRings(all, now, zone), left == 0 ? 0 : t, reason: '$now, $zone, ${packed(all)}');
      }
    });
    test('days', () {
      expect(const Alarm(420, days: Alarm.weekdays).next(noon), DateTime(2026, 12, 28, 7));
      expect(const Alarm(420, days: Alarm.weekend).next(noon), DateTime(2026, 12, 26, 7));
      expect(const Alarm(720, days: 16).next(noon), DateTime(2027, 1, 1, 12), reason: 'this minute has begun: in a week');
      expect(const Alarm(721, days: 0).next(noon), DateTime(2026, 12, 25, 12, 1));
    });
    test('in words', () {
      expect([0, 127, 31, 96, 4, 64, 21].map(daysWords), [
        'Once',
        'Every day',
        'Monday to Friday',
        'Saturday and Sunday',
        'Every Wednesday',
        'Every Sunday',
        'Mon, Wed, Fri',
      ]);
      expect((alarmWords(null), alarmWords(noon)), ('Off', 'Fri 12:00'));
    });
    // New York goes from 02:00 to 03:00 on 8 March 2026, and back from 02:00 to 01:00 on 1 November
    test(
      'over a change of the clocks (run with TZ=America/New_York)',
      () {
        int ring(List<Alarm> a, DateTime now) => bandRings(a, now, zoneFor(a, now));
        const morning = [Alarm(420)];
        for (final now in [DateTime(2026, 3, 7, 22), DateTime(2026, 10, 31, 22)]) {
          expect(ring(morning, now), unix(morning.single.next(now)), reason: 'the morning after is right without the phone');
          expect(zoneFor(morning, now), isNot(now.timeZoneOffset.inMinutes));
        }
        expect(ring(const [Alarm(150)], DateTime(2026, 3, 7, 22)), unix(DateTime(2026, 3, 8, 3, 30)), reason: '02:30 does not exist that night');
        // told the winter time already, the band would ring the alarm of 21:30 a second time an hour later
        expect(zoneFor(const [Alarm(420), Alarm(21 * 60 + 30)], DateTime(2026, 10, 31, 22)), -240);
      },
      skip: DateTime(2026, 7).timeZoneOffset.inMinutes == -240 && DateTime(2026).timeZoneOffset.inMinutes == -300 ? false : 'this computer is not in New York',
    );
  });

  group('the list and the band', () {
    test('a change goes there at once, and again at every connection', () async {
      final r = FakeBand(unix(noon)), m = await model(r);
      await settled(m);
      expect((m.alarmOn, m.alarmOnBand, m.nextAlarm, held(r)), (false, false, null, ''));
      await m.setAlarms(const [Alarm(510, days: Alarm.weekend), Alarm(405, days: Alarm.weekdays), Alarm(60, on: false)]);
      expect(m.alarmOnBand, isTrue);
      expect(held(r), '405:31 510:96', reason: 'one that is off stays in the app');
      expect(m.alarms.map((a) => a.minute), [60, 405, 510]);
      expect((r.zone, m.nextAlarm), (noon.timeZoneOffset.inMinutes, DateTime(2026, 12, 26, 8, 30)));
      r
        ..restart()
        ..lose();
      expect(held(r), '');
      await until(() => r.opened == 2);
      await settled(m);
      expect(held(r), '405:31 510:96');
      expect(r.zone, noon.timeZoneOffset.inMinutes);
      expect(r.one, 0);
    });
    test('kept on the phone, at most eight', () async {
      final r = FakeBand(unix(noon)), m = await model(r);
      await m.setAlarms([for (var i = 0; i < 10; i++) Alarm(i)]);
      expect((m.alarms.length, held(r).split(' ').length, m.alarmOnBand), (8, 8, true));
      final s = Store(Directory('${home.path}/a'));
      await s.load();
      expect((s.settings['alarms'] as List).length, 8);
    });
    test('a band in another time zone is told where it is', () async {
      final r = FakeBand(unix(noon))..off = 0,
          m = await model(
            r,
            kept: {
              'alarms': [const Alarm(405).pack()],
              'zone': noon.timeZoneOffset.inMinutes,
            },
          );
      await settled(m);
      expect(
        (r.zone, m.alarmOnBand),
        (noon.timeZoneOffset.inMinutes, true),
        reason: 'the app thought that it had told this band, the answer shows that it has not',
      );
    }, skip: noon.timeZoneOffset == Duration.zero ? 'this computer is in UTC' : false);
    test('rings once: on until then, off after it', () async {
      final r = FakeBand(unix(noon)), m = await model(r);
      await m.setAlarms(const [Alarm(725, days: 0), Alarm(800)]);
      expect((held(r), m.nextAlarm), ('725:0 800:127', DateTime(2026, 12, 25, 12, 5)));
      r.now += 298; // the band is two seconds ahead
      r.ring(true);
      await until(() => !m.alarms.first.on);
      expect(m.alarmRings, isTrue);
      final asked = r.asked.length;
      await m.stopAlarm();
      await until(() => !m.alarmRings && m.alarmOnBand);
      expect(r.asked.skip(asked), [Cmd.alarm, Cmd.alarms]);
      expect(held(r), '800:127');
      await m.setAlarms([m.alarms.first.copy(on: true), m.alarms.last]);
      r.now += 3600;
      expect(m.alarms.first.on, isFalse, reason: 'also when it rang without the phone');
    });
    test('a phone that comes back while it rings does not stop it, and can', () async {
      final r = FakeBand(unix(noon)), m = await model(r);
      await m.setAlarms(const [Alarm(405)]);
      r
        ..ring(true)
        ..lose();
      await until(() => r.opened == 2);
      await settled(m);
      expect((r.rings, m.alarmRings), (true, true));
      await m.stopAlarm();
      expect(r.rings, isFalse);
    });
    test('everything deleted: the band is quiet too', () async {
      final r = FakeBand(unix(noon)), m = await model(r);
      await m.setAlarms(const [Alarm(405)]);
      r.ring(true);
      await until(() => m.alarmRings);
      await m.deleteEverything();
      expect((held(r), r.one, m.alarms.length), ('', 0, 0));
    });
  });

  group('before there was a list', () {
    test('the one alarm of an earlier app becomes one for every day', () async {
      final r = FakeBand(unix(noon))..one = unix(DateTime(2026, 12, 26, 7)), m = await model(r, kept: {'alarmOn': true, 'alarm': 420});
      await settled(m);
      expect((m.alarms.single.minute, m.alarms.single.days, m.alarms.single.on), (420, 127, true));
      expect((held(r), r.one), ('420:127', 0), reason: 'and the band holds it once');
      expect((m.store.settings['alarmOn'], m.store.settings['alarm']), (null, null));
      expect(m.alarms.single.minute, 420, reason: 'it is still there after the old one has gone');
    });
    test('also one that was off, and nobody who never had one gets one', () async {
      final m = await model(FakeBand(unix(noon)), kept: {'alarmOn': false, 'alarm': 420}, start: false);
      expect((m.alarms.single.on, m.alarms.single.minute), (false, 420));
      await m.store.set({'alarmOn': null, 'alarm': null});
      expect(m.alarms, isEmpty);
    });
    test('a band with older software gets the next alarm only, and the next one after that', () async {
      final r = FakeBand(unix(noon))..lists = false, m = await model(r);
      expect(m.oneAlarm, isTrue);
      await m.setAlarms(const [Alarm(405, days: Alarm.weekdays), Alarm(510, days: Alarm.weekend)]);
      expect((r.one, m.alarmOnBand), (unix(DateTime(2026, 12, 26, 8, 30)), true));
      expect(alarmTrouble(m), contains('one alarm only: the next one, Sat 08:30'));
      expect(r.asked.where((c) => c == Cmd.alarms).length, 1, reason: 'asked once in a connection');
      r.now = r.one;
      r.ring(true);
      await until(() => m.alarmRings);
      r.ring(false);
      await until(() => !m.alarmRings && m.alarmOnBand);
      expect(r.one, unix(DateTime(2026, 12, 27, 8, 30)));
      await m.setAlarms(const []);
      expect((r.one, m.alarmOnBand), (0, false));
      await m.setAlarms(const [Alarm(405)]);
      r
        ..lists = true
        ..restart()
        ..lose();
      await until(() => r.opened == 2);
      await settled(m);
      expect((m.oneAlarm, held(r)), (false, '405:127'), reason: 'after the update');
    });
  });

  group('the screen', () {
    Future<void> tap(WidgetTester t, Finder f) async {
      await t.ensureVisible(f);
      await t.pump();
      await t.tap(f);
      for (var i = 0; i < 8; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 5)));
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(t.takeException(), isNull);
    }

    testWidgets('add, days, off, another time, delete', (t) async {
      final h = t.ensureSemantics(), r = FakeBand(unix(noon));
      late AppModel m;
      await t.runAsync(() async => await settled(m = await model(r)));
      await showScreen(t, m, const AlarmsScreen(), 'alarms-none');
      expect(find.text('None is on'), findsOneWidget);
      await tap(t, find.text('Add an alarm'));
      await tap(t, find.text('Done'));
      expect((held(r), find.text('Next one Saturday 26 December, 06:45').evaluate().length), ('405:127', 1));
      await tap(t, find.bySemanticsLabel('Saturday, alarm at 06:45'));
      await tap(t, find.bySemanticsLabel('Sunday, alarm at 06:45'));
      expect((held(r), find.text('Monday to Friday').evaluate().length), ('405:31', 1));
      expect(t.getSemantics(find.bySemanticsLabel('Monday, alarm at 06:45')), isSemantics(isSelected: true, isButton: true, hasTapAction: true));
      await tap(t, find.bySemanticsLabel('Alarm at 06:45, Monday to Friday'));
      expect((held(r), m.alarms.single.days, find.text('None is on').evaluate().length), ('', 31, 1));
      await tap(t, find.bySemanticsLabel('Alarm at 06:45, Monday to Friday. Change the time'));
      await tap(t, find.text('Done'));
      expect(held(r), '405:31', reason: 'who sets a time wants it to ring');
      for (final d in ['Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday']) {
        await tap(t, find.bySemanticsLabel('$d, alarm at 06:45'));
      }
      expect((held(r), find.text('Once').evaluate().length), ('405:0', 1));
      await tap(t, find.bySemanticsLabel('Delete the alarm at 06:45'));
      await tap(t, find.text('Keep it'));
      expect(m.alarms.length, 1);
      await tap(t, find.bySemanticsLabel('Delete the alarm at 06:45'));
      await tap(t, find.text('Delete').last);
      expect((m.alarms.length, held(r)), (0, ''));
      await t.pumpWidget(const SizedBox());
      h.dispose();
    });

    for (final (name, scale) in [('normal', 1.0), ('large', 1.6), ('largest', 3.0)]) {
      testWidgets('$name text: eight alarms, touch areas and names', (t) async {
        t.platformDispatcher.textScaleFactorTestValue = scale;
        addTearDown(t.platformDispatcher.clearAllTestValues);
        final h = t.ensureSemantics(), r = FakeBand(unix(noon));
        late AppModel m;
        await t.runAsync(() async {
          await settled(m = await model(r));
          await m.setAlarms(const [Alarm(405, days: Alarm.weekdays), Alarm(510, days: Alarm.weekend), Alarm(720, days: 21, on: false), Alarm(1350)]);
        });
        await showScreen(t, m, const AlarmsScreen(), 'alarms-$name');
        await expectLater(t, meetsGuideline(iOSTapTargetGuideline));
        await expectLater(t, meetsGuideline(labeledTapTargetGuideline));
        expect(contrasts(t), everyElement(greaterThanOrEqualTo(4.5)));
        // read from the drawn letters. At normal size they are so thin that Linux smooths them to a lighter grey than they have
        if (scale > 1) await expectLater(t, meetsGuideline(textContrastGuideline));
        await t.runAsync(() => m.setAlarms([for (var i = 0; i < 8; i++) Alarm(400 + i, days: i.isEven ? 127 : 85)]));
        await showScreen(t, m, const AlarmsScreen(), 'alarms-$name-eight');
        final full = find.widgetWithText(BigButton, 'The band holds 8 alarms');
        expect(t.widget<BigButton>(full).onTap, isNull);
        await t.ensureVisible(full);
        await showScreen(t, m, const AlarmsScreen(), 'alarms-$name-eight-end');
        await t.pumpWidget(const SizedBox());
        h.dispose();
      });
      testWidgets('$name text: older software says so', (t) async {
        t.platformDispatcher.textScaleFactorTestValue = scale;
        addTearDown(t.platformDispatcher.clearAllTestValues);
        final r = FakeBand(unix(noon))..lists = false;
        late AppModel m;
        await t.runAsync(() async {
          m = await model(r);
          await m.setAlarms(const [Alarm(405, days: Alarm.weekdays), Alarm(510, days: Alarm.weekend)]);
        });
        await showScreen(t, m, const AlarmsScreen(), 'alarms-$name-older-software');
        expect(find.textContaining('one alarm only'), findsOneWidget);
        await showScreen(t, m, const BandScreen(), 'band-$name-older-software');
        expect(find.textContaining('one alarm only'), findsOneWidget);
        await t.runAsync(() async {
          r
            ..linkError = Exception('133')
            ..lose();
          await m.setAlarms(m.alarms);
        });
        await showScreen(t, m, const AlarmsScreen(), 'alarms-$name-not-connected');
        expect(find.textContaining('Not on the band yet'), findsOneWidget);
        await t.pumpWidget(const SizedBox());
      });
    }
    testWidgets('a narrow phone: two rows of days', (t) async {
      final r = FakeBand(unix(noon));
      late AppModel m;
      await t.runAsync(() async => await (m = await model(r)).setAlarms(const [Alarm(405)]));
      await showScreen(t, m, const AlarmsScreen(), 'alarms-narrow');
      t.view.physicalSize = const Size(640, 1136);
      await t.binding.setSurfaceSize(const Size(320, 568));
      await t.pump();
      expect(t.takeException(), isNull);
      await t.runAsync(() => save(t, 'alarms-narrow'));
      await expectLater(t, meetsGuideline(iOSTapTargetGuideline));
      await t.pumpWidget(const SizedBox());
    });
  });
}
