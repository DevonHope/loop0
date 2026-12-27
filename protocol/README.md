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
If an older app or band would no longer understand the new messages, raise `version` in `protocol.json` too.
