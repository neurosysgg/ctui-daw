# ctui-daw against a real DAW (Bitwig Studio)

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Session 107, asked: can the performance claims be checked against
a real DAW -- reference projects (project D) in a local, not yet
registered Bitwig 6.1.4, with the third-party plugins and with our own
devices as VST3 -- and how do scalar, SSE and AVX builds scale on the same
chip. The plan below is the order agreed; step 1 is measured ("Step 1:
results"), Bitwig itself not yet touched.

**Why anything is needed.** daw-perf.md's figures are offline dawbench,
mostly with plugins as free placeholders; its live round was left. No
competitive claim exists in ctui-daw's docs. Nothing is comparable to
another DAW yet, and neither DAW's own meter is comparable to the other's.

## Step 1: results (session 107)

ctui-daw alone, 5800X, governor performance, private PipeWire (dummy driver,
null sink, no screen), `tools/pw_meter.py` in ctui-daw; raw data
and the campaign scripts in `~/.cache/ctui-daw/compare/`. The desktop stayed in
use: other processes ~70 % of a core at the median, 265 % at worst.

**Songs, live, busiest 8 bars, 4 threads, ahead off** (tree CPU in % of a core,
helpers included; busy on the realtime node; 3 runs each). No late cycle in any
of the 66 song runs, q64 to q256 (cycles complete, 12000 of 12000 at q64).

| song | helpers | RSS GB | CPU q64 / 128 / 256 | busy p99 / worst at q64 (budget 1333 us) |
|---|---|---|---|---|
| project D | 8 | 2.5 | 24 / 17 / 14 | 130 / 240 |
| project C | 17 | 6.9 | 45 / 36 / 40 | 154 / 269 |
| project A | 13 | 4.4 | 41 / 30 / 26 | 193 / 871 |
| project B | 16 | 6.2 | 42 / 33 / 26 | 193 / 540 |
| project E | 16 | 4.5 | 32 / 26 / 21 | 156 / 294 |
| project N | 19 | 6.7 | 42 / 35 / 32 | 151 / 465 |

Ahead 50 ms at q128 costs CPU (19 / 51 / 37 / 38 / 29 / 37 %, +8 to +40 %) and
lowers busy p99 by 0-35 %. All helpers run SCHED_FIFO now. projects D and
B's windows are bars 1-8 (bar 1's start-up load won the pick); both
songs are flat, the true peak within ~5 %, so they stand.

**Headroom**: identical tracks of a looping saw until the first late cycle after
warm-up, 4 threads, AVX2, ahead off.

| chain | q64 | q128 | q256 |
|---|---|---|---|
| no devices | 3584 | 7168 | >8192 |
| EQ Eight | 1792 | 2176-2816 | 4096 |
| Dynamics | 2048 | 2816 | 3584 |
| Delay | 1152 | 1472 | 2176 |
| Reverb | 416 | 608 | 832 |
| Saturator (Kilohearts mode) | 368-496 | 368-432 | 432 |
| Convolver, 0.5 s IR | 34 | 64 | 128 |
| Convolver, 2 s IR | 32 | 64 | 116 |
| Convolver, 8 s IR | 32 | 60 | 84 |
| EQ + Dynamics + Saturator + Delay | 304 | 320 | 320 |

Search noise: EQ at q128 over 5 searches 2176-2816, Saturator 368-432, so
differences under ~25 % mean nothing. Threads, the four-device chain at q128:
88 / 168 / ~320 / 544 on 1 / 2 / 4 / 8 (6.2x on 8 physical cores).

**The ISA ladder**: offline, one thread, 32 tracks, 31 s, 5 runs (spread 1-7 %).
Scalar is UDSP_SCALAR plus no auto-vectorizing; 132 packed mul/add remain, so
almost scalar. AVX2 has 8 vfmadd only (`-ffp-contract=off`): FMA hardly counts.

| device | AVX2, % of a core each | SSE2 | scalar |
|---|---|---|---|
| EQ Eight | 0.024 | x1.95 | x7.82 |
| Dynamics | 0.035 | x1.28 | x2.32 |
| Delay | 0.062 | x1.08 | x1.57 |
| Reverb | 0.251 | x1.03 | x2.28 |
| Convolver 0.5 / 2 / 8 s | 0.283 / 0.365 / 0.708 | x1.14 / 1.11 / 1.08 | x2.24 / 2.15 / 1.94 |
| Saturator | 0.651 | x1.00 | x1.04 |
| the four-device chain | 0.792 | x1.04 | x1.33 |

Whole songs, one thread, CPU of the whole tree against AVX2 (helpers the same
build in all three, so diluted): project D 96 s, SSE2 x1.10, scalar x1.49;
C 72 s, x1.05, x1.34; E 54 s, x1.07, x1.29.

**What it says**:

- **A bug: ctui-daw's xruns can't be trusted live.** 270 of 1079 headroom trials
  had late cycles by the profiler's status (pw-top agreed on one: ERR 170, 3633
  cycles of 3750); ctui-daw's count was 0 in all 270. pw.c counts only
  `clock.xrun`, which a follower missing its deadline doesn't move, at least on
  the dummy driver. Not checked on ALSA. Past claims of "0 xruns" live rest on it.
- **Convolvers fail on spikes, not load**: at q128 64 of them use ~50 % of a
  core, busy p50 ~300 us but p99 ~2000 us of 2667. Presumably every instance's
  long stage falls on the same cycle, all started together: a stagger per
  instance is the obvious try. Identical tracks are the worst case for this.
- **The Saturator's Kilohearts mode is the costliest device per instance and
  vectors do nothing for it** (x1.00): 82 % of the chain. daw-perf.md didn't
  rank it first because few instances run in a song.
- **The ISA floor is smaller than hoped on songs** (5-10 % SSE2 to
  AVX2) but large per kernel (EQ x2). A plugin floored at SSE gets little worse
  unless it's EQ-like: wine's block boundaries stay the better suspect.
- Headrooms at small quantums are the pool's hand-offs and spikes, not DSP: EQ
  at q128 averages well under a core of DSP at 2800 tracks.

**A mistake in the first round, for the record**: the Convolver's `end` was 0 %
(an empty IR), Dynamics and Delay barely engaged, parameter numbers copied from
a project. Found because the IR length moved nothing; every synthetic device
now checked against dry first. Round one's figures for those three and the
chain, in meter.jsonl before 21:34, are void, as are its SSE2 / scalar
headrooms (noise; the offline ladder replaced them).

**Left for step 1**: the real hardware driver; a screen; Kilohearts' Convolver
against ours (level 2's ladder). Real sources at synthetic scale aren't done:
real projects don't duplicate yet.

## Kilohearts and others: results (session 108)

ctui-daw only, both sides through `tools/pw_meter.py` and the new
`tools/plugin_cost.py` (pairs, alone, headroom, show); results in
`~/.cache/ctui-daw/compare/kh/` (alone.jsonl, songs.jsonl, perf.jsonl, the
rounds' logs) and compare/meter.jsonl. The real plugins in the scratch prefix
under wine (`WINEDLLOVERRIDES=mscoree,mshtml=`, a private Xvfb for iZotope).

**EULAs.** Kilohearts' reverse-engineering clause judged to allow whole-process
`perf stat` counters (no sampling, no symbols, nothing opened). iZotope's not
read: no perf on iZotope.

**1. The survey: every replaced plugin's states alone** (vst3host's new
`bench`: a state's real plugin in-process under wine, its time inside
process() only, against ours through dawbench; 250 states, 0 errors, 45 min).
Each state first checked against dry (real out/in vs ours out/dry within
±2 dB): 230 of 250 agree, every real plugin processes. The 20 apart are our
fidelity gaps: the Convolver at 3 of 6 states (real x3.0, ours x1.45), Snap
Heap 2 of 4 (ours ~+4 dB), the Transient Shaper's deep-gate states (real
0.131, ours ~0.2), one kHs Stereo. Median per instance, % of a core (block
256, saw, 8 instances):

| plugin | real | ours | real/ours |
|---|---|---|---|
| Pitch Shifter | 1.31 | 0.083 | 15.8 |
| Ozone Imager 2 | 0.302 | 0.034 | 8.8 |
| Disperser | 0.398 | 0.049 | 8.2 |
| Ozone 11 | 12.0 | 1.58 | 7.6 |
| Ozone 11 EQ | 0.275 | 0.046 | 5.9 |
| Ensemble | 0.76 | 0.17 | 4.3 |
| Snap Heap | 28.8 | 8.29 | 3.5 |
| Flanger | 0.66 | 0.21 | 3.2 |
| Multipass | 4.35 | 1.62 | 2.7 |
| Limiter | 0.194 | 0.099 | 2.0 |
| Ozone 11 Imager | 0.80 | 0.44 | 1.8 |
| Formant Filter | 0.033 | 0.018 | 1.8 |
| Convolver | 0.69 | 0.41 | 1.7 |
| Frequency Shifter | 0.33 | 0.25 | 1.3 |
| Stereo | 0.027 | 0.022 | 1.2 |
| Phaser | 0.24 | 0.21 | 1.15 |
| Distortion | 0.70 | 0.67 | 1.04 |
| Reverb | 0.21 | 0.26 | 0.81 |
| Transient Shaper | 0.20 | 0.32 | 0.62 |
| Bitcrush | 0.47 | 0.84 | 0.56 |

Ours slower on three (Bitcrush, Transient Shaper, Reverb): after v0.1.

**Session 109: none now.** The same bits, per instance (saw, block 256, 8
instances): Bitcrush 0.81 -> 0.40, Transient Shaper 0.30 -> 0.09, Reverb 0.25 ->
0.18; on the way Distortion 0.63 -> 0.49 (the oversampler; Kilohearts' filter
cascade later halved the Saturator again on the test projects), Multipass
1.58 -> 1.07. HISTORY.md "Session 109".

**2. Block sizes** (the `--top` states, 32-1024; sine / noise at 64 and 256):
Kilohearts is flat across them, so **wine adds no cost per call**; iZotope
has a fixed cost per block (Ozone Imager 2 1.10 at 32 -> 0.21 at 1024, ours
~0.035; Ozone 11 Imager 4.00 -> 0.45, ours 0.45; Ozone 11 EQ 0.99 -> 0.19;
Ozone 11 16.1 -> 10.3). The source barely matters. Wine's block boundaries,
the suspect of session 107, aren't where the cost is.

**3. Headroom through the bridge** (`pw_late` of 0 over the window; real
`--warm 20 --seconds 30`, ours `--warm 8 --seconds 18`):

- Control, the suites' Test Gain native vs through wine: both held at their
  caps (1024 / 64); at 64 instances 4.9 % vs 4.8 % of a core. **The bridge's
  crossing costs nothing measurable.**
- The real plugins all held at the cap: **64 helpers** (one Windows process
  each, vst3host.exe, ~150 MB RSS for the Limiter, ~930 MB for Ozone 11:
  Ozone capped at 32). The cap is ours, memory, not Kilohearts'. Live the
  Limiter costs ~0.73 % of a core each against its 0.19 % of DSP; Disperser,
  Convolver, Distortion ~0.8-0.86 %.
- **Ozone 11's live figures are void**: its helpers took 0.2-0.3 % of a core
  each, against 12 % alone in the survey; loaded but not processing (a
  licence or demo mode in the scratch prefix, presumably; nothing clicked).
- Ours (4 threads, the tools' default then):

| plugin (state) | q64 | q128 | q256 |
|---|---|---|---|
| Limiter (5a118adac910) | 1920 | 2048 | 2944 |
| Disperser (13b7a94cf73e) | 1728 | 1536 | 3584 |
| Convolver (3bb0e30f6089) | **29** | 60, 64 (rerun) | 128 |
| Distortion (93927b5e2fa0) | 448 | 336 | 512 |
| Ozone 11 (67d3d59da52c) | 128 | 184 | 232 |

- **The Convolver is the one we lose**: the same CPU as the real one (41 %
  vs 47 % at 64, q256), but our busy p99 grows ~34 us per instance (every
  instance's long FFT stage on the same cycle) while the real one's stays at
  40-60 us. At q64: 29 against >= 64. Staggering each instance's long stage is
  in ctui-daw's PLAN.md.
- **Threads** (q128, ours): Limiter 2048 / 3968 / 4864 and Distortion 352 /
  768 / 1024 at 4 / 8 (the default: a physical core each) / 16 threads: near
  linear to the cores, SMT +25-33 %, ~1270 % of a core at 16. The 4-thread
  stall at ~250-350 % was the tools' default, not the engine.
- Estimated real ceilings: by CPU ~1400-1600 instances (0.73-0.86 % each, 75 %
  of 16 threads), by memory ~130 helpers, by scheduling unknown (never tried):
  at the default 8 threads ours holds 3968 Limiters.

**4. The 8 songs** (`--keep-plugins` vs the default import, the pairs in
compare/pairs/; each song's busiest 8 bars live, 2 runs per quantum, 15 s;
then offline `render --threads 1` x 3). No late cycle anywhere.

| song | CPU ours/real q64 · q128 · q256 | RSS ours/real GB | helpers | offline CPU s | offline wall s |
|---|---|---|---|---|---|
| project B | 20/21 · 14/17 · 11/15 | 6.2/11.2 | 21/47 | 89/141 | 45/78 |
| project C | 32/37 · 25/33 · 20/30 | 6.7/13.8 | 16/57 | 76/131 | 52/67 |
| project A | 40/48 · 31/41 · 25/37 | 6.0/14.6 | 14/66 | 79/145 | 57/79 |
| project N | 29/39 · 22/35 · 19/34 | 6.4/13.4 | 17/54 | 93/190 | 56/110 |
| project E | 32/38 · 25/34 · 21/32 | 4.3/12.1 | 16/59 | 56/98 | 27/47 |
| project P | 35/33 · 27/27 · 23/25 | 15.3/18.4 | 55/68 | 137/227 | 48/96 |
| project F | 35/34 · 26/28 · 21/24 | 6.5/11.2 | 21/46 | 50/95 | 27/56 |
| project L | 34/42 · 26/37 · 21/35 | 5.8/13.6 | 13/60 | 68/120 | 49/66 |

Ours less CPU live in 6 of 8 (15-40 %; P keeps 55 outside plugins, F
even at q64), under half the memory, offline 1.6-2x less CPU. The real side's
busy p99 is 2-3x shorter: its plugins run in parallel processes outside our
4-thread pool; ours stayed under 15 % of the budget at q64. Wineserver isn't
counted offline.

**5. `perf stat`** (Kilohearts only; per second of one instance; real = a 12 s
minus a 2 s vst3host bench, ours = dawbench wet minus dry; flops per FP
instruction from `fp_ret_sse_avx_ops.all` / `ex_ret_mmx_fp_instr.sse_instr`):

| plugin | instructions real/ours | cycles real/ours | flops/FP instr real/ours |
|---|---|---|---|
| Limiter | 78M / 5.5M | 19.3M / 3.3M (5.9x) | 0.81 / 0.24 |
| Disperser | 28M / 6.0M | 19.7M / 2.0M (9.8x) | 1.15 / 3.35 |
| Convolver | 163M / 56M | 43M / 18M (2.4x) | 1.86 / 2.21 |
| Distortion | 176M / 96M | 75M / 31M (2.4x) | 0.94 / 0.51 |

Calibration on our own builds (flops per FP instruction, AVX2 / SSE2 /
scalar): eq8 4.26 / 1.81 / 0.60, dynamics 1.20 / 0.76 / 0.42, saturator 0.52 /
0.46 / 0.45, reverb 1.99 / 1.08 / 0.54 -- so the ratio separates widths only
for vector-friendly kernels. Our Disperser runs at AVX2 width, Kilohearts' at
SSE's; the Limiter's low ratio is ours being mostly scalar control code (its
whole count is tiny). The Distortion's cycles (2.4x) disagree with its survey
timing (1.04x): one of the two methods is off (wine's own cycles on the real
side, or the wet-minus-dry subtraction); not chased.

**Caveats.** The gate (19:37-19:55) ran niced during round 4's q128 Convolver:
those two searches void, rerun. The DAW was in use meanwhile (the
"others" column). `./ctui-daw` was rebuilt at 19:29 (the lane fix, struct
padding only). Wine went 11.20 -> 11.21 at 20:50 (a system upgrade), so q256's
real trials and the songs ran on 11.21. Serum 2 native as a control wasn't
done: the Test Gain native / wine control replaced it. A real helper's idle
cost wasn't measured.

**Found on the way, in ctui-daw's PLAN.md**: automation lanes of a plugin not
yet scanned were dropped at load (fixed, 1a6ce26); `make test-wine`'s offline
latency case never passed under wine; the bridge's process per instance (to
measure first: idle cost, PSS vs RSS, then perhaps yabridge-style groups).

**Next**: the Bitwig exporter (step 2), unless the Convolver's stagger or the
wine latency fix comes first.

## Two questions, labelled apart

- **Engine against engine**: the same DSP in both, so a difference is the
  host's. Fair in the strict sense.
- **Workflow against workflow**: what a Linux producer really runs, wine or
  yabridge or a VM included. Not "fair", but the point: that *is*
  part of Linux music production. Legitimate as long as it's labelled.

## The meter

Black box, the same for both: `pw-profiler` and `pw-top` (each client's wait
and busy per cycle, xruns), /proc per thread over the whole process tree
(engine alone and the whole app: Bitwig's JVM UI, our kitty). The headline is
**headroom**: the workload duplicated until the first xrun, at 64, 128 and
256 frames. Offline bounce time second. A/B/A/B, 5+ repeats, governor fixed.

## The order

**Changed (end of session 107): the Kilohearts and others' test comes
first**, ahead of steps 2-5: it needs no Bitwig, no exporter and no trial, and
it's where the test time goes. See "Next session".

1. ctui-daw alone through that meter: no Bitwig, no trial.
2. A test-only `project.json` -> `.dawproject` exporter in `tools/` (the
   product stays import-only), checked by importing in the demo, the harness.
3. The trial registered (not before: its clock, and the demo can't
   save or export), then level 1: project D's 8 Serum 2s, native on Linux,
   in both.
4. `ctui-chain.vst3`, a track's whole chain as a state (device.h is shaped
   after VST3; racks and macros then needn't be translated; sidechains take
   aux buses). Ours-as-VST3 in ctui-daw against native ctui-daw is the
   wrapper's own cost; Bitwig's render nulled against ours checks the rig.
   Level 2: the ISA ladder and the Kilohearts ladder below.
5. Level 3 if still wanted: Bitwig's native devices on a comparable chain,
   labelled as not the same work.

## The ISA ladder (with level 2)

The same chain in the same hosts, on the 5800X: scalar, SSE2, AVX2 (FMA).

- **`scalar` needs defining.** x86-64 floats are SSE registers anyway, so it
  means no vectors: c-µdsp's `UDSP_SCALAR` plus `-fno-tree-vectorize
  -fno-tree-slp-vectorize` over everything, or gcc vectorizes it back.
  `ARCH=` (build-sse2) is the SSE2 row. Both give the same bits only where
  the suites say so: c-µdsp's rule is that vector paths give the scalar bits.
- **AVX-512: not on this chip** (Zen 3). dsp-cache.md's k4-k5 Zen 5 server
  would be a separate row, not comparable to these.
- **Read cycles and time apart**: `perf stat` cycles remove boost, wall shows
  what's left of it.
- **Per kernel as well as per song.** A whole project dilutes it: session 54
  measured SSE2 -> AVX2 at 12.3-12.5 -> 10.3-10.6 % of a core, about 15 %.

## The Kilohearts ladder (with level 2)

Assumption to test: they're built with an SSE floor. Unknown. Vendors often
dispatch at runtime, and this study doesn't disassemble anything. `perf stat`
on the helper's own process counts retired FP work without opening the binary
(perf_event_paranoid 2 allows a process of one's own): Zen 3's
`fp_ret_sse_avx_ops.*` flops, against a count of FP instructions if a usable
one exists; flops per instruction is then the vector width. Calibrate on our
own scalar, SSE2 and AVX2 builds first: they're the known answers. Kilohearts'
EULA not read yet.

Wine doesn't emulate: the DSP runs at native speed, the cost is at the block
boundaries, so it should grow with instances x block rate. Hence a ladder:

| rung | shows |
|---|---|
| ours in ctui-daw (scalar, SSE2, AVX2) | the baseline |
| Kilohearts in vst3host under wine | the plugin's DSP, near enough alone |
| Kilohearts through ctui-daw's wine bridge | our bridge (~7 us a round trip) |
| Kilohearts through yabridge in Bitwig | the usual Linux way (to install) |
| Kilohearts in the win10 VM, offline | a VM's cost; no realtime audio figure |

The Windows host in the VM isn't chosen yet. One known figure: project A's render,
real plugins 53-60 s, ours 20-26 s (render-tests.md, with Kilohearts' ~1 s
load each in it, so not a DSP figure).

## Constraints

- Bitwig's EULA: no benchmark clause, Trial "for evaluation purposes", 5.3
  bans decompilation, disassembly, reverse engineering: black box only, so
  `.dawproject`, never `.bwproject`. Registering is by hand.
- No scripted open or export found in its bundled API docs: bounces through
  its GUI, by hand or with a virtual keyboard in a headless sway.
- Fairness to Bitwig: our playing ahead (50 ms) flatters non-monitored
  tracks, so an armed, monitored track too, and real round-trip latency.
  Bitwig's plugin hosting mode matched to ours and reported; same threads.
- `ulimit -r` is 98 and the account is in `realtime`, unlike daw-perf.md's note:
  the helpers' SCHED_FIFO may work now, its Serum figures want redoing.
- Windows plugins need yabridge, not installed; wine bridges under each DAW
  aren't the same bridge, which belongs to the workflow question only.
