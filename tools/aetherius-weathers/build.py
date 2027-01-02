#!/usr/bin/env python3
"""Builds Aetherius - Weathers.esp from the game's own masters: every vanilla weather gets the Aetherius look,
and every exterior weather region gets its climate's weather table. Physical Sky presets keep applying because the
vanilla weather forms are overridden, not replaced."""
import argparse, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import plugin, regions, tuning

CANDIDATE_MASTERS = ("Skyrim.esm", "Update.esm", "Dragonborn.esm")


def load(master):
    weathers, region_records = {}, []
    for r in plugin.read_records(master, {"WTHR", "REGN"}):
        (weathers.__setitem__(r.form_id, r) if r.tag == "WTHR" else region_records.append(r))
    return weathers, region_records


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--data", required=True, help="Skyrim Data folder holding Skyrim.esm (and Dragonborn.esm for Solstheim)")
    ap.add_argument("--out", default="Aetherius - Weathers.esp")
    ap.add_argument("--report", action="store_true", help="list every region and the climate it was given")
    args = ap.parse_args()
    data = Path(args.data)
    if not (data / "Skyrim.esm").exists():
        sys.exit(f"Skyrim.esm not found in {data}")
    masters = []
    for m in CANDIDATE_MASTERS:
        path = data / m
        if not path.exists():
            continue
        # Records are copied whole, so their form IDs stay valid only where the file's own masters line up with ours.
        if plugin.read_masters(path) != masters:
            print(f"skipping {m}: its masters do not match {masters}")
            continue
        masters.append(m)
    weathers, region_map = {}, {}
    for m in masters:
        w, r = load(data / m)
        weathers.update(w)
        region_map.update((rec.form_id, rec) for rec in r)
    region_records = list(region_map.values())
    tuned = [tuning.tune_weather(w) for w in weathers.values() if regions.weather_kind(w.edid)]
    rebuilt = []
    for r in region_records:
        climate = regions.rebuild_region(r, weathers)
        if climate:
            rebuilt.append(r)
        if args.report:
            print(f"{r.edid or hex(r.form_id):40} {climate or '(unchanged)'}")
    size = plugin.write_plugin(args.out, masters, [("WTHR", tuned), ("REGN", rebuilt)], "TylorMiranda",
                               "Mundus Creations, Aetherius: weathers built around Physical Sky.")
    print(f"wrote {args.out}: {len(tuned)} weathers, {len(rebuilt)} regions, {size} bytes")


if __name__ == "__main__":
    main()
