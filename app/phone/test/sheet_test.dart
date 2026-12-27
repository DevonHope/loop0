import 'package:flutter_test/flutter_test.dart';
import 'package:loop0_app/widgets.dart';
import 'package:material_ui/material_ui.dart';

void main() {
  testWidgets('the page behind a pop-up sheet is dimmed as designed', (t) async {
    late BuildContext page;
    await t.pumpWidget(
      MaterialApp(
        home: Builder(
          builder: (c) {
            page = c;
            return const SizedBox();
          },
        ),
      ),
    );
    sheet<void>(page, (_) => const Text('hello'));
    await t.pumpAndSettle();
    final bars = t.widgetList<AnimatedModalBarrier>(find.byType(AnimatedModalBarrier));
    expect(bars.last.color.value, Colors.black54);
  });
}
