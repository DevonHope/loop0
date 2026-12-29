# LOOPØ phone app
Flutter, one code base for iPhone and Android. No account, no server, no analytics: what the band sends stays on the phone until you share it.

Needs Flutter 3.47.5 or newer.

```bash
flutter pub get
flutter run
```

No band yet? On the first screen, tap "Look around with a made-up one". The app then runs on made-up data and says so.

## Where things are
| | |
|---|---|
| `lib/model/ble_radio.dart` | Bluetooth. The only file that knows about the radio |
| `lib/model/app_model.dart` | Connection, download, alarms on the band, live pulse, ECG |
| `lib/model/alarms.dart` | One alarm, when it rings next, and the time zone for the band |
| `lib/model/update_model.dart` | New software for the band, and its restart |
| `lib/model/store.dart` | Files on the phone: minutes, ECGs, settings |
| `lib/model/history.dart` | Days, nights, naps and scores from the stored minutes. The rules are in the SDK |
| `lib/model/exports.dart` | CSV, and the ECG page (PDF, 25 mm/s, 10 mm/mV) |
| `lib/screens/` | One file per screen |
| `../../sdk/dart` | Protocol, nights, naps and score formulas, usable without the app |

## Tests
```bash
make -C ../../firmware/tests sim whole
flutter test
```
They talk to the band's real firmware, running on your computer, walk through every screen, and check five phone sizes and large text. `LOOP0_PICTURES=folder flutter test` saves every screen as a picture.

## Alarms
The app keeps the list and sends it to the band with every change and at every connection. The band then rings by itself. The single alarm of earlier versions becomes one for every day.
- **Older firmware** holds one alarm only: the app sends the next one and says so
- **Clocks that change:** the app tells the band the zone that holds when the next alarm rings, so the morning after is right without the phone. If the phone stays away for longer over the change, the alarms after that one can be an hour off until it connects
- **Another band connected:** the old one keeps its list until it restarts or connects to a phone

Not tested: Bluetooth with a real band. No band has been built.
