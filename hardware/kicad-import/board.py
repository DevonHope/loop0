"""Text-format Altium .PcbDoc (as EasyEDA Pro exports it) -> KiCad board and footprint library.

KiCad's own importer reads only the binary .PcbDoc. Runs in KiCad's Python (see convert.sh):
    python3 board.py <in.PcbDoc> <out.kicad_pcb> <library name> <values.json>
values.json: {reference: {"value", "path", "sheetname", "sheetfile"}} from the schematic.
"""
import json, math, os, sys
import pcbnew as k

src, out, lib, values = sys.argv[1:5]
values = json.load(open(values))
recs = []
for line in open(src, encoding="utf-8", errors="replace", newline="").read().replace("\n", "\r").split("\r"):
    if line.startswith("|RECORD="):
        d = {}
        for part in line[1:].split("|"):
            key, _, v = part.partition("=")
            d.setdefault(key, v)
        recs.append(d)
of = lambda kind: [r for r in recs if r["RECORD"] == kind]

mil = lambda s: float(s.removesuffix("mil"))
nm = lambda m: int(round(m * 25400))
size = lambda s: nm(mil(s))
hole = lambda r: round(size(r["HOLESIZE"]) / 10000) * 10000   # the export rounds to 0.1 mil; drills are whole 0.01 mm
layer1 = next(r for r in of("Board") if "VX0" in r)
xs = [mil(v) for a, v in layer1.items() if a.startswith("VX")]
ys = [mil(v) for a, v in layer1.items() if a.startswith("VY")]
OX, OY = min(xs) - 2000, max(ys) + 2000      # board's top left corner at 50.8 mm, 50.8 mm; y points down
pt = lambda x, y: k.VECTOR2I(nm(x - OX), nm(OY - y))
at = lambda r, a="X", b="Y": pt(mil(r[a]), mil(r[b]))
deg = lambda a: k.EDA_ANGLE(float(a), k.DEGREES_T)

board = k.NewBoard(out)
inner = max([int(r["LAYER"][3:]) for r in recs if r.get("LAYER", "").startswith("MID")] or [0])
board.SetCopperLayerCount(inner + 2)
COPPER = {"TOP": k.F_Cu, "BOTTOM": k.B_Cu, **{f"MID{n}": getattr(k, f"In{n}_Cu") for n in range(1, inner + 1)}}
LAYERS = {**COPPER, "TOPOVERLAY": k.F_SilkS, "BOTTOMOVERLAY": k.B_SilkS, "MECHANICAL1": k.Dwgs_User,
          "MECHANICAL9": k.B_CrtYd, "MECHANICAL10": k.F_CrtYd, "MECHANICAL11": k.B_Fab, "MECHANICAL12": k.F_Fab}

names = {}
for r in of("Net"):
    names[r["ID"]] = r["NAME"]
    board.Add(k.NETINFO_ITEM(board, r["NAME"]))
nets = board.GetNetsByName()
net = lambda r: nets[names[r["NET"]]] if "NET" in r else None


def contour(r, arc_step=5):
    """Vertices of a KINDn/VXn/... outline; arcs become short chords. Also the raw segments."""
    n = 0
    v = []
    while f"VX{n}" in r:
        v.append((r[f"KIND{n}"], mil(r[f"VX{n}"]), mil(r[f"VY{n}"]), mil(r[f"CX{n}"]), mil(r[f"CY{n}"]),
                  float(r[f"SA{n}"]), float(r[f"EA{n}"]), mil(r[f"R{n}"])))
        n += 1
    if len(v) > 1 and v[0][1:3] == v[-1][1:3]:
        v.pop()
    pts, segs = [], []
    for i, (kind, x, y, cx, cy, sa, ea, rad) in enumerate(v):
        nx, ny = v[(i + 1) % len(v)][1:3]
        pts.append((x, y))
        if kind == "1" and rad:
            on = lambda a: (cx + rad * math.cos(math.radians(a)), cy + rad * math.sin(math.radians(a)))
            segs.append(((x, y), on((sa + ea) / 2), (nx, ny)))
            steps = max(2, math.ceil(abs(ea - sa) / arc_step))
            angles = [sa + (ea - sa) * j / steps for j in range(1, steps)]
            if math.dist(on(sa), (x, y)) > math.dist(on(ea), (x, y)):
                angles.reverse()
            pts += [on(a) for a in angles]
        elif (x, y) != (nx, ny):
            segs.append(((x, y), None, (nx, ny)))
    return pts, segs


def poly(pts):
    s = k.SHAPE_POLY_SET()
    s.NewOutline()
    for x, y in pts:
        p = pt(x, y)
        s.Append(p.x, p.y)
    s.thisown = False                      # ZONE.SetOutline keeps it
    return s


def shape(parent, layer, a, b, width, mid=None):
    s = k.PCB_SHAPE(parent, k.SHAPE_T_ARC if mid else k.SHAPE_T_SEGMENT)
    if mid:
        s.SetArcGeometry(a, mid, b)
    else:
        s.SetStart(a)
        s.SetEnd(b)
    s.SetLayer(layer)
    s.SetWidth(width)
    parent.Add(s)


# --- Outline and cutouts
def edge(r):
    for a, m, b in contour(r)[1]:
        shape(board, k.Edge_Cuts, pt(*a), pt(*b), nm(2), pt(*m) if m else None)
edge(layer1)
cutouts = [r for r in of("Region") if r.get("ISBOARDCUTOUT") == "TRUE"]
for r in cutouts:
    edge(r)

# --- Rules
rule = {}
for r in of("DXPRule"):
    rule.setdefault(r["RULEKIND"], []).append(r)
ds = board.GetDesignSettings()
clear = size(rule["Clearance"][0]["GAP"])
ds.m_MinClearance = clear
ds.m_TrackMinWidth = size(rule["Width"][0]["MINLIMIT"])
via = rule["RoutingVias"][0]
ds.m_ViasMinSize, ds.m_MinThroughDrill = size(via["MINWIDTH"]), size(via["MINHOLEWIDTH"])
ds.m_ViasMinAnnularWidth = min(size(v["DIAMETER"]) - hole(v) for v in of("Via")) // 2 - 100
if "HoleToHoleClearance" in rule:
    ds.m_HoleToHoleMin = size(rule["HoleToHoleClearance"][0]["GAP"])
def object_gap(kind, pair, default):
    for part in rule[kind][0].get("OBJECTCLEARANCES", "").split(";"):
        a, _, v = part.partition(":")
        if a == pair and v:
            return nm(int(v) / 10000)
    return default
ds.m_CopperEdgeClearance = object_gap("BoardOutlineClearance", "ClearanceObj_Track-ClearanceObj_OutlineEdge", clear)
pour_gap = object_gap("Clearance", "ClearanceObj_Poly-ClearanceObj_Track", clear)
ds.m_HoleClearance = 0
ds.m_SolderMaskExpansion = size(next(p for p in of("Pad"))["CSE"])
ds.m_SolderMaskMinWidth = 0
nc = board.GetAllNetClasses()["Default"]
nc.SetClearance(clear)
nc.SetTrackWidth(size(rule["Width"][0]["PREFEREDWIDTH"]))
nc.SetViaDiameter(size(via["WIDTH"]))
nc.SetViaDrill(size(via["HOLEWIDTH"]))

# --- Components
fps = {}
for r in of("Component"):
    f = k.FOOTPRINT(board)
    f.SetFPID(k.LIB_ID(lib, r["PATTERN"].split(":")[-1].replace("/", "_")))
    f.SetReference(r["SOURCEDESIGNATOR"])
    v = values.get(r["SOURCEDESIGNATOR"], {})
    f.SetValue(v.get("value", ""))
    if v:
        f.SetPath(k.KIID_PATH(v["path"]))
        f.SetSheetname(v["sheetname"])
        f.SetSheetfile(v["sheetfile"])
        for field_name, text in v["fields"].items():
            f.SetField(field_name, text)
    f.SetPosition(at(r))
    f.SetLayer(COPPER[r["LAYER"]])
    f.SetOrientation(deg(r["ROTATION"]))
    for field in f.GetFields():
        field.SetPosition(at(r))
        field.SetLayer(k.B_Fab if r["LAYER"] == "BOTTOM" else k.F_Fab)
        field.SetMirrored(r["LAYER"] == "BOTTOM")
        field.SetTextSize(k.VECTOR2I(400000, 400000))
        field.SetTextThickness(60000)
        field.SetVisible(field.IsReference())
    board.Add(f)
    fps[r["ID"]] = f
for r in of("Text"):
    if r.get("DESIGNATOR") == "TRUE":
        t = fps[r["COMPONENT"]].Reference()
        t.SetPosition(at(r))
        t.SetHorizJustify(k.GR_TEXT_H_ALIGN_LEFT)
        t.SetVertJustify(k.GR_TEXT_V_ALIGN_BOTTOM)
        t.SetTextAngle(deg(r["ROTATION"]))
        t.SetMirrored(r["MIRROR"] == "TRUE")
        t.SetTextSize(k.VECTOR2I(size(r["HEIGHT"]), size(r["HEIGHT"])))
        t.SetTextThickness(size(r["WIDTH"]))
    elif r["LAYER"].endswith("OVERLAY"):
        t = k.PCB_TEXT(board)
        t.SetText(r["TEXT"])
        t.SetLayer(LAYERS[r["LAYER"]])
        t.SetPosition(at(r))
        t.SetHorizJustify(k.GR_TEXT_H_ALIGN_LEFT)
        t.SetVertJustify(k.GR_TEXT_V_ALIGN_BOTTOM)
        t.SetTextAngle(deg(r["ROTATION"]))
        t.SetMirrored(r["MIRROR"] == "TRUE")
        t.SetTextSize(k.VECTOR2I(size(r["HEIGHT"]), size(r["HEIGHT"])))
        t.SetTextThickness(size(r["WIDTH"]))
        board.Add(t)

lands, open_pins = 0, {}
for r in of("Pad"):
    if "COMPONENT" in r:
        f, number = fps[r["COMPONENT"]], r["NAME"]
    else:                                  # a bare land (docs/open-items.md): a footprint of its own, no paste
        f, number = k.FOOTPRINT(board), "1"
        f.SetFPID(k.LIB_ID(lib, f"LAND_{size(r['XSIZE']) / 1e6:.2f}x{size(r['YSIZE']) / 1e6:.2f}_{r['SHAPE']}"))
        f.SetReference(r["NAME"])
        f.SetPosition(at(r))
        f.SetLayer(COPPER[r["LAYER"]])
        f.SetAttributes(k.FP_BOARD_ONLY | k.FP_EXCLUDE_FROM_BOM | k.FP_EXCLUDE_FROM_POS_FILES)
        for field in (f.Reference(), f.Value()):
            field.SetPosition(at(r))
            field.SetLayer(k.B_Fab if r["LAYER"] == "BOTTOM" else k.F_Fab)
            field.SetVisible(False)
        board.Add(f)
        lands += 1
    p = k.PAD(f)
    p.SetNumber(number)
    w, h, drill = size(r["XSIZE"]), size(r["YSIZE"]), hole(r)
    if drill:
        p.SetAttribute(k.PAD_ATTRIB_PTH if r["PLATED"] == "TRUE" else k.PAD_ATTRIB_NPTH)
        p.SetLayerSet(k.PAD.PTHMask())
        if r["HOLETYPE"] == "2":
            turn = (float(r["HOLEROTATION"]) % 180) == 90
            assert turn or float(r["HOLEROTATION"]) % 180 == 0
            long = size(r["HOLEWIDTH"])
            p.SetDrillShape(k.PAD_DRILL_SHAPE_OBLONG)
            p.SetDrillSize(k.VECTOR2I(drill, long) if turn else k.VECTOR2I(long, drill))
        else:
            p.SetDrillSize(k.VECTOR2I(drill, drill))
    else:
        p.SetAttribute(k.PAD_ATTRIB_SMD)
        back = r["LAYER"] == "BOTTOM"
        ls = k.LSET()
        for l in (k.B_Cu, k.B_Mask, k.B_Paste) if back else (k.F_Cu, k.F_Mask, k.F_Paste):
            if l in (k.B_Paste, k.F_Paste) and mil(r.get("PASTEMASKEXPANSION_MANUAL", "0mil")) < -500:
                continue                   # -1000 mil means "no paste"
            ls.AddLayer(l)
        p.SetLayerSet(ls)
    p.SetSize(k.PADSTACK.ALL_LAYERS, k.VECTOR2I(w, h))
    kind = r["SHAPE"]
    if kind == "ROUND":
        p.SetShape(k.PADSTACK.ALL_LAYERS, k.PAD_SHAPE_CIRCLE if w == h else k.PAD_SHAPE_OVAL)
    elif kind == "RECTANGLE":
        p.SetShape(k.PADSTACK.ALL_LAYERS, k.PAD_SHAPE_RECTANGLE)
    elif kind == "ROUNDEDRECTANGLE":
        p.SetShape(k.PADSTACK.ALL_LAYERS, k.PAD_SHAPE_ROUNDRECT)
        side = "BOTTOMLAYER" if r["LAYER"] == "BOTTOM" else "TOPLAYER"
        p.SetRoundRectRadiusRatio(k.PADSTACK.ALL_LAYERS, float(r[side + "CRPCT"]) / 200)
    else:
        raise SystemExit("pad shape " + kind)
    p.SetPosition(at(r))
    p.SetOrientation(deg(r["ROTATION"]))
    if net(r):
        p.SetNet(net(r))
    elif (name := values.get(f.GetReference(), {}).get("pads", {}).get(number)):
        if name not in open_pins:          # KiCad names the net of an unused pin too
            open_pins[name] = k.NETINFO_ITEM(board, name)
            board.Add(open_pins[name])
        p.SetNet(open_pins[name])
    f.Add(p)

# --- Tracks, arcs, vias and drawings
skipped = 0
for r in of("Track"):
    if r["LAYER"] == "KEEPOUT":           # a second copy of the outline
        skipped += 1
        continue
    a, b, w, l = at(r, "X1", "Y1"), at(r, "X2", "Y2"), size(r["WIDTH"]), LAYERS[r["LAYER"]]
    if r["LAYER"] in COPPER:
        t = k.PCB_TRACK(board)
        t.SetStart(a)
        t.SetEnd(b)
        t.SetWidth(w)
        t.SetLayer(l)
        if net(r):
            t.SetNet(net(r))
        board.Add(t)
    else:
        shape(fps[r["COMPONENT"]] if "COMPONENT" in r else board, l, a, b, w)
for r in of("Arc"):
    if r["LAYER"] == "KEEPOUT":
        skipped += 1
        continue
    assert r["LAYER"] not in COPPER, "copper arc"
    s = k.PCB_SHAPE(board, k.SHAPE_T_CIRCLE)
    assert float(r["ENDANGLE"]) - float(r["STARTANGLE"]) == 360
    c = at(r, "LOCATION.X", "LOCATION.Y")
    s.SetCenter(c)
    s.SetEnd(k.VECTOR2I(c.x + size(r["RADIUS"]), c.y))
    s.SetLayer(LAYERS[r["LAYER"]])
    s.SetWidth(nm(2))
    board.Add(s)
for r in of("Via"):
    v = k.PCB_VIA(board)
    v.SetPosition(at(r))
    ends = COPPER[r["STARTLAYER"]], COPPER[r["ENDLAYER"]]
    outer = {k.F_Cu, k.B_Cu}
    v.SetViaType(k.VIATYPE_THROUGH if set(ends) == outer else k.VIATYPE_BLIND if set(ends) & outer else k.VIATYPE_BURIED)
    v.SetLayerPair(*ends)
    v.SetWidth(k.PADSTACK.ALL_LAYERS, size(r["DIAMETER"]))
    v.SetDrill(hole(r))
    if net(r):
        v.SetNet(net(r))
    board.Add(v)

# --- Copper areas and no-copper areas
order = sorted(of("Polygon"), key=lambda r: -int(r.get("POURINDEX", r["ID"])))   # poured first = wins
for prio, r in enumerate(order):
    z = k.ZONE(board)
    z.SetOutline(poly(contour(r)[0]))
    z.SetLayer(COPPER[r["LAYER"]])
    z.SetNet(net(r))
    z.SetAssignedPriority(prio)
    z.SetLocalClearance(pour_gap)
    z.SetMinThickness(nm(3.94))
    z.SetPadConnection(k.ZONE_CONNECTION_FULL)
    z.SetIslandRemovalMode(k.ISLAND_REMOVAL_MODE_ALWAYS)
    board.Add(z)
for r in of("Region"):
    if r.get("KEEPOUT") != "TRUE" or r["LAYER"] not in COPPER:
        continue                           # KEEPOUT layer: the cutouts again
    assert r["KEEPOUTRESTRICTIONS"] == "4", r["KEEPOUTRESTRICTIONS"]
    z = k.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetOutline(poly(contour(r)[0]))
    z.SetLayer(COPPER[r["LAYER"]])
    z.SetDoNotAllowZoneFills(True)
    z.SetDoNotAllowTracks(False)
    z.SetDoNotAllowVias(False)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    board.Add(z)

board.BuildConnectivity()
k.ZONE_FILLER(board).Fill(board.Zones())
k.SaveBoard(out, board)

# --- Footprint library: one of each, turned back to the front at 0 degrees
libdir = os.path.join(os.path.dirname(out), lib + ".pretty")
io = k.PCB_IO_KICAD_SEXPR()
if not os.path.isdir(libdir):
    io.CreateLibrary(libdir)
done = set()
for f in board.GetFootprints():
    name = str(f.GetFPID().GetLibItemName())
    if name in done:
        continue
    done.add(name)
    c = k.Cast_to_FOOTPRINT(f.Duplicate(False)) if hasattr(k, "Cast_to_FOOTPRINT") else f.Duplicate(False)
    if c.GetLayer() == k.B_Cu:
        c.Flip(c.GetPosition(), k.FLIP_DIRECTION_LEFT_RIGHT)
    c.SetOrientation(deg(0))
    c.SetPosition(k.VECTOR2I(0, 0))
    c.SetReference("REF**")
    c.SetValue(name)
    c.SetPath(k.KIID_PATH())
    for p in c.Pads():
        p.SetNetCode(0)
    io.FootprintSave(libdir, c)
print(json.dumps({"board": lib, "footprints": len(fps), "lands": lands, "pads": len(of("Pad")), "vias": len(of("Via")),
                  "zones": len(order), "cutouts": len(cutouts), "library": len(done), "outline_copies_skipped": skipped}))
