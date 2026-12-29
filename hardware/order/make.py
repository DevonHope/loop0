#!/usr/bin/env python3
"""Makes the files to order from ../*/production. Run it again after any change there.

It never redraws copper. The Gerbers are the designer's own, with one repair (VBUS, below), one drill
file per span named by copper layer, and without the two drill files that are not holes to drill.
Rows that no machine places (NO PART, NOT FITTED, parts soldered by hand) leave the BOM and the positions.
"""
import csv, io, pathlib, zipfile

HERE = pathlib.Path(__file__).parent
HW = HERE.parent

# Main board, copper layer 5 (Inner4): the pad of the via at J1 only touches the edge of the VBUS copper,
# with no overlap, so the charging supply hangs on a line of zero width. 0.15 mm wide link, 0.16 mm from
# the nearest other copper. The same link is in ../kicad/Loop0_Main_Board.
VBUS_LINK = ("G04 VBUS link added for this build*\n%ADD99C,0.15*%\nD99*\n"
             "G01X11320000Y-12230000D02*\nG01X11357590Y-12243680D01*\n")

BOARDS = {
    "main": dict(dir="main-board", name="Loop0_Main_Board", patch={"Gerber_InnerLayer4.G4": VBUS_LINK},
                 drills={"Drill_PTH_Top_to_Inner1.DRL": "Drill_L1-L2_laser_0.10.DRL",
                         "Drill_PTH_Top_to_Inner2.DRL": "Drill_L1-L3_laser_0.10.DRL",
                         "Drill_PTH_Inner2_to_Inner5.DRL": "Drill_L3-L6_buried_0.15.DRL",
                         "Drill_PTH_Inner5_to_Bottom.DRL": "Drill_L6-L8_laser_0.10.DRL",
                         "Drill_PTH_Inner6_to_Bottom.DRL": "Drill_L7-L8_laser_0.10.DRL",
                         "Drill_PTH_Through.DRL": "Drill_L1-L8_through_plated.DRL",
                         "Drill_NPTH_Through.DRL": "Drill_L1-L8_through_not_plated.DRL",
                         "Drill_PTH_Through_Via.DRL": None}),  # the same holes as PTH_Through
    "sensor": dict(dir="sensor-board", name="Loop0_Sensor_Board",
                   drills={"Drill_PTH_Top_to_Inner1.DRL": None,  # 24 marks at the plug, not holes
                           "Drill_PTH_Inner1_to_Inner2.DRL": "Drill_L2-L3_buried_0.15.DRL",
                           "Drill_PTH_Through.DRL": "Drill_L1-L4_through_plated.DRL",
                           "Drill_PTH_Through_Via.DRL": None}),
    "coil": dict(dir="charging-coil", name="Loop0_Charging_Coil",
                 drills={"Drill_PTH_Through.DRL": "Drill_L1-L2_through_plated.DRL", "Drill_PTH_Through_Via.DRL": None}),
    "charger": dict(dir="charger-board", name="Loop0_Charger_Board", by_hand={"RT1", "BT1"},
                    drills={"Drill_PTH_Through.DRL": "Drill_L1-L4_through_plated.DRL",
                            "Drill_NPTH_Through.DRL": "Drill_L1-L4_through_not_plated.DRL",
                            "Drill_PTH_Through_Via.DRL": None}),
}
# The same chip on the reel size DigiKey sells
OTHER_MPN = {"AS6221-AWLT-L": "AS6221-AWLT-S-WLP"}


def table(path):
    return list(csv.DictReader(io.StringIO(path.read_text("utf-8-sig")), delimiter="\t"))


def write(path, head, rows):
    with path.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(head)
        w.writerows(rows)


def gerbers(key, b):
    src = zipfile.ZipFile(HW / b["dir"] / "production" / f"{b['name']}_gerber.zip")
    seen = set()
    with zipfile.ZipFile(HERE / key / f"{b['name']}_gerber.zip", "w", zipfile.ZIP_DEFLATED) as out:
        for n in sorted(src.namelist()):
            data, new = src.read(n), b["drills"].get(n, n)
            seen.add(n)
            if new is None:
                continue
            if n.startswith("Drill_") and n not in b["drills"]:
                raise SystemExit(f"{key}: drill file without a span: {n}")
            if n in b.get("patch", {}):
                text = data.decode()
                assert text.count("M02*") == 1
                data = text.replace("M02*", b["patch"][n] + "M02*").encode()
            out.writestr(zipfile.ZipInfo(new, (2026, 12, 28, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
    missing = (set(b["drills"]) | set(b.get("patch", {}))) - seen
    if missing:
        raise SystemExit(f"{key}: not in the Gerber zip: {missing}")


def parts(key, b):
    base = HW / b["dir"] / "production" / b["name"]
    hand, placed, bom = b.get("by_hand", set()), set(), []
    for r in table(pathlib.Path(f"{base}_BOM.csv")):
        refs = [x.removeprefix("Loop0_") for x in r["Designator"].split(",")]
        refs = [x for x in refs if x not in hand]
        code = r["Supplier Part"].strip()
        if not refs or not code:
            continue  # NO PART, NOT FITTED, motor and cell
        placed |= set(refs)
        mpn = r["Manufacturer Part"].strip()
        bom.append([len(bom) + 1, len(refs), ",".join(refs), r["Value"], r["Footprint"].removeprefix("Loop0:"),
                    r["Manufacturer"], mpn, code, OTHER_MPN.get(mpn, "")])
    if not bom:
        return 0
    write(HERE / key / f"{b['name']}_BOM.csv",
          ["Line", "Quantity", "Designator", "Comment", "Footprint", "Manufacturer", "Manufacturer Part Number",
           "JLCPCB Part #", "Also accepted"], bom)
    side = {"T": "Top", "B": "Bottom"}
    cpl = [[r["Designator"], r["Mid X"].removesuffix("mm"), r["Mid Y"].removesuffix("mm"), side[r["Layer"]], r["Rotation"]]
           for r in table(pathlib.Path(f"{base}_CPL.csv")) if r["Designator"] in placed]
    if {c[0] for c in cpl} != placed:
        raise SystemExit(f"{key}: in the BOM but without a position: {placed - {c[0] for c in cpl}}")
    write(HERE / key / f"{b['name']}_CPL.csv", ["Designator", "Mid X", "Mid Y", "Layer", "Rotation"], cpl)
    return len(cpl)


for key, b in BOARDS.items():
    (HERE / key).mkdir(exist_ok=True)
    gerbers(key, b)
    n = parts(key, b)
    print(f"{key}: Gerbers" + (f", {n} parts to place" if n else ", no parts"))
