# Performance

How fast the engine is, how that's measured, and what the measurements can't
tell you. The full studies, with every table and every mistake, are in
[`notes/`](../notes/): daw-perf.md, daw-compare.md, daw-threads.md,
dsp-cache.md and self-improving.md.

All figures are from one machine: an AMD Ryzen 7 5800X (Zen 3, 8 cores, 16
threads) on Linux, gcc, the default x86-64-v3 (AVX2) build, with the desktop
in use meanwhile. Other machines will differ. Treat these as one honest data
point, not a benchmark suite.

## The engine on a 48-track song

`tools/genproj.c` makes three songs (dubstep, house, drum & bass) laid out the
way a real one is: 48 tracks in five groups and four returns, about 140
devices on the tracks (an EQ on nearly every one), racks with macros and
random and LFO modulators, six sidechains keyed by the kick, multiband
squashes on the basses, reverbs and a convolver, 26 automation lanes, and
warped audio clips. They needn't sound good, only cost what a real song does.
They're drawn from a fixed seed, so they're the same bytes on every run.

`tools/dawbench.c` renders a song one quantum at a time, the way the realtime
thread plays it, and times each block. `make bench` makes the songs and runs
it. Measured 2026-11-27, best of 3 runs:

| block (deadline) | threads | % of a core | block median | p99 | worst | late blocks |
| --- | --- | --- | --- | --- | --- | --- |
| 256 (5.33 ms) | 1 | 10.9-11.3 % | 0.58-0.60 ms | 0.79-0.81 ms | 2.4-2.8 ms | 0 |
| 256 (5.33 ms) | 4 | 3.8-3.9 % | 0.20 ms | 0.34 ms | 0.9-1.5 ms | 0 |
| 64 (1.33 ms) | 1 | 12.7-13.2 % | 0.17 ms | 0.33-0.34 ms | 2.3-3.0 ms | 1 per song |
| 64 (1.33 ms) | 4 | 5.5-5.6 % | 0.07 ms | 0.22 ms | 0.96-1.25 ms | 0 |

The one late block at 64 frames on one thread is block 0, the first pass over
a cold plan. All three songs, at both block sizes and both thread counts,
render to the same hash: the output doesn't depend on how it was cut up or
spread out. The SSE2 build gives the same hashes at 13.3-13.8 % of a core.

## Same bits, so optimizing is safe

Every render is the same bits on every compiler, build, block size and thread
count ([philosophy.md](philosophy.md)), so an optimization has a
pass/fail test: the hash of every song stays put, or the change is wrong.

That's how the engine went from **22.3 % to 16.5 % of a core** on these songs
with the same compiler and flags, and then to **10.3-10.6 %** once x86-64-v3
became the default build. Every step left the render hashes unchanged. Most of
it came from finding where the time really went (`make PROFILE=1` times every
device instance and every step of the plan) and was often not what was
guessed:

- **The EQ.** It already skipped flat bands. The cost was latency: seven
  filter sections in a row, each waiting about 17 cycles for the one before it.
  The sections now run as a *wavefront* through vector lanes: section 2 works
  on sample *n* while section 1 works on sample *n+1*. Each lane still does the
  scalar code's operations in the scalar order, so the bits don't move. It got
  2.9x faster.
- **The delay.** It went from a frame at a time to a chunk at a time, cut so
  that nothing a chunk reads is written within it: 1.75x faster, the same bits.
- **The saturator.** Settled blocks run its curve through vector lanes: 2.5x.

A later round (session 109) took the three built-in devices still slower than
the plugins they replace (below), and some of the costliest, and rewrote
their hot loops the same way. The transient shaper went 3.3x faster, the
bitcrusher 2x, the reverb 1.4x. A corpus of real projects still hashes the
same.

### What vectors are worth

With fused multiply-add off (it would change the bits between builds), AVX2
earns its keep on vector-friendly kernels. Per device instance, the slowdown
of the SSE2 build and of a scalar build compared with AVX2:

| device | SSE2 | scalar |
| --- | --- | --- |
| EQ | 1.95x | 7.8x |
| Dynamics | 1.28x | 2.3x |
| Reverb | 1.03x | 2.3x |
| Convolver | 1.08-1.14x | 1.9-2.2x |
| Saturator | 1.00x | 1.04x |

On whole songs, SSE2 is 5-10 % slower than AVX2 and scalar 29-49 % slower.

## Threads

A project compiles into a flat list of operations over numbered buffers. On
several threads, tracks that don't depend on each other run at the same time,
and a group runs once its tracks are done. The sums still happen in track
order, so the bits don't change. The thread count adapts to the load, and
tracks that aren't being monitored can be rendered up to 50 ms ahead of the
realtime cycle.

On the songs above, 4 threads cut the time per block by 2.8-2.9x at 256
frames.
In the headroom test below, a chain of four devices scaled 6.2x on 8 cores. A
real song's speedup is capped by its longest chain of dependent work: one
long snare chain held one test project to about 2.5x.

## Against the plugins it replaces

The FL Studio import swaps a set of third-party plugins for ctui-daw's own
devices (names and details in notes/vst-replace.md). Session 108 measured
both sides. Each real plugin was hosted under wine and timed inside its own
`process()` call; ours was timed through the bench.

- **Is it the same work?** 250 of the plugins' states were played through
  both. In 230 of them, our device's level change was within ±2 dB of the real
  plugin's. The 20 that weren't are known fidelity gaps, listed in the note.
- **Per instance:** the real plugin cost 1.04x to 15.8x what ours did for 17 of
  20 plugins. For three, ours was slower, and session 109 made all three faster
  than the originals.
- **Eight real songs, live,** imported both ways (ours, and the real plugins
  kept): ours used 15-40 % less CPU in 6 of 8 and under half the memory, and
  needed 1.6-2x less CPU offline. The real plugins' worst cycles were shorter,
  because they run in their own processes outside our thread pool.
- **The wine bridge itself:** a test plugin, 64 instances, native against
  through wine: 4.9 % against 4.8 % of a core. The crossing costs nothing
  measurable. Each Windows plugin's process costs memory, though: about 150 MB
  for a light one.

These are labelled for what they are: the real plugins ran as Windows builds
under wine, the way they'd run on Linux. No comparison against another DAW has
been made yet. One with Bitwig Studio is planned in notes/daw-compare.md and
hasn't been run, so nothing here says ctui-daw is faster than any other DAW.

## Headroom

The headline for live use: identical tracks added until the first late cycle
(PipeWire's own profiler decides what's late), at 128 frames, 4 threads:

| each track | tracks |
| --- | --- |
| a sawtooth, no devices | 7168 |
| EQ | 2176-2816 |
| dynamics | 2816 |
| delay | 1472 |
| reverb | 608 |
| convolver, 2 s impulse | 64 |
| EQ, dynamics, saturator and delay | 320 (544 on 8 threads) |

Repeated searches vary by up to ~25 %, so smaller differences mean nothing.

## How it's measured

- **Black-box meters for anything live:** `pw-profiler` and `pw-top` (each
  client's wait and busy time per cycle), `/proc` per thread over the whole
  process tree, plugin helpers included. The scripts are in `tools/`:
  `pw_meter.py` and `plugin_cost.py`.
- **A private PipeWire** (`tools/pw-private.sh`): a dummy driver and a null
  sink, so nothing reaches the desktop's audio.
- **Every synthetic device checked against dry first,** after a first round
  measured a convolver with an empty impulse response.
- **Noise stated:** repeats, fixed CPU governor, the spread given.
- **Mistakes kept:** when a figure turns out wrong, the note says so, voids it
  and keeps the record. One benchmark had pinned all of a song's plugin helpers
  to one core. Another found that ctui-daw's own xrun counter can't be trusted
  (below).

## What it doesn't do well yet

- **The xrun counter on the transport bar can miss late cycles.** It counts
  PipeWire's driver xruns, which a client running late doesn't always raise.
  On the dummy driver, 270 overloaded runs showed 0. Not checked on real
  hardware yet. To know for sure, use `pw-top` or `pw-profiler`.
- **Convolvers fail on spikes, not load.** Every instance's long FFT stage
  falls on the same cycle: at 128 frames, 64 of them use about half a core, but
  their worst cycles reach the deadline. Staggering them is planned.
- **The first block after pressing play** finds the plan cold: 1-2 ms, past a
  32- or 64-frame deadline once.
- **One Windows process per plugin** costs memory; groups of plugins sharing a
  process are being considered.
