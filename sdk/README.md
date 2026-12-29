# SDK

| Folder | |
|---|---|
| `python/` | `loop0`: connect, live data, log and raw download, scores, sleep stages, blood oxygen, ECG hum filter, nights and naps. Bluetooth needs `pip install bleak` |
| `js/` | The same for JavaScript, with a Web Bluetooth transport |
| `dart/` | The same for Dart and Flutter. The phone app uses it. You bring the Bluetooth library |

The three scores (Ready, Effort, Sleep, 0 to 100) are plain formulas in `scores.py`, `scores.js` and `scores.dart`. Effort uses Edwards' heart-rate zones. The other weights are my own choice,
and none has been tested against a health outcome.

Three functions find the sleep in the minute log. The names are those of Python; JavaScript and Dart write `sleepDays`:

| | |
|---|---|
| `night(records)` | The longest sleep |
| `sleeps(records)` | Every sleep of an hour or more, each like the result of `night()` |
| `sleep_days(records, need_min, zone)` | A log of many days, day by day: the night and its parts, the naps, the sleep needed after naps, and the Sleep score. `zone` is in minutes east of UTC, one number or a function of the time |

```python
from loop0.scores import sleep_days
for d in sleep_days(await band.sync(), 465):
    print(d["day"], d["score"], d["asleep_min"], "of", d["need_min"], "minutes,", len(d["naps"]), "naps")
```

Which sleep counts for which night: [signals.md](../docs/signals.md#nights-naps-and-days). `naps.json` holds the examples that all three must reproduce.

Tests run against the firmware core on a PC, not over real Bluetooth yet: build `firmware/tests` first, then `python3 test_sdk.py` and `node test.js`, `dart test`.
Alarms: `set_alarms()` and `alarms()` (`setAlarms`, `alarms`) for up to 8 that the band repeats by itself, `set_alarm()` for one moment ([how they differ](../protocol/README.md#alarms)).
`restart()` starts the band again ([when it says no](../protocol/README.md#restart)).
`rhythm.py` (Python only) sorts ECG recordings by rhythm. **For research only, not a diagnosis:** it misses 18 of 100 AFib recordings and gives false alarms ([numbers](../docs/sleep-and-rhythm.md)).
`ambiq_sleep.py` can run Ambiq's sleep model. The model is not included, and its training data is non-commercial.
