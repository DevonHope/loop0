"""Joins the sheets KiCad 11 imported from Altium .SchDoc into one KiCad 10 project.

    python3 schematic.py <folder with the imported .kicad_sch/.kicad_sym> <out folder> <board name> <board text .PcbDoc>
Each sheet becomes a sub-sheet of a new root sheet. EasyEDA joins nets by name across sheets, so
local labels become global ones. Footprints are taken from the board, by reference.
"""
import glob, os, re, sys, uuid

src, out, name, pcbdoc = sys.argv[1:5]
NS = uuid.uuid5(uuid.NAMESPACE_URL, "https://github.com/DevonHope/loop0/hardware/kicad/" + name)
uid = lambda s: str(uuid.uuid5(NS, s))
TOKEN = re.compile(r'"(?:[^"\\]|\\.)*"|[()]|[^\s()"]+')


def parse(text):
    stack = [[]]
    for t in TOKEN.findall(text):
        if t == "(":
            stack.append([])
        elif t == ")":
            done = stack.pop()
            stack[-1].append(done)
        else:
            stack[-1].append(t)
    return stack[0][0]


def dump(e, depth=0):
    if all(isinstance(x, str) for x in e):
        return "(" + " ".join(e) + ")"
    pad = "\n" + "\t" * (depth + 1)
    s = "(" + " ".join(x for x in e if isinstance(x, str))
    return s + "".join(pad + dump(x, depth + 1) for x in e if not isinstance(x, str)) + "\n" + "\t" * depth + ")"


q = lambda s: '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
uq = lambda s: s[1:-1].replace('\\"', '"').replace("\\\\", "\\")
kids = lambda e, tag: [x for x in e if isinstance(x, list) and x[0] == tag]
kid = lambda e, tag: next(iter(kids(e, tag)), None)

patterns = {}
for line in open(pcbdoc, encoding="utf-8", errors="replace", newline="").read().replace("\n", "\r").split("\r"):
    if line.startswith("|RECORD=Component|"):
        d = dict(p.partition("=")[::2] for p in line[1:].split("|"))
        patterns[d["SOURCEDESIGNATOR"]] = d["PATTERN"].split(":")[-1].replace("/", "_")

# EasyEDA's internal fields. ALTIUM_VALUE is the real value ("1u 25V") and becomes Value.
DROP = {"DEVICE", "SYMBOL", "ALTIUM_VALUE", "USERDOCLINK", "FOOTPRINTNAME", "ADDINBOM", "ORIGINFOOTPRINT"}


def tidy(symbol):
    props = {uq(p[1]): p for p in kids(symbol, "property")}
    if "ALTIUM_VALUE" in props and uq(props["ALTIUM_VALUE"][2]):
        props["Value"][2:] = props["ALTIUM_VALUE"][2:]
    symbol[:] = [x for x in symbol if not (isinstance(x, list) and x[0] == "property" and uq(x[1]) in DROP)]


num = lambda s: round(float(s), 4)
xy = lambda e: (num(e[1]), num(e[2]))
MARGIN = 12.7                              # room for KiCad's own drawing frame; a whole number of grid steps


def shift(e):
    for x in e:
        if isinstance(x, list):
            if x[0] in ("at", "xy", "start", "mid", "end", "center"):
                x[1], x[2] = (f"{num(v) + MARGIN:.4f}".rstrip("0").rstrip(".") for v in x[1:3])
            else:
                shift(x)


def reframe(sch):
    """Altium's frame and title block come in as loose lines and texts. KiCad draws its own, so they
    go; what the title block says is kept in KiCad's (author and notice: CERN-OHL-S asks for it)."""
    paper = kid(sch, "paper")
    width, height = num(paper[2]), num(paper[3])
    ink = lambda e: kid(kid(e, "stroke") or [], "color")
    framed = [x for x in sch if isinstance(x, list) and x[0] in ("rectangle", "polyline") and ink(x) and ink(x)[1:4] == ["160", "0", "0"]]
    boxes = [sorted((xy(kid(x, "start")), xy(kid(x, "end")))) for x in framed if x[0] == "rectangle"]
    left, top = min((min(a[0], b[0]), min(a[1], b[1])) for a, b in boxes if abs(a[0] - b[0]) < width / 2)
    drop, notes = {id(x) for x in framed}, []
    for t in kids(sch, "text"):
        x, y = xy(kid(t, "at"))
        if x < 2 or y < 2 or x > width - 2 or y > height - 2:
            drop.add(id(t))                # the frame's row and column letters
        elif x >= left and y >= top:
            drop.add(id(t))
            notes.append((y, uq(t[1])))
    sch[:] = [x for x in sch if id(x) not in drop]
    said = [t for _, t in sorted(notes) if t.strip()]
    field = lambda key: next((t.split(":", 1)[1] for t in said if t.startswith(key + ":")), "")
    free = [t for t in said if not re.match(r"(Title|Date|Rev|File|Sheet|Id|Size):", t)]
    block = kid(sch, "title_block")
    if field("Rev"):
        block.append(["rev", q(field("Rev"))])
    if "Het Bhavsar" in free:
        free.remove("Het Bhavsar")
        block.append(["company", q("Het Bhavsar")])
    for i, t in enumerate(free, 1):
        block.append(["comment", str(i), q(t)])
    # Some drawings run past the page or under KiCad's title block (35 mm high): a larger page.
    corners = [xy(kid(x, e)) for x in kids(sch, "rectangle") for e in ("start", "end")] or [(0, 0)]
    width = max(width, max(x for x, _ in corners) + 5)
    if any(x > width - 100 and y > height - 35 for x, y in corners):
        height = max(y for _, y in corners) + 40
    paper[2:] = [f"{width + 2 * MARGIN:.4f}", f"{height + 2 * MARGIN:.4f}"]
    for x in sch:
        if isinstance(x, list) and x[0] not in ("lib_symbols", "paper", "title_block"):
            shift(x)


def pin_ends(sch):
    """Where every pin of every symbol is on the sheet."""
    lib = {uq(s[1]): s for s in kids(kid(sch, "lib_symbols"), "symbol")}
    ends = set()
    for s in kids(sch, "symbol"):
        at, flip = kid(s, "at"), kid(s, "mirror")
        turn = {0: (1, 0, 0, 1), 90: (0, 1, -1, 0), 180: (-1, 0, 0, -1), 270: (0, -1, 1, 0)}[int(num(at[3]))]
        for unit in kids(lib[uq(kid(s, "lib_id")[1])], "symbol"):
            for p in kids(unit, "pin"):
                x, y = xy(kid(p, "at"))
                y = -y
                x, y = turn[0] * x + turn[1] * y, turn[2] * x + turn[3] * y
                if flip:
                    x, y = (-x, y) if flip[1] == "y" else (x, -y)
                ends.add((round(num(at[1]) + x, 2), round(num(at[2]) + y, 2)))
    return ends


def place_labels(sch):
    """EasyEDA writes a net's name along the wire. A KiCad label belongs on the wire's loose end, facing away."""
    near = lambda p: (round(p[0], 2), round(p[1], 2))
    wires = [[near(xy(p)) for p in kids(kid(w, "pts"), "xy")] for w in kids(sch, "wire")]
    pins = pin_ends(sch)
    count = {}
    for w in wires:
        for p in w:
            count[p] = count.get(p, 0) + 1
    on = lambda p, w: min(w[0][0], w[1][0]) - .01 <= p[0] <= max(w[0][0], w[1][0]) + .01 and min(w[0][1], w[1][1]) - .01 <= p[1] <= max(w[0][1], w[1][1]) + .01
    used = set()
    for l in kids(sch, "global_label"):
        at = kid(l, "at")
        here = near(xy(at))
        net = [w for w in wires if on(here, w)]
        while True:                        # every wire joined to this one
            more = [w for w in wires if w not in net and any(on(p, v) or on(u, w) for v in net for p in w for u in v)]
            if not more:
                break
            net += more
        loose = []
        for w in net:
            for p, other in (w, w[::-1]):
                if count[p] == 1 and p not in pins and p not in used and not any(on(p, v) for v in wires if v is not w):
                    loose.append((abs(p[0] - here[0]) + abs(p[1] - here[1]), p, other))
        if not loose:                      # a net between two pins: upright, halfway along its longest wire
            a, b = max(net, key=lambda w: abs(w[0][0] - w[1][0]) + abs(w[0][1] - w[1][1])) if net else (here, here)
            grid = lambda u, v: u if u == v else round(u + round((v - u) / 2 / 1.27) * 1.27, 2)
            flat = a[1] == b[1]
            at[1:] = [str(grid(a[0], b[0])), str(grid(a[1], b[1])), "90" if flat else "0"]
            continue
        _, p, other = min(loose)
        used.add(p)
        dx, dy = p[0] - other[0], p[1] - other[1]
        angle = (0 if dx > 0 else 180) if abs(dx) > abs(dy) else (90 if dy < 0 else 270)
        at[1:] = [str(p[0]), str(p[1]), str(angle)]
        kid(kid(l, "effects"), "justify")[1:] = ["left" if angle in (0, 90) else "right"]


FORMAT = [["version", "20260306"], ["generator", '"eeschema"'], ["generator_version", '"10.0"']]
root_id = uid("root")
library = {}      # symbol name -> definition
sheets = []
power = 0
files = sorted(glob.glob(os.path.join(src, "*.kicad_sch")), key=lambda f: int(re.search(rf"{name}_(\d+)_", f).group(1)))
for n, f in enumerate(files, 1):
    stem = os.path.basename(f)[:-len(".kicad_sch")]
    title = stem[len(name) + 1:]
    sch = parse(open(f, encoding="utf-8").read())
    sch[1:] = [x for x in sch[1:] if x[0] not in ("version", "generator", "generator_version", "uuid", "sheet_instances")]
    sheet_id, screen_id = uid("sheet" + title), uid("screen" + title)
    sch[1:1] = [*FORMAT, ["uuid", q(screen_id)]]

    # One library for the board. The same name with a different drawing gets a sheet suffix.
    rename = {}
    for s in kids(kid(sch, "lib_symbols"), "symbol"):
        old = uq(s[1])
        base = old.split(":", 1)[1]
        short = re.sub(r"^root_\d+_(Loop0_)?(.+?)_?$", r"\2", base)
        tidy(s)
        for u in kids(s, "symbol"):        # units are called <name>_0_1 and so on
            u[1] = q(uq(u[1]).replace(base, short, 1))
        base = short
        plain = dump(s[2:])
        new = base
        if new in library and library[new][0] != plain:
            new = f"{base}_{n}"
        if new != base:
            for u in kids(s, "symbol"):
                u[1] = q(uq(u[1]).replace(base, new, 1))
        if new not in library:
            library[new] = (plain, ["symbol", q(new), *s[2:]])
        rename[old] = f"{name}:{new}"
        s[1] = q(rename[old])
    for s in kids(sch, "symbol"):
        lib_id = kid(s, "lib_id")
        lib_id[1] = q(rename[uq(lib_id[1])])
        tidy(s)
        props = {uq(p[1]): p for p in kids(s, "property")}
        ref = uq(props["Reference"][2])
        if ref in patterns:
            props["Footprint"][2] = q(f"{name}:{patterns[ref]}")
        if ref.endswith("?"):              # power symbols come without a number
            power += 1
            ref = f"{ref[:-1]}{power:03}"
            props["Reference"][2] = q(ref)
            props["Value"][:] = [x for x in props["Value"] if not (isinstance(x, list) and x[0] == "hide")]
        for project in kids(kid(s, "instances"), "project"):
            project[1] = q(name)
            for p in kids(project, "path"):
                p[1] = q(f"/{root_id}/{sheet_id}")
                kid(p, "reference")[1] = q(ref)
    for l in kids(sch, "label"):
        l[0] = "global_label"
        l.insert(2, ["shape", "passive"])
    reframe(sch)
    place_labels(sch)
    open(os.path.join(out, title + ".kicad_sch"), "w", encoding="utf-8").write(dump(sch) + "\n")
    sheets.append((title, sheet_id, kid(sch, "title_block")))

root = ["kicad_sch", *FORMAT, ["uuid", q(root_id)], ["paper", '"A4"'],
        ["title_block", ["title", q(name.replace("_", " "))]], ["lib_symbols"]]
for i, (title, sheet_id, _) in enumerate(sheets):
    x, y, w, h = 25 + (i % 3) * 85, 35 + (i // 3) * 45, 70, 25
    font = lambda *j: ["effects", ["font", ["size", "1.27", "1.27"]], ["justify", "left", *j]]
    root.append(["sheet", ["at", str(x), str(y)], ["size", str(w), str(h)], ["exclude_from_sim", "no"], ["in_bom", "yes"],
                 ["on_board", "yes"], ["dnp", "no"], ["stroke", ["width", "0.1524"], ["type", "solid"]],
                 ["fill", ["color", "0", "0", "0", "0.0000"]], ["uuid", q(sheet_id)],
                 ["property", '"Sheetname"', q(title.replace("_", " ")), ["at", str(x), str(y - 0.7), "0"], font("bottom")],
                 ["property", '"Sheetfile"', q(title + ".kicad_sch"), ["at", str(x), str(y + h + 0.6), "0"], font("top")],
                 ["instances", ["project", q(name), ["path", q("/" + root_id), ["page", q(str(i + 2))]]]]])
root.append(["sheet_instances", ["path", '"/"', ["page", '"1"']]])
open(os.path.join(out, name + ".kicad_sch"), "w", encoding="utf-8").write(dump(root) + "\n")

lib = ["kicad_symbol_lib", ["version", "20251024"], ["generator", '"kicad_symbol_editor"'], ["generator_version", '"10.0"'],
       *(s for _, s in library.values())]
open(os.path.join(out, name + ".kicad_sym"), "w", encoding="utf-8").write(dump(lib) + "\n")
for table, kind, uri in (("sym-lib-table", "sym_lib_table", ".kicad_sym"), ("fp-lib-table", "fp_lib_table", ".pretty")):
    open(os.path.join(out, table), "w").write(
        f'({kind}\n\t(version 7)\n\t(lib (name "{name}")(type "KiCad")(uri "${{KIPRJMOD}}/{name}{uri}")(options "")(descr "From the EasyEDA project"))\n)\n')
print(name, "sheets", len(sheets), "symbols in library", len(library))
