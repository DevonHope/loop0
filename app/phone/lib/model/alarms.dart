import 'dart:convert';

/// One of the wake-up alarms, as the person set it.
class Alarm {
  const Alarm(this.minute, {this.days = everyDay, this.on = true, this.due});

  /// minutes after midnight, on the clock of the place where the person is
  final int minute;

  /// Monday 1, Tuesday 2, Wednesday 4 ... Sunday 64, added up. 0: rings once
  final int days;
  final bool on;

  /// for one that rings once: when, in unix seconds. From then on it is off
  final int? due;

  static const int everyDay = 127, weekdays = 31, weekend = 96, most = 8;

  /// DRV2625 effect 14, a long buzz, as before there was a list
  static const int buzz = 14;

  factory Alarm.unpack(Map<Object?, Object?> m) => Alarm(m['minute']! as int, days: m['days'] as int? ?? everyDay, on: m['on'] == true, due: m['due'] as int?);
  Map<String, Object?> pack() => {'minute': minute, 'days': days, 'on': on, 'due': ?due};

  Alarm copy({int? minute, int? days, bool? on}) => Alarm(minute ?? this.minute, days: days ?? this.days, on: on ?? this.on);

  bool rings(int weekday) => days == 0 || days >> (weekday - 1) & 1 == 1;

  /// The next time after [n] that the clock shows it, on one of its days. In UTC if [n] is.
  DateTime next(DateTime n) {
    final make = n.isUtc ? DateTime.utc : DateTime.new;
    for (var k = 0; ; k++) {
      final t = make(n.year, n.month, n.day + k, minute ~/ 60, minute % 60);
      if (t.isAfter(n) && rings(make(n.year, n.month, n.day + k).weekday)) return t;
    }
  }

  /// The same alarm as [now] sees it. One that rings once goes off when its time has come, and moves along when the person travels.
  /// While the band [ringing], it may be a few seconds ahead of the phone.
  Alarm at(DateTime now, {bool ringing = false, bool fresh = false}) {
    if (!on || days != 0) return Alarm(minute, days: days, on: on);
    if (!fresh && (due ?? 0) <= now.millisecondsSinceEpoch ~/ 1000 + (ringing ? 10 : 0)) return Alarm(minute, days: 0, on: false);
    return Alarm(minute, days: 0, due: next(now).millisecondsSinceEpoch ~/ 1000);
  }
}

String packed(List<Alarm> a) => jsonEncode([for (final x in a) x.pack()]);

/// The first ring of all of them, or null.
DateTime? firstOf(Iterable<Alarm> on, DateTime now) =>
    on.map((a) => a.next(now)).fold(null, (DateTime? best, t) => best == null || t.isBefore(best) ? t : best);

/// When a band that was told this [zone] (minutes east of UTC) rings next, in unix seconds; 0: never. The band knows nothing about summer time.
int bandRings(Iterable<Alarm> on, DateTime now, int zone) {
  final t = firstOf(on, now.toUtc().add(Duration(minutes: zone)));
  return t == null ? 0 : t.millisecondsSinceEpoch ~/ 1000 - zone * 60;
}

/// The zone to tell the band. If the clocks change before the next alarm it is already the one after the change, so that this alarm rings right without the phone.
int zoneFor(Iterable<Alarm> on, DateTime now) {
  final here = now.timeZoneOffset.inMinutes, next = firstOf(on, now), then = next?.timeZoneOffset.inMinutes ?? here;
  return then != here && bandRings(on, now, then) == next!.millisecondsSinceEpoch ~/ 1000 ? then : here;
}
