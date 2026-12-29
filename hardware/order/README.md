# Files to order one band

Made by [`make.py`](make.py) from the designer's own Gerbers in `../*/production`. Copper is not redrawn. What differs:

| Change | Why |
|---|---|
| Main board, copper layer 5: a 0.15 × 0.4 mm link at J1's VBUS via | The pad only touched the VBUS copper with no overlap. Charging hangs on it ([report](../../docs/check-report.md)) |
| One drill file per span, named by copper layer | "Inner5" in the original names is copper layer 6, which had already confused the docs |
| Left out: `PTH_Through_Via` (the same holes twice), and on the sensor board `Top_to_Inner1` (24 marks, not holes) | They would be drilled |
| BOM and positions as plain CSV, without pads, empty footprints, and hand-soldered parts | So nobody places the charger's RT1 |

| Folder | Board | Parts to place |
|---|---|---|
| `main/` | 8 layers, 0.8 mm, HDI | 86 on top, 8 below |
| `sensor/` | 4 layers, rigid-flex, 0.4 mm | 41 on top, 9 below |
| `coil/` | 2-layer flex, 0.2 mm, 1 oz | none |
| `charger/` | 4 layers, 1.0 mm | 78 on top, 1 below |

- [`buy-in-canada.csv`](buy-in-canada.csv): everything else, with shop, price and stock seen on 28 December 2026.
- [`questions.md`](questions.md): what to ask the board makers. **Get the answers in writing before you pay.**
- "Also accepted" in the BOM is the same chip on another reel size.
- The positions follow our own footprints. Check every diode, LED and chip in the maker's preview.

## Holes of the main board

| Copper layers | Drill / pad, mm | Holes |
|---|---|---|
| L1-L2 laser | 0.10 / 0.25 | 159 |
| L1-L3 laser | 0.10 / 0.25 | 178 |
| L3-L6 buried | 0.15 / 0.30 | 154 |
| L6-L8 laser | 0.10 / 0.25 | 36 |
| L7-L8 laser | 0.10 / 0.25 | 79 |
| L1-L8 through | 0.15 / 0.30 | 63 |

"2-step" (2+4+2) in JLCPCB's form. Holes in pads filled and capped.
