#!/usr/bin/env python3
"""The item spawner's previews from psp2i.wiki: picture sheets and their entries in item_icons.json.

    python3 tools/item_previews.py                       # from "Asset Reference/psp2i_archive"
    python3 tools/item_previews.py --archive DIR

Reads every page folder of the wiki pull (Asset Reference/psp2i_extractor.py: <page>/psp2i_data.json
and <page>/images/) and packs the pictures into one sheet per item type, so the admin panel loads
only the category it shows: server/config/item_previews_<type>.jpg (01 weapons, 09 clothes, 0A
parts...; cells of SHEETS[type], or --cell, the picture fitted on black, as the wiki's renders are).
It adds to server/config/item_icons.json:

    "previews": {"source": "psp2i.wiki", "sheets": {"01": {"file": ..., "cell": [w, h], "cols": n}, ...}}
    items[code].p = [[cell, sex], ...]     in the sheet of the code's type; sex "m", "f" or "", male first

Entries the guidebook gave (i, jp, rarity, lv: the rare weapons) are kept; the admin panel shows the
wiki's picture where there is one and the guidebook's thumbnail otherwise. A code that had previews
before gets its list rebuilt, and sheets no longer needed are deleted, so running it again after a
bigger pull is safe.

A picture's sex comes from its file name ("(female_clothes)", "(male_parts)"), else from the
heading it was under ("List of female clothes"). A wiki set ("Braves Set") gives its picture to
every piece the extractor matched it to.
"""
import argparse
import json
import os
import re
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_ARCHIVE = os.path.join(ROOT, "Asset Reference", "psp2i_archive")
CONFIG = os.path.join(ROOT, "server", "config")
# cell size and columns per item type (the wiki's renders are 320x240); others: DEFAULT_SHEET
SHEETS = {"01": ((200, 150), 20)}
DEFAULT_SHEET = ((240, 180), 16)


def sex_of(fname, section):
  f = fname.casefold()
  if "(female" in f:
    return "f"
  if "(male" in f:
    return "m"
  s = section.casefold()
  return "f" if "female" in s else "m" if re.search(r"\bmale\b", s) else ""


def main():
  ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
  ap.add_argument("--archive", default=DEFAULT_ARCHIVE, help="the wiki pull (psp2i_extractor.py's psp2i_archive)")
  ap.add_argument("--config", default=CONFIG, help="where item_icons.json and the sheet go")
  ap.add_argument("--cell", default="", help="every sheet's cell, WxH (default: SHEETS / DEFAULT_SHEET)")
  ap.add_argument("--quality", type=int, default=85)
  a = ap.parse_args()
  forced = tuple(int(v) for v in a.cell.lower().split("x")) if a.cell else None

  # every (code, picture file, sex) the pull matched, pictures in a stable order
  files, by_code = [], {}
  for page in sorted(os.listdir(a.archive)):
    data = os.path.join(a.archive, page, "psp2i_data.json")
    if not os.path.isfile(data):
      continue
    for item in json.load(open(data, encoding="utf-8")):
      for pic in item.get("pictures", []):
        if not pic.get("local"):
          continue
        path = os.path.join(a.archive, page, pic["local"])
        if not os.path.isfile(path):
          continue
        if path not in files:
          files.append(path)
        sex = sex_of(pic["file"], item.get("section", ""))
        for code in item.get("item_codes", []):
          lst = by_code.setdefault(code, [])
          if (path, sex) not in lst:
            lst.append((path, sex))
  if not files:
    sys.exit(f"no pictures in {a.archive}: run Asset Reference/psp2i_extractor.py first")

  # one sheet per item type: the pictures its codes use, in the pull's order
  by_type = {}
  for code, lst in by_code.items():
    for path, _ in lst:
      paths = by_type.setdefault(code[:2], [])
      if path not in paths:
        paths.append(path)
  for t in by_type:
    by_type[t].sort(key=files.index)
  sheets, cell_of = {}, {}
  for t, paths in sorted(by_type.items()):
    (cw, ch), cols = SHEETS.get(t, DEFAULT_SHEET)
    if forced:
      cw, ch = forced
    rows = (len(paths) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cw, rows * ch), (0, 0, 0))
    for k, path in enumerate(paths):
      im = Image.open(path).convert("RGB")
      im.thumbnail((cw, ch), Image.LANCZOS)
      x, y = (k % cols) * cw, (k // cols) * ch
      sheet.paste(im, (x + (cw - im.width) // 2, y + (ch - im.height) // 2))
      cell_of[(t, path)] = k
    name = f"item_previews_{t}.jpg"
    sheet.save(os.path.join(a.config, name), quality=a.quality, optimize=True)
    sheets[t] = {"file": name, "cell": [cw, ch], "cols": cols}
    print(f"{name}: {len(paths)} pictures, {sheet.width}x{sheet.height}, "
          f"{os.path.getsize(os.path.join(a.config, name)) // 1024} KB")
  for old in os.listdir(a.config):                # sheets of an earlier run no longer needed
    if old.startswith("item_previews") and old.endswith(".jpg") and old not in {v["file"] for v in sheets.values()}:
      os.remove(os.path.join(a.config, old))
      print(f"{old}: removed (no longer used)")

  # item_icons.json: the guidebook's entries kept, previews added
  icons_path = os.path.join(a.config, "item_icons.json")
  icons = json.load(open(icons_path, encoding="utf-8")) if os.path.exists(icons_path) else {"items": {}}
  items = icons.setdefault("items", {})
  for code in list(items):
    items[code].pop("p", None)
    if not items[code]:
      del items[code]
  order = {"m": 0, "f": 1, "": 2}
  for code, lst in by_code.items():
    t = code[:2]
    lst = sorted(lst, key=lambda ps: (order[ps[1]], cell_of[(t, ps[0])]))
    items.setdefault(code, {})["p"] = [[cell_of[(t, p)], s] for p, s in lst]
  icons["previews"] = {"source": "psp2i.wiki", "sheets": sheets}
  with open(icons_path, "w", encoding="utf-8") as f:
    json.dump(icons, f, ensure_ascii=False, separators=(",", ":"))

  kinds = {}
  for code in by_code:
    kinds[code[:2]] = kinds.get(code[:2], 0) + 1
  print(f"{icons_path}: previews for {len(by_code)} codes ({', '.join(f'{k}: {n}' for k, n in sorted(kinds.items()))})")


if __name__ == "__main__":
  main()
