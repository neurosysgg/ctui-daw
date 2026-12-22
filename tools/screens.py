#!/usr/bin/env python3
"""ctui-daw's screens before and after a change, side by side.

  tools/screens.py [--rev REV] [--rev-cases] [--ctui DIR] [CASE...]

Runs build/bin/screens (tools/screens.c: a sandbox, the text tier, the
null driver, a scripted key run on vendor/ctui's pty harness) once per
CASE (arrange, devices, roll, starter, browser, audio, import, ...; default all) against two
builds of ctui-daw and diffs what
they showed, text and styles: REV's (default HEAD, built in a worktree
of its own, build/screens/wt/, kept between runs so only what changed
recompiles) and the checkout's (built first). A refactor that should
change nothing shows "same" for every case; what differs is printed as
a diff. Both sides run the checkout's runner (tools/screens.c's cases),
so a new case shows on the old build too; --rev-cases runs the old side
with REV's own runner instead, for a change to the cases themselves (a
row taller for all of them). The outputs stay in
build/screens/out/{old,new}/CASE.txt and CASE.style. --ctui DIR builds
both sides against a ctui checkout instead of vendor/ctui (a ctui change
tried before its submodule's bumped), in build-ctui/ of each. Taken from a
sibling project's.
"""
import argparse
import difflib
import os
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, "build", "screens")
WT = os.path.join(WORK, "wt")
RUNNER = os.path.join(ROOT, "build", "bin", "screens")
MAKE_VARS = []  # --ctui's
CASES = ["arrange", "devices", "roll", "starter", "browser", "audio", "import", "projects", "start", "templates", "library", "libplace", "inputs", "record", "midirec", "takes", "mixer", "returns", "retinto", "drumret", "automation", "export", "modulation", "lfo", "plugins", "fm", "menus", "tempo", "latency", "freeze", "bounce", "bands", "bandslp", "curve", "dynamics", "geq", "vocoder", "saturation", "gaintool", "transient", "delay", "reverb", "width", "multifx", "arp", "split", "nested", "midifx", "midiout", "external", "midiin", "sysex", "midifile", "midiexport", "info", "settings", "keys", "midirack", "convolver", "irswap", "fxmove", "sampswap", "granular", "rackmod", "wheel", "range", "time", "duck", "monitors", "select", "picks", "autosave", "cliplook", "moves", "search", "rollband", "rolllane", "rollexpr", "rollsysex", "intotrack", "colours", "lanezoom"]


def git(*argv, cwd=ROOT, check=True):
    return subprocess.run(["git"] + list(argv), cwd=cwd, check=check,
                          capture_output=True, text=True).stdout.strip()


def worktree(rev):
    """WT at rev, its submodules cloned from the checkout's (shared
    objects: nothing fetched from the network)"""
    sha = git("rev-parse", "--verify", rev + "^{commit}")
    if not os.path.exists(os.path.join(WT, ".git")):
        os.makedirs(WORK, exist_ok=True)
        git("worktree", "add", "--detach", WT, sha)
    else:
        git("checkout", "-q", "--detach", "--force", sha, cwd=WT)
    tree = subprocess.run(["git", "ls-tree", "-r", "-z", sha], cwd=ROOT,
                          check=True, capture_output=True).stdout
    for entry in tree.decode().split("\0"):
        if not entry:
            continue
        meta, path = entry.split("\t", 1)
        _mode, kind, pin = meta.split()
        if kind != "commit":
            continue
        src, dst = os.path.join(ROOT, path), os.path.join(WT, path)
        if not os.path.exists(os.path.join(dst, ".git")):
            shutil.rmtree(dst, ignore_errors=True)
            subprocess.run(["git", "clone", "-q", "--shared", "--no-checkout",
                            src, dst], check=True)
        if git("cat-file", "-t", pin, cwd=dst, check=False) != "commit":
            git("fetch", "-q", src, cwd=dst, check=False)
        git("checkout", "-q", "--detach", "--force", pin, cwd=dst)
    return sha


def build(where, label, *more):
    t0 = time.monotonic()
    # the plugins' helper too: the "plugins" case finds it beside ctui-daw
    p = subprocess.run(["make", "-s", f"-j{os.cpu_count()}", *MAKE_VARS,
                        "ctui-daw", "ctui-daw-vst3", *more],
                       cwd=where, capture_output=True, text=True,
                       check=False)
    if p.returncode != 0:
        sys.exit(f"{label}: build failed\n{p.stderr[-3000:]}")
    print(f"{label}: built ({time.monotonic() - t0:.0f} s)", flush=True)


def run_side(case, binary, out, runner=None):
    """case's dumps into out/CASE.txt and .style; a failed wait is in the
    dump (and so in the diff), told here too"""
    os.makedirs(out, exist_ok=True)
    t0 = time.monotonic()
    p = subprocess.run([runner or RUNNER, "-o", out, binary, case],
                       stderr=subprocess.PIPE, check=False, env=CASE_ENV)
    if p.returncode != 0:
        print(f"{case} with {binary}: exit {p.returncode}\n"
              f"{p.stderr.decode(errors='replace')}", end="", flush=True)
    return time.monotonic() - t0


def read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except FileNotFoundError:
        return ""


# the cases run the text tier: nothing of the terminal or desktop this
# runs in (ctui takes TERM_PROGRAM=ctui-term or a kitty's window id as
# kitty, a ctui-term pane's link or ctui-host as its screen)
CASE_ENV = {k: v for k, v in os.environ.items()
            if k not in ("TERM_PROGRAM", "TERM_PROGRAM_VERSION",
                         "KITTY_WINDOW_ID", "CTUI_TERM_LINK",
                         "CTUI_WM_HOST_SOCKET")}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("cases", nargs="*", metavar="CASE")
    ap.add_argument("--rev", default="HEAD")
    ap.add_argument("--ctui", metavar="DIR")
    ap.add_argument("--rev-cases", action="store_true",
                    help="the old side run by REV's own tools/screens.c")
    args = ap.parse_args()
    global RUNNER
    if args.ctui:
        MAKE_VARS.extend([f"CTUI_DIR={os.path.abspath(args.ctui)}",
                          "BUILD=build-ctui"])
        RUNNER = os.path.join(ROOT, "build-ctui", "bin", "screens")
    for c in args.cases:
        if c not in CASES:
            sys.exit(f"no case {c} (cases: {' '.join(CASES)})")
    todo = args.cases or CASES

    sha = worktree(args.rev)
    print(f"old: {args.rev} ({sha[:9]}) in {os.path.relpath(WT, ROOT)}/")
    rel = os.path.relpath(RUNNER, ROOT)
    build(WT, "old", *([rel] if args.rev_cases else []))
    build(ROOT, "new", rel)
    old_runner = os.path.join(WT, rel) if args.rev_cases else None
    differ = 0
    for case in todo:
        old = os.path.join(WORK, "out", "old")
        new = os.path.join(WORK, "out", "new")
        t = run_side(case, os.path.join(WT, "ctui-daw"), old, old_runner)
        t += run_side(case, os.path.join(ROOT, "ctui-daw"), new)
        dumps = read(os.path.join(new, case + ".txt")).count("\n" + "-" * 100)
        shown = []
        for ext in (".txt", ".style"):
            a = read(os.path.join(old, case + ext))
            b = read(os.path.join(new, case + ext))
            if a != b:
                d = difflib.unified_diff(a.splitlines(), b.splitlines(),
                                         "old/" + case + ext,
                                         "new/" + case + ext, lineterm="",
                                         n=1)
                shown += list(d)[:60]
        if not shown:
            print(f"{case}: same ({dumps} screens, {t:.0f} s)", flush=True)
            continue
        differ += 1
        print(f"{case}: differs ({t:.0f} s)")
        print("\n".join(shown))
    print(f"outputs in {os.path.relpath(WORK, ROOT)}/out/")
    return 1 if differ else 0


if __name__ == "__main__":
    sys.exit(main())
