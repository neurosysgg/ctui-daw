#!/usr/bin/env python3
"""What a collection of FL Studio projects holds (fl1: ctui-wm's
notes/flp.md "The corpus").

  tools/flp_census.py DIR... [--check BIN]

Walks the folders for .flp files and FL's zipped packages (the .flp
inside), reads each one's events as src/import/flp/flp.c does (FL 25.2's
three-byte event 172 included) and counts: FL's versions, ticks a beat,
the playlist items' sizes, files with a tempo, channels by kind, FL's own
plugins and the wrapped VST2s / VST3s by name. --check BIN runs BIN (the
fuzz harness, `make FUZZ=1 build-fuzz/bin/fuzz-flp`: the import under
ASan + UBSan) on every .flp once, a scratch copy at a time, and names
those it fails on.
"""
import argparse
import collections
import os
import struct
import subprocess
import sys
import tempfile
import zipfile

KINDS = {0: "sampler", 1: "kind 1", 2: "plugin", 3: "layer", 4: "audio clip",
         5: "automation"}


def flps(roots):
    """(name, bytes) of every .flp under roots, zipped ones too"""
    for root in roots:
        for d, _, files in os.walk(root):
            for f in sorted(files):
                path = os.path.join(d, f)
                low = f.lower()
                if low.endswith(".flp"):
                    with open(path, "rb") as fh:
                        yield path, fh.read()
                elif low.endswith(".zip"):
                    try:
                        with zipfile.ZipFile(path) as z:
                            for n in z.namelist():
                                if n.lower().endswith(".flp"):
                                    yield path + ":" + n, z.read(n)
                    except (zipfile.BadZipFile, OSError):
                        continue


def events(b):
    """the header's PPQ and the events (id, bytes); None if not one"""
    if len(b) < 14 or b[:4] != b"FLhd":
        return None
    ppq = struct.unpack_from("<H", b, 12)[0]
    p = 8 + struct.unpack_from("<I", b, 4)[0]
    while p + 8 <= len(b) and b[p:p + 4] != b"FLdt":
        p += 8 + struct.unpack_from("<I", b, p + 4)[0]
    if p + 8 > len(b):
        return None
    end = min(len(b), p + 8 + struct.unpack_from("<I", b, p + 4)[0])
    p += 8
    out = []
    while p < end:
        i = b[p]
        p += 1
        if i < 64:
            n = 1
        elif i < 128:
            n = 2
        elif i < 192:
            n = 3 if i == 172 else 4
        else:
            n = shift = 0
            while p < end:
                c = b[p]
                p += 1
                n |= (c & 0x7F) << shift
                shift += 7
                if c < 0x80:
                    break
        out.append((i, b[p:p + n]))
        p += n
    return ppq, out


def text(v, major):
    if major >= 11 and len(v) % 2 == 0:
        return v.decode("utf-16-le", "replace").split("\0")[0]
    return v.decode("utf-8", "replace").split("\0")[0]


def records(v):
    """a wrapper's records after its u32: {id: bytes}"""
    out, at = {}, 4
    while at + 12 <= len(v):
        rid, n = struct.unpack_from("<IQ", v, at)
        at += 12
        out[rid] = v[at:at + n]
        at += n
    return out


def item_size(v):
    for rs in (88, 80, 60, 32):
        if len(v) % rs == 0 and all(
                struct.unpack_from("<H", v, k + 4)[0] == 20480
                for k in range(0, len(v), rs)):
            return rs
    return None


def census(roots):
    c = collections.defaultdict(collections.Counter)
    for _, b in flps(roots):
        r = events(b)
        if not r:
            c["files"]["not FL"] += 1
            continue
        ppq, ev = r
        c["files"]["read"] += 1
        c["ppq"][ppq] += 1
        major = 0
        plugin = None
        mixer = False
        tempo = False
        for i, v in ev:
            if i == 199 and not major:
                major = int(text(v, 0).split(".")[0] or 0)
                c["version"][major] += 1
            elif i in (156, 66):
                tempo = True
            elif i == 172:
                c["files"]["FL 25.2's short 172"] += 1
            elif i == 236:
                mixer = True
            elif i == 21 and not mixer:
                c["channel"][KINDS.get(v[0], v[0])] += 1
            elif i == 233:
                c["items"][item_size(v)] += 1
            elif i == 201:
                plugin = text(v, major)
            elif i == 213 and plugin:
                if plugin != "Fruity Wrapper":
                    c["FL's own"][plugin] += 1
                    continue
                w = records(v)
                name = w.get(54, b"").decode("utf-8", "replace")
                vst3 = any(w.get(52, b""))
                c["VST3" if vst3 else "VST2"][name] += 1
        c["files"]["with a tempo"] += tempo
    return c


def check(roots, binary):
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        f = os.path.join(tmp, "in.flp")
        for name, b in flps(roots):
            with open(f, "wb") as fh:
                fh.write(b)
            r = subprocess.run([binary, f], capture_output=True, check=False)
            if r.returncode != 0:
                bad += 1
                print("FAIL", name)
                print(r.stderr.decode("utf-8", "replace")[-2000:])
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("dirs", nargs="+")
    ap.add_argument("--check", metavar="BIN")
    a = ap.parse_args()
    if a.check:
        bad = check(a.dirs, a.check)
        print(f"{bad} failed")
        return 1 if bad else 0
    for part, counts in census(a.dirs).items():
        top = counts.most_common(40)
        print(f"{part}:")
        for k, n in sorted(top, key=lambda kv: (-kv[1], str(kv[0]))):
            print(f"  {n:7d}  {k}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
