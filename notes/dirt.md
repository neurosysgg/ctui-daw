# The dirt of a heavy dynamics chain

(Session 126: a short note from a web chat, "noise & aliasing in heavily
stacked dynamics chains", taken as outside advice and measured against
what ctui-daw and c-µdsp are. Nothing of the engine changed: a tool,
`tools/dirt.c` (`make dirt`), and this.)

The question: a dubstep chain stacks ~8 OTT-style squashes with
distortion between them. Where does the accumulated dirt come from, and
which engine-level fix removes the unwanted part without touching the
fizz that's meant to be there: 64-bit precision, oversampling, or better
oscillators? The note's hypotheses:

- H1: float32's rounding noise doesn't matter, even after 8 squashes.
- H2: aliasing compounds across nonlinear stages and is the main
  inharmonic dirt.
- H3: the squash's gain modulation makes sidebands oversampling can't
  remove (in band, not aliases).
- H4: band-limited oscillators matter more the deeper the stack.
- H5: a global 384 kHz offline render ~ oversampling per node, at much
  higher cost.

The short version: **the dirt of a deep stack is the squash's own
makeup gain, compounding.** A band that holds nothing loud enough to
reach the squash's thresholds (the 3-Band Squash's low and high bands at
+10.3 dB out) gets +10.3 dB every stage, whatever it holds: float
rounding, aliases, a sample's noise floor. 8 stages are ~+80 dB on it;
once it crosses the floor (-80 dB) the upward boost joins (to +30 dB a
stage) and it jumps. Oversampling and f64 shrink the seed, the stack
grows it back. What fixes it is in the squash (below, "What to do").

## The tool

`dirt [e1..e5] [--csv FILE]`, ~6 s. Chains of the engine's own devices,
driven directly as tests/fx_test.c drives them (no project, no plan): `o`
daw.multiband at its 3-Band Squash preset (presets/daw.multiband/),
`s` daw.saturator, +18 dB into the hard curve, its own oversampling off.
Three ways: **base** (all at 48 kHz), **nl** (each `s` alone at 4x
through c-µdsp's os.h: oversampling only the nonlinear nodes), **island**
(the whole chain at 4x, one up and one down: what a global high-rate
render is, short of the hosted plugins). Measured in doubles over 65536
frames after 1.5 s of warm-up, a 7-term Blackman-Harris window (a pure
sine measures -152 dB off its line: the floor):

- **alias**: a 2345.6 Hz sine in (not a divisor of the rate: a 1 kHz
  tone's aliases land on its harmonics), the energy off its harmonics
  (+-14 bins) against the whole, and by the squash's bands (under 88 Hz,
  to 2.5 kHz, above).
- **sb**: 110.3 + 1712.9 Hz in, both in the middle band, the energy at
  1712.9 +- k 110.3 (k 1..8) against 1712.9's: the low tone's ripple
  riding the band's gain. A single tone can't show it: its gain ripples
  at 2 f0, so the sidebands land on its harmonics.
- **inh**: a saw in, the energy off its harmonics against the whole.

f64 is measured by a perturbation instead of an f64 engine (which would
move every golden): each stage's output times (1 + eps u), u uniform in
[-1, 1], against the clean run, and at 2 eps (6.0 dB more: the
perturbation propagates linearly, so the residual scales with eps).

## What it measured

e1, the perturbation (eps 2^-20, 16 of f32's 2^-24, at every sample of
every stage; gain: the residual over the output over one stage's own
-125.2 dB), two tones at -18 dBFS each:

| chain | out dBFS | residual dBFS | gain dB | where |
|---|---|---|---|---|
| o | -16.9 | -142.0 | 0.0 | |
| oooo | -16.7 | -111.4 | 30.5 | above 2.5 kHz |
| oooooooo | -16.7 | -72.0 | 69.9 | above 2.5 kHz |
| sosososo | -17.0 | -125.6 | 16.6 | |

~10 dB a stage, and nearly all of it from the first stage's perturbation
(injected there alone: 69.4 dB through 8). The two tones leave the high
band only the crossover's leakage, between its thresholds: no gain from
its compressor, its +10.3 dB out applied every stage. Not chaos: 2 eps
gives 5.9 dB more. At the level of real f32 rounding (eps ~2^-24) that's
~-96 dBFS after 8, -86 after 9.

The seed, measured directly: the crossover's low band (LR4 at 88 Hz,
c-µdsp's xover.c, Simper's SVF) against the same filters in doubles,
a C6 saw in: **-162.5 dBFS** f32 rounding at 48 kHz, **-156.8** at 192
(the poles nearer the unit circle). The whole squash's floor under 88 Hz
after one stage is ~-153 dBFS.

e2, oversampling (cost: % of a core, both signals):

| chain | mode | alias | under 88 | sb | cost % |
|---|---|---|---|---|---|
| (none) | base | -152.3 | | -166.7 | |
| s | base | -37.0 | -107.8 | -12.5 | 0.06 |
| s | nl / island | -64.2 | -108.4 | -12.5 | 0.28 |
| o | base | -132.1 | -145.6 | -90.1 | 0.10 |
| o | island | -127.9 | -138.2 | -90.2 | 0.44 |
| oooooooo | base | -75.7 | -75.7 | -78.4 | 0.79 |
| oooooooo | island | -69.3 | -69.3 | -78.8 | 3.16 |
| sosososo | base | -6.5 | -6.7 | 0.6 | 0.62 |
| sosososo | nl | -6.3 | -6.4 | 0.8 | 1.52 |
| sosososo | island | -6.2 | -6.3 | 0.5 | 2.51 |
| ssss | base | -14.0 | -54.9 | -6.6 | 0.22 |
| ssss | nl | -35.3 | -82.1 | -6.4 | 1.12 |
| ssss | island | -27.0 | -56.3 | -6.7 | 0.96 |

e3, one squash's time knob (its attacks and releases scaled):

| time % | 10 | 25 | 50 | 100 | 200 | 400 | 1000 |
|---|---|---|---|---|---|---|---|
| sb base | -70.2 | -78.1 | -84.1 | -90.1 | -96.1 | -102.1 | -107.0 |
| sb 4x | -70.2 | -78.1 | -84.1 | -90.2 | -96.1 | -102.2 | -110.8 |
| alias base | -126.6 | -131.0 | -129.6 | -132.1 | -132.4 | -133.3 | -133.4 |

e4, a saw at -6 dBFS through n squashes (8i: the 8 at 4x), inh dB:

| note | osc | 0 | 1 | 2 | 4 | 8 | 8i | 0+s | 8+s | 8i+s |
|---|---|---|---|---|---|---|---|---|---|---|
| C6 | naive | -15.7 | -11.1 | -7.3 | -4.8 | -4.9 | -4.9 | -19.7 | -4.1 | -4.0 |
| C6 | PolyBLEP | -31.1 | -27.6 | -26.9 | -26.7 | -26.7 | -26.7 | -21.7 | -21.9 | -27.3 |
| C6 | additive | -151.9 | -118.3 | -113.0 | -101.1 | -61.5 | -56.1 | -21.7 | -23.3 | -37.1 |
| C7 | naive | -12.8 | -11.0 | -8.9 | -7.5 | -8.5 | -8.5 | -16.8 | -7.9 | -7.9 |
| C7 | PolyBLEP | -28.5 | -29.1 | -29.4 | -29.7 | -29.5 | -29.2 | -18.9 | -27.2 | -30.4 |
| C7 | additive | -151.5 | -124.9 | -122.1 | -109.3 | -44.4 | -40.6 | -18.9 | -26.9 | -41.2 |

The additive saw's off-harmonic energy, by stage, is all under 88 Hz (a
C6 has no harmonic there): -131.8, -121.7, -111.8, ... -61.5 dB, 10.0 a
stage. At C7 the band reaches the floor at the 8th and the upward boost
takes it from -79.7 to -44.4 in one stage (with the floor at -40: -69.7,
still 10 a stage).

e5, the squash's floor, through 8 (gain: e1's; alias: sosososo's; inh:
C6):

| floor dB | gain dB | alias base | alias 4x | inh PolyBLEP | inh additive |
|---|---|---|---|---|---|
| none | 69.9 | -4.9 | -4.8 | -5.7 | -6.1 |
| -80 | 69.9 | -6.5 | -6.2 | -26.7 | -61.5 |
| -60 | 69.9 | -8.2 | -6.7 | -26.7 | -61.5 |
| -40 | 69.9 | -8.8 | -7.9 | -26.7 | -61.5 |

## The hypotheses, answered

**H1: true per operation, false for the stack.** f32's rounding is
-155..-165 dBFS where it's made, and in a band with music in it it stays
there (the squash moves noise and signal together). In a band with
nothing in it the makeup compounds it: ~-96 dBFS after 8 at a rounding's
size, -61.5 dB under a C6 saw (all of it rumble under 88 Hz). But the
same +80 dB lifts every seed, and the real ones are far louder: a 16-bit
sample's noise floor (-98 dBFS), a reverb's tail, a plugin's hiss --
lifted until they reach the band's thresholds (~-35 dBFS), where the
compression holds them. An f64 engine would push the rounding seed down
~150 dB and leave every seed that matters, at the price of half the AVX2
lanes and every golden. **Not worth it.** f64 state in the crossovers
alone (the note's middle option) removes only part of the rounding seed
(the crossover's -162.5 of the squash's ~-153 dBFS) and likewise leaves
the louder seeds as they are.

**H2: true for the saturator, not for the squash.** The hard curve at +18
dB: -37 dB aliasing at the rate, -64 at 4x (4x isn't enough for a hard
clip; the saturator's existing 4x option is this). The squash alone
makes none worth the name: -132 dB at the rate, which is its noise. But
in a stack with squashes after it, **oversampling the distortion buys
nothing** (sosososo: -6.5 / -6.3 / -6.2): the sine leaves the low band
empty, the saturator's aliases land there, and the next squash lifts
that band towards its threshold whatever its level (upward at 4.17:1, so
27 dB less in comes out ~6.5 dB less, and the next stage takes most of
that too). The cleanup is undone by the next squash's upward boost.

**H3: true.** The sidebands follow the time knob at 6.0 dB per halving
(-70 at 10 %, -107 at 1000 %) and don't move at 4x (to 0.1 dB, bar the
slowest, where 4x's -110.8 is its noise floor showing). The fizz is gain
modulation, set by attack and release. The note's "grit knob decoupled
from the time constants" would be a smoother on the gain signal: one
knob, doable, and nothing to do with oversampling.

**H4: the oscillator matters at the source, the stack levels it off.**
Naive -16 dB, PolyBLEP -31 (at C6; c-µdsp's 2-sample PolyBLEP is weak up
there), ideal -152. Depth makes naive worse (to -5: its aliases spread
into the empty bands, which get lifted), PolyBLEP only ~4 dB (its aliases
sit up top beside harmonics: nothing to reweight), and the ideal saw
grows by the makeup mechanism (H1). A saturator after it (+s) hides the
difference: -22 to -27 dB whichever oscillator, its own aliasing
dominant; at 4x (8i+s) the ideal saw's -37/-41 vs PolyBLEP's -27/-30 is
where a better oscillator would show. A minBLEP or mipmapped wavetable
is worth it for leads at the top octaves, at any depth.

**H5: false; a global high rate is worse here.** The island costs 4x
everything (3.16 vs 0.79 % for 8 squashes) and measures worse:
- cascaded clippers inside one 4x island feed each other their
  ultrasonic harmonics (ssss: -27 island vs -35.3 per node); resampling
  around each node band-limits between them;
- the squash's top band at 192 kHz spans 2.5-96 kHz, so it lifts what's
  up there too, and its filters' rounding is 6 dB worse (-69.3 vs -75.7).

The note's "oversampled island" in the plan (upsample once around a run
of nonlinear nodes) is wrong for the cases measured: per node wins.

## What to do

Nothing for v0.1 (the freeze), and none of the note's engine changes:
no f64 engine, no global rate, no islands in the plan. What the numbers
point at, after it:

1. **The squash's floor gating its makeup too** (daw.multiband: a band
   under the floor passes at unity, not +out). That stops the 10 dB a
   stage at its root, from any seed, and changes nothing above -80 dB
   (the band levels everything audible is at). It departs from what the
   preset copies, but only below -80; an FL import's render moves only
   there. Measure with e4 / e5 before and after; the goldens with squashes
   in them will say what moved.
2. Optionally a hiss gate per band, its threshold above the seeds that
   matter (a sample's -98 dBFS). That's the floor raised, which e5 shows
   doing little on its own while the makeup still compounds, so it only
   helps after 1.
3. The saturator's 4x stays the user's call (and its default off: the
   goldens). Measured it does what it says, alone; in a squash stack it
   can't.
4. A better oscillator (minBLEP, or a mipmapped wavetable) for the
   synth's saw and square at the top octaves: c-µdsp's, with its tests.

Not answered here: whether the compounding hiss is wanted (the note's
blind A/B on real stems, the user's to run). The daw.md entry on sleeping
effects (a wake's step lifted 30-40 dB by an upward compressor, "there's a
charm to it") is the same mechanism and the same call; 1 would quiet that
too. The test signals are worst cases on purpose: a single sine or a saw
leaves bands empty. In a dense mix the bands are full and the makeup is
compressed away, so a real stem through the same chain is the next
measurement (the tool reads no files yet: a WAV in is a small step).
