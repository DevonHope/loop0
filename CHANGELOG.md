# What changed

## Next

| Before | Now | From |
|---|---|---|
| The app could not restart a band without the update service, so none with `band.hex` | A new command, `RESTART`, in the firmware and all three SDKs. "Restart the band" in the app now works for both kinds. The files to flash do not have it yet. Tested on a computer, not on a real band | aL0NEW0LF (#9) |

## Firmware 0.12.2, 29 December 2026

Two faults that could lose stored data are fixed, also in the finished [files to flash](firmware/ready-to-flash). Tested on a computer, not on a real band.

| Before | Now | From |
|---|---|---|
| Data loss: after a restart the band gave up on a sector of the minute log when its first 5 records were damaged. If that was the newest sector, the next minute erased it, with every good record in it: up to 199 minutes | Only blank places end the search early. Good records behind damaged ones are found and kept. New tests cover every number of damaged records, a full and a wrapped log, power cuts and random damage | Ahnaf Shahriar (Simantic) found it |
| The raw signal log made the same mistake: 4 damaged pages at the start of its newest block cost the other 60, about 15 minutes of raw signals | It looks at every page of the block | Looking for more of the same |
| Rubbish in the memory has a right checksum once in 65,536 places, and could hide the old minutes | A record counts only in its own place | the same |
| The search at the start did not feed the watchdog. With a memory full of rubbish, reading all of it takes 11 s and the watchdog allows 4 | It feeds the watchdog while it searches, so the band starts | the same |

Still open: [failed reads at the start](docs/open-items.md#firmware).

## Phone app and pages, 28 December 2026

| Before | Now | From |
|---|---|---|
| The app could restart the band only as part of an update | "Restart the band" on the Band page. Only for a band with the update service. Tested on a computer, not on a real band | aL0NEW0LF (#9, #11) |
| Nobody had tried the new variability filter on real wrist data | [Tried](https://github.com/Het-Bhavsar/loop0/pull/5#issuecomment-8145256469) on 583 stretches of 40 seconds of sleep, one person, another band's sensor: readings more than twice too high went from 37 to 10 | LeonardSEO (#4) |
| You needed a program to look into the boards | Two boards and the processor sheet open in the browser, from the README | SunboX (#10) |
| | Version E7B is certified open source hardware: [OSHWA IN000109](https://certification.oshwa.org/in000109.html) | |

## Firmware 0.12.1, 28 December 2026

Fixes from people who read and tested E8. Thank you. Tested on a computer, not on a real band.

| Before | Now | From |
|---|---|---|
| A few minutes gave a variability (RMSSD) more than twice too high, because beats found at the wrong moment slipped through | Such beats are left out. On made-up minutes with glitches in the light, none of 40 read twice too high, before it was 13 | LeonardSEO found it on real wrist data (#4), DietCokeDev fixed it (#5) |
| With a broken light sensor, the band refused an ECG or a blood oxygen reading with "charging" | It says that the sensor does not answer | DietCokeDev (#1) |
| The app used parts that Flutter 3.50 calls outdated, so its tests did not start on GitHub | It uses Flutter's new packages. The tests run with a fixed Flutter version | SID-6921 (#8), aL0NEW0LF (#6) |
| On Windows, Git changed files and their checksums no longer matched | Git leaves them alone | aL0NEW0LF (#6) |
| Some lines in the docs were out of date | Corrected | aL0NEW0LF (#7) |
| The four protocol files had to be changed by hand | [`protocol/generate.py`](protocol/README.md) writes them from one file | aL0NEW0LF asked for it (#7) |
| A test on Linux stopped before it could report, and nothing ran the tests on GitHub | Both already in E8 | dnerever sent both first (#2, #3) |

Still open: in very noisy light the variability still reads too high.

Corrected in the docs: the 15 % of radio power given for a soaked band is for one that is damp with sweat. When it is very wet, about 8 % gets out, simulated.

## E8, 26 December 2026

The first version with everything in it: boards, case, firmware, phone app and tests. Nothing has been built yet. All results are from a computer,
apart from the [bench test](README.md#bench-tests) of the light sensor.

### In short

- The band has a **new antenna**, because the metal frame lost nearly all its radio power when the band was damp with sweat.
- It **charges the way WHOOP does**, at 13.56 MHz.
- There is a **phone app** for iPhone and Android.
- The band can be **updated over Bluetooth**.
- The boards now fit what real factories say they can make.

### Boards

| Before | Now | Why |
|---|---|---|
| The metal frame was the antenna | A copper strip inside a plastic frame | With a band damp with sweat about 2 % of the power got out. Now 15 % damp and about a quarter dry, simulated |
| The frame was also the ECG contact | A steel finger pad of its own | The antenna and the ECG no longer share metal |
| Charging coils at a low frequency | 13.56 MHz, new charger, coil and receiver | The same way as WHOOP |
| Main board 0.5 mm thick | 0.8 mm, larger pads on the laser holes | JLCPCB makes 8-layer boards like this from 0.8 mm |
| Flex tails made for the thin main board | The sensor board's and the coil's tail are 0.3 mm longer | The thicker main board lifts the top of the pod. The plug would have missed its socket |
| One resistor per skin contact | A spark clamp first, then two resistors in a row | A strong spark put 476 V on a part made for 100 V. Now 69 V |
| No supply of its own for the radio's clock | A small quiet regulator | Ambiq asks for it |
| Thin power tracks in places | Wider tracks for battery, supply and motor | Less loss and heat |
| Most BOM lines without an order code | Maker and part number on every part, LCSC code on all that LCSC sells | You can buy from the list |
| Four EasyEDA projects | One project, `Loop0.epro2`, with all four boards | Easier to find your way |

Because the skin contacts changed, a qualified person must approve them again.

### Case

- Plastic frame with the antenna strip and the steel finger pad. The pod is 0.3 mm taller.
- New light guides, light windows, lock tab and band tongue as their own files.
- **Drawings** of every main part, as PDF with sizes. No tolerances yet.

### Firmware

New:

- Update over Bluetooth, signed. If the new software fails, the old one comes back by itself.
- Double tap: shows the battery, or stops the alarm.
- The light rests when nobody wears the band, and comes back when you put it on.
- Deep sleep and a slower radio link to save battery.
- Sleep stages and blood oxygen, both as estimates.
- Raw light, motion and ECG stored on the band and sent on request.
- GreenPAK chip file, with a programmer and its tests.
- Both programs now compile for their real chips. **Finished files to flash** for the band, the charger and the GreenPAK, with the commands.

Fixed:

- The charger chip, the motor driver and the light driver stayed awake and drained the battery. They sleep now.
- The band's clock went wrong after 49.7 days without a restart.
- A lost phone would have owned the band for ever. Four double taps on the charger now make the band forget its phone.
- A radio that starts slowly no longer makes the watchdog restart the band.
- If the temperature sensor stops answering, the last reading is no longer shown as if it were new. The band then charges slowly.
- A broken Bluetooth download goes on where it stopped.
- The band charges with 50 mA, set for the chosen battery, and with 10 mA while the charger looks for metal.

### Phone app and SDK

- New app: recovery, strain, pulse, sleep, ECG, blood oxygen, wake-up buzz, export of all data.
- ECG shows the right way up on either wrist, and a steady mains hum is taken out.
- New Dart SDK beside Python and JavaScript. All three give the same numbers.

### Tests and documents

- The whole band runs on a computer, from pairing to an update: 13 stories, and 5 more from the app.
- Simulated: antenna, charging, heat, static electricity, radio noise, and light through the skin.
- The software tests run on GitHub with every change.
- New pages: [start here](docs/start-here.md), [testing](docs/testing.md), [charging](docs/charging.md), [ECG manual](docs/ecg-manual.md), [light path](docs/light-path.md), [blood oxygen](docs/blood-oxygen.md), [sleep and rhythm](docs/sleep-and-rhythm.md).

### Known problems

- A spark onto the USB contact of the charger can go over the limit of one chip.
- Mains hum in the ECG is larger than I want before the app filters it.
- A loose band reads too much oxygen and cannot tell.
- The skin gets warm while charging: about 41 °C in a normal room.

The full list: [open items](docs/open-items.md).

## E7, 25 December 2026

First public version: boards, case, band firmware, protocol, and the Python and JavaScript SDK.
