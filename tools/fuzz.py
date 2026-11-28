#!/usr/bin/env python3
"""Runs the libFuzzer harnesses (tools/fuzz/NAME.c) against the parsers.

  tools/fuzz.py [NAME|all] [--time SECONDS] [--jobs N]
  tools/fuzz.py NAME --repro FILE      one input, its report (a crash's)
  tools/fuzz.py [NAME|all] --replay    every corpus input once, no fuzzing
  tools/fuzz.py [NAME|all] --merge     the corpus shrunk to what adds edges

Builds `make FUZZ=1 build-fuzz/bin/fuzz-NAME` (clang, ASan + UBSan,
objects in build-fuzz/), then fuzzes for --time seconds (default 60
each) with --jobs processes (default half the cores), carrying on past
a crash: each its own libFuzzer on the shared corpus, started again when
one stops on a crash until the time's up. (Not libFuzzer's -fork mode:
clang 23.1.3's fork driver segfaults in
itself now and then, a two-branch target's too -- ctui-daw session 59.) The fuzz state lives outside the build
trees (a `make clean` would take the corpora with it):
$CTUI_DAW_FUZZ_DIR, else ${XDG_CACHE_HOME:-~/.cache}/ctui-daw/fuzz. The
corpus grows in corpus/NAME/ (started from tools/fuzz/seeds/NAME/),
crashes land in crash/NAME/ -- reproduce one with --repro, fix, add it
to a test. Runs in run/ (ctui's logger writes ctui.log into the cwd).

--replay runs each corpus input once through the current build (a
regression check after a parser change: an old crash back, a new hang;
fails on the first). --merge keeps only the inputs that add coverage
(libFuzzer's -merge=1 into a fresh directory, swapped in): the corpus
only ever grows otherwise. Taken from a sibling project's.

The harnesses: sfz (an SFZ file, its #includes and #defines),
dawproject (a .dawproject: project.xml and the zip's directory),
vstpreset (a .vstpreset's chunks), flp (an FL Studio project's events),
khs (a Kilohearts plugin's state: its zip, state.json, the snap-ins),
pack (a packed project: its gzip members, the tar's entries),
wav (an audio file: a WAVE's chunks, Vorbis inside one, an AIFF),
midi (MIDI in: bytes and UMP in pieces, the SysEx assembled),
syx (a .syx file's SysEx messages),
smf (a MIDI file: its chunks, events, and the project made of it).
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SEEDS = os.path.join(ROOT, "tools", "fuzz", "seeds")
BIN = os.path.join(ROOT, "build-fuzz", "bin")


def state_dir():
    d = os.environ.get("CTUI_DAW_FUZZ_DIR")
    if not d:
        cache = os.environ.get("XDG_CACHE_HOME") or os.path.expanduser(
            "~/.cache")
        d = os.path.join(cache, "ctui-daw", "fuzz")
    os.makedirs(d, exist_ok=True)
    return d


def targets():
    return sorted(os.path.basename(p)[:-2]
                  for p in glob.glob(os.path.join(ROOT, "tools", "fuzz", "*.c")))


def build(names):
    bins = [os.path.join("build-fuzz", "bin", "fuzz-" + n) for n in names]
    p = subprocess.run(["make", "-s", f"-j{os.cpu_count()}", "FUZZ=1"] + bins,
                       cwd=ROOT, capture_output=True, text=True)
    if p.returncode != 0:
        sys.exit(f"build failed\n{p.stdout[-2000:]}{p.stderr[-3000:]}")


def run(name, state, argv, popen=False, **kw):
    binary = os.path.join(BIN, "fuzz-" + name)
    cwd = os.path.join(state, "run")
    os.makedirs(cwd, exist_ok=True)
    # the leaks that aren't ours (tools/lsan.supp says each)
    env = dict(os.environ, LSAN_OPTIONS="suppressions=" + os.path.join(
        ROOT, "tools", "lsan.supp") + ":print_suppressions=0")
    if popen:
        return subprocess.Popen([binary] + argv, cwd=cwd, env=env, **kw)
    return subprocess.run([binary] + argv, cwd=cwd, env=env, **kw)


def dirs(name, state):
    corpus = os.path.join(state, "corpus", name)
    crash = os.path.join(state, "crash", name)
    os.makedirs(corpus, exist_ok=True)
    os.makedirs(crash, exist_ok=True)
    seeds = os.path.join(SEEDS, name)
    return corpus, crash, [seeds] if os.path.isdir(seeds) else []


def fuzz(name, state, secs, jobs):
    corpus, crash, seeds = dirs(name, state)
    before = len(os.listdir(corpus))
    crashes = len(os.listdir(crash))
    end = time.monotonic() + secs
    logs = [os.path.join(state, "run", f"{name}.{k}.log") for k in range(jobs)]
    for f in logs:
        open(f, "w").close()

    def start(k):
        left = max(1, int(end - time.monotonic()))
        with open(logs[k], "a") as log:
            return run(name, state, [f"-max_total_time={left}", "-timeout=10",
                                     "-rss_limit_mb=2048",
                                     "-print_final_stats=0",
                                     f"-artifact_prefix={crash}/", corpus] +
                       seeds, popen=True, stdout=log, stderr=log)

    procs = [start(k) for k in range(jobs)]
    bad = 0
    while procs:
        time.sleep(0.2)
        for k, p in enumerate(procs):
            if p is None or p.poll() is None:
                continue
            # a crash (an artifact written) or a libFuzzer failure: again,
            # while there's time
            if p.returncode != 0:
                bad += 1
            procs[k] = start(k) if end - time.monotonic() > 1 else None
        if all(p is None for p in procs):
            break
    new = len(os.listdir(crash)) - crashes
    print(f"{name}: {secs} s, corpus {before} -> {len(os.listdir(corpus))}"
          + (f", {new} new crash file(s) in {crash}/" if new else "")
          + (f", {bad} run(s) ended badly without one (logs: "
             f"{logs[0][:-6]}.*.log)" if bad and not new else ""),
          flush=True)
    return new == 0 and not bad


def replay(name, state):
    corpus, _crash, seeds = dirs(name, state)
    n = len(os.listdir(corpus)) + sum(len(os.listdir(s)) for s in seeds)
    p = run(name, state, ["-runs=0", "-timeout=10", "-rss_limit_mb=2048",
                          corpus] + seeds,
            capture_output=True, text=True, errors="replace")
    if p.returncode != 0:
        tail = "\n".join((p.stdout + p.stderr).splitlines()[-30:])
        print(f"{name}: FAILED replaying {n} inputs\n{tail}", flush=True)
        return False
    print(f"{name}: {n} inputs replayed, clean", flush=True)
    return True


def merge(name, state):
    corpus, _crash, seeds = dirs(name, state)
    before = len(os.listdir(corpus))
    fresh = tempfile.mkdtemp(prefix=name + ".", dir=os.path.dirname(corpus))
    p = run(name, state, ["-merge=1", "-timeout=10", "-rss_limit_mb=2048",
                          fresh, corpus] + seeds,
            capture_output=True, text=True, errors="replace")
    if p.returncode != 0:
        shutil.rmtree(fresh)
        print(f"{name}: merge failed, corpus kept", flush=True)
        return False
    shutil.rmtree(corpus)
    os.rename(fresh, corpus)
    print(f"{name}: corpus {before} -> {len(os.listdir(corpus))}", flush=True)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("name", nargs="?", default="all")
    ap.add_argument("--time", type=int, default=60)
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() // 2))
    ap.add_argument("--repro")
    ap.add_argument("--replay", action="store_true")
    ap.add_argument("--merge", action="store_true")
    args = ap.parse_args()
    all_names = targets()
    names = all_names if args.name == "all" else [args.name]
    for n in names:
        if n not in all_names:
            sys.exit(f"no tools/fuzz/{n}.c (targets: {' '.join(all_names)})")
    state = state_dir()
    build(names)
    if args.repro:
        if len(names) != 1:
            sys.exit("--repro takes one NAME")
        return run(names[0], state, [os.path.abspath(args.repro)]).returncode
    ok = True
    for n in names:
        if args.replay:
            ok &= replay(n, state)
        elif args.merge:
            ok &= merge(n, state)
        else:
            ok &= fuzz(n, state, args.time, args.jobs)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
