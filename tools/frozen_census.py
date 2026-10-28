#!/usr/bin/env python3
"""What stands between an imported FL project's consolidated parts and
their live chains (ctui-wm's notes/render-tests.md "Frozen tracks").

  tools/frozen_census.py PROJECT_DIR...

FL's Consolidate leaves the MIDI it rendered muted beside the render
(flp.md, the mute bit). For each track with muted MIDI clips: its
instrument and every placeholder (daw.missing*) on the way its audio
goes -- its chain, racks inside it, the groups above it to the master --
counted by plugin name; then the same summed over the project.
"""
import collections
import json
import os
import sys


def placeholders(chain, out):
    """the placeholders in a chain's devices, racks' chains too"""
    for d in chain.get("devices", []):
        t = d.get("type", "")
        if t.startswith("daw.missing"):
            pl = d.get("plugin")
            name = pl.get("name") if isinstance(pl, dict) else d.get("name")
            out.append((name or "?", d.get("bypass", False),
                        t == "daw.missing_instrument"))
        for c in d.get("chains", []) + d.get("returns", []):
            placeholders(c, out)


def census(path):
    p = json.load(open(os.path.join(path, "project.json")))
    tracks = p["tracks"]
    total = collections.Counter()
    rows = []
    for t in tracks:
        clips = t.get("clips", [])
        muted = [c for c in clips if c.get("muted") and "notes" in c]
        if not muted:
            continue
        found, way, at = [], [], t
        while at is not None and len(way) <= len(tracks):
            way.append(at["name"])
            placeholders(at.get("chain", {}), found)
            k = at.get("parent", -1)
            at = tracks[k] if 0 <= k < len(tracks) else None
        heard = [(n, inst and k == 0) for k, (n, off, inst) in
                 enumerate(found) if not off]
        rows.append((t["name"], len(muted), len(clips), way, heard))
        total.update(n for n, _ in heard)
    print(f"== {os.path.basename(os.path.normpath(path))}: "
          f"{len(rows)} tracks with consolidated (muted) MIDI")
    for name, m, n, way, heard in rows:
        inst = [x for x, i in heard if i]
        fx = collections.Counter(x for x, i in heard if not i)
        print(f"  {name[:34]:34} {m:3}/{n:<3} "
              f"{'instrument ' + inst[0] if inst else 'instrument ours':28} "
              f"| {', '.join(f'{k} x{v}' if v > 1 else k for k, v in fx.items()) or '-'}"
              f"   via {' > '.join(way[1:]) or '-'}")
    print("  placeholders on those ways:", dict(total.most_common()))


for a in sys.argv[1:]:
    census(a)
