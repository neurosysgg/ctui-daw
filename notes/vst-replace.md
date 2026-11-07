# Third-party plugins replaced by ctui-daw's own on FL import

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

The question (sessions 63-64): of the third-party plugins the FL
test projects use, how many could the importer (notes/flp.md) replace with
ctui-daw's built-ins -- Kilohearts' Convolver first. Planned here,
built in later sessions (v1 in session 65, v2, v3a and v3b in 66).
The order decided: **1) map what ctui-daw already has into the
converter, 2) find and triage the missing pieces;
iZotope's mastering suite at the very end** (if its states can be read
at all).

## The census (FL 24+ projects: 508 files in the import corpus)

Instances (files they're in). The same count in as many files (Phaser,
Flanger, Resonator, ...) is a template's leftovers, not use.

| Plugin | Inst. (files) | Vendor | Format |
|---|---|---|---|
| Ozone Imager 2 | 3385 (463) | iZotope | VST3 wrapping the VST2 (v6b) |
| OTT | 3142 (400) | Xfer | VST3 |
| Serum2 | 2957 (389) | Xfer | VST3 -- hosted already (fl1) |
| LFOTool | 1793 (463) | Xfer | VST2 |
| Disperser | 1779 (288) | Kilohearts | VST3 |
| kHs Limiter | 1584 (244) | Kilohearts | VST3 |
| kHs Transient Shaper | 1526 (265) | Kilohearts | VST3 |
| Serum (1) | 1002 (82) | Xfer | VST2 |
| kHs Distortion | 789 (284) | Kilohearts | VST3 |
| Multipass | 488 (252) | Kilohearts | VST3 |
| Ozone 11 | 439 (439) | iZotope | VST3 |
| kHs Pitch Shifter | 381 (276) | Kilohearts | VST3 |
| kHs Formant Filter | 360 (288) | Kilohearts | VST3 |
| Kontakt 8 | 354 (198) | NI | VST3 |
| Phase Plant | 334 (155) | Kilohearts | VST3 |
| kHs Frequency Shifter | 260 (236) | Kilohearts | VST3 |
| Reaktor 6 | 257 (257) | NI | VST3 |
| kHs Phaser / Flanger | 254 (254) each | Kilohearts | VST3 |
| Ozone 11 Imager | 252 (246) | iZotope | VST3 |
| Snap Heap | 246 (238) | Kilohearts | VST3 |
| kHs Convolver | 243 (236) | Kilohearts | VST3 |
| kHs Resonator | 236 (236) | Kilohearts | VST3 |
| mda Overdrive | 192 (147) | mda (open) | VST2 |
| SerumFX | 122 (60) | Xfer | VST2 |
| then | < 100 each | | Trash, Ozone 12, Flair, Pro-Q 3, kHs Stereo / Trance Gate / Bitcrush / Compactor, RX 11, ... |

The probe: the wrapper's records (event 213: 54 the name, 56 the
vendor, 52 a VST3's class id, 53 the state -- a VST3's own records 3
component / 2 controller), counted per FL version (tools/flp_census.py
has the reading; the probes were scratch).

## What the states hold

- **Kilohearts** (every kHs module, Disperser, Multipass, Snap Heap,
  Phase Plant): the component state is `u32 1, u32 length`, then **a zip
  holding `state.json`** -- `version`, `preset`, `model`. The model's
  values are **plain units**, no 0..1 knob positions: cutoffs in Hz,
  release / pre-delay in seconds, pitch in semitones, gains linear,
  drive linear, types as words. Read exactly, no VM needed. Examples:
  Convolver `{tone, mix, size, feedback, pre_delay {time, sync_mode,
  numerator, denominator}, trim_start, trim_end, fade_in, fade_out,
  reverse, sample_name, sample.data.path: ["factory", "Impulse
  Responses", "Spaces Artificial", "Metallic.flac"]}`; Disperser
  `{order, cutoff, q}`; kHs Limiter `{pre_gain, post_gain, threshold,
  release}`; Transient Shaper `{attack, sustain, pump, speed, clip,
  sidechain}`; Distortion `{type: saturate|overdrive|hardclip|..., drive,
  bias, spread, dynamics, dc_filter, mix}`; Multipass `{split_1..4
  _frequency, lanes: [{gain, pan, mix, mute, solo, snapins: [nested
  modules]}], macros, modulators: [{type: lfo|..., rate {sync, ...},
  lfo {curve {data}, table {data}}, envelope, random, ...}]}`; Snap
  Heap the same with `routing_1..6`. Kilohearts' factory content (the
  Convolver's impulse responses, by the same relative paths) is at
  `~/Documents/ctui-daw/Impulses/User/Kilohearts/` (copied from the VM).
- **OTT**: a VST2-style parameter chunk (~19 floats 0..1 and
  "DefaultProgram") -- readable, but the knobs' ranges must be inferred
  (OTT's own parameter list; ctui-daw's multiband has an OTT preset).
- **LFOTool**: doubles (the drawn curve(s)) after a small header --
  plain, its layout to reverse.
- **Ozone Imager 2**: a header, then a zlib stream (`78 9c`) --
  iZotope's JSON (v6b: read, measured, built).
- **mda Overdrive**: open source, its VST2 parameters documented.
- Not looked at yet: Serum 1, Kontakt, Reaktor, Ozone 11 (iZotope's
  modules), Phase Plant beyond its container format.

## Step 1: map what ctui-daw has

In this order (most instances, least work first; each a step of its
own: decode, map, test with the corpus' states as seeds, the corpus
under ASan, a render against FL's where a project has one):

1. **v1 -- the Utility** (ctui-daw): a gain device, Ableton's Utility
   -- gain, pan, stereo width, mono, phase -- automatable. **Built,
   session 65** (0c05f78): see "v1: built" below. Closes what
   fl3 / fl4a report (a rack chain's level automated, a slot's mix, the
   master's automation via a Utility on the master chain) and is a
   building block below (kHs Limiter's post gain, Imager's width,
   LFOTool's volume shape).
2. **v2 -- the Kilohearts reader** (`src/import/khs.c` or in flp_fx.c's
   way): the zip + state.json (ctui's JSON and ctui-daw's zip reader),
   a module table by class id / name. **Built, session 66** (3c02a63):
   see "v2: built" below -- the table by the model's `$type`, not the
   class id.
3. **v3 -- the direct ones**: Disperser -> disperser (order, cutoff,
   q), kHs Limiter -> limiter (+ the Utility for post gain), kHs
   Distortion -> saturator (types onto curves; bias / spread / dynamics
   reported), kHs Convolver -> convolver (the impulse from the local
   Kilohearts folder; mix, pre-delay, trims, fades, reverse exact; size
   -> stretch, tone, feedback to map), mda Overdrive -> saturator.
   **v3a built, session 66** (Disperser, kHs Limiter, kHs
   Distortion; see "v3a: built" below); **v3b built, session 66** (the
   Convolver, the convolver's feedback first; "v3b: built"); mda
   Overdrive built in session 67 (the saturator's root curve; "Session
   67" below).
4. **v4 -- the containers**: Multipass -> an effect rack split into
   bands (its split frequencies), Snap Heap -> a whole rack, each
   lane's gain / pan / mix / mute / solo, the nested modules through v3
   (unknown ones placeholders inside); the modulators onto the rack's
   (LFO curves into DAW_MOD_DRAWN's 32 points, thinned; envelopes,
   random; macros) and their targets.
5. **v5 -- OTT** -> the multiband's OTT preset with OTT's knobs (depth,
   time, in / out gain, upward / downward, band gains) inferred from
   its chunk and OTT's defaults. **Built, session 71**: OTT
   measured under wine instead of inferred -- see "v5: built" below.
6. **v6 -- through the Utility**: LFOTool -> a rack whose drawn,
   tempo-synced LFO moves a Utility's gain; Ozone Imager 2 -> a rack
   split into its bands, a Utility's width each (once its zlib is
   read). **LFOTool built, session 72**: its
   chunk and laws measured through the plugin -- see "v6a" below; a
   Utility's linear level, the LFO's retrigger once. **Ozone Imager 2
   built, session 73**: one band in every state,
   so one Utility -- its width, and a stereoize of its own; "v6b" below.

Measured at the end: how many of the census' instances come across,
and three test projects against their FL renders.

## Step 2: find and triage what's missing

After step 1, each left over gets a line: worth a device of ctui-daw's
own, or a placeholder for good. Known now:

- **kHs Transient Shaper** (1526, 265 files; fully readable) -- the
  first candidate for a new device (c-µdsp has envelope followers).
- **Pitch Shifter, Formant Filter, Frequency Shifter, Resonator**
  (236-381, in 236-288 files: looks like a template's chain) -- worth
  checking whether they're ever audible (mix / bypass) before building
  anything; c-µdsp's phase vocoder exists (the convolver's pitch).
- **Phaser, Flanger** (254 in 254 files, identical settings):
  template leftovers -- check they're bypassed / silent.
- **Serum 1** (1002): Serum 2 opens Serum 1 presets in its own UI; a
  state conversion is unlikely -- placeholder, or a note to re-save in
  FL with Serum 2.
- **Kontakt, Reaktor, Phase Plant**: instruments / environments --
  placeholders (yabridge, fl5, if ever).
- **The small fry** (< 100 each): triaged by what each is.

## Last: iZotope's mastering suite

Ozone 11 (439, one per project: a mastering chain), Ozone 11 Imager /
Equalizer, Ozone 12, Trash, RX 11 -- first whether their states can be
read at all (Imager 2's zlib is a start); only then which modules map
(EQ -> EQ Eight, Imager -> rack + Utility width, Maximizer -> limiter,
Dynamics -> multiband, ...). Left to the very end, as decided.

## Decided (session 65)

- The Utility: **Ableton's whole set** (channels, phase, DC, width /
  mid-side, mono, bass mono, gain, balance, mute).
- A Multipass / Snap Heap holding a module we lack: **a placeholder
  inside the rack** (its state kept), the rest real.
- A Convolver whose impulse isn't in the Kilohearts folder: **a
  placeholder naming the file, reported** (no factory fallback).

## v1: built (session 65)

`daw.utility` (ctui-daw `src/engine/utility.c`): the input's channels
(left / stereo / right / swap), phase left / right, a DC filter;
width 0-400 % or mid / side (-100 mid alone .. 100 side alone), mono,
bass mono (50-500 Hz, c-µdsp's Linkwitz-Riley crossover: the low band's
mid on both sides -- the side minus its low-passed self left the lows
in, the low pass turning their phase); gain -70 (silence) .. +35 dB,
balance (the mixer's law), mute. Every stage glides, the switches as
20 ms crossfades; at its defaults it passes the input's bits.

In the FL import: Balance and Stereo Enhancer are a Utility, their
automation on its gain / balance (no longer the track's volume, so no
fight with a fader's lane). A slot whose on switch or mix is automated
is a dry / wet rack with a Utility in each chain, its lanes on their
gains (one FL target, two lanes). Not closed by it: the master's
automation (ctui-daw has no lanes on the master -- a model change of its
own), Reeverb 2's / Delay 2's dry and wet automated (FL's indices
unknown), the Stereo Enhancer's separation (its scale unknown; the
Utility's width would take it).

## v2: built (session 66)

`src/import/khs.c` (ctui-daw): the component state's `u32 1, u32
length` and zip -- ctui-daw's zip reader now opens bytes in memory too
(`daw_zip_open_mem`) -- its `state.json` through ctui's JSON into a tree
(`daw_khs_read`; `daw_khs_parse` the text alone). Kilohearts writes every
value as a string (`"0.5"`, `"true"`): `daw_khs_num` / `_bool` / `_str`
read those and JSON's own, a fallback for the rest (not finite, junk
after the number). A module is named by its **model's `$type`**, not
the VST3 class id: the same key inside a container, so one table
(`daw_khs_module`: 35 types -- the product's name, effect / container /
instrument) serves both. A container (`multipass`; `micropass` is Snap
Heap) has `lanes`, each `{gain, pan, mix, mute, solo, enabled, post,
snapins: {snapins: [...]}}`; a snap-in is `{type_id (4 letters: kdsp,
ksot, ...), state}` whose state is a whole state again -- or, a
container nested (kmup, kmic), `{main: its state, proxy: {model:
host_proxy {mix, gain, macro_modulation_sources}}}` (`daw_khs_snapin`
returns main's model and the proxy's). The module's own on switch is
`defaults.enabled` (off in 6 of the unique states).

The FL side (`flp_khs.c`): a VST3 whose vendor is "Kilohearts" has its
component state read first; what it holds is reported (the module, a
container's unknown snap-ins, an unreadable state's reason) and it stays
a placeholder with its .vstpreset until v3 maps it.

Measured: the corpus' 8839 Kilohearts instances are 8766 distinct
states; 8760 read, every module and snap-in known; the other 6 (one
project, CrystalSine's Comb Filter / Limiter) an older binary layout,
reported. Inside the containers (by instance, Phase Plant left out):
Dynamics 5390 (OTT-like: in / out gain, low / high threshold and ratio,
attack, release, knee, mix), Gain 2205, Reverser 1464, Delay 1221,
Filter 980, Multipass 980 (nested), Chorus 735, Stereo 735, Reverb 733,
Ensemble 733, Disperser 492, Distortion 491, Carve EQ 490, Limiter 490,
Phaser 488, Convolver 475, 3-Band EQ 247, Snap Heap 244, Frequency
Shifter 241, Transient Shaper 236, then < 20. So v4's containers want
Dynamics (onto the multiband / compressor), Gain (the Utility), Reverser
and Delay more than any of v3's -- v3 first all the same (the containers
build on it).

Checked: tests/khs_test.c (35: stored and deflated, the values' forms,
the table, a Snap Heap with a Multipass nested and broken snap-ins,
every refusal, every truncation and flipped byte), flp_test (Kilohearts
plugins reported, another vendor's same bytes not, the placeholder's
.vstpreset kept), a fuzzer (`tools/fuzz.py khs`: a whole state, or
state.json's text alone so mutations reach the walk past the zip's CRC;
seeds made and a few of the corpus'), the corpus under ASan.

## v3a: built (session 66)

`src/import/khs_build.c` (ctui-daw): a module's model as our device,
whoever read the state (`daw_khs_build`; not FL's own, so a
.dawproject's Kilohearts VST3 can take it). One device a module -- a
rack holding several when it takes them (FL's mixer counts the last
device added as the slot's) -- and a module that's off (`defaults.
enabled`) bypassed, the FL mixer keeping it so.

- **Disperser** -> `daw.disperser` (d10b is Kilohearts' own): order
  the stages, cutoff the frequency, q the pinch, spread 0.
- **kHs Limiter** -> `daw.limiter` at a 0 dB ceiling. Kilohearts'
  limits x * pre at its threshold, then post; lim(x * pre, thr) * post =
  thr * post * lim(x * pre / thr, 1), so ours takes pre / thr as its gain
  and a Utility after it thr * post -- one before it what's below our 0
  dB of gain. Release in ms (held to ours, 1 ms up). Lookahead ours (3
  ms; Kilohearts' isn't said).
- **kHs Distortion** -> `daw.saturator`: saturate the soft curve,
  overdrive the tube's, hard clip the hard, foldback the fold (another
  type the soft one, reported); its drive (linear) in dB, below 0 dB
  through a Utility before; its mix. Bias, spread, dynamics and its DC
  filter off: reported (no counterpart).
- **FL**: a made one is remembered as made ours, so its automation --
  by Kilohearts' VST3 parameter indices, not known -- is reported, not
  laid on the wrong parameter (none of the corpus' is automated).

Measured (the 508 FL 24+ projects, as the import meets them): 3326
Kilohearts instances now ours -- Disperser 1296, Limiter 1279 (476
alone, 693 with a Utility after, 110 between two), Distortion 751 (29
with a Utility before). What's lost most: the Distortion's spread (508)
and dynamics (492). The corpus under ASan clean.

(ctui-daw f6acb2b.) **Found for v3b**: the Convolver's trims and fades are fractions of the
impulse (positions: an untouched one is trim_end 1, fades 0, size 1,
feedback 0, tone 0 -- Husky, Off-Axis, a church). The corpus' common
Metallic setups are a sliver of it (trim_end 0.0015-0.015: 4-40 ms of
2.58 s) with feedback 0.64-0.89 -- a resonator, not a reverb; without
feedback ours would play a click. So v3b gives `daw.convolver` a
feedback (the response's output back into it -- with tone in the loop,
most likely), then maps the rest. The impulse: the factory path in the
user's Kilohearts folder (716 uses; only Grains/Percussion/Cowbell.flac,
6, missing -- a placeholder, reported), or the sample embedded in the
state's own zip (`resource: sample.flac`, 52) extracted beside the
project. mda Overdrive (588, VST2): drive / muffle / output floats, but
the output 1.0 (+20 dB in mda's scale) in every one and mda's curve a
square root none of ours is -- with v3b, checked first.

## v3b: built (session 66)

Decided: the feedback **baked into the response** (option 1),
not a live loop -- automating it seemed arcane either way.

- **c-µdsp** `offline/irfb` (fc8d120): y = h * (x + g y delayed d) for
  an impulse, H / (1 - g e^(-iwd) H), over one real transform twice the
  frames kept (what folds back from past it is the tail at -90 dB); the
  rotation from the FFT's own twiddle table (no libm). The loop only
  settles where |g H| < 1: `udsp_irfb_peak` gives the loudest |H| to
  scale g by. Checked against the loop simulated in time (6e-8).
- **ctui-daw's convolver**: `feedback` (+-100 %, a rebuild knob) -- the
  loop through the response and the predelay it's built with, its gain
  the knob over the loudest |H| (100 % held at 0.999), to -90 dB or 30 s
  (`size()` counts it; a true stereo response fed back a channel at a
  time) -- and `fade out` (the last share of the response down to 0, a
  line: Kilohearts'). Its panel takes both in the Impulse group.
- **Kilohearts' Convolver** (`khs_build.c`): the impulse by its factory
  path from the local Kilohearts folder (`Impulses/User/Kilohearts`, a
  hook of the FL import's files), or the sample its state's zip carries
  (kept beside the project); start / end its trims (positions), stretch
  its size, attack and fade out its fades (shares of the slice heard),
  the pre-delay, reverse, feedback, mix. Tone reported. An impulse not
  there: the VST3 placeholder kept, the file named (as decided).

(ctui-daw 264b5cd.) Heard (a scratch render of a corpus setup: Metallic, a 1.16 % slice,
size 0.32, feedback 0.84, fade out 0.94): without feedback a 9 ms click,
with it ~3/4 s of ringing at a pitch -- a resonator, as in the projects.
Whether its colour is Kilohearts' wants the FL VM's render (and tone,
which likely sits in the loop, is still out).

Measured (the FL 24+ corpus): Kilohearts Convolvers 187 of 193 ours; the
6 left want Grains/Percussion/Cowbell.flac (a sample, not in the
impulse set) -- Kilohearts' Grains folder was copied over after, so
they should come across now (to confirm with the next corpus run). With v3a, 3513 of the corpus' top-level Kilohearts
instances now play as ours.

## Session 67: the corpus again, mda Overdrive built

The corpus run again, every project (1845 .flp / .zip) imported: no
Kilohearts Convolver left a placeholder -- the 6 on Cowbell.flac ours
with the Grains folder in.

**mda Overdrive** (588 in the corpus; 449 in the projects the import
opens -- a zip's other .flp aren't). Its code (drobilla's mda.lv2,
Paul Kellett's original):

    y = lowpass(x + drive (sign(x) sqrt|x| - x)) * 10^(2 output - 1)

the output shown as 40 output - 20 dB, the low pass one pole at a
coefficient of 10^(-1.6 muffle). So the 1.0 in every one is +20 dB
really -- after a curve that lifts a quiet signal (sqrt: 0.01 as 0.1)
and has no ceiling. Drive 0.38 in 446, 0.55 in 133; muffle 0 in 579.
FL's wrapper keeps the parameters (record 53) as -9, a byte (4 or 5),
-2, 12 zeros, their count, the floats, a program ("Soft Overdrive") --
FL 12 to 25 alike.

Built (session 67): c-µdsp's root curve (4ae7b93, sign(x)
sqrt|x|, mda's own expression), the saturator's fifth; the FL import's
VST2s by their id (`daw_flp_vst2`), mda Overdrive (`Oadm`) the
saturator on root at a drive of 0 dB, mda's drive its dry/wet -- the
same blend --, the output its own up to +12 dB, past that all of it in
a Utility after (a rack round the two: the slot's one device); muffle
reported (EQ Eight has no 6 dB slope); FL's automation of drive onto
the dry/wet, of output onto whichever holds it. All 449 ours. Whether
the +20 dB sits right in a mix wants FL's render (the VM project).

## Session 68: the Convolver's tone

The corpus' states probed (every state.json in every .flp, nested
modules too): 774 Convolvers, tone set in 766 -- -1 to 1: -0.44 in 229,
0.205 in 116, -1 in 111, 0.99 in 94, 0.353 in 87, 1 in 52 -- nearly
always beside feedback 0.5-0.89 (the resonators). Kilohearts' manual:
Tone "adjusts the brightness of processed output", Feedback "feeds the
processed output back into the convolution engine" -- no curve, but the
tone inside the loop.

Decided: an in-loop tilt, baked into the response like the
feedback, its curve a guess until FL's render pins it.

Built (session 68): the convolver's `tone` (+-100 %, a
rebuild knob in the Impulse group): a low shelf down and a high shelf
up round 1 kHz, +-6 dB at the ends (c-µdsp's EQ), applied to the
response after its shape and before irfb, so the feedback's gain is
taken over the tilted response and the tilt compounds each trip: on a
comb through 5 ms at 90 %, 10 kHz over 200 Hz goes from +-12 dB to
+27.9 / -22.8. The response grows 10 ms for the shelves' ringing. The
Kilohearts import maps tone -1..1 onto it. What the FL render should
settle: the pivot, the range, whether it's a tilt at all (a low pass /
high pass pair would fit "brightness" too).

## v4: the containers looked at (session 68)

The corpus' unique container states: Multipass 23 at the top and 92
nested (in Snap Heaps), Snap Heap 24 and 22 nested. What they hold:

- **Multipass**: always 4 splits (5 bands; ours take 5), 7 lanes stored
  (the 5 heard); a lane `{gain, pan, mix, mute, solo, enabled, post}` --
  gain set in 71 of 805, mute in 5, mix / pan / solo never; one snap-in
  a lane mostly. `output_mode` main.
- **Snap Heap**: 7 lanes, `routing_1..6` -- Kilohearts' manual: lanes in
  series left to right; routing i links lane i with i + 1 in parallel,
  the linked ones' results mixed before the next. A lane `enabled`
  false passes nothing; `mute` bypasses its snap-ins and mixing; `solo`
  mutes the others; `mix` its dry / wet. Common: TfTfTf (23), Tfffff
  (16).
- **Master** `{gain, mix}` the container's output; a nested container's
  **proxy** (`host_proxy`) `{mix, gain, macro_modulation_sources: [its
  8 macros' values from outside]}`.
- **Modulations**: `globals.modulations` (`numModulations` in use, the
  rest empty slots), each `{target {module: a snap-in's instance_id,
  path [param]} or {module: "modulation", index: another modulation's
  amount}, source [macros|modulators, k], amount, curve, enabled}`;
  `amount * source` added in the knob's 0..1 travel -- as ours (a
  route's depth). Kilohearts' knob ranges aren't in the state. The
  values stored are the bases: every nested Multipass' proxy mix 0 and
  every Dynamics' mix 0, the macro "MIX" at 1 bringing them in.
  Targets (unique states): Dynamics' attack / release / knee / mix 115
  each, low ratio 115, low threshold 46, Gain 46, Delay's pan 42 (an
  LFO); macros 667 sources, modulators 42; curves all 0. 735 (by
  instance) target another modulation's amount (a macro "Reduce"
  scaling the ratios' depth). Modulators: none in nearly all slots;
  LFO 21, audio follower 23, utility remap 23.
- **Inside** (unique): Dynamics 506, Gain 207, Filter 92, Delay,
  Reverser, Chorus, Stereo 69 each, Distortion 47, Reverb, Unison,
  Graphic EQ 46. **Dynamics** (Kilohearts' manual: low threshold
  "for upwards compression and expansion", high "for downwards
  compression"): the ratios stored as slopes -- high 0.0333 = 30:1,
  low < 1 upward compression, > 1 expansion (6-20 in VR's "Reduce
  Amb.": noise reduction) --, a knee, in / out gain (dB), attack,
  release (s), mix. c-µdsp's UDSP_UDCOMP: ratios >= 1 only (no
  expansion), no knee.

**Decided (session 68)**: the structure first (v4a: the
containers as racks, snap-ins through v3's makers, Gain as a Utility,
the rest placeholders inside), then v4b the macros and modulations --
**live**, as our rack's macros and modulator routes, Kilohearts' knob
ranges guessed (mix and pan exact; calibrated in the FL VM), a macro on
another modulation's amount reported --, v4c Dynamics as a **new
daw.dynamics** (one band, Kilohearts' exactly: c-µdsp's up / down
compressor generalised to slopes either side of 1 and a knee), v4d the
other inner modules.

## v4a: built (session 68)

Session 68 (`khs_build.c`): Multipass and Snap Heap as racks
of ours, one device each -- an outer rack whose chain holds the
container at its master's gain, a Dry chain beside while its mix is
under 1.

- **Multipass**: lane 6 (the pre lane), a rack split into its five
  bands at its four frequencies, lane 7 (the post lane).
- **Snap Heap**: its lanes in series, routing_k linking lanes side by
  side in a rack, summed.
- **A lane** in a rack's chain: its gain and pan the chain's, its mix a
  Dry / Wet rack in it, off muting it, solo soloing it, mute bypassing
  its snap-ins and its mixing. In series: round a rack only where it
  isn't at unity; off there, passed through and reported (the manual
  says nothing passes -- in series that silences the rest; the FL VM to
  say).
- **A nested container** inside its proxy's gain and mix the same way;
  nesting capped at 6. **Gain** a Utility.
- **A snap-in we've no device for**: a placeholder inside (as
  decided) -- daw.missing holding a "kilohearts" plugin by its type id, its
  model kept as a .json. The FL import's state hook numbered a name kept
  twice on the way (22 Dynamics placeholders had shared one file).

Measured (every project imported, 1181): all 472 containers ours (243
Multipass, 229 Snap Heap); inside, 3656 snap-ins ours and 11074
placeholders -- Dynamics 5016, Reverser 1233, Delay 1050, Filter 912,
Chorus and Stereo 684, Ensemble and Reverb 639, Carve EQ 456, Phaser
411, 3-Band EQ 230, Frequency Shifter 226, Transient Shaper 221; two
lanes off in series. Until v4b the macros don't move anything, so
what they bring in (the nested Multipasses' proxy mixes at 0, every
Dynamics' mix at 0) stays at its base.

For the FL VM: whether a Snap Heap's linked lanes sum or average,
whether a lane off in series silences the rest, a container's master
gain before or after its mix.

## v4b: built (session 68)

**Decided**: every effect rack gets a **dry/wet and an output
gain** of its own (Kilohearts' containers have both, Ableton's racks
don't) -- automatable, reachable by macros and modulators, saved by new
ids -- and the containers, the nested proxies and the lanes' mixes use
them instead of Dry chains.

- **The racks** (ctui-daw 7752e9e): `DAW_RACK_MIX` / `DAW_RACK_GAIN`
  (ids 2000 / 2001, a Mix group on the panel), daw.rackmix made by the
  plan for every effect rack (the chains' sum against the rack's input,
  the dry aligned by the latency pass as a sidechain is; the same bits
  at 100 % / 0 dB: a test project's import rendered identically).
- **The import**: a container's master its rack's dry / wet and gain, a
  nested one's proxy instead (the corpus: the two equal in every one --
  one knob, mirrored), a lane's mix a rack's dry / wet. Each macro
  modulation of a snap-in our rack macro's mapping, its ends Kilohearts'
  base +- amount in the knob's travel -- sources unipolar v, bipolar
  2v - 1, inverted 1 - v (VR's "Comp" at 1 its full 30:1, so inverted
  reads as 1 - v) --, then the macros' values set, moving what they map.
  Mapped now: a container's mix and a nested one's macro value (exact),
  Gain's gain (its knob -36..+36 dB guessed), a Distortion's or a
  Convolver's mix. Our racks keep no macro names (Kilohearts' are lost).
- **Reported** (by instance, the corpus): a macro on a placeholder's
  knob -- Dynamics' attack, release, knee, mix 5016 each, its ratios
  2280, out gain 1824, low threshold 912; Carve EQ, Limiter pre gain,
  Delay time, 3-Band EQ, Distortion drive 228-456 --; a modulator's
  route (LFO 816, utility remap 228, audio follower 228); a macro on
  another modulation's depth (456).

## v4c: built (session 69)

**The corpus' Dynamics** (every state.json, nested ones counted; 17
distinct setups, 8726 instances): attack and release 0.2 in nearly all
(the VR containers' "Attack" / "Release" macros sweep them from there
over the whole knob), 1 / 1 in the 196 with a knee of 2.5 and mix 1
(Kilohearts' defaults, it looks like), a few 1-3.1 / 0.63-1.76; knee 0
or 2.5-3.8; in gain 0-12, out gain -12..+12; thresholds -50..0, the two
often equal; high ratio (a slope) 0.0333 (30:1), 0.0349, 0.43 or 1; low
ratio 0.106-1 (upward) or 6.3-20.8 (expansion: VR's "Reduce Amb.").
Kilohearts' manual gives no ranges or units.

**The knobs' travel, from the macros** (Kilohearts' ranges aren't in the
state): two designers' high-ratio macros ("Comp", inverted; "Down
Comp") both sweep 1:1 .. ~30:1 over 0.81-0.83 of the knob -- a slope of
(1 - n)^2 fits it to the third decimal (0.034856's amount -0.8125, its
1 - sqrt(s) 0.8133). The low ratio the same either side of the middle
(1:1 at 0.5, infinity upward at 1, expansion 1 / (2n)^2 under it; a
guess past "Up Comp"'s 1:1 + 0.5 = the top). Out gain +-24 dB (the
"Tone" / "Mids" pairs: +-12 with -+0.5 at 0.5 land on 0 dB), in gain
the same; thresholds -60..0, knee 0..24 dB, times 0.1..1000 ms in
octaves -- guesses.

- **c-µdsp** (`udsp_udcomp_set_slopes`): the up / down compressor by its
  slopes either side of 1 -- above under 1 compressing, over 1 pushing
  up (capped at up_max); below under 1 compressing upward, over 1
  expanding, its cut held at -120 dB (UDSP_UDCOMP_DEPTH) -- and a soft
  knee round each threshold (Giannoulis', the compressor's; two knees
  overlapping add up). `udsp_udcomp_set` is the slopes 1 / ratio with
  no knee: the same bits as before in the plain, AVX2 and scalar builds
  (a scratch capture of 6 setups x 8 blocks plus their curves), the
  knee-free case on a vector loop of its own (udcomp 1-4 % over before;
  without it 5-11 %). Tests: slopes, expansion and its depth, slope 0
  up, expansion above capped, the knees' values at the thresholds, no
  corner along the curve, overlapping knees, settled gains on the curve;
  ulp.c hashes a slopes-and-knee setup in every build.
- **ctui-daw** (`src/engine/updown.c`): `daw.dynamics`, Kilohearts'
  Dynamics -- in gain, low threshold / ratio (0.01..100: over 1 upward,
  under 1 an expansion, 1:4 written 0.25; the top infinity), high
  threshold / ratio (1..100, the top infinity), knee, attack, release,
  a detector (peak / RMS; Kilohearts has none: RMS), out gain, mix (the
  dry the input as it came). +30 dB the most a boost, none under -80
  dB. `khs_build.c`: Dynamics onto it (the slopes 1 / s; attack and
  release taken as ms -- Kilohearts' other times are seconds, but 0.2 s
  attacks everywhere and 1 s defaults read wrong: the FL VM to say),
  its ten knobs in the macro table (the scales above), so the
  containers' macros map them.

Measured (every project, 1181 imported, none newly failing): the
Dynamics placeholders 5016 -> 0, their macros all mapped (none of their
values past our ranges); inside the containers 3656 -> 8672 snap-ins
ours, 11074 -> 6058 placeholders.

## v4d: the inner modules looked at (session 70)

The corpus' states probed again (every snap-in model, Phase Plant's own
objects left out: 83 distinct, 14251 instances). They are a few
templates copied: 1-17 distinct setups a module.

- **Filter** `{type: high_pass|low_pass|peak|band_pass|notch, cutoff
  Hz, q, gain dB (6 unless a peak), slope 1|2|5|6}` -- slope 1 in 1708.
- **Delay** `{sync_mode sync|ms, delay_numerator / _denominator
  (denominator_16, _8t, _32), delay_time s, feedback, ping_pong, duck,
  pan, tone, mix}`: 880 of 1838 duck fully (duck 1, feedback 0.5, mix
  0.28-0.29, tone 0.42 / 0.58 in pairs); LFOs pan 880; the rest a dry
  shift (feedback 0, mix 1).
- **Chorus** `{delay s, depth s, rate Hz, spread, multiTap, mix}`;
  **Ensemble** (`unison`) `{voices 6|16, detune, spread, motion
  symmetric, mix}`; **Reverb** `{decay s, size, damping 0|24, early
  0.25|1, width 1, mix}`; **Stereo** `{mid, width, pan}` (mid 0 width 1,
  mid 0 width 6, mid 1 width 0).
- **3-Band EQ** (`quick_eq`) `{low_split, high_split, low / mid /
  high_gain dB}`; **Reverser** `{sync_mode, delay_numerator /
  _denominator, delay_time, crossfade, mix}` (mixes 0.03-0.23);
  **Phaser** `{order, cutoff, depth, rate, spread, mix}`; **Frequency
  Shifter** `{shift Hz}` (-1131..1816, 0 in 199); **Transient Shaper**
  `{attack, sustain -1..1, pump, speed, clip, sidechain}`; **Carve EQ**
  (`graphic_eq`) 31 third-octave gains, mid / side, A / B states, mix (0
  in 740, a macro "Post EQ" bringing it in).
- Macros on them: Filter's cutoff ("Hi Cut", "Low Cut"), Delay's time /
  numerator / feedback / pan, 3-Band EQ's low / high gain ("Sub",
  "Bright", bipolar), Transient Shaper's attack ("Spike", "Snap"),
  mixes ("FX", "Chorus"), Reverb's decay; LFOs on Delay's pan.

**Decided (session 70)**: daw.delay gets a **duck and a pan
of the wet** (automatable); the 3-Band EQ a **new daw.eq3** (Ableton's
EQ Three: crossovers, a gain and a kill a band); the Phaser a **new
Phaser-Flanger** (Ableton's: phaser and flanger, its own LFO; it takes
the top-level kHs Phaser / Flanger too); new devices for the **Reverser,
the Frequency Shifter, the Transient Shaper and a Pitch Shifter** (the
last three top-level kHs plugins too) -- each a step of its own. Carve
EQ not now. The rest onto what exists: Filter onto EQ Eight, Chorus and
Ensemble onto the chorus, Reverb onto the reverb, Stereo onto the
Utility.

Steps: v4d1 the direct ones + the delay's duck / pan, v4d2 daw.eq3, v4d3
the Phaser-Flanger, v4d4 the Reverser, v4d5 the Frequency Shifter, v4d6
the Transient Shaper, v4d7 the Pitch Shifter.

## v4d: built (session 70)

Session 70, seven steps, each a device or a mapping with its
tests (what it does to a sine / ramp / pluck, dry / wet 0 the input's
bits, the same bits at any block size, a hash), the import's mapping
and its knobs in the macro table.

- **v4d1**, onto what exists: Filter -> EQ Eight (a slope of n as n 12
  dB cuts at the frequency, the Butterworth's Qs for 2n poles, q on the
  most resonant -- 12 dB a step a guess; a peak, notch, band pass one
  band); Delay -> daw.delay, given a **duck** (c-µdsp's compressor
  keyed by the input, -40 dB threshold, 2 / 100 ms, on the heard wet --
  the repeats untouched) and a **pan** (ids 13, 14; the same bits at
  0); synced divisions by beats (2/16 our 1/8, 1/8t our 1/8T), its tone
  reported (822: the duck setups' 0.42 / 0.58); Chorus -> the chorus
  (multi-tap its ensemble); Ensemble -> the chorus' ensemble (detune
  read as semitones: the sweep that bends the pitch that far at 0.5
  Hz, faster past 10 ms; 6 / 16 voices as three, reported); Reverb ->
  the reverb (damping a share of ours, 24 -> 8.3 kHz, a guess; early
  reflections reported); Stereo -> the Utility (width = side / mid at
  the mid's gain; no mid: the side alone).
- **v4d2** daw.eq3, Ableton's EQ Three: c-µdsp's Linkwitz-Riley at two
  splits (24 dB; Ableton's 48 left out), a gain (-70 silence .. +24:
  Kilohearts' guessed +-24 inside ours, so its macros' ends aren't cut)
  and a kill a band. The 3-Band EQ onto it, its macros ("Bright",
  "Sub") mapped.
- **v4d3** daw.phaser, the Phaser-Flanger: phaser -- 1-12 notches, each
  a pair of first-order allpasses, swept round a frequency up to five
  octaves either way, feedback; flanger -- a delay swept by the LFO, or
  a **barberpole** (two taps rising, or falling, from nothing to time +
  depth half a turn apart, sin^2 fades: the comb moves without end);
  the LFO's right side phase degrees ahead. Kilohearts' Phaser (order
  our notches, depth a share of the five octaves, spread the phase) and
  Flanger (scroll read as 0..1 still at 0.5, +-2 Hz at the ends: a
  guess) onto it.
- **v4d4** daw.reverser: grains of a slice and its crossfade, each the
  frames before it backwards, the next fading in over the last's fade
  out (smoothstep's halves sum to one); synced by the delay's divisions
  (exported) or ms, at most 2 s.
- **v4d5** daw.shifter, Ableton's Shifter in frequency mode: Olli
  Niemitalo's pair of allpass chains (the first one late: 90 +- 0.7
  degrees; the other sideband 49 dB down at 1 kHz), a quadrature
  oscillator; ring (both sidebands), wide (the right the other way).
- **v4d6** daw.transient: two pairs of followers on |x| averaged over
  10 ms (a sine's own ripple would read as onsets) -- fast against slow
  rising (onsets), slow against fast falling (tails) --, the gain attack
  x the onset's gap + sustain x the tail's, +-24 dB; speed scales the
  times, pump lengthens the tail's fall up to tenfold, clip c-µdsp's
  soft curve. Kilohearts' knobs onto it 1:1 (attack / sustain +-1 our
  +-100 %, speed, pump): their meaning is ours, a guess -- the device
  most wanting the FL VM's render.
- **v4d7** daw.pitchshift: two taps sweeping a grain at 2^(st / 12) - 1
  frames a frame, half a grain apart, sin^2 fades, a seeded jitter;
  Kilohearts' correlated grains as plain ones (reported).

Measured (every project, 1181 imported, none newly failing):
placeholders inside the containers 6058 -> 459 (Carve EQ 456, Comb
Filter 2, Formant Filter 1); top-level ours now: Transient Shaper 1272,
Pitch Shifter 344, Frequency Shifter 213, Phaser 208, Flanger 208.
Still reported most: a modulator's LFO route (816), Distortion's spread
/ dynamics (509 / 493), Carve EQ's macros (456 each), a Limiter's pre
gain under a macro (456).

For the FL VM, besides Dynamics': the Transient Shaper's whole feel,
the Flanger's scroll, the Ensemble's detune, the Reverb's damping, the
Phaser's depth, a Filter's slope steps, the Delay's tone.

## v5: built (session 71)

Session 71. The corpus: 6134 OTT instances (2246 distinct
states), every one the VST2's 19 parameters in FL's wrapper layout
(mda Overdrive's: -9, a byte, -2, zeros, the count, the floats, a
program) -- the 135 "VST3" ones Steinberg's wrapper of the VST2 (class
id "XTSV" + its id "TTfX"), FL keeping the same record.

**Measured, not guessed**: OTT itself (its installer, `OTT_x64.dll`
from the NSIS archive by 7z) under wine, in a scratch prefix, through a
~100-line VST2 host cross-built with mingw (load, `VSTPluginMain`, the
dispatcher's names / labels / displays, `processReplacing` on raw
files). Its 19 parameters with the plugin's own displays: Depth 0..100
%, Time 0..100 % under the middle and to 1000 % at the top, In / Out
Gain 2 v linear under the middle, 1 + 16 (v - 1/2) over it (-48 ..
+19.1 dB), Clean XOV, Thresh L / M / H, Gain L / M / H, Upwd / Dnwd
Strgth (0..200 %), six bypasses. Then its curves: sines in 1 dB steps
at 40 Hz / 700 Hz / 8 kHz, every knob swept, a piecewise fit:

- the crossover 88 Hz / 2.5 kHz, 24 dB a side (Linkwitz-Riley);
- each band a makeup (+15 / +11 / +15 dB), pulled up under ~-48 dB at
  ~3.6:1 -- at most 35 dB, **no floor** (-120 dB in comes out 50 dB up:
  OTT's famous noise) --, pulled down over ~-42 dB at ~20:1 to infinity,
  that reduction stopping at ~38 dB (only past 0 dBFS);
- depth scales both slopes linearly (our amount) and the makeup by
  log2(1 + depth); a threshold knob moves both thresholds 48 (v - 1/2)
  dB; a band's gain is 2 v linear; the upward strength 2 u times the
  slope (past infinity at u ~ 0.7: the output then rises as the input
  falls), the downward to its own at 100 % and no further;
- time moves the releases only: (2 v)^2 under its middle, OTT's own %
  to the 1.6 over (fitted at 50, 550, 1000 %); the attack stays.

**Built**: ctui-daw's Multiband Dynamics got an `up max` and a `floor`
(its bottom none), a "Lift" group, the same bits at their defaults. The
import makes OTT our Multiband Dynamics at its fitted bands (fitted
with ours through the same measurement, then the knobs by the rules
above): depth our amount -- or, past an upward slope a ratio holds, the
depth in the ratios, reported --, the depth's and out gain's
automation onto ours, Clean XOV and our ranges' ends reported.

**How close**: the static curves within ~1 dB rms (1-1.5 dB in the
narrow gap between the thresholds); after level steps OTT reacts in ~5
ms where ours waits on its RMS detector's 10 ms -- a level-smoothing
detector fitted no better, so OTT's own isn't ours yet. On two of the
user's loops at the corpus' commonest settings (depth 0.2-0.34): the
bands' envelopes spread 0.1-1 dB, the level within +-1 dB; +-2.7 dB
at depth 100 % or time 37 %.

The corpus after: all 3972 OTTs in the importable projects ours (3874
VST2, 98 VST3), 645 with the depth in the ratios, 87 a gain or
threshold held at our range.

## v6a: LFOTool built (session 72)

Session 72. Decided: LFOTool is mostly a ducking
sidechain -- retriggered by MIDI, the volume 100 % by the curve,
nothing else moved; anything else is exotic, flagged for later. The
rate mostly 1/4 or 1/8(t), a few in Hz; 100 % about 0 dB.

**The state**: the corpus' 5288 instances (2400 distinct chunks, all
the VST2, id "OffX"), FL's record 53 as -9, an int, a byte, the chunk's
length, 8 bytes, then the plugin's own chunk (18824 bytes). That
layout was pinned through the plugin itself (a local installed copy
under wine; the scratch VST2 host of v5 grown a
chunk loader, a parameter sweep, a chunk read back and renders with
the transport and MIDI notes): each parameter set in turn and the
chunk read back gave every knob's offset, and the plugin's displays
for all 2400 states checked the decoding. Graphs: 12, each 64 curves
then x (1/65536) then y (0 the top) as doubles, three arrays of 768;
a graph ends at its **first point at x = 1** -- the count byte is one
short in some states and stale in others (scored against the renders:
the counts' readings 1.5-3.7 % rms, this 0.27 %). The wrapper's record
1 holds its MIDI input port; an FL MIDI Out channel's port is its
state's seventh int.

**Measured** (DC through it, the gain read off):

- the value is 1 - y; at the volume's amount a (times the depth knob)
  the gain is 1 - a (1 - v), a negative a 1 + a v -- linear, 100 % the
  input to 1.0003;
- a segment runs (1 - e^-ku) / (1 - e^-k) of the way, k = 5 ln((1 -
  c) / c) (0.5 a line; fitted 0.1-0.9, rms under 1 %); past the last
  point the graph holds it;
- Smooth is a one-pole low pass on the gain (its kernel's skew 2, peak
  x sd 1), its time constant the knob's alone (0.02 ms at 0 to 88 ms at
  0.85, measured every 0.05; the same at 1, 4 and 6.6 Hz);
- Env: one cycle from the note, held at its end until the next (Trig
  loops from the note); before the first note it runs free;
- the rate free 440 v^4 Hz; synced, slot floor(42 v) in threes from 16
  bars -- straight, dotted (1.5 x the next straight), triplet (2/3 of
  its group's straight: LFOTool's "1/8 t" is 2/3 of a beat, our 1/4T)
  --, a kind switched off falling to its straight; 39 and up "fast".

**The corpus** (the plugin's own displays, all 2400 states): Env
3069 instances, off 2192, Trig 25; synced 3848 / free 1438; the
volume 100 % in 3397; the filter on in 1399, the crossover split in
776; swing, PWM, gate, velocity, note-to-rate never; the graph's warp
always 1x; the volume on graph 1 in 5271. The plain ducks (a MIDI port,
Env, the filter and split off, pan 0): 2722 instances -- 1/8 679, 1/4
526, 1/8 t 234, 1/16 104, the rest in Hz (4-7.8 Hz mostly); Smooth 0 in
474, 28-75 in most.

**Built** (ctui-daw):

- the rack LFO's retrigger a list, off / on / **once** (its id and old
  values kept): once plays a cycle from the note and holds its end, free
  before the first note and again where the transport starts or jumps;
- the Utility's **level** (0-100 %, linear, appended, id 14), gliding
  only a modulator's tick (32 frames) -- the 20 ms every other knob
  glides would smear a duck; the same bits at 100 %;
- the import (`src/import/flp_lfotool.c`): LFOTool -> an Audio Effect
  Rack, chain "LFOTool", a Utility at level 0 its modulator 1 moves all
  the way; the LFO drawn, unipolar, its gain over a cycle with the
  curves, the hold, the amount and Smooth baked in (from the held end for
  Env; its steady state running), fitted with our curves into 32
  points (the worst segment split until within 0.002); synced to our
  division or in Hz, LFOTool's phase ours; retriggered once / on / off;
  a retriggered one hears the MIDI Out channel on its port (notes_from;
  none or several reported). Where Smooth is still settling at the
  cycle's end (over 2 %) the cycle is lengthened to take it in, in Hz
  (a synced one reported). Kept a placeholder, reported: its filter,
  crossover split, pan, MIDI gate / velocity to PWM / note to rate,
  swing, PWM, a graph's warp, a rate we have no division or Hz for.

**How close** (the plugin's render against ours -- the real import and
the real modulator engine ticked with notes -- on the 150 commonest
plain states, weighted by instances): rms 0.27 % of full scale; the
largest misses one tick (0.67 ms) at an onset; a free-running hard
square (Smooth 0) 3.6 % rms, its edges on our 32-frame tick.

**The corpus after** (every project imported under ASan, clean; exits
as before, 1181 / 3 / 661): of the importable projects' LFOTools 1741
ours, 1174 placeholders (the filter 633, the split 407, pan 130, a rate
3, swing / PWM 1); 189 with the cycle lengthened for Smooth; 144
retriggered ones with no MIDI Out channel on their port (running free,
reported -- their notes may come another way: to look at).

**Where the free-running LFOTools' notes come from** (session 81):
the 144 were the whole corpus'; in the relevant one (the main
project folder, 262 projects imported) 4 instances in 3 projects are left.
Each one's wrapper listens on port 1 (record 1's first int), and no
channel sends there: no MIDI Out channel, and every wrapper's MIDI
output port (record 1's second int) is -1. Two of the projects are
autosaves of one project made before its kick-sidechain MIDI Out
channel (port 1) was added; the saved project has it and its
LFOTools import retriggered by its notes. The third has no MIDI Out
at all. FL itself sends those LFOTools no notes, so
running free (Env's cycle before the first note) is what FL plays too.
Nothing to build; the report stays.

## v6b: Ozone Imager 2 built (session 73)

Session 73. **The state**: the corpus' 4276 instances (269
distinct states) -- 4234 the VST3, Steinberg's wrapper of the VST2
(class id "ZTSV" "IOO2" "zone Ima": "VST" + the VST2's id "ZOI2" + its
name, the GUID's fields little-endian; no record 51), 42 the VST2
("2IOZ"). The plugin's chunk is iZotope's: its length, `de 8a 68 00`, a
version, the compressed and plain lengths, zlib, the program's name;
FL's VST2 record holds it past its 21 bytes (LFOTool's layout), the
VST3's records (1, 3 the component, sometimes 2 and 4) hold it without
the length -- once (version 2) or twice, the same (version 1). Inside,
JSON: every value `{"Type", "Value"}`, the modules under "DSP State" /
"DSP Elements". Of everything there the corpus moves four: the Stereo
Imager's band 1 width (101 values, -100..100 %), the stereoizer's
switch (on in 4254), its mode (I 1597, II 2679) and delay (6 ms in
3978; 15 values, 4.95-12.15). One band in every state, every gain 0,
mono / invert / bypass / antiphase off.

**Measured** (a local installed copy under wine, the scratch VST2
host grown a "proc" -- raw stereo through the plugin --; its
parameters: Global Bypass, Enable Stereoize, Stereoize Amt 1 + 19 v ms,
Width -100 + 200 v %; the mode in the state only):

- the width keeps the mid and scales the side by 1 + w / 100, to 1e-8;
  no latency, no smoothing;
- stereoize adds w / 100 (none at w <= 0, linear above) of the mid,
  filtered, to the side. Mode I: the mid the Amt back (one tap, 1.0).
  Mode II: a velvet-noise decorrelator -- sparse +-g taps, 2 + 2 round
  ((ms - 1) / 0.95) of them (2 at 1 ms, 12 at 6, 42 at 20), a quarter
  in each of four segments (the odd ones rounded up: 3, 2, 3, 2 ...)
  ending at 2.2, 8.8 and 32 % of the time and at its end, at 0.2125,
  0.1375, 0.0875, 0.05; the places its own pseudo-random draw, fixed
  in time (the same taps in ms at 44.1, 48 and 96 kHz), new at every
  Amt.

**Built**:

- c-µdsp's `fx/velvet`: a velvet-noise filter -- segments {from, to,
  taps, gain}, one tap a cell at a random place and sign (xorshift32
  from a seed), read over a UDSP_LINE a block at a time;
- ctui-daw's Utility gets **stereoize** (off / delay / diffuse, id 15)
  and **stz time** (1-20 ms, id 16), appended: the mid into the side as
  much as the width is past 100 % -- so the width's automation moves
  both, as in Ozone; none in mid / side mode or mono; the switch
  crossfades, the time steps (the taps drawn anew); the same bits as
  before when off or at 100 %. The diffuser is Ozone's law with our own
  draw: of 5000 seeds the one whose 6 ms draw comes closest to Ozone's
  in third-octave levels (3039: 2.7 dB rms; seed 1's 3.3, the median's
  6.8);
- the import (`src/import/flp_imager.c`): Imager 2, either format,
  -> a Utility at width 100 + w, stereoize I our delay / II our
  diffuser at its time; the width's automation (its parameter 3, 200 v
  %) and the time's (2) ours; anything off Ozone's defaults (mono, a
  bypass, more bands, a gain, the module's amount, auto gain) keeps the
  placeholder, reported. flp_devices.c now takes any "?TSV" class id
  as a wrapped VST2, its id from the class id where FL keeps no record
  51.

**How close** (the plugin's render of stereo noise against ours -- the
real import, the Utility --, all 269 states): the width alone and
stereoize I to float rounding (1.5e-7 rms relative; 1870 instances);
stereoize II's mid exact, the side it adds within 0.09 dB in energy,
2.7 dB rms apart in third-octave levels (the worst 5.0) -- the
plugin's own draw ripples 5.3 dB around flat (the third-octaves' sd),
ours 4.9.

**The corpus after** (every project imported under ASan, clean; exits
as before, 1181 / 3 / 661): all 2874 of the importable projects' Imager
2s ours -- 1749 with stereoize II, 1103 with I, 22 the width alone; no
placeholder (no state off Ozone's defaults).

## Step 2: the triage (session 74)

Every project imported again (1845 files: 1181 imported, 661 not an FL
project the import opens, 3 failing -- as before) and every `daw.missing`
device in the results counted, with whether it's **heard**: no
bypassed device and no muted or silent chain above it (FL's disabled
slots arrive as a bypassed dry / wet rack). Heard says nothing of a
channel with no notes or an insert routed nowhere: an upper bound.
Backups repeat projects: weights, not songs. The kept states were
collected per plugin, deduplicated (a scratch pass), to see what moves.

Third-party placeholders left (instances, heard, files heard):

| Plugin | Inst. | Heard | Files | What it is |
|---|---|---|---|---|
| Serum 1 (VST2, instr.) | 6182 | 5792 | 309 | 5306 distinct states |
| Ozone Imager (1) | 1502 | 1387 | 306 | VST3 wrapping VST2 `ZOIM`, see below |
| LFOTool (left) | 1174 | 450 | 297 | v6a's filter / split / pan |
| Carve EQ (inside) | 456 | 446 | 222 | mix 0, a macro brings it in |
| Ozone 8 (VST2 + VST3) | 447 | 445 | 438 | iZotope's JSON (176 kB) |
| Ozone 11 | 440 | 435 | 435 | iZotope |
| Kontakt 8 / 7 | 623 | 617 | 274 | VST3, played if installed |
| SerumFX (VST2) | 339 | 207 | 90 | |
| Phase Plant | 338 | 335 | 158 | VST3, played if installed |
| kHs Formant Filter | 312 | 47 | 44 | `vocal_filter`, below |
| Reaktor 6 | 249 | **0** | 0 | every one in a disabled slot |
| Ozone 11 Imager | 227 | 223 | 223 | 4 bands' widths; one template (221) |
| kHs Resonator | 221 | **0** | 0 | every one in a disabled slot |
| Massive (VST3 + VST2) | 178 | 173 | 150 | instrument |
| then | < 75 each | | | Mini Grand 72, Trash 68, Hybrid / Wobble 2 52, Flair 38, Ozone 11 EQ 33, Ozone 12 32, Phasis 24, Pro-Q 3 20 (2 files), kHs Trance Gate / Compactor / Bitcrush / Clipper / Shaper ... 2-13 (1-6 heard), RX 11 (none heard), ... |

Found on the way:

- **"Fruity Wrapper" with no name** (581 instances, 168 files, FL 20
  mostly): FL's empty wrapper -- 73 bytes, records 1 and 2 only, no
  plugin, no state (a slot whose plugin never loaded). Not a plugin at
  all: the import should drop it (or name it so), not keep a nameless
  placeholder.
- **Ozone Imager (1)** is not Imager 2: VST2 id `ZOIM` (Imager 2's is
  `ZOI2`), its state iZotope's JSON under another magic (`52 c1 32 00`,
  Imager 2's `de 8a 68 00`) with the Stereo Imager's keys flat under
  `ElementChain` ("Stereo ImagerBand 1 Width Percent", ...). It moves
  the same three: the width (-81..+28 %), the stereoizer on (1160 of
  1502) and its delay (3.5-6.9 ms); **no mode** -- Imager 1 had one
  stereoizer, presumably Imager 2's I (to measure: only its installer
  is at hand; Ozone 8's Imager module, which Imager 1 came
  from, is in the FL prefix).
- **Formant Filter**: `{cutoff_1, cutoff_2, q, lows, highs}`, no mix;
  one template's 219 (508 / 615 Hz, q 4.37), lows and highs on in all.
  Resonator: one setting (pitch 42, decay 0.01, intensity 0.056).
- **Ozone 11 Imager**: 4 bands, widths -71 / -31 / +25 / +53 % in 221
  (the crossovers never moved), "Recover Sides" -27.9 dB.

FL's own effects and instruments left (notes/flp.md's side, not this
note's) weigh more than all of the above but Serum: Effector 2902
(1620 heard), Fruity WaveShaper 1529 (816), Sytrus 1234, MIDI Out 1014,
Maximus 918 (865), Fruity Convolver 704 (89), FLEX 606, Vocodex 543
(229), LuxeVerb 449 (251), ...

## Decided (session 74)

The order: the empty wrappers, Imager 1, LFOTool's leftovers, then
Serum. Imager 1: measure for sanity, but take it as a drop-in onto
Imager 2's (ours). The Formant Filter: its complexity looked at, a
device preferred. FL's own: their use checked, with **the main project
folder (its .flp and .zip, all of it) the current, relevant
corpus** from now on.

## Step 2a: built (session 74)

- **Empty wrappers**: left out, reported -- 581 placeholders gone.
- **Ozone Imager 1**: Imager 2's reader with Imager 1's magic and its
  flat keys. Measured: Ozone 8's Imager (the module Imager 1 came
  from, `ZnI8`, in the FL prefix -- it doesn't read Imager 1's state,
  so its knobs were set alike) against Imager 2 in mode I: the same
  output to the sample, past Ozone 8's 384-frame crossover latency, on
  stereo and on mono noise. All 1502 ours (1160 with stereoize I);
  none automated (Imager 1's parameter order not needed yet).
- **LFOTool's split and pan**, measured through the plugin:
  - the split at 20 * 1000^v Hz (its display, exact at every step); a
    Linkwitz-Riley of the second order -- -6.0 dB at the frequency,
    -14.0 / -1.94 an octave off, -24.6 two --, the high side inverted
    (the bands sum flat); not inverted the volume moves the band under
    it (a bass duck), inverted the one over. c-µdsp's crossover gained
    that slope (`udsp_xover_set_lr2`), ctui-daw's racks a fifth split
    mode, "Bands at 12 dB". Our split against the plugin's impulse
    responses: 4e-4 rms, polarity included;
  - the pan: position = amount * depth * (2 v - 1), the side panned to
    1 + x / sqrt 2 - (1 - 1 / sqrt 2) x^2 and the other mirrored -- the
    equal-power law's 0, 1, sqrt 2 joined by a parabola (residuals
    2e-5, +3 dB at the side). The Utility gained a pan at that law
    (a modulator's tick's glide, as its level);
  - the free-running LFO resumes from a phase it saves (chunk offset
    18584); FL's keeps running while stopped, so where it is at play is
    arbitrary -- compared with the phase lined up.
  Against the plugin: the pans (all 130 instances) 0.09 % rms, the
  splits' ducks (403) 0.71 %. The corpus after: LFOTool placeholders
  1174 -> 641, heard 450 -> 20 (the filter's templates: 3 of them, all
  but 13 in disabled slots -- left placeholders).

## The relevant corpus: the main project folder

262 files, 255 imported. What's left there (instances, heard, files
heard), step 2a in:

| Plugin | Inst. | Heard | Files | |
|---|---|---|---|---|
| Carve EQ (inside) | 456 | 446 | 222 | mix 0, a macro brings it in; ours since session 79 |
| FL LuxeVerb | 430 | 233 | 171 | FL's own; 29 distinct states corpus-wide |
| FL Vocodex | 418 | 170 | 164 | FL's own vocoder; 47 distinct |
| kHs Formant Filter | 255 | 18 | 18 | |
| FL MIDI Out | 250 | 250 | 241 | a note router: nothing to hear |
| Ozone 11 | 243 | 239 | 239 | iZotope, last |
| Reaktor 6 | 242 | 0 | 0 | |
| Ozone 11 Imager | 226 | 223 | 223 | iZotope; one 4-band width template (221) |
| kHs Resonator | 221 | 0 | 0 | |
| LFOTool | 105 | 66 | 61 | before step 2a; after it, its filters |
| Kontakt 8 | 60 | 58 | 22 | an instrument |
| FL Effector | 39 | 11 | 11 | |
| then | < 25 | | | Phase Plant 22, FL Patcher 22 (1 heard), Trash 18, SerumFX 16, ... |

**No Serum 1 at all**: its 6182 were the old backups'. The Serum
question (whether Serum 2 takes a Serum 1 state) drops to nothing for
the relevant corpus -- placeholders, unless the old projects matter.
FL's own beyond notes/flp.md's fl4: **LuxeVerb** (onto our reverb, as
Reeverb 2 was) and **Vocodex** (a vocoder: carrier and modulator, a
device of its own) are the two heard.

**The Formant Filter's complexity**: its model is `{cutoff_1, cutoff_2,
q, lows, highs}` (the two formants' frequencies, one Q, the lows below
the first and the highs above the second passed or not; no mix). The
device is small -- two band-passes in parallel (c-µdsp's SVF) plus a
low and a high pass, summed: a step. What it lacks is a measurement:
Kilohearts are VST3 only, and the scratch host is VST2. A VST3 host
under wine (mingw, as the VST2 one) is the missing tool -- it would
also settle the Kilohearts guesses listed for the FL VM (Dynamics'
time unit, the Transient Shaper's feel, ...) and reach Ozone 11, VST3
only, for iZotope's step.

## The VST3 host (session 74)

Decided: the host first. ctui-daw's `tools/winhost/`:
`vst3host.exe` (mingw) over the helper's portable C -- the host
context, streams, parameter changes, an instance made and connected
(src/vst3/instance.c, split out for it) -- and the .vstpreset reader:

    tools/winhost/run.sh build/winhost/vst3host.exe BUNDLE classes
    ... params PRESET|-            ids, titles, units, values, texts
    ... sweep PRESET|- ID N        a parameter's text over 0..1
    ... state PRESET|- OUT [id=v]  the component's state after changes
    ... proc PRESET|- IN OUT [id=v]  raw float32 stereo through it

PRESET a .vstpreset -- what ctui-daw's import keeps of an FL VST3 --
so a corpus state goes straight in. For Kilohearts, `state` after one
knob moved names that knob's field in state.json: their knobs' ranges
and units (Dynamics' times, the Transient Shaper, ...) read off instead
of guessed. `vst2host.exe` (the VST2 host of v5-v6, from scratch into
the tree) beside it; `run.sh` a prefix of its own
(~/.cache/ctui-daw/winhost). `make test-wine` runs it on the suites'
plugin built as a Windows DLL. What it lacks: a plugin to measure --
Kilohearts (its installer at hand; the Essentials, the Formant Filter
among them, are free) and Ozone 11 aren't installed here; installing
and licensing are the owner's.

## The Formant Filter (session 74)

Kilohearts was installed into the winhost prefix (45 VST3s). The
Formant Filter through vst3host (session 74, last part):

- its knobs: X the first formant 200-900 Hz, Y the second 500-2500 Hz,
  Q 2-16, all linear -- the state's units as they are;
- its sound: two stages in series at the formants, bilinear: Lows off
  a resonant 12 dB high pass at Q, on a bell of linear gain Q at
  bandwidth Q -- (s^2 + s / sqrt Q + 1) / (s^2 + s / (Q sqrt Q) + 1),
  RBJ's peaking form; Highs the same over a resonant 12 dB low pass.
  The model within 0.03 dB of six renders.

c-µdsp's EQ bands are those sections exactly, so **no new device**: EQ
Eight, bands 1-2 (a bell of 20 log10 Q dB at q Q, or a 12 dB cut). All
306 corpus states within 0.008 dB of the plugin; every Formant Filter
in the corpus ours (Q at most 5.6; past 7.94 EQ Eight's 18 dB holds it,
reported).

On the way: a .vstpreset names its class in Steinberg's text order;
Windows keeps a class id in COM's layout (the first three fields
little-endian) -- vst3host turns one into the other.

## Kilohearts' Dynamics, measured (session 74)

Through vst3host (session 74, after), the corpus' most-used
Kilohearts module (8726 instances, 17 setups; inside VR's containers):

- **Its knobs** (texts and states): thresholds -50..0 dB, knee 0..25,
  gains +-24; the ratios are slopes in the state -- below 30^(1 - 2n),
  shown 1:30 .. 30:1; above 2 * 60^-n, 1:2 .. 30:1, 1:1 at n 0.17 (so
  the corpus' "Comp" macros sweep 1.03:1 .. 28.7:1: what their designer
  meant). **Attack and release are multipliers**, 0.2 .. 5 (20 .. 500 %,
  1 the default) -- not ms: v4c's reading was wrong.
- **Its sound** (level steps, tones, the corpus' setups on drums): a
  lookahead of 139 frames (2.9 ms); the level the two channels' mean
  square (a channel alone 3.01 dB down), 0.16 dB hotter than ours,
  smoothed in dB -- attack rising, release falling, so an expansion's
  cut comes as the level falls, not at the attack's pace --, the curve's
  gain as it comes; the level held at -68.2 dB (an upward boost holds
  there, not off), no cap on a boost. The static curves within 0.04 dB
  after; the times: attack m - 0.3 ms, release 2 / 6.8 / 31.6 / 100 ms at
  m 0.2 / 1 / 2.24 / 5 on our 3.5 ms window (fitted; ours falls in a
  curve where theirs is a line, so no one power).
- **Built**: c-µdsp's power detector; daw.dynamics' "power" (window,
  calibration, floor, no cap), a lookahead parameter, Kilohearts'
  ranges; the import and its macro table on the measured laws.

Against the plugin, the corpus' 17 setups (mix at 1, drums): **0.38 dB
rms on average, 5.19 before** -- the expansions 7-12 dB -> 0.07-0.6, the
compressors 1.7-3.3 -> 0.52.

## The Transient Shaper, measured and built (sessions 74-75)

The corpus: 60 distinct setups, 1888 instances; the top seven ~1600,
most killing tails (sustain -1) with pump 0.25-1, speed 1-2.6; one
setup, 231 instances, is a disabled module (bypassed on import, as
every disabled Kilohearts module). Its knobs are as v4d6
read them (attack / sustain -1..1, pump 0..1, speed 0.2..5; clip a
switch). The old daw.transient (a guess) was 6.9 dB rms off on the top
20.

Measured through vst3host on DC (one gain per sample, read off out / in;
~1 s a render, scratch `tsr.py`): steps, exponential ramps, dips, bursts,
two steps, gates, across speed and pump. What it is:

- **Gains add in dB**: attack * A + sustain * S + pump * P, each linear
  and odd in its knob (0.5 halves, -1 negates, the sums exact).
- **The level**: max(|l|, |r|), one gain for both channels; scale-free
  (only ratios count); nothing at all under ~-120 dB (gain 1), and no
  onset counted while the fast level is under -50 dB.
- **The onset**: the ratio of a fast level to a slow one, both linear
  followers. The slow one follows the fast, 7.2 ms up and 15.5 down (a
  10 ms dip of 40 dB leaves no onset on the return, 20 ms a partial one,
  50 ms all). The fast one is two side by side: on a step it jumps ~10 %
  of the way on the first sample, then goes like a 0.6 ms one-pole (the
  delays before a step's gain moves: 37 samples at 7 dB, 13 at 10, 4 at
  15, 1 at 20, 0 from 22 -- fitted to 3 samples in 52 steps by 12 % of a
  1.5-sample pole and the rest a 30-sample one).
- **Its curve**: on an exponential ramp (dB/s constant) the ratio
  settles at 1 + beta tau and the gain with it: nothing up to 850 dB/s,
  then a smooth rise (linear start, convex) to the cap at ~9000 dB/s;
  the cap is 18.06 dB = 8 x exactly; a held level keeps +0.26 dB
  (attack 1). Sustain's curve on the same ramps is near T / (2 - T) of
  attack's (half its slope at the start, twice its distance to the top
  at the end; a logit shift by ln 2 within 1 %). No closed form found:
  both are tables (33 knots, 0.04 dB).
- **The states**: the onset's share held -- up at once, down 41 ms (the
  attack's tail: identical for every step past 25 dB, a constant time
  shift below); sustain reads a release of that held share, 172 ms (its
  slow start then ~135 ms exponential), through its curve; pump is
  33.6 dB times (a 133 ms release of it - it)^1.34: 0 during an onset,
  its deepest at 69 ms whatever the onset's size (-16.97 dB at 100 %),
  back by ~500.
- **Speed** divides the three releases exactly (the pump's deepest at
  2.8 + 66.5 / speed ms: 335.9 at 0.2, 16.1 at 5 -- within 0.6 ms) and
  never the followers: the ramps' plateaus are the same at 0.2 .. 5.
- **Clip**: unity to 0.9, then 1 - 0.1 / (1 + k + k^2), k = (|x| -
  0.9) / 0.1 -- exact (0.96667 at 1, 1/130 short at 1.2, 1/1330 at 2).

What's not exact: the curve from the ramps and the onsets of steps don't
share one static map (the steps' curve runs 1.7 .. 4.5 x where the
ramps' runs 1.5 .. 6.7 under any one-pole placement tried), so the
model's 15 numbers are a least-squares compromise over 270 traces (0.43
dB rms): a 6 dB step gets +0.9 dB where the plugin gives nothing, a
20 dB step's first ms ~0.6 dB low, sustain's cut at an onset ~1.2 dB
short.

**Built** (session 75): daw.transient is the model --
the followers, the gate, the two tables, the three states, speed 0.2 ..
5 (was 0.25 .. 4), pump a glide, the clip curve; the import's speed
range Kilohearts'. **Against the plugin, the corpus' 59 enabled setups
on drums: 0.28 dB rms on average (0.34 weighted by their 1657
instances), the worst 0.73 (attack 1, sustain -1, pump 1, speed 5)**;
6.9 before on the top 20.

## The VM's disk: iZotope and the rest installed (session 76)

The FL VM's system disk was mounted (NTFS, its C:). Copied from it
into the winhost prefix (installing and licensing stay the owner's: no
installer run, no licence data copied):

- **Ozone 11** and **Ozone 11 Imager** (VST3 shims in `VST3/iZotope/`,
  their cores `iZotope/Ozone/Cores` and `iZotope/Ozone Imager/Cores`),
  **Ozone Imager 2** (VST3 now as well), **Trash**;
- **SerumFX** (VST2, `Common Files/VST2/`);
- FL's **LuxeVerb** and **Vocodex** DLLs (under `Image-Line/FL Studio
  2025/Plugins/Fruity/Effects/`).

What it took: iZotope's shims find their core through the installer's
keys, `HKLM\SOFTWARE\iZotope\<CODE>` (`CorePath`, `InstallPath`; Ozone
11 `OZONE11MS`, its Imager `OZONE11IMG`, Trash `BASURA`) -- read out of
the VM's own hive (`Windows/System32/config/SOFTWARE`, hivexregedit),
imported as plain strings (wine's `reg import` cuts `hex(1)` strings to
their first letter; the VM's `PROGRA~1` written out). And a display:
they open a window as they load and die without one (c0000409), so
`run.sh` takes `WINHOST_DISPLAY=:N` -- a headless sway's Xwayland,
never the desktop's (ctui-daw 3baf08d).

Checked: Ozone 11 Imager reads the corpus' template (the 4 widths
-71 / -31 / +25 / +53 %, recover sides -27.9 dB, stereoize 6 ms) and
runs it (latency 1225 frames); Ozone 11 a corpus state over 60 s of
noise (latency 23024 frames), unlicensed and with no demo mute or noise
seen; SerumFX's 316 parameters read in vst2host.

**LuxeVerb and Vocodex aren't VSTs**: both export only FL's
`CreatePlugInstance` (its native plugin interface) -- even the 2017
`Vocodex_x64.dll` in the VM's VST2 folder. Measuring them wants an FL
native host (FL's plugin SDK: `TFruityPlug`; not on the disk -- Image-
Line hands it out) or FL itself rendering in the VM.

**An FL native host, tried** (session 76): the SDK's headers ride in
the Rust `fpsdk` crate (fpsdk_20210311b, FL 20.8; Image-Line's own zip
is behind a forum login). The interface is plain -- the plugin a
vtable and a few fields, the host the same (~42 slots), `this` first --
so a C prototype over mingw (structs of function pointers, an IStream
over memory) built warning-free in minutes. LuxeVerb under wine wanted
FL's `Shared/` DLLs on its path (QuickFontCache, ...; WINEPATH) and a
display, then loaded and called the host: id 26, `FHD_CheckProdCode`
("reserved": FL's licence check through the host), and id 71 (not in
the public SDK), then read through a null pointer. Going further means
answering FL's private licence check -- not ours to fake. The clean
route: FL itself under wine (signed in by its licensee) rendering from its
command line, or a licence wherever FL answers it.

## The Kilohearts guesses, measured (session 76)

Decided: FL's own (LuxeVerb, Vocodex) stay placeholders for now;
the guesses next. The corpus' distinct setups of each module (top-level
and inside the containers, every FL 24+ project in the corpus; the
relevant corpus' instances as weights) through the plugin (vst3host) and
through ours (a probe building khs_build's devices on a track and the
whole plan, so racks render too), on 4 s of drums and 4 s of a saw
chord with noise bursts, lined up by cross-correlation; scored as the dB
rms of 24 log bands' 85 ms frames where the plugin is within 60 dB of
its peak (a floor of ~0.03 dB for an exact match). Before -> after,
weighted by the relevant corpus' instances:

| Module | Relevant | Before | After | |
|---|---|---|---|---|
| Distortion | 1246 | 4.55 | 0.55 | curves, bias / spread, dynamics, DC filter |
| Delay | 1227 | 13.26 | 0.19 | ping pong, tone, duck |
| Limiter | 2084 | 0.21 | | its release was right |
| Filter | 1007 | 0.00 | | slope steps right; band pass off (3) |
| Ensemble | 746 | 2.90 | 2.33 | its own device (below); the floor 2.08 |
| Reverb | 747 | 4.39 | 3.49 | measured (below); any other reverb's fine structure ~3.3-4.8 |
| Phaser | 736 | 3.86 | 0.19 | measured (below); its floor 3.54 -- the LFO's start matched |
| Flanger | 253 | 6.40 | 0.43 | the barberpole a frequency shift (below); its floor 8.69 |

**Distortion** (`kHs Distortion`; types Overdrive, Saturate, Foldback,
Sine, Hard Clip, Quantize -- the corpus uses Saturate 750, Overdrive
496, Hard Clip only in old projects). Drive linear 0.5 .. 10 (-6 ..
+20 dB), u = drive x; measured on DC staircases:

- Overdrive tanh(u) (to 1e-5); Saturate (15 u - 10 u^3 + 3 u^5) / 8,
  1 from |u| = 1 (to 1e-6); Hard Clip clip(u); Sine sin(pi / 2 u);
  Foldback 2 u / (1 + u^2); Quantize midrise steps of drive / 8 of x;
- bias b: f(u + b) - f(b) (no offset out of silence); spread s: the left
  b + s, the right b - s;
- dynamics: y = g f(drive x / g), g = 1 - dyn + dyn * level, the level a
  follower on |x| per channel (of the input, not the driven signal): the
  gap halved each millisecond rising, a 36 ms release;
- the DC filter: a Butterworth high pass at 30 Hz (2nd order);
- its oversampling (~11 frames late; aliasing at -66 dB where ours is at
  -14 at 5 kHz, drive 10) changes the corpus' score by 0.02 dB: left
  out. Its filters also droop the whole output, dry too (-0.7 dB at 10
  kHz, -1.6 at 15, -2.5 at 18, steep past 20): the 0.39 dB floor left on
  setups ours otherwise matches -- a device more for it, not made.

Built: c-µdsp's shapes `tanh` (Padé's [7/6], 1e-4, 1 from 4.97) and
`quintic`; the saturator's drive from -12 dB and four knobs appended --
bias, spread, dynamics (the follower above), DC filter (10 Hz, ours,
the default; 30 Hz; off) -- the vector path and its bits kept while
bias, spread and dynamics are 0. The import: the curves (Sine our fold
at pi / 2 the drive and bias; Foldback and Quantize ours nearest,
reported), Kilohearts' defaults for a missing knob (Overdrive, drive 2,
dynamics 50 %), no Utility rack for a drive under 0 dB, drive / bias /
spread / dynamics in the macro table.

**Delay**:

- **ping pong** is Kilohearts' own: each side's input into its own line,
  the lines feeding each other, each heard on the other side (a left
  impulse: right 1, left fb, right fb^2 ...) -- ours summed the input into
  the left at half (the 150 dB setups);
- **tone** (-1 .. 1, the display -100 .. 100 %): first-order shelves on
  every pass, as deep as the delay is long -- a damping per second, not
  per repeat: under 0 a high shelf at 1140 Hz, 48.1 dB a second at -100
  %; over 0 a low shelf at 524 Hz, 49.4 dB a second (0.06 dB rms over
  delays of 50 .. 500 ms; at 1 s the shelves are all but one-pole cuts);
- **duck** isn't a compressor on the wet: the mix itself goes towards the
  dry, wet share = mix (1 - min(1, 10 duck^2 level)), the level the
  input's mean square over both channels through one 72.15 ms one-pole,
  its root (the plugin's wet share to 2e-4). While the input plays the
  echoes give way to it; they come back as it stops;
- its repeats are a frame longer than the time (9601 for 200 ms): left;
- pan is Kilohearts' equal-power law (sqrt 2 sin) on the lines' inputs:
  not matched (3 relevant instances); a 7/32 division
  falls back to the ms time, not the division's -- to fix (5).

Built (ctui-daw): the delay's ping pong a list -- off, on (ours, the
saved 1), crossed --, a tone (-100 .. 100 %, the shelves scaled by the
mean time, gliding as the tempo moves), a duck mode (compress, ours;
crossfade); the import crossed, tone and crossfade.

**Limiter** and **Filter** were already right (lined up: 0.03 dB on most
setups; the Limiter's 0.68 on its 661-instance template is a pre gain of
2.6 into it, the others ~0.2). A pre gain of 10 (3.6 dB, 2 instances)
and the band pass's gain (3) are what's off.

**Ensemble**: measured and built in session 77 (below; the 7.79 here
was the probe's -- the plugin's 16.33 ms latency past its aligner).

## The Ensemble, measured (session 77)

Through vst3host on click trains (an impulse every 40-50 ms, each
response upsampled to find its voices' delays and gains), sines and
noise:

- **Latency**: the whole output is 784 frames late at 48k (16.33 ms,
  49 / 3), the dry too (dry / wet 0 is the input delayed); FL compensates
  it, vst3host doesn't, and kh.py's aligner looks only 400 frames either
  way -- the session 76 table's 7.79 dB was that. Lined up, ours (the
  chorus' three voices) was 2.90. The other modules' latencies: Flanger
  16, Limiter 95, Distortion 4, the rest 0 -- inside the aligner's reach.
- **Voices**: copies of the input, each on a delay of its own around the
  centre, 12 ms either way (4.3 .. 28.3 ms: early and late against the
  dry). A response's power is flat to 22 kHz (a long interpolator; ours,
  the line's cubic, droops in the top octave: 0.02 dB on the corpus'
  score). Nothing of the left reaches the right: each side delays its
  own channel.
- **Layout**: voices appear in a fixed order as the count grows, in
  pairs; a pair's second is its first's mirror round the centre
  (symmetric motion), the pairs' polarities alternating (+ - + - ...),
  an even voice leaning right and an odd one left by spread through an
  equal-power law -- each sqrt(2 / N) * cos(pi / 4 (1 -+ s)) -- an odd
  count's voice 0 in the middle at sqrt(1 / N) a side. One voice is two
  (the same output to the bit). Random motion: the same layout, each
  voice its own path.
- **Motion**: every voice's path is one fixed wandering function of a
  phase -- the same run at another pace for every detune: rate = 1 +
  20 d^2 (d 0.089, 0.25, 0.5: 1.159, 2.249, 5.995 measured; the paths
  line up to 0.06-0.19 ms), 21 x at 100 % (pitch bends up to a
  semitone and more either way). At detune 0 the path is smooth noise:
  std 5.7 ms, autocorrelation 0.95 at 1 s, 0.39 at 5 s, 0.10 at 10 s,
  speed median 1.07 ms/s -- value noise does it: uniform targets in +-12
  ms every 6.5 s, a smoothstep between (std 5.9, 0.95 / 0.30 / 0.11,
  1.01 ms/s). Deterministic from the instance's start and still while
  its input is silent (a silence before resumes where it was), so in a
  song its phase is wherever the playing left it: the goal is the
  statistics, not the plugin's own paths.
- **A floor**: the plugin against itself with its motion moved on (low
  noise before the material, 7 / 23 / 61 s): 4.2 dB on the 16-voice
  setup, 0.4-1.9 on the others, 2.08 weighted -- no model of the motion's
  statistics gets under it.
- Not modelled: each voice's low frequencies a little later than its
  highs (0.8-3.8 ms at 75-150 Hz, moving slowly, the same at every
  detune: a slowly modulated allpass?), the plugin's own paths and start.

Built: c-µdsp's LFO a smooth random shape (`UDSP_LFO_SMOOTH`: a new
random value every turn, smoothstepped from the last), ctui-daw's
`daw.ensemble` (voices 1-16, detune, spread, motion symmetric / random,
dry / wet; the latency and the dry delayed by it; the motion stops while
it sleeps); the import Kilohearts' knobs as they are, detune and spread
in the macro table. Against the plugin, lined up (cs.py: the plugin's
784 frames off):

| Setup | Relevant | Floor | Before | After |
|---|---|---|---|---|
| 16 voices, detune 1, spread 1, mix 1 | 248 | 4.22 | 6.78 | 4.60 |
| 6, 0.089, 0.38, mix 0.157 | 244 | 1.15 | 1.11 | 1.36 |
| 6, 0.089, 0.38, mix 0.122 | 240 | 0.87 | 0.82 | 1.03 |
| 6, 0.25, 0.5, mix 0.133 | 9 | 0.95 | 0.79 | 1.11 |
| 6, 0.25, 0.5, mix 1 | 0 | 4.63 | 13.43 | 4.94 |
| weighted | | 2.08 | 2.90 | 2.33 |

The low-mix ones sat at their floor before (the dry is most of them) and
still do; the realisations differ, a few tenths either way.

## The Reverb, measured (session 77)

Through vst3host on impulses (mix 1, each input alone), sines and the
material. Linear and time-invariant (a gain of 1/4 exactly 1/4 out, an
impulse at 3 s the one at 0; no modulation: the plugin against itself
moved on scores 0.00), so its impulse responses are all of it:

- **Mix**: equal power -- dry cos (mix 90 deg), wet sin (0.14: the wet
  0.218, 3.9 dB over a linear mix's). That alone was most of the old
  4.08 dB on the corpus' main setup.
- **Decay**: the low T60, a little longer than it says and more in a
  big room: T60 = 1.1015 d + 0.0343 s + 0.0176 s / d - 0.0098 (to 13
  ms over d 0.5 .. 4, s 0.5 .. 2), d from 0.5 (0.25 the same). The tail
  cut at ~-90 dB.
- **Damping**: a loss in dB a second, the same at any decay and size
  (not a ratio of the decay): 0.8955 dB/s per % at the top, over a
  curve broader than one first-order shelf -- two in series fit it to
  0.4 dB/s (46 % of the loss at 588 Hz, 54 % at 2190; ours, discrete,
  centred at 983 Hz).
- **Size**: from 0.5; the onset 17.8 ms x size (with early) or 31.2
  (without), the tail's energy ~ decay / size; ours 156.1 % of it, a
  predelay of 1.2 ms x size, diffusion 75 %.
- **Width**: mid + width * side (up to 1.5: wider and louder).
- **Early**: a crossfade, exactly linear -- out = (1 - e) A + e B: A
  the tail fed by the input, B eight taps (gains in steps of 0.05, times
  x size) plus a tail fed half by the input (0.49 of A's) and half by
  something uncorrelated with it. The taps at size 1: L->L -0.45 at
  17.771 ms, +0.35 at 41.729; L->R +0.40 at 29.646, -0.25 at 62.479;
  R->L -0.50 at 31.729, +0.20 at 83.354; R->R +0.30 at 36.396, -0.15 at
  100.646. Not damped.
- **A floor**: the plugin's own responses, their fine structure
  scrambled (STFT phases randomised, the time-frequency energy kept),
  score 3.3-3.6 dB on the main setup and 3.9-4.8 on the early one --
  the material's bands at 85 ms hear the phases of a tail summed with
  the dry. So the fit was made on the responses' octave-band decay
  curves (Schroeder's, in dB, to -50: smooth, phase-blind): ours 0.8-1.7
  dB from the plugin's over a grid of decay, size, damping and early.

Built: c-µdsp's FDN a shelf mode (a first-order high shelf in each line,
a second after it, their loss a second over the line's length; the
lines whole frames then -- a fraction's cubic dulls the highs every
pass), early taps (a stereo table x size, crossfaded in, fed into the
lines along a Hadamard row of their own), a tail gain, width to 2;
daw.reverb (its own file now) appended a mix law, the damping's mode,
the shelf (dB/s), diffuse (the tail's level) and early (Kilohearts'
taps), width to 150 %. The import: the laws above and the tail's level
from a fit over decay, size and damping (0.37 dB rms). Against the
plugin, weighted by the relevant corpus: 4.39 -> 3.49 (main setup 4.08
-> 3.62, the early one 5.09 -> 3.28).

## The Phaser and the Flanger, measured (session 77)

Both looked at their floor already (the plugin against its own motion
moved on: Phaser 3.54, Flanger 8.69; ours 3.86 and 6.40) -- but their
motion starts the same at every instance and stops on silence, so with
the right laws and the same start a render can follow the plugin's
exactly; both now do.

**Phaser** (noise through it, the transfer function; a notch tracked
over time):

- order n is n second-order allpasses at the cutoff with Q 1 / sqrt 2
  (notches where the chain's phase is 180, 540, ... degrees: order 2 at
  0.5176 and 1.932 of the cutoff, order 3 at 0.357, 1 and 2.78), at most
  7 (8 the same); half the chain and half the input, then a linear mix;
- the cutoff knob 40 Hz .. 10 kHz; the sweep a triangle in octaves, one
  period per 1 / rate s, from its bottom at the start; depth 4 octaves
  either way at 1 (the tracked 3.9 was the windows clipping its peaks;
  4.0 scores best); the sweep held at 20 Hz below, not above;
- spread the right side's lead, spread x 180 degrees.

Built: daw.phaser's stages (first order, ours; second order: Simper's
state-variable allpass -- in float a direct form's poles near 1 at 20
Hz cost 0.2 dB) and its LFO's shape (sine; triangle from the bottom).
The corpus' two: 0.05 and 0.46 dB.

**Flanger**: the corpus hears one setup -- barberpole, scroll 0.5, delay
0.92 ms, no depth, spread 0.57, mix 1. The barberpole is a frequency
shift, not crossfaded taps: every click's response fits A(f) e^{+iwt} +
B(f) e^{-iwt} exactly (residual 0.0000), w half the scroll -- the input
(A) shifted up by scroll / 2 Hz and its copy (B, a frame short of the
delay: 0.90 ms) down by as much, so their comb rolls at the scroll's
pace (a sine comes out as two lines scroll / 2 either side). |A| = |B|
= 0.707 at mix 1; mix shares them, the input cos (45 deg x mix) and the
copy sin -- no unshifted dry (mix 0 is the input shifted). Both start
at half a turn; spread turns the left's input -spread / 8 of a turn and
its copy +spread / 8, the right's the other way. A's own dispersion (an
allpass pair's: 4.5 ms at 50 Hz, 0.36 at the top) is common to both
paths and left as Niemitalo's.

Built: c-µdsp's hilbert (Niemitalo's pair, the Shifter's lifted out, its
bits kept), daw.phaser's scroll mode shift; the import's scroll in Hz
(it read 0.5 as still before). The setup: 0.43 dB.

## Vocodex, from its states (session 76)

FL's licence check stops a host of our own (above), so Vocodex was read
off its states, FL's manual, the form resource in its DLL (each knob's
tag its index, hint, range, default) and FL's 21 factory presets (in the
FL prefix; Default.fst the corpus' layout). The state: a version, the
13 band maps (gain, pan, offset, noise, pass-through, hold / attack /
release multipliers, distribution, width, pitch, saturation mix /
curve: points as {dx, y, tension, type}), 27 integers (wet 0 .. 2000,
Soundgoodizer, mod / carrier pass-through and their filters, noise,
hold / attack / release and curves, freeze, band width, flatness, the
modulator's width multiplier, pitch shift in cents, unison shift / pan /
voices, order 1 .. 4, bands 5 .. 100, the MOD / CAR sources), 21 flags
(L-R encoding first), the carrier synth's tone name and keys.

The corpus: ~90 % of what's heard is one template on a bass layer bus
-- MOD = CAR = its own input (the bus vocoding itself), 100 bands, order
2, unison 4 (shift 777, pan 171), SG 571, wet 2000, the maps default --
a thickener / widener; the "pre master" Default-ish ones (227) sit in
disabled slots. Nothing automated. A generic vocoder would cover it
(self-vocoding, log bands, the follower, formant shift, unison voices
pitched and panned, the levels); every knob's unit, the band filters
(FFT windows, "flatness"?) and the unison's shifting would stay guesses
without a render (FL itself, signed in, under wine). Left a placeholder
for now (as decided).

## The vocoder (session 78)

Decided: **Ableton's Vocoder's layout, Vocodex's extras
appended** (ctui-daw's devices are Ableton's set), and **an IIR bank**
(zero latency; the order and width map onto it) rather than FFT bins.

**c-µdsp's bank** (`fx/bank.c`, `UDSP_BANK` / `UDSP_FOLLOW`): up to 104
band-passes side by side, each 1-4 Simper SVF stages at unity in the
centre, the stages' Q widened (sqrt(2^(1/n) - 1)) so the band keeps its
-3 dB width; the bands are arrays across the bank, a frame runs UDSP_W
bands at once. Beside it each band's complex response and noise width,
and the follower: |x| through an attack / release one-pole with a hold.
Tested: unity and -3 dB edges at every order, white noise's power within
3.4 % of the noise width, the response within 0.06 dB of the band.

**`daw.vocoder`** (ctui-daw `src/engine/vocoder.c`, 36 parameters in six
groups): Ableton's carrier (noise -- each band brought to a sine's level,
rate and density --, external on the sidechain, the modulator itself,
pitch tracking: a saw or three pulses on c-µdsp's YIN every 20 ms, kept
while no clear pitch shows), enhance (each carrier band over its own
envelope), unvoiced (noise into the carrier while the modulator's
highs over 4 kHz outweigh sens; slow / fast), the bank (4-100 log bands,
low / high, bw of the spacing, precise / retro, gate, formant), depth,
attack / release, mono / stereo / L/R, level, dry / wet; then Vocodex's
order, hold, freeze, unison voices (1-6, each its own formant spread
by shift, panned), the modulator and carrier passed through (high /
low passed) and added noise (high passed). Formant and unison move
which envelope a carrier band takes (k - shift, between bands by a
line), so neither retunes the bank.

Two things found on the way:

- **The bank's sum ripples** when the modulator carries itself:
  neighbouring order-2 bands meet out of phase half way between their
  centres, so a sine there cancels (16.6 dB of ripple at 20 bands).
  Every other carrier band upside down makes them add -- within 1 dB at
  every order (numpy over orders 1-4 and 8-100 bands first).
- **The level**: the bands overlap, so a sine reaches several; the
  output is scaled by the bank's own sums at eight points across its
  middle half -- coherent when the modulator is the carrier (with
  enhance its phases, without its responses too), by power otherwise.
  A sine resynthesized through itself with enhance: within 0.3 dB at
  200 Hz, 1 kHz, between bands and 5 kHz (17 dB loud before).

Cost on the test machine (one instance, 48k): the corpus' setting (100
bands, order 2, four voices, the modulator carrying itself, stereo)
3.7 % of a core; 20 bands of noise 0.8 %; 40 bands L/R tracking 1.7 %.
Tests (`tests/vocoder_test.c`): the resynthesis, the noise carrier's
level and formant moving it an octave, external silent unrouted, the
tracked pitch (220.1 Hz; 110.0 at -12 st), gate, freeze, unison's sides,
unvoiced, the passes, dry / wet 0 the input to the bit, every carrier
the same bits at blocks of 1, 37 and 1024 (one noise stream each: a
shared one drew in a run-length's order).

**Vocodex onto it** (ctui-daw `src/import/flp_vocodex.c`), every unit
a guess (FL's licence check stops a render), from its knob hints:
MOD 0 + CAR 0 the modulator carrying itself, CAR n the external carrier
(a sidechain reaches only an insert's first effect, reported), a
sidechained modulator or its synth kept placeholders; wet 1000 = 0 dB
(our level, mix 100 %: its dry is the pass-through); the pass-through
and noise levels 12800 = 0 dB, the modulator's pass-through times its
map (0 by default: off); the filters 20 x 1000^(v / 65536) Hz (55000 a
6.6 kHz high pass for sibilants, 28000 a 384 Hz low pass); hold /
attack / release hundredths of a ms (16.7 / 11.2 / 35 ms by default);
band width 349 = our 100 %; "modulator pitch shift" our formant in
cents; unison order 0-4 = 1-5 voices ("Modulator unison order" 1-5), its
shift 1000 = a semitone, its pan 256 = 100 %; the bands 30 Hz .. 18 kHz;
L/R channels; the Soundgoodizer our limiter after it, driven 6 dB x
SG / 1000. Left out, reported: the per-band maps off their defaults,
the envelope curves, flatness, the modulator's width multiplier, L-R
encoding.

The relevant corpus imported again: 255 of 262 as before; **171 Vocodex
ours** (the template's heard ones among them), 235 files' others kept
placeholders for a sidechained modulator -- Vocodex's default (MOD 1),
the "pre master" slots, off; a few heard ones too, whose sidechain we
can't tell is there.

## Carve EQ, measured and built (session 79)

Decided: Carve EQ now (LuxeVerb later), as **a device of its
own** (a graphic EQ, not fitted onto EQ Eight). Measured through
vst3host (`Carve EQ.vst3`, Kilohearts' class `35BE6AF4...`):

- **The corpus**: one template, 661 instances (496 in the relevant
  corpus, inside Snap Heaps / Multipasses), mid = side (both curves the
  same, +-2 dB), mix 0, a macro "Post EQ" raising its mix to 52 % and
  its gain to -2.3 dB (paths `current_state/mix` and `.../gain`). Four
  other states, none relevant: two L/R zigzags of +-16 dB and two
  carrying a reference spectrum (`spectrum.dat` in its zip: the
  analyser's, not the sound's).
- **What it is**: zero latency, minimum phase -- 31 bells a third of
  an octave apart at **1000 * 2^((i - 17) / 3) Hz** (base 2 from 1 kHz,
  not ISO's base 10: the error grew away from 1 kHz until that), each
  **a matched bell** (Vicanek's "Matched Second Order Digital Filters":
  RBJ's bell shape, no cramping at the top -- one Q fits 48 and 44.1
  kHz, where bilinear bells wanted a different Q table at each) at
  **Q 2.1445**, the cut the boost's inverse. The bells' gains solved so
  the cascade passes through the drawn points: +6 at one band is +10.6
  on its bell and -4.7 on each neighbour, -0.5 dB dips between the
  points. Targets held to +-16 dB (Carve's range; +-30 the bells'),
  a zigzag past what the bells reach smoothed as the plugin smooths it.
- **Its knobs**: mix scales the curve in dB (50 % half of it: a depth,
  not a dry / wet), gain a plain output (+-30 dB), mode M/S (A the mid,
  B the side) or L/R. `other_state` is the A/B compare's other slot.
- **How close**: one band at +6, the plugin's curve within 0.006 dB;
  random +-6 dB curves 0.1, +-12 dB 0.3 (the plugin misses its own
  points by up to 0.26 dB in the lowest four bands, ours doesn't);
  the template 0.013 dB, on the drum / chord material **0.003 dB** (mix
  as stored, at 100 % and at the macro's 52 %).

**Built**: c-µdsp's `fx/geq` (the centres, the interaction at a 6 dB
prototype inverted once, then six Newton steps on the cascade's own
magnitudes read in Vicanek's phi form; 92 us a solve) and eq.c's
**matched bell** (a new shape, `UDSP_EQ_BELL_MATCHED`: designed in
double -- base/trig.c's sine, no libm -- and read back into the SVF's
section, so it ramps as the others do; EQ Eight's tenth shape too);
ctui-daw's **`daw.graphiceq`** ("Graphic EQ": curves A and B, 31 bands
each +-16 dB, mode, amount, output; re-solved at most every 256 frames
while it moves, the bells ramping over the glide; one chain while the
curves agree, the states moved between L/R and M/S as they part and
join so neither clicks) and the import (`khs_build.c`, the macros' paths
a member's member now). The relevant corpus: 255 of 262 as before, **all
456 Carve EQs ours**.

## Ozone 11 Imager, measured and built (session 79)

The VM's Ozone 11 Imager (`ZIAZ` wrapped in VST3, the same JSON as
Imager 2's). **The corpus**: 252 instances, 251 relevant, 234 one
template -- four bands split at 217 / 741 / 3944 Hz, widths -71 / -31 /
+25 / +53 %, stereoize I at 6 ms, Recover Sides on at -27.9 dB; the
other seven differ in widths or the recover gain only.

Measured through vst3host (an X display of its own: a headless sway's
Xwayland, `WINHOST_DISPLAY`; vst3host's `RATE=` new for 44.1 kHz):

- **The crossover**: Linkwitz-Riley's magnitudes at linear phase, 384
  frames late -- each low pass **a bilinear second-order Butterworth
  (warped to its split) run forward and backward**: 1 / (1 + (tan(pi f /
  fs) / tan(pi fc / fs))^4), within 0.001-0.1 dB (the analog law missed
  the top split's stopband by 26 dB near 20 kHz; found on its Dynamics'
  crossover, the same design); the bands of low passes' differences sum
  to the delay exactly. Not quite symmetric FIRs (they reach to frame
  1261 and peak a few early): run by blocks, presumably.
- **"Band k Active"** (k 0..3) picks the bands; the active ones' widths
  ("Band k + 1 Width Percent") in order, split at the first cutoffs.
  **"Num Bands" is only the screen's**.
- **Per band, Imager 2's law to the sample**: the side times 1 + w /
  100; stereoize I adds w / 100 of the band's mid 6 ms late (none at w
  <= 0).
- **Recover Sides**: what a band's width takes off its side, (-w / 100)
  of it, turned a quarter behind (-90 degrees, flat: a linear-phase
  Hilbert) into the mid at the gain offset (0 dB the whole); with it on
  the plugin is 1225 frames late (841 more).

So the whole is linear and time-invariant: a 2x2 of linear-phase FIRs on
mid and side. A rack of 24 dB bands with a Utility each (built first)
scored 2.5 dB off on drums -- the bands' and a Hilbert pair's allpasses,
not the levels (flat, it was 1.3 dB off its own input). **Decided: a
linear-phase imager device**.

**Built**: c-µdsp's `udsp_xover_fir` (the LR low pass at zero phase,
sampled on a grid) and `udsp_hilbert_fir` (Hann-windowed); ctui-daw's
**`daw.imager`** ("Imager": 1-4 bands, three splits, four widths,
stereoize off / delay / diffuse -- the Utility's taps -- and its time,
recover and its gain): mid and side convolved with three low passes
(c-µdsp's partitioned convolution, blocks of 128, the kernels a block
early so the latency is their centre), the bands their differences, the
widths, stereoize and the recover gain live; with recover each low pass
also through the Hilbert. Latency 8 ms (384 frames at 48k), 25.5 with
recover (1225), as Ozone's. The import (`flp_imager.c`, Imager 2's
reader): a band soloed or bypassed, a mode, the module's amount keep the
placeholder; Ozone 11's chunk length counts 4 bytes past its stream (the
reader now takes what the record holds). **Against the plugin**, its own
eight states on the drum / chord material: **0.16 dB** weighted by the
relevant corpus (the mid 0.006, the side 0.45 -- 0.11 with stereoize
off: its low-frequency leak, where two nearly equal low passes'
difference decides it, is Ozone's bands' own, -40 dB at 300 Hz to our
-50; its own measured bands in a model 0.10). c-µdsp's udsp_xover_fir
samples the bilinear design (3944bdc; the score unchanged). The relevant corpus: **all
226 ours**.

## Ozone 11 (session 79, begun)

**The corpus**: 252 relevant instances, 232 one template -- the chain
Equalizer, Dynamics, Maximizer, Post Equalizer, Vintage Compressor (the
other states add Stereo Imager, Clarity, Master Rebalance and
Stabilizer, at amount 0 / neutral in all but a handful). With every
module bypassed the plugin is 18544 frames late. The template:

- **Equalizer**: 8 bands, seven bells (46 Hz +0.3 .. 2 kHz -1.8, Qs
  0.58-2.97) and a high shelf (9.5 kHz +0.65, Q 0.2);
- **Dynamics**: four bands (200 / 1974 / 9965 Hz), each a compressor
  (thresholds -7 / -12 / -12 / -12 dB, ratios 1.35 / 3 / 3 / 4.7, soft
  knee 10, attack 47-65 ms, release 37-271 ms), mid / side selection 1;
- **Maximizer**: mode 3 (IRC III?), +2.97 dB, character 1.85, transient
  shaping 83 %, stereo link 43 %, margin -0.1;
- **Post Equalizer**: five bells (-0.7 .. -1.44 dB) and shape 12 (+1.44
  dB at 8.85 kHz);
- **Vintage Compressor**: threshold -6.5 dB, ratio 1.97, attack 24 ms,
  release 80, its sidechain EQ'd (high pass 62 Hz, bell +4.8 dB at 3.2
  kHz, shelf +1.8 at 5.9 kHz), auto gain.

**Every module mid/side** ("Processing Mode" 1): its settings the mid's,
its "Aux:" ones the side's -- the template's side EQ differs (a 60 Hz
first-order high pass, bells), its Dynamics' side thresholds -15 / -27 /
-32 / -28 dB, its Vintage Compressor's side -12 dB at 1.5.

**Its EQ, measured** (each band alone): minimum phase (Ozone's analog
mode). Shapes: 0 bell, 1 / 2 low / high shelf (the gain at the corner:
the whole twice it; their Q a law of its own), 3 / 4 resonant low / high
pass (24 dB an octave), 5 / 6 first order, 7 / 8 brickwall, 9-14 shelf
variants (12 a near first-order high shelf, Q ignored), 15 a narrower
bell. **The bell is RBJ's at its Q, uncramped: c-µdsp's matched bell to
0.002-0.03 dB** (0.35 at 15 kHz, Q 1). The shelves the template uses:

- **shape 2**: RBJ's analog high shelf, its whole twice the knob (the
  knob the corner's gain; held at 15 dB), at its frequency, within
  0.005-0.03 dB (0.1-0.17 near 15 dB) -- its Q' a law of the knob's Q
  and gain: Q'^2 = a(g) + b(g) Q, Q floored at 0.2 (a 0.0424, b 0.0381
  at small gains);
- **shape 12**: a first-order high shelf exactly (to 0.001 dB), its
  whole the knob (held at 15 dB), its corners a ratio of that apart and
  centred c(g) times the frequency: 0.847 at 0.5 dB, 0.931 at 3, 1.146
  at 6, 1.779 at 12 (a table);
- **shapes 6 / 5**: Butterworth high / low passes, -3.01 dB at their
  frequency, **their order by Q** (gain unused): first up to Q 1.04,
  second to 3.575, fourth to 8.625, eighth past it (the template's side
  cut, Q 1.185, is the second order).

Bilinear shelves would cramp near the top (0.27 dB at 20 kHz for the
template's 9.5 kHz shelf), so c-µdsp got **matched shelves** and
**first-order shapes**: `udsp_eq_matched()` makes any analog
second-order prototype a section (poles impulse-invariant, the power
matched at DC, the corner and half the rate), `udsp_eq_matched1()` a
first-order one; shapes appended -- matched low / high shelves (RBJ's
analog ones), cuts at 6 dB an octave, first-order shelves centred on
their frequency. The template's shelf within 0.034 dB of its prototype,
its first-order one 0.055; EQ Eight shows all sixteen shapes. 

**The import, its EQs ours** (ctui-daw `src/import/flp_ozone.c`; Ozone
11 is a VST3 wrapping "ZOAZ"): the chain read from ElementChain's
base64 "Extra Bytes"; a rack ("Ozone 11") holding its modules in order
-- each EQ an EQ Eight, or a mid / side rack of two (the mid's bands
and the "Aux:" side's), the shapes as above (a fourth-order cut's
second section in a free band, shape 11 approximated at the corpus' one
setting, the low shelf taken as the high's mirror); a module bypassed,
or Clarity / Master Rebalance / Stabilizer at 0, the Stereo Imager
flat, left out; the others an "izotope" placeholder each (passing
audio; its module's JSON its state file). **Against the plugin**, the
template with its dynamics bypassed, on the drum / chord material: both
EQs **0.042 dB** (the mid 0.025, the side 0.057; 0.4 % rms, -48 dB).
The relevant corpus: all 243 Ozone 11s our rack (229 with Dynamics,
Maximizer, Vintage Compressor placeholders; 14 with Clarity, Master
Rebalance and Stabilizer too).

**Its Dynamics, first look**: one setup in all 252 relevant
instances (splits 199.7 / 1973.9 / 9965 Hz; mid thresholds -7 / -12 /
-12 / -12 dB at 1.35 / 3 / 3 / 4.7, side -15 / -27 / -32 / -28 at 2.2 /
2 / 1.6 / 1.4; attack 20-65 ms, release 37-600; limiters at 0 dB; mode
2, peak detection, lookahead on). Its crossover ("Crossover Type" 2) is
**the Imager's design**: linear phase, the bilinear Butterworth run
forward and backward (0.001-0.04 dB), the bands summing to the impulse
exactly; "Crossover Q" and "Buffer Size" change nothing (type 1 a steep
linear-phase split, 1151 frames). **Its band's gain computer, on DC** (band 1's low pass passes DC
whole: no ripple, no detector question): a quadratic soft knee **W =
1.48 x "Soft Knee"** dB wide (0.04 dB at 10; 20 the same as 10), the
hard knee textbook; the **"Lim" stage a second knee**: its term (1 /
R_lim - 1 / R_comp) (x - T_lim) whether the compressor acts or not (an
"expansion" with R_lim under R_comp: in the template, thresholds -12 /
0, simply a 1:10 segment past 0 dBFS), R_lim held at 30; "Mode" 1-3
alike, 0 something else (none in the corpus). **Its timing** (DC steps):
best fitted as the gain smoothed in dB -- tau 0.56-0.63 x attack, 0.89-
0.97 x release (rms 0.05-0.2 dB; the edges still off, the band filter's
own step in the first ms) -- to settle, with the detector (peak / RMS:
"Detection Method" 0), the lookahead ("Lookahead" 1, "Buffer Size MS"
5.8) and a sine's ripple. Next: those, mid and side, then a device or a
rack of ours for it (its crossover the Imager's: c-µdsp's).

## Ozone 11's Dynamics, measured and built (session 79)

**Its detector and timing**, measured past the DC steps: on sines and
music through one band (the others truly neutral: Comp Ratio 1 **and**
Lim Ratio 1 -- threshold 0 with a 14.8 dB knee still acts) the plugin's
output is x + (g - 1) B_k, its gain ripple-free on a sine. "Detection
Method" 0 the peak, 1 / 2 an RMS read 3 dB up; "Lookahead" ~0.67 ms
(left out); modes 1-3 alike. Fitted jointly on steps, sines, the drum
material and noise (band by band, `oz/fitchain.py`, `limfit.py`,
`musfit.py`):

- **the peak** the largest |x| (the louder channel) over the last ~5
  ms -- without that window music and noise came out 0.3-0.8 dB too
  little compressed; blocks of 3.3 ms (the larger of this block's and the
  last one's, no buffer) fit as well as a true 5 ms window -- then held
  over a waveform's troughs, let go over 0.0326 x release;
- **the compressor's reduction** smoothed in dB, 0.5596 x attack /
  0.8119 x release (branching), then a one-pole of 0.0681 x attack;
- **the "Lim" stage's term** smoothed on its own -- 0.59 x Lim Attack,
  0.44 x Lim Release -- then let go through a tail of 0.139 x the band's
  (compressor's) release; the two reductions added.

**Built**: c-µdsp's UDSP_COMP got the second knee with its own smoother
and tail, the post one-pole, the hold and the window (appended,
`udsp_comp_set_second / _smooth / _hold / _window`). ctui-daw's
**daw.mbdynamics** ("Multiband Dynamics LP"; decided: a device
of its own, one a channel in a mid / side rack): 1-4 bands split as
daw.imager's (udsp_xover_fir by partitioned convolution, 384 frames
late), each band threshold / ratio / knee width / attack / release, the
Lim stage (on, threshold, ratio, knee, attack, release), gain and mix;
peak or RMS, mix, output. **The import** (flp_ozone.c): the Dynamics a
mid / side rack of two (the "Aux:" keys the side's; "Bypass Main" /
"Bypass Aux" an empty chain), the active bands in order (as the
Imager's), the knee 1.48 x "Soft Knee" (20 as 10), the Lim ratio at
most 30, a bypassed band its mix 0; mode 0, a sidechain filter, the auto
gain or bands other than "Num Bands" counted approximate, reported.

**Against the plugin** (the drum / chord material, the template): the
Dynamics alone, mid only (a mono signal), its level change -0.22 / -1.00
dB at 0 / +6 dB vs the plugin's -0.20 / -0.98, the envelope 0.2 / 0.3 dB
rms; the whole chain ours (EQ, Dynamics, Post EQ; Maximizer and Vintage
Compressor bypassed in both), stereo: **0.13 dB** (mid 0.08, side 0.48;
the dry 2.25 dB off) and 0.25 at +6 dB (mid 0.22, side 0.49; the dry
3.19). The side is the rest: its thresholds -15 to -32 dB keep its
compressors working all the time, where the envelope's detail shows.
The relevant corpus: 255 of 262 as before; all 243 Ozone 11s our rack with
the EQ, the Dynamics (486 daw.mbdynamics: a mid and a side each) and the
Post EQ ours -- only the Maximizer and the Vintage Compressor kept
placeholders.

## Ozone 11's Maximizer, first look (session 80)

**One setup in all 243**: "Mode" 3, "Spectral Shaping Style" 2, Gain
+2.97 dB, Margin -0.1, Character 1.85, Transient Shaping 83.2 %,
Stereo Link 43 % (transient and sustain linked), soft clip, low-level
boost, intersample-peak prevention and its auto gain off; no "Aux:"
keys (never mid / side). Its parameters (vst3host `params`): Input Gain,
Output Level, Character, Upward Compression, Soft Clip, Transient
Shaping, the two stereo independences -- "Mode" isn't one of them.

- **Static**: under its ceiling the input + Gain + Margin (+2.87 dB);
  the output held at Margin (-0.10 dBFS) from -2.97 dBFS in; nothing
  late beyond the module chain's 18544 frames.
- **Mode 3 is IRC IV** (the spectral one): of modes 0-4 only it heeds
  "Spectral Shaping Style" (style 2 most likely "Transient"); its sound
  starts 861 frames before the fixed latency (style 0: 13824 -- a long
  spectral window).
- **Spectral**: a loud tone gets its own reduction, everything else a
  broad one (-0.9 dB at 3 dB over, -2 at 9; -1.8 / -3.6 under a 100 Hz
  tone) and its neighbours more than the tone itself (a masking-like
  dip: -7 to -13 dB within half an octave); on the drum / chord material
  the drums' 250-1000 Hz come out +1 to +2.6 dB (the kick's harmonics:
  its low end clipped), the chord at +6 dB tilted down toward the top.
  A broadband lookahead limiter is further off than gain alone (1.75 vs
  1.51 dB at the material's level).

Decided: the Vintage Compressor first, then IRC IV with a
spectral limiter of our own design.

## Ozone 11's Vintage Compressor, measured and built (session 80)

**The corpus**: one setup -- mid / side; the mid -6.48 dB, 1.97:1,
attack 24.2 ms, release 80.1, "Sharp", auto gain, its key a high pass at
61.8 Hz (66.5 in 15), a bell +4.81 dB at 3210 Hz (Q 0.3) and a high
shelf +1.77 at 5948; the side -12 dB, 1.5:1, 20 / 50 ms, "Balanced",
auto gain, its key flat (the high pass at 40). Knob ranges (the
plugin's display): threshold -60-0, ratio 1-20, attack 0.1-100,
release 30-150, the high pass 20-400 Hz (linear), the bell 800-9000 Hz
and the shelf 4-12 kHz (both +-8 dB).

Measured through the plugin (solo, mono = mid only; pure side, L = -R,
for the side):

- **A feedback design with an analog peak detector**: a constant-|x|
  square settles short of the static curve by an amount that grows with
  attack and shrinks with release (-7.53 dB at 1 ms, -6.81 at 24 / 80,
  -4.46 at 100 / 20, where 7.5 is the curve's) -- a steady level reads
  leak / (attack + leak) of itself: the detector charges toward the
  output's |y| at the attack's pole while |y| is above it and leaks
  toward 0 always. The reduction only starts once the detector has
  climbed to the threshold (a dead time: 0.8 ms at 20 dB over, 20 ms at
  3, at 24 ms attack), then rises fast (the feedback), then creeps.
  The static slopes are 1 - 1 / ratio exactly (the feedback's slope
  ratio - 1). The gain is one broadband gain (y / x steady on a square,
  0.01 dB of ripple).
- **Its laws** (fitted on the drum / chord material at +6 / +9.5 dB,
  attacks 10-50 x releases 20-500; ratios and thresholds the
  template's): tau_attack 0.45 x attack, the leak 10 + 0.53 x release
  (release held at 150); the gain-curve error 0.02-0.12 dB rms. Long
  steady tones want a leak ~2x longer (0.55 dB more reduction on a held
  square) -- the music's laws kept.
- **Modes**: sharp a hard knee, balanced a ~2.5 dB knee (statically
  sharp elsewhere), smooth far gentler (fitted at -20 / 4:1 on sines:
  the threshold 7.3 dB up, 0.71 of the slope, an 8 dB knee; on music
  its timing differs too -- never used).
- **Its key**: a first-order high pass at the knob, an RBJ bell at half
  its gain and ~0.84 x its Q (0.87 at 0.3), an RBJ high shelf at twice
  its gain, Q 0.5 (within 0.005-0.012 dB on sine sweeps read through
  the curve).
- **Auto gain**: 20 log(mean |in| / mean |out|), each a one-pole of 500
  ms on the amplitude (0.003 dB rms on steps) -- a steady level comes
  back as loud as it went in; only what moves is compressed.

**Built**: c-µdsp's UDSP_VCOMP (dyn.c: the feedback loop with the
caller's key bands inside, the leaky peak detector, the auto gain's
meters; idle decays them as silence would) and ctui-daw's
**daw.vintagecomp** ("Vintage Compressor", Ozone's knobs and ranges;
one a channel in a mid / side rack, as daw.mbdynamics). **The import**
(flp_ozone.c): a mid / side rack of two (the "Aux:" side's; "Makeup
Gain" the output); smooth, a soloed sidechain, stereo mode (its link not
measured) and the module's own auto gain counted approximate, reported.

**Against the plugin** (the drum / chord material, the template's
module alone): **0.10 dB at +6 dB** (the dry 0.65), 0.22 at +9.5 (dry
1.38); the device the Python model's to the hundredth. Fed the plugin's
own Maximizer output (as in the chain) it barely acts: 0.02-0.04 dB.
The side, driven hard as pure side, is the rest: 0.6-0.8 dB at +6 to
+12 (dry 2.1-3.1; 0.06 at the material's level), balanced's dynamics
not quite ours. The chain (EQ, Dynamics, Post EQ, Vintage Compressor;
the Maximizer bypassed in both): 0.13 dB (unchanged), 0.26 at +6, 0.41
at +9.5. The relevant corpus: 255 of 262 as before; all 243 Ozone 11s
our rack with only the Maximizer a placeholder (486 daw.vintagecomp).

## Ozone 11's Maximizer, measured and built (session 80)

IRC IV ("Mode" 3, "Transient" style) at the corpus' one setup, probed
solo through vst3host on a bench of eight sets: three 8 s excerpts of
test songs (kept local) at their level and +3 dB, the drum /
chord material at its level and +6 dB; a model's score the mean of
`kh.score` (the spectra's dB difference; the plugin against itself
0.00-0.10: deterministic).

- **What it does on music**: a fast gain a channel each (left and right
  differ: the 43 % "Stereo Link" an independence), nearly instantaneous
  around isolated peaks (within +-1 ms), many samples landing exactly on
  the ceiling, a soft knee from ~1.5 dB under it; at +3 dB a slower
  general reduction of 1-3 dB besides. The broadband gain at 1.3 ms
  resolution explains all but -23 to -30 dB of its output. Pure tones
  come out smoothly limited (1 kHz: H5 -80 dBc), but 60 Hz gets a ~0.6
  dB dip at each waveform peak (H3 -34 dBc whatever the drive; 120 Hz
  -45): its gain doesn't wait out a low tone's cycle. The synthetic kick
  as a clipper's (hard clip 0.255 / 0.78).
- **Models tried** (mean dB): gain alone 2.42; a hard clip 1.38; a fast
  lookahead limiter 1.39; an STFT spectral limiter with masking 1.009
  (1.003 tilted, oversampled clip); two broadband stages 1.156 (their
  lookaheads collapsing to 1); a spectral peak allocator 1.33-1.8; a
  per-channel lookahead limiter in dB + a tanh soft clip 0.995. Its
  error by band: the plugin takes 0.3-1 dB more out of 40-700 Hz and
  0.5-0.8 less above ~900 Hz -- so the reduction weighted by band
  (below a crossover w_lo of it, above w_hi): 0.945 (zero-phase split),
  0.943 (the LR4 shape of c-µdsp's udsp_xover_fir), **0.933 with a
  causal first-order low pass run twice** (the rest the high band: cheap,
  no latency of its own). What's left moves in time (1.5-2.4 dB rms in
  150-700 Hz, no bias); a time constant per band went to ~0.5 ms
  (0.931: nothing) -- a detector per band would be next.
- **The fit**: lookahead 13 frames (the need's minimum over 13 to come,
  released at 7.2 ms in dB, averaged over 13: 25 frames late), link 0.6,
  the aim 0.88 dB over the ceiling, the crossover 1176 Hz, the weights
  0.88 / 0.48, the soft clip (tanh) from 1.23 dB under the ceiling. The
  crossover is broad (420-1180 Hz score alike).

**Built** (decided: build at ~0.93 rather than research
further): c-µdsp's UDSP_MAXIM (dyn.c; the fit the caller's
UDSP_MAXIM_FIT), ctui-daw's daw.maximizer (gain, ceiling; the fit's
constants in maximizer.c; ctui-daw 319b97e, c-µdsp 34a9804) -- 0.933
through the engine as the model --,
the import ("Gain", "Margin" the ceiling; away from the setup measured
approximated, reported). The template's whole chain against the
plugin's on the material: 0.27 dB (dry 2.62), 1.10 at +6 dB, 2.25 at
+9.5 (without the Maximizer 0.13 / 0.26 / 0.41). All 243 Ozone 11s
wholly ours. Leftovers: the time-varying low-mid error (a detector per
band), Character and Transient Shaping (one setting heard), the slower
reduction at high drive, the low tones' per-cycle dip.

## The Kilohearts leftovers (session 81)

Through vst3host on the plugins themselves (its knobs set at the first
frame and glided by the plugin: a probe's impulse 1 s in); ours through
a device renderer (ctui-daw's objects, its devices by id and knob name).

**The Delay**:

- **a division we lack** (7/32, 5 instances; the Reverser's 5/32 and
  5/16 alike): its state's ms time is whatever the knob last said, not
  the division's -- now the division's ms at the song's starting tempo
  (FL's tempo moves don't reach it; reported as before, with the ms);
- **pan** (p in -1..1) is on the lines' inputs: each line's input at
  sqrt 2 x the equal-power law of the side it's heard on -- sqrt 2
  cos(pi / 4 (1 + p)) on the left, sqrt 2 sin(...) on the right (unity
  in the centre, +3 dB a side's own: 1.4142 / 1.3066 / 0.5412 to four
  places); with bounce on the input crossed first, so the left's line
  (heard right) takes the right's gain; the repeats as they come, the
  dry untouched. Built: daw.delay's "pan law" (balance, ours; into
  lines), the import's into lines.

**The Limiter, measured** (2 instances at a pre gain of 10 were 3.6 dB
off; a sweep of drives found ours louder the harder it's driven: 0.57
dB at +6, 1.79 at +20, 5.5 at a 100 ms release):

- **its release is toward the input's level**, not the ceiling: in the
  level over the threshold u = 1 / gain, the distance to the held input
  level halves each release (a half-life: DC from 5x down to 2x reads
  3.5 a release later, down to under the threshold 3.0 -- exact at
  every depth and release), at once up;
- **its attack** a smoothstep: a lone peak's u rises as 3 q^2 - 2 q^3
  over the 96 frames before it (5/32 at a quarter, 7/27 at a third, to
  five places) -- the held level averaged over a triangle-like kernel;
  its release corner sharp (the kernel not on the release);
- **the structure** that fits music: the level held over the 2 ms to
  come, a kernel over that for the attack, a release toward the held
  level, the larger of the two (the kernel a parabola or a triangle
  alike: 0.016 dB); 2 ms at every rate, its latency a frame less (87 /
  95 / 191 at 44.1 / 48 / 96 kHz); the threshold a ceiling as ours.

  Envelope error on the drum / chord material (ours before -> now):
  +0 dB 0.035 -> 0.001, +6 0.565 -> 0.007, +12 1.085 -> 0.011, +20
  1.790 -> 0.016, +20 at 5 ms 0.468 -> 0.026, at 100 ms 5.549 -> 0.010,
  +12 into -6 dB 1.638 -> 0.016; the waveform within -42 to -63 dB.
  Built: c-µdsp's UDSP_LIMITER_LEVEL (two boxes a triangle 2 ms long),
  daw.limiter's "release law" (gain, ours; level) and a "2 ms"
  lookahead; the import's both.

**The Filter's band pass** (3 instances): RBJ's constant skirt -- the
skirts the same at every Q, the peak at Q itself (-10.46 dB at 0.3,
+15.56 at 6); ours peaks at 0 dB, the shapes otherwise the plugin's to
0.01 dB: EQ Eight's output takes 20 log10 Q. Its gain is unheard. A
slope steepens the skirts (x2: -40 dB a decade) at the same peak, its
stages not identical copies -- no band pass in the corpus has one
(still one band, reported).

**The Distortion's droop**, looked at: the whole output, dry too,
through a minimum-phase IIR (3.2 frames of group delay, 4 to the
peak): an f^2 droop in the band (-0.15 dB at 5 kHz, -0.59 at 10, -1.36
at 15) and a steep cut from 19 kHz (-6.6 at 20, -30.9 at 22, -67 at
24). Not a 2x half-band (that would be -3 dB a filter at 24 kHz), and
no standard family at twice the rate fits it (elliptic / Chebyshev /
Butterworth, two in a row: 0.85 dB rms at best). Left: its effect is
the 0.39 dB floor above 5 kHz measured before, oversampling's 0.02.
Built after all (sessions 83-85, notes/render-tests.md "The top end,
looked into"): in mixes its wall above 20 kHz is what's heard. Our
saturator at 4x (hiir's halfbands) and 6 biquads fitted so the two are
the plugin's impulse response 11 frames later (-52 dB); against it
driven -14 dB -> -23..-30 dB.

## The Duck (session 91)

Reported (session 91): the sidechain sometimes a few ms off in
realtime playback, and it "hangs" -- pumping on after the last kick:
technically right (LFOTool's Env free-runs before its first note and,
ours, again after every transport start or jump), not what a sidechain
is for. Notes from the kick's MIDI Out reach the rack as late as its
own audio (a rack's shift covers its ear), so latency inside the chain
isn't it; what's left is the notes not being the kick's transient, the
free-running after a loop or a locate, and the modulator's 32-frame
tick.

**Decided**: a dedicated drop-in **keyed by the kick's audio**;
used for **the volume-only ducks** (LFOTool's volume alone, from its
phase 0) where there's a kick to key from -- in a split's band too (the
bass's duck is LFOTool's 12 dB split's low band: the same thing on one
band). Everything else stays the exact LFOTool reproduction (v6a).

**Built** (session 91):

- c-µdsp `fx/onset.c`: onsets to the frame -- a fast follower of the
  louder channel's |x| (up at once, down over 20 ms) and a slow one of
  it (20 ms); an onset where the fast one, rising, is over the threshold
  and 6 dB over the slow one, a guard after the last. A kick's body, its
  tail, a held 40 or 110 Hz tone: one onset, at its start; the same
  frames at any block size.
- `daw.duck`: its key bus's onsets each play the curve once (a division
  synced, else ms), the gain its level times the depth; at rest (before
  the first, after a cycle) the curve's end. The curve is points (the
  rack LFO's: the LFO editor draws it, its view on the panel), by
  default 1 - (1 - t)^3. Sample-accurate, no latency.
- The import: the kick is the outermost insert named "kick" that
  playing channels feed (a "kick post" over the "kick"), else a channel
  named so; a Duck there would key itself, so the kick's own path keeps
  the rack. The curve the same fit as the rack's, always from the held
  end (Env's), the length the cycle (lengthened for Smooth: ms).
  Reported: which track keys them.

**Measured** on a test project (the Duck against the rack retriggered by
the MIDI Out port, a bass track's stem over bars 1-41): -48 dB apart --
the MIDI notes sit on the kick's onsets there; the Duck unkeyed -15 dB
(so it's the key doing it). Where notes and the kick's transient part,
or after a loop, the Duck follows the kick.

## Next

The order decided (session 76):

1. The Kilohearts guesses: done (sessions 76-77; the table above).
   Small leftovers: the Delay's pan law and 7/32 division, the
   Filter's band pass gain and the Limiter (its release toward the
   input's level) done in session 81 ("The Kilohearts leftovers"); the
   Distortion's droop looked at, then built as its oversampling and
   filters (sessions 83-85);
   the Ensemble's
   low-frequency lag, the Reverb's fine structure (a reverb of its own
   design can't follow it), the Flanger's plain (non-barberpole) LFO
   unmeasured (no heard setup).
2. The bespoke vocoder: done (session 78, "The vocoder" above).
   Its leftovers: Vocodex's per-band maps, curves and flatness; a
   sidechained modulator (ours vocodes its main input); its units
   until FL can render.
3. Carve EQ: done (session 79). Ozone 11 Imager: done (session 79;
   its leftover the crossover's exact design -- Ozone's bands a little
   asymmetric, the side 0.45 dB). **Ozone 11: its EQs ours** (session
   286, 0.042 dB), **its Dynamics** (session 79, daw.mbdynamics:
   the chain 0.13 dB, the side 0.48) **and its Vintage Compressor**
   (session 80, daw.vintagecomp: 0.10 dB at +6; its leftovers
   balanced's dynamics on a hard-driven side, smooth's timing, steady
   tones' longer leak) **and its Maximizer** (session 80,
   daw.maximizer: IRC IV as a fitted model, 0.93 dB on songs; its
   leftovers in "Ozone 11's Maximizer, measured and built") -- 229 of
   the 243 Ozone 11s wholly ours, 14 with Clarity / Master Rebalance /
   Stabilizer still placeholders (session 81's count; 80 said all). LuxeVerb a placeholder until FL can
   render (as decided). The LFOTools hearing no MIDI Out
   channel: looked at (session 81, "Where the free-running LFOTools'
   notes come from" above) -- none are missing.
4. **FL's Patcher** (22 instances in 7 projects of the relevant corpus):
   built in session 94 (notes/flp.md "Patcher"): its graph read, a
   rack of ours with a chain per way through, its inner plugins through
   the existing makers. Inside the bass tracks' chains: Trash (iZotope), Phasis
   and Flair (Native Instruments), SerumFX (Xfer's Serum 1 FX, a VST2)
   are what's left (render-tests.md "Frozen tracks rebuilt").

The corpus' state (session 81, re-imported): every real project
imports (255 of 262; the rest zips holding no .flp -- stems, remix
packages -- and three empty autosaves). Placeholders by instances:
LuxeVerb 430 (FL can't render: wait), Vocodex with a sidechained
modulator 247 (mostly the template's off "pre master" slots), MIDI Out
250 (a router: nothing to hear), kHs Resonator 221 (all in disabled
slots), Effector 39, LFOTool's VST2 states / its filter 34 / 29, Phase
Plant as an effect 22, Patcher 22, SerumFX 16, Ozone's Clarity /
Master Rebalance / Stabilizer 14, then Kilohearts' Bitcrush, Trance
Gate, Clipper, Compactor, Faturator (2-11 each) and meters.

## SerumFX and Trash, looked at (session 94)

The two left on the bass tracks' chains (render-tests.md "Frozen tracks
rebuilt"), every state in the corpus collected (slots and Patchers'
nodes) and read:

- **SerumFX** (Xfer's Serum 1 FX, VST2 "XfsX"): FL's record 53 is a
  chunk -- Serum 1's whole preset, zlib'd, a fixed binary layout (172 KB
  unpacked), no names. Read instead through its own DLL under wine
  (`tools/winhost/vst2host.exe ... params CHUNK`): 316 parameters by
  name with Serum's displays. 36 distinct states, **three patches** --
  Distortion (Downsample, drive 67, wet 14 %) + EQ (low shelf 83 Hz +5.7
  dB, high shelf 9.2 kHz -8.6 dB) + the FX filter (Flg+, 486 Hz, wet
  5 %) in 18; the multiband Compressor (bands 123 / 129 / 89 %) + the
  filter (Formant-I, 631 Hz, wet 10 %) in 16; the filter alone
  (Bandreject, 106 Hz, wet 100 %) in 2. The rack's order is in the
  chunk, not a parameter. Serum 2 FX refuses Serum 1's state; its own
  is "XferJson" + a JSON header + zstd'd CBOR keyed by name
  (`FXRack0: {FX: [{FXUtils: {plainParams: {kParamHPF: 11.7}}, type:
  12}]}`, only non-defaults, plain units) -- writable. Either way is
  small; ours (bitcrush's downsampler, EQ Eight, the multiband, a comb /
  formant filter) measured against SerumFX under wine is the lighter
  dependency.
- **Trash** (iZotope's 2023 Trash, VST3 "Trsh"): its component state
  zlib'd JSON as Ozone's, one element of 127 values. 6 distinct states,
  **three patches** (two pairs differ in one band's convolution
  switch). Each heavy: three bands (a split at 330 Hz in one), each an
  XY blend of four distortion types out of its library (~12 types
  across the three), a convolution blending four of iZotope's IRs (mix
  0.06-0.32), envelope modulation of the blend and drive, oversampling
  in one. It plays under wine exactly; a native one would be a fitted
  model per patch (and its IRs are iZotope's) -- not worth it while
  wine serves.

## SerumFX made ours (session 94)

Decided: native (not a Serum 2 FX state). Measured through the
plugin under wine (`vst2host`'s `proc` / `getchunk` / `sweep`, the
session's scratch harness: each module alone on an impulse, noise,
sines, ramps and a test project's bass stem).

**The chunk**: zlib of the preset layout (172,736 bytes), a second zlib
stream (16 KB), then the first stream's compressed length -- Serum
refuses a chunk missing the last two. In the layout the parameters are
floats 0..1 as the VST2 ones: 0-227 at 13408, 228-315 at 19168; the
rack's order ten ints at 15324 (Serum's default rack numbered Hyper 0,
Distortion 1 .. Filter 9; the identity is the default); each module's
working copy of its knobs again around 14652-15240. Byte 15050 set
leaves the compressor off whatever its knobs say -- set in all 16
compressor states of the corpus (the plugin plays them filter-only).
`setParameter` at run time moves the switches but not the EQ's
coefficients: knobs measured through chunks Serum wrote (`getchunk`) or
rewritten in the layout.

**The laws** (knob v 0..1): master volume 60 log10(v) dB (70 % unity:
SerumFX applies it); module levels 40 log10(2v); EQ frequency
21.576 e^(6.83312 v) Hz, gain (v - 0.5) x 48 dB, Q 0.4 + 1.742 v^3,
shelves RBJ's exactly (0.001-0.03 dB); filter frequency 8.183
e^(7.39171 v) Hz (0.02 Hz); types round(v x 95) of 96 (Flg + 47,
Formant-I 86, Bandreject 89), distortion modes round(v x 15) of 16
(Downsample 8); the Downsample's hold floor(1 + 96 drive^2) frames, the
first one a frame short; attack / release 0.1 + 999.9 v^2 ms, threshold
60 log10(1 - v) dB. Every module's mix: wet 1/2 - cos(pi m) / 2, dry
1 - wet^2 (the Distortion's and the filter's both, four settings each).
Every active module holds its output to +-4 (a hard clip: the bass stem
peaks at 3.9, +5.7 dB of shelf crosses it). Flg + at no resonance: half
the input a frame late plus half one period later, read through
Catmull-Rom (the taps to 6e-7). Formant-I at the corpus' setting (631
Hz, resonance and drive 14, variation 29): five RBJ band-passes side by
side, equal gains 1.817 -- (328 Hz, Q 5.29), (1492.5, 11.11), (2749.4,
17.62), (3114, 16.94), (3372.5, 18.10) -- 0.03 dB; other settings move
the formants vowel-wise (not a scaling), so only this one is ours. The
filter's wet path saturates on hot input with memory (a ramp overshoots
near zero, settles at 0.5): not modelled. SerumFX fades in over its
first ~300 ms after loading: not modelled.

**Built** (ctui-daw `daw.serumfx`, `flp_serumfx.c`): the device -- the
Downsample, two shelves, Flg + or a bank of five band-passes (c-µdsp's
eq.h and line.h), the mix law, the +-4 hold, the output -- and the
reader: the layout's knobs by the laws; anything else switched on (the
other modules, a Distortion mode, an EQ type, a filter type or setting,
a module level, the filter's pan, the active modules out of Serum's
order) a placeholder, reported. Against the plugin on a test
project's bass stem: the bass chain's first (Downsample, shelves, Flg + at 5 %)
residual -48.5 dB, level +0.03 dB (each module alone -69 / -69 / -52:
the rest the comb's saturation); its second (Formant-I at 10 %) -60.2
dB, +0.005 dB. Of the 36 states in the corpus: 34 ours, the two
Bandreject ones (drive 100: +24 dB into a saturator; on no playing
chain of the eight render projects) placeholders.
