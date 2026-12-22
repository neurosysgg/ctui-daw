#!/usr/bin/env python3
"""Windows' bits against Linux's: the kit for a Windows machine, and what
comes back compared.

  winbits.py kit [PACKAGE.tar.gz...]
        build the kit (build/winbits/kit/, winbits-kit.zip): libm_bits.exe
        (tools/libm_bits.c: UCRT's libm, this machine's hashes in it),
        ctui-daw.exe (make WIN=1, vulkan-1.dll loaded at its first call: a
        machine with no Vulkan hasn't got it, and it wouldn't start) and the
        projects' packages with this machine's renders' hashes, run.bat to
        run it all. Without packages: DEFAULT_PACKAGES from
        ~/Music/ctui-daw, and tools/genproj.c's songs (our own synths,
        which the user's projects leave to plugins)
  winbits.py wine
        the kit's programs under wine (our own prefix): libm_bits.exe, and
        each package unpacked, rendered and hashed as run.ps1 does
  winbits.py compare A B
        two libm_bits OUT files: per function, how many results differ and
        by how many ulps (the kit's reference is build/winbits/linux.bin)
  winbits.py renders DIR
        the renders brought back (work\\*.wav) against this machine's: how
        many samples differ, the largest difference and the difference's
        level under the song's

The renders play without plugins on both sides (Windows hosts none yet):
here VST3_PATH and the wine bridge are turned off and the scan's cache is
an empty one. A render's hash is SHA-256 over its data chunk: the float
WAV's PEAK chunk holds the time it was written.
"""

import array
import collections
import concurrent.futures
import hashlib
import math
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "tools" / "libm_bits.c"
OUT = ROOT / "build" / "winbits"
FLAGS = ["-O2", "-fno-builtin", "-ffp-contract=off", "-std=c11", "-Wall"]
WINEPREFIX = pathlib.Path.home() / ".cache" / "ctui-daw" / "winhost"
VULKAN_DEF = next(
    (WINEPREFIX.parent / "mingw" / "src").glob("Vulkan-Loader-*/loader/vulkan-1.def"),
    None,
)
PROJECTS = pathlib.Path.home() / "Music" / "ctui-daw"
# small ones, four with FLAC samples
DEFAULT_PACKAGES = [
    "alien house.tar.gz",
    "178 mcdonalds DnB.tar.gz",
    "physically modelled riddim.tar.gz",
    "20260623 sound design.tar.gz",
    "future bass 140 ID.tar.gz",
    "neuro.SYS - BASSTI BATTLE SEISMIC CHARGE.tar.gz",
]

JOBS = 4  # renders side by side, each on threads of its own
GENRES = ["dubstep", "house", "dnb"]  # tools/genproj.c's

RUN_BAT = r"""@echo off
rem winbits: writes results.txt and results.bin beside this file.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1"
echo.
echo Done: send back results.txt, results.bin and the .wav files in work.
pause
"""

RUN_PS1 = r"""# winbits: UCRT's libm, then each project rendered, against Linux's.
# PowerShell 5.1 (Windows 10's own): every line through Say, one encoding.
$ErrorActionPreference = 'Continue'
Set-Location $PSScriptRoot
$out = Join-Path $PSScriptRoot 'results.txt'
if (Test-Path $out) { Remove-Item -Force $out }

function Say($text) {
  Write-Host $text
  $text | Out-File -FilePath $out -Append -Encoding utf8
}

function DataHash($path) {
  if (-not (Test-Path -LiteralPath $path)) { return 'no-file' }
  $b = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $path).Path)
  [int64]$i = 12
  while ($i + 8 -le $b.Length) {
    $id = [Text.Encoding]::ASCII.GetString($b, [int]$i, 4)
    [int64]$n = [BitConverter]::ToUInt32($b, [int]$i + 4)
    if ($id -eq 'data') {
      $len = [Math]::Min($n, [int64]$b.Length - $i - 8)
      $sha = [Security.Cryptography.SHA256]::Create()
      $h = $sha.ComputeHash($b, [int]$i + 8, [int]$len)
      return ([BitConverter]::ToString($h)).Replace('-', '').ToLower()
    }
    $i += 8 + $n + ($n -band 1)
  }
  return 'no-data'
}

foreach ($line in (& .\libm_bits.exe results.bin)) { Say $line }
$expect = @{}
foreach ($line in Get-Content -Encoding UTF8 expected.txt) {
  $f = $line -split "`t"
  if ($f.Count -ge 2) { $expect[$f[0]] = $f[1] }
}
Say ''
Say 'renders, without plugins (as on Linux for the reference):'
New-Item -ItemType Directory -Force work | Out-Null
$v = (& .\ctui-daw.exe --version 2>&1) -join ' '
if ($LASTEXITCODE -ne 0) {
  Say ('ctui-daw.exe does not start (exit 0x{0:X8}): nothing rendered. {1}' -f $LASTEXITCODE, $v)
  exit 1
}
Say $v
$same = 0; $all = 0; $failed = 0
foreach ($p in Get-ChildItem projects -Filter *.tar.gz | Sort-Object Name) {
  $name = $p.Name -replace '\.tar\.gz$', ''
  $dir = Join-Path 'work' $name
  $wav = Join-Path 'work' "$name.wav"
  if (Test-Path -LiteralPath $dir) { Remove-Item -LiteralPath $dir -Recurse -Force }
  if (Test-Path -LiteralPath $wav) { Remove-Item -LiteralPath $wav -Force }
  $u = (& .\ctui-daw.exe unpack $p.FullName $dir 2>&1) -join ' '
  $ue = $LASTEXITCODE
  $r = (& .\ctui-daw.exe render $dir $wav --float 2>&1) -join ' '
  $re = $LASTEXITCODE
  $h = DataHash $wav
  $all++
  if ($h -like 'no-*') { $failed++; $v = 'FAILED (not a comparison)' }
  elseif ($h -eq $expect[$name]) { $same++; $v = 'same as Linux' }
  else { $v = 'DIFFERS from Linux' }
  Say "$name`t$h`t$v"
  if ($h -like 'no-*') { Say "  unpack (exit $ue): $u"; Say "  render (exit $re): $r" }
}
Say ''
Say "$same of $all renders the same bits as Linux, $failed failed."
Say "windows: $([Environment]::OSVersion.VersionString)"
"""

README = """winbits: Windows' own C runtime (UCRT) against Linux's, bit for bit.

1. Unzip this folder anywhere on the Windows machine (not under wine).
   The renders take a few hundred MB more in work\\.
2. Double-click run.bat (or run it from a cmd window). First the libm
   check (about a second: a line per function, "same as Linux (glibc)" or
   "DIFFERS"), then each project in projects\\ unpacked and rendered
   (a minute or so each): "same as Linux" or "DIFFERS from Linux".
3. Send back results.txt, results.bin (about 13 MB) and the .wav files in
   work\\ from this folder. work\\ can go afterwards.

Nothing is installed; nothing outside this folder is written but
ctui-daw's own cache and config folders under your AppData, if it
makes them. The programs need the Universal C Runtime, part of Windows 10
and later.
"""


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), file=sys.stderr)
    return subprocess.run(cmd, check=True, **kw)


def data_hash(path):
    """SHA-256 of a WAV's data chunk, as run.ps1's DataHash."""
    b = pathlib.Path(path).read_bytes()
    i = 12
    while i + 8 <= len(b):
        cid, n = b[i : i + 4], struct.unpack("<I", b[i + 4 : i + 8])[0]
        if cid == b"data":
            return hashlib.sha256(b[i + 8 : i + 8 + n]).hexdigest()
        i += 8 + n + (n & 1)
    return "no-data"


def read(path):
    """A libm_bits OUT file: (header lines, n, {name: (hash, [low16...])})."""
    data = pathlib.Path(path).read_bytes()
    pos = 0

    def line():
        nonlocal pos
        end = data.index(b"\n", pos)
        s = data[pos:end].decode("utf-8", "replace")
        pos = end + 1
        return s

    magic = line().split()
    if magic[:2] != ["libm_bits", "1"]:
        sys.exit(f"{path}: not a libm_bits file")
    n, nfn = int(magic[2]), int(magic[3])
    head = [line(), line()]
    fns = {}
    for _ in range(nfn):
        _, name, h = line().split()
        raw = data[pos : pos + 2 * n]
        pos += 2 * n
        fns[name] = (h, memoryview(raw).cast("H"))
    return head, n, fns


def compare(a_path, b_path):
    ha, n, a = read(a_path)
    hb, nb, b = read(b_path)
    if n != nb:
        sys.exit("the files' input counts differ")
    print(f"A: {a_path}\n   " + "\n   ".join(ha))
    print(f"B: {b_path}\n   " + "\n   ".join(hb))
    print(f"\n{n} inputs per function; ulps are B - A\n")
    print(f"{'function':8} {'differ':>8} {'%':>7}  ulps")
    differ = 0
    for name, (h, la) in a.items():
        if name not in b:
            print(f"{name:8} missing in B")
            continue
        hb_, lb = b[name]
        if h == hb_:
            print(f"{name:8} {0:8} {0:7.3f}  same bits")
            continue
        hist = collections.Counter()
        for x, y in zip(la, lb, strict=True):
            if x != y:
                d = (y - x) & 0xFFFF
                hist[d - 0x10000 if d >= 0x8000 else d] += 1
        k = sum(hist.values())
        differ += 1
        spread = ", ".join(f"{u:+d}: {c}" for u, c in sorted(hist.items())[:8])
        if len(hist) > 8:
            spread += ", ..."
        print(f"{name:8} {k:8} {100 * k / n:7.3f}  {spread}")
    print(f"\n{differ} of {len(a)} functions differ.")


def samples(path):
    """A float WAV's data chunk, as floats."""
    b = pathlib.Path(path).read_bytes()
    i = 12
    while i + 8 <= len(b):
        cid, n = b[i : i + 4], struct.unpack("<I", b[i + 4 : i + 8])[0]
        if cid == b"data":
            return array.array("f", b[i + 8 : i + 8 + n // 4 * 4])
        i += 8 + n + (n & 1)
    sys.exit(f"{path}: no data chunk")


def renders(folder):
    for a_path in sorted((OUT / "work").glob("*.wav")):
        b_path = pathlib.Path(folder) / a_path.name
        if not b_path.exists():
            print(f"{a_path.stem}\tnot in {folder}")
            continue
        a, b = samples(a_path), samples(b_path)
        if len(a) != len(b):
            print(f"{a_path.stem}\tlengths differ: {len(a)}, {len(b)}")
            continue
        d = [y - x for x, y in zip(a, b, strict=True) if x != y]
        if not d:
            print(f"{a_path.stem}\tsame samples")
            continue
        under = 10 * math.log10(
            sum(x * x for x in d) / (sum(x * x for x in a) or 1e-300)
        )
        print(
            f"{a_path.stem}\t{100 * len(d) / len(a):.2f} % differ, at most "
            f"{max(map(abs, d)):.3g}, {under:.1f} dB against the song"
        )


def no_plugins_env():
    """This machine's render as Windows' plays it: no plugins at all."""
    empty, cache = OUT / "no-vst3", OUT / "no-cache"
    empty.mkdir(parents=True, exist_ok=True)
    cache.mkdir(parents=True, exist_ok=True)
    return dict(
        os.environ, VST3_PATH=str(empty), CTUI_DAW_WINE="off", XDG_CACHE_HOME=str(cache)
    )


def libm_part(k):
    native = OUT / "libm_bits"
    run(["cc", *FLAGS, "-o", native, SRC, "-lm"])
    proc = run([native, OUT / "linux.bin"], capture_output=True, text=True)
    hashes = []
    for ln in proc.stdout.splitlines():
        parts = ln.split()
        if len(parts) == 2 and len(parts[1]) == 16:
            hashes.append(f"0x{parts[1]}u")
    ref = OUT / "ref.h"
    ref.write_text(
        "/* winbits.py kit: this machine's hashes (Linux, glibc). */\n"
        '#define REF_NAME "Linux (glibc)"\n'
        "static const uint64_t ref_hash[] = {\n  " + ",\n  ".join(hashes) + "\n};\n"
    )
    run(
        [
            "clang",
            "--target=x86_64-w64-mingw32",
            *FLAGS,
            "-static",
            f'-DLIBM_BITS_REF="{ref}"',
            "-o",
            k / "libm_bits.exe",
            SRC,
        ]
    )


def render_part(k, packages):
    make = ["make", "-C", ROOT, f"-j{os.cpu_count()}"]
    lib = OUT / "libvulkan-delay.a"
    dlltool = "x86_64-w64-mingw32-dlltool"
    run([dlltool, "-D", "vulkan-1.dll", "-d", VULKAN_DEF, "-y", lib])
    (ROOT / "ctui-daw.exe").unlink(missing_ok=True)
    libs = f"HOST_LIBS={lib} -ldelayimp -lgdi32"
    run([*make, "WIN=1", libs, "ctui-daw.exe"])
    # moved: `make WIN=1` would take this one for its own
    shutil.move(ROOT / "ctui-daw.exe", k / "ctui-daw.exe")
    run([*make, "ctui-daw", "build/bin/genproj"])
    (k / "projects").mkdir()
    work = OUT / "work"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir()
    env = no_plugins_env()
    if not packages:
        gen = OUT / "gen"
        if gen.exists():
            shutil.rmtree(gen)
        gen.mkdir()
        run([ROOT / "build/bin/genproj", gen, *GENRES], stdout=subprocess.DEVNULL)
        packages = list(DEFAULT_PACKAGES)
        for g in GENRES:
            packages.append(gen / f"genproj {g}.tar.gz")
            run([ROOT / "ctui-daw", "pack", gen / g, packages[-1]], env=env)

    def one(pkg):
        pkg = pathlib.Path(pkg)
        if not pkg.is_absolute():
            pkg = PROJECTS / pkg
        name = pkg.name.removesuffix(".tar.gz")
        shutil.copy(pkg, k / "projects" / pkg.name)
        run([ROOT / "ctui-daw", "unpack", pkg, work / name], env=env)
        wav = work / f"{name}.wav"
        run([ROOT / "ctui-daw", "render", work / name, wav, "--float"], env=env)
        if not any(samples(wav)):
            sys.exit(f"{name}: its render is silent, a comparison of nothing")
        return f"{name}\t{data_hash(wav)}\n"

    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        lines = list(pool.map(one, packages))
    (k / "expected.txt").write_text("".join(lines), encoding="utf-8")


def kit(packages):
    OUT.mkdir(parents=True, exist_ok=True)
    k = OUT / "kit"
    if k.exists():
        shutil.rmtree(k)
    k.mkdir()
    libm_part(k)
    render_part(k, packages)
    (k / "run.bat").write_bytes(RUN_BAT.replace("\n", "\r\n").encode())
    (k / "run.ps1").write_bytes(RUN_PS1.replace("\n", "\r\n").encode("utf-8-sig"))
    (k / "README.txt").write_bytes(README.replace("\n", "\r\n").encode())
    z = OUT / "winbits-kit.zip"
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as f:
        for p in sorted(k.rglob("*")):
            f.write(p, f"winbits-kit/{p.relative_to(k)}")
    print(f"kit: {k}\nzip: {z} ({z.stat().st_size >> 20} MB)")
    print(f"reference: {OUT / 'linux.bin'}")


def wine():
    """The kit's steps under wine (no PowerShell there: run.ps1's in here)."""
    env = dict(
        os.environ,
        WINEPREFIX=str(WINEPREFIX),
        WINEDEBUG="-all",
        WINEDLLOVERRIDES="winedbg.exe=d",
    )
    k = OUT / "kit"
    run(["wine", k / "libm_bits.exe", OUT / "wine.bin"], env=env, cwd=k)
    expect = dict(
        ln.rstrip("\n").split("\t")[:2]
        for ln in (k / "expected.txt").read_text(encoding="utf-8").splitlines()
    )
    work = OUT / "wine-work"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir()

    def one(pkg):
        name = pkg.name.removesuffix(".tar.gz")
        run(["wine", k / "ctui-daw.exe", "unpack", pkg, work / name], env=env)
        wav = work / f"{name}.wav"
        run(
            ["wine", k / "ctui-daw.exe", "render", work / name, wav, "--float"], env=env
        )
        h = data_hash(wav) if wav.exists() else "no-file"
        same = h == expect.get(name)
        verdict = "same as Linux" if same else "DIFFERS from Linux"
        print(f"{name}\t{h[:16]}\t{verdict}", flush=True)
        return same

    with concurrent.futures.ThreadPoolExecutor(JOBS) as pool:
        same = sum(pool.map(one, sorted((k / "projects").glob("*.tar.gz"))))
    print(f"{same} of {len(expect)} renders the same bits as Linux.")


def main():
    args = sys.argv[1:]
    if args[:1] == ["kit"]:
        kit(args[1:])
    elif args == ["wine"]:
        wine()
    elif len(args) == 2 and args[0] == "renders":
        renders(args[1])
    elif len(args) == 3 and args[0] == "compare":
        compare(args[1], args[2])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
