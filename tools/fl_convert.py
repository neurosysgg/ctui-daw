#!/usr/bin/env python3
"""A folder of FL Studio projects into ctui-daw projects (session 90).

  tools/fl_convert.py SRC [DEST] [-j N] [--force] [--dry-run] [--bin PATH]

Every .flp under SRC, and every FL zip (one holding an .flp: FL's "zipped
loop package" with its samples), is imported with `ctui-daw import` into
DEST/NAME/ (project.json, samples/, plugins/, import.txt), SRC's
subfolders mirrored; a zip's project is also packed, `ctui-daw pack`, into
DEST/NAME.tar.gz beside its folder (the user's call: FL's package as a
.tar.gz). DEST defaults to config.json's "projects", else
~/Music/ctui-daw.

Left out: FL's Backup/ folders (its autosaves), zips without an .flp
(stems, a remix package's audio), empty files, and a bare .flp whose zip
is beside it (the zip has its samples). A project whose folder is there
already is skipped unless --force (which replaces only a folder holding
a project.json). What each import printed goes to DEST/.convert/NAME.log;
a line per project, then the totals.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def default_dest():
    xdg = os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
    try:
        with open(os.path.join(xdg, "ctui-daw", "config.json")) as f:
            at = json.load(f).get("projects")
        if isinstance(at, str) and at:
            return os.path.expanduser(at)
    except (OSError, ValueError):
        pass
    return os.path.expanduser("~/Music/ctui-daw")


def is_fl_zip(path):
    try:
        with zipfile.ZipFile(path) as z:
            return any(n.lower().endswith(".flp") for n in z.namelist())
    except (OSError, zipfile.BadZipFile):
        return False


def find(src):
    """(path, rel_dir, name, is_zip) for each project under src"""
    found = []
    for d, dirs, files in os.walk(src):
        dirs[:] = sorted(x for x in dirs
                         if x.lower() != "backup" and not x.startswith("."))
        rel = os.path.relpath(d, src)
        rel = "" if rel == "." else rel
        zips = {os.path.splitext(f)[0] for f in files
                if f.lower().endswith(".zip")}
        for f in sorted(files):
            p = os.path.join(d, f)
            stem, ext = os.path.splitext(f)
            ext = ext.lower()
            if ext not in (".flp", ".zip") or os.path.getsize(p) == 0:
                continue
            if ext == ".zip" and not is_fl_zip(p):
                continue
            if ext == ".flp" and stem in zips and is_fl_zip(
                    os.path.join(d, stem + ".zip")):
                continue
            # FL's own folder per project ("X/X.flp"): one level, not two
            at = os.path.dirname(rel) if os.path.basename(rel) == stem else rel
            found.append((p, at, stem, ext == ".zip"))
    return found


def convert(job, dest, binary, force, dry):
    path, rel, name, is_zip = job
    out = os.path.join(dest, rel, name)
    pkg = out + ".tar.gz"
    show = os.path.join(rel, name)
    if os.path.exists(out):
        if not force:
            return show, "there already, skipped", 0
        if not os.path.exists(os.path.join(out, "project.json")):
            return show, "a folder that isn't a project is there: left", 1
    if dry:
        return show, "would import" + (" and pack" if is_zip else ""), 0
    if os.path.exists(out):
        shutil.rmtree(out)
    logs = os.path.join(dest, ".convert")
    os.makedirs(logs, exist_ok=True)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    log = os.path.join(logs, show.replace("/", " - ") + ".log")
    t0 = time.time()
    with open(log, "w") as lf:
        # ctui's log (ctui.log) lands in the cwd: the logs' folder
        r = subprocess.run([binary, "import", path, out], stdout=lf,
                           stderr=subprocess.STDOUT, cwd=logs)
        if r.returncode != 0:
            return show, f"import failed (rc {r.returncode}): {log}", 1
        if is_zip:
            r = subprocess.run([binary, "pack", out, pkg], stdout=lf,
                               stderr=subprocess.STDOUT, cwd=logs)
            if r.returncode != 0:
                return show, f"pack failed (rc {r.returncode}): {log}", 1
    lines = 0
    try:
        with open(os.path.join(out, "import.txt")) as f:
            lines = sum(1 for _ in f)
    except OSError:
        pass
    size = sum(os.path.getsize(os.path.join(d, f))
               for d, _, fs in os.walk(out) for f in fs)
    what = f"{size / 1e6:.0f} MB, {lines} report lines"
    if is_zip:
        what += f", packed {os.path.getsize(pkg) / 1e6:.0f} MB"
    return show, f"{what} ({time.time() - t0:.1f} s)", 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src")
    ap.add_argument("dest", nargs="?")
    ap.add_argument("-j", "--jobs", type=int, default=4)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--bin", default=os.path.join(ROOT, "ctui-daw"))
    a = ap.parse_args()
    dest = os.path.abspath(os.path.expanduser(a.dest or default_dest()))
    jobs = find(a.src)
    print(f"{len(jobs)} projects under {a.src} -> {dest}")
    failed = 0
    with ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        for show, what, bad in ex.map(
                lambda j: convert(j, dest, a.bin, a.force, a.dry_run), jobs):
            failed += bad
            print(f"{'FAIL' if bad else '  ok'}  {show}: {what}", flush=True)
    print(f"{len(jobs) - failed} of {len(jobs)} done")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
