import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../model/alarms.dart';
import '../model/app_model.dart';
import '../theme.dart';
import '../widgets.dart';
import '../words.dart';

/// The wake-up alarms: time, days and on or off for each. Every change goes to the band at once.
class AlarmsScreen extends StatelessWidget {
  const AlarmsScreen({super.key});

  static const _pick = 'The band buzzes on your wrist, also without your phone nearby.';

  Future<void> _add(BuildContext context, AppModel m) async {
    final v = await pickTime(context, title: 'New alarm', text: _pick, value: m.alarms.lastOrNull?.minute ?? 405);
    if (v != null) await m.setAlarms([...m.alarms, Alarm(v)]);
  }

  @override
  Widget build(BuildContext context) {
    final m = AppScope.of(context), all = m.alarms, next = m.nextAlarm, full = all.length >= Alarm.most;
    Future<void> put(int i, Alarm? a) => m.setAlarms([...all.take(i), ?a, ...all.skip(i + 1)]);
    return Scaffold(
      body: PageBody(
        children: [
          Header(title: 'Alarms', sub: next == null ? 'None is on' : 'Next one ${longDate(next)}, ${clockTime(next)}', close: true),
          if (alarmTrouble(m) case final words?) Side(top: 18, child: Notice(words)),
          const SizedBox(height: 14),
          for (final (i, a) in all.indexed)
            _AlarmBlock(
              a,
              onTime: () async {
                final v = await pickTime(context, title: 'Wake me with a buzz', text: _pick, value: a.minute);
                if (v != null) await put(i, a.copy(minute: v, on: true));
              },
              onSwitch: () => put(i, a.copy(on: !a.on)),
              onDay: (d) => put(i, a.copy(days: a.days ^ 1 << d)),
              onDelete: () async {
                final yes = await confirm(context, title: 'Delete this alarm?', text: '${clockMinutes(a.minute)}, ${daysWords(a.days)}', yes: 'Delete');
                if (yes) await put(i, null);
              },
            ),
          Side(
            top: 24,
            child: BigButton(
              full ? 'The band holds ${Alarm.most} alarms' : 'Add an alarm',
              kind: ButtonKind.second,
              onTap: full ? null : () => _add(context, m),
            ),
          ),
          Side(
            top: 18,
            bottom: 24,
            child: Text(
              'Tap the band twice to stop a buzz. Without a day, an alarm rings once.\n\n'
              '${m.oneAlarm ? '' : 'The band keeps the alarms by itself. '}'
              'When it has run empty or restarted, or you are in another time zone, open the app near it once: it gets them again.',
              style: Type.note,
            ),
          ),
        ],
      ),
    );
  }
}

/// Why the alarms may not ring as they stand here, or null.
String? alarmTrouble(AppModel m) {
  final next = m.nextAlarm;
  if (next == null) return null;
  if (m.oneAlarm && m.alarmOnBand) {
    return "This band's software holds one alarm only: the next one, ${shortDay(next)} ${clockTime(next)}. Open the app every day, so that the band gets the one after it. "
        'With an update it holds them all.';
  }
  if (!m.alarmOnBand) return m.link == LinkState.connected ? 'Not on the band yet.' : 'Not on the band yet. They go there when it is connected.';
  return null;
}

class _AlarmBlock extends StatelessWidget {
  const _AlarmBlock(this.a, {required this.onTime, required this.onSwitch, required this.onDay, required this.onDelete});
  final Alarm a;
  final VoidCallback onTime, onSwitch, onDelete;
  final ValueChanged<int> onDay;

  @override
  Widget build(BuildContext context) {
    final time = clockMinutes(a.minute), days = daysWords(a.days), room = math.min(MediaQuery.sizeOf(context).width, Gap.widest) - 2 * Gap.side;
    // a narrow phone gets two rows, so every day stays large enough for a finger
    final n = room >= 7 * Gap.touch ? 7 : 4;
    return Side(
      child: Container(
        padding: const EdgeInsets.only(top: 10, bottom: 4),
        decoration: const BoxDecoration(
          border: Border(bottom: BorderSide(color: Tone.line)),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Expanded(
                  child: Tap(
                    label: 'Alarm at $time, $days. Change the time',
                    onTap: onTime,
                    child: Container(
                      constraints: const BoxConstraints(minHeight: Gap.button),
                      alignment: Alignment.centerLeft,
                      child: OneLine(time, Type.number(34, 40, weight: 600, color: a.on ? Tone.text : Tone.soft)),
                    ),
                  ),
                ),
                CheckBoxMark(on: a.on, label: 'Alarm at $time, $days', onTap: onSwitch),
              ],
            ),
            Wrap(
              children: [
                for (var d = 0; d < 7; d++)
                  _Day(d, width: room / n, on: a.days >> d & 1 == 1, dim: !a.on, label: '${dayName(d)}, alarm at $time', onTap: () => onDay(d)),
              ],
            ),
            Row(
              children: [
                Expanded(child: Text(days, style: Type.small)),
                const SizedBox(width: 12),
                Semantics(
                  button: true,
                  label: 'Delete the alarm at $time',
                  onTap: onDelete,
                  excludeSemantics: true,
                  child: TextLink('Delete', onTap: onDelete),
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

class _Day extends StatelessWidget {
  const _Day(this.day, {required this.width, required this.on, required this.dim, required this.label, required this.onTap});
  final int day;
  final double width;
  final bool on, dim;
  final String label;
  final VoidCallback onTap;

  @override
  Widget build(BuildContext context) => Tap(
    label: label,
    selected: on,
    onTap: onTap,
    child: SizedBox(
      width: width,
      height: Gap.touch,
      child: Center(
        child: Container(
          height: 36,
          margin: const EdgeInsets.symmetric(horizontal: 2),
          alignment: Alignment.center,
          decoration: BoxDecoration(color: on ? (dim ? Tone.soft : Tone.text) : Tone.quiet, borderRadius: BorderRadius.circular(Gap.radius)),
          child: FittedBox(
            fit: BoxFit.scaleDown,
            child: Text(dayName(day).substring(0, 2), style: Type.body(15, 20, weight: 600, color: on ? Tone.white : Tone.soft)),
          ),
        ),
      ),
    ),
  );
}
