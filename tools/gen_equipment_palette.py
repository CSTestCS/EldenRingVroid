#!/usr/bin/env python3
"""Generate runtime/data/equipment_palette.json: armor param id -> material family + main color.

Slot-bound avatar clothing inherits these from whatever is equipped. Two sources, combined:

1. --params <csv>   EquipParamProtector exported as CSV (Smithbox / DSMapStudio "Export CSV"), giving
                    ids, names (via --names) and which ids are the "bare"/unarmored placeholders.
2. --textures <dir> Unpacked armor parts (WitchyBND/UXM): <dir>/<partname>/**.dds|png albedo textures.
                    The main color is the dominant non-dark color of the albedo; the material family
                    comes from the part's material names and texture names.

Without textures, the family and color are guessed from the item name, which is good enough to make
"Iron Helmet" metal-grey and "Blue Cloth Cowl" blue cloth.

    python tools/gen_equipment_palette.py --params EquipParamProtector.csv --names ProtectorName.txt \
        [--textures unpacked/parts] --out runtime/data/equipment_palette.json
"""
from __future__ import annotations

import argparse
import colorsys
import csv
import json
import re
import sys
from pathlib import Path

FAMILY_WORDS = [
    ("chainmail", ["chain", "mail", "ringed", "scale armor", "lamellar"]),
    ("metal", ["iron", "steel", "plate", "knight", "armor", "helm", "greaves", "gauntlets", "gold", "silver", "bronze", "crucible", "cuirass", "mask", "crown"]),
    ("leather", ["leather", "hide", "boots", "gloves", "belt", "bandit", "vagabond"]),
    ("fur", ["fur", "beast", "pelt", "wolf", "bear"]),
    ("wood", ["wood", "bark", "branch"]),
    ("cloth", ["robe", "cloth", "hood", "cowl", "dress", "trousers", "skirt", "cape", "cloak", "garb", "attire", "wrap", "shirt", "tunic", "veil", "scarf"]),
]
COLOR_WORDS = {
    "black": "#26262b", "white": "#d8d6cf", "blue": "#2f4f8f", "azure": "#3f6fb0", "red": "#8f2a24", "crimson": "#7d1a1f",
    "scarlet": "#9e2b25", "gold": "#b59a5a", "golden": "#b59a5a", "silver": "#a7abb2", "iron": "#6f737a", "steel": "#7d8189",
    "bronze": "#8c6a3c", "green": "#3f5f3a", "brown": "#5b4130", "grey": "#77777a", "gray": "#77777a", "purple": "#4b2f63",
    "rotten": "#6b5a2a", "raging": "#7d2f1f", "frenzied": "#b89a2a", "night": "#1f2230", "snow": "#cfd6de", "lion": "#8a6a3a",
}
FAMILY_COLORS = {"metal": "#7d8189", "chainmail": "#6f737a", "leather": "#5b4130", "fur": "#6a5a48", "wood": "#5f4a33", "cloth": "#5b5650"}


def family_from_text(text: str) -> str | None:
    t = text.lower()
    for fam, words in FAMILY_WORDS:
        if any(w in t for w in words):
            return fam
    return None


def color_from_name(name: str, family: str) -> str:
    t = name.lower()
    for w, c in COLOR_WORDS.items():
        if re.search(rf"\b{w}\b", t):
            return c
    return FAMILY_COLORS.get(family, "#808080")


def dominant_color(path: Path) -> str | None:
    try:
        from PIL import Image
        import numpy as np
    except ImportError:
        return None
    try:
        im = Image.open(path).convert("RGB").resize((64, 64))
    except Exception:
        return None
    a = np.asarray(im).reshape(-1, 3).astype(np.float32) / 255.0
    # ignore near-black (AO/cavities) and near-white specks, then take the saturation-weighted median hue cluster
    v = a.max(axis=1)
    keep = (v > 0.12) & (v < 0.97)
    if keep.sum() < 32:
        keep = v > 0.02
    a = a[keep]
    hsv = np.array([colorsys.rgb_to_hsv(*p) for p in a])
    bins = np.floor(hsv[:, 0] * 12).astype(int) % 12
    weights = 0.15 + hsv[:, 1]
    best = np.bincount(bins, weights=weights, minlength=12).argmax()
    sel = a[bins == best] if hsv[:, 1].mean() > 0.12 else a  # grey items: plain median
    r, g, b = np.median(sel, axis=0)
    return "#{:02x}{:02x}{:02x}".format(int(r * 255), int(g * 255), int(b * 255))


def load_names(path: Path | None) -> dict[int, str]:
    if not path:
        return {}
    names = {}
    for line in path.read_text(encoding="utf-8-sig").splitlines():
        m = re.match(r"\s*(\d+)\s*[\t,:=]\s*(.+)", line)
        if m and m.group(2).strip() not in ("", "%null%"):
            names[int(m.group(1))] = m.group(2).strip()
    return names


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--params", type=Path, required=True, help="EquipParamProtector CSV (needs an ID column)")
    ap.add_argument("--names", type=Path, help="id<TAB>name text export of ProtectorName")
    ap.add_argument("--textures", type=Path, help="folder of unpacked armor parts")
    ap.add_argument("--bare", default="", help="comma-separated ids the game uses for empty slots (if not named 'bare'/'naked')")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args(argv)

    names = load_names(args.names)
    bare_ids = {int(x) for x in args.bare.split(",") if x.strip()}
    items, bare = {}, []
    with args.params.open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        print("error: empty CSV", file=sys.stderr)
        return 1
    id_col = next((c for c in rows[0] if c.strip().lower() in ("id", "row id", "rowid")), None)
    name_col = next((c for c in rows[0] if c.strip().lower() in ("name", "row name", "rowname")), None)
    part_col = next((c for c in rows[0] if "equipmodelid" in c.lower().replace(" ", "")), None)
    if not id_col:
        print("error: no ID column in the CSV", file=sys.stderr)
        return 1
    for row in rows:
        try:
            pid = int(row[id_col])
        except ValueError:
            continue
        name = names.get(pid) or (row.get(name_col) or "").strip()
        if pid in bare_ids or re.search(r"\b(bare|unarmed|naked)\b", name.lower()):
            bare.append(pid)
            continue
        if not name:  # unused/dummy rows
            continue
        family = family_from_text(name) or "cloth"
        color = None
        if args.textures and part_col and row.get(part_col):
            model = int(float(row[part_col]))
            for part_dir in args.textures.glob(f"*_{model:04d}*"):
                mats = " ".join(p.stem for p in part_dir.rglob("*") if p.suffix.lower() in (".dds", ".png", ".matbin", ".mtd"))
                family = family_from_text(mats) or family
                albedo = next((p for p in sorted(part_dir.rglob("*")) if re.search(r"_a\.(dds|png)$", p.name.lower())), None)
                color = dominant_color(albedo) if albedo else None
                break
        items[str(pid)] = {"name": name, "class": family, "color": color or color_from_name(name, family)}

    doc = {
        "_note": "Generated by tools/gen_equipment_palette.py. Ids not listed fall back to their family (id - id % 100), then to 'default'.",
        "default": {"class": "cloth", "color": "#77736b"},
        "bare": sorted(bare),
        "items": items,
    }
    args.out.write_text(json.dumps(doc, indent=1, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {args.out}: {len(items)} items, {len(bare)} bare ids")
    return 0


if __name__ == "__main__":
    sys.exit(main())
