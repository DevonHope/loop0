# Check of all files, 28 December 2026

Upstream at 7cf4328 (firmware 0.13.0), checked on a computer; the firmware again on 29 December at 2decccd (0.13.1). **Nothing here replaces the measurements in [open-items.md](open-items.md).**

## Found and repaired

| | Where | Repair |
|---|---|---|
| **The band might never charge.** The via that carries the charging supply (VBUS) from J1 only touches its copper: the area starts 0.150 mm from the via's centre, and the pad's radius is 0.150 mm. No overlap. EasyEDA's rule check passes it | Main board, copper layer 5, at J1 | A 0.15 mm wide link, in [`hardware/order/main`](../hardware/order) and in the KiCad project. **Not in** `Loop0.epro2`, the Altium files, or `main-board/production` |
| `frame.stl` was not one closed body, but three | `mechanical/pod/stl` | Made again from the STEP |
| The hole spans in the notes for the maker: L5-L8 does not exist, and L1-L2, L3-L6 and L7-L8 were missing | `hardware/README.md`, `open-items.md` | Corrected |
| "Inside JLCPCB's limits": four pairs of holes are closer than their 0.24 mm | `open-items.md` | Corrected, and a [question](../hardware/order/questions.md) for the maker |
| The sensor board's vias have a thinner ring than PCBWay's rigid-flex page allows, not only thin tracks | `open-items.md` | The same |
| Drill files with the same holes twice, and one with marks that are not holes | Gerber zips | Left out in `hardware/order` |
| 16 "power pin not driven" errors | KiCad schematics | Power flags added |
| No STL for the light windows and the lock's tab | `mechanical/pod/stl` | Added |

## Missed here, found upstream
**Firmware 0.13.0 passed every test in this check, and would have restarted for ever on a real band.** It also never drove the select wires of the light chip and the raw memory: no pulse. Both are repaired in 0.13.1. Passing tests on a computer is not proof that the band runs.

## Checked, no fault found

| What | How |
|---|---|
| Firmware, charger firmware | All tests of 0.13.1: 48 whole-band stories, the watchdog chip (77 checks), the charger (4,212 checks) |
| Python, JavaScript and Dart kits, phone app | All kit tests, `flutter analyze`, protocol files. App: 141 pass, 3 are skipped, 1 failed on time only (`naps_test`, 200 days in 3.7 s where it allows 3, on a busy computer; alone it passes, three times of three). The alarm and repair tests also in Toronto time |
| Files to flash | Checksums. Not rebuilt from source |
| Firmware against the boards | Every pin the band's and the charger's firmware use is the pin the board connects |
| Processor | All 131 balls against Ambiq's table, by script and by eye |
| Power chips, light sensor, charger, radio chip, LED driver, regulators | Pins and setting resistors against the datasheets: 1.8 V, 4.5 V for the LEDs, 5 V behind the coil |
| Plug between the boards | All 24 contacts meet the same net, in one direction only. **Plugged in the wrong way round, 14 do not match** |
| All four boards | Schematic and board agree, no rule errors. All 338 nets stay whole if the maker etches 0.03 mm too much |
| KiCad copies against the original Gerbers | Pads and paste the same. Some ground copper and the mask openings on the main board's back differ slightly. **Order from `hardware/order`, not from the KiCad files** |
| Case | All STEP files valid. No part cuts into another in the pod or the pack |
| BOM, positions, boards | The same parts in all three |

## Not checked
Footprint sizes against every datasheet, the antenna, heat, charging and ECG simulations, the GreenPAK file on a chip, and anything on real hardware.
