# ctui-daw

A DAW of our own, in C, for Linux: Ableton's Arrangement view, groups and
racks, sound design first, VST support eventually. Built on
[ctui](../ctui) (the screens, from d2 on) and
[c-µdsp](../c-µdsp) (the DSP: oscillators, the sampler voice, filters,
effects, analysis), with µOS's utracker as its starting point: this is
the Linux version, and the study for µOS's own DAW.

The plan, the pieces and the reasoning behind them: ctui-wm's
`notes/daw.md` (sessions 170 and 215). Where this repo stands:
`PLAN.md`; how it got here: `HISTORY.md`.

## State: d0

No screen yet. What's there is the headless engine and a command line:

- **The model** (`src/engine/model.h`): tracks in arranger order, group
  tracks that sum their children (nesting), a device chain per track
  with a mixer (volume, pan, mute, solo), racks holding parallel chains
  with zones (key, velocity, chain selector), racks in racks.
- **The plan** (`src/engine/plan.h`): the model compiled into a flat
  list of buffer operations and note routes, all memory allocated up
  front; rendering it allocates nothing and recurses nowhere (the
  realtime thread's from d1). Mute and solo the Ableton way.
- **Time**: 960 ticks a beat, the tempo an exact rational (no drift at
  any length); notes start on their exact frame whatever the block size.
- **The offline render** (`src/engine/render.h`): start to end plus a
  tail, faster than realtime (two minutes of the fixture in 38 ms).
- **µOS's utracker songs** (`.utrk`) import and render **bit-identical**
  to µOS's `tracker_core --export` (`tests/utrk_test.c` against the
  independent reference renderer in `tools/utrk_golden.py`), in every
  build: gcc and clang, SSE2 and AVX2, c-µdsp's scalar build, ASan.

```sh
ctui-daw render SONG.utrk OUT.wav [--tail-ms N] [--float]
ctui-daw tree SONG.utrk          # the tracks, chains and plan
```

## Build

```sh
git submodule update --init      # vendor/ctui, vendor/c-µdsp
make -j$(nproc)                  # ./ctui-daw
make test [T=NAME]               # tests/*_test.c, from tests/ (their data)
make SAN=1 test                  # ASan + UBSan (build-san/)
make BUILD=build-v3 ARCH=-march=x86-64-v3 test   # the vector paths at AVX2
make UDSP_DIR=../c-µdsp test     # against the c-µdsp checkout
make boundary                    # src/engine/ includes no I/O, no ctui
make format                      # clang-format our sources
tools/utrk_golden.py             # regenerate the goldens (numpy)
```

Needs a C11 compiler and libsndfile (the samples, the WAV out).

## Layout

```
src/engine/   the engine: headless, no I/O, no ctui (make boundary)
  tempo.c       ticks <-> frames, exact
  model.c       the project as edited (the UI side's)
  device.h      the device ABI (instruments, effects; racks)
  devices.c     the built-in devices over c-µdsp
  plan.c        the model compiled for rendering
  render.c      the offline transport
src/import/   other formats in: utrk.c (µOS's tracker), utrk/ (its
              song.c, lifted)
src/io/       files: wav.c (libsndfile)
src/main.c    the command line
tests/        *_test.c (daw_test.h), data/ (fixtures, goldens)
tools/        utrk_golden.py
vendor/       ctui, c-µdsp (submodules)
```

MIT (LICENSE).
