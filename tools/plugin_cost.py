#!/usr/bin/env python3
"""Real plugins against the devices that replace them, CPU only.

ctui-wm's notes/daw-compare.md. A pair is one state of a Windows VST3 (a song
imported with --keep-plugins) and what the plain import made of the same slot.
Both sides time the same thing the same way: N instances in a row on one
pinned thread, a block at a time, the time inside the DSP's process only. The
plugin in tools/winhost's vst3host under wine, ours in dawbench.

  plugin_cost.py pairs SONGDIR...        pairs.json, each state once
  plugin_cost.py alone [--block 256] [--plugin NAME] [--source saw] [--inst 8]
  plugin_cost.py headroom real|ours --plugin NAME --quantum 128
  plugin_cost.py show

Results append to ~/.cache/ctui-daw/compare/kh/alone.jsonl.
"""

import argparse
import hashlib
import json
import os
import re
import statistics as st
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pw_meter as m  # noqa: E402

ROOT = m.ROOT
HOST = ROOT / "build/winhost/vst3host.exe"
BENCH = ROOT / "build/bin/dawbench"
RUN = ROOT / "tools/winhost/run.sh"
OUT = Path.home() / ".cache/ctui-daw/compare/kh"
PREFIX = Path.home() / ".cache/ctui-daw/winhost"
SCAN = Path.home() / ".cache/ctui-daw/vst3.json"
CPU = 5  # the pinned core; a helper thread of the desktop's rarely sits here


def bundles():
    """class id -> a Windows bundle's path, from the cache's scan."""
    out = {}
    for b in json.load(open(SCAN))["bundles"]:
        if "/winhost/" not in b["path"]:
            continue
        for c in b.get("scan", {}).get("classes", []):
            out[c.get("cid") or c.get("id")] = b["path"]
    return out


def is_real(d):
    return d["type"].startswith("vst3.")


def replaced(d):
    return not d["type"].startswith("vst3.") and d["type"] not in (
        "daw.missing",
        "daw.missing_instrument",
    )


def walk_pairs(a, b, out, song):
    if len(a) != len(b):
        return
    for x, y in zip(a, b, strict=True):
        if is_real(x) and replaced(y) and "state" in x:
            out.append((x, y, song))
        elif x.get("chains") and len(x["chains"]) == len(y.get("chains") or []):
            for ca, cb in zip(x["chains"], y["chains"], strict=True):
                walk_pairs(ca["devices"], cb["devices"], out, song)


def cmd_pairs(a):
    pairs = {}
    for song in a.songs:
        song = Path(song)
        k = json.load(open(song / "keep/project.json"))
        o = json.load(open(song / "ours/project.json"))
        found = []
        for ta, tb in zip(k["tracks"], o["tracks"], strict=True):
            walk_pairs(ta["chain"]["devices"], tb["chain"]["devices"], found, song)
        walk_pairs(k["master"]["devices"], o["master"]["devices"], found, song)
        for x, y, s in found:
            if x.get("bypass") or y.get("bypass"):
                continue
            state = s / "keep" / x["state"]
            h = hashlib.sha1(state.read_bytes()).hexdigest()[:12]
            p = pairs.get(h)
            if p:
                p["uses"] += 1
                continue
            pairs[h] = {
                "hash": h,
                "plugin": x["plugin"]["name"],
                "vendor": x["plugin"]["vendor"],
                "cid": x["plugin"]["id"],
                "state": str(state),
                "song": str(s),
                "ours": y,
                "real": x,
                "uses": 1,
            }
    OUT.mkdir(parents=True, exist_ok=True)
    rows = sorted(pairs.values(), key=lambda p: (p["plugin"], -p["uses"]))
    json.dump(rows, open(OUT / "pairs.json", "w"))
    by = {}
    for p in rows:
        by.setdefault(p["plugin"], []).append(p["uses"])
    for k, v in sorted(by.items(), key=lambda kv: -sum(kv[1])):
        print(f"{sum(v):5d} uses, {len(v):4d} states  {k}")


def renumber(o, ids):
    if isinstance(o, dict):
        if isinstance(o.get("id"), int):
            o["id"] = next(ids)
        for v in o.values():
            renumber(v, ids)
    elif isinstance(o, list):
        for v in o:
            renumber(v, ids)


def project(folder, song, device, tracks, source, side="ours", seconds=12):
    """tracks audio tracks of a looped source through device."""
    folder = Path(folder)
    m.synth(folder, tracks, source, [], seconds=seconds)
    p = json.load(open(folder / "project.json"))
    ids = iter(range(1, 1 << 30))
    if device:
        for t in p["tracks"]:
            d = json.loads(json.dumps(device))
            renumber(d, ids)
            t["chain"]["devices"] = [d]
    # m.synth's own samples beside the song's, so the device's paths hold
    (folder / "bench").mkdir(exist_ok=True)
    wav = folder / "samples" / f"{source}.wav"
    wav.rename(folder / "bench" / wav.name)
    (folder / "samples").rmdir()
    for t in p["tracks"]:
        for c in t["clips"]:
            c["sample"] = f"bench/{source}.wav"
    for name in ("samples", "plugins"):
        if (Path(song) / side / name).exists():
            (folder / name).symlink_to(Path(song) / side / name)
    (folder / "project.json").write_text(json.dumps(p))


BENCH_LINE = re.compile(r"([\d.]+)% of a core")


def dawbench(folders, block, runs=3):
    """% of a core per project, in order: its best run."""
    cmd = ["taskset", "-c", str(CPU), str(BENCH)] + [str(f) for f in folders]
    cmd += ["--block", str(block), "--runs", str(runs), "--tail-ms", "0"]
    r = subprocess.run(cmd, capture_output=True, text=True, cwd="/tmp")
    return r.stdout, r.stderr


def wine_bench(pair, raw, sizes, inst, seconds=5, passes=5, display=None):
    env = dict(os.environ)
    env.update(
        BENCH_INST=str(inst),
        BENCH_SECONDS=str(seconds),
        BENCH_PASSES=str(passes),
        BENCH_CPU=str(CPU),
        WINHOST_TIMEOUT="600",
        VST3HOST_WAIT_MS="300",
    )
    if display:
        env["WINHOST_DISPLAY"] = display
    state = f"{pair['cid']}:Z:{pair['state']}" if pair["cid"] else "-"
    r = subprocess.run(
        [str(RUN), str(HOST), pair["bundle"], "bench", state, f"Z:{raw}"]
        + [str(s) for s in sizes],
        capture_output=True,
        text=True,
        env=env,
        cwd="/tmp",
    )
    for line in r.stdout.splitlines():
        if line.startswith("{"):
            return json.loads(line)
    return {"error": (r.stdout + r.stderr)[-300:]}


def source_raw(kind):
    """the source as vst3host reads it, the same samples as the wav."""
    raw = OUT / f"{kind}.raw"
    if not raw.exists():
        with tempfile.TemporaryDirectory(dir="/tmp") as d:
            w = Path(d) / "s.wav"
            m.source_wav(w, kind)
            import array
            import wave

            with wave.open(str(w)) as f:
                s = array.array("h", f.readframes(f.getnframes()))
            array.array("f", [v / 32767 for v in s]).tofile(open(raw, "wb"))
    return raw


def render_ms(text):
    """render ms and the audio's seconds, dawbench's line of a project."""
    for line in text.splitlines():
        f = line.split()
        if len(f) >= 9 and f[0] != "project" and f[-1].isalnum() and "%" in f[5]:
            return float(f[4]), float(f[3])
    return None


def ours_cost(song, device, block, inst, source, runs=3):
    """% of a core an instance, against the same project with no device.
    Also the rms of the output against the dry one's."""
    with tempfile.TemporaryDirectory(prefix="daw-p.", dir="/tmp") as d:
        wet, dry = Path(d, "wet"), Path(d, "dry")
        wet.mkdir()
        dry.mkdir()
        project(wet, song, device, inst, source)
        project(dry, song, None, inst, source)
        cmd = ["taskset", "-c", str(CPU), str(BENCH)]
        base = ["--block", str(block), "--runs", str(runs), "--tail-ms", "0"]
        env = dict(os.environ, HOME=os.environ["HOME"])
        a = subprocess.run(
            cmd + [str(wet)] + base + ["--dump", f"{d}/wet.f"],
            capture_output=True,
            text=True,
            env=env,
            cwd=d,
        )
        b = subprocess.run(
            cmd + [str(dry)] + base + ["--dump", f"{d}/dry.f"],
            capture_output=True,
            text=True,
            env=env,
            cwd=d,
        )
        ra, rb = render_ms(a.stdout), render_ms(b.stdout)
        if not ra or not rb:
            return {"error": (a.stdout + a.stderr)[-300:]}
        import array

        x = array.array("f", Path(f"{d}/wet.f").read_bytes())
        y = array.array("f", Path(f"{d}/dry.f").read_bytes())
        n = min(len(x), len(y))
        step = 7
        e_x = sum(v * v for v in x[:n:step]) / max(1, n // step)
        e_y = sum(v * v for v in y[:n:step]) / max(1, n // step)
        return {
            "cpu_each": 100 * (ra[0] - rb[0]) / 1000 / ra[1] / inst,
            "render_ms": ra[0],
            "dry_ms": rb[0],
            "out_over_dry": (e_x / e_y) ** 0.5 if e_y else None,
        }


def plugin_cost(pair, raw, sizes, inst, seconds, passes, display):
    r = wine_bench(pair, raw, sizes, inst, seconds, passes, display)
    if "error" in r:
        return r
    audio = r["frames"] / m.RATE
    for s in r["sizes"]:
        s["cpu_each"] = 100 * st.median(s["pass_us"]) / 1e6 / audio / inst
    return r


def cmd_alone(a):
    pairs = json.load(open(OUT / "pairs.json"))
    table = bundles()
    raw = source_raw(a.source)
    done = set()
    log = OUT / "alone.jsonl"
    if log.exists() and a.skip:
        for line in open(log):
            r = json.loads(line)
            done.add((r["hash"], r["source"], r["block"], r["inst"]))
    for p in pairs:
        if a.plugin and a.plugin.lower() not in p["plugin"].lower():
            continue
        if a.vendor and a.vendor.lower() not in p["vendor"].lower():
            continue
        if (
            a.top
            and p
            is not sorted(
                [q for q in pairs if q["plugin"] == p["plugin"]],
                key=lambda q: -q["uses"],
            )[0]
        ):
            continue
        p = dict(p, bundle=table.get(p["cid"]))
        if not p["bundle"]:
            print("no bundle:", p["plugin"], flush=True)
            continue
        for block in a.block:
            if (p["hash"], a.source, block, a.inst) in done:
                continue
            real = plugin_cost(p, raw, [block], a.inst, a.seconds, a.passes, a.display)
            ours = ours_cost(p["song"], p["ours"], block, a.inst, a.source)
            rec = {
                "hash": p["hash"],
                "plugin": p["plugin"],
                "uses": p["uses"],
                "source": a.source,
                "block": block,
                "inst": a.inst,
                "real": real,
                "ours": ours,
            }
            with open(log, "a") as f:
                f.write(json.dumps(rec) + "\n")
            rc = (real.get("sizes") or [{}])[0].get("cpu_each")
            print(
                f"{p['plugin']:24.24s} {p['hash']} b{block:<5d}"
                f" real {rc if rc is None else round(rc, 3)}"
                f" ours {ours.get('cpu_each') and round(ours['cpu_each'], 3)}"
                f" dry-out {real.get('out_rms')}/{real.get('in_rms')}"
                f" ours/dry {ours.get('out_over_dry') and round(ours['out_over_dry'], 3)}"
                f" {real.get('error', '')}{ours.get('error', '')}",
                flush=True,
            )


def find_pair(pairs, a):
    """--hash, or --plugin's commonest state."""
    if a.hash:
        return next(p for p in pairs if p["hash"] == a.hash)
    rows = [p for p in pairs if a.plugin.lower() in p["plugin"].lower()]
    return sorted(rows, key=lambda p: -p["uses"])[0]


def cmd_headroom(a):
    """pw_meter's search with a pair's real or our side as the device."""
    p = find_pair(json.load(open(OUT / "pairs.json")), a)
    os.environ["CTUI_DAW_WINE"] = str(PREFIX)
    if a.display:
        os.environ["CTUI_DAW_WINE_DISPLAY"] = a.display

    def make(folder, tracks, seconds):
        project(folder, p["song"], p[a.side], tracks, a.source, a.side_dir, seconds)

    h = argparse.Namespace(
        make=make,
        source=a.source,
        devices=f"{a.side}:{p['plugin']}:{p['hash']}",
        quantum=a.quantum,
        threads=a.threads,
        ahead=0,
        seconds=a.seconds,
        warm=a.warm,
        start=a.start,
        max=a.max,
        ir=2.0,
        build="v3",
        daw=None,
    )
    m.RESULTS.mkdir(parents=True, exist_ok=True)
    return m.headroom(h)


def cmd_show(a):
    rows = {}
    for line in open(OUT / "alone.jsonl"):
        r = json.loads(line)
        if "sizes" not in r["real"] or "cpu_each" not in r["ours"]:
            continue
        rows.setdefault((r["plugin"], r["source"], r["block"]), []).append(r)
    print(f"{'plugin':24s} src  blk states  real %  ours %  ratio (median, ~uses)")
    for k, v in sorted(rows.items()):
        re_ = st.median(x["real"]["sizes"][0]["cpu_each"] for x in v)
        ou = st.median(x["ours"]["cpu_each"] for x in v)
        print(
            f"{k[0]:24.24s} {k[1]:4s} {k[2]:4d} {len(v):4d} {re_:8.3f} {ou:8.3f}"
            f" {re_ / ou if ou > 0 else 0:7.2f}"
        )


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pairs")
    p.add_argument("songs", nargs="+")
    al = sub.add_parser("alone")
    al.add_argument("--block", type=int, action="append")
    al.add_argument("--plugin")
    al.add_argument("--vendor")
    al.add_argument("--top", action="store_true", help="each plugin's commonest state")
    al.add_argument("--source", default="saw")
    al.add_argument("--inst", type=int, default=8)
    al.add_argument("--seconds", type=float, default=3)
    al.add_argument("--passes", type=int, default=3)
    al.add_argument("--display")
    al.add_argument("--skip", action="store_true")
    h = sub.add_parser("headroom")
    h.add_argument("side", choices=("real", "ours"))
    h.add_argument("--plugin")
    h.add_argument("--hash")
    h.add_argument("--quantum", type=int, default=128)
    h.add_argument("--threads", type=int, default=4)
    h.add_argument("--source", default="saw")
    h.add_argument("--seconds", type=float, default=10)
    h.add_argument("--warm", type=float, default=8)
    h.add_argument("--start", type=int, default=4)
    h.add_argument("--max", type=int, default=2048)
    h.add_argument("--display")
    sub.add_parser("show")
    a = ap.parse_args()
    if a.cmd == "pairs":
        cmd_pairs(a)
    elif a.cmd == "alone":
        a.block = a.block or [256]
        cmd_alone(a)
    elif a.cmd == "headroom":
        a.side_dir = "keep" if a.side == "real" else "ours"
        cmd_headroom(a)
    else:
        cmd_show(a)


if __name__ == "__main__":
    main()
