import 'package:material_ui/material_ui.dart';
import 'package:loop0/loop0.dart' show Night, Stage;

import '../charts.dart';
import '../model/app_model.dart';
import '../model/history.dart' show DayView;
import '../theme.dart';
import '../widgets.dart';
import '../words.dart';
import 'alarms.dart';
import 'today.dart' show open;

class SleepScreen extends StatelessWidget {
  const SleepScreen({super.key});

  /// One sleep in a list: when, and how long.
  static Widget _sleep(DayView d, Night n) => Side(
    child: MergeSemantics(
      child: ListRow(
        text: span(d, n),
        trailing: Text(hours(n.asleep), style: Type.number(18, 24, weight: 600)),
      ),
    ),
  );

  @override
  Widget build(BuildContext context) {
    final m = AppScope.of(context), d = m.today, v = d.night, n = d.slept, best = v?.curve.lowest;
    return Scaffold(
      body: PageBody(
        children: [
          Header(title: 'Sleep', sub: nightWords(d), close: true),
          Side(
            top: 34,
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [OneLine(d.sleep == null ? '\u2013' : '${d.sleep}', Type.huge), const SizedBox(height: 22), FourBar(d.sleep ?? 0)],
            ),
          ),
          if (v == null || n == null)
            Side(top: 24, child: Text('Wear the band to bed. A sleep of an hour or more shows up here after the next sync.', style: Type.body(16, 23)))
          else ...[
            Side(
              top: 30,
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  for (final (i, (value, name)) in [
                    (hoursShort(n.asleep), 'asleep'),
                    (hoursShort(n.need), 'needed'),
                    (hoursShort(n.inBed - n.asleep), 'awake in bed'),
                  ].indexed) ...[
                    if (i > 0) const SizedBox(width: 12),
                    Expanded(
                      child: MergeSemantics(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(value, style: Type.number(28, 23, spacing: -1), textScaler: TextScaler.noScaling),
                            const SizedBox(height: 8),
                            Text(name, style: Type.body(14, 18, color: Tone.soft)),
                          ],
                        ),
                      ),
                    ),
                  ],
                ],
              ),
            ),
            if (needWords(d) case final why?) Side(top: 20, child: Text(why, style: Type.body(16, 23))),
            if (partWords(d) case final why?) ...[Side(top: 20, bottom: 8, child: Text(why, style: Type.body(16, 23))), for (final p in n.parts) _sleep(d, p)],
            Side(top: 34, bottom: 6, child: Text('Heart and movement', style: Type.heading)),
            Semantics(
              image: true,
              label:
                  'Heart rate through the night${best == null ? '' : ', lowest ${best.$2.round()} at ${clockTime(v.at(best.$1))}'}. ${v.moving} minutes with movement',
              child: CustomPaint(size: const Size.fromHeight(196), painter: NightPainter(v)),
            ),
            Side(top: 30, child: Text('Sleep stages, estimated', style: Type.heading)),
            if (v.stage case final stage?) ...[
              Side(
                top: 6,
                bottom: 18,
                child: Text(
                  'About ${about(v.stageMinutes(Stage.rem))} REM, ${about(v.stageMinutes(Stage.light))} light and ${about(v.stageMinutes(Stage.deep))} deep',
                  style: Type.body(16, 23),
                ),
              ),
              Semantics(
                image: true,
                label: 'Estimated sleep stages through the night',
                child: CustomPaint(size: const Size.fromHeight(74), painter: StagePainter(stage)),
              ),
            ] else
              Side(top: 6, child: Text('Not enough pulse last night for an estimate. Wear the band a little tighter.', style: Type.body(16, 23))),
            if (n.naps.isNotEmpty) ...[
              Side(top: 30, bottom: 4, child: Text('Naps', style: Type.heading)),
              for (final p in n.naps) _sleep(d, p),
              if (napWords(d) case final next?) Side(top: 12, bottom: 10, child: Text(next, style: Type.body(16, 23))),
            ],
          ],
          Side(
            top: 20,
            child: ListRow(
              text: 'Wake me with a buzz',
              above: true,
              strong: true,
              height: Gap.row,
              trailing: Text(alarmWords(m.nextAlarm), style: Type.number(20, 26, weight: 600)),
              onTap: () => open(context, const AlarmsScreen()),
            ),
          ),
          Side(
            child: ListRow(
              text: 'Sleep you need',
              strong: true,
              height: Gap.row,
              trailing: Text(hours(m.goals.need), style: Type.number(20, 26, weight: 600)),
              onTap: () async {
                final v = await pickNumber(
                  context,
                  title: 'Sleep you need',
                  text: 'The hours after which you wake up by yourself and feel rested.',
                  values: [for (var i = 300; i <= 660; i += 15) i],
                  value: m.goals.need,
                  words: hours,
                );
                if (v != null) await m.setGoals(need: v);
              },
            ),
          ),
          const Spacer(),
          Side(
            top: 20,
            bottom: 24,
            child: Text(
              'Stages are a rough guess from your pulse and movement. In recordings from another watch, 63 of 100 minutes matched a sleep lab. Deep and REM were off by about 25 minutes a night. LOOP\u00D8 itself has not been tested. They do not change your score.',
              style: Type.note,
            ),
          ),
        ],
      ),
    );
  }
}
