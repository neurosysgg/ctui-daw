# ctui-daw: what quantum, where the time goes

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Session 103, asked: what quantums do the test projects run at, can it go
lower, what if what's switched off comes on, where do we lose it. Measured on
the 5800X with `dawbench` (--sleep -90, as the engine plays): the 35 test
projects (converted FL projects), read only. No code of the engine changed.

**Caveats.** Offline, block after block, no competing load; `--gap` (idle
between blocks, as live) moved project C at 64 frames 8.5 -> 9.1 %, nothing else.
No playing ahead: live, ahead tracks have a 50 ms window, so these worst
blocks are pessimistic for them. Without --plugins, plugins are silent
placeholders and free: the figures are the engine's alone.

## After it: what was built, what was wrong above

**k6 built** (ctui-daw 3bd0b76, c-µdsp f55b090): the long stage in 64 slices
over its period. All six heaviest at **32 frames**, 4 threads, engine alone:
block 0 the only miss (projects A and B 352 -> 1; 10-12 % of the wall). The
last bits moved: project C at most -103 dB; A and B's hashes not at all.

**A correction: the Serum figure below was the bench's.** `--pin` pins the
bench and its helpers inherit it: all 8 Serum 2s were on one core. Unpinned,
project D at 128 frames: 22 %, one miss in 65709 (block 0) on 1, 2, 4
threads; at 64: 3-13 misses on 1-4 threads, 96 on 8. Never read --pin with
--plugins. Wall time hardly moves with threads: Serum's cost is Serum's.

**Helpers realtime: not built.** hosting.c already asks SCHED_FIFO 70 and goes
on without; it fails here for want of rtprio (`ulimit -r` 0, the account not in a
realtime group). Going through rtkit instead means its budget (15 processes,
25 threads a user, shared with PipeWire), RLIMIT_RTTIME's kill, a D-Bus client
in each helper, and nothing an idle machine can measure. A limits entry for
rtprio turns on the code that's there; a system setting.

**Block 0: left.** Not page faults (touching calloc's pages at build moved
nothing); presumably cold caches and code. Live a plan runs from its install,
so the bench's block 0 isn't the same event; what's left of it is a play's
first block with effects waking, 1.1-2.3 ms at 4 threads: past 32 and 64
frames' deadlines once, inside 128's. Not measurable offline.

## The answers

- **Load is not the limit.** One thread, 256 frames: 0.2-19.5 % of a core. At
  64 frames ~10 % more (fewer samples per block's fixed costs): 0.3-20.8 %.
- **Threads:** the six heaviest at 4 threads: 4.4-8.5 % of the wall at 256
  down from 10-18 %. The critical path caps it at ~2.5x (project C: 2.28x on
  4, 2.46x on 8; a snare track alone 45 % of the path, one long chain). 4
  beats 8 at 32 and 64 frames (hand-offs: 8.5 vs 8.8 %, at 32 11.4 vs 13.4
  %); 8 wins past 128. The pool's summed work at 4 threads is ~40 % over one thread's (35 s of
  work for ~25 s at 64 frames, project C).
- **Lowest quantum, 4 threads, engine alone:** 4 of the 6 heaviest play 64 with
  one block over its deadline, block 0; project N none. **Projects A and B** miss
  37-40 of ~130k at 64, 0 at 128: k6.
- **32 frames:** not with k6 (352 misses in A, B); otherwise load
  grows fast (10.5-11.7 % at 4 threads, 20 % on one).

## Where the worst blocks are

1. **Block 0**, ~1.9 ms at 4 threads, 4-6 ms on one, in every project: the
   first pass over a cold plan. Only the start of a play.
2. **Every 4096 frames** in A, B: the convolver's long stage whole in
   one block, ~2.3 ms however many threads (dsp-cache.md k6, written up there,
   left "later": moves the last bits of every render with a convolver).
3. **Real plugins (wrong: --pin, see above).** project D at 128, 4 threads: placeholders 3.3 % and 0
   misses; 8 Serum 2 instances 31.2 %, median block 0.88 ms, 84 of 65709 over
   2.67 ms, worst 6.6 ms. Their helpers aren't realtime (PLAN "Open from p4").
   The largest single loss found, and outside our DSP.

## What's switched off

None of the projects has a frozen track; what FL froze came as muted clips
(445 of 643 in project H) and bypassed devices. In memory, one thread at
256: `--fx-on` (bypassed devices, muted chains) +0-14 points, `--fx-on
--clips-on` +0-21: project E 14.7 -> 28.7 -> 35.7 %, C 15.7 -> 26.9 %,
F 9.3 -> 21.7 %; many projects barely move (H 13 -> 14 %).
Project E whole at 4 threads: 17.6 % at 64, one block over, block 0.

## Where the time goes (project C at 64 frames, one thread, PROFILE=1)

daw.bands 15.1 % (8 instances, the snare's chain), audio clips 14.9 %, outside the
plan 12.2 %, saturator 9.4 %, utility 4.8 %, mbdynamics 4.1 %, eq8 3.6 %. By
track the snare 21.6 %, pre master 10.1 %, master 8.5 %. Convolvers 2.5 % on
average: their cost is a spike, not a load.

## Left, if wanted

A pool of 4 below 128 frames; daw.bands at small blocks; the same round live
through a private PipeWire (playing ahead, the idle gaps, a loaded desktop).
