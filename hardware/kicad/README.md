# KiCad projects

KiCad 10 versions of the four boards, made from the Altium exports with [`../kicad-import`](../kicad-import).
The original is still EasyEDA Pro ([`../easyeda/Loop0.epro2`](../easyeda/Loop0.epro2)); a change made here does not flow back to it.

| Project | Schematic sheets | Parts | Board |
|---|---|---|---|
| `Loop0_Main_Board` | 7 | 113, and 102 bare lands | 8 layers |
| `Loop0_Sensor_Board` | 4 | 56 | 4 layers, rigid-flex |
| `Loop0_Charging_Coil` | 1 | 4 | 2 layers, flex |
| `Loop0_Charger_Board` | 3 | 87 | 4 layers |

Checked after the conversion:

- All 183 nets join the same pins as the IPC-D-356 netlists in each board's `production/` folder.
- KiCad's design rule check has no clearance or short-circuit errors, and schematic and board agree.
- One open connection on the main board, VBUS, now repaired here. It is in the original too: on inner layer 4 the via at J1's VBUS pin
  only touches the edge of the VBUS copper (0.150 mm from the via's centre, and its pad has a radius of 0.15 mm).
- No errors in the electrical rule check.

Not converted: 3D models, the layer stack's thicknesses and materials (enter them under Board Setup), and rules other
than clearance, sizes and board edge. The stock KiCad library has none of the project's own footprints; they are in each `.pretty` folder.

Repaired here on 28 December 2026, after the conversion, so a new run of the converter loses it: the VBUS connection above, and power flags for the 16 errors.

**Do not order from these files.** The files to order are in [`../order`](../order).
