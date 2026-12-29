import 'dart:async';

import 'package:flutter/services.dart' show Uint8List;
import 'package:loop0/loop0.dart';

import 'app_model.dart';
import 'radio.dart';

enum UpdateStep { idle, sending, restarting, checking, done, back, problem }

/// A restart without an update. [done] and [problem] stay until the next one, or until the band goes out of reach.
enum RestartStep { idle, going, done, problem }

/// What the app can offer: [unknown] until the band has been asked, [trial] while the band still tries the software of this app.
enum UpdateOffer { unknown, noFile, badFile, noService, current, trial, ready }

/// Another update was started, or everything was deleted: whoever still waits stops without a word.
class _Over implements Exception {
  const _Over();
}

/// Puts the software that comes with this app on the band. The band starts it on trial, and keeps it once it has run for three minutes and stored a minute,
/// with its phone connected.
/// If that does not happen, it goes back to the old one at its next start. It also starts the band again without an update.
class UpdateModel {
  UpdateModel(this._app, this._firmware);
  final AppModel _app;
  final Future<Uint8List?> Function() _firmware;

  /// How long to wait for a band that is out of reach, between two looks, for a restart to begin, and for the band to keep the new software.
  /// [giveUp] covers new software whose radio does not start: two changes of software, up to a minute each, and the 30 s after which the band goes back.
  Duration giveUp = const Duration(minutes: 4), tick = const Duration(seconds: 1), leaves = const Duration(seconds: 20), trial = const Duration(minutes: 5);

  /// Longest wait for one answer of the band.
  Duration answer = const Duration(seconds: 10);

  UpdateStep step = UpdateStep.idle;
  UpdateOffer offer = UpdateOffer.unknown;
  FirmwareFile? file;

  /// what the band runs, as it says itself
  FirmwareSlot? runs;
  int sent = 0;
  String title = '', text = '';
  bool looking = false;

  RestartStep restartStep = RestartStep.idle;

  /// what went wrong with the restart
  String restartText = '';
  bool _loaded = false, _stop = false, _installs = false;
  int _run = 0;
  BandUpdater? _updater;
  BandLink? _on;

  bool get running => step == UpdateStep.sending || step == UpdateStep.restarting || step == UpdateStep.checking;

  /// From the moment the band is told to use it, there is no way to stop.
  bool get canStop => step == UpdateStep.sending && !_installs && !_stop;
  int get percent => file == null ? 0 : 100 * sent ~/ file!.size;

  /// Why an update can't start now, or null.
  String? get blocked => _notNow ?? ((_app.battery ?? 0) < 30 && !_app.charging ? 'The battery is under 30%. Put the band on its charger first.' : null);

  /// The same for a restart. Only a band with the update service needs the power: its restart may put in new software.
  String? get restartBlocked => _app.connected?.update == null ? _notNow : blocked;

  String? get _notNow => _app.link != LinkState.connected
      ? 'The band is out of reach. Hold it near your phone.'
      : _app.reading
      ? 'A reading is running. Finish it first.'
      : _app.syncing != null
      ? 'Your days are still coming in from the band. That goes first.'
      : null;

  void _set(UpdateStep s) {
    step = s;
    _app.changed();
  }

  void _say(UpdateStep s, String title, String text) {
    this.title = title;
    this.text = text;
    _set(s);
  }

  Future<BandUpdater> _open(BandLink l) async {
    if (_on == l && _updater != null) return _updater!;
    final way = l.update;
    if (way == null) throw const UpdateError('NOT_SUPPORTED');
    final u = _updater = BandUpdater(way, timeout: answer);
    _on = l;
    try {
      await u.open();
    } catch (_) {
      if (_updater == u) _updater = null;
      rethrow;
    }
    return u;
  }

  void _saw(List<FirmwareSlot> all) {
    final f = file!, now = runs = all.where((s) => s.active).firstOrNull, v = now == null ? null : FirmwareVersion.parse(now.version);
    offer = now == null
        ? UpdateOffer.unknown
        : now.isSame(f)
        ? (now.confirmed ? UpdateOffer.current : UpdateOffer.trial)
        : v != null && v.compareTo(f.version) >= 0
        ? UpdateOffer.current
        : UpdateOffer.ready;
  }

  /// Compares the software in the app with the one on the band. Without software in the app the band is not even asked.
  Future<void> look() async {
    if (running || looking || restartStep == RestartStep.going) return;
    final run = _run;
    looking = true;
    _app.changed();
    try {
      if (!_loaded) {
        final b = await _firmware();
        _loaded = true;
        if (b == null) {
          offer = UpdateOffer.noFile;
        } else {
          try {
            file = FirmwareFile.parse(b);
          } on FormatException {
            offer = UpdateOffer.badFile;
          }
        }
      }
      final l = _app.connected;
      if (file == null || l == null) return;
      final all = await (await _open(l)).state();
      if (run == _run) _saw(all);
    } on UpdateError catch (e) {
      if (run == _run) offer = e.code == 'NOT_SUPPORTED' ? UpdateOffer.noService : UpdateOffer.unknown;
    } catch (_) {
      if (run == _run) offer = UpdateOffer.unknown;
    } finally {
      looking = false;
      _app.changed();
    }
  }

  /// Does [job] with the band. When the link breaks it waits for the app to connect again and does it once more; an upload goes on where it stopped.
  Future<T> _with<T>(int run, Future<T> Function(BandUpdater u) job) async {
    var tries = 0, gone = Duration.zero;
    while (true) {
      if (run != _run) throw const _Over();
      if (_stop) throw const UpdateError('STOPPED');
      final l = _app.connected;
      if (l != null) {
        final before = sent;
        try {
          final r = await job(await _open(l));
          if (run != _run) throw const _Over();
          return r;
        } on UpdateError catch (e) {
          if (!e.linkLost) rethrow;
          _updater = null;
          if (sent > before) {
            tries = 0;
            gone = Duration.zero;
          } else if (++tries >= (_app.connected == l ? 3 : 10)) {
            rethrow;
          }
        }
      } else if (gone >= giveUp) {
        throw const UpdateError('LINK_FAILED');
      } else if (!_app.isAway) {
        gone += tick;
      }
      await Future<void>.delayed(tick);
    }
  }

  Future<void> start() async {
    if (running || looking || restartStep == RestartStep.going || offer != UpdateOffer.ready || blocked != null) return;
    final run = ++_run, f = file!;
    sent = 0;
    _stop = _installs = false;
    _set(UpdateStep.sending);
    try {
      await _with(run, (u) async {
        final all = await u.state();
        if (all.any((s) => s.active && s.isSame(f))) return;
        if (!all.any((s) => s.isSame(f))) {
          await u.upload(
            f,
            onProgress: (n, _) {
              if (run != _run) return;
              final before = percent;
              sent = n;
              if (percent != before) _app.changed();
            },
            stop: () => _stop || run != _run,
          );
        }
        if (run != _run) throw const _Over();
        if (_stop) throw const UpdateError('STOPPED');
        sent = f.size;
        _installs = true;
        _app.changed();
        if (!all.any((s) => s.isSame(f) && s.pending)) await u.test(f);
      });
      _set(UpdateStep.restarting);
      for (var again = 0; ; again++) {
        final l = _app.connected;
        await _with(run, (u) => u.restart());
        for (var t = Duration.zero; t < leaves && _app.connected == l && l != null && run == _run; t += tick) {
          await Future<void>.delayed(tick);
        }
        final all = await _with(run, (u) => u.state());
        _saw(all);
        if (runs?.isSame(f) ?? false) break;
        if (!all.any((s) => s.isSame(f) && s.pending)) return _wentBack();
        if (again == 2) {
          return _say(
            UpdateStep.problem,
            "The band didn't restart",
            'It has version ${f.version} and takes it at its next start. Until then it runs the old one. You can start the update again.',
          );
        }
      }
      _set(UpdateStep.checking);
      for (var t = Duration.zero; ;) {
        if (runs?.confirmed ?? false) {
          _say(UpdateStep.done, 'The band is up to date', 'It runs version ${f.version} and has kept it.');
          break;
        }
        if (t >= trial) {
          _say(
            UpdateStep.problem,
            'Version ${f.version} is still on trial',
            'The band runs it but has not kept it yet. Keep the band near your phone and open this page again later. If the band does not keep it, it goes back to the old version at its next start.',
          );
          break;
        }
        await Future<void>.delayed(tick);
        if (!_app.isAway) t += tick;
        _saw(await _with(run, (u) => u.state()));
        if (!(runs?.isSame(f) ?? false)) {
          _wentBack();
          break;
        }
      }
    } on _Over {
      return;
    } on UpdateError catch (e) {
      if (run == _run) _failed(e);
    } catch (_) {
      if (run == _run) _failed(const UpdateError('LINK_FAILED'));
    } finally {
      if (run == _run) {
        _stop = _installs = false;
        unawaited(_app.sync()); // what was held back meanwhile
      }
    }
  }

  void _wentBack() => _say(
    UpdateStep.back,
    'The band went back to its old version',
    "It runs version ${runs?.version ?? 'unknown'} again. The new one did not run well enough on it to be kept. Your band works as before.",
  );

  void _failed(UpdateError e) {
    if (e.code == 'STOPPED') {
      return _say(UpdateStep.problem, 'Stopped', 'Your band runs its old version as before. Start again and the rest follows.');
    }
    if (e.linkLost) {
      return _installs
          ? _say(
              UpdateStep.problem,
              "The band isn't back yet",
              'It was changing its software when the connection ended. Put it on its charger near your phone, then open this page again. It shows which version runs.',
            )
          : _say(
              UpdateStep.problem,
              'The band is out of reach',
              'Your band runs its old version as before. Hold it near your phone and start again. What it already has stays, and the rest follows.',
            );
    }
    final (t, s) = switch (e.code) {
      'BUSY' => ("The band can't update now", 'Its battery is under 30% and it is not on its charger, or a reading is running. Charge it, then start again.'),
      'NOT_SUPPORTED' => ("This band can't be updated here", 'Its software has no way to take a new one over Bluetooth.'),
      'REFUSED' => (
        'The band refused the update',
        'It still runs its old version. Start again, and if it refuses again, report number ${e.group ?? 0}.${e.rc}.',
      ),
      _ => ("That didn't work", 'The band gave an answer the app does not understand. It still runs its old version.'),
    };
    _say(UpdateStep.problem, t, s);
  }

  void stop() {
    if (!canStop) return;
    _stop = true;
    _app.changed();
  }

  /// Starts the band again, without an update: over the update service, or with a command if the band has none.
  /// A lost link alone proves nothing: the band has to say itself that it has just started.
  Future<void> restart() async {
    if (running || restartStep == RestartStep.going || restartBlocked != null) return;
    final run = _run;
    void say(RestartStep s, [String text = '']) {
      restartStep = s;
      restartText = text;
      _app.changed();
    }

    var told = false;
    say(RestartStep.going);
    try {
      while (looking) {
        await Future<void>.delayed(tick); // the band takes one request at a time
      }
      late BandLink? before;
      late int up;
      Future<void> note() async {
        await _app.refresh();
        before = _app.connected;
        up = _app.info?.uptimeS ?? 0;
      }

      if (_app.connected?.update == null) {
        await note();
        if (run != _run) return;
        try {
          await _app.restartBand();
        } on BandError catch (e) {
          // without an answer nobody knows whether the band heard it. How long it has been running will tell
          if (!const {'DISCONNECTED', 'LINK_FAILED', 'TIMEOUT'}.contains(e.code)) rethrow;
        }
        if (run != _run) return;
      } else {
        await _with(run, (u) async {
          if ((await u.state()).any((s) => s.active && !s.confirmed)) throw const UpdateError('TRIAL');
          await note();
          await u.restart();
        });
      }
      told = true;
      _app.alarmOnBand = false; // it forgets the alarm. The app sends it again once the band is back
      for (var t = Duration.zero; t < leaves && _app.connected == before && run == _run; t += tick) {
        await Future<void>.delayed(tick);
      }
      for (var t = Duration.zero; _app.connected == null && run == _run;) {
        if (t >= giveUp) throw const UpdateError('LINK_FAILED');
        await Future<void>.delayed(tick);
        if (!_app.isAway) t += tick;
      }
      if (run != _run) return;
      final again = _app.connected != before && (_app.info?.uptimeS ?? up) < up;
      again ? say(RestartStep.done) : say(RestartStep.problem, "The band didn't restart. Try again.");
    } on _Over {
      return;
    } catch (e) {
      if (run != _run) return;
      say(RestartStep.problem, switch (e) {
        UpdateError(code: 'TRIAL') =>
          'The band is trying out new software, and a restart now would bring the old one back. Keep it near your phone for a few minutes, then try again.',
        UpdateError(code: 'BUSY') ||
        BandError(code: 'BUSY') => "The band can't restart now. Its battery is under 30% and it is not on its charger, or a reading is running.",
        BandError(code: 'UNKNOWN') => "The band's software is too old to be restarted from here. It needs a newer version, by cable.",
        UpdateError(linkLost: false) || BandError() => "The band didn't restart. Try again.",
        _ when told => "The band isn't back yet. Put it on its charger near your phone.",
        _ => 'The band is out of reach, so it was not restarted. Hold it near your phone and try again.',
      });
    } finally {
      if (run == _run && offer == UpdateOffer.unknown) unawaited(look()); // held back meanwhile
    }
  }

  /// The result has been read: back to what the app can offer.
  void read() {
    if (running) return;
    step = UpdateStep.idle;
    unawaited(look());
  }

  /// The connection is gone: whoever waits for an answer hears it now.
  void linkLost() {
    _updater?.lost();
    _updater = null;
    _on = null;
    if (!running && file != null) offer = UpdateOffer.unknown;
    if (restartStep == RestartStep.done) restartStep = RestartStep.idle;
  }

  /// Another band, or none.
  void reset() {
    _run++;
    linkLost();
    runs = null;
    step = UpdateStep.idle;
    restartStep = RestartStep.idle;
  }

  void dispose() {
    _run++;
    linkLost();
  }
}
