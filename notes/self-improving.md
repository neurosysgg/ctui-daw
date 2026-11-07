# s7: ctui-daw's engine on real-sized projects

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

The ctui-daw part of a search-based-optimization study (session 51 on).

Asked for: the engine (+ what's around it) the way c-µdsp was
done -- but a real-sized project first. s6's callgrind project (the
study's c-µdsp pass) was three tracks; a real FL project runs ~50
lanes, automation clips included. So, before any change, baselines.

**The projects** (ctui-daw `tools/genproj.c`, `make genproj`): three
made-up songs built through the model and saved as project folders --
dubstep (140 BPM, 5 bars), house (124, 4), drum & bass (174, 6), ~9 s
with the tail. Each: 48 tracks (groups Drums / Bass / Synths / FX / Vox,
returns A Reverb / B Delay / C Hall (a convolver) / D Room), 26
automation lanes (wobbles drawn on an FM cutoff, 16th-step drawn lanes,
ramps on a riser, the snare roll, the drum bus's low cut; volume, pan,
send lanes), 120-176 clips, 636-804 notes. FM basses with feedback, an
instrument rack (FM + saw) with an LFO and a random modulator and two
macros, a three-saw supersaw rack, pads, plucks, bells, arpeggiators, a
chord effect, a percussion drum rack with a reverb return; OTT
(Multiband Dynamics) on the basses, a three-band split rack on the bass
bus, six sidechains keyed by the kick, EQ Eight on almost every track
(52 in all), a mastering chain. Audio: a drum loop warped from 128 BPM,
a warped vocal phrase, riser, downlifter, impacts, a 20 s atmosphere;
the one shots and loops synthesised into each project's samples/. It
needn't sound good -- every stem was checked to make sound -- only cost
what a real one does. Drawn from a fixed seed: the same project bytes
and the same render bytes every run. The three share one layout (only
tempo, patterns and names differ), so they cost alike.

**The bench** (`tools/dawbench.c`, `make bench`; `BLOCK=N`): the
project loaded whole (no streaming, no plugins), rendered a quantum at
a time as the realtime thread plays it (`daw_render_next(r, buf,
quantum)`: the same plan and score cuts as live), each block timed;
best of 3. Baseline, gcc -O2, blocks of 256 (5.33 ms deadline):

| project | % of a core | block median | p99 | worst |
|---|---|---|---|---|
| dubstep | 22.3 % | 1.19 ms | 1.61 ms | 1.74 ms |
| house | 22.2 % | 1.18 ms | 1.59 ms | 1.73 ms |
| dnb | 23.2 % | 1.23 ms | 1.64 ms | 1.88 ms |

128-frame blocks 22.9 %, 1024 21.7 %: the plan's cost a block is small,
the DSP is what counts. Load ~30 ms, the plan's build ~47 ms. (`ctui-daw
render` of an empty project: 0.27 s, the VST3 scan cache and the WAV.)

**The plan's clock** (`make PROFILE=1`, objects in build-prof/;
ctui-daw `src/engine/profile.h`): `-DDAW_PROFILE` compiles in
CLOCK_MONOTONIC reads around every instance's process() (an effect's,
an instrument's, a MIDI effect's) and each of the plan's own steps
(automation, MIDI delivery, modulators, glides) and buffer-op kinds
(clear, copy, mix, scale, meter, stem, delay compensation, audio clips,
a rack's split), summed into the plan; `daw_plan_profile` /
`daw_plan_profile_inst` read them (zeros in a plain build). dawbench
prints them by device type / plan step, by track and by instance. Wall
time, caches and all -- where callgrind counts instructions. It costs
1.7-3 % (the clock lives in profile.c, which has its own POSIX feature
macro: musl, and glibc without pkg-config's `-D_REENTRANT`). Dubstep,
2178 ms over 9.57 s of audio:

| | instances | % of the render | % of a core |
|---|---|---|---|
| EQ Eight | 52 | 28.9 % | 6.57 % |
| Reverb (FDN) | 6 | 10.8 % | 2.46 % |
| Synth | 14 | 8.9 % | 2.02 % |
| Multiband Dynamics | 7 | 7.3 % | 1.67 % |
| audio clips (op) | -- | 6.2 % | 1.40 % |
| Chorus | 7 | 5.7 % | 1.30 % |
| Sampler | 19 | 4.3 % | 0.97 % |
| FM | 5 | 4.2 % | 0.96 % |
| Convolver | 2 | 4.1 % | 0.93 % |
| Compressor | 23 | 3.7 % | 0.84 % |
| Delay | 7 | 3.4 % | 0.77 % |
| Saturator | 10 | 2.4 % | 0.56 % |
| mix (op) | -- | 2.3 % | 0.53 % |
| Disperser | 2 | 2.1 % | 0.47 % |
| outside the plan | -- | 1.4 % | 0.31 % |
| stems, meters, delay comp., glides | -- | 3.1 % | 0.71 % |
| everything else | -- | < 1 % | |

House and drum & bass alike (EQ Eight 29.0 / 27.7 %; their audio clips
7.0 / 8.9 %: more loop, faster). The plan's own work -- automation 0.1
%, modulators 0.1 %, MIDI 0.0 %, the buffer ops but the clips ~5 % -- is
small; the
render outside the plan (the score, the transport) 1.4 %. By instance
the costliest are the reverbs and convolvers (~40 ms each, ~0.4-0.5 %
of a core), the pad's synth (8 voices, long chords), the Keys' FM; by
track the Perc Kit (four pads' EQs and a reverb), the pad, the growl
rack.

callgrind (instructions) agrees on the order: EQ Eight 33 % (all of it
in `udsp_eq_stereo`), the warped clips' `udsp_vsinc_run` 6 %, the FDN 9
%, plan.c's own 3.6 % plus its delay compensation 2 %, the crossover
3.6 %, the disperser 2.3 %. s6's "the FM synth 57 %" was a
three-track project's: in a real-sized one FM is 4 %.

**Leads** (not yet looked into; the next steps' order):
1. **EQ Eight, 29 %**: 52 instances x 6 bands on. A guess, unchecked:
   bands on but flat (a 0 dB bell or shelf: the default's bands 2, 4,
   7 in genproj's EQ) still filter. Skipping identity bands would
   change no bits. Then the band cascade itself (c-µdsp's eq.c).
2. **The reverbs, 11 %** (six FDNs, the most per instance with the
   convolvers).
3. **Audio clips, 6-9 %**: the warped clips' varispeed sinc.
4. **Multiband 7 %, chorus 6 %, synth 9 %** (voices).
5. The plan's buffer ops (~5 %: mix 2.3, stems 0.9, meters 0.9, delay
   compensation 0.7) -- to check: a stem op with no stem wanted still
   costs 0.9 % (its fader's ramp is worked out before the op looks).

## s7, the leads taken (session 52)

Every change the same bits: dawbench now prints an FNV-1a hash of the
render (and `--dump F` its floats), the three projects' hashes at blocks
of 256 unchanged on gcc -O2 and -march=x86-64-v3 (264649dc... /
1dbb8c8a... / fb10ba72...); c-µdsp's ulp hashes vs before on gcc -O2,
x86-64-v3, AVX, the scalar build; its suites in all ten variants;
ctui-daw's 1973 assertions on gcc, -v3, clang and SAN=1.

| | before | after |
|---|---|---|
| render, gcc -O2 (% of a core, dubstep / house / dnb) | 22.3 / 22.2 / 23.2 | 16.5 / 16.4 / 17.0 |
| render, -march=x86-64-v3 | -- | 14.9 / 15.0 / 15.5 |
| block median (dubstep, 256) | 1.19 ms | 0.87 ms |
| EQ Eight (dubstep, PROFILE=1) | 630 ms | 220 ms |
| daw.reverb | 236 ms | 136 ms |
| the warped clips (op audio) | 134 ms | 81 ms |

1. **EQ Eight**: the guess was wrong -- eq8.c already skipped flat
   bands. Its cost was the recurrence's latency, ~17 cycles a section
   a frame, seven sections (a 48 dB cut and three bells) one after
   another. c-µdsp's new `udsp_eq_chain(bands, n, io, frames)`: the
   bands' sections as one wavefront in vector lanes (disperse.c's:
   section k in lane k, a frame behind; a ramping band on its own), the
   same bits as udsp_eq_stereo band by band (tests: 1-8 bands, ramps,
   calls of 1500 .. 1). Kernel (seven sections, 1024 frames): 26.2 ->
   8.1 us gcc -O2, 26.1 -> 6.7 -v3, 24.4 -> 8.8 clang (gcc needed the
   channel loop unrolled: 11.0 before). And eq8.c renders a whole block
   when nothing glides (no smoother moving, no ramp: the periods'
   updates would be no-ops) instead of 32 frames at a time.
2. **The reverbs**: the FDN's eight lines in lanes (`fdn.c`'s
   fdn_lanes: the read's Hermite, the damping, the Hadamard's butterflies
   as lane swaps, the push; AVX2 gathers for the taps; the outputs' sums
   still in line order). 78.9 -> 42.3 us gcc -O2 (1.9x; gcc needed every
   small loop unrolled -- rolled, the state spilled and it was *slower*,
   90.6), 74.2 -> 35.1 -v3, 2.2-2.5x clang. `-fno-strict-aliasing`
   (pipewire's pkg-config flags, so all of ctui-daw's) measured: no
   difference to any kernel. The device: whole blocks when settled, its
   two wet cuts through udsp_eq_chain.
3. **The warped clips**: vsinc's weights four taps a step in double
   lanes (SSE2 / AVX intrinsics, AVX2 gathers for the table), a stereo
   input's two dot products in four-float lanes. 186 -> 111 us gcc
   -O2, 167 -> 110 -v3 (1.5-1.7x): now the conversions (double -> int ->
   double -> float a tap) and table reads. A new test holds it to the old
   tap-at-a-time code (kept in sinc_test.c) at speeds 0.37 .. 6, 1-3
   channels, both window edges: exact, or within 1e-5 under clang with
   FMA (it fuses the reference's taps by default; c-µdsp's DESIGN.md "Bits").
4. Not done: Multiband (10 % now; its crossover is a DAG, not a chain --
   a wavefront needs a per-lane input shuffle), the chorus (7.6 %: its
   voices x channels are four lanes, the FDN's recipe), the synth (12 %).
5. The stem op's delay runs whether a stem is wanted or not on purpose
   (plan.c: stems stay in step): left.

**The two calls below, built later in session 52** (notes/daw.md "The
engine's speed: two calls"): automation every control period (renders
the same bits at any block size; the projects' hashes now 64f24f4c... /
bc78a894... / eed33266...), effects asleep under -90 dBFS live only
(16.5 -> 15.8 % of a core, within -85 dB of the render).

**Found: automation is sampled once a block.** The renders differ by
block size (from frame 234 at 128 vs 256, up to 0.07): `automate()`
(plan.c) evaluates every lane at the block's first frame. With it off
the three projects give the same bits at blocks of 100, 128 and 256 --
it's the one thing that does. A choice to make: lanes at
the effects' control period (DAW_FX_STEP, 32 frames, counted from the
song's start) would make renders block-size independent again, at a
cost of moving every automated render's bits once.

**Measured: silence.** Effects get all-zero input in ~17 % of their
process() time (~11 % of the render; scratch instrumentation, not kept):
71 ms of dubstep's 1392 also give zeros out (a filter at rest -- skippable
without a bit changing, if a device can tell its state is all zeros),
101 ms ring out tails. A tail-based skip (Ableton's sleep) would save
more but changes bits (a call to make). These made-up projects play
almost throughout; a real one has more gaps.

## s7, the next leads (session 53)

Lead 4 -- the synth, Multiband, the chorus -- and FM and the reverb on
the way. The same bits throughout: the render hashes at 256 unchanged
on gcc -O2 and -v3 (64f24f4c... / bc78a894... / eed33266...) and under
clang (a4e43941... / db021117... / 9031d885..., which HEAD gives too:
clang's renders differ from gcc's, before this session as well -- to
look into, ctui-daw's CLAUDE.md says they shouldn't); c-µdsp's ulp
hashes vs HEAD in gcc -O2, -v3 and scalar; its suites in every variant;
ctui-daw's 38 suites on gcc, SAN=1, TSAN=1, -v3, clang.

| | before | after |
|---|---|---|
| render, gcc -O2 (% of a core, dubstep / house / dnb) | 16.8 / 16.6 / 17.3 | 14.5 / 14.5 / 14.9 |
| render, -march=x86-64-v3 | -- | 12.8 / 12.9 / 13.3 |
| render, clang -O2 | 16.1 / 16.1 / 16.6 | 13.7 / 13.8 / 14.4 |
| block median (dubstep, 256) | 886 us | 769 us |
| the synth (dubstep, PROFILE=1) | 192 ms | 141 ms |
| Multiband | 164 ms | 113 ms |
| the chorus | 123 ms | 85 ms |
| FM | 91 ms | 57 ms |
| the reverb | 140 ms | 114 ms |

1. **The synth**: callgrind put 45 % of it in control(), every 32
   frames: a loop over all 282 knobs' smoothers to find the gliding
   ones, the matrix's 16 rows (most off) twice per voice, and per voice
   two `udsp_note_inc`s and a cutoff `udsp_exp2` -- a chain of eleven
   double divisions each, ~230 cycles. Now a bitset of the gliding knobs
   (val() one load: every knob's value in its smoother), the matrix over
   the rows with a source, and the increments and the filter's
   coefficients only when their inputs move (ctui-daw cr.h `DAW_MEMO`,
   the last argument and value; NaN at first). The audio half (two
   oscillators, the ZDF, two envelopes a voice) left: the ZDFs of the
   voices side by side in lanes measured no faster here (a voice or two
   sound at a time; the transposes and idle lanes cost the overlap) and
   were dropped.
2. **FM**: the same control code (427 knobs); memos on its operators'
   increments, levels, key gains, cutoff and filter. 91 -> 57 ms.
3. **Multiband**: three bands are seven sections a channel in a graph
   -- each split's first section, its low and high second, band 0's
   allpass at split 1. c-µdsp's xover.c runs them as one wavefront: four
   4-lane vectors (both splits' firsts, their lows, their highs, the
   allpass + two idle lanes), each a frame behind the one feeding it, one
   shuffle a step; the edges masked. 3.8-4.3x on the kernel; a test holds
   it to the old section-at-a-time code (kept in xover_test.c) at calls
   of 1 .. 256, retuned, in place. The device: whole blocks when the
   splits settle. The three compressors (their detector and ballistics
   recurrences one band after another) are what's left: ~40 % of it.
4. **The chorus**: its four reads a frame (two voices x two channels;
   three in ensemble) now a run of 64 at a time -- the delays first, the
   sweep through c-µdsp's new `udsp_osc_sines`, then `udsp_line_reads`
   (out[j] what `udsp_line_read` gives after j more pushes) where every
   delay reaches back before the run, else a frame at a time; the pushes
   after (`udsp_line_write`). The reads were no faster as gathers on
   SSE2 (2.19 vs 2.20 ns a frame): a read's four taps lie side by side,
   so `udsp_vtaps` loads each lane's four at once and transposes (1.21;
   x86-64-v3 1.71 -> 0.85), gathering only where a lane wraps the ring.
5. **The reverb**: the FDN's reads through the same `udsp_vtaps` --
   1.3x on SSE2, 1.1x on v3 (its AVX2 gathers were most of the way).

What's left, by PROFILE=1 (dubstep, 1430 ms): EQ Eight 15 % (a
wavefront already: 52 instances), the synth 10 %, the reverb and
Multiband 8 % each, the sampler 7 %, the convolver, the chorus, the
audio clips, the compressor (23 instances) 6 % each.

## s7, items 1-3

1. **clang vs gcc**: not the engine. Projects made by the same genproj
   render the same bits under both (64f24f4c / bc78a894 / eed33266);
   the difference was genproj's: the hats' `note(..., 36 + (int)(rnd()
   * 4), (float)rnd_in(0.4, 1))` drew its two randoms in the compiler's
   argument order (gcc right to left, clang left to right), so each
   compiler made its own projects from track 13 on. The velocity is now
   drawn first, as gcc did: the projects, and every hash written down,
   stay as they were; clang's genproj writes the same files.
2. **The compressors side by side**: c-µdsp `udsp_udcomp_gains` (n <= 4
   up / down compressors, Multiband's bands), their RMS and smoother
   recurrences (both `s = x + a (s - x)`, RMS's with a = its pole) frame
   by frame together in scalar code -- `follow()`, no lanes or
   transposes: the CPU overlaps the chains. gcc -O2 needed `UDSP_UNROLL`
   on the rows (else the states stay in memory). Three bands 23.6 ->
   16.1 us per 1024 frames (gcc -O2), then instruction-bound: ~82
   instructions a band-frame at IPC ~4 -- runs of 16-128 frames, to
   overlap a run's smoother with the next run's vector passes, were
   slower at every length and dropped. So fewer instructions: exp2's and
   log2's Horner loops unrolled (`UDSP_UNROLL`: the counter and table
   loads were as many as the arithmetic at -O2), the key's peak and
   squares in lanes (`udsp_vlr`: W stereo frames into two vectors; vabs
   loses only -0's sign and a NaN's, which the floor and log2 never
   see), the floors folded into the log pass. comp 6.2 -> 5.4 us, udcomp3
   16.1 -> 15.2 (gcc -O2; v3 8.9). Multiband 113.8 -> 96 ms, the
   Compressor 79 -> 72 (dubstep, PROFILE=1). The Compressor's one chain
   a device (peak, by default and in genproj) leaves nothing to overlap.
3. **The synth's audio half**: the ADSR as a loop per stage (the
   switch's operations a frame, in order; a held sustain or idle a
   fill) and `udsp_adsr_skip` (env 2 is only read at the periods'
   starts); the ZDF's mode out of the loop, and `udsp_zdf_monos`: the
   sounding voices' filters side by side, as the compressors (four 3.1x
   on gcc, 3.3x clang). Both under `UDSP_NO_SLP`: hoisting the mode let
   gcc's SLP pack ic1 / ic2 into one vector (shuffles on the chain, 6.9
   -> 11.0 us); clang packs them too when the one filter is zdf_rows()'s
   first row, so a single filter keeps a function and loop of its own.
   The synth 141 -> 132 ms: its voices rarely overlap (a voice or two
   at a time, session 53), so the filters gain least where most of
   the synths are.

The three projects (`make bench`, 256): gcc -O2 14.0 / 14.2 / 14.5 %
of a core (14.5 average after session 53), -v3 12.6 / 12.5 / 12.8, clang
13.4 / 13.5 / 14.2 -- the same hashes on all three.

Each of them is held to the code before it by a test (dyn_test:
three side by side vs one at a time; adsr_test and zdf_test: the old
loops kept as references, random gates / settings / block lengths,
1-6 filters of mixed modes), c-µdsp's ulp `dyn` hash (udcomp added to
it) the same as HEAD's in every build but gcc-O2-v3-fma (contraction
moves with the code: allowed), and ctui-daw's render hashes.

## s7, the sampler, the reverb, the convolver's head

Item 1 and most of item 2 of the list below as it stood, every change
the same bits (the render hashes 64f24f4c / bc78a894 / eed33266 on gcc
-O2, -v3 and clang; c-µdsp's whole ulp table identical to HEAD's in
every build, `make check`'s ten variants; ctui-daw's suites on gcc,
SAN, TSAN, -v3, clang).

1. **The sampler** (94 -> 20 ms, dubstep PROFILE=1). Its 19 instances
   are mostly silent (273 k control periods, 203 k voice-periods), so
   first the idle cost, in ctui-daw: a bitmask of the sounding voices
   (no 64-voice scans), a silent period written as zeros (what the
   empty mix times the volume is: +0), the volume's exp2 memoised
   (`DAW_MEMO`) and each voice's step only when its semitones change
   (`step_of`), the window filled a run at a time (a libc memcpy a
   frame was 6.4 M calls). 94 -> 30 ms. Then c-µdsp's
   `udsp_resample_cubic`: 95 % of the calls were drums at their root
   (step exactly one frame, fraction 0), now a copy -- what the
   Hermite at x = 0 gives up to a zero's sign, which the mix's adds
   lose; the rest UDSP_W outputs at a time, each lane's four points
   one load and a transpose (`udsp_vcols4`, out of `udsp_vtaps`),
   `udsp_vhermite`. 30 -> 20 ms. The ADSR's held fill was already
   the stage loops above: nothing left there.
2. **The reverb** (113 -> 101 ms). The FDN's lines' pushes wait for
   the end of a 16-frame block -- a read never reaches nearer than the
   shortest line (285 frames at 48 kHz, size 0.2), so the block reads
   none of its own -- then go in as runs (transposed, vector stores),
   and the two outputs' sums are taken across frames: no lane picked
   out a frame at a time (149 M + 88 M instructions before). Below ~3.4
   kHz a block wouldn't fit: a frame at a time, as before. ulp's fdn
   case now runs 120 uneven calls (the rings wrap) at 48 and 3 kHz; a
   block made too long on purpose showed up there as different bits.
   What's left is each frame's own work (the reads' transposes, the
   Hermite, the Hadamard, the input diffusers); reading a line across
   frames (four a load while its whole delay holds) would mean
   transposing back for the Hadamard -- not worth it for ~0.2 %.
3. **The convolver's head**: `udsp_conv_direct`'s sum over 64 taps was
   one chain of adds (latency-bound); four outputs' vectors side by
   side, each its own chain in the taps' order, 2.2-2.4x. On the way:
   gcc 16 -O2 kept those four sums on the stack (a store and a load a
   tap, 1.24x slower than before) because `udsp_vload` was a memcpy --
   it splits one into two 8-byte loads and leaves the vector in memory.
   `udsp_vload` / `udsp_vstore` are now a `may_alias`, `aligned(4)`
   vector dereference: no kernel slower (a full matrix vs before, the
   outliers re-run back to back), clang's disperse64 1.10x. The
   convolver as a device only moved ~5 %: its FFTs and spectra MACs
   are the rest, already vector code.

The three projects (`make bench`, 256, pinned to a core, 5 runs, A/B
against HEAD's binary back to back): gcc -O2 14.4 / 14.4 / 14.9 ->
13.3 / 13.4 / 13.8 % of a core, -v3 11.8 / 11.7 / 12.1 (12.6 before), clang 12.8 / 12.9 / 13.2 (13.7). c-µdsp's bench/README.md
has the kernels' numbers.

## s7, the audio clips' weights

The note's plan (one mu a side at speed <= 1, where the scale is a
power of two) didn't fit the projects: their loops play faster than
1 -- dubstep 140 BPM over 128 / 120 BPM loops is 1.09 / 1.17, dnb
1.36 / 1.45, house 0.97 / 1.03 -- and above 1 each tap's distance is
its own rounding. So instead, for any speed (c-µdsp `udsp_vsinc_run`,
callgrind: the weights ~66 % of its instructions, the stereo dot ~23 %):
- the table as pairs, each point followed by its step to the next (the
  read's t1 - t0, the same float subtraction made once at init): a lane
  one 8-byte load and no subtraction. Twice the floats (128 KB at 32
  zeros; `udsp_vsinc_floats` says so, ctui-daw sizes by it).
- the distances d0 - p + t stepped by 4 instead of made per group:
  exact in double (a few hundred frames and 32 bits of fraction), so
  the same values.
- AVX2's gather of the pairs: slower than the four loads on Zen 3 (85
  vs 75 us the bench's call at -v3), left out with the old gather.
- the stereo dot taken as the weights come (no store and reload of
  them): ~3 %, not kept.

The kernel 112 -> 82 us (gcc -O2), 110 -> 76 (-v3), 115 -> 83 (clang)
(c-µdsp bench/README.md). What's left is the conversions
per four taps (to int, back, to float). The three projects (pinned, A/B
back to back, three runs each): 13.1 / 13.2 / 13.6 -> 12.9 / 13.1 / 13.2
% of a core, the render hashes unchanged. Gates: c-µdsp `make check`,
ulp.py's whole table = HEAD's (ulp hashes the table's points only, so
its hash is before's), sinc_test's tap-at-a-time reference reading the
pairs' points; ctui-daw's suites plain and SAN against the checkout.

## s7, EQ Eight's wavefront

callgrind: 91 % of EQ Eight's instructions are `udsp_eq_chain`'s
wavefront, ~143 a frame for the usual seven sections (a 48 dB cut, three
bells). It was latency-bound: each step's input is the last step's
output, a section's output six operations after its input (~19 cycles
with the shift), against ~15 for one section's own recurrence and ~20
of work per frame on SSE. c-µdsp's new wavefront (bench/README.md),
the same bits:
- lanes 2j and 2j + 1 are section j's left and right: the hand-off one
  shuffle a vector, the frame in and out one 8-byte load and store
  (before: a channel's sections in their own vectors, the hand-off an
  extract, a splat and a shuffle).
- section j at frame n - 2j where the registers allow (L = 2: the
  hand-off gets two steps). It keeps two steps' outputs, 4 G vectors
  live, so SSE spills past three vectors and keeps L = 1 there --
  which is the seven sections (G = 4) on the default build. AVX keeps
  L = 2 and at G = 4 the outputs in memory on purpose (an empty asm
  hides their address; store forwarding fits in two steps).
- the head, middle and tail as their own loops (no per-step input or
  output checks in the middle), each step's output buffer a constant
  index.
- the lanes set up as floats and loaded a vector at a time: clang kept
  the per-lane-built vectors in memory and stalled on each load (no
  store forwarding from four stores to one load), ~0.3 us a call from
  two vectors up -- the old kernel too (its calls of 32 at 2x gcc's).
  gcc's `-Wmaybe-uninitialized` in eq.c went with it.

The kernel (seven sections, 1024 frames): 8.19 -> 6.53 us gcc -O2,
6.66 -> 4.05 -v3, 8.71 -> 7.84 clang; at the device's calls of 256
clang 9.78 -> 8.14 (before the setup fix it was slower than the old,
10.5). Slower only at 13-16 sections in calls of 32 (L = 2's longer
head and tail; +19-21 % on -v3, a rare mix). Tried and dropped: `2.0f
* v` as a multiply by an opaque 2 to move adds to the idle multiply
pipes (no change: not port-bound), lag 3 and 4 (no better than 2), the
memory ring on SSE (no faster for gcc). Found on the way: the earlier
old/new tables of this session ran both binaries at once on one core
(`paste <(old) <(new)`); every number above is from runs one at a time.

EQ Eight 224 -> 199 ms (dubstep, PROFILE=1). The three projects
(pinned, A/B back to back, three runs): gcc -O2 13.1 / 13.3 / 13.4 ->
12.9 / 13.2 / 13.2 % of a core, -v3 11.5 / 11.7 / 11.7 -> 10.8 / 11.1 /
11.0, clang 12.6 / 12.9 / 12.9 -> 12.3 / 12.7 / 12.6; the hashes the
same on all three. Gates: c-µdsp `make check` (ten variants), ulp.py's
raw hashes = HEAD's in all eleven builds with a new `eq_chain` case (1-26
sections, uneven calls); ctui-daw's 38 suites on gcc, SAN, TSAN, -v3,
clang.

## s7, next session

In this order (dubstep's PROFILE=1 after the wavefront above: EQ Eight 15.7 %,
the synth 10.7 %, the reverb 7.8 %, Multiband 7.4 %, the chorus 6.8 %,
the convolver 6.2 %, the delay 5.9 %, the compressor 5.7 %):
1. ~~**EQ Eight on SSE**~~ -- session 54, decided: ctui-daw
   builds for x86-64-v3 by default (`make ARCH=` the SSE2 one, in
   build*-sse2/; linked `-z x86-64-v3`, so glibc refuses it on an older
   CPU; musl doesn't check). 12.3-12.5 -> 10.3-10.6 % of a core, the
   same bits. SSE2's register-bound wavefront (two-operand SSE's 41
   register copies in 133) stays as is; run-time dispatch in c-µdsp
   (target_clones / ifuncs) only if a second CPU ever matters.
2. ~~c-µdsp disperse.c~~ -- session 54. No clang stall to speak of
   (the float setup alone: +-5 %); what cost was the remainder past the
   last whole wavefront running a stage at a time (41 stages dearer
   than 64 at -v3) -- now a padded wavefront (1.1-3x where there's
   one; disperse64 1.37x gcc SSE2, 1.17x / 1.23x clang) -- and ctui-daw
   calling it 32 frames at a time even settled (29 -> 19 ms in
   dubstep). Found on the way: `udsp_vsplat` lost a -0 (+0 + -0), every
   vector path's broadcast against the scalar build's; now a broadcast,
   held by disperse_test's stage-at-a-time reference.
3. Smaller, if still worth it: `follow()` across rows as one 4-lane
   vector with transposes (~15 % of udcomp3); the synth's oscillators
   (polyBLEP saw/square, ~15 instructions a frame); the convolver's
   spectra MACs two partitions a pass over the accumulator (the same
   order: ((acc + t0) + t1)); ~~the delay~~ (session 54: a chunk at
   a time -- reads, band, pushes each at once -- 69.5 -> 39.7 ms, the
   same bits). Not on the list but next in size: ~~the Saturator~~
   (session 54: settled blocks through c-µdsp's new udsp_shape_mix,
   the curves in lanes: 56.5 -> 22.4 ms, the same bits).
4. ctui-daw: tests/driver_test.c's `-Wstringop-overread` from
   PipeWire's spa/pod/builder.h (gcc 16), seen when it recompiles.

## s7, for later (parked after session 54)

Decided at the end of session 54: what's left goes here, for later --
the next session went to a different, bigger idea. Dubstep's
PROFILE=1 after session 54 (gcc -v3, 10.0 % of a core): EQ Eight 12.4 %, the
synth 11.8 %, the reverb 8.7 %, the chorus 6.9 %, Multiband 6.8 %, the
convolver 6.1 %, op audio 5.5 %, the compressor 5.4 %, op mix 5.3 %,
FM 5.0 %, the delay 4.0 %, the Saturator ~2.2 %. Biggest first:
- **The chorus** (69 ms, 7 instances): session 53 made its reads runs;
  not looked at since -- whether the delay's chunking (reads, band,
  pushes each at once) or settled blocks apply.
- **op mix** (53 ms): the plan's own summing of tracks into buses --
  not looked at; likely plain adds in lanes (the order of the sums is
  the bits: keep it).
- **The Saturator's DC blocker** (most of its 22 ms left): one
  udsp_eq_stereo section over the block.
- **The delay's rest** (40 ms): two smoothers stepped a frame at a time
  in its mix loop; a settled block could take constants.
- Item 3's leftovers: `follow()` across rows (~15 % of udcomp3), the
  synth's oscillators (polyBLEP), the convolver's MACs two partitions a
  pass.
- Item 4: driver_test's `-Wstringop-overread` (PipeWire's header, gcc
  16).
- EQ Eight (still the largest): on -v3 its wavefront is what's left;
  SSE2 register-bound (item 1).
