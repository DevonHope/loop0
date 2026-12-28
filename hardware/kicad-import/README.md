# Altium export to KiCad

    ./convert.sh /tmp/kicad-new                 # all four boards, about 20 seconds, needs Docker
    ./convert.sh /tmp/kicad-new sensor-board    # one of them

Run it again when the original boards change, and compare or copy by hand: it never writes into `../kicad`, which holds the edited files.

KiCad cannot read EasyEDA Pro's `.epro2`, nor the text form of Altium's `.PcbDoc` that EasyEDA exports. So:

- `schematic.py` joins the sheets that KiCad 11 imports from `.SchDoc` into one project with a root sheet,
- `board.py` reads the text `.PcbDoc` and builds the board and its footprint library with KiCad's Python,
- `netlist.py` ties the two together and compares the result with the IPC-D-356 netlist.
