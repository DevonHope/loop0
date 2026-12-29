# Bluetooth protocol

[`protocol.json`](protocol.json) is the definition: services, commands, records, flags and units. [`generate.py`](generate.py) writes the constants for the firmware and the three SDKs from it:

| File | For |
|---|---|
| `firmware/core/lp0_protocol.h` | the band, in C |
| `sdk/python/loop0/protocol.py` | Python |
| `sdk/js/protocol.js` | JavaScript |
| `sdk/dart/lib/src/protocol.dart` | Dart, and the phone app |

To change the protocol, edit `protocol.json` only, then run this from the top folder:

```bash
python3 protocol/generate.py
```

It needs Python 3 and the `dart` command, which comes with Flutter. `--check` writes nothing and fails if a file does not match. GitHub runs that with every change.
If an older app or band would no longer understand the new messages, raise `version` in `protocol.json` too. A new command alone does not need that: a band that doesn't know it answers `UNKNOWN`.
The app refuses a band with a higher `version` than its own, and downloads nothing from one with a lower.

## Alarms

There are two kinds, side by side:

| | `ALARM` | `ALARMS`, from firmware 0.13 |
|---|---|---|
| Holds | One moment, up to 8 days ahead | A list of up to 8: minute of the day, days of the week, buzz |
| After it rang | Gone. The phone has to send the next one | The band finds the next one by itself. An entry without days is gone |
| Time | Unix seconds | Local time, by the zone in `SET_TIME` |
| Sent while an alarm rings | Stops it, whichever kind it is. Time 0 only stops | The ringing goes on, because a phone sends the list at every connection |

- **`ALARMS` request:** nothing, to read. Or the count (1 byte), then 4 bytes for each alarm: minute (u16, low byte first), days (Monday = 1, Tuesday = 2, Wednesday = 4, up to Sunday = 64, added up), effect (1 to 123). It takes the place of the whole old list. Count 0 clears it.
  One wrong value and the band answers `BAD_ARGUMENT` and keeps the old list
- **Reply to both:** when the next one rings (u32, unix seconds, 0 = never or no clock yet), whether an alarm rings now (1 byte), the count (1 byte), then the list in the same 4 bytes each. An app can check from it that the band counts as it does
- **Rings for a minute**, or until two taps. Two on the same minute ring as one. One that falls due while another rings starts a new minute
- **Clock set forward past an alarm:** it still rings if it is at most 10 minutes late, else on its next day. **Set back by up to 10 minutes:** it does not ring twice
- **Summer time:** the band knows one zone and no rules. Send `SET_TIME` again when the zone changes, or shortly before with the zone that will hold when the next alarm rings
- **A reset clears** the clock and both kinds. Send the time, then the list, at every connection
- **Older firmware** answers `UNKNOWN` to `ALARMS`. Send it the next alarm with `ALARM`

## Restart

`RESTART`, from firmware 0.13. The band answers, saves its raw signals, and starts again half a second later. It says `BUSY` during an ECG or a blood oxygen reading, and, if it has the update service,
also under 30 % battery off the charger. Afterwards it needs `SET_TIME` and the alarms again.

## What a link needs

**Pairing.** The band answers and sends only over an encrypted link: a phone that is not paired gets no pulse, no answer and no event. It has to pair within 30 seconds
of connecting when the band already knows a phone, and within two minutes when it knows none. Then the band ends the link, so that nobody can keep the owner's phone out.
The battery level is the one exception, see [SECURITY.md](../SECURITY.md).

**Size.** Every frame goes in one piece, 5 bytes longer than its content. Ask for an MTU of 247 after connecting. A new link starts at 23, which is too small:

| MTU at least | Largest frame | For |
|---:|---:|---|
| 26 | 23 bytes | the answer to `GET_INFO` and the records of the minute log |
| 72 | 69 bytes | ECG |
| 244 | 241 bytes | everything at full speed |

An answer that does not fit comes back as `BUSY`, and so does `ECG_START` on a link too small for an ECG. A download waits until the link takes its frames.
