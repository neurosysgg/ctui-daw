#!/usr/bin/env python3
"""The parameter tables in docs/devices.md, from the device table itself.

  tools/gen_devices.py [--check] [--build DIR]

A small C program (below) is linked with the engine's objects (`make` first)
and prints every built-in type as JSON: this script only lays that out. The
page's prose is by hand; a table goes between `<!-- params ID -->` and
`<!-- /params -->`, and everything between those two lines is replaced. It
fails on a device with no table, or a table of a device that's gone, so a new
device can't stay out of the page. --check writes nothing, and exits 1 if the
page is stale.
"""
import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TARGET = ROOT / "docs/devices.md"
INTERNAL = re.compile(r"^(utrk\.|daw\.missing)")
# the same table as another's: said in the prose, checked here
SAME = {"daw.drum_rack": "daw.instrument_rack", "daw.midi_rack": "daw.instrument_rack"}

DUMP = r"""
#include <stdio.h>
#include "engine/device.h"

static void str(const char *s) {
  putchar('"');
  for (; s && *s; s++) {
    if (*s == '"' || *s == '\\') {
      putchar('\\');
    }
    putchar(*s);
  }
  putchar('"');
}

int main(void) {
  putchar('[');
  for (size_t i = 0; daw_device_type_at(i); i++) {
    const DAW_DEVICE_TYPE *t = daw_device_type_at(i);
    printf("%s{\"id\":", i ? "," : "");
    str(t->id);
    printf(",\"name\":");
    str(t->name);
    printf(",\"groups\":[");
    for (uint32_t k = 0; k < t->n_groups; k++) {
      printf("%s", k ? "," : "");
      str(t->groups[k]);
    }
    printf("],\"params\":[");
    for (uint32_t k = 0; k < t->n_params; k++) {
      const DAW_PARAM_INFO *p = &t->params[k];
      printf("%s{\"id\":%u,\"name\":", k ? "," : "", p->id);
      str(p->name);
      printf(",\"unit\":");
      str(p->unit);
      printf(",\"min\":%.9g,\"max\":%.9g,\"def\":%.9g", p->min, p->max, p->def);
      printf(",\"scale\":%d,\"flags\":%u,\"group\":%u,\"labels\":[", p->scale,
             p->flags, p->group);
      for (int l = 0; p->labels && p->scale == DAW_SCALE_LIST &&
                      l <= (int)(p->max - p->min); l++) {
        printf("%s", l ? "," : "");
        str(p->labels[l]);
      }
      printf("]}");
    }
    printf("]}");
  }
  printf("]\n");
  return 0;
}
"""

LOG, INT, TOGGLE, LIST = 1, 2, 3, 4
# a drawn shape's points and an operator's partials: data, not knobs
POINT = re.compile(r"(^| )p\d+( \+ \d+)? (x|y|curve)$|(^| )points$|partial")
AUTOMATE, HIDDEN, REBUILD = 1, 2, 8

# parameters that repeat: what's the same across a band, a voice, ...
COLLAPSE = [
    (r"^band(\d+) ", "bandN "),
    (r"^mod ?(\d+) ", "modN "),
    (r"^macro (\d+)$", "macro N"),
    (r"^split (\d+)$", "split N"),
    (r"^width (\d+)$", "width N"),
    (r"^shift (\d+)$", "shift N"),
    (r"^velocity (\d+)$", "velocity N"),
    (r"^lfo(\d+) ", "lfoN "),
    (r"^formant(\d+) ", "formantN "),
]
COLLAPSE_BY_TYPE = {
    "daw.fm": [(r"^[abcd] ", "OP "), (r"^mod(\d+) ", "modN ")],
    "daw.graphiceq": [(r"^([ab]) [\d.]+k?$", r"\1 BAND")],
    "daw.multiband": [(r" (low|mid|high)$", " BAND")],
}


def dump(build):
    """Every built-in type, from the engine's objects in build/obj."""
    obj = ROOT / build / "obj"
    objects = [
        str(p) for top in ("src/engine", "udsp") for p in (obj / top).rglob("*.o")
    ]
    if not objects:
        sys.exit(f"no objects in {build}/obj: run make first")
    # the engine's calls outside itself: the platform layer's threads
    objects += [str(obj / "src/os" / f) for f in ("os_posix.o", "os.o")]
    # and its undo, ctui's
    objects.append(str(obj / "ctui/undo/undo.o"))
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "dump.c"
        source.write_text(DUMP, encoding="utf-8")
        binary = str(Path(tmp) / "dump")
        cmd = ["cc", "-std=c11", "-I" + str(ROOT / "src"), str(source)]
        subprocess.run(cmd + objects + ["-lm", "-pthread", "-o", binary], check=True)
        return json.loads(subprocess.check_output([binary]))


def number(x):
    """A value as it reads: no float noise."""
    return f"{x:.6g}"


def value(p, x):
    """A value in a parameter's own terms."""
    if p["scale"] == TOGGLE:
        return "on" if x >= 0.5 else "off"
    if p["scale"] == LIST and p["labels"]:
        return p["labels"][int(x - p["min"])]
    return number(x) + (" " + p["unit"] if p["unit"] else "")


def span(p):
    """Its range."""
    if p["scale"] == TOGGLE:
        return "off, on"
    if p["scale"] == LIST and p["labels"]:
        return ", ".join(p["labels"])
    unit = " " + p["unit"] if p["unit"] else ""
    log = " (log)" if p["scale"] == LOG else ""
    whole = " (whole)" if p["scale"] == INT else ""
    return f"{number(p['min'])} .. {number(p['max'])}{unit}{log}{whole}"


def rows_of(t):
    """The shown parameters, those that repeat as one row each."""
    rules = COLLAPSE_BY_TYPE.get(t["id"], COLLAPSE)
    rows, by_key = [], {}
    for p in t["params"]:
        if p["flags"] & HIDDEN or POINT.search(p["name"]):
            continue
        name = p["name"]
        for pattern, plain in rules:
            name = re.sub(pattern, plain, name, count=1)
        key = (name, span(p), p["flags"], p["group"] if name == p["name"] else -1)
        if key in by_key:
            by_key[key]["all"].append(p)
        else:
            by_key[key] = {"name": name, "first": p, "all": [p]}
            rows.append(by_key[key])
    return rows


def ids(row):
    """The id, or the ids of a row that stands for several."""
    all_ids = [p["id"] for p in row["all"]]
    if len(all_ids) == 1:
        return str(all_ids[0])
    steps = {b - a for a, b in zip(all_ids, all_ids[1:], strict=False)}
    if len(steps) == 1:
        return f"{all_ids[0]} .. {all_ids[-1]} (+{steps.pop()})"
    return ", ".join(str(i) for i in all_ids)


def default(row):
    """The default, or each one's where they differ."""
    p = row["first"]
    shown = [value(p, q["def"]) for q in row["all"]]
    return shown[0] if len(set(shown)) == 1 else ", ".join(shown)


def cell(text):
    """Text for a table's cell."""
    return text.replace("|", "\\|")


def group(t, row):
    """The panel's section(s) a row is in."""
    names = [t["groups"][p["group"]] for p in row["all"] if p["group"] < len(t["groups"])]
    names = list(dict.fromkeys(names))
    return f"{names[0]} .. {names[-1]}" if len(names) > 3 else ", ".join(names)


def table(t):
    """A type's table and what it leaves out."""
    grouped = bool(t["groups"])
    head = ["ID", "Parameter", "Range", "Default", "Automated"]
    if grouped:
        head.insert(0, "Group")
    out = ["| " + " | ".join(head) + " |", "|" + " --- |" * len(head)]
    for row in rows_of(t):
        p = row["first"]
        moved = "yes" if p["flags"] & AUTOMATE else "no"
        moved = "no, rebuilds" if p["flags"] & REBUILD else moved
        cells = [ids(row), row["name"], span(p), default(row), moved]
        if grouped:
            cells.insert(0, group(t, row))
        out.append("| " + " | ".join(cell(c) for c in cells) + " |")
    hidden = [p["name"] for p in t["params"] if p["flags"] & HIDDEN]
    drawn = sum(1 for p in t["params"] if POINT.search(p["name"]))
    notes = []
    if hidden:
        notes.append("Not on the panel, and not saved: " + ", ".join(hidden) + ".")
    if drawn:
        notes.append(f"{drawn} more hold drawn points or partials, set in an editor.")
    if notes:
        out += ["", " ".join(notes)]
    return out


def fill(page, types):
    """The page with its tables replaced."""
    by_id = {t["id"]: t for t in types}
    used = set()

    def replace(m):
        if m.group(1) not in by_id:
            sys.exit(f"docs/devices.md: {m.group(1)} isn't a device")
        used.add(m.group(1))
        body = "\n".join(table(by_id[m.group(1)]))
        return f"<!-- params {m.group(1)} -->\n{body}\n<!-- /params -->"

    text = re.sub(
        r"<!-- params (\S+) -->\n.*?<!-- /params -->", replace, page, flags=re.S
    )
    for t in types:
        same = SAME.get(t["id"])
        if same and table(t) != table(by_id[same]):
            sys.exit(f"{t['id']} no longer has {same}'s parameters")
        if not INTERNAL.match(t["id"]) and t["id"] not in used and not same:
            sys.exit(f"docs/devices.md: no table for {t['id']}")
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--build", default="build", help="the build's folder")
    args = parser.parse_args()
    page = TARGET.read_text(encoding="utf-8")
    text = fill(page, dump(args.build))
    if not args.check:
        TARGET.write_text(text, encoding="utf-8")
    elif text != page:
        sys.exit("docs/devices.md is stale: run tools/gen_devices.py")


if __name__ == "__main__":
    main()
