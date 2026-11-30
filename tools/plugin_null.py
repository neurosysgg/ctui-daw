#!/usr/bin/env python3
"""Real VST3 plugins through ctui-daw, nulled against answers known first.

Each case is a made-up project rendered offline. A "known" case has an answer
worked out without the plugin -- the dry render, shifted, inverted or scaled --
so a null there says the plugin got its parameters, its audio and its latency
right; a "steady" case has none, so it renders the same project again, on other
threads and after a save, and those must null. A changed parameter must not
null: a null that can't fail says nothing, as does one of silence.

Uses the installed plugins through the scan's cache; nothing on the desktop:
no display, wine off unless --wine, its state in a scratch folder. Exit 1 on a
failure. A plugin not installed is skipped, and says so.

  tools/plugin_null.py [--bin ./ctui-daw] [--only WORD] [--wine] [--keep DIR]
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import numpy as np

NULL_DB = -90.0  # the residue's peak under this is a null
AUDIBLE_DB = -50.0  # a render's RMS over this isn't silence
TEMPO = [{"tick": 0, "num": "2880000000", "den": "129600000", "beats": 4}]
LENGTH = 960 * 8
NOTES = [[0, 900, 48, 0.8], [960, 900, 55, 0.7], [1920, 1800, 60, 0.9],
         [3840, 900, 64, 0.8], [4800, 2400, 67, 0.6]]


def wav(path):
    """A float WAV's frames, stereo, as a float64 array."""
    with open(path, "rb") as f:
        b = f.read()
    at = 12
    channels = bits = 0
    while at + 8 <= len(b):
        kind, size = b[at:at + 4], struct.unpack("<I", b[at + 4:at + 8])[0]
        if kind == b"fmt ":
            channels = struct.unpack("<H", b[at + 10:at + 12])[0]
            bits = struct.unpack("<H", b[at + 22:at + 24])[0]
        elif kind == b"data":
            kind_of = "<f4" if bits == 32 else "<f8"
            x = np.frombuffer(b, kind_of, size // (bits // 8), at + 8)
            return x.astype(np.float64).reshape(-1, channels)
        at += 8 + size + (size & 1)
    raise ValueError(path + ": no data")


def db(x):
    return 20 * np.log10(max(float(x), 1e-12))


def peak(x):
    return db(np.max(np.abs(x))) if x.size else -240.0


def rms(x):
    return db(np.sqrt(np.mean(x * x))) if x.size else -240.0


class Plugins:
    """The scan's cache: a class by name."""

    def __init__(self):
        root = os.environ.get("XDG_CACHE_HOME",
                              os.path.expanduser("~/.cache"))
        with open(os.path.join(root, "ctui-daw", "vst3.json")) as f:
            data = json.load(f)
        self.by_name = {}

        def walk(o, native):
            if isinstance(o, dict):
                if "path" in o and "scan" in o:
                    native = "winhost" not in o["path"]
                if "cid" in o and "params" in o:
                    o["native"] = native
                    self.by_name[o["name"]] = o
                for v in o.values():
                    walk(v, native)
            elif isinstance(o, list):
                for v in o:
                    walk(v, native)

        walk(data, True)

    def device(self, name, dev_id, titles):
        c = self.by_name[name]
        params = {}
        for title, value in titles.items():
            p = next(p for p in c["params"] if p["title"] == title)
            params[str(p["id"])] = value
        cid = c["cid"]
        inst = "Instrument" in c.get("sub", "")
        return {"type": "vst3." + cid, "id": dev_id,
                "plugin": {"format": "vst3", "name": name,
                           "vendor": c.get("vendor", ""), "id": cid,
                           "instrument": inst},
                "params": params, **({} if params else {"fresh": True})}


def project(devices, notes=None, expr=None):
    chain = {"name": "T", "volume": 0.5, "pan": 0, "mute": False,
             "solo": False, "devices": devices}
    clip = {"start": 0, "length": LENGTH, "notes": notes or NOTES}
    if expr:
        clip["expr"] = expr
    return {"ctui-daw": "project", "version": 1, "rate": 48000,
            "length": LENGTH, "tempo": TEMPO,
            "tracks": [{"id": 1, "name": "T", "kind": "midi", "parent": -1,
                        "chain": chain, "clips": [clip]}]}


class Run:
    def __init__(self, binary, root, wine):
        self.bin, self.root = binary, root
        self.env = dict(os.environ, XDG_STATE_HOME=root + "/state",
                        XDG_RUNTIME_DIR=root)
        for k in ("DISPLAY", "WAYLAND_DISPLAY"):
            self.env.pop(k, None)
        if wine:
            self.env["WINEDLLOVERRIDES"] = "mscoree,mshtml="
            self.env["WINEDEBUG"] = "-all"
        else:
            self.env["CTUI_DAW_WINE"] = "off"

    def render(self, song, name, threads=2):
        out = os.path.join(self.root, name + ".wav")
        r = subprocess.run(
            [self.bin, "render", song, out, "--float", "--threads",
             str(threads), "--tail-ms", "300"], env=self.env, cwd=self.root,
            capture_output=True, text=True, timeout=240, check=False)
        if r.returncode:
            raise RuntimeError(r.stderr.strip()[-300:])
        text = r.stdout + r.stderr
        if "isn't installed" in text or "didn't load" in text:
            raise RuntimeError(text.strip()[-300:])
        x = wav(out)
        os.remove(out)
        return x

    def folder(self, doc, name):
        d = os.path.join(self.root, name)
        os.makedirs(d, exist_ok=True)
        with open(d + "/project.json", "w") as f:
            json.dump(doc, f)
        return d

    def saved(self, song, name):
        out = os.path.join(self.root, name)
        r = subprocess.run([self.bin, "save", song, out], env=self.env,
                           cwd=self.root, capture_output=True, text=True,
                           timeout=240, check=False)
        if r.returncode:
            raise RuntimeError(r.stderr.strip()[-300:])
        return out


SETTLE = 8192  # what a plugin's own start (LSP's bypass fade, an FIR) may take


def residue(a, b):
    n = min(len(a), len(b))
    return a[SETTLE:n] - b[SETTLE:n]


# --- the answers ---------------------------------------------------------

def same(dry):
    return dry


def later(frames):
    def f(dry):
        return np.vstack([np.zeros((frames, dry.shape[1])), dry[:-frames]])
    return f


def inverted(dry):
    return -dry


SYNTH = {"type": "daw.synth", "id": 1, "params": {}}
DC = "Delay Compensator Stereo"
EQ = "Parametric Equalizer x8 Stereo"
LIM = "Limiter Stereo"

KNOWN = [
    ("neutral: the dry signal", DC, {}, same),
    ("1000 samples later", DC, {"Samples": 1000}, later(1000)),
    ("both channels inverted", DC,
     {"Phase Invert Left": 1, "Phase Invert Right": 1}, inverted),
    ("bypassed, its delay gone", DC, {"Samples": 1000, "Bypass": 1}, same),
    ("flat IIR", EQ, {}, same),
    ("flat FIR: its latency compensated", EQ, {"Equalizer mode": 1}, same),
    ("flat FFT: its latency compensated", EQ, {"Equalizer mode": 2}, same),
    ("limiter over nothing: its lookahead compensated", LIM,
     {"Gain boost": 0}, same),
]

# (name, instrument, a parameter that must change the sound, drifts): a
# plugin that drifts on purpose (Surge XT's random drift phase, from
# std::random_device) can't null, its level is checked instead
STEADY = [
    ("Dexed", True, None, False),
    ("Surge XT", True, None, True),
    ("Serum 2", True, None, False),
    ("Surge XT Effects", False, None, False),
    ("Serum 2 FX", False, None, False),
    ("Compressor Stereo", False, ("Makeup gain", 1.0), False),
    ("Filter Stereo", False, ("Filter mode", 1), False),
]


def known_case(run, plugins, dry, case, i):
    label, name, titles, answer = case
    if name not in plugins.by_name:
        return ("skip", name + " " + label, "not installed")
    doc = project([SYNTH, plugins.device(name, 2, titles)])
    got = run.render(run.folder(doc, f"k{i}"), f"k{i}")
    left = residue(got, answer(dry))
    ok = peak(left) < NULL_DB and rms(got) > AUDIBLE_DB
    return ("ok" if ok else "FAIL", f"{name}: {label}",
            f"residue {peak(left):.1f} dB, level {rms(got):.1f} dB")


def steady_case(run, plugins, dry, case, i):
    name, instrument, change, drifts = case
    if name not in plugins.by_name:
        return [("skip", name, "not installed")]
    if not plugins.by_name[name].get("native", True) and not run.env.get(
            "WINEDEBUG"):
        return [("skip", name, "Windows plugin: --wine")]
    dev = plugins.device(name, 2 if not instrument else 1, {})
    doc = project([dev] if instrument else [SYNTH, dev])
    song = run.folder(doc, f"s{i}")
    a = run.render(song, f"s{i}a", 2)
    out = []

    def check(what, other, must_null=True):
        left = residue(a, other)
        nulled = peak(left) < NULL_DB
        if drifts:
            nulled = abs(rms(a) - rms(other)) < 0.1
        good = nulled == must_null and rms(a) > AUDIBLE_DB
        out.append(("ok" if good else "FAIL", f"{name}: {what}",
                    f"residue {peak(left):.1f} dB, level {rms(a):.1f} dB"))

    check("rendered again", run.render(song, f"s{i}b", 2))
    check("on one thread", run.render(song, f"s{i}c", 1))
    check("on eight threads", run.render(song, f"s{i}d", 8))
    check("saved and loaded",
          run.render(run.saved(song, f"s{i}saved"), f"s{i}e", 2))
    if change:
        dev2 = plugins.device(name, 2, {change[0]: change[1]})
        moved = project([dev2] if instrument else [SYNTH, dev2])
        check(f"{change[0]} moved doesn't null",
              run.render(run.folder(moved, f"s{i}m"), f"s{i}f", 2), False)
    return out


# m7 e5c: note expressions into a plugin, as a pitch: each case's notes
# bent by a pitch curve against the notes moved by what that bend comes
# to there, by the first note's loudest partial (a drifting plugin can't
# null). Surge XT lists no VST3 note expressions but maps each channel's
# bend (JUCE's), so its notes go on channels of their own; its MPE off,
# its bend range is its own 2 semitones: a curve of +48 (all of MPE's
# bend) moves a note up 2, and a curve of 0 none.
EXPRESSIONS = [("Surge XT", 48, 2)]


def partial(x):
    """The first note's loudest partial, Hz (its first 0.4 s)."""
    y = x[:int(48000 * 0.4), 0]
    f = np.abs(np.fft.rfft(y * np.hanning(len(y))))
    return float(np.fft.rfftfreq(len(y), 1 / 48000)[np.argmax(f[5:]) + 5])


def expression_case(run, plugins, case, i):
    name, curve, moved = case
    if name not in plugins.by_name:
        return [("skip", name + ": note expressions", "not installed")]
    dev = plugins.device(name, 1, {})
    up = [[n[0], n[1], n[2] + moved, n[3]] for n in NOTES]
    ans = partial(run.render(run.folder(project([dev], up), f"x{i}a"),
                             f"x{i}a"))
    plain = partial(run.render(run.folder(project([dev]), f"x{i}p"),
                               f"x{i}p"))
    expr = [[k, "pitch", 0, curve] for k in range(len(NOTES))]
    got = partial(run.render(run.folder(project([dev], NOTES, expr),
                                        f"x{i}c"), f"x{i}c"))
    bin_hz = 48000 / int(48000 * 0.4)
    good = abs(got - ans) <= bin_hz and abs(got - plain) > 4 * bin_hz
    return [("ok" if good else "FAIL",
             f"{name}: a pitch curve of {curve:+} as notes {moved:+}",
             f"{got:.1f} Hz, moved notes {ans:.1f}, plain {plain:.1f}")]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--bin", default="./ctui-daw")
    ap.add_argument("--only", default="")
    ap.add_argument("--wine", action="store_true")
    ap.add_argument("--keep", help="keep the scratch files here")
    args = ap.parse_args()
    binary = os.path.abspath(args.bin)
    root = args.keep or tempfile.mkdtemp(prefix="plugin-null-")
    os.makedirs(root, exist_ok=True)
    run = Run(binary, root, args.wine)
    plugins = Plugins()
    dry = run.render(run.folder(project([SYNTH]), "dry"), "dry")
    results = [("ok" if rms(dry) > AUDIBLE_DB else "FAIL", "the dry render",
                f"level {rms(dry):.1f} dB")]

    def guarded(fn, label, *a):
        try:
            r = fn(*a)
            return r if isinstance(r, list) else [r]
        except (RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
            return [("FAIL", label, str(e))]

    with ThreadPoolExecutor(4) as pool:
        jobs = []
        for i, c in enumerate(KNOWN):
            if args.only.lower() in (c[1] + c[0]).lower():
                jobs.append(pool.submit(guarded, known_case, c[1], run,
                                        plugins, dry, c, i))
        for i, c in enumerate(STEADY):
            if args.only.lower() in c[0].lower():
                jobs.append(pool.submit(guarded, steady_case, c[0], run,
                                        plugins, dry, c, i))
        for i, c in enumerate(EXPRESSIONS):
            if args.only.lower() in (c[0] + " expressions").lower():
                jobs.append(pool.submit(guarded, expression_case, c[0], run,
                                        plugins, c, i))
        for j in jobs:
            results += j.result()
    for state, what, note in results:
        print(f"{state:4} {what:58} {note}")
    bad = sum(r[0] == "FAIL" for r in results)
    print(f"{len(results)} checks, {bad} failed, "
          f"{sum(r[0] == 'skip' for r in results)} skipped")
    if not args.keep:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
