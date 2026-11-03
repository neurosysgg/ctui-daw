#!/usr/bin/env python3
"""One outside meter for any PipeWire client: ctui-daw now, Bitwig later.

Each run gets a PipeWire of its own (a dummy driver, a null sink: nothing
reaches the desktop's audio) and reads what the DAW can't flatter:

  pw-profiler   each node's wakeup and busy time per cycle, its xruns
  /proc         CPU and RSS over the whole process tree, helpers included,
                against the machine's, so a noisy desktop shows in the figure

  pw_meter.py run --name X [--seconds S] [--warm S] -- CMD...
  pw_meter.py synth DIR --tracks N --source saw --devices eq8,dynamics
  pw_meter.py headroom --source saw --devices eq8 --quantum 128 [--ahead MS]

tools/plugin_cost.py drives trial() and headroom() with plugins as the devices.

With playing ahead the realtime node's busy time is only the hand-over, so
read it beside the tree's CPU. Results append to
~/.cache/ctui-daw/compare/meter.jsonl; nothing here touches ~/Music.
"""

import argparse
import json
import math
import os
import random
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DAW = ROOT / "ctui-daw"
RESULTS = Path.home() / ".cache/ctui-daw/compare"
SAMPLE_EVERY = 0.25
RATE = 48000
PPQN = 960
BAR = PPQN * 4
HZ = os.sysconf("SC_CLK_TCK")

CONF_EXTRA = "{ name = libpipewire-module-profiler }"


def meter_conf(path):
    """tools/pw-private.conf with the profiler's module."""
    text = (ROOT / "tools/pw-private.conf").read_text()
    mark = "{ name = libpipewire-module-metadata }"
    path.write_text(text.replace(mark, f"{mark}\n    {CONF_EXTRA}"))


class Private:
    """A PipeWire of its own, as tools/pw-private.sh sets one up."""

    def __enter__(self):
        self.dir = Path(tempfile.mkdtemp(prefix="daw-m.", dir="/tmp"))
        self.env = dict(os.environ)
        for name in ("DISPLAY", "WAYLAND_DISPLAY", "PULSE_SERVER"):
            self.env.pop(name, None)
        self.env.update(
            XDG_RUNTIME_DIR=str(self.dir),
            PIPEWIRE_RUNTIME_DIR=str(self.dir),
            PIPEWIRE_REMOTE="pipewire-0",
        )
        conf = self.dir / "meter.conf"
        meter_conf(conf)
        log = open(self.dir / "pipewire.log", "w")
        self.pw = subprocess.Popen(
            ["pipewire", "-c", str(conf)], env=self.env, stdout=log, stderr=log
        )
        client = self.dir / "conf/client.conf.d"
        client.mkdir(parents=True)
        shutil.copy("/usr/share/pipewire/client.conf", self.dir / "conf")
        (client / "ports.conf").write_text(
            "stream.properties = { adapter.auto-port-config = { mode = dsp } }\n"
        )
        self.env["PIPEWIRE_CONFIG_DIR"] = str(self.dir / "conf")
        for _ in range(100):
            if (self.dir / "pipewire-0").exists():
                return self
            time.sleep(0.05)
        raise RuntimeError("PipeWire didn't start")

    def __exit__(self, *exc):
        self.pw.terminate()
        self.pw.wait()
        shutil.rmtree(self.dir, ignore_errors=True)


def tree(pid):
    """pid and everything under it."""
    out, todo = [], [pid]
    while todo:
        p = todo.pop()
        out.append(p)
        try:
            for task in os.listdir(f"/proc/{p}/task"):
                text = Path(f"/proc/{p}/task/{task}/children").read_text()
                todo += [int(c) for c in text.split()]
        except OSError:
            pass
    return out


def proc_sample(pid):
    """(ticks, RSS bytes, realtime threads) of a process, or None."""
    try:
        text = Path(f"/proc/{pid}/stat").read_text()
        f = text[text.rindex(")") + 2 :].split()
        ticks = int(f[11]) + int(f[12])
        rss = int(f[21]) * os.sysconf("SC_PAGE_SIZE")
        rt = 0
        for task in os.listdir(f"/proc/{pid}/task"):
            t = Path(f"/proc/{pid}/task/{task}/stat").read_text()
            if int(t[t.rindex(")") + 2 :].split()[38]) != 0:
                rt += 1
        return ticks, rss, rt
    except (OSError, ValueError, IndexError):
        return None


def machine_ticks():
    f = Path("/proc/stat").read_text().split("\n")[0].split()[1:]
    return sum(int(x) for x in f[:3]) + sum(int(x) for x in f[5:8])


def pct(values, p):
    if not values:
        return 0.0
    values = sorted(values)
    return values[min(len(values) - 1, int(len(values) * p))]


def node_names(priv):
    out = subprocess.run(
        ["pw-dump"], env=priv.env, capture_output=True, text=True, timeout=5
    ).stdout
    names = {}
    for o in json.loads(out or "[]"):
        props = (o.get("info") or {}).get("props") or {}
        if "node.name" in props:
            names[o["id"]] = props["node.name"]
    return names


def read_profile(path):
    """{node id: [(wait, busy, status, finish, period)...]} from pw-profiler's
    log, in cycle order. A row is the driver's four columns, then eight a
    slot, blank where the node sat that cycle out: id, signal, awake, finish,
    wait, busy, status, xruns. Status 3 is finished; anything else means the
    node hadn't when the next cycle came, the late cycle pw-top counts."""
    nodes = {}
    with open(path) as f:
        for line in f:
            c = line.rstrip("\n").split("\t")
            try:
                period = float(c[3])
            except (ValueError, IndexError):
                continue
            for i in range(4, len(c) - 7, 8):
                if not c[i].strip():
                    continue
                try:
                    row = (
                        float(c[i + 4]),
                        float(c[i + 5]),
                        int(c[i + 6]),
                        float(c[i + 3]),
                        period,
                    )
                    nodes.setdefault(int(c[i]), []).append(row)
                except ValueError:
                    pass
    return nodes


STAT_LINE = re.compile(
    r"(\d+):(\d+\.\d+)\s+q (\d+).*?load\s+(\d+)%\s+xruns (\d+)(?: \(ahead late (\d+)\))?"
)
SUMMARY = re.compile(r"cycles of (\d+) frames.*xruns (\d+)\s+cpu ([\d.]+)%")
LATE = re.compile(r"late for (\d+) cycles")


def parse_play(text, warm):
    """ctui-daw's --stats: xruns and late cycles past the warm-up."""
    at_warm = None
    last = None
    for m in STAT_LINE.finditer(text):
        t = int(m.group(1)) * 60 + float(m.group(2))
        last = (int(m.group(5)), int(m.group(6) or 0))
        if t <= warm or at_warm is None:
            at_warm = last
    out = {}
    s = SUMMARY.search(text)
    if s:
        out["daw_xruns_all"] = int(s.group(2))
        out["daw_cpu"] = float(s.group(3))
    late = LATE.search(text)
    if late:
        out["daw_late_all"] = int(late.group(1))
    if s and at_warm:
        out["daw_xruns"] = int(s.group(2)) - at_warm[0]
        if late:
            out["daw_late"] = int(late.group(1)) - at_warm[1]
    return out


def run(cmd, name, seconds, warm, node="ctui-daw", extra=None, cwd=None):
    """One measurement: cmd lives seconds, the first warm of them not read.
    Returns the record, appended to meter.jsonl."""
    RESULTS.mkdir(parents=True, exist_ok=True)
    with Private() as priv:
        prof = priv.dir / "prof.log"
        cycles = int((seconds + 10) * RATE / 16)
        pf = subprocess.Popen(
            ["pw-profiler", "-o", str(prof), "-n", str(cycles)],
            env=priv.env,
            cwd=priv.dir,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        time.sleep(0.2)
        log = open(priv.dir / "play.out", "w+")
        err = open(priv.dir / "play.err", "w+")
        t0 = time.monotonic()
        p = subprocess.Popen(
            cmd,
            env=priv.env,
            stdout=log,
            stderr=err,
            stdin=subprocess.DEVNULL,
            cwd=cwd,
        )
        last = {}
        at_warm = None
        peak_rss = 0
        rt_max = 0
        names = {}
        while p.poll() is None:
            pids = tree(p.pid)
            rss = 0
            rt = 0
            for pid in pids:
                s = proc_sample(pid)
                if s:
                    last[pid] = s[0]
                    rss += s[1]
                    rt += s[2]
            peak_rss = max(peak_rss, rss)
            rt_max = max(rt_max, rt)
            now = time.monotonic()
            if at_warm is None and now - t0 >= warm:
                at_warm = (now, sum(last.values()), machine_ticks())
            if at_warm and not any(node in v for v in names.values()):
                names = node_names(priv)
            at_end = (now, sum(last.values()), machine_ticks())
            if seconds and now - t0 >= seconds + 30:
                p.kill()
            time.sleep(SAMPLE_EVERY)
        pf.send_signal(signal.SIGINT)
        try:
            pf.wait(timeout=5)
        except subprocess.TimeoutExpired:
            pf.kill()
        log.seek(0)
        err.seek(0)
        text = log.read()
        errors = err.read()
        rec = {
            "name": name,
            "time": time.strftime("%Y-%m-%dT%H:%M:%S"),
            "rc": p.returncode,
            "rss_mb": round(peak_rss / 1e6, 1),
            "rt_threads": rt_max,
            "helpers": len(last) - 1,
        }
        if extra:
            rec.update(extra)
        if at_warm:
            dt = at_end[0] - at_warm[0]
            cpu = (at_end[1] - at_warm[1]) / HZ
            all_cpu = (at_end[2] - at_warm[2]) / HZ
            rec["seconds"] = round(dt, 2)
            rec["cpu"] = round(100 * cpu / dt, 1) if dt else 0
            rec["others"] = round(100 * (all_cpu - cpu) / dt, 1) if dt else 0
        text += errors
        rec.update(parse_play(text, warm))
        logs = RESULTS / "logs"
        logs.mkdir(exist_ok=True)
        safe = re.sub(r"[^A-Za-z0-9_.-]+", "_", name)
        (logs / f"{safe}.txt").write_text(errors[-200000:])
        s = SUMMARY.search(text)
        q = int(s.group(1)) if s else 0
        if prof.exists() and q:
            nodes = read_profile(prof)
            # the last of the run: play's clock starts after the load, the
            # node's rows before it. The last 0.2 s is the stop.
            n = int((seconds - warm) * RATE / q)
            tail = int(0.2 * RATE / q)
            for nid, rows in nodes.items():
                if node in names.get(nid, ""):
                    rows = rows[-n - tail : -tail]
                    busy = [r[1] for r in rows if r[2] == 3]
                    wait = [r[0] for r in rows]
                    rec["cycles"] = len(rows)
                    rec["expected"] = n
                    rec["pw_late"] = sum(1 for r in rows if r[2] != 3)
                    rec["busy_p50"] = round(pct(busy, 0.5), 1)
                    rec["busy_p99"] = round(pct(busy, 0.99), 1)
                    rec["busy_p999"] = round(pct(busy, 0.999), 1)
                    rec["busy_max"] = round(max(busy, default=0), 1)
                    rec["budget_us"] = round(1e6 * q / RATE, 1)
                    rec["wait_p99"] = round(pct(wait, 0.99), 1)
                    break
        if p.returncode != 0:
            rec["stderr"] = errors[-400:]
    with open(RESULTS / "meter.jsonl", "a") as f:
        f.write(json.dumps(rec) + "\n")
    return rec


# --- synthetic workloads ----------------------------------------------------

DEVICES = {
    "eq8": {
        "type": "daw.eq8",
        "params": {
            "1": 1,
            "2": 2,
            "3": 64.0,
            "4": 3.0,
            "5": 0.47,
            "6": 1,
            "7": 3,
            "8": 136.0,
            "9": -2.0,
            "10": 0.84,
            "11": 1,
            "12": 3,
            "13": 293.0,
            "14": 1.5,
            "15": 0.84,
            "16": 1,
            "17": 3,
            "18": 491.0,
            "19": 1.4,
            "20": 0.84,
            "21": 1,
            "22": 3,
            "23": 1362.0,
            "24": -1.0,
            "25": 0.84,
            "26": 1,
            "27": 3,
            "28": 2496.0,
            "29": 0.97,
            "30": 0.84,
            "31": 1,
            "32": 5,
            "33": 4787.0,
            "34": 2.87,
            "35": 0.47,
            "36": 1,
            "37": 7,
            "38": 18000,
            "39": 0,
            "40": 0.71,
            "41": 100,
            "42": 0,
        },
    },
    "dynamics": {
        "type": "daw.dynamics",
        "params": {
            "1": 0,
            "2": -80,
            "3": 1,
            "4": -30,
            "5": 4,
            "6": 6,
            "7": 5,
            "8": 100,
            "9": 1,
            "10": 0,
            "11": 100,
            "12": 0,
        },
    },
    "saturator": {
        "type": "daw.saturator",
        "params": {
            "1": 3.07,
            "2": 6,
            "3": 0,
            "4": 100,
            "5": 0,
            "6": 0.09,
            "7": 22.7,
            "8": 1,
            "9": 2,
        },
    },
    "delay": {
        "type": "daw.delay",
        "params": {
            "1": 0,
            "2": 5,
            "3": 5,
            "4": 123,
            "5": 187,
            "6": 0,
            "7": 1,
            "8": 50,
            "9": 1,
            "10": 2500,
            "11": 4,
            "12": 50,
            "13": 0,
            "14": 0,
            "15": 0,
            "16": 0,
            "17": 0,
        },
    },
    "reverb": {
        "type": "daw.reverb",
        "params": {
            "1": 1.12,
            "2": 145.0,
            "3": 2.3,
            "4": 983,
            "5": 75,
            "6": 0,
            "7": 100,
            "8": 20,
            "9": 20000,
            "10": 14.0,
            "11": 1,
            "12": 1,
            "13": 21.5,
            "14": -2.56,
            "15": 25,
        },
    },
    "convolver": {
        "type": "daw.convolver",
        "params": {
            "1": 0,
            "2": 100,
            "13": 0,
            "3": 0,
            "4": 100,
            "5": 0,
            "6": 100,
            "15": 0,
            "7": 0,
            "14": 0,
            "16": 0,
            "8": 100,
            "9": 20,
            "10": 20000,
            "11": 0,
            "12": 100,
        },
        "sample": "samples/ir.wav",
    },
}


def write_wav(path, frames):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(frames)


def source_wav(path, kind, seconds=2):
    """A loop of a sine, a naive saw or white noise at -12 dBFS."""
    n = RATE * seconds
    rng = random.Random(1)
    out = bytearray()
    for i in range(n):
        t = i / RATE
        if kind == "sine":
            x = math.sin(2 * math.pi * 1000 * t)
        elif kind == "saw":
            x = 2 * ((110 * t) % 1) - 1
        else:
            x = 2 * rng.random() - 1
        v = int(x * 0.25 * 32767)
        out += struct.pack("<hh", v, v)
    write_wav(path, bytes(out))


def ir_wav(path, seconds):
    """A stereo decaying noise burst: a plain hall's shape."""
    n = int(RATE * seconds)
    rng = random.Random(2)
    out = bytearray()
    for i in range(n):
        e = math.exp(-6.9 * i / n) * 0.5
        out += struct.pack(
            "<hh",
            int(e * (2 * rng.random() - 1) * 32767),
            int(e * (2 * rng.random() - 1) * 32767),
        )
    write_wav(path, bytes(out))


def synth(folder, tracks, source, devices, seconds=30, ir_seconds=2.0):
    """A project of `tracks` audio tracks, each its bar-long clip of source
    repeated through the same chain, at 120 BPM."""
    folder = Path(folder)
    samples = folder / "samples"
    samples.mkdir(parents=True, exist_ok=True)
    wav = samples / f"{source}.wav"
    if not wav.exists():
        source_wav(wav, source)
    if "convolver" in devices and not (samples / "ir.wav").exists():
        ir_wav(samples / "ir.wav", ir_seconds)
    bars = max(1, int(seconds) // 2)
    ids = iter(range(1, 1 << 30))
    out = []
    for i in range(tracks):
        chain = []
        for name in devices:
            d = json.loads(json.dumps(DEVICES[name]))
            d["id"] = next(ids)
            chain.append(d)
        out.append(
            {
                "id": i + 1,
                "name": f"t{i + 1}",
                "kind": "audio",
                "parent": -1,
                "input": None,
                "monitor": "auto",
                "chain": {
                    "name": f"t{i + 1}",
                    "volume": 0.1,
                    "pan": 0,
                    "mute": False,
                    "solo": False,
                    "keys": [0, 127],
                    "velocity": [0, 1],
                    "selector": [0, 127],
                    "play": -1,
                    "choke": 0,
                    "devices": chain,
                },
                "clips": [
                    {
                        "start": b * BAR,
                        "length": BAR,
                        "sample": f"samples/{source}.wav",
                        "offset": 0,
                        "gain": 0,
                        "fade_in": 0,
                        "fade_out": 0,
                    }
                    for b in range(bars)
                ],
            }
        )
    project = {
        "ctui-daw": "project",
        "version": 1,
        "rate": RATE,
        "length": bars * BAR,
        "tempo": [{"tick": 0, "num": "25", "den": "1", "beats": 4}],
        "loop": {"start": 0, "end": bars * BAR, "on": False},
        "tracks": out,
        "master": {
            "name": "Master",
            "volume": 1,
            "pan": 0,
            "mute": False,
            "solo": False,
            "keys": [0, 127],
            "velocity": [0, 1],
            "selector": [0, 127],
            "play": -1,
            "choke": 0,
            "devices": [],
        },
        "learn": [],
    }
    (folder / "project.json").write_text(json.dumps(project))


def play_cmd(song, quantum, seconds, threads, ahead, loop=None, daw=DAW):
    cmd = [
        str(daw),
        "play",
        str(song),
        "--driver",
        "pipewire",
        "--quantum",
        str(quantum),
        "--seconds",
        str(seconds),
        "--stats",
    ]
    if threads is not None:
        cmd += ["--threads", str(threads)]
    if ahead is not None:
        cmd += ["--ahead", str(ahead)]
    if loop:
        cmd += ["--loop", loop]
    return cmd


def trial(a, tracks, seconds, daw=DAW):
    """N tracks of a's workload played: the record, and whether it held."""
    with tempfile.TemporaryDirectory(prefix="daw-s.", dir="/tmp") as d:
        make = getattr(a, "make", None)
        if make:
            make(d, tracks, seconds + 10)
        else:
            synth(
                d,
                tracks,
                a.source,
                a.devices.split(",") if a.devices else [],
                seconds=seconds + 10,
                ir_seconds=a.ir,
            )
        name = f"synth/{a.source}/{a.devices or 'none'}"
        extra = {
            "kind": "headroom",
            "tracks": tracks,
            "quantum": a.quantum,
            "threads": a.threads,
            "ahead": a.ahead,
            "build": a.build,
        }
        rec = run(
            play_cmd(d, a.quantum, seconds, a.threads, a.ahead, daw=daw),
            name,
            seconds,
            a.warm,
            extra=extra,
        )
    held = (
        rec.get("rc") == 0
        and rec.get("pw_late") == 0
        and rec.get("cycles", 0) >= rec.get("expected", 1)
        and rec.get("daw_late", 0) == 0
    )
    print(
        f"  {tracks:4d} tracks: cpu {rec.get('cpu')} busy p99 "
        f"{rec.get('busy_p99')}/{rec.get('budget_us')} pw_late "
        f"{rec.get('pw_late')} daw_xruns {rec.get('daw_xruns')} others {rec.get('others')}"
        f" {'ok' if held else 'FAIL'}",
        flush=True,
    )
    return rec, held


def headroom(a):
    """Doubles until the first failure, then bisects; each size must hold
    twice in a row so a desktop hiccup doesn't decide it low or high."""
    daw = Path(a.daw) if a.daw else DAW
    lo, hi = 0, None
    n = a.start
    while hi is None and n <= a.max:
        if trial(a, n, a.seconds, daw)[1]:
            lo, n = n, n * 2
        else:
            hi = n
    if hi is None:
        print(f"held at the cap, {lo}")
        return lo
    while hi - lo > max(1, lo // 16):
        n = (lo + hi) // 2
        if trial(a, n, a.seconds, daw)[1] and trial(a, n, a.seconds, daw)[1]:
            lo = n
        else:
            hi = n
    print(f"headroom {lo}")
    with open(RESULTS / "headroom.jsonl", "a") as f:
        f.write(
            json.dumps(
                {
                    "source": a.source,
                    "devices": a.devices,
                    "quantum": a.quantum,
                    "threads": a.threads,
                    "ahead": a.ahead,
                    "build": a.build,
                    "headroom": lo,
                    "time": time.strftime("%Y-%m-%dT%H:%M:%S"),
                }
            )
            + "\n"
        )
    return lo


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--name", required=True)
    r.add_argument("--seconds", type=float, default=0)
    r.add_argument("--warm", type=float, default=3)
    r.add_argument("--node", default="ctui-daw")
    r.add_argument("command", nargs=argparse.REMAINDER)
    s = sub.add_parser("synth")
    s.add_argument("folder")
    s.add_argument("--tracks", type=int, default=1)
    s.add_argument("--source", default="saw")
    s.add_argument("--devices", default="")
    h = sub.add_parser("headroom")
    h.add_argument("--source", default="saw")
    h.add_argument("--devices", default="")
    h.add_argument("--quantum", type=int, default=128)
    h.add_argument("--threads", type=int, default=4)
    h.add_argument("--ahead", type=int, default=0)
    h.add_argument("--seconds", type=float, default=10)
    h.add_argument("--warm", type=float, default=3)
    h.add_argument("--start", type=int, default=16)
    h.add_argument("--max", type=int, default=4096)
    h.add_argument("--ir", type=float, default=2.0)
    h.add_argument("--build", default="v3")
    h.add_argument("--daw", default=None)
    a = ap.parse_args()
    if a.cmd == "run":
        cmd = a.command[1:] if a.command[:1] == ["--"] else a.command
        print(json.dumps(run(cmd, a.name, a.seconds, a.warm, a.node)))
    elif a.cmd == "synth":
        synth(a.folder, a.tracks, a.source, a.devices.split(",") if a.devices else [])
    else:
        RESULTS.mkdir(parents=True, exist_ok=True)
        headroom(a)
    return 0


if __name__ == "__main__":
    sys.exit(main())
