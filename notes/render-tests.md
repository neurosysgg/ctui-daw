# Render tests: real projects through ctui-daw

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

Session 81 (2026-10-26). Decided: convert and render projects of the
import corpus that have reference renders -- the number of exports
roughly the project's complexity and how finished it is -- and note
what worked and the performance: realtime %, CPU %, the plan (threads:
how many, where, why) and memory.

## How

- **The projects**: the eight with the most exports beside them
  (projects A-H below: A 73, B 53, C 40, D 37, E 10, F 6, G 5, H 4); for
  each, the newest project file (zip) of the song.
- **Their reference**: the exports' times were reset by a copy (all
  2026-07-03 22:19), so each render was compared with every export of
  its folder and the best match taken: 50 ms level envelopes lined up
  by cross-correlation, their correlation; the level difference where
  the reference is within 40 dB of its loudest; the share of those
  frames where ours is 20 dB under (missing parts); a long-term octave
  balance (31 Hz-16 kHz, the louder 3/4 of the song); loudness by
  ffmpeg's ebur128.
- **Measured**: `ctui-daw import`, `ctui-daw render` (its pool: a
  physical core each, 8 here: Ryzen 7 5800X, 16 GB of 32 free) under a
  wrapper -- wall, CPU (user + sys of it and its reaped children),
  peak RSS, the process tree's summed RSS sampled every 50 ms (the
  plugins' helpers: each VST3 instance its own process). dawbench
  (plain build) with `--plugins --block 256` on one engine thread and
  `--threads 8`: the render's time against the audio's (% of a core,
  the realtime load), its blocks' median, p99 and worst against the
  256-frame quantum's 5.33 ms. dawbench's PROFILE=1 build with
  `--graph`: the time by device type, track and instance, and the plan
  played on paper on 2-8 threads. `ctui-daw play --driver null
  --stats` for the live engine's threads.
- Scripts and results: a scratch folder (projects.tsv,
  import.sh, render.sh, bench.sh, measure.py, compare.py, inventory.py;
  per project NAME/ its import, render, benches and compare.json). The
  imported projects there are 23 MB-1.1 GB each (their samples).

## Found on the way: FL's start values (fixed)

Project G rendered 16 dB quiet (-25.7 LUFS against -9.3), project E 36
dB: the master read at half its travel. FL keeps two sets of control
values -- event 225 where each was when saved, event 216 the ones it
starts the song at (an automated control's first value, "init song with
this position"); both were read alike, 225 (later in the file) winning.
All three projects had their master fader automated (project B's master
is) -- saved wherever the playhead left it. 216 is now applied after
everything (ctui-daw's flp.c): the masters at 0 dB / -0.3 dB, the
renders' loudness the references'. In the corpus 10 volumes differ
between the two, a project B insert's among them (225 0, 216 0 dB). The
master's automation itself is still left out (no lanes on the master): a
static start value.

## Found on the way: FL's mute bit (fixed; session 82)

"Kontakt is frozen" turned out to be FL's **Consolidate**: the part
rendered to `NAME (consolidated).wav`, put on a playlist track beside
the MIDI (the projects' `[C] NAME` tracks), the MIDI's items muted. FL
has no freeze of its own; nothing in a channel's or Kontakt's state
points at the render. The mute is flag **0x2000** of a playlist item;
the import read 0x1000. Across the eight projects 0x2000 is on 1,393
items, all but 100 with an unmuted audio clip overlapping them one to
three tracks away (92 of those 100 in project C, below); in the relevant
corpus (FL 25-26 only) 8,144 of ~41,000 items, 0x1000 on 307 -- 305 of
them project B's, 69 without 0x2000: two whispered vocal tracks' clips
(64) among them, which play. So the renders had played every muted MIDI
part live *and* its render (Serum doubled by itself; Kontakt silent
under its own render), and dropped project B's whispers. Fixed in
ctui-daw (FLP_ITEM_MUTED 0x2000; flp_test: a 0x1000 item plays, a 0x2000
one doesn't).

Re-rendered (envelope correlation with the best export, before -> after;
the render's wall time):

| project | before | after | render |
|---|---|---|---|
| project D | 0.959 | 0.971 | 62 -> 18 s |
| project E | 0.811 | 0.892 | 33 -> 33 s |
| project F | 0.879 | 0.910 | 36 -> 16 s |
| project B | 0.950 | 0.958 | 18 -> 18 s |
| project A | 0.949 | 0.953 | 73 -> 18 s |
| project H | 0.985 | 0.985 | 19 -> 18 s |
| project C | 0.964 | 0.955 | 46 -> 16 s |
| project G | (no muted items) | | |

Kontakt now plays only where it isn't consolidated: project G's 26
items, live (its placeholder still silent there). Project C is the open
one: its muted items are its own bass / growl MIDI parts and
their automation with no render beside them (the remix pack's stems
play instead), and the export matched better with them playing -- the
project saved after that export with them muted, or FL playing them?
A call still to make.

## The top end, looked into (sessions 83-84)

The fourth item of "What it says to do next", with the mute bit fixed
first: the renders' balance 500 Hz-24 kHz in thirds of an octave
against their best export (the louder 3/4 of the song, each normalized
at 500 Hz-2 kHz), then devices bypassed one at a time (a copy of the
project per render, its files linked) and the change in the top bands
read. Scripts: a scratch folder (spec.py, loo.py --
leave one out --, variant.py, mixeq.py, satos.py), gone with a reboot.

**After the mute bit the brightness isn't common to all**: project H is
+5..7 dB from 8 kHz up; project C, project A and project E only above
~16 kHz (project C +10.6 dB at 20 kHz, flat in ours to 23 kHz where the
export falls away past 19); project D, project F, project G and
project B are *darker* than their exports at 5-12 kHz (-2..-5 dB).

- **kHs Distortion's oversampling** -- the most of it where it's above
  16 kHz. Through vst3host at its defaults (-40 dBFS noise, re 1 kHz):
  -0.6 dB at 10 kHz, -2.2 at 18, **-6.6 at 20, -16 at 21, -31 at 22,
  -50 at 23** -- its filters a brick wall on the whole output, dry
  too (the Limiter, Transient Shaper and Filter measured flat: only the
  Distortion). Our saturator has neither the wall nor the oversampling.
  In all eight projects (2-6 each). Project C: its snare bus carries nearly
  all of our render's energy above 17 kHz, through a Distortion; its stem
  filtered by the plugin's measured response and put back into our mix:
  ours - export at 18-20 kHz +7.6 -> +4.5 dB, 20-22 kHz +14.4 -> +8.1,
  22-24 kHz +18.0 -> +9.0 (one of project C's two Distortions). The
  aliasing itself is small next to it: the saturator on that bus's real
  input at 1x vs 2-8x changes only 20-24 kHz, by ~2 dB.
  Session 81's study left the droop out (a 0.39 dB floor on its own material,
  no standard filter family fits its shape below 20 kHz); in mixes the
  wall is what counts. Built (below).
- **Project H**: the most of its +5..7 dB is Ozone 11's Dynamics on
  the Side (bypassed: -3.8 dB at 8-20 kHz) -- not the device itself
  (pink noise through it: an even reduction across its bands; its
  channels the same bits for the same input, so the side can't reach
  the mono sum through it) but through what follows it, the Maximizer
  keyed a channel at a time. Then a hihat's convolver and EQ (-1..-2 dB
  each). Left as found.
- **FL's mixer EQ** -- the inserts' own three bands, reported "left
  out" in every project: many -18 dB shelves (FX and SFX buses' highs
  from 3.7 kHz, kicks' lows), project C's snare +11.9 dB under 262 Hz.
  Built in ctui-daw (below); a small part of the balance: correlation
  project D 0.971 -> 0.974, project H 0.985 -> 0.988 (its top 1-3 dB
  down), the rest within 0.002.

**Built: Kilohearts' Distortion's oversampling** (decided in
session 84; c-µdsp's `fx/os` and `fx/sos`, ctui-daw's daw.saturator
"oversampling": off / 4x / Kilohearts, the import setting Kilohearts).
The plugin, measured further: not 2x (its 2x fold-backs at -94 dB); a
small signal through it re 1 kHz -0.5 dB at 10 kHz, -2.0 at 18, -6.6
at 20, -15.7 at 21, -31.7 at 22, -47.6 at 23, wet and dry alike; it
reports 3 frames, its impulse peaks at 4. Ours: the curve, the mix and
the follower at 4x through hiir's polyphase IIR halfbands (flat to 21
kHz, -92 / -82 dB beyond; 4.6 frames up and down), then 6 biquads
fitted (Steiglitz-McBride, 12th order) so that the halfbands and they
together are the plugin's impulse response 11 frames later -- to -52
dB, its magnitude to 0.1 dB under 21 kHz; reported 14 frames. Driven
against the plugin on drum and chord material (sample error; the 16-20
/ 20-22 kHz balance):

| setting | off | 4x | Kilohearts |
|---|---|---|---|
| Overdrive +6 dB | -14.3 dB; +2.3 / +11.9 | -14.3 | **-30.1**; -0.2 / -0.6 |
| Overdrive +20 dB | -14.5; +2.2 / +11.2 | -15.0 | **-24.7**; -0.9 / -1.6 |
| Hard Clip +20 dB | -14.5; +2.4 / +11.4 | -16.1 | **-22.9**; -0.7 / -1.4 |
| Saturate +12 dB | -14.6; +2.2 / +11.2 | -15.0 | **-25.2**; -0.8 / -1.5 |

(4x alone barely moves it: the plugin's filters are what's heard; at 4x
a hard clip's fold-back at 13 kHz -13.5 -> -54 dB, the plugin's -70.)
The renders, ours - export at 20 kHz: project C +9.4 -> +5.9 dB (16 kHz
+4.0 -> +3.1), project E +4.6 -> -1.5, project H +3.8 -> +2.8, project D
+0.1 -> -1.6; the envelope correlations unchanged (little energy up
there), render times too (17-35 s). Project A's Distortions are all
off in the project: its +5.5..6.4 above 16 kHz is something else, left.

**After both, what's left up there** (the renders with them, against
the same exports): no export has a common wall above 16 kHz (no master
stage of FL's is missing one), and measured against 15-16 kHz ours
follows each export's shape to 23 kHz within a few dB. Project A's
Distortions are all off in the project; its +5..6 dB above 16 kHz
against the mids is a tilt from ~12 kHz up, much of it its consolidated
snare -- FL's own render, the plugin's wall in it, played as it is --
with the Ozone stages and the EQs after (bypassing all the EQs: -2.8 dB
at 20 kHz; nothing else moves it). Left as found.

**The true peaks** (ebur128's, ours / the export, dBTP): project B 1.7 /
1.8, project C 1.5 / 1.9, project D 0.7 / 1.6, project E 0.5 / 0.4,
project F 2.0 / 2.0, project H 1.4 / 1.1 -- within ~0.5 dB but
project D's; the masters end on Kilohearts' Limiter, a sample-peak one,
so the exports go over too. Two apart: project A 3.1 / 1.4 (its brighter
top: more intersample overs) and project G 4.4 / 1.1, whose best "match"
is a 75 s cut 29 s in (the full-length v4 0.908, 1.7 s apart) and whose
pre-master ends on FL's Limiter in its compressor mode, its ratio and
knee not decoded (the VM pins them) -- not worth chasing before that.

## Kilohearts' Bitcrush (session 85; built)

Measured through vst3host (decided: build it), then built as
ctui-daw's `daw.bitcrush` (the import's for every kHs Bitcrush):

- **Its knobs**: Rate 172 Hz (44.1 kHz / 256) to 44.1 kHz, evenly in
  octaves; Bits 1-16 (fractional); ADC and DAC quality, Dither,
  Quantize, Mix. The state's keys `sample_rate`, `bit_depth`,
  `adc_quality`, `dac_quality`, `dither_amount`, `quantize`, `mix2`.
  In the corpus' projects: rates 710 Hz-40 kHz, 4-14 bits, ADC 1 (or 0),
  DAC 0.
- **The hold**: a zero-order hold at exactly the rate, alias-free (a 1
  kHz sine at 7 kHz: what would fold back at -72..-80 dB, a plain hold's
  -29..-33): its images the hold's sinc to 0.1 dB.
- **The steps**: 2^-(bits - 1), halves up, nothing clipped (1.1 at 4
  bits is 1.125); Quantize the share of the rounding (x + q (Q(x) -
  x)); Dither uniform, +-dither x half a step, before the rounding.
- **The filters**: one elliptic-like low pass, at the hold's rate as the
  ADC (on at 1; -1.7 dB at 0.42 r, -43 at 0.5 r, a -44..-58 dB floor to
  3 r) and at 44.1 kHz's scale on the input and the output (flat to 17
  kHz, -13 dB at 20.2, a notch at 22.2, -46 beyond); the DAC the same at
  the rate. The dry untouched and undelayed, the wet late (3.1 frames +
  half a hold), the mix linear; it reports 3 frames.
- **Ours**: the wet at 4x (c-µdsp's os.h); the filters as analog
  prototypes (four zero pairs, four pole pairs) mapped matched (e^(s /
  fs): the bilinear transform's warping had put the notch 1 % low),
  fitted through that to the plugin (the 44.1 kHz one within 0.05 dB,
  the ADC's transition within 0.2 dB and its floor under -44 dB to 3.2
  r); the hold's steps band-limited (a BLEP: a Blackman-windowed sinc's
  integral over 8 samples either side at 4x -- a fractional edge alone
  left a dark patch's hold images folding to 4-12 kHz at -25 dB, the
  plugin's -42..-51); the dry 8 frames late (7 with the ADC off: the
  wet's delay behind the plugin's), latency 11 / 10.
- **Against the plugin** (drum and chord material at six of the corpus'
  settings; band balance 100 Hz-20 kHz): within 1 dB everywhere (the
  placeholder, the dry, up to +15.5 dB at 16-20 kHz); sample error -13
  to -34 dB, a 4-bit hold the worst. On project F's one active instance
  (a dark Serum 2 at a 40 % mix) its output per band within 1.2 dB.
- Found on the way: a ctui-daw binary copied away from its build runs
  without its plugin host beside it (`ctui-daw-vst3`) -- Serum 2 silent,
  a render 3-6 dB quieter in parts -- and says nothing; a test setup's
  mistake here, worth a warning there.

**Built: the inserts' own EQ** (ctui-daw, session 83): 225's
`0x1fd0-2` levels (hundredths of a dB, +-18), `0x1fd8-a` frequencies,
`0x1fe0-2` widths (defaults 5777 / 33145 / 55825, 17500) read, an EQ
Eight after the insert's slots when a level isn't 0: a low shelf, a
bell, a high shelf. The frequencies DawVert's law (`10 x 1600 ^
sqrt(raw / 65536)`: the defaults 90 Hz, 1.9 kHz, 9 kHz), the widths as
Parametric EQ 2's, the shelves' curves guessed -- the VM pins them
(notes/flp.md). flp_test: an insert's -18 dB high shelf. Its report
line: "the inserts' own EQ: EQ Eight (its widths and curves guessed)".

## The real plugins beside ours (session 86)

**Corrected in session 87** (below, "The real side, made right"):
Multipass never loaded in these renders (6 output buses, the helper
took 4: it passed its input through, silently), latencies a state moves
weren't compensated, and under wine Kilohearts' Convolver had no
impulse. Every figure here involving Multipass, a snare or a Convolver
is wrong -- project B's master is -22.1 dB, not -6.8; its Multipass alone
-15.0 dB, lag 0, not "-1.35 dB, +2.7, lag 652".

The idea: rather than whole songs against FL's exports (a few
saves apart, FL's own devices, Kontakt silent), pieces of a project
rebuilt through our bridge -- the real plugins and ours on the same
input, in the same engine.

**The bridge under wine** (session 86): Windows VST3s play in
ctui-daw itself. `CTUI_DAW_WINE=PREFIX` (here the winhost prefix,
~/.cache/ctui-daw/winhost: the 45 Kilohearts, Ozone 11 + Imagers,
Trash) adds its VST3 folder; a Windows bundle is scanned and hosted by
`ctui-daw-vst3.exe`, the plugin helper built with mingw, under wine. The
bridge's block is the same memfd; where Linux wakes on futexes, a byte
on a pipe each way (wine traps a Windows program's syscalls: a raw futex
gets STATUS_INVALID_PARAMETER), ~7 us a round trip. Wine's server, not
the program, opens a program's files, so the helper opens the DAW's own
descriptors as `Z:\proc\<the DAW's pid>\fd\N` (`/proc/self` only worked
in the probe because that run had started the wineserver itself).
bridge_test's cases pass on the suites' plugin built for Windows (49).
`CTUI_DAW_WINE_DISPLAY=:1` (a headless sway with Xwayland)
for iZotope. `ctui-daw import --keep-plugins FL.zip DIR` keeps the
Kilohearts and iZotope VST3s as themselves (OTT and the other VST2s in
VST3 clothes stay ours). Project B: the real render 53-60 s for 187 s
(Kilohearts ~1 s to load each), ours 20-26 s.

**The whole song, stem against stem** (project B, both exported as 32-bit
stems, a scratch script `stemcmp.py`): every
track without one of our replacements bit-identical (-350 dB), so the
whole setup is deterministic and a difference is ours. The master:
level +0.14 dB, residual -6.8 dB, bands within 0.6 dB -- nearly all of
it one send bus, the wet bass layer (-1.4 dB, 250-500 Hz -5 dB, its
residual as loud as itself). The FX bus (only an Ozone Imager 2 replaced) -27
dB, the dry vocal (kHs Distortion, Imager 2, kHs Limiter) -24, the whisper vocal
(Bitcrush, ...) -22.

**One device at a time** (`devbatch.py`): the real import with one
device swapped for ours (its automation lanes with it), every track
that doesn't feed its track emptied (clips, devices; where a return
feeds it, only clips: a return waits for every track), against the same
project with nothing swapped -- the track's stem and the master. On
the wet bass layer: both Dispersers -47 / -49 dB, kHs Limiter -50,
Ozone Imager 2 -138 (exact), **Multipass** -1.35 dB, residual +2.7 dB
(at a lag of 652: our rack ~14 ms off as well), 250-500 Hz -5.4 dB --
the one that's off: five bands, a phaser, reversers, an ensemble, and
FL's LFO routes inside it left out (the import says so, 4x).

The whole of project B (46 devices; each against its track's pruned all-real
render, its stem and the master; many of project B's tracks are silent in the
song itself -- consolidated, the audio elsewhere -- and say nothing):

| device (track) | master residual | stem residual / level |
|---|---|---|
| Multipass (the wet bass layer) | -6.0 dB | +2.7 dB / -1.35 dB, lag 652 |
| Ozone Imager 2 (the whisper vocal, the dry vocal, the FX bus) | -22 / -24 / -27 | the same |
| Ozone 11 Imager (the main bass bus) | -36 | -36 |
| kHs Limiter (the dry vocal) | -52 | -52 |
| Disperser (the wet bass layer) | -54 | -47 |

Not measurable yet: pre master (Ozone 11, kHs Limiter) and the second snare
return (Transient Shaper, Limiter) -- each pair the same figures (+2.9
/ +3.8 dB), because the real render there isn't the same twice: the
pruned all-real project rendered again differs by +2.9 dB (a shift in
time), iZotope's plugins on both chains (a latency reported late,
likely; the whole project's real render did repeat once, bit for bit).

**Found by it, fixed (ctui-daw): a send delayed its track.** The first
batch's baseline wasn't the full render: a group's output changed when
unrelated tracks were emptied. Bisected (the chain cut device by device,
the other tracks' devices kept one track at a time, the plan's
latencies printed per track): a track sending to a return already later
than itself was delayed in place to it -- its fader, its group and
every track mixed after it (each track sends to each return, at 0 too).
In project B every track after the late the snare ran 1623-1718 frames late and
the plan's latency was 3509; a group's rack modulators then met later
audio. Now the send's copy is delayed and the track keeps its own time
(plan_test: a send after a late one). Left: a rack's modulators and the
notes they hear aren't shifted by their input's lateness the way
automation is (a return's lateness hangs on every track's, by design)
-- a call still to make whether ours should be (FL hands every plugin the
same song position too).

## The real side, made right (session 87)

The batch over all eight projects (the VM's Ozone 12, Ozone 11
Equalizer and Vinyl installed into the winhost prefix first; RX 11
isn't on the VM) kept finding the reference itself wrong. Four fixes
in ctui-daw's plugin host (session 87), each a whole class of
plugins the earlier renders had wrong:

- **Multipass never loaded.** It has 6 output buses; the helper
  refused past 4, and a plugin that fails is played through. Now up
  to 64 buses (the DAW's 4, the rest deactivated with buffers of
  their own) and a load failure printed in `render` / `export`.
  Measured once loaded: its impulse (snap-ins off, bands flat) is our
  IIR LR4 crossover (DAW_RACK_BANDS) to -127 dB behind a pure
  784-frame delay, its latency -- not linear phase (a linear-phase
  split was built first from its magnitudes, and stays as a rack
  option). A banded split's own latency was also left out of the plan
  (fixed).
- **A latency the state moves.** The helper read a plugin's latency at
  activation, the state loaded after: Multipass (0 -> 784), Snap Heap
  (0 -> 1366), kHs Pitch Shifter (960 -> 1920) and Phase Plant (0 ->
  213) say the new figure at once with no restart asked for, so were
  never compensated; Ozone 11 (18544) and its Imager (1225) ask, and
  raced the render. Now read again before set_state's reply.
- **A latency said later.** Serum 2 asks for its restart from its run
  loop 0-2 ms after setState (7 or 14 frames): project A's bass layer
  rendered two ways, -3.1 dB apart. An offline load now gives the
  plugin 50 ms, its run loop served, before replying: four renders the
  same.
- **Under wine, no messages.** Kilohearts load a state's sample (the
  Convolver's impulse) from a message they post themselves once
  active; the helper's main thread never served its messages, so a
  click through the real Convolver came back a click (-67 dB after
  10 ms). Now the main thread is a message loop, the pipe read by a
  thread posting it the requests, as a Windows DAW's UI thread;
  vst3host settles 50 ms the same way (its Convolver measurements
  before were impulse-less too). Snap Heap and Multipass carry
  Convolvers as snap-ins.

Each has its test in bridge_test (Linux and wine), each failing
without its fix.

**Stem against stem, now** (32-bit stems, every track without one of
ours bit-identical as before):

| project | master level | master residual |
|---|---|---|
| project B | +0.06 dB | -22.1 dB (291: -6.8) |
| project E | +0.25 | -20.3 |
| project C | +0.07 | -18.2 |
| project F | +0.14 | -16.6 |
| project A | +0.23 | -13.6 |
| project D | +0.17 | -12.9 |
| project H | +0.10 | -6.1 |
| project G | +0.05 | -6.3 |

Project H's hihat (an open hihat sample), which looked
like ours 1247 frames late and -5 dB, is 3 frames and -0.8 dB; its
Convolver alone -5.2 dB, lag 0: the two peak at the same frame, within
2.5 dB a band, ours ~2 dB darker above 8 kHz (the tone knob's curve, a
guess until now: measurable). The snares' lags (project D 589 / 187,
project H 399) are -62 / -62 / -4 frames.

**A device at a time** (254 rows; each device swapped for ours in the
track's pruned all-real render; master residual):

| device (where) | residual |
|---|---|
| Snap Heap (the snares: project D, project H) | +1.5 / +2.7 dB (ours +1.0 / +3.7 dB louder; project H 146 frames off) |
| Multipass (the wet bass layer) | project B -15.0 (stem), project F -5.5, project A -3.3, project G -3.6 (lag -206) |
| kHs Transient Shaper, Distortion, Pitch Shifter on the snares | -3 .. -6 |
| Convolver (hihats) | project H -5.2, project D -0.6 (ours -6.2 dB: another setting) |
| Ozone 11 (pre master) | project G -6.3, project D -13.7, project A -13.7, the rest -20 .. -29 |
| kHs Pitch Shifter (project F [C] vocal, bass layer) | -7.6 / -8.0 (ours -1.9 / -1.5 dB) |
| kHs Ensemble, Dispersers (project F) | -8.7, -9 .. -10 |
| Ozone Imager 2 | -13.5 .. -29, mostly on the percussion bus |
| kHs Limiter, Stereo, Bitcrush, Reverb, Ozone 11 Imager | -21 .. -60 |

kHs Frequency Shifter rows near 0 dB with the same bands are its
oscillator's phase, not its sound. What's off now is ours: the Snap
Heaps (their Convolvers and Multipasses as snap-ins), Multipass's
snap-ins (daw.reverser -20..-22, the ensemble -19.8 against the real
ones inside it; its FL LFO routes, 12 in the corpus, left out), the
Convolver's tone, the Pitch Shifter's level, Ozone 11 on project G.

## Frozen tracks rebuilt (session 94)

Decided (after session 93): the consolidated tracks rebuilt from
scratch -- the bass and drum chains above all --, so FL's `[C] NAME`
render isn't what plays. Three parts: the gaps found, FL's Patcher
(project B's growl chain), NI's and the rest through the wine bridge.

**Playing them live** (ctui-daw `import --live`, `flp_live.c`): FL names
a render after its source's playlist track -- `KICK` ->
`KICK (consolidated).wav`, a second `_2`, a split `- Part_1` -- or its
pattern. A render (an unmuted audio clip of a sample so named) with
muted pattern items under it in time, on a track or of a pattern of that
name, is muted and they play. Time alone isn't enough: parts muted by
hand (project B's crash, its clock loop) lie under renders too.
The muted automation under them comes back when it moves only what came
back: their channels (project B's growl pitch / mod wheel on the growls' Serums,
project D's low bass's mod wheel: 316 clips) or inserts on their way that the
renders' aren't (project B's wet bass layer, a cowbell; not the main bass bus,
the [C] growls render's way). A render with nothing under it -- a copy
laid elsewhere, its MIDI gone -- plays as it was.

The freeze has a second half, found when Trash under wine changed
nothing: after consolidating, **the insert's effects go off** (FL's
insert switch, flag 0x4) -- project B's growl chain, growl post chain
and guitar (consolidated), project A's kick, kick post insert, snare,
second snare and growl chain, project D's wet bass layer: the render is
routed back through the same insert, and the effects would process it
twice. So an insert on a part's way back with its effects off has them
on again, unless a render still playing (one with nothing under it) goes
through it.

| project | renders muted / kept | MIDI items, automation clips back |
|---|---|---|
| project B | 146 / 46 | 93, 92 |
| project D | 27 / 21 | 137, 316 |
| project F | 31 / 14 | 136, 0 |
| project A | 17 / 5 | 52, 0 |
| project H | 1 / 6 | 2, 0 |
| project C, project E, project G | none | |

**The gaps** (ctui-daw `tools/frozen_census.py`: each track with muted
MIDI, its instrument and every placeholder on its way to the master,
racks and groups included), over the eight:

- **instruments**: Kontakt 8 (project D's strings / horns / violin arps x5,
  project F's strings / brass / stabs, project A's two), Phase Plant (project D,
  project A, project F), VST Speek (project D's vocal synth);
- **the bass chains**: the growl Patchers' Trash x2, SerumFX x2, Phasis,
  Flair (project B, project A, and project C as plain slots); project C's basses
  through Effector x2 and Ozone 11's Clarity / Master Rebalance /
  Stabilizer;
- **the drums**: the snares' LuxeVerb and kHs Resonator (project A,
  project H, project D, project F);
- **the rest**: LFOTool's non-duck uses (project A's melody x8, project F's),
  kHs Trance Gate (project F), Vocodex's sidechain (project H).

Phasis and Flair turn out to be **Native Instruments'** (the wrapper's
vendor), not Kilohearts': like Kontakt, Native Access first. SerumFX is
Xfer's Serum 1 FX, a VST2 (only `SerumFX_x64.dll` in the winhost prefix;
the bridge hosts VST3s); Serum 2 FX, native here, refuses its state in
every form tried (Serum 1's chunk raw, as an .fxp, as FL's record 53:
"its state wasn't taken"), so it can't stand in.

**Live against the exports** (envelope correlation with the best match;
the renders playing -> live, its best match):

| project | renders | live |
|---|---|---|
| project B | 0.959 (v47) | 0.900 (v23), octaves up to +5 dB |
| project A | 0.963 (v73) | 0.905 (v72) |
| project D | 0.975 (RC2) | 0.832 (v15), 10 % of the song quiet |
| project F | 0.908 (v3) | 0.868 (v2) |
| project H | 0.989 | 0.989 |

Down everywhere, as the gaps say: project D's quiet tenth is its rebuilt
Kontakt parts on a silent placeholder, project B's and project A's growls go
through four placeholders passing them raw.

With the inserts' effects back on (below): project B 0.941 (v34, +1.9 dB),
project A 0.907, the others as they were. Project B with Trash under wine
(the winhost prefix, display :1): 0.941 (v33, +2.7 dB), the render -18
dB from the native one (before the effects were found off: -40, the
growl chain stem bit-identical -- Trash was hosted but bypassed with
its insert). So `--live` stays a choice until the gaps close; the
default import plays FL's renders.

With SerumFX ours (vst-replace.md "SerumFX made ours"): project B live 0.943
(native and with Trash under wine alike), project A 0.906 -- SerumFX's
growl settings are gentle (5-14 % wet, two shelves); NI's Phasis /
Flair and Kontakt are what's left between the live parts and the
exports.

## Kilohearts' Convolver and Frequency Shifter, fitted (session 88)

Project H's snare Snap Heap (three lanes: a Convolver; a Convolver,
Frequency Shifter and Transient Shaper; a nested Snap Heap of
Multipasses) taken apart against the real one on the snare's own input
(scratch `shdis.py`: the container played as a clip through the real
plugin, its state.json edited, and through ours, its rack edited --
lanes muted, snap-ins off), then the two devices that were off measured
alone, one knob at a time, on clicks and tones (session 88):

- **The Convolver's tone** is a tilt, 4 dB an octave at +-100 % round
  700 Hz, flat under 25 Hz, minimum phase (zero phase -3 dB, minimum
  -27..-40), outside the feedback's loop (inside -7 dB) and not
  renormalised. Ours was two +-6 dB shelves at 1 kHz inside the loop,
  renormalised: at the snare's -63 % ours was ~9 dB too bright.
- **Its feedback** is H / (1 - g H z^-(predelay + 65)), g the knob over
  |H|'s peak: fitted to -97 dB on its own response. Ours had the
  predelay alone; at 90 % -4.9 dB -> -51.6.
- **Its fades**: the fade in a quarter sine, the fade out
  exp(-5.36 u^1.657) (1 - u)^0.069 (its two lengths the same curve,
  within 0.007), each made up for by the energy it takes, on its own --
  two together aren't (1.029 x 1.907 = 1.962 against 1.953 measured; one
  renormalisation would be 2.179).
- **Its loudness**: 3.5 dB under ours and quieter as it's stretched,
  size^-0.32 in amplitude from 60 % (the same at 25 and 50 %); the
  import sets our gain. A plain trim then matches to -52 dB. Left: a
  start trim (+1 dB), very short slices (+0.4..0.6), the anti-imaging of
  a stretched response (ours -58 dB, the plugin's -100).
- **The Frequency Shifter** drops what a shift down moves below 0 Hz
  (-52..-73 dB) where ours folded it back at full level: the shifted
  signal's positive frequencies kept now (a second Hilbert pair, -40..-51
  dB). Near 0 Hz a low cut, a 2nd-order Butterworth at 97.7 Hz less 5.25
  % of what it cut (-25 dB under 10 Hz, -4.4 at 80; within 0.53 dB). The
  snare's second lane (shift -769 Hz) was ours +23 dB; now +1.7, its
  residual the oscillator's start phase.
- **Snap Heap's mutes** (measured): a serial lane muted passes through, a
  parallel group all muted passes through, a muted lane in a group adds
  nothing. Ours silences; the import never mutes a lane, so nothing
  plays wrong yet.

The songs (stem against stem): project H -6.1 -> -7.7 dB (its snare
+3.8 dB -> 0.0, the second snare +4.7 dB at 424 frames -> +0.6 at 8, the hihat
-5.8 dB residual 0.1 -> level 0.0, -7.7), project D -12.9 -> -13.5 (the snare
2.9 -> 0.2 dB residual, its lag gone; the hihat -6.2 dB -> -0.3); the
other six unchanged (no Convolver or shifter heard). Left in the snare:
the nested Snap Heap's Multipasses (their mixes macro-driven, 0 dB
residual: the next to take apart).

## The nested Snap Heap: Multipass's dry, the 3-Band EQ, the knobs (session 89)

The snare Snap Heap's third lane is a Snap Heap of its own (an
all-in-one preset: seven lanes -- three parallel pairs and a serial last
-- two Multipasses in its second, eight macros on mixes, gains, a drive,
an EQ). Taken apart the same way (scratch `shdis.py` with specs muting,
emptying or cutting short lanes inside it), then what was off measured
through the plugins with vst3host (session 89):

- **A Multipass's dry is its crossover's sum.** The OTT Multipass
  (an OTT-like preset, mix 39 % from a macro) was ours +0.7 dB residual,
  its band differences alternating like a comb. At mix 0 the real one
  gives the same output whatever its lanes hold, and that output is
  the input through its crossovers (an allpass: notches where the
  parent's 51 % dry meets it) -- -100.5 dB against our split with its
  bands bypassed. Ours mixed the plain input. Built: a rack's dry
  through a copy of its chain's band split (`"dry": "bands"`), set on
  every Multipass: +0.7 -> -38.7 dB.
- **Kilohearts' 3-Band EQ is two shelves**, not a crossover as we had
  it (the header said "the same thing" as Ableton's EQ Three): RBJ
  shelves at Q 0.6 -- exactly, 0.0007 dB and 0.005 deg over four
  settings -- at its splits, the low's and the high's gains less the
  mid's, the mid a gain over everything. Little phase (-13 deg at its
  split, ours 178 deg), which is what cancelled against the dry. Built
  as daw.eq3's "shelves" shape: -98 .. -138 dB on the plugin's
  impulses.
- **Every Kilohearts knob range we map a macro or modulator through,
  measured** (vst3host's `sweep`: each plugin's own texts over 0..1).
  Off were Gain +-30 dB (ours +-36; the Drive macro's gain stage 0.9 dB
  low), Filter +-12 dB and 20 .. 20480 Hz, Delay time 10 ms .. 5 s,
  Reverb decay from 0.5 s, the 3-Band EQ +-16 dB; Dynamics,
  Distortion, Carve EQ, Phaser, Chorus, Ensemble, Reverser, Frequency
  Shifter, Transient Shaper, Pitch Shifter right. The macros' bipolar
  range mode was right (the EQ's gains, -32 dB against -19.5 for
  unipolar).
- **Snap Heap, two more quirks** (only in a dissection; the project
  mutes nothing): an all-muted parallel pair right after a pair whose
  last lane plays is silent -- otherwise it passes, a muted serial lane
  always does; and a snap-in switched off ("enabled": false) inside it
  still colours (a Multipass or the Stereo before it: not pinned down).
  Removing snap-ins is the clean way to neutralise a lane.

Lane by lane now: the nested Snap Heap's Multipass lane -0.5 -> -34.6
dB, its serial lane (drive, gain, EQ) -3.8 -> -32.0, the whole lane
+0.9 -> -28.3; the snare's Snap Heap -0.4 -> -21.3 (its two Convolver
lanes -20.9 now the larger part).

The songs, stem against stem, all eight re-imported (stemcmp8):
project H's snares +0.7 / -0.3 -> -3.5 / -4.0 dB (master -7.7 -> -7.9),
project D's 0.2 / -1.0 -> -2.3 / -3.6 (master -13.5 -> -14.6),
project G's wet bass layer -3.5 -> -15.3 (a Multipass under 100 %); the
other five unchanged. Why the snares stay at -3.5: **a kHs Pitch Shifter
decorrelates everything before it** -- its grains follow the timing and
bits of what reaches them, so any device swapped upstream (even a
Transient Shaper 0.01 dB off) reads -3.3 .. -4.3 dB in context. With the
Pitch Shifter bypassed on both sides the snare's devices read: the first
Transient Shaper -10.6 dB (+0.56 dB), the Snap Heap -15.7, the
Distortion -24.1, the second Transient Shaper -34.5. devbatch's figures
for a track with a Pitch Shifter after the device are that floor, not
the device.

**The Transient Shaper on audio, refitted** (later in session 89):
on the snare alone the first Transient Shaper's residual sat in the
tail, where 3-5 dB bumps fired onsets in ours and not in the plugin.
The model (sessions 74-75) was fitted on DC only, which never crosses
zero; bumps on tones show it: at 150 Hz the plugin hears +3 dB as
nothing and +4 as 0.7 dB, ours 1.2 and 2.7. The followers and the pump
refitted on DC steps, tones (60, 150, 400 Hz) and the snare's renders
together (scratch `tsim.py`, a Python twin of daw.transient to -105 dB):
the level falls in 0.44 ms (was 0.07), the slow follower 7.9 / 16.9 ms,
the pump 31.4 dB at the power 1.22. The device in context -10.6 -> -19.1
dB; elsewhere project D's kick -20.9 -> -23.1, project E's inserts 1.6-3.2 dB
closer, project G's snare -29.9 -> -34.0, project H's kick post insert the
one worse (-34.1 -> -32.3); the masters unchanged. On DC steps the same
or better but the attack + sustain + pump mix (0.72 -> 0.86 dB rms).

## The render's blocks on the song's grid (session 89)

Project G's two fill bass tracks, by far the worst tracks left
(+0.6 dB residual at the master's own level), play the same Serum 2,
the same state and the same notes on both sides -- and the real
project's render was the same twice. Bisected (the real project with
our tracks swapped in): **pre master** -- a track that never reaches
the fill bass, only the plan's latency. ctui-daw's render cut its first
block where the pre-roll ended, at the latency, so every boundary
after moved with it; Serum 2's sound moves with its blocks. Built
(session 89): every block goes in on the song's own grid
(1024 frames from its start), whatever the latency, a range's start or
what a caller reads at a time, the overhang carried. The fill bass
real against ours: bit-identical.

Both sides re-rendered (st_keep10 / st_ours10, stemcmp10): every Serum 2
track bit-identical now; **project G's master -6.3 -> -19.3 dB,
project A's -13.6 -> -23.0** (its basses -8.2 -> -33.1: the same thing),
project E -20.4 -> -21.4; the rest within 0.2. The masters: project H
-8.0, project D -14.8, project F -16.6, project C -18.2, project G
-19.3, project E -21.4, project B -22.1, project A -23.0. On top now:
project H's and project D's snares and the percussion bus (-2..-4.4 dB
at -10..-15 dB shares, behind a kHs Pitch Shifter), project A's chops
track (-18.5), project F's [C] vocal and Serum 2 #3 (-7.5, -8.7).

**The Pitch Shifter's blend** (later): the kHs Pitch Shifter on the
snares (-12 st, 16.9 %) was ours 1.4 dB under; its wet matched within
0.2 dB, its dry / wet is equal-power (at 50 % -0.4 dB where a straight
blend gives -3.6; the dry's share 0.67 / 0.960 fitted, cos 0.707 /
0.965). Built (daw.pitchshift): its level the plugin's to 0.0 dB;
project F's wet bass layer -1.39 -> +0.01 dB. It unmasked the snares'
remaining excess (project H's snare +0.10 -> +0.73 dB): the Snap Heap's
first Convolver lane, +0.7 dB flat -- a 0.16 % slice of "Metallic"
stretched to 238 %, where the Convolver's size law (fitted on whole
samples) runs 0.6 dB off, its fades and feedback on a 5 ms slice further
off at small sizes. Left: the Convolver's loudness and fades on very
short slices.

**The percussion bus' hihat: the Frequency Shifter's low cut** (later):
project H's percussion bus is its hihat, and the hihat its Frequency
Shifter (+20.6 Hz; every other device of the chain within -13..-23 dB in
context): ours 8.4 / 4.2 dB short at 31-125 Hz. The low cut session 88
fitted at a -769 Hz shift (97.7 Hz) turned out to go with the shift --
measured on noise from -100 to -3000 Hz, one curve over f / shift (-20 dB
at 2 %, -4 at 10 %, flat from 17 %) -- and to be none at all shifting up.
Built: the hihat's lows the plugin's (+1.8 / -0.2 dB). Its residual stays
(the percussion bus -4.1 dB): the shifted signal's phase follows the plugin's
Hilbert pair, 70-80 deg an octave from ours -- the masters unchanged, a
floor like the Pitch Shifter's grains until c-µdsp's Hilbert matches
Kilohearts' (not attempted).

**Projects F and A's tops** (later): project F's Serum 2 #3 is its Ensemble
(-8.7 dB, its level +0.04: the voices' random wander, session 77's floor)
and its [C] vocal its Pitch Shifter (-7.0, the grains) -- floors. Project A's
chops track (-18.5 dB, no devices at all) was a bug in ctui-daw's stems: a
track's stem is delayed to the master's latency and its fader went on
after that delay, so a volume move came early by however late the bus
after it is -- the real render's pre master 0.42 s late, the chops track's step
0.42 s early on the real side (ours on time). Fixed (session
89): any exported stem under a late group or bus had this.

(Found on the way, a harness slip: a symlinked project.json written through
during the test overwrote project G's import with the real one --
re-imported, its renders the batch's to the bit.)

## Where it stands (end of session 89)

Three measures per song: ours against the real plugins rendered in
ctui-daw (st_keep13 / st_ours13: the master's residual), the same with
the floor devices bypassed on both sides (Pitch Shifter, Ensemble,
Frequency Shifter: their grains, random wander and Hilbert phase never
line up sample by sample; 18 bypassed, 24 more inside real containers
left), and both against FL's own best-matching export (envelope
correlation, level):

| song | ours vs real | floors out | vs FL: ours | real-in-ctui-daw |
|---|---|---|---|---|
| project H | -7.9 dB | -17.2 | 0.989, -0.2 dB | 0.989, -0.1 |
| project D | -14.6 | -17.4 | 0.974, -1.6 | 0.976, -1.8 |
| project F | -16.3 | -22.5 | 0.910, -0.7 | 0.909, -0.9 |
| project C | -18.2 | -18.2 | 0.954, -3.5 | 0.960, -3.3 |
| project G | -19.3 | -19.3 | 0.915, +0.7 | 0.916, +0.7 |
| project E | -21.4 | -21.4 | 0.890, -1.1 | 0.896, -1.2 |
| project B | -22.1 | -22.2 | 0.956, -0.5 | 0.956, -0.6 |
| project A | -23.0 | -23.0 | 0.953, -1.9 | 0.952, -2.2 |

- **Ours is now as close to FL as the real plugins in ctui-daw are**: in
  every song the two correlate with FL's export alike (within 0.006) and
  their octave balances against it agree within ~1 dB. What separates
  them from FL is shared: FL's own devices, the master chain, which
  export version a file is (project C's best match is a pre-master version;
  project G's a 75 s cut), ctui-daw against FL -- not the replacements.
- Every Serum 2 track bit-identical across the eight; most tracks with
  only FL devices or kept plugins too.
- The masters' balance against the real-plugin render: within ~0.5 dB
  per octave, a common +0.5 dB at 250 Hz .. 1 kHz in six of eight (one
  cause, not found yet), project E 1.8 dB short at 8-16 kHz.
- Floors (inaudible as differences, large as residuals): the kHs Pitch
  Shifter's grains, the Ensemble's wander, the Frequency Shifter's
  Hilbert phase -- project H's master -7.9 dB is mostly these.
- Fixable, known: the Convolver on very short slices (+0.7 dB on the
  snare's Snap Heap), Multipass's snap-ins and LFO routes, Ozone 11 on
  project G, the +0.5 dB mids, project E's top.

Fixed this session on the way, beyond the devices: the render's blocks
on the song's grid (latency had moved every block: Serum 2's sound with
them), stems' fader moves early under a late bus, the Transient Shaper's
followers on audio, the Pitch Shifter's equal-power blend, the Frequency
Shifter's shift-dependent low cut, the 3-Band EQ's shelves, Multipass's
dry, Kilohearts' knob ranges.

Next by the numbers is listening: the residuals that are left are
floors or fractions of a dB, the comparison with FL's exports equal for
ours and the real plugins.

## Method and numbers (sessions 81-89)

**The method, as it ended up**:
1. *Two imports of each song*: `ours` (every plugin we replace replaced)
   and `keep` (`import --keep-plugins`: the Kilohearts and iZotope VST3s
   as themselves, under wine through ctui-daw's own bridge). Everything
   else -- FL's devices, samples, automation, Serum 2 -- the same code
   on both sides, so a difference is a replacement's (or, as it turned
   out, the harness's).
2. *Stem against stem* (`stemcmp.py`): every track's stem, level,
   residual (ours - real) at lag 0 and best, ten octave bands, the
   track's share of the master. "Audible" = share + residual.
3. *A device at a time in context* (`devbatch.py`, `mkpair.py`): the real
   project with one device swapped for ours, the tracks not feeding it
   emptied -- the device's error where it sits. A device after it that
   decorrelates (a granular Pitch Shifter) is bypassed on both sides.
4. *A container taken apart on its own input* (`shdis.py`): the track
   rendered up to the device, then that played through the real
   container (its state.json edited: lanes muted or emptied, snap-ins
   removed, knobs set) and through ours (its rack edited the same way).
5. *The plugin alone* (`vst3host` under wine: `params`, `sweep` -- each
   knob's own text over 0..1 --, `proc` -- impulses, tones, noise,
   bumps, DC steps through it): curves fitted (scipy), the fits checked
   on settings they weren't fitted on, and a Python twin of a device
   (`tsim.py`, daw.transient's to -105 dB) where a fit needs thousands of
   runs.
6. *Bisection* when two renders of the same thing differ (`bisect*.py`:
   the real project with our tracks swapped in, half at a time).
The scripts lived in a scratch folder with a venv (scipy and the like),
not in the repo.

**The numbers**: the corpus peaked at 935 GB on disk -- 16,931 audio
files, 1.0 TB as written (725 hours of 32-bit float stereo), 543 GB of
it dissections (project B's alone 519), 421 GB of stem renders; cleaned at the
end to 9.1 GB (the imports, the results, the last masters: every render
is deterministic now, any stem re-made from an import). The data SSD
wrote 5.1 TB and read 0.7 TB in the day of sessions 87-89 -- up to
~3,700 hours (150 days) of float audio rendered, besides /tmp's RAM
renders (11 GB at a time, cleared three times). Each full batch: 8
songs x ~50 tracks x 2 sides, 1.1 .. 8.8 GB a side a song, 3-9 min a
batch; 13 batches in sessions 86-89. 66 continuous knobs of 18
Kilohearts plugins swept; the Transient Shaper's refit ~1,000 simulated
renders of 3 probe sets; ctui-daw's suites 2644 assertions in 45.

**What turned up that was interesting**:
- *Serum 2 sounds different with different block boundaries* -- and our
  render's boundaries moved with the plan's latency, so another track's
  plugin changed Serum's sound. Blocks on the song's own grid: every
  Serum 2 track bit-identical across the eight songs.
- *A volume step 0.42 s early, only in stems, only under a late bus*: a
  stem's fader went on after its alignment delay. A real bug in every
  stem export, found by a track with no devices at all.
- *A granular Pitch Shifter after a device makes everything before it
  unmeasurable*: a 0.01 dB change upstream comes out -3.5 dB of residual.
- *Multipass at 0 % isn't dry*: its dry is the input through its own
  crossovers, whatever its bands hold.
- *Kilohearts' 3-Band EQ is RBJ shelves at Q 0.6* -- exactly (0.0007 dB,
  0.005 deg), not the crossover its name suggests.
- *The Transient Shaper was fitted on DC*: nothing there crosses zero,
  so 3-5 dB bumps on a tone were onsets to ours and nothing to it.
- *The Frequency Shifter's low cut scales with the shift* (0.127 x), none
  shifting up; the Pitch Shifter's blend is equal-power.
- *Snap Heap*: an all-muted parallel pair after a pair whose last lane
  plays is silent (otherwise it passes); a snap-in switched off inside
  it still colours.
- *Ours is as close to FL as the real plugins in ctui-daw are* -- what's
  left against FL's exports is ctui-daw against FL, not the replacements.
- A slip of the harness's, worth remembering: a project.json symlinked
  into a scratch dir and written through clobbered an import once
  (re-imported; the scripts now write through a temp file).

## What came across

Every project imports (0.5-2.6 s, 110 MB-1.4 GB while it does) and
renders. Of their devices 80-93 % ours; Serum 2 (native here) plays in
all, 12-50 instances; the rest placeholders, silent or passing audio:

| project | tracks | devices | ours | Serum 2 (FX) | placeholders (the heard-looking ones) |
|---|---|---|---|---|---|
| project G | 47 | 157 | 121 | 16 (1) | Kontakt 8 x2, Effector x3, Trash x2, SerumFX x2, Reaktor, Flair, Phasis, Ozone's Clarity / Rebalance / Stabilizer |
| project H | 52 | 413 | 378 | 12 (4) | Kontakt 8 x5, Vinyl x2, VST Speek x2, LuxeVerb, Vocodex, Phase Plant |
| project B | 68 | 307 | 268 | 8 (4) | Kontakt 8 x4, **Patcher x4**, Vocodex x3, Phase Plant x2, LuxeVerb, Dirt, Trash, RX 11 x2, Ozone 12, kHs Clipper / Bitcrush |
| project F | 55 | 356 | 324 | 10 (1) | kHs Bitcrush x4, Kontakt 8 x3, LuxeVerb x2, Melodyne x2, Trance Gate, Phase Plant, Vinyl, Ozone 12 |
| project E | 121 | 204 | 126 | 49 (1) | Kontakt 8 x7, Effector x4, Phase Plant x4, Fruity Convolver, Trance Gate, Compactor, Ozone's three |
| project D | 67 | 388 | 348 | 12 (5) | Kontakt 8 x5, LuxeVerb x3, Vocodex x2, Ozone 12 x2, VST Speek x2, MAutopan, Phase Plant, Vinyl, Melodyne |
| project C | 79 | 181 | 146 | 11 (1) | Effector x4, Trash x2, SerumFX x2, Fruity Convolver, Faturator, Flair, Phasis, Ozone's three |
| project A | 95 | 269 | 233 | 18 (2) | LFOTool x3, Vocodex x2, LuxeVerb x2, **Patcher x2**, Kontakt 8 x2, Phase Plant, kHs Clipper |

(MIDI Out, Edison, Tuner, Reaktor in disabled slots, kHs Resonator
(disabled) not counted as heard.) Kontakt 8 is in every project: its
instruments silent -- the biggest missing part by tracks.

**Against the references** (ours after the fix):

| project | reference | envelope corr | LUFS ours / ref | octaves 31 Hz..16 kHz, ours - ref (dB) |
|---|---|---|---|---|
| project H | v3 | 0.985 | -7.0 / -7.4 | -0.1 0.1 3.5 -1.7 -2.0 -3.2 -3.4 -0.8 4.7 5.1 |
| project C | FINAL_MASTER_2 | 0.964 | -9.1 / -10.2 | 0.1 -1.5 1.6 0.0 0.1 0.7 1.7 1.9 -0.0 6.6 |
| project D | RC | 0.959 | -9.8 / -8.9 | -1.2 1.5 6.5 1.1 0.4 0.3 0.2 -2.7 -3.7 -2.5 |
| project B | v47 | 0.950 | -8.9 / -8.2 | 0.2 0.8 1.5 -4.1 -0.9 0.1 -0.7 -1.8 -2.6 -2.3 |
| project A | v72 | 0.949 | -9.1 / -9.2 | -1.9 -0.2 -0.7 1.7 3.5 2.9 0.5 -0.3 1.2 5.7 |
| project G | v4 | 0.909 | -8.4 / -9.3 | -1.3 1.9 0.2 7.3 5.8 3.8 3.5 1.6 2.7 4.1 |
| project F | v1 | 0.879 | -9.3 / -9.0 | -0.9 -0.7 1.8 1.6 1.7 -0.3 -0.0 -2.9 -3.1 -2.0 |
| project E | v5 | 0.811 | -10.2 / -9.9 | -0.3 1.1 1.5 -0.6 -1.3 1.8 1.3 0.4 -1.4 5.0 |

The arrangement is there in all (lined up at 0 s; no stretch where
ours goes 20 dB quiet: 0-2 % of the loud frames), the loudness within
~1 LU; the balance within a few dB an octave, two things systematic:
the top octave (8-16 kHz) **+4 to +6.6 dB** in five of eight, and true
peaks over 0 dBTP in ours (+1.6..+4.2; the references +0.4..+1.8) --
the master chain's last stage (Ozone's Maximizer ours: its intersample
prevention left out) and something bright in common, both to look at.
The project versions are close, not the same (the exports are a few
saves apart): differences in arrangement and mix are partly theirs.

## Performance

| project | audio s | render s (8 thr) | CPU % | 1 thr % core | 8 thr % core | blocks med / p99 / max, 1 thr (µs) | max, 8 thr | ops / tasks / widest | paper on 8 | engine RSS MB | tree peak MB (procs) |
|---|---|---|---|---|---|---|---|---|---|---|---|
| project G | 104 | 24.6 | 283 | 22.6 % | 22.9 % | 1067 / 2171 / 2861 | 4078 | 435 / 309 / 81 | 2.89x | 318 | 4848 (18) |
| project H | 78 | 18.7 | 332 | 23.8 % | 21.9 % | 1209 / 2083 / 2898 | 4485 | 675 / 517 / 87 | 3.15x | 521 | 4114 (15) |
| project B | 187 | 18.1 | 411 | 19.6 % | 9.8 % | 971 / 2284 / 2611 | 3506 | 988 / 750 / 108 | 2.51x | 685 | 3653 (12) |
| project F | 156 | 36.3 | 263 | 26.4 % | 23.2 % | 1478 / 2721 / 4233 | 4965 | 802 / 603 / 90 | 2.08x | 848 | 3857 (12) |
| project E | 190 | 33.1 | 392 | 16.1 % | 15.1 % | 847 / 1360 / 3530 | 4509 | 766 / 606 / 231 | 4.89x | 2056 | 15943 (51) |
| project D | 159 | 61.9 | 389 | 39.1 % | 39.2 % | 2140 / 3364 / 5243 | 5787 | 774 / 613 / 117 | 3.75x | 977 | 5074 (15) |
| project C | 196 | 45.8 | 328 | 29.5 % | 21.9 % | 1597 / 2301 / 3347 | 4248 | 612 / 472 / 144 | 3.39x | 1410 | 5000 (13) |
| project A | 142 | 72.8 | 290 | 51.3 % | 52.0 % | 3033 / 4541 / 6944 | 6801 | 653 / 532 / 171 | 2.80x | 751 | 6815 (21) |

- **Realtime**: every project renders 2-10x faster than it plays
  (10-51 % of its duration). Live at a 256-frame quantum (5.33 ms) the
  load is 16-52 % of a core and the blocks' p99 1.4-4.5 ms: all but
  two fit; **project A** goes over (its worst blocks 6.9 ms: xruns at
  256, fine at 512) and **project D** grazes it (5.2-5.8 ms). The
  live engine (null driver) starts on 8 threads and adapts: project G
  dropped to 1 after 10 s (its load ~4 %, the cycles' median 228 µs,
  p99 2.3 ms, p99.9 7.3 ms and max 15.7 ms over the deadline -- the
  null driver counted no xruns: it doesn't).
- **CPU**: a render uses 2.6-4.1 cores whatever the pool: the plugins'
  helpers are processes of their own, and a plugin's round trip is
  parked, not waited out (daw-threads.md p4), so even one engine
  thread keeps every Serum busy at once (1 thread: 138-344 % CPU).
- **The plan, threads -- where and why**: 435-988 ops a block in 309-750
  tasks, the widest level 81-231 ops side by side. **Where the time goes
  is Serum 2**: 56-88 % of the render in six projects (project B 33 %,
  where our own devices dominate: its snare track alone 83 devices).
  **The critical path is one instance**: a single heavy patch on one
  track -- project A's string layer 74 % of its path, project D's and
  project H's saw stack 69 / 78 %, project F's Wurlitzer 62 %,
  project G's fill bass 32 % (project C: three bass layers). So the
  pool's 8 threads barely matter where Serum dominates (1 vs 8 threads:
  22.6 / 22.9 %, 39.1 / 39.2, 51.3 / 52.0) and do where ours does
  (project B 19.6 -> 9.8 %, project C 29.5 -> 21.9). The worst block
  grows on 8 threads (2.9 -> 4.1 ms in project G: the pool's hand-offs
  on top of the plugin's). The paper (`--graph`) puts the plan at
  2.1-4.9x on 8; read with care: the PROFILE build times every op and so
  waits each plugin out (its one-thread run 2.4x the plain one's), the
  ratios a synchronous plan's.
- **Memory**: the engine 318 MB-2.1 GB (its samples read whole); the
  whole tree 3.7-15.9 GB -- **each plugin instance a process of ~280
  MB** (project E: 49 Serum 2, 51 processes, 15.9 GB). The import
  itself up to 1.4 GB.

## What it says to do next

1. **Kontakt 8**: done as far as the freezes go (above: FL's mute bit);
   live Kontakt is left only in project G (26 items), still silent.
2. **Serum 2's cost**: one process per instance (280 MB each) and its
   heaviest patch the critical path. Several instances in one helper
   (shared plugin code, the same Serum) would cut the memory; a
   too-heavy instance could be frozen (render once, play the audio) --
   ctui-daw has freeze.
3. **The master's automation** (no lanes on the master): project B's master
   moves; ours holds the start value.
4. **The top end and the peaks**: done (above, sessions 83-84) -- kHs
   Distortion's oversampling and filters, FL's mixer EQ built; the peaks
   within ~0.5 dB but two (project A's top, project G's FL Limiter in
   compressor mode: the VM). Left: the four projects darker at 5-12 kHz
   (project D, project F, project G, project B: -2..-5 dB; their silent
   placeholders likely), project H's Ozone Side -> Maximizer. kHs
   Bitcrush: built (above, "Kilohearts' Bitcrush") -- and not the cause:
   project F and project B render the same with it (their active ones
   mixed low or off).
5. **Patcher**: built (session 94, "Frozen tracks rebuilt" above);
   then LuxeVerb (when FL can render), Phase Plant, Vocodex's
   sidechain, Ozone 12.
6. **Against the real plugins** (above, sessions 87-89): the
   Convolver and Frequency Shifter fitted, the nested Snap Heap done
   (Multipass's dry, the 3-Band EQ's shelves, the knob ranges). Left:
   project H's and project D's snares (the Convolver on very short
   slices, +0.7 dB), the shifters' phase (the Frequency Shifter's
   Hilbert pair, the Pitch Shifter's correlated grains: residual floors
   on the percussion bus and the snares),
   project A's chops track, project F's [C] vocal and Serum 2 #3, the snare's
   two Convolver lanes (-20.9),
   Multipass's snap-ins and LFO routes, the Pitch Shifter's level,
   Ozone 11 on project G; devbatch to bypass a Pitch Shifter after the
   device on both sides.
7. The live engine's spikes: p99.9 and max over the quantum on a light
   project (plugin loads in the first seconds?) -- and the null driver
   counting its overruns.

## Growls live, measured (session 96)

Project B's growls `--live` against the default import (FL's renders) with the
bridge on (Phasis, Flair, Dirt, Trash as themselves), the stems compared
bar by bar at the point both carry the growls ([C] growls' group):
level, octave balance 31 Hz .. 16 kHz, 10 ms envelope correlation
(a scratch cmp.py).

| step | low end (62-125 Hz) | 0.5-1 kHz | 1-2 kHz | buildup bars 17-31 |
|---|---|---|---|---|
| before | +9..13 dB | -4 | +5 | none (-12 dB flat; FL -71 -> -12) |
| render fades kept | same | same | same | -36 -> -12 |
| parts through the render's insert | ~0 | -2 | +4 | -36 -> -12 |

- **The fade**: the render clip at bar 17 fades in over its 15 bars
  (25.7 s); muted, it took the fade with it. Put before the growl chain
  it did nothing (the distortion flattens it: the parts' stem rose -45 ->
  -14 dB, the chain's output -23 -> -14), so it goes where the parts meet
  the render's way, after the chain.
- **The render's insert**: the renders play on [C] growls, an insert with
  an EQ Eight and a multiband on -- processing added after the growls
  were rendered; the live parts went the growl chain > the growl post chain >
  the main bass bus, round it. Where FL took a render is where its chain's
  effects went off (the inserts `--live` turns on again): the last of
  those now routes into the render's insert. A first rule (any insert
  on the parts' way into the render's way) moved the whole bass bus
  under the guitar's render: too wide.
- **Not ours**: `--keep-plugins` (Kilohearts' and iZotope's VST3s as
  themselves) left every number where it was.
- **Open**: FL's render itself rises -47 -> -8 dB over bars 17-31
  (inside the chain); ours comes out of it flat. The automation there: a
  bass high-pass frequency on the growl chain's EQ (FL's band 4, a band
  pass at 2 kHz here, its lane 465 -> 20 Hz -- quieter as it goes, the
  wrong way), and two mod wheel lanes on the same Serum parameters.
  Rhythm: the bars' envelope correlation stays 0.0-0.6 (gates / LFOs not
  lined up).
