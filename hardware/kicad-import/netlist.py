"""KiCad netlist (kicadsexpr) -> values.json for board.py, and a check of schematic against board.
    python3 netlist.py values <netlist> <values.json>
    python3 netlist.py check <netlist> <IPC-D-356A file>
"""
import json, re, sys
sys.argv, args = sys.argv[:1], sys.argv[1:]
TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[()]|[^\s()"]+')
stack = [[]]
for t in TOKEN.findall(open(args[1], encoding="utf-8").read()):
    if t == "(": stack.append([])
    elif t == ")": d = stack.pop(); stack[-1].append(d)
    else: stack[-1].append(t.strip('"'))
top = stack[0][0]
kids = lambda e, tag: [x for x in e if isinstance(x, list) and x[0] == tag]
one = lambda e, tag: kids(e, tag)[0]
if args[0] == "values":
    out, pads = {}, {}
    for n in kids(one(top, "nets"), "net"):
        for p in kids(n, "node"):
            pads.setdefault(one(p, "ref")[1], {})[one(p, "pin")[1]] = one(n, "name")[1]
    for c in kids(one(top, "components"), "comp"):
        sp = one(c, "sheetpath")
        out[one(c, "ref")[1]] = {"value": one(c, "value")[1], "pads": pads.get(one(c, "ref")[1], {}),
                                 "fields": {one(f, "name")[1]: f[2] for g in kids(c, "fields") for f in kids(g, "field")
                                            if len(f) > 2 and one(f, "name")[1] not in ("Footprint", "Datasheet", "Description")},
                                 "path": one(sp, "tstamps")[1] + one(c, "tstamps")[1],
                                 "sheetname": one(sp, "names")[1],
                                 "sheetfile": next((p[2][1] if isinstance(p[2], list) else p[2] for p in kids(c, "property") if len(p) > 2 and "Sheetfile" in str(p[1])), "")}
    json.dump(out, open(args[2], "w"))
    print("components", len(out))
else:
    sch = {}
    for n in kids(one(top, "nets"), "net"):
        for p in kids(n, "node"):
            sch[one(p, "ref")[1], one(p, "pin")[1]] = one(n, "name")[1]
    # IPC-D-356A 317/327 records: net in columns 4-17, reference 21-26, pin 28-31. Fields are cut to
    # those widths, so names are compared by the groups of pins they join, not by text.
    ipc = {}
    for line in open(args[2], encoding="utf-8"):
        if line[:3] in ("317", "327") and line[20:26].strip() not in ("VIA", "") and line[3:17].strip() != "N/C":
            ipc[line[20:26].strip(), line[27:31].strip()] = line[3:17].strip()
    def groups(m, keys):
        g = {}
        for key in keys: g.setdefault(m[key], set()).add(key)
        return {frozenset(v) for v in g.values()}
    sch = {k: v for k, v in sch.items() if not v.startswith("unconnected-")}
    both = sch.keys() & ipc.keys()
    a, b = groups(sch, both), groups(ipc, both)
    print("pins in both", len(both), "| only schematic", len(sch.keys() - ipc.keys()), sorted(sch.keys() - ipc.keys())[:12],
          "| only board", len(ipc.keys() - sch.keys()), sorted(ipc.keys() - sch.keys())[:8])
    print("nets that join the same pins:", len(a & b), "of", len(b))
    for g in list(b - a)[:6]: print("  board only:", sorted(g)[:8], {sch[x] for x in g})
