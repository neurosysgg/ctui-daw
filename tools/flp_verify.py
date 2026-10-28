#!/usr/bin/env python3
"""An FL Studio import checked against FL's own file (session 91).

  tools/flp_verify.py FILE.flp|FL.zip|DIR... [--bin PATH] [--keep DIR] [-v]

FL's file is read here on its own -- its events into channels, mixer
inserts (name, flags, slots: plugin, on, mix), routes and their levels,
patterns' notes, the first arrangement's playlist -- not by
src/import/flp*.c. Each project is then imported (`ctui-daw import --map`:
which track each insert and channel became, which device each slot),
and project.json is held against FL's facts:

  slots   every FL slot holding a plugin is a device, in FL's order; off
          in FL -> bypassed; a mix below 100 % -> a Wet / Dry rack at it
  routes  an insert's track sits in the bus it routes to; every other
          route that sounds is a send into a return, or said in
          import.txt; a route at 0 % keys a sidechain
  inserts its name, muted when FL's insert is off
  channels on their insert's track (or flattened onto it), muted when
          FL's channel is off, named as FL names them
  clips   a channel's clips: one per playlist item that plays it
  trip    project.json saved again (`ctui-daw save`) is the same text

A line per finding, the totals per project; exit 1 if any. DIR: every
.flp and FL zip under it (FL's Backup/ folders left out).
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PATTERN_BASE = 20480
MUTED = 0x2000

# --- FL's file ---------------------------------------------------------------


def flp_bytes(path):
    if path.lower().endswith(".zip"):
        with zipfile.ZipFile(path) as z:
            names = [n for n in z.namelist() if n.lower().endswith(".flp")]
            stem = os.path.splitext(os.path.basename(path))[0].lower()
            names.sort(key=lambda n: os.path.splitext(
                os.path.basename(n))[0].lower() != stem)
            return z.read(names[0]) if names else None
    with open(path, "rb") as f:
        return f.read()


def events(b):
    if b[:4] != b"FLhd":
        raise ValueError("not an FL project")
    p = 8 + struct.unpack("<I", b[4:8])[0]
    if b[p:p + 4] != b"FLdt":
        raise ValueError("no FLdt")
    p += 8
    first172 = True
    while p < len(b):
        i = b[p]
        p += 1
        if i < 64:
            n = 1
        elif i < 128:
            n = 2
        elif i < 192:
            # FL 25.2+: the first 172 three bytes (ctui-wm's notes/flp.md)
            n = 3 if i == 172 and first172 and b[p:p + 3] == b"\x01\x01\x00" \
                else 4
            if i == 172:
                first172 = False
        else:
            n = s = 0
            while True:
                c = b[p]
                p += 1
                n |= (c & 0x7F) << s
                s += 7
                if not c & 0x80:
                    break
        yield i, b[p:p + n]
        p += n


def text(v):
    if len(v) >= 2 and len(v) % 2 == 0 and v[-2:] == b"\0\0" and \
            all(x == 0 for x in v[1:8:2]):
        return v.decode("utf-16le", "replace").rstrip("\0")
    return v.decode("latin1").rstrip("\0")


def wrapper_name(v):
    p, name = 4, None
    while p + 12 <= len(v):
        rid, ln = struct.unpack("<IQ", v[p:p + 12])
        p += 12
        if rid == 54:
            name = text(v[p:p + ln])
        p += ln
    return name


def item_size(v):
    for rs in (88, 80, 60, 32):
        if len(v) % rs == 0 and all(
                struct.unpack("<H", v[k + 4:k + 6])[0] == PATTERN_BASE
                for k in range(0, len(v), rs)):
            return rs
    return 0


def read_fl(b):
    fl = {"channels": [], "inserts": [], "patterns": {}, "items": [],
          "values": {}}
    ch = ins = slot = None
    byn = {}
    pending = {}
    pat = None
    arrangement = 0  # files before arrangements (99) have the one
    for i, v in events(b):
        if i == 64:
            # a number seen again is the same channel (FL 26.1 writes a
            # few early records under channels' numbers)
            num = struct.unpack("<H", v)[0]
            ch = byn.get(num)
            if ch is None:
                ch = byn[num] = {"num": num, "name": None, "type": None,
                                 "enabled": 1, "insert": None,
                                 "insert22": None, "layer": []}
                fl["channels"].append(ch)
            continue
        if i == 65:
            pat = fl["patterns"].setdefault(struct.unpack("<H", v)[0], [])
            continue
        if i == 99:
            arrangement = struct.unpack("<H", v)[0]
            continue
        if i == 225:
            for k in range(0, len(v) - 11, 12):
                _, t, val = struct.unpack("<IIi", v[k:k + 12])
                fl["values"][t] = val
            continue
        if i == 224 and pat is not None:
            rs = 24 if len(v) % 24 == 0 else 20
            for k in range(0, len(v) - rs + 1, rs):
                pos, _, chan, ln = struct.unpack("<IHHI", v[k:k + 12])
                pat.append((pos, chan, ln))
            continue
        if i == 233 and arrangement == 0:
            rs = item_size(v)
            for k in range(0, len(v) - rs + 1, rs) if rs else ():
                r = v[k:k + rs]
                pos, _, item, ln, track = struct.unpack("<IHHII", r[:16])
                flags = struct.unpack("<H", r[18:20])[0]
                start, end = struct.unpack("<II", r[24:32])
                fl["items"].append({"pos": pos, "item": item, "len": ln,
                                    "flags": flags, "start": start,
                                    "end": end})
            continue
        if i in (204, 149, 95):
            pending[i] = v
            continue
        if i == 236:
            ins = {"idx": len(fl["inserts"]),
                   "name": text(pending.get(204, b"")) or None,
                   "flags": struct.unpack("<I", v[4:8])[0] if len(v) >= 8
                   else 0xC, "slots": [], "route": []}
            fl["inserts"].append(ins)
            pending = {}
            slot = {}
            ch = None
            continue
        if ins is not None and ch is None:
            if i == 201:
                slot["plugin"] = text(v)
            elif i == 213 and slot.get("plugin") == "Fruity Wrapper":
                slot["wrapped"] = wrapper_name(v)
            elif i == 203:
                slot["name"] = text(v)
            elif i == 98:
                # FL 26.1 sets bit 8 on some: the low byte's the slot
                slot["index"] = struct.unpack("<H", v)[0] & 0xFF
                if "plugin" in slot:
                    ins["slots"].append(slot)
                slot = {}
            elif i == 235:
                ins["route"] = [k for k, x in enumerate(v) if x]
            continue
        if ch is not None:
            if i == 21:
                ch["type"] = v[0]
            elif i == 0:
                ch["enabled"] = v[0]
            elif i == 203 and ch["name"] is None:
                ch["name"] = text(v)
            elif i == 104:
                ch["insert"] = struct.unpack("<h", v)[0]
            elif i == 22:
                ch["insert22"] = v[0]
            elif i == 94:
                ch["layer"].append(struct.unpack("<H", v[:2])[0])
    for c in fl["channels"]:
        if c["insert"] is None:
            c["insert"] = c["insert22"] if c["insert22"] is not None else 0
    vals = fl["values"]
    for x in fl["inserts"]:
        base = (0x7000 + x["idx"] * 64) << 16
        x["levels"] = {t: vals.get(base | (0x2000 + t), 12800)
                       for t in x["route"]}
        for s in x["slots"]:
            hi = (0x7000 + x["idx"] * 64 + s["index"]) << 16
            s["on"] = vals.get(hi | 0x1F00, 1)
            s["mix"] = vals.get(hi | 0x1F01, 12800)
    return fl


def automated_slots(b, fl):
    """(insert, slot) whose on switch or mix an automation clip on the
    playlist moves (one that isn't placed leaves it as saved)"""
    placed = {it["item"] for it in fl["items"]
              if it["item"] < PATTERN_BASE and not it["flags"] & MUTED}
    out = set()
    for i, v in events(b):
        if i == 227 and len(v) >= 12:
            chan = struct.unpack("<I", v[2:6])[0] & 0xFFFF
            t = struct.unpack("<I", v[8:12])[0]
            hi, lo = t >> 16, t & 0xFFFF
            if hi >> 12 == 7 and lo in (0x1F00, 0x1F01) and chan in placed:
                out.add(((hi & 0xFFF) >> 6, hi & 0x3F))
    return out

# --- ours ------------------------------------------------------------------


def device_at(chain, path):
    d = chain["devices"][path[0]]
    for k in range(1, len(path), 2):
        d = d["chains"][path[k]]["devices"][path[k + 1]]
    return d


def label(fl_slot):
    return fl_slot.get("wrapped") or fl_slot.get("name") or \
        fl_slot.get("plugin") or "?"


def check(src, binary, keep, verbose):
    found = []

    def bad(kind, what):
        found.append((kind, what))

    b = flp_bytes(src)
    if b is None:
        return [("file", "no .flp in it")], {}
    fl = read_fl(b)
    moved = automated_slots(b, fl)
    work = keep or tempfile.mkdtemp(prefix="flp-verify-")
    proj = os.path.join(work, "proj")
    mapf = os.path.join(work, "map.json")
    shutil.rmtree(proj, ignore_errors=True)
    r = subprocess.run([binary, "import", "--map", mapf, src, proj],
                       capture_output=True, text=True, cwd=work)
    if r.returncode != 0:
        return [("import", r.stderr.strip()[-300:])], {}
    with open(os.path.join(proj, "project.json")) as f:
        pj = json.load(f)
    with open(mapf) as f:
        mp = json.load(f)
    try:
        with open(os.path.join(proj, "import.txt")) as f:
            report = f.read()
    except OSError:
        report = ""
    tracks = pj["tracks"]

    def chain_of(ti):
        return pj["master"] if ti == -1 else tracks[ti]["chain"]

    ins_track = {m["insert"]: m for m in mp["inserts"]}
    ch_track = {m["channel"]: m["track"] for m in mp["channels"]}
    fl_ins = {x["idx"]: x for x in fl["inserts"]}

    # --- the slots --------------------------------------------------------
    for x in fl["inserts"]:
        m = ins_track.get(x["idx"])
        if not m or m["track"] is None:
            continue
        chain = chain_of(m["track"])
        where = x["name"] or ("the master" if x["idx"] == 0 else
                              "insert %d" % x["idx"])
        last = -1
        fx_on = x["flags"] & 4
        for s in x["slots"]:
            k = str(s["index"])
            if k not in m["slots"]:
                if s.get("plugin") == "Fruity Wrapper" and not s.get("wrapped"):
                    continue  # an empty wrapper: left out on purpose
                bad("slots", "%s slot %d %s: no device" %
                    (where, s["index"] + 1, label(s)))
                continue
            path = m["slots"][k]
            if path[0] <= last:
                bad("slots", "%s slot %d %s: out of FL's order" %
                    (where, s["index"] + 1, label(s)))
            last = path[0]
            top = chain["devices"][path[0]]
            want_off = not fx_on or (s["on"] == 0 and
                                     (x["idx"], s["index"]) not in moved)
            if top.get("bypass") and not want_off and \
                    label(s).startswith("kHs "):
                pass  # the module's own switch off inside (khs_build.c)
            elif bool(top.get("bypass")) != bool(want_off):
                bad("bypass", "%s slot %d %s: %s in FL, %s here" %
                    (where, s["index"] + 1, label(s),
                     "off" if want_off else "on",
                     "off" if top.get("bypass") else "on"))
            mix = s["mix"] / 12800.0
            automated = (x["idx"], s["index"]) in moved
            if mix < 1 and not automated:
                wet = (top.get("chains") or [{}])[0]
                if top.get("type") != "daw.effect_rack" or len(path) < 3 or \
                        wet.get("name") != "Wet" or \
                        abs(wet.get("volume", 1) - max(mix, 0)) > 1e-4:
                    bad("mix", "%s slot %d %s: at %.0f %% in FL, not here" %
                        (where, s["index"] + 1, label(s), mix * 100))
            elif not automated and len(path) > 1 and \
                    top.get("type") == "daw.effect_rack" and \
                    [c.get("name") for c in top.get("chains", [])] == \
                    ["Wet", "Dry"]:
                bad("mix", "%s slot %d %s: at 100 %% in FL, a dry / wet "
                    "rack here" % (where, s["index"] + 1, label(s)))

    # --- the inserts and their routes ---------------------------------------
    ret_of = {m["insert"]: m["ret"] for m in mp["inserts"]}
    for x in fl["inserts"][1:]:
        m = ins_track.get(x["idx"])
        if not m or m["track"] is None:
            continue
        t = tracks[m["track"]]
        where = x["name"] or "insert %d" % x["idx"]
        if m["flat"] < 0 and x["name"] and t["name"] != x["name"] and \
                m["ret"] < 0:
            bad("names", "%s: named %r here" % (where, t["name"]))
        if not (x["flags"] & 8) and not t["chain"].get("mute"):
            bad("mute", "%s: off in FL, playing here" % where)
        sounding = [r for r in x["route"] if r != x["idx"] and
                    r < len(fl["inserts"]) and x["levels"].get(r, 12800) != 0]
        if m["ret"] >= 0:
            continue
        parent_ins = None
        for r in sounding:
            pm = ins_track.get(r)
            if r == 0 and t.get("parent", -1) == -1:
                parent_ins = 0
            elif pm and pm["track"] is not None and pm["ret"] < 0 and \
                    t.get("parent") == pm["track"]:
                parent_ins = r
        if sounding and parent_ins is None:
            bad("routes", "%s: in %s here; FL routes it to %s" %
                (where,
                 tracks[t["parent"]]["name"] if t.get("parent", -1) >= 0
                 else "the master",
                 ", ".join(fl_ins[r]["name"] or "insert %d" % r if r else
                           "the master" for r in sounding)))
        sends = t["chain"].get("send") or t["chain"].get("sends") or []
        for r in sounding:
            if r == parent_ins:
                continue
            if ret_of.get(r, -1) >= 0:
                k = ret_of[r]
                if k >= len(sends) or not sends[k]:
                    bad("routes", "%s: its send to %s missing" %
                        (where, fl_ins[r]["name"] or "insert %d" % r))
                continue
            to = fl_ins[r]["name"] or ("the master" if r == 0 else
                                       "insert %d" % r)
            pm = ins_track.get(r)
            into = chain_of(-1) if r == 0 else \
                chain_of(pm["track"]) if pm and pm["track"] is not None \
                else {"devices": []}
            if not any(dv.get("type") == "daw.receive" and
                       any(x.get("track") == t["id"]
                           for x in dv.get("inputs", []))
                       for dv in into["devices"]):
                bad("routes", "%s: its route to %s isn't here" % (where, to))
        for r in x["route"]:
            if r != x["idx"] and x["levels"].get(r, 12800) == 0:
                pm = ins_track.get(r)
                if not pm or pm["track"] is None:
                    continue
                keyed = json.dumps(chain_of(pm["track"])).count(
                    '"track": %d' % t["id"])
                if not keyed and "a target with no effect taking one" \
                        not in report:
                    bad("sidechain", "%s: keys %s in FL, nothing here" %
                        (where, fl_ins[r]["name"] or "insert %d" % r))

    # --- the channels -------------------------------------------------------
    layered = {k for c in fl["channels"] for k in c["layer"]}
    clips_of = {}
    for it in fl["items"]:
        if it["item"] > PATTERN_BASE:
            notes = fl["patterns"].get(it["item"] - PATTERN_BASE, [])
            lo = 0 if it["start"] == 0xFFFFFFFF else it["start"]
            hi = lo + it["len"]
            for c in {n[1] for n in notes if lo <= n[0] < hi}:
                clips_of.setdefault(c, []).append(it)
        else:
            clips_of.setdefault(it["item"], []).append(it)
    for c in fl["channels"]:
        if c["type"] in (None, 3, 5):  # never typed, a layer, automation
            continue
        ti = ch_track.get(c["num"])
        items = clips_of.get(c["num"], [])
        if ti is None:
            if c["type"] != 4 or any(not it["flags"] & MUTED for it in items):
                bad("channels", "channel %d %s: no track" %
                    (c["num"], c["name"]))
            continue
        t = tracks[ti]
        where = c["name"] or "channel %d" % c["num"]
        if c["name"] and t["name"] != c["name"]:
            bad("names", "channel %r: named %r here" % (c["name"], t["name"]))
        if not c["enabled"] and not t["chain"].get("mute"):
            bad("mute", "%s: off in FL, playing here" % where)
        ins = c["insert"] if 0 <= c["insert"] < len(fl["inserts"]) else 0
        m = ins_track.get(ins)
        if m and m["track"] is not None and ins:
            if m["flat"] >= 0:
                ok = m["track"] == ti
            else:
                ok = t.get("parent") == m["track"]
            if not ok:
                bad("routes", "%s: on insert %s in FL, not in it here" %
                    (where, fl_ins[ins]["name"] or ins))
        if c["num"] in layered:
            continue
        # at least a clip per item that has its notes (more: the step
        # sequencer's patterns, which aren't read here)
        want = len(items)
        playing = sum(1 for it in items if not it["flags"] & MUTED)
        have = len(t.get("clips", []))
        if have < want:
            kind = "muted" if have >= playing else "clips"
            bad(kind, "%s: %d clips in FL (%d muted), %d here" %
                (where, want, want - playing, have))

    # --- the round trip ------------------------------------------------------
    again = os.path.join(work, "again")
    shutil.rmtree(again, ignore_errors=True)
    r = subprocess.run([binary, "save", proj, again], capture_output=True,
                       text=True, cwd=work)
    if r.returncode != 0:
        bad("trip", "not saved again: " + r.stderr.strip()[-200:])
    else:
        with open(os.path.join(proj, "project.json")) as f:
            a = f.read()
        with open(os.path.join(again, "project.json")) as f:
            z = f.read()
        if a != z:
            al, zl = a.splitlines(), z.splitlines()
            n = next((i for i, (p, q) in enumerate(zip(al, zl, strict=False)) if p != q),
                     min(len(al), len(zl)))
            bad("trip", "saved again differs from line %d: %r / %r" %
                (n + 1, al[n][:80] if n < len(al) else "",
                 zl[n][:80] if n < len(zl) else ""))
    if not keep:
        shutil.rmtree(work, ignore_errors=True)
    counts = {}
    for k, _ in found:
        counts[k] = counts.get(k, 0) + 1
    return found, counts


def sources(paths):
    for p in paths:
        if os.path.isdir(p):
            for d, dirs, files in os.walk(p):
                dirs[:] = sorted(x for x in dirs if x.lower() != "backup")
                for f in sorted(files):
                    full = os.path.join(d, f)
                    low = f.lower()
                    if low.endswith(".flp"):
                        yield full
                    elif low.endswith(".zip") and os.path.getsize(full):
                        try:
                            with zipfile.ZipFile(full) as z:
                                if any(n.lower().endswith(".flp")
                                       for n in z.namelist()):
                                    yield full
                        except zipfile.BadZipFile:
                            pass
        else:
            yield p


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="+")
    ap.add_argument("--bin", default=os.path.join(ROOT, "ctui-daw"))
    ap.add_argument("--keep", help="a folder to keep the imports in")
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--only", help="kinds to show, comma-separated")
    a = ap.parse_args()
    only = set(a.only.split(",")) if a.only else None
    total, worst = {}, 0
    for src in sources(a.paths):
        keep = None
        if a.keep:
            keep = os.path.join(os.path.abspath(a.keep), os.path.basename(src))
            os.makedirs(keep, exist_ok=True)
        try:
            found, counts = check(src, os.path.abspath(a.bin), keep, a.verbose)
        except (ValueError, struct.error, IndexError, KeyError) as e:
            found, counts = [("read", repr(e))], {"read": 1}
        shown = [f for f in found if not only or f[0] in only]
        print("%s: %s" % (os.path.basename(src),
                          ", ".join("%d %s" % (v, k) for k, v in
                                    sorted(counts.items())) or "clean"))
        for kind, what in shown:
            print("  %-9s %s" % (kind, what))
        for k, v in counts.items():
            total[k] = total.get(k, 0) + v
        worst += sum(v for k, v in counts.items() if k != "lost")
    print("total: %s" % (", ".join("%d %s" % (v, k) for k, v in
                                   sorted(total.items())) or "clean"))
    return 1 if worst else 0


if __name__ == "__main__":
    sys.exit(main())
