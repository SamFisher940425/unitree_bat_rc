#!/usr/bin/env python3
"""Compare schematic/PCB logical connectivity without modifying either source."""

import argparse
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def select_source(explicit, pattern):
    if explicit:
        return explicit.resolve()
    candidates = sorted((ROOT / "hardware").glob(pattern))
    if len(candidates) != 1:
        raise ValueError(f"Expected one {pattern}; select the source explicitly")
    return candidates[0]


def read_components(path):
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    components = {}
    for component in data["components"].values():
        props = component["props"]
        ref = props["Designator"]
        if ref in components:
            raise ValueError(f"Duplicate designator in {path.name}: {ref}")
        components[ref] = {
            "part": props.get("Manufacturer Part", ""),
            "value": props.get("Value", ""),
            "pins": {
                str(pin["number"]): pin.get("net", "")
                for pin in component["pinInfoMap"].values()
            },
        }
    return components


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, help="Write the complete JSON report")
    parser.add_argument("--schematic", type=Path)
    parser.add_argument("--pcb", type=Path)
    args = parser.parse_args()
    schematic_path = select_source(args.schematic, "Netlist_Schematic*.enet")
    pcb_path = select_source(args.pcb, "Netlist_PCB*.enet")
    schematic = read_components(schematic_path)
    pcb = read_components(pcb_path)
    differences = []
    for ref in sorted(schematic.keys() | pcb.keys()):
        if schematic.get(ref) != pcb.get(ref):
            differences.append({"designator": ref, "schematic": schematic.get(ref), "pcb": pcb.get(ref)})
    report = {
        "scope": "Logical net names, pad numbers, component values and part numbers; not PCB routing/DRC",
        "sources": {
            path.relative_to(ROOT).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in (schematic_path, pcb_path)
        },
        "schematic_components": len(schematic),
        "pcb_components": len(pcb),
        "schematic_pins": sum(len(c["pins"]) for c in schematic.values()),
        "differences": differences,
        "components": schematic,
    }
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Schematic: {len(schematic)} components; PCB: {len(pcb)} components")
    print(f"Compared {report['schematic_pins']} component pins; differences: {len(differences)}")
    if differences:
        print(json.dumps(differences, ensure_ascii=False, indent=2))
    return bool(differences)


if __name__ == "__main__":
    raise SystemExit(main())
