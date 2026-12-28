#!/usr/bin/env bash
# Makes KiCad 10 projects from the Altium files EasyEDA Pro exported (hardware/*/schematic, pcb).
#   convert.sh <output folder> [board...]     boards: main-board sensor-board charging-coil charger-board
# Writes <output>/Loop0_<Board>/ and prints the checks. Never writes into hardware/kicad itself: that
# folder holds the files people edit. Needs Docker: KiCad 11 has the only command-line schematic
# importer, KiCad 10 (the version in the web portal) does the rest.
set -euo pipefail
K11=kicad/kicad:11.0.0-rc1
K10=lscr.io/linuxserver/kicad:10.0.8-r0-ls164
here=$(cd "$(dirname "$0")" && pwd)
hw=$(dirname "$here")
out=$(realpath -m "$1"); shift
[ $# -gt 0 ] || set -- main-board sensor-board charging-coil charger-board
work=$(mktemp -d "${TMPDIR:-/tmp}/kicad-import.XXXXXX"); trap 'rm -rf "$work"' EXIT
run() { docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$hw:/hw:ro" -v "$work:/w" --entrypoint sh "$@"; }

convert() {
  local d=$1 n w p
  n=Loop0_$(sed -E 's/(^|-)([a-z])/\1\u\2/g; s/-/_/g' <<<"$d")
  w=$work/$n; p=$w/$n
  [ ! -e "$out/$n" ] || { echo "$out/$n exists; not touching it"; return 1; }
  mkdir -p "$w/in" "$p"
  run "$K11" -c "cd /w/$n/in && for f in /hw/$d/schematic/*.SchDoc; do b=\$(basename \"\$f\" .SchDoc)
    kicad-cli sch import --format altium -o \"\$b.kicad_sch\" \"\$f\" || exit 1; done" >"$w/log" 2>&1 || { cat "$w/log"; return 1; }
  python3 -I "$here/schematic.py" "$w/in" "$p" "$n" "$hw/$d/pcb/$n.PcbDoc"
  run "$K10" -c "cd /w/$n/$n && for f in *.kicad_sch; do kicad-cli sch upgrade --force \"\$f\" || exit 1; done
    kicad-cli sym upgrade --force $n.kicad_sym && kicad-cli sch export netlist -o /w/$n/net $n.kicad_sch" >"$w/log" 2>&1 || { cat "$w/log"; return 1; }
  python3 -I "$here/netlist.py" values "$w/net" "$w/values.json"
  run "$K10" -c "cd /w/$n && python3 /hw/kicad-import/board.py /hw/$d/pcb/$n.PcbDoc /w/$n/$n/$n.kicad_pcb $n values.json" || return 1
  run "$K10" -c "cd /w/$n && kicad-cli sch erc --severity-all --format json -o erc.json $n/$n.kicad_sch
    kicad-cli pcb drc --severity-all --schematic-parity --format json -o drc.json $n/$n.kicad_pcb" >"$w/log" 2>&1
  python3 -I "$here/netlist.py" check "$w/net" "$hw/$d/production/${n}_IPC-D-356A.ipc"
  python3 -I - "$w/erc.json" "$w/drc.json" <<'P'
import collections, json, sys
e, d = (json.load(open(f)) for f in sys.argv[1:])
c = lambda l: dict(collections.Counter(v["severity"] + " " + v["type"] for v in l))
print("ERC", c([v for s in e["sheets"] for v in s["violations"]]))
print("DRC", c(d["violations"]), "unconnected", len(d["unconnected_items"]), "parity", c(d["schematic_parity"]))
P
  rm -f "$p"/*.kicad_prl
  mkdir -p "$out"; cp -r "$p" "$out/"; cp "$w/erc.json" "$out/$n.erc.json"; cp "$w/drc.json" "$out/$n.drc.json"; cp "$w/net" "$out/$n.net"
}
for d in "$@"; do convert "$d" >"$work/$d.txt" 2>&1 & done
wait
for d in "$@"; do echo "=== $d"; cat "$work/$d.txt"; done
