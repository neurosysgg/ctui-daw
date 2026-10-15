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

## State: d2a

No screen yet (d2). What's there is the engine, playing live or
offline, and a command line:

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
- **Devices** (`src/engine/device.h`): an ABI shaped after VST3's
  processor -- notes and parameter changes at their frames inside
  process(), the transport context, latency and tail -- and a parameter
  model (stable ids, linear / log / list scales, a knob's 0..1, text
  both ways); devices glide their own parameters.
- **Time**: a tempo map (steps, a meter per segment) over the same
  exact rationals.
- **The offline render** (`src/engine/render.h`): start to end plus a
  tail, faster than realtime (two minutes of the fixture in 38 ms).
- **The realtime engine** (`src/engine/engine.h`): a song (plan + score)
  handed to the realtime thread by pointer through a command ring, the
  old one handed back to be freed; device instances kept across edits
  (a delay's tail, a held note survive); play / stop / locate, a loop, a
  metronome on the tempo map, peak and RMS meters per track, the state
  out through a seqlock. It plays a song to the offline render's bits,
  edits swapped in mid-play included. The realtime side never
  allocates or locks: the suites run it with the allocator and the
  mutexes wrapped (`tests/rt_guard.h`).
- **Drivers** (`src/io/driver.h`): PipeWire (a playback `pw_stream`; a small
  quantum asked for only while playing, the desktop's given back when
  stopped; FTZ / DAZ on its thread) and a null one (the tests).
- **µOS's utracker songs** (`.utrk`) import and render **bit-identical**
  to µOS's `tracker_core --export` (`tests/utrk_test.c` against the
  independent reference renderer in `tools/utrk_golden.py`), in every
  build: gcc and clang, SSE2 and AVX2, c-µdsp's scalar build, ASan.

```sh
ctui-daw render SONG.utrk OUT.wav [--tail-ms N] [--float]
ctui-daw tree SONG.utrk          # the tracks, chains and plan
ctui-daw play SONG.utrk [--driver pipewire|null] [--quantum N]
                        [--loop BAR-BAR] [--metronome] [--seconds S]
```

`play` takes keys on a terminal: space play / stop, `0` to the start,
`,` `.` a bar back / on, `l` the loop, `m` the click, `q` quit; its
status line shows bar.beat.tick, time, the quantum, load, xruns and the
master's peaks.

## Build

```sh
git submodule update --init      # vendor/ctui, vendor/c-µdsp
make -j$(nproc)                  # ./ctui-daw
make test [T=NAME]               # tests/*_test.c, from tests/ (their data)
make SAN=1 test                  # ASan + UBSan (build-san/; tools/lsan.supp)
make TSAN=1 test                 # ThreadSanitizer (build-tsan/)
make test-pw                     # the PipeWire driver's cases, on a PipeWire
                                 # of their own (tools/pw-private.sh)
make BUILD=build-v3 ARCH=-march=x86-64-v3 test   # the vector paths at AVX2
make UDSP_DIR=../c-µdsp test     # against the c-µdsp checkout
make boundary                    # src/engine/ includes no I/O, no ctui
make format                      # clang-format our sources
tools/utrk_golden.py             # regenerate the goldens (numpy)
```

Needs a C11 compiler, libsndfile (the samples, the WAV out) and
libpipewire.

## Layout

```
src/engine/   the engine: headless, no I/O, no ctui (make boundary)
  tempo.c       ticks <-> frames, exact; the tempo map
  model.c       the project as edited (the UI side's)
  device.h      the device ABI (instruments, effects; racks)
  devices.c     the built-in devices over c-µdsp
  plan.c        the model compiled for rendering (instances kept)
  score.c       the notes stamped with their frames
  render.c      the offline transport
  engine.c      the realtime one: songs swapped, transport, meters
  ring.c        the SPSC ring; seqlock.h the state out
src/import/   other formats in: utrk.c (µOS's tracker), utrk/ (its
              song.c, lifted)
src/io/       files: wav.c (libsndfile); drivers: driver.c (+ null),
              pw.c (PipeWire)
src/main.c    the command line
tests/        *_test.c (daw_test.h, rt_guard.h), data/ (fixtures, goldens)
tools/        utrk_golden.py, pw-private.sh (+ .conf), lsan.supp
vendor/       ctui, c-µdsp (submodules)
```

MIT (LICENSE).
