import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:material_ui/material_ui.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:loop0/loop0.dart';
import 'package:loop0_app/model/alarms.dart';
import 'package:loop0_app/model/app_model.dart';
import 'package:loop0_app/model/demo_radio.dart';
import 'package:loop0_app/model/history.dart';
import 'package:loop0_app/model/store.dart';
import 'package:loop0_app/model/update_model.dart';
import 'package:loop0_app/screens/band.dart';
import 'package:loop0_app/screens/update.dart';
import 'package:loop0_app/words.dart';

import '../../../sdk/dart/test/fake_update_band.dart';
import 'fake_band.dart';
import 'walk.dart' show save, showScreen;

Future<void> until(bool Function() ok, [int seconds = 60]) async {
  final w = Stopwatch()..start();
  while (!ok()) {
    if (w.elapsed.inSeconds > seconds) fail('waited $seconds s');
    await Future<void>.delayed(const Duration(milliseconds: 2));
  }
}

/// The band and its update side as one: a restart breaks the link.
(FakeBand, FakeUpdateBand) band({Uint8List? runs}) {
  final r = FakeBand(unixOf(DateTime(2026, 12, 26, 12)))
    ..off = 0
    ..live(3);
  final u = FakeUpdateBand(runs: runs);
  r.update = () => FakeUpdateLink(u);
  u
    ..onRestart = () {
      r
        ..restart()
        ..lose();
      if (u.trial && u.keeps) Timer(const Duration(milliseconds: 40), u.keep);
    }
    ..onBreak = r.lose;
  return (r, u);
}

final image = makeImage(size: 30000);

void main() {
  late Directory home;
  setUp(() => home = Directory.systemTemp.createTempSync('loop0_update'));
  tearDown(() => home.existsSync() ? home.deleteSync(recursive: true) : null);

  Future<AppModel> model(FakeBand r, {Uint8List? file, bool none = false, bool pair = true}) async {
    final s = Store(home);
    await s.load();
    final m = AppModel(
      radio: r,
      store: s,
      clock: () => at(r.now),
      retry: const Duration(milliseconds: 10),
      awake: (_) {},
      firmware: () async => none ? null : file ?? image,
    );
    m.update
      ..tick = const Duration(milliseconds: 5)
      ..leaves = const Duration(milliseconds: 100)
      ..giveUp = const Duration(milliseconds: 600)
      ..trial = const Duration(milliseconds: 400)
      ..answer = const Duration(milliseconds: 200);
    addTearDown(() async {
      await m.shut();
      m.dispose();
    });
    if (pair) {
      await m.pair('x', r.band('x'));
      await until(() => m.syncing == null && !m.update.looking);
    }
    return m;
  }

  test('sent, restarted, kept', () async {
    final (r, b) = band();
    final m = await model(r), u = m.update, seen = <int>{};
    expect((u.offer, u.runs?.version, updateWords(u)), (UpdateOffer.ready, '0.12.0', 'Version 0.13.0'));
    m.addListener(() => seen.add(u.percent));
    final steps = <UpdateStep>[];
    m.addListener(() => steps.isEmpty || steps.last != u.step ? steps.add(u.step) : null);
    await u.start();
    expect(steps, [UpdateStep.sending, UpdateStep.restarting, UpdateStep.checking, UpdateStep.done]);
    expect(u.text, 'It runs version 0.13.0 and has kept it.');
    expect(seen.length, greaterThan(50));
    expect(b.slots[0], image);
    expect((b.trial, b.restarts), (false, 1));
    await until(() => m.syncing == null && r.off == 0);
    u.read();
    await until(() => !u.looking);
    expect((u.offer, updateWords(u)), (UpdateOffer.current, 'Up to date'));
  });

  test('the band falls over and goes back: said in plain words', () async {
    final (r, b) = band();
    b.keeps = false;
    final m = await model(r), done = m.update.start();
    await until(() => m.update.step == UpdateStep.checking);
    b.restart();
    r.lose();
    await done;
    expect((m.update.step, m.update.title), (UpdateStep.back, 'The band went back to its old version'));
    expect(m.update.text, contains('It runs version 0.12.0 again.'));
    m.update.read();
    await until(() => !m.update.looking);
    expect(m.update.offer, UpdateOffer.ready, reason: 'it can be tried again');
  });

  test('neither kept nor gone back: says that it is still open', () async {
    final (r, b) = band();
    b.keeps = false;
    final m = await model(r);
    await m.update.start();
    expect((m.update.step, m.update.title), (UpdateStep.problem, 'Version 0.13.0 is still on trial'));
    m.update.read();
    await until(() => !m.update.looking);
    expect(m.update.offer, UpdateOffer.trial);
  });

  test('the link breaks half way: it goes on by itself from there', () async {
    final (r, b) = band();
    final m = await model(r);
    b.breakAt = 14000;
    await m.update.start();
    expect((m.update.step, b.uploads), (UpdateStep.done, 1));
  });

  test('the band goes out of reach and stays there', () async {
    final (r, b) = band();
    final m = await model(r);
    b
      ..breakAt = 14000
      ..onBreak = () {
        r
          ..linkError = Exception('133')
          ..lose();
      };
    await m.update.start();
    expect((m.update.step, m.update.title), (UpdateStep.problem, 'The band is out of reach'));
    r.linkError = null;
    await until(() => m.link == LinkState.connected && m.syncing == null);
    m.update.read();
    await until(() => !m.update.looking && m.update.offer == UpdateOffer.ready && m.syncing == null);
    await m.update.start();
    expect((m.update.step, b.uploads), (UpdateStep.done, 1), reason: 'the rest follows');
  });

  test('an error of the band', () async {
    final (r, b) = band();
    final m = await model(r);
    b.errorAt = 2000;
    await m.update.start();
    expect((m.update.step, m.update.title), (UpdateStep.problem, 'The band refused the update'));
    expect(m.update.text, contains('It still runs its old version'));
    expect(b.restarts, 0);
    b.busy = true;
    m.update.read();
    await until(() => !m.update.looking && m.syncing == null);
    await m.update.start();
    expect(m.update.title, "The band can't update now");
  });

  test('stopped by the person, and only before the restart', () async {
    final (r, b) = band();
    final m = await model(r), u = m.update;
    m.addListener(() => u.percent > 30 ? u.stop() : null);
    await u.start();
    expect((u.step, u.title, b.restarts, b.pending), (UpdateStep.problem, 'Stopped', 0, false));
    expect(u.canStop, isFalse);
  });

  test('what it offers without a file, with a wrong one, and with a band that needs none', () async {
    final (quiet, b) = band();
    expect((await model(quiet, none: true)).update.offer, UpdateOffer.noFile);
    expect(b.writes, 0, reason: 'nobody asks the band for nothing');
    expect((await model(band().$1, file: Uint8List.fromList(List.filled(5000, 7)))).update.offer, UpdateOffer.badFile);
    expect((await model(band().$1, file: Uint8List.fromList(image)..[900] ^= 1)).update.offer, UpdateOffer.badFile);
    expect((await model(band(runs: image).$1)).update.offer, UpdateOffer.current);
    expect((await model(band(runs: makeImage(minor: 14)).$1)).update.offer, UpdateOffer.current, reason: 'never back to an older one');
    final (r, _) = band();
    r.update = () => null;
    expect((await model(r)).update.offer, UpdateOffer.noService);
  });

  test('not with a low battery, not during a reading, and no reading during an update', () async {
    final (r, b) = band();
    r.battery = 29;
    final m = await model(r), u = m.update;
    expect(u.blocked, contains('under 30%'));
    await u.start();
    expect((u.step, b.writes), (UpdateStep.idle, b.writes));
    r.flags = Flag.charging;
    await m.refresh();
    expect(u.blocked, isNull, reason: 'on the charger it may');
    r
      ..flags = Flag.worn
      ..battery = 60;
    await m.refresh();
    unawaited(m.startOxygen());
    expect(u.blocked, contains('A reading is running'));
    await m.stopOxygen();
    final done = u.start();
    await m.startOxygen();
    expect(m.oxygenTitle, 'The band is being updated');
    await m.startEcg(handsOff: Duration.zero);
    expect(m.ecgTitle, 'The band is being updated');
    await done;
    expect(u.step, UpdateStep.done);
  });

  test('a band with older software than the app can still be updated, and then works', () async {
    final (r, b) = band();
    r.protocol = 6;
    final m = await model(r);
    await until(() => m.update.offer == UpdateOffer.ready);
    expect((m.link, m.outdated, m.syncedAt), (LinkState.connected, true, null));
    expect(r.asked, isNot(contains(Cmd.setTime)));
    final restarted = b.onRestart!;
    b.onRestart = () {
      r.protocol = protocolVersion;
      restarted();
    };
    await m.update.start();
    expect(m.update.step, UpdateStep.done);
    await until(() => !m.outdated && m.syncedAt != null);
    expect(m.store.minutes.length, 3);
  });

  test('"Delete everything" ends an update', () async {
    final (r, b) = band();
    b.pace = const Duration(milliseconds: 1);
    final m = await model(r), done = m.update.start();
    await until(() => m.update.percent > 20);
    await m.deleteEverything();
    await done;
    expect((m.update.step, b.restarts, m.hasBand), (UpdateStep.idle, 0, false));
  });

  /// what follows an update or a restart by itself
  Future<void> settled(AppModel m) => until(() => m.link == LinkState.connected && m.syncing == null && !m.update.looking);

  test('a restart without an update: back by itself, and the alarm is set again', () async {
    final (r, b) = band(runs: image);
    r.off = -500; // running for a while, and its clock has been set
    final m = await model(r), u = m.update;
    await m.setAlarms(const [Alarm(7 * 60)]);
    expect(m.alarmOnBand, isTrue);
    r.asked.clear();
    final done = u.restart();
    expect(u.restartStep, RestartStep.going);
    await u.restart(); // a second tap does nothing
    await done;
    expect((u.restartStep, b.restarts, u.step), (RestartStep.done, 1, UpdateStep.idle));
    await until(() => m.alarmOnBand && m.syncing == null && !u.looking);
    expect(r.asked, containsAll([Cmd.setTime, Cmd.alarms]));
    expect(r.asked, isNot(contains(Cmd.restart)), reason: 'the update service did it, so older firmware can too');
    expect((u.offer, m.store.minutes.length), (UpdateOffer.current, 3));
    r.lose();
    expect(u.restartStep, RestartStep.idle, reason: '"Done" is about the last connection');
    await settled(m);
  });

  test('a restart also works when the app brings no software', () async {
    final (r, b) = band();
    final m = await model(r, none: true);
    await m.update.restart();
    expect((m.update.restartStep, b.restarts, m.update.offer), (RestartStep.done, 1, UpdateOffer.noFile));
    await settled(m);
  });

  test('a lost link is not taken for a restart', () async {
    final (r, b) = band();
    b.onRestart = r.lose; // the band runs on
    final m = await model(r);
    await m.update.restart();
    expect((m.update.restartStep, m.update.restartText), (RestartStep.problem, "The band didn't restart. Try again."));
    await settled(m);
  });

  test('the band does nothing, or does not come back', () async {
    final (r, b) = band();
    b.onRestart = () {};
    final m = await model(r), u = m.update;
    await u.restart();
    expect((u.restartStep, u.restartText), (RestartStep.problem, "The band didn't restart. Try again."));
    b.onRestart = () {
      r
        ..linkError = Exception('133')
        ..restart()
        ..lose();
    };
    await settled(m);
    await m.setAlarms(const [Alarm(7 * 60)]);
    expect(m.alarmOnBand, isTrue);
    await u.restart();
    expect(u.restartText, contains("isn't back yet"));
    expect(m.alarmOnBand, isFalse, reason: 'the band has forgotten it, and the app must not say otherwise');
  });

  test('no restart: trial, refused, low battery, a reading, an update, no service', () async {
    final (r, b) = band();
    final m = await model(r), u = m.update;
    b.trial = true;
    await u.restart();
    expect(u.restartText, contains('trying out new software'));
    b
      ..trial = false
      ..busy = true;
    await u.restart();
    expect(u.restartText, contains("can't restart now"));
    b.busy = false;
    r.battery = 29;
    await m.refresh();
    await u.restart();
    r.battery = 60;
    await m.refresh();
    unawaited(m.startOxygen());
    await u.restart();
    await m.stopOxygen();
    final done = u.start();
    await u.restart();
    expect(b.restarts, 0);
    await done;
    expect((u.step, b.restarts), (UpdateStep.done, 1), reason: 'only the one of the update');
    await settled(m);
  });

  test('"Delete everything" ends the wait for a restart', () async {
    final (r, b) = band();
    b.onRestart = () {
      r
        ..linkError = Exception('133')
        ..lose();
    };
    final m = await model(r), done = m.update.restart();
    await until(() => m.link != LinkState.connected);
    await m.deleteEverything();
    await done;
    expect(m.update.restartStep, RestartStep.idle);
  });

  /// a band with the plain firmware, running for a while
  Future<(FakeBand, AppModel)> plain() async {
    final (r, _) = band();
    r
      ..update = (() => null)
      ..off = -500;
    final m = await model(r);
    await settled(m);
    return (r, m);
  }

  test('a band without the update service: the command, also with a low battery', () async {
    final (r, m) = await plain();
    final u = m.update;
    await m.setAlarms(const [Alarm(7 * 60)]);
    r.battery = 12;
    await m.refresh();
    expect(u.blocked, contains('under 30%'));
    expect((u.offer, u.restartBlocked), (UpdateOffer.noService, null));
    r.asked.clear();
    await u.restart();
    expect((u.restartStep, u.restartText), (RestartStep.done, ''));
    await settled(m);
    await until(() => m.alarmOnBand);
    expect(r.asked.where((c) => c == Cmd.restart).length, 1);
    expect(r.asked, containsAll([Cmd.setTime, Cmd.alarms]));
    expect(m.store.minutes.length, 3);
  });

  test('the command: refused, not known, not obeyed, and an answer that gets lost', () async {
    final (r, m) = await plain();
    final u = m.update;
    await m.setAlarms(const [Alarm(7 * 60)]);
    r.refuses[Cmd.restart] = Status.busy;
    await u.restart();
    expect(u.restartText, contains("can't restart now"));
    r.refuses[Cmd.restart] = Status.unknown;
    await u.restart();
    expect(u.restartText, contains('too old to be restarted'));
    expect(u.restartStep, RestartStep.problem);
    expect(m.alarmOnBand, isTrue, reason: 'it runs on and still has its alarm');
    r.refuses.clear();
    final restarts = r.onRestart;
    r.onRestart = r.lose; // the link breaks, the band runs on
    await u.restart();
    expect((u.restartStep, u.restartText), (RestartStep.problem, "The band didn't restart. Try again."));
    await settled(m);
    r
      ..silent.add(Cmd.restart)
      ..onCommand = (c) {
        if (c == Cmd.restart) Timer(const Duration(milliseconds: 5), restarts);
      };
    r.now += 500;
    await m.refresh();
    await u.restart();
    expect((u.restartStep, u.restartText), (RestartStep.done, ''), reason: 'its answer got lost, but it has just started');
    await settled(m);
  });

  test('the made-up band restarts too', () async {
    final s = Store(home);
    await s.load();
    final m = AppModel(radio: DemoRadio(days: 1), store: s, retry: const Duration(milliseconds: 10), firmware: () async => null);
    addTearDown(m.dispose);
    await m.pair('demo', m.radio.band('demo'));
    await settled(m);
    await m.update.restart();
    expect((m.update.restartStep, m.update.restartText), (RestartStep.done, ''));
    await settled(m);
  });

  testWidgets('the row "Restart the band"', (t) async {
    final (r, b) = band(runs: image);
    late AppModel m;
    await t.runAsync(() async => m = await model(r));
    Future<void> tap(String s) async {
      await t.ensureVisible(find.text(s));
      await t.tap(find.text(s));
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
    }

    await showScreen(t, m, const BandScreen(), '7j-band-restart-row');
    await tap('Restart the band');
    expect(find.textContaining('charge the band for a minute off your wrist'), findsOneWidget);
    await t.runAsync(() => save(t, '7k-restart-question'));
    await tap('Not now');
    expect((m.update.restartStep, b.restarts), (RestartStep.idle, 0));

    r.gate = Completer(); // it stays away until this opens
    await tap('Restart the band');
    await tap('Restart');
    expect(find.text('Restarting'), findsOneWidget);
    r.gate!.complete();
    for (var i = 0; i < 500 && m.update.restartStep == RestartStep.going; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 2)));
      await t.pump(const Duration(milliseconds: 5));
    }
    await t.pump();
    expect((find.text('Done').evaluate().length, b.restarts), (1, 1));

    b.busy = true;
    await t.runAsync(() async {
      await until(() => m.syncing == null && !m.update.looking);
      await m.update.restart();
    });
    await showScreen(t, m, const BandScreen(), '7l-restart-refused');
    expect(find.textContaining("The band can't restart now."), findsOneWidget);

    await t.runAsync(() async {
      r.battery = 20;
      await m.refresh();
    });
    await t.pump();
    await tap('Restart the band');
    expect(find.text('The battery is under 30%. Put the band on its charger first.'), findsOneWidget);
    await tap('OK');
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the same row for a band without the service', (t) async {
    final (r, _) = band();
    r
      ..update = (() => null)
      ..battery = 12
      ..refuses[Cmd.restart] = Status.unknown;
    late AppModel m;
    await t.runAsync(() async => m = await model(r));
    await showScreen(t, m, const BandScreen(), '7m-band-without-the-service');
    await t.ensureVisible(find.text('Restart the band'));
    await t.tap(find.text('Restart the band'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text('Restart the band?'), findsOneWidget, reason: 'a low battery is no reason here');
    await t.tap(find.text('Not now'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.runAsync(() => m.update.restart());
    await showScreen(t, m, const BandScreen(), '7n-restart-software-too-old');
    expect(find.textContaining('too old to be restarted from here'), findsOneWidget);
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the screens', (t) async {
    final (r, b) = band();
    late AppModel m;
    await t.runAsync(() async => m = await model(r));
    Future<void> show(Widget w, String name) => showScreen(t, m, w, name);
    await show(const BandScreen(), '7c-band-with-update');
    expect(find.text('Version 0.13.0'), findsOneWidget);
    await show(const UpdateScreen(), '7d-update-ready');
    expect(find.text('Update the band'), findsOneWidget);

    Future<void>? done;
    b.pace = const Duration(milliseconds: 20);
    await t.runAsync(() async {
      done = m.update.start();
      await until(() => m.update.percent > 40);
    });
    await show(const UpdateScreen(), '7e-update-sending');
    expect(find.text('Stop'), findsOneWidget);
    b.pace = null;
    await t.runAsync(() => done!);
    await show(const UpdateScreen(), '7f-update-done');
    expect(find.text('The band is up to date'), findsOneWidget);
    b.slots.setAll(0, [makeImage(minor: 12), image]);
    m.update
      ..step = UpdateStep.back
      ..title = 'The band went back to its old version'
      ..text = "It runs version 0.12.0 again. The new one did not run well enough on it to be kept. Your band works as before.";
    await show(const UpdateScreen(), '7g-update-back');

    await t.runAsync(() async {
      r
        ..live(2)
        ..off = 30 * 86400;
      await m.store.set({'undated': 300, 'lost': 2});
      await m.sync();
    });
    await show(const BandScreen(), '7h-band-clocks-and-missing');
    expect(find.text('The phone is right'), findsOneWidget);
    expect(find.text(lossWords(300, 2)!), findsOneWidget);
    await t.ensureVisible(find.text('The phone is right'));
    await t.runAsync(() async {
      await t.tap(find.text('The phone is right'));
      await until(() => m.clockQuestion == null);
    });
    await t.pump();
    expect(find.text('The phone is right'), findsNothing);
    await t.ensureVisible(find.text('OK, I have read this'));
    await t.tap(find.text('OK, I have read this'));
    await t.pump();
    expect(find.text('OK, I have read this'), findsNothing);
    await t.ensureVisible(find.text('Use the band with a new phone'));
    await t.tap(find.text('Use the band with a new phone'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(find.textContaining('double-tap it four times within 10 seconds'), findsOneWidget);
    await t.runAsync(() => save(t, '7i-forget-phone'));
    await t.pumpWidget(const SizedBox());
  });
}
