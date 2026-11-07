# ctui-daw's working set: caches and wider vectors

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Session 93: a short note from a web chat ("DSP Cache &
Vectorization Design Notes": keep the realtime working set in L1/L2,
AVX-512 where there is one), taken as outside advice and refined against
what ctui-daw and c-µdsp are. The cache half is the part wanted now; the
AVX-512 half (k4-k5) waits until the dedicated server is decided.
k0-k2 measured in the same session (below, "What k0-k2
measured"), with perf counters, the 35 test projects and Serum 2's
helpers after it ("What perf, the projects and Serum 2 said"); nothing
of the engine changed but dawbench's measuring.

The short version: most of what the note proposes ctui-daw already does
(depth-first chains, one buffer in place per chain, copies only at forks,
state per instance). Measured: a block finding the caches cold costs
~120-155 us more whatever its size; live, at 256 frames, a cycle is
~21 % slower than back to back -- and perf says that's **mostly the
clock**, not the caches: the core sleeps between cycles and wakes at
~3.9 GHz instead of 4.6, the data caches survive (~2.5 % of a core in
all; at 64 frames nearly nothing). The two fixes the note's reading
suggested -- the buffers' stride, tasks kept on one thread -- measured
no gain and a loss; both left out. What the test projects showed
instead: their convolvers' state (up to 79 MB a project) is past any
cache, and the long stage's whole multiply-add in one block makes a
2.5-4 ms block every 4096 frames -- past a 64-frame quantum's deadline
on any number of threads (k6).

## The machines

| | here: Ryzen 7 5800X | planned: Ryzen 7 9700X |
|---|---|---|
| core | Zen 3, 8 cores / 16 threads | Zen 5, 8 / 16 |
| vectors | AVX2 (256-bit), FMA | AVX-512 on a full 512-bit datapath (desktop Zen 5; Zen 4 split it in two) |
| L1D / core | 32 KB | 48 KB |
| L2 / core | 512 KB | 1 MB |
| L3 | 32 MB, one CCD | 32 MB, one CCD |

(The note had "local: Zen 3" without the part; it's the 5800X, lscpu.)
VNNI and BF16, which the note lists, are int8 / bfloat16 dot products
for ML inference: nothing in a float32 render uses them. Zen 5's other
numbers (load ports, gather speed, clocks under AVX-512) to be read off
the box itself, not quoted from reviews.

## What the note proposes and what's there

| the note | ctui-daw today |
|---|---|
| depth-first: a block through a whole chain before the next track | yes: the plan (`src/engine/plan/`) is a flat op list, a track's chain a run of ops on one buffer -- a task in daw-threads.md's terms, run start to end by one thread |
| in place, one buffer per chain | yes: device.h's `io` is in place (an effect `DAW_ROLE_EFFECT` "a block in place", an instrument overwrites it) |
| copy only at forks (dry/wet, sends, sidechains) | yes: a rack's chains are copies + a sum (`plan_build.c`), a send a `mix` into the return's buffer, a sidechain a buffer built ahead |
| lookahead / FFT devices own their history | yes: a device's state is `size()` bytes the engine allocates, never the device's heap |
| a small pool of reused buffers per core | the opposite since p1 (daw-threads.md): every buffer unique, so siblings on two threads never share one -- 68 buffers for genproj's songs, 0.56 MB at `DAW_MAX_BLOCK` |
| `fx(float *restrict buf, n, State *)` | close: `process(DAW_PROCESS *)` with interleaved stereo (c-µdsp's kernels' layout); only fft.c's and conv.c's kernels take restrict pointers, and they earn nothing measurable (dsp-attributes.md) |
| fuse stateless stages into one loop | no: one vtable call per device, one pass each |
| sub-block tiles of 32-64 frames | no: the block is the unit (64-256 live, up to 1024 offline) |
| runtime dispatch, one binary | no: c-µdsp's width is compile-time (`UDSP_W`, src/base/simd.h: 4 on SSE2, 8 with AVX); ctui-daw builds `-march=x86-64-v3` by default, `ARCH=` for an SSE2 build in a directory of its own |
| pin threads, isolate cores | partly: the pool's workers realtime through rtkit (p3), a count that adapts; no affinity anywhere (`grep setaffinity` finds nothing) |
| 64-byte alignment | buffers yes by accident (one big `calloc`, so mmap'd, page-aligned); states as calloc gives them (16) |
| non-temporal stores to the device | no, and shouldn't (below) |

What the note didn't know and changes its picture:

- **Same bits.** A render is the same bits on gcc and clang, SSE2, AVX2
  and the scalar build, at any thread count and op order
  (`-ffp-contract=off`, sums in a fixed order, daw-threads.md "How it
  would run"; c-µdsp's ulp.c hashes). Anything here --
  fusion, tiles, a wider vector -- must keep that or say why not. Fusion
  that does the same operations per sample in the same order keeps it;
  re-association, FMA or a reduction over a different lane count doesn't.
- **Serum 2 isn't in our process.** It runs in its helper
  (`ctui-daw-vst3 host`; a native Linux VST3, no wine), a synchronous
  round trip through shared memory (bridge.h): our side writes the block, wakes the helper,
  and since p4 parks the task and takes other work until the answer.
  Its wavetables, voices and code live in the helper's address space and
  run on whatever core the scheduler gives the helper's thread.
- **The DSP is cheap and compute-bound.** genproj's 48-track songs are
  ~10.5 % of one core at 256 frames; c-µdsp's kernels run 4 MB at the
  same per-sample speed as 2 KB (bench/README.md "Reductions": the L3
  streams 100+ GB/s), and the expensive ones are serial recurrences
  (SVF, EQ, FM feedback, the compressors' smoother: latency-bound per
  chain, s5/s6 in self-improving.md), which neither cache nor wider
  vectors speed up. The live engine has had no xruns in any measurement
  since p4.
- **Where cache warmth did show** (bench/README.md "Cache, alignment,
  copies"): a visualiser's frame was 3.8 us hot, 4.2 from L3, 8.6
  from RAM -- work done now and then, finding its data cold. And the
  convolver: ~3 MB of spectra a block, L3 bandwidth, not compute (s6).
  Those are the shapes to look for in a render too: state touched once a
  block and evicted before the next by everything else that ran.

## The working set, as far as it's known

At 256 frames a stereo block is 2 KB. The buffers: 68 x 2 KB = 136 KB
touched a block (of 0.56 MB allocated), and a task touches two or three
at a time -- in L1 on either machine. The engine's own state per op
(meters, ramps, gains) is small.

The device states are the unknown, and almost certainly most of it: a
delay's line (2 s stereo at 48 kHz: 768 KB), the FDN reverb's lines, the
convolver's spectra and history, a sampler's voices and streamed pages,
the FM synth's tables. Each is touched once a block, by one op, and then
everything else in the block runs before it's touched again -- so the
question isn't whether one chain fits L1 (it does) but whether a block's
states, summed, fit L2 + L3 between one touch and the next, and how
much of each device's state a block really touches (a delay reads one
block's worth of its line, not the line).

The note's 2 MB per Serum wavetable (2048 x 256 frames x 4 B) is the
table's size, not what a block touches: a voice reads one or two
neighbouring frames at one mip level (~16 KB), whatever else Serum keeps
per voice aside. Unmeasured, and only measurable from the helper's side.

## Verdicts, point by point

- **Depth-first, in place, copies at forks**: already so. Nothing to do.
- **A buffer pool per core**: no. p1 made buffers unique so the graph has
  no false waits; recycling per thread would bring them back (a buffer
  reused while a sibling task still reads it). And the buffers aren't
  where the bytes are (above). If k0 ever shows the 0.56 MB matters at
  1024 frames offline, the fix is a liveness pass at the build -- two
  buffers share memory when no order the dependencies allow has both
  alive -- not a pool.
- **Fusing devices into one loop**: not worth it. A 2 KB block stays in
  L1 from one device to the next anyway, so fusion's cache win is ~0;
  what it would save is a load and a store per sample per stage, on
  kernels already at the two-loads-a-cycle roof (0.08-0.5 cycles a
  sample) next to recurrences at 3-20. And it means compiling chains
  into kernels at build time, against devices that smooth their own
  parameters and carry state. The one fusion worth a look is the
  engine's own tail (k3): a track's fader, meter, stem and its mixes
  into the group and the sends are several passes over the same buffer
  that the plan could make one -- the sums ~5-6 % of the critical path
  (daw-threads.md p0).
- **Tiles of 32-64 frames**: no for live (the block is already 64-256),
  maybe for offline, where the export runs 1024-frame blocks (8 KB a
  buffer): still in L1, so only k0 can say whether a smaller offline
  block wins. The native devices were meant to give the same bits at
  any block size (the first golden did, daw.md d0); whether every
  device since still does -- smoothers and automation stepping per
  block -- is unchecked. Serum 2 doesn't (render-tests.md: blocks on the song's own grid are
  what made every Serum 2 track bit-identical) -- the offline block size
  is part of what a render is.
- **One Serum per core, its chain behind it on the same core**: the idea
  holds as affinity, not as a scheduling unit. What it would take: the
  worker that hands Serum's block off and the helper thread that runs it
  on the same core (or SMT siblings: same L1/L2), and the task's chain
  continued there on the answer. But p4 has the worker take other tasks
  while the helper runs -- that's the overlap that took 43 plugins from
  +665 to +104 us a block -- and those tasks evict what the helper just
  wrote. Pairing a helper to its worker as SMT siblings keeps both: the
  helper's output lands in the shared L2, the worker keeps working on
  the other hyperthread. More Serum instances than cores (the test
  projects have several) share. k2.
- **Pinned threads, isolcpus, nohz_full**: for the bench machine yes
  (noise down, the k0 numbers comparable); on the desktop no -- it takes
  cores from everything else to fix a problem nobody has measured, and
  the adaptive count already holds the engine to the cores it needs.
  Affinity inside the engine (a task's home worker each cycle, left from
  p3) is different and cheap: k2.
- **64-byte alignment, no false sharing**: the buffers are aligned; the
  per-thread slots (p4's parked tasks, the discard, `ramp2`) want a
  check that two threads' don't share a line. But the alignment that
  matters is the stride: k1.
- **Non-temporal stores to the device's buffer**: no. They bypass the
  cache for big output nobody reads back (bench/README.md); the block
  handed to PipeWire is 2 KB and read straight away by PipeWire on
  another core, which would then fetch it from DRAM. Same for the
  export: the encoder reads what the render wrote.
- **AVX-512 with runtime dispatch**: a later step (k4-k5), and smaller
  than the note expects: the wins it names (filter banks, convolution,
  mixing) are respectively latency-bound recurrences, L3 bandwidth and
  at the load roof already. Where 16 lanes help is where lanes are
  already independent work: voices in lanes (polyphony past 8 voices),
  the disperser's wavefront (stage k in lane k: needs >= 16 stages),
  the FFT's wide stages, the elementwise kernels if Zen 5 does take two
  512-bit loads a cycle. Measure, don't assume.

## What k0-k2 measured (session 93, the 5800X)

dawbench grew the tools (ctui-daw's tools/dawbench.c header): `--census`
(the states by device type, from the plan's new
`daw_plan_instance_size`; the buffers), `--evict MB` (MB written before
every block, outside its time), `--gap US [--spin]` (asleep -- or
spinning -- between blocks, as the realtime thread idles between
cycles), `--pin` (the caller and each worker on CPU i), and with
`--threads` the pool's summed work (daw_plan_cost). And a fix: since the
render put blocks on the song's grid (render-tests.md), `--block 256`
had rendered 1024-frame blocks handed out a quarter at a time (a median
block of 0 us); dawbench now sets `DAW_RENDER.cut`, blocks of the size
asked, as live, `--grid` for the old shape. genproj's songs give **the
same hashes either way**: the native devices are the same bits at 256
and at 1024 frames (the "Open" question below, for these songs).

**The census** (genproj's songs, all three alike): 163 instances, 32.1
MB of state -- daw.delay 14.1 MB (7 lines sized for their longest
time, 2 MB each), daw.convolver 10.4 MB (2), daw.reverb 2.4 MB, daw.fm
2.4 MB, the sampler 0.8, the rest under 0.7 each; 172 buffers, 1.3 MB
allocated, 344 KB touched at 256 frames. Allocated, not touched: a
delay reads a block's worth of its line.

**Cold against warm** (one thread, nothing else running; render ms over
the song, dubstep / house):

| | 256 frames | 64 frames |
|---|---|---|
| warm (blocks back to back) | 1082 / 1033 | 1265 / 1229 |
| `--evict 48` (past the L3) | 1361 / 1256: +26 / +22 % | 2102 / 1871: +66 / +52 % |
| per block | +155 / +127 us | +117 / +89 us |

A cold block costs about the same extra whatever its size: a refill of
what a block touches, ~4 MB at DRAM speed. By device type (PROFILE=1,
256): the convolver +54 %, the reverb +31 %, the plan's copy and clear
+180 % (writes to cold lines), its delays and stems +40 %, the sampler
+45 %, EQ Eight +17 %, the delay +21 %.

**Is a live block cold?** `ctui-daw play --stats --seconds 9` under
tools/pw-private.sh, one thread, against dawbench's warm loop (p50):

| | live | warm | `--evict 48` | `--gap` (sleep) | `--gap --spin` |
|---|---|---|---|---|---|
| 256 (gap 4700 us) | 701 us | 579 | 717 | 735 | 605 |
| 64 (gap 1100 us) | 171 | 167 | 273 | 172 | -- |

So: at 256 a live cycle is as slow as a cold one, and sleeping between
blocks is enough to make it so -- spinning the same gap costs +6 %
(timers, the clock), sleeping it +27 %. The core's idle states here are
POLL, C1 and C2 (18 us exit; C2 on Zen is CC6). At 64 frames the gap is
too short to matter and live is warm. Why sleeping costs: perf, below --
the clock, not a cache flush.

**k1, the stride**: buffers 8 KB apart against 8 KB + 0 / 64 / 256 /
1024 bytes (`BUF_PAD`, a build each, pinned, three rounds): the render
within noise (~1 %), and the plan's mix / copy / stem / meter / clear
ops alone (PROFILE=1) the same to 2 %. Zen 3's loads don't stall on
these 4 KB aliases (the FFT's case was a load and a store a pass apart
in one loop). Reverted.

**k2, a home per task**: the threads' summed work against one thread:
+5 % on 2, +14 % on 4, +36 % on 8. Counted (a counter, not kept), the
tasks changing thread from one process to the next: 45 / 73 / 86 % --
exactly random (1 - 1/n). `--pin` changed nothing (Linux keeps the
workers where they are). A prototype -- a thread looks 32 slots into
the queue for a task it ran last process, claimed with a per-task gen,
else takes the oldest -- took the moves to 14 / 20 / 25 %, and made it
**worse**: work on 8 threads 1430 -> 1904 ms, the wall 291 -> 348 ms,
on 4 1218 -> 1339 / 394 -> 421. The scan and the claims cost more than
the warm caches give back -- on a chip whose eight cores share one L3
(the 9700X too), a moved task's states come from the L3, not RAM.
Reverted. The inflation is the shared L3, the clocks with more cores
busy, the queue's atomics -- not the tasks' homes.

**What it adds up to** (genproj's songs): ~2.5 % of a core at 256
frames live, a little at 64, the deadlines not near (p99 1.2-1.3 ms of
5.33 at 256) -- and most of it is the clock waking up, below.

## What perf, the projects and Serum 2 said (session 93)

perf (installed this session; `perf_event_paranoid` 2: our own
processes, user space, `:u`) on dawbench, pinned to CPU 3, dubstep at
256. L1D demand fills by where they came from, Zen 3's
`ls_dmnd_fills_from_sys.{lcl_l2,int_cache,mem_io_local}`:

| | GHz (cycles:u / task-clock) | user cycles | fills from L2 / L3 / DRAM | wall |
|---|---|---|---|---|
| back to back | 4.58 | 5.26 G | 76.6 M / 22.6 M / 0.76 M | 1059 ms |
| gap 300 us asleep | 4.58 | 5.41 G | | 1077 |
| gap 1100 us asleep | 4.24 | 5.46 G | | 1179 |
| gap 4700 us asleep | 3.91 | 5.71 G | 74.1 M / 21.8 M / 3.20 M | 1358 |
| gap 4700 us spun | -- | (the spin's) | 73.9 M / 21.7 M / 3.18 M | 1123 |
| `--evict 48` | -- | (the walk's) | 1420 M / 24.7 M / 40.7 M | 1295 |

- **The data caches survive the sleep**: fills from L2 and L3 the same
  as back to back (a CC6 that flushed L2 would show as L3 fills), DRAM
  fills the same as the spun gap -- which is fast. CPU 3 does enter C2
  during the run (~3 times a block, cpuidle's counters), so either
  Zen 3's CC6 keeps the L2 here or the hardware demotes those sleeps.
- **The clock doesn't**: after 4.7 ms asleep the core runs the block at
  ~3.9 GHz on average against 4.58 -- ~15 of the 27 points. amd-pstate-
  epp, EPP `performance`, scaling_min_freq 1.75 GHz: the core winds down
  while idle and ramps back up inside the block.
- The rest, +8.5 % cycles: the branch predictor (+44 % mispredicts) and
  code fetched from past the L2 (`ic_cache_fill_sys` +38 %) -- most of
  that also with the spun gap (time passing: interrupts, other
  processes), so the sleep's own share is small.

So the "cache" cost live is ~6 % (state lost to whatever runs between
cycles), the clock ~15 %. **For later (root's)**: the
machine's side -- C2 off on the audio core (`cpupower idle-set -d 2`;
per CPU `/sys/devices/system/cpu/cpuN/cpuidle/state2/disable`, or
`pm_qos_resume_latency_us` under 18 on the CPUs the engine is pinned
to) and a floor under the audio core's clock (scaling_min_freq, or the
EPP), each on its own, `ctui-daw play --stats --quantum 256` before and
after: which of the two gives the ~21 % back, and what it costs idle.

**The test projects** (`dawbench --census`, the 35 converted FL
projects, plugins as placeholders): 0.1-99 MB of state a project. The
convolver is nearly all of it: up to 79 MB in a project (projects A, B
and Q: 76-79 MB), 55 MB in one instance (a
long response at 4096-frame partitions, true stereo), 984 MB over all
of them; then the delays (2 MB lines) and reversers (2 MB each), the
rest under 1 MB each. Every project with a convolver is past the 32 MB
L3 (39-99 MB): the convolvers can't stay cached from block to block
whatever the order. Buffers 12-648 KB touched a block.

Project A at 256 (PROFILE=1, one thread): 26.8 % of a core warm, 31.8 % with
`--evict 48` (+18.5 %; the convolver +22 %, already near its cold cost).
The time is compute -- the saturator 14 %, the band splits 12 %, the
convolver 10 %, audio clips 10 % -- but its **blocks**: p99 3.4 ms,
worst 5.28 of 5.33 ms. Every block over 2.5 ms (2198 of them) is block
4 mod 16: once every 4096 frames. That's `convolver.c`'s `stage_run`:
at the end of a stage's period it does the stage's whole spectral
multiply-add (`udsp_conv_mac` over every partition) in that one block
-- for the 4096 stage of a long response, tens of MB streamed from DRAM
at once. On 8 threads (one op can't be split): at 256 the worst block
3.7 of 5.33 ms, at **64 frames p99 2.0 and the worst 4.2 ms against
1.33** -- project A can't play live at 64 frames. k6.

**Serum 2** is a native Linux VST3 (/usr/lib/vst3/Serum2.vst3), its
helper a plain process, no wine. Project D (6 Serum 2 instruments, 2
Serum 2 FX; Reaktor 6 and kHs Resonator placeholders -- Reaktor isn't
used there), dawbench `--plugins` against placeholders under
perf stat (which counts the helpers, children): the 8 instances 57.9 s
of CPU over the 175 s song (~4 % of a core each), the engine thread
waiting +13 s of it (p4's overlap). Per instruction Serum misses its L1
13x as often as our engine (32.5 fills from L2 per 1000 instructions
against 2.5), goes to L3 3x as often (2.4 / 0.8) and fetches code from
past its L2 5x as often (1.2 / 0.26); its IPC 1.6 against our 2.9.
With the L3 emptied every block (`--evict 48`), the helpers' CPU +38 %
(57.9 -> 79.7 s), the engine's wall +13 % as without plugins. So
Serum's working set lives in L2 + L3 and is hurt by eviction more than
ours -- what the note's "a Serum per core" was after; pairing a helper
with its worker (k2's second half) is still the experiment for it.

## Steps

### k0: does the cache matter at all (here, then on the server)

**Measured here** (above: the census, cold / warm, perf, the test
projects, Serum 2's helpers); left: all of it on the 9700X, once it's
chosen. The plan as first written, for that run:

The deciding measurement; if it says no, the rest stays on paper.

- **A state census** in dawbench: every instance's `size()` bytes, by
  device type, per project -- genproj's songs and the 34
  converted FL test projects -- and the plan's buffers. A number for "the
  working set" instead of a guess.
- **Hot against cold per op** (PROFILE=1 has each op's time): one run as
  is, one with the caches evicted before each op (a 64 MB walk), one with each op
  run twice and the second timed. The gap per device type is what cache
  misses cost it; summed over a block, what they cost the render.
- **perf counters** for the whole render: `perf stat -e
  cycles,instructions,L1-dcache-load-misses,cache-misses` (perf isn't
  installed here: `pacman -S perf`), then Zen's own events for L2 and
  fills from L3 / DRAM (`perf list` on each box; Zen 3's and Zen 5's
  names differ). IPC by itself says a lot: a latency-bound recurrence
  sits near 1, a cache-bound loop well under.
- **The same on the 9700X**: the census is the same project; the
  hot/cold gap and the counters show what 48 KB / 1 MB changes.
- **Serum 2's side**: perf on the helper's process thread while a
  Serum-heavy project renders, its IPC and misses; then the same with its worker pinned
  beside it (k2's experiment, by hand with `taskset`).

### k6: the convolver's long stages spread over their period

(Later: decided in session 93.)

The one finding here that matters on the test projects (above, project A).
A stage of B-frame partitions makes its next B frames of wet at its
boundary: the sum over p of the input's spectrum p blocks old times the
response's partition p. Only p = 0 needs the block just in; p >= 1 use
inputs that were there a whole period before. So the work can go in
slices over the period -- each 256-frame block does 1/16 of the 4096
stage's partitions, the boundary only the newest partition, the inverse
FFT -- and the 4096-frame spike becomes a sixteenth of it every block
(the same total, the same latency) -- non-uniform partitioned
convolution as Gardner (1995) laid it out, its scheduling as in
Battenberg & Avizienis (DAFx 2011).

Bits: `udsp_conv_mac` sums the partitions newest first into one
accumulator per output, routes in order; summing p >= 1 ahead of p = 0
changes the float sums' order, so every render with a convolver moves
in its last bits (a deliberate change, its commit says so, convolver_test
against direct convolution within its tolerance, the render tests'
references re-rendered). c-µdsp gets the slice (a partition range of
`udsp_conv_mac`, the input's line read at an offset); ctui-daw's
`stage_run` its schedule (which partitions each block, by its position
in the period -- blocks cut at events have any length). Measured by project A
at 64 and 256 frames (its 4 mod 16 blocks), live and offline.

### k1: the buffers' stride (measured: no gain, not taken)

`plan_build.c` allocates every buffer in one `calloc(n_bufs *
DAW_MAX_BLOCK * 2)`: buffer i starts at i x 8 KB, so every pair of
buffers has the same low 12 address bits at every frame. A copy or a mix
from one into another loads from one address while storing to another
that looks the same to the load/store unit's 4 KB check -- 4K aliasing,
which cost c-µdsp's FFT 5-6 % when `re` and `im` were 8 KB apart
(bench/README.md). Pad the stride (8 KB + a few lines, say 8256 bytes;
a sweep over 0 / 64 / 256 / 1024 bytes of padding), measure the
plan's copy / mix / scale ops before and after. The same bits by
construction. The device states are separate callocs, so they don't line
up this way -- but a device's own internal buffers might (a stereo pair
of lines a power of two apart): the census can flag sizes that are 4 KB
multiples.

### k2: affinity -- a home worker per task, a helper beside its worker

(The home worker measured a loss, above; the helper's pairing not
tried -- the Serum measurements first.)

- A task runs on the same worker each cycle when that worker is free
  (left from p3): its device states stay in that core's L2 from one
  block to the next. The estimate's inflation already says what moving
  costs; k0's hot/cold gap says what staying would save.
- A bridged plugin's helper thread pinned to the SMT sibling of the
  worker that usually runs its task (the helper's thread affinity set
  from our side; a helper per instance, so per instance). Measured with
  k0's Serum numbers, at 64 and 256 frames, live and offline. Against
  it: SMT siblings share execution units, so a heavy Serum slows the
  worker beside it -- the measurement decides.
- No `isolcpus` on the desktop. On the bench box, the bench's cores
  isolated for comparable numbers.

### k3: the engine's own tail as one pass

After a track's chain the plan runs its fader (scale), meter, stem, and
mixes into the group's buffer and the sends' returns -- each its own op,
its own pass over the 2 KB block. One op for the whole tail (the buffer
read once, each destination's sum in its usual order, so the same bits)
saves passes and ops. Small: worth it only if k0 shows the plan's own
ops (~100-150 mixes in genproj's songs) as a visible share. Dependencies
change: a fused op writes several buffers, so `plan_deps.c` treats it as
writing all of them.

### k4: an x86-64-v4 build (on the server; later, once it's chosen)

- c-µdsp: `UDSP_W` 16 under `__AVX512F__`, and every intrinsic path in
  simd.h given its 512-bit form (gather, `udsp_vcols4`, the shuffles,
  the lane shift the wavefront uses) -- or kept at 8 lanes where 16
  can't be filled. Its suites, ulp.c in the v4 variant, and the
  synthesis half's hashes against the v3 build's: **the same bits**, or
  the kernel stays at 8.
- The reductions: `UDSP_ACC` vector accumulators at 16 lanes sum in a
  different order than at 8. The analysis half is held to ULP
  tolerances, not bits, so that's allowed -- but where ctui-daw renders
  depend on a reduction (a meter feeding a device? a compressor's level
  detector), check it's an elementwise recurrence, not a lane sum.
- ctui-daw: `make ARCH=-march=x86-64-v4` (a build directory of its own,
  as SSE2 has) and its suites; a render of the bench songs and the FL
  projects hashed against v3.
- Measured on the 9700X: v3 against v4, per kernel (c-µdsp's matrix.py)
  and per render (dawbench). The note's comparison "Zen 3 vs Zen 5" is
  two variables at once; v3 against v4 on the same Zen 5 is the one that
  says what AVX-512 is worth, Zen 3 against Zen 5 at v3 what the core is.

### k5: runtime dispatch (only if k4 wins; later)

c-µdsp's width is a compile-time macro over inline vector code, so
`target_clones` on a function doesn't reach it (its callee's vectors are
still 8 lanes). What would: c-µdsp built two or three times (`-march`
v2/v3/v4, symbols suffixed), a table of function pointers picked once at
start from `__builtin_cpu_supports`, the device code calling through it.
That's an ABI inside c-µdsp and a cost per call; the alternative is what
ctui-daw already does, an ARCH per build, and a server that runs its own
v4 build. Decided by k4's numbers and by whether one binary for both
machines is wanted at all.

## Not taken

- **Cache locking / pinning data**: not on consumer x86 (bench/README.md;
  AMD's L3 QoS is a server feature and root's). Small working sets and
  reuse are the only levers -- which the plan already has.
- **Chains compiled into fused kernels**: above; the cost is the
  recurrences, not the passes.
- **Breadth-first traversal** as a benchmark: there's nothing breadth-first
  to compare with -- the plan never ran that way, and "all filters, then
  all effects" would need a block's buffers for every track at once
  alive, the shape p1's unique buffers would have to allow anyway. k0's
  hot/cold gap answers the same question directly.
- **Separate in / out buffers vs in place** as a benchmark: in place is
  the ABI (device.h), VST3's out-of-place handled by the bridge's copy;
  nothing to decide.

## Open

- Does pairing a Serum 2 helper with its worker (SMT siblings) help or
  hurt? (k2's second half; Serum's memory side measured above.)
- The offline block size: 1024 because it's the maximum, or measured?
  genproj's songs: the same bits at 256 and 1024, the 1024 grid ~6 %
  cheaper than 256-frame blocks (fewer per-block costs). The FL test
  projects not checked; Serum's bits move with the blocks.
- The idle state and the clock (root's): above, "For
  later".
- The bench box's setup: governor, SMT on, the bench's cores isolated --
  written down once so its numbers stay comparable across sessions.
