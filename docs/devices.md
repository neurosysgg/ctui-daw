# Devices

Every device that comes with ctui-daw. Devices sit in chains: a track's, the
master's, or a rack's. MIDI effects go ahead of the instrument, audio effects
after it. A VST3 plugin is a device too (see [plugins.md](plugins.md)).

The prose is written by hand. The parameter tables are generated from the
device table in the code by `tools/gen_devices.py`, so ranges and defaults are
the program's own.

How to read a table:

- **ID** is the parameter's number. It never changes between versions, and it
  is what projects and presets store (see [formats.md](formats.md)). A row that
  stands for several parameters gives the first and last id and the step:
  `3 .. 38 (+5)`.
- **Parameter** is the name as the code has it; a knob on the panel may show a
  shorter one. `N`, `OP` or `BAND` stand for a number, an operator or a band in
  a row that repeats.
- **Range** is the plain value: a list of choices, or `min .. max` with its
  unit. `(log)` means the knob's travel is geometric. `(whole)` means whole
  numbers.
- **Default** is what a new device starts with. Where the repeats differ, each
  one's default is listed.
- **Automated** says whether automation lanes, macros and modulators may move
  it. `no, rebuilds` means a new value makes a new instance of the device when
  the drag ends, so it can't be automated.

Every knob that would click glides. The same project renders the same bits at
any block size, on every build.

## Instruments

An instrument takes notes and writes audio. Add one from `[+]` on an empty
track, or `a`. **Sampler** isn't in that list: it comes from the browser, by
loading a sample, an SFZ or a folder. Select a Sampler and the next sample or SFZ
replaces its own.

### daw.synth: Synth

A subtractive synth with two oscillators, the first of which can be frequency
modulated by a sine at a ratio of its pitch. They go through a zero-delay-
feedback filter (low, band, high, notch) with an envelope and key tracking,
then an amp envelope. A second envelope and two LFOs (free or synced to the
tempo, with a drawn shape as an option) reach nearly any knob through a
sixteen-row modulation matrix; drag a source from the panel onto a knob to make
a row. Up to 16 voices, or one (mono or legato) with glide. The mod wheel,
channel pressure and pitch bend come from MIDI. A note's own expressions (MPE,
saved with its clip) reach only its voice: its pitch curve bends it on top of the
channel's bend, and its pressure and timbre are the matrix's `note press` and
`timbre` sources.

<!-- params daw.synth -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Osc 1 | 1 | osc1 wave | sine, square, saw, triangle, noise | saw | yes |
| Osc 1 | 2 | osc1 level | 0 .. 1 | 0.8 | yes |
| Osc 2 | 3 | osc2 wave | sine, square, saw, triangle, noise | square | yes |
| Osc 2 | 4 | osc2 level | 0 .. 1 | 0 | yes |
| Osc 2 | 5 | osc2 coarse | -24 .. 24 st (whole) | 0 st | yes |
| Osc 2 | 6 | osc2 fine | -50 .. 50 ct | 0 ct | yes |
| FM | 7 | fm amount | 0 .. 1 | 0 | yes |
| FM | 8 | fm ratio | 0.5, 1, 2, 3, 4, 5, 6, 7, 8 | 1 | yes |
| Filter | 9 | cutoff | 20 .. 20000 Hz (log) | 2000 Hz | yes |
| Filter | 10 | res | 0 .. 1 | 0.2 | yes |
| Filter | 11 | filter mode | low, band, high, notch | low | yes |
| Filter | 12 | filter env | -1 .. 1 | 0.3 | yes |
| Filter | 13 | filter key | 0 .. 1 | 0.5 | yes |
| Amp | 14 | attack | 0.5 .. 10000 ms (log) | 2 ms | yes |
| Amp | 15 | decay | 1 .. 10000 ms (log) | 300 ms | yes |
| Amp | 16 | sustain | 0 .. 1 | 0.7 | yes |
| Amp | 17 | release | 1 .. 10000 ms (log) | 200 ms | yes |
| Amp | 18 | velocity | 0 .. 1 | 0.5 | yes |
| Env 2 | 19 | env2 attack | 0.5 .. 10000 ms (log) | 5 ms | yes |
| Env 2 | 20 | env2 decay | 1 .. 10000 ms (log) | 400 ms | yes |
| Env 2 | 21 | env2 sustain | 0 .. 1 | 0 | yes |
| Env 2 | 22 | env2 release | 1 .. 10000 ms (log) | 300 ms | yes |
| LFO 1, LFO 2 | 23 .. 28 (+5) | lfoN shape | sine, triangle, saw up, saw dn, square, random, custom | sine, triangle | yes |
| LFO 1, LFO 2 | 24 .. 29 (+5) | lfoN rate | 0.05 .. 40 Hz (log) | 4 Hz, 0.5 Hz | yes |
| LFO 1, LFO 2 | 25 .. 30 (+5) | lfoN sync | off, on | off | yes |
| LFO 1, LFO 2 | 26 .. 31 (+5) | lfoN div | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/4, 1 bar | yes |
| LFO 1, LFO 2 | 27 .. 32 (+5) | lfoN retrig | off, on | off | yes |
| Matrix | 33, 36, 39, 42, 53, 56, 59, 62, 65, 68, 71, 74, 77, 80, 83, 86 | modN src | off, lfo 1, lfo 2, env 2, vel, key, wheel, pressure, note press, timbre | lfo 1, wheel, off, off, off, off, off, off, off, off, off, off, off, off, off, off | yes |
| Matrix | 34, 37, 40, 43, 54, 57, 60, 63, 66, 69, 72, 75, 78, 81, 84, 87 | modN dst | pitch, pitch 2, fm, cutoff, res, amp, level 1, level 2, fine 2, filt env, filt key, attack, decay, sustain, release, vel sens, env2 att, env2 dec, env2 sus, env2 rel, lfo1 rate, lfo2 rate, glide, volume, amt 1, amt 2, amt 3, amt 4, amt 5, amt 6, amt 7, amt 8, amt 9, amt 10, amt 11, amt 12, amt 13, amt 14, amt 15, amt 16 | pitch, cutoff, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch, pitch | yes |
| Matrix | 35, 38, 41, 44, 55, 58, 61, 64, 67, 70, 73, 76, 79, 82, 85, 88 | modN amount | -1 .. 1 | 0 | yes |
| Voice | 45 | mode | poly, mono, legato | poly | yes |
| Voice | 46 | voices | 1 .. 16 (whole) | 8 | yes |
| Voice | 47 | glide | 0 .. 2000 ms | 0 ms | yes |
| Voice | 48 | bend range | 0 .. 24 st (whole) | 2 st | yes |
| Voice | 49 | volume | -48 .. 6 dB | -12 dB | yes |

Not on the panel, and not saved: mod wheel, pressure, pitch bend. 194 more hold drawn points or partials, set in an editor.
<!-- /params -->

### daw.fm: FM

A four-operator FM synth with eleven algorithms. Each operator is a sine, a
band-limited saw or square of 3 to 64 harmonics, a digital saw or square, a
triangle, a 4-bit or 8-bit sine, noise, or a user wave of 64 drawn partials. It
runs at a ratio of the note or at a fixed frequency, with its level scaled by
velocity and key, its own feedback and its own envelope (levels, slopes, loop,
beat, sync, trigger). Over the voices: a filter with its own envelope, a pitch
envelope, a per-voice LFO and an eight-row modulation matrix. Up to 16 voices or
one (mono or legato), with glide; spread plays each note twice, detuned, left
and right. A click on its pictures, or `e`, opens its view: the algorithm, the
envelopes and the partials. Factory presets are in `presets/daw.fm/`.
A note's own expressions (MPE, saved with its clip) reach only its voice: its
pitch curve bends it, its pressure raises its level up to 6 dB and its timbre raises the filter's cutoff up to two octaves.

<!-- params daw.fm -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Voice | 1 | algorithm | 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 | 1 | yes |
| Voice | 2 | mode | poly, mono, legato | poly | yes |
| Voice | 3 | voices | 1 .. 16 (whole) | 8 | yes |
| Voice | 4 | glide | 0 .. 2000 ms | 0 ms | yes |
| Voice | 5 | spread | 0 .. 100 % | 0 % | yes |
| Voice | 6 | transpose | -48 .. 48 st (whole) | 0 st | yes |
| Voice | 7 | time | -100 .. 100 % | 0 % | yes |
| Voice | 8 | bend range | 0 .. 24 st (whole) | 2 st | yes |
| Voice | 9 | volume | -48 .. 6 dB | -12 dB | yes |
| A .. D | 100 .. 220 (+40) | OP wave | sine, sine 4bit, sine 8bit, saw D, saw 3, saw 4, saw 6, saw 8, saw 16, saw 32, saw 64, square D, sqr 3, sqr 4, sqr 6, sqr 8, sqr 16, sqr 32, sqr 64, triangle, noise, user | sine | yes |
| A .. D | 101 .. 221 (+40) | OP coarse | 0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48 | 1 | yes |
| A .. D | 102 .. 222 (+40) | OP fine | 0 .. 1000 | 0 | yes |
| A .. D | 103 .. 223 (+40) | OP fixed | off, on | off | yes |
| A .. D | 104 .. 224 (+40) | OP freq | 1 .. 20000 Hz (log) | 1000 Hz | yes |
| A .. D | 105 .. 225 (+40) | OP level | -60 .. 0 dB | 0 dB, -60 dB, -60 dB, -60 dB | yes |
| A .. D | 106 .. 226 (+40) | OP feedback | 0 .. 100 % | 0 % | yes |
| A .. D | 107 .. 227 (+40) | OP vel | -100 .. 100 % | 0 % | yes |
| A .. D | 108 .. 228 (+40) | OP key | -100 .. 100 % | 0 % | yes |
| A .. D | 109 .. 229 (+40) | OP phase | 0 .. 360 ° | 0 ° | yes |
| A .. D | 110 .. 230 (+40) | OP retrig | off, on | on | yes |
| A env .. D env | 111 .. 231 (+40) | OP attack | 0.1 .. 20000 ms (log) | 0.1 ms | yes |
| A env .. D env | 112 .. 232 (+40) | OP decay | 1 .. 20000 ms (log) | 600 ms | yes |
| A env .. D env | 113 .. 233 (+40) | OP release | 1 .. 20000 ms (log) | 50 ms | yes |
| A env .. D env | 114 .. 234 (+40) | OP initial | 0 .. 100 % | 0 % | yes |
| A env .. D env | 115 .. 235 (+40) | OP peak | 0 .. 100 % | 100 % | yes |
| A env .. D env | 116 .. 236 (+40) | OP sustain | 0 .. 100 % | 100 % | yes |
| A env .. D env | 117 .. 237 (+40) | OP attack slope | -1 .. 1 | 0 | yes |
| A env .. D env | 118 .. 238 (+40) | OP decay slope | -1 .. 1 | 0 | yes |
| A env .. D env | 119 .. 239 (+40) | OP release slope | -1 .. 1 | 0 | yes |
| A env .. D env | 120 .. 240 (+40) | OP loop | none, loop, beat, sync, trigger | none | yes |
| A env .. D env | 121 .. 241 (+40) | OP loop time | 1 .. 20000 ms (log) | 100 ms | yes |
| A env .. D env | 122 .. 242 (+40) | OP repeat | 1/32, 1/16T, 1/16, 1/8T, 1/8, 1/4T, 1/4, 1/2, 1 bar, 2 bars, 4 bars | 1/4 | yes |
| Filter | 600 | filter | off, on | off | yes |
| Filter | 601 | filter mode | low, band, high, notch | low | yes |
| Filter | 602 | cutoff | 20 .. 20000 Hz (log) | 2000 Hz | yes |
| Filter | 603 | res | 0 .. 1 | 0.2 | yes |
| Filter | 604 | filter env | -72 .. 72 st | 0 st | yes |
| Filter | 605 | filter key | 0 .. 1 | 0.5 | yes |
| Filter | 606 | filter vel | 0 .. 48 st | 0 st | yes |
| F env | 620 | fenv attack | 0.1 .. 20000 ms (log) | 0.1 ms | yes |
| F env | 621 | fenv decay | 1 .. 20000 ms (log) | 600 ms | yes |
| F env | 622 | fenv sustain | 0 .. 100 % | 0 % | yes |
| F env | 623 | fenv release | 1 .. 20000 ms (log) | 50 ms | yes |
| F env | 624 | fenv initial | 0 .. 100 % | 0 % | yes |
| F env | 625 | fenv peak | 0 .. 100 % | 100 % | yes |
| F env | 626 | fenv end | 0 .. 100 % | 0 % | yes |
| F env | 627 | fenv attack slope | -1 .. 1 | 0 | yes |
| F env | 628 | fenv decay slope | -1 .. 1 | 0 | yes |
| F env | 629 | fenv release slope | -1 .. 1 | 0 | yes |
| F env | 630 | fenv loop | none, loop, beat, sync, trigger | none | yes |
| F env | 631 | fenv loop time | 1 .. 20000 ms (log) | 100 ms | yes |
| F env | 632 | fenv repeat | 1/32, 1/16T, 1/16, 1/8T, 1/8, 1/4T, 1/4, 1/2, 1 bar, 2 bars, 4 bars | 1/4 | yes |
| P env | 640 | penv attack | 0.1 .. 20000 ms (log) | 0.1 ms | yes |
| P env | 641 | penv decay | 1 .. 20000 ms (log) | 600 ms | yes |
| P env | 642 | penv sustain | -100 .. 100 % | 0 % | yes |
| P env | 643 | penv release | 1 .. 20000 ms (log) | 50 ms | yes |
| P env | 644 | penv initial | -100 .. 100 % | 0 % | yes |
| P env | 645 | penv peak | -100 .. 100 % | 100 % | yes |
| P env | 646 | penv end | -100 .. 100 % | 0 % | yes |
| P env | 647 | penv attack slope | -1 .. 1 | 0 | yes |
| P env | 648 | penv decay slope | -1 .. 1 | 0 | yes |
| P env | 649 | penv release slope | -1 .. 1 | 0 | yes |
| P env | 650 | penv loop | none, loop, beat, sync, trigger | none | yes |
| P env | 651 | penv loop time | 1 .. 20000 ms (log) | 100 ms | yes |
| P env | 652 | penv repeat | 1/32, 1/16T, 1/16, 1/8T, 1/8, 1/4T, 1/4, 1/2, 1 bar, 2 bars, 4 bars | 1/4 | yes |
| P env | 660 | penv amount | -48 .. 48 st | 0 st | yes |
| P env | 661 | penv a | off, on | on | yes |
| P env | 662 | penv b | off, on | on | yes |
| P env | 663 | penv c | off, on | on | yes |
| P env | 664 | penv d | off, on | on | yes |
| LFO | 670 | lfo shape | sine, triangle, saw up, saw dn, square, random | sine | yes |
| LFO | 671 | lfo rate | 0.05 .. 40 Hz (log) | 4 Hz | yes |
| LFO | 672 | lfo sync | off, on | off | yes |
| LFO | 673 | lfo div | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/4 | yes |
| LFO | 674 | lfo retrig | off, on | on | yes |
| Matrix | 680 .. 701 (+3) | modN src | off, lfo, f env, p env, vel, key, wheel, pressure | off | yes |
| Matrix | 681 .. 702 (+3) | modN dst | pitch, A level, B level, C level, D level, A fdbk, B fdbk, C fdbk, D fdbk, cutoff, res, filt env, p env, lfo rate, volume, amt 1, amt 2, amt 3, amt 4, amt 5, amt 6, amt 7, amt 8 | pitch | yes |
| Matrix | 682 .. 703 (+3) | modN amount | -1 .. 1 | 0 | yes |

Not on the panel, and not saved: mod wheel, pressure, pitch bend. 256 more hold drawn points or partials, set in an editor.
<!-- /params -->

### daw.sampler: Sampler

A multi-sample player over a keymap: key and velocity ranges, roots, tuning,
volume and pan per region, loops (continuous, sustain, one-shot), round robins,
random layers, release triggers and choke groups. Up to 64 voices through a
cubic resampler, a filter and an amp envelope. Its Sample section works live and
leaves the file alone: reverse, invert, swap sides, mono, normalize, and fades
at either end. A long sample streams from disk past its head, so a streamed
sample reverses and normalizes over its head only. A note's own expressions (MPE, saved with its clip) reach only its voice: its
pitch curve bends it, its pressure raises its level up to 6 dB and its timbre raises the
filter's cutoff up to two octaves (release-triggered regions don't follow them).

<!-- params daw.sampler -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Pitch | 1 | transpose | -48 .. 48 st (whole) | 0 st | yes |
| Pitch | 2 | fine | -100 .. 100 ct | 0 ct | yes |
| Pitch | 3 | bend range | 0 .. 24 st (whole) | 2 st | yes |
| Amp | 4 | attack | 0.5 .. 10000 ms (log) | 0.5 ms | yes |
| Amp | 5 | decay | 1 .. 30000 ms (log) | 1000 ms | yes |
| Amp | 6 | sustain | 0 .. 1 | 1 | yes |
| Amp | 7 | release | 1 .. 10000 ms (log) | 60 ms | yes |
| Amp | 8 | velocity | 0 .. 1 | 1 | yes |
| Amp | 9 | volume | -48 .. 12 dB | 0 dB | yes |
| Filter | 10 | filter mode | off, low, band, high | off | yes |
| Filter | 11 | cutoff | 20 .. 20000 Hz (log) | 20000 Hz | yes |
| Filter | 12 | res | 0 .. 1 | 0.1 | yes |
| Voice | 13 | voices | 1 .. 64 (whole) | 32 | yes |
| Sample | 15 | reverse | off, on | off | yes |
| Sample | 16 | invert | off, on | off | yes |
| Sample | 17 | swap sides | off, on | off | yes |
| Sample | 18 | mono | off, on | off | yes |
| Sample | 19 | normalize | off, on | off | yes |
| Sample | 20 | fade in | 0 .. 2000 ms | 0 ms | yes |
| Sample | 21 | fade out | 0 .. 2000 ms | 0 ms | yes |

Not on the panel, and not saved: pitch bend.
<!-- /params -->

### daw.granular: Granular

A granular instrument over one sample read whole. Each of up to 16 voices is a
cloud of up to 64 grains, started around a position that scan moves through the
sample (1 is the sample's own speed, 0 frozen, negative backwards). Grains are
timed by a rate in Hz, by the note's frequency (the train is the pitch, what the
grains read is the formants) or by a division of the tempo. Pitch, pan and level
can be sprayed. A grain's level follows its overlap, so density moves the
texture and not the loudness. A filter and amp envelope follow; a second
envelope and two LFOs reach the sound through an eight-row matrix. To give it a
sample, select it (a click) and press Enter on a file in the browser. A note's own expressions (MPE, saved with its clip) reach only its voice: its
pitch curve bends it, its pressure raises its level up to 6 dB and its timbre raises
the filter's cutoff up to two octaves.

<!-- params daw.granular -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Source | 1 | position | 0 .. 100 % | 0 % | yes |
| Source | 2 | scan | -4 .. 4 x | 1 x | yes |
| Source | 3 | spray | 0 .. 100 % | 2 % | yes |
| Source | 4 | direction | forward, reverse, random | forward | yes |
| Grain | 5 | timing | rate, note, beat | rate | yes |
| Grain | 6 | density | 0.5 .. 2000 Hz (log) | 30 Hz | yes |
| Grain | 7 | division | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/8 | yes |
| Grain | 8 | jitter | 0 .. 1 | 0 | yes |
| Grain | 9 | length | 1 .. 2000 ms (log) | 80 ms | yes |
| Grain | 10 | window | hann, triangle, tukey, perc, swell | hann | yes |
| Pitch | 11 | transpose | -48 .. 48 st (whole) | 0 st | yes |
| Pitch | 12 | fine | -100 .. 100 ct | 0 ct | yes |
| Pitch | 13 | root | 0 .. 127 (whole) | 60 | yes |
| Pitch | 14 | key track | off, on | on | yes |
| Pitch | 15 | bend range | 0 .. 24 st (whole) | 2 st | yes |
| Spray | 16 | pitch spray | 0 .. 24 st | 0 st | yes |
| Spray | 17 | pitch snap | free, semi, octave | free | yes |
| Spray | 18 | pan spray | 0 .. 1 | 0.3 | yes |
| Spray | 19 | level spray | 0 .. 1 | 0 | yes |
| Amp | 20 | attack | 0.5 .. 10000 ms (log) | 20 ms | yes |
| Amp | 21 | decay | 1 .. 30000 ms (log) | 1000 ms | yes |
| Amp | 22 | sustain | 0 .. 1 | 1 | yes |
| Amp | 23 | release | 1 .. 10000 ms (log) | 300 ms | yes |
| Amp | 24 | velocity | 0 .. 1 | 1 | yes |
| Amp | 25 | volume | -48 .. 12 dB | 0 dB | yes |
| Filter | 26 | filter mode | off, low, band, high | off | yes |
| Filter | 27 | cutoff | 20 .. 20000 Hz (log) | 20000 Hz | yes |
| Filter | 28 | res | 0 .. 1 | 0.1 | yes |
| Env 2 | 29 | env2 attack | 0.5 .. 10000 ms (log) | 10 ms | yes |
| Env 2 | 30 | env2 decay | 1 .. 30000 ms (log) | 400 ms | yes |
| Env 2 | 31 | env2 sustain | 0 .. 1 | 0 | yes |
| Env 2 | 32 | env2 release | 1 .. 10000 ms (log) | 200 ms | yes |
| LFO 1, LFO 2 | 33 .. 38 (+5) | lfoN shape | sine, triangle, saw up, saw down, square, random, smooth | sine, random | yes |
| LFO 1, LFO 2 | 34 .. 39 (+5) | lfoN rate | 0.05 .. 40 Hz (log) | 1 Hz, 4 Hz | yes |
| LFO 1, LFO 2 | 35 .. 40 (+5) | lfoN sync | off, on | off | yes |
| LFO 1, LFO 2 | 36 .. 41 (+5) | lfoN division | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/8 | yes |
| LFO 1, LFO 2 | 37 .. 42 (+5) | lfoN retrigger | off, on | off | yes |
| Matrix | 43 .. 64 (+3) | modN src | off, lfo 1, lfo 2, env 2, vel, key, wheel, pressure | off | yes |
| Matrix | 44 .. 65 (+3) | modN dst | position, pitch, spray, density, length, pspray, pan, cutoff, res, amp | position | yes |
| Matrix | 45 .. 66 (+3) | modN amount | -1 .. 1 | 0 | yes |
| Voice | 67 | voices | 1 .. 16 (whole) | 8 | yes |

Not on the panel, and not saved: mod wheel, pressure, pitch bend.
<!-- /params -->

### daw.external: External Instrument

Plays a hardware synth as an instrument. Its notes and controllers go out to
the synth on its channel, as a MIDI Out's do (overlapping notes kept, a TD-3's
slide slides), and the synth's audio comes back from an input, always heard,
through its gain. `k`, or MIDI Port... in its menu, picks the port. `shift+K`,
or Audio From... in its menu, picks the input from the system's audio sources:
a stereo pair or one channel. The panel's bottom edge names both.

Its latency is the round trip: the input's latency, as PipeWire reports it,
plus its hardware latency knob, for the synth and the way there. The rest of
the song is delayed to meet it, so the synth's audio plays in time with the
other tracks. Its MIDI goes out at once, ahead of what's heard by that much.
Moving the channel, removing the device or stopping the song ends the notes it
holds. Its track always plays live. An export or a bounce renders it silent and
says so, and its track doesn't freeze. Record the synth into an audio track
first.

<!-- params daw.external -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | channel | 1 .. 16 (whole) | 1 | no |
| 2 | gain | -36 .. 36 dB | 0 dB | yes |
| 3 | hardware latency | 0 .. 500 ms | 0 ms | no |
<!-- /params -->

## MIDI effects

Notes in, notes out, no audio. They sit ahead of an instrument, in a track's
chain or a rack chain's, and run first each block. A note's off goes where its on
went, whatever moved in between. A note made from a note keeps its expressions
(MPE): a chord's notes bend together, and an arpeggio's steps follow the curve
of the key they play from where it is at each step.

### daw.arpeggiator: Arpeggiator

Plays the held keys one at a time in one of 18 styles, at a rate synced to the
tempo map or free, with gate, hold, offset, repeats, retrigger (on a note or a
beat), transposed steps in semitones or the song's scale, and a velocity decay.

Its panel starts with its pattern: what it plays of a Cmaj7 held for two bars at
120 BPM, worked out by the device itself, as a small piano roll -- each note a bar
at its pitch, as long as the gate makes it, brighter the louder. The style is
named over it. The knobs set it; there are no handles.

<!-- params daw.arpeggiator -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Style | 1 | style | Up, Down, UpDown, DownUp, Up & Down, Down & Up, Converge, Diverge, Con & Diverge, Pinky Up, Pinky UpDown, Thumb Up, Thumb UpDown, Play Order, Chord Trigger, Random, Random Other, Random Once | Up | yes |
| Style | 2 | hold | off, on | off | yes |
| Style | 3 | offset | 0 .. 16 (whole) | 0 | yes |
| Style | 4 | repeats | 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, inf | inf | yes |
| Rate | 5 | sync | off, on | on | yes |
| Rate | 6 | rate | 1/1, 1/2, 1/2T, 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T, 1/64 | 1/16 | yes |
| Rate | 7 | free rate | 0.1 .. 100 Hz (log) | 8 Hz | yes |
| Rate | 8 | gate | 1 .. 200 % | 50 % | yes |
| Rate | 9 | retrigger | Off, Note, Beat | Off | yes |
| Rate | 10 | retrigger every | 1/16, 1/8, 1/4, 1/2, 1/1, 2/1, 4/1, 8/1 | 1/1 | yes |
| Transpose | 11 | transpose mode | Shift, Scale | Shift | yes |
| Transpose | 12 | distance | -24 .. 24 st (whole) | 12 st | yes |
| Transpose | 13 | steps | 0 .. 8 (whole) | 0 | yes |
| Velocity | 14 | velocity | off, on | off | yes |
| Velocity | 15 | decay | 1 .. 20000 ms (log) | 1000 ms | yes |
| Velocity | 16 | target | 0 .. 127 (whole) | 0 | yes |
| Velocity | 17 | velocity retrigger | off, on | on | yes |
<!-- /params -->

### daw.chord: Chord

Plays up to six shifted copies of each note, each with its own velocity, at once
or strummed (with tension and crescendo).

<!-- params daw.chord -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Shift | 1 .. 6 (+1) | shift N | -36 .. 36 st (whole) | 7 st, 0 st, 0 st, 0 st, 0 st, 0 st | yes |
| Velocity | 7 .. 12 (+1) | velocity N | 1 .. 200 % | 100 % | yes |
| Strum | 13 | strum | 0 .. 400 ms | 0 ms | yes |
| Strum | 14 | tension | -100 .. 100 % | 0 % | yes |
| Strum | 15 | crescendo | -100 .. 100 % | 0 % | yes |
<!-- /params -->

### daw.note_length: Note Length

Makes each note as long as a time or a tempo division, started from its note on
or its note off.

<!-- params daw.note_length -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Length | 1 | mode | Time, Sync | Time | yes |
| Length | 2 | length | 1 .. 10000 ms (log) | 250 ms | yes |
| Length | 3 | sync | 1/1, 1/2, 1/2T, 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T, 1/64 | 1/16 | yes |
| Length | 4 | gate | 1 .. 400 % | 100 % | yes |
| Trigger | 5 | trigger | Note On, Note Off | Note On | yes |
| Trigger | 6 | decay | 0 .. 10000 ms | 0 ms | yes |
<!-- /params -->

### daw.pitch: Pitch

Transposes notes, by semitones or by degrees of the song's scale, and keeps them
in a range by blocking, folding or limiting.

<!-- params daw.pitch -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Pitch | 1 | pitch | -48 .. 48 st (whole) | 0 st | yes |
| Pitch | 2 | use scale | off, on | off | yes |
| Range | 3 | lowest | 0 .. 127 (whole) | 0 | yes |
| Range | 4 | range | 0 .. 127 st (whole) | 127 st | yes |
| Range | 5 | mode | Block, Fold, Limit | Block | yes |
<!-- /params -->

### daw.random: Random

Gives each note a chance of moving by a random choice of steps.

<!-- params daw.random -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | chance | 0 .. 100 % | 50 % | yes |
| 2 | choices | 1 .. 24 (whole) | 1 | yes |
| 3 | interval | 1 .. 24 st (whole) | 12 st | yes |
| 4 | sign | Add, Sub, Bi | Add | yes |
| 5 | mode | Random, Alt | Random | yes |
| 6 | use scale | off, on | off | yes |
<!-- /params -->

### daw.scale: Scale

Fits notes into a scale, the song's or one picked, with a snap direction,
transpose, fold and a range.

<!-- params daw.scale -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Scale | 1 | use current scale | off, on | on | yes |
| Scale | 2 | base | C, C#, D, D#, E, F, F#, G, G#, A, A#, B | C | yes |
| Scale | 3 | scale | Chromatic, Major, Minor, Dorian, Mixolydian, Lydian, Phrygian, Locrian, Harmonic Minor, Melodic Minor, Major Pentatonic, Minor Pentatonic, Blues, Whole Tone, Diminished | Major | yes |
| Scale | 4 | snap | Nearest, Up, Down | Nearest | yes |
| Transpose | 5 | transpose | -36 .. 36 st (whole) | 0 st | yes |
| Transpose | 6 | fold | off, on | off | yes |
| Range | 7 | lowest | 0 .. 127 (whole) | 0 | yes |
| Range | 8 | range | 0 .. 127 st (whole) | 127 st | yes |
<!-- /params -->

### daw.velocity: Velocity

Sends velocities through a curve (drive, compand) from a range in to a range
out, with randomness; out of range they are clipped, gated or fixed.

<!-- params daw.velocity -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Curve | 1 | drive | -64 .. 64 (whole) | 0 | yes |
| Curve | 2 | compand | -64 .. 64 (whole) | 0 | yes |
| Curve | 3 | random | 0 .. 64 (whole) | 0 | yes |
| Out | 4 | out hi | 1 .. 127 (whole) | 127 | yes |
| Out | 5 | out low | 1 .. 127 (whole) | 1 | yes |
| In | 6 | lowest | 1 .. 127 (whole) | 1 | yes |
| In | 7 | range | 0 .. 127 (whole) | 127 | yes |
| In | 8 | mode | Clip, Gate, Fixed | Clip | yes |
| In | 9 | operation | Velocity, Rel. Vel., Both | Velocity | yes |
<!-- /params -->

### daw.midi_out: MIDI Out

Sends its notes and controllers to a hardware synth, as MIDI on its channel,
and passes the notes on unchanged. On its own on a track it only sends. Put
ahead of an instrument, the hardware and the instrument play together. The
controllers it sends are the clip's lanes and the keyboard's CCs, bend,
pressures, program changes, RPNs and NRPNs (each with its number, then its data
entry). `k`, or MIDI Port... in its menu, picks the port
from the hardware MIDI inputs the system has. The panel's bottom edge names the
port, with "(not here)" when it's unplugged.

What it sends is held back as long as the song's audio is (the latency of the
plugins on the way to the master) plus the output's own latency, so the
hardware sounds in time with what's heard. Its delay shifts that by up to
100 ms either way, for the synth's own lag. At one frame, a note's off goes
before the next note's on. Overlapping notes stay as they were played, so a
TD-3's slide still slides. Moving the channel, removing the device or
stopping the song ends the notes it holds. A track with a MIDI Out always plays
live, never ahead. An export or a bounce renders the hardware silent and says
so, and the track doesn't freeze.
The clock to a port is set in Edit > MIDI outputs... (the manual's "MIDI clock").

Its mpe knob sends MPE instead (the manual's "MPE out"): a zone, lower (master
channel 1) or upper (master 16), of `voices` note channels. Each note goes out
on a channel of its own, with its expressions as that channel's bend (over
`bend range` semitones), channel pressure and CC 74, the values it starts with
just before its on. Every other controller goes to the master channel, and the
channel knob isn't used. The zone's configuration (RPN 6, the bend range as
RPN 0) goes out when it's turned on or changed.

<!-- params daw.midi_out -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | channel | 1 .. 16 (whole) | 1 | no |
| 2 | delay | -100 .. 100 ms | 0 ms | no |
| 3 | mpe | off, lower, upper | off | no |
| 4 | voices | 1 .. 15 (whole) | 15 | no |
| 5 | bend range | 1 .. 96 st (whole) | 48 st | no |
<!-- /params -->

## Audio effects

An effect works on a block in place. Those with a side input take another
track's audio on it: Compressor, Gate, Vocoder, Duck and Receive. The
device's title menu has **Sidechain from** (any track but a return, and
after its mixer or not); with the keyboard off, `k` takes the source
from the next track and `shift+K` switches its tap.

### EQ

#### daw.eq8: Parametric EQ

A parametric EQ of eight bands. Each is on or off, one of sixteen shapes (cuts
at 6, 12 and 48 dB an octave, shelves, a bell, a notch, a band pass, and matched
bells and shelves that stay true near the top of the range), with a frequency, a
gain of up to 18 dB either way, and a Q. Scale multiplies every band's gain: at
-100 % a boost becomes the same cut. Stereo only.

Its panel starts with its curve: the response from 10 Hz to 22 kHz on ±18 dB,
with each band as a numbered node on it (dim while the band is off). Dragging a
node moves its frequency and gain together; a band whose shape has no gain (a
cut, the notch, the band pass) sits on the curve and moves across only. The
wheel over the focused node changes its Q. Tab reaches a node's frequency and
gain as two handles. Only the picked band's other knobs (on, shape, Q) are on
the panel: the band whose node was clicked or reached last, its figures above
the curve. While it plays, the spectrum of what it puts out is drawn behind the
curve (-90 .. 0 dB from its foot to its head, as the Spectrum monitor reads it at
its fastest). Under kitty's graphics the curve is drawn to the pixel, braille
otherwise.

<!-- params daw.eq8 -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| 1 .. 8 | 1 .. 36 (+5) | bandN on | off, on | off, on, on, on, on, on, on, off | yes |
| 1 .. 8 | 2 .. 37 (+5) | bandN shape | cut 48, cut 12, low shelf, bell, notch, high shelf, hcut 12, hcut 48, band pass, matched, lo shelf m, hi shelf m, cut 6, hcut 6, lo shelf 6, hi shelf 6 | cut 48, low shelf, bell, bell, bell, bell, high shelf, hcut 48 | yes |
| 1 .. 8 | 3 .. 38 (+5) | bandN freq | 10 .. 22000 Hz (log) | 30 Hz, 100 Hz, 250 Hz, 800 Hz, 2500 Hz, 6000 Hz, 10000 Hz, 18000 Hz | yes |
| 1 .. 8 | 4 .. 39 (+5) | bandN gain | -18 .. 18 dB | 0 dB | yes |
| 1 .. 8 | 5 .. 40 (+5) | bandN q | 0.1 .. 18 (log) | 0.71 | yes |
| Out | 41 | scale | -100 .. 200 % | 100 % | yes |
| Out | 42 | output | -24 .. 24 dB | 0 dB | yes |
<!-- /params -->

#### daw.eq3: 3-Band EQ

Three bands. In its crossover shape the input splits at two frequencies with
24 dB an octave crossovers, each band has a gain and a kill, and the bands are
summed; flat, it passes the level with the phase turned. In its shelves shape
the mid is a gain over everything, with a low and a high shelf at the two splits
and little phase shift; a kill there takes a shelf down 30 dB under the mid
rather than to silence.

<!-- params daw.eq3 -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Bands | 1 | low | -70 .. 24 dB | 0 dB | yes |
| Bands | 2 | mid | -70 .. 24 dB | 0 dB | yes |
| Bands | 3 | high | -70 .. 24 dB | 0 dB | yes |
| Split | 4 | freq low | 20 .. 5000 Hz (log) | 250 Hz | yes |
| Split | 5 | freq high | 200 .. 18000 Hz (log) | 2500 Hz | yes |
| Bands | 6 | low on | off, on | on | yes |
| Bands | 7 | mid on | off, on | on | yes |
| Bands | 8 | high on | off, on | on | yes |
| Split | 9 | shape | crossover, shelves | crossover | no |
<!-- /params -->

#### daw.graphiceq: Graphic EQ

31 bands a third of an octave apart (`BAND`: 20 Hz to 20 kHz), with zero latency:
matched bells whose gains are solved so that the response passes through the
drawn curve at the centres. There are two curves, A and B, as left and right or
mid and side. Amount scales both in dB; there's an output gain.

Its panel starts with one curve's bands as bars, up or down from 0 dB on ±16 dB:
a lift in blue, a cut in red. The tabs above them pick the curve shown (Mid and
Side, or Left and Right by its mode); the other curve is drawn dim behind it.
Each bar is a handle: clicking a column sets that band to the pointer, and
dragging across the bars draws the curve, each band it passes set to the
pointer's level (one undo step for the stroke). Tab and the arrows reach the
bands one by one; the focused band's frequency and gain are written beside the
tabs. While it plays, the spectrum of what it puts out is drawn behind the bars.
Under kitty's graphics they're drawn to the pixel, cells otherwise.

<!-- params daw.graphiceq -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| A | 1 .. 31 (+1) | a BAND | -16 .. 16 dB | 0 dB | yes |
| B | 32 .. 62 (+1) | b BAND | -16 .. 16 dB | 0 dB | yes |
| Out | 63 | mode | L / R, M / S | M / S | yes |
| Out | 64 | amount | 0 .. 100 % | 100 % | yes |
| Out | 65 | output | -30 .. 30 dB | 0 dB | yes |
<!-- /params -->

#### udsp.svf: Filter

A low, high or band pass state-variable filter with cutoff and resonance.

<!-- params udsp.svf -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | cutoff | 20 .. 18000 Hz (log) | 1000 Hz | yes |
| 2 | res | 0 .. 0.99 | 0.3 | yes |
| 3 | mode | low, high, band | low | no |
<!-- /params -->

### Dynamics

The Compressor, the Gate, the Limiter, the Dynamics, the Feedback Compressor and
the Mastering Limiter start their panels with a transfer curve: the level out
against the level in, on one dB scale both ways (-60 .. 0 dB; the Gate and the
Dynamics -80, the limiters -48), with the unity line under it. The curve includes
the device's gains, makeup and mix (not the Feedback Compressor's auto gain). Its
thresholds are handles across the plot: ▼ for one that acts above it, ▲ for one
that acts below it (the Gate's, the Dynamics' low). A limiter's ceiling is a ◀
handle up the plot, and the Gate's return shows as a dashed line where it closes.
Clicking the plot moves the nearest handle to the pointer. Past a handle the plot
is shaded the way the curve moves a level: down in red, up in blue. While it
plays, the level coming in is a dot on the curve in its meter zone, and the meter
beside it (GR) shows the gain the device puts on, from its top down: a cut in
red, a lift in blue, 24 dB for the whole meter. The handles' values and that gain
are written above the plot. Under kitty's graphics the plot and the meter are
drawn to the pixel, cells otherwise.

#### daw.compressor: Compressor

Threshold, ratio, knee, attack and release, a peak or RMS detector, makeup and a
dry / wet mix. Lookahead of 0, 1 or 10 ms adds that latency. Its side input, when
routed, is the key instead of the input, through a high or low pass and a gain;
`sc listen` hears the key.

<!-- params daw.compressor -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Compressor | 1 | threshold | -60 .. 0 dB | -18 dB | yes |
| Compressor | 2 | ratio | 1 .. 100 (log) | 4 | yes |
| Compressor | 3 | attack | 0.01 .. 300 ms (log) | 5 ms | yes |
| Compressor | 4 | release | 1 .. 3000 ms (log) | 100 ms | yes |
| Compressor | 5 | knee | 0 .. 18 dB | 6 dB | yes |
| Compressor | 6 | detector | peak, rms | peak | yes |
| Out | 7 | makeup | -24 .. 24 dB | 0 dB | yes |
| Out | 8 | mix | 0 .. 100 % | 100 % | yes |
| Out | 9 | lookahead | 0 ms, 1 ms, 10 ms | 0 ms | no |
| Sidechain | 10 | sc filter | off, high pass, low pass | off | yes |
| Sidechain | 11 | sc freq | 20 .. 18000 Hz (log) | 100 Hz | yes |
| Sidechain | 12 | sc gain | -24 .. 24 dB | 0 dB | yes |
| Sidechain | 13 | sc listen | off, on | off | yes |
<!-- /params -->

#### daw.gate: Gate

Threshold with a return level for hysteresis, attack, hold, release and a floor;
lookahead and side input as the Compressor's.

<!-- params daw.gate -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Gate | 1 | threshold | -80 .. 0 dB | -40 dB | yes |
| Gate | 2 | return | 0 .. 24 dB | 3 dB | yes |
| Gate | 3 | attack | 0.02 .. 150 ms (log) | 0.1 ms | yes |
| Gate | 4 | hold | 0 .. 500 ms | 10 ms | yes |
| Gate | 5 | release | 1 .. 3000 ms (log) | 100 ms | yes |
| Gate | 6 | floor | -100 .. 0 dB | -100 dB | yes |
| Gate | 7 | lookahead | 0 ms, 1 ms, 10 ms | 0 ms | no |
| Sidechain | 8 | sc filter | off, high pass, low pass | off | yes |
| Sidechain | 9 | sc freq | 20 .. 18000 Hz (log) | 100 Hz | yes |
| Sidechain | 10 | sc gain | -24 .. 24 dB | 0 dB | yes |
| Sidechain | 11 | sc listen | off, on | off | yes |
<!-- /params -->

#### daw.limiter: Limiter

An input gain into a brickwall at a ceiling; the lookahead is its latency. Its
release law decides what the release moves toward: the gain back to unity, or
the level toward the input's.

<!-- params daw.limiter -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Limiter | 1 | gain | 0 .. 24 dB | 0 dB | yes |
| Limiter | 2 | ceiling | -24 .. 0 dB | -0.3 dB | yes |
| Limiter | 3 | release | 1 .. 1000 ms (log) | 50 ms | yes |
| Limiter | 4 | lookahead | 1.5 ms, 3 ms, 6 ms, 2 ms | 3 ms | no |
| Limiter | 5 | release law | gain, level | gain | no |
<!-- /params -->

#### daw.transient: Transient Shaper

Raises or lowers onsets and tails, found by comparing fast and slow followers.
Pump adds a dip after an onset, speed scales how fast it falls. Clip limits the
output. An output gain and dry / wet follow.

Its panel starts with what it does to a hit: a level jumping to -6 dB and falling
60 dB a second, drawn dim, and the same through the device's own followers over
0.4 s -- blue where it's raised, red where it's cut. The attack, pump and sustain
are ◆ handles up the picture, each over its own stretch of it (the onset, the dip
after it, the tail); the pump's goes down as the dip deepens. Under it, while it
plays and the panel is on screen, a line about the middle shows the gain it has
put on over the last 0.7 s, the level it follows dim behind; the gain now is shown
in dB at the top right.

<!-- params daw.transient -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Shape | 1 | attack | -100 .. 100 % | 0 % | yes |
| Shape | 2 | sustain | -100 .. 100 % | 0 % | yes |
| Shape | 3 | speed | 0.2 .. 5 x (log) | 1 x | yes |
| Shape | 4 | pump | 0 .. 100 % | 0 % | yes |
| Out | 5 | clip | off, on | off | yes |
| Out | 6 | output | -24 .. 24 dB | 0 dB | yes |
| Out | 7 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.dynamics: Dynamics

One band pulled down above a high threshold and, below a low one, pulled up or
expanded down (a ratio under 1), with a soft knee round both. It has an input and
output gain, attack, release, a peak, RMS or power detector, a lookahead up to
10 ms (its latency) and a mix. A boost stops at +30 dB; a level under -80 dB gets
none from below.

<!-- params daw.dynamics -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Dynamics | 1 | in gain | -24 .. 24 dB | 0 dB | yes |
| Dynamics | 2 | low threshold | -80 .. 0 dB | -40 dB | yes |
| Dynamics | 3 | low ratio | 0.01 .. 100 (log) | 1 | yes |
| Dynamics | 4 | high threshold | -80 .. 0 dB | -20 dB | yes |
| Dynamics | 5 | high ratio | 0.5 .. 100 (log) | 1 | yes |
| Dynamics | 6 | knee | 0 .. 25 dB | 2.5 dB | yes |
| Dynamics | 7 | attack | 0.1 .. 1000 ms (log) | 1 ms | yes |
| Dynamics | 8 | release | 0.1 .. 3000 ms (log) | 1 ms | yes |
| Dynamics | 9 | detector | peak, rms, power | rms | yes |
| Out | 10 | out gain | -24 .. 24 dB | 0 dB | yes |
| Out | 11 | mix | 0 .. 100 % | 100 % | yes |
| Dynamics | 12 | lookahead | 0 .. 10 ms | 0 ms | no |
<!-- /params -->

#### daw.multiband: Multiband Compressor

Three bands split at two frequencies, each with an input gain, a threshold above
which it's pulled down and one below which it's pulled up (each with its ratio),
attack, release and an output gain. Amount scales every ratio's effect, time
every attack and release. `up max` limits an upward boost, `floor` leaves bands
under it alone. A factory preset is in `presets/daw.multiband/`.

Its panel starts with a band display. The top row is the crossover, with the two
splits as handles on a 20 Hz .. 20 kHz scale. Under it is a row for each band, the
high band on top, on a -80 .. 0 dB scale. Each band has its below threshold as ▲
(lifted under it) and its above threshold as ▼ (pulled down over it). While it
plays, a band's row shows the level coming in, then the level after its gain:
what's taken off shaded, what's added lit, with the gain in dB. The bars are in a
level meter's colours: green, yellow from -12 dB, red from -3 dB. In a terminal
with kitty's graphics they're drawn to the pixel. The thresholds and
the splits are set there, not with knobs. Only one band's knobs are on the panel:
the band whose name is lit. Clicking a band's row, or reaching one of its
thresholds with the keys, shows that band's knobs. A band's knobs are `in`,
`down` (the above ratio), `up` (the below ratio), attack, release and `out`.

<!-- params daw.multiband -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Global | 1 | amount | 0 .. 100 % | 100 % | yes |
| Global | 2 | time | 10 .. 1000 % (log) | 100 % | yes |
| Global | 3 | low split | 30 .. 1000 Hz (log) | 120 Hz | yes |
| Global | 4 | high split | 500 .. 16000 Hz (log) | 2500 Hz | yes |
| Global | 5 | detector | peak, rms | rms | yes |
| Global | 6 | output | -24 .. 24 dB | 0 dB | yes |
| Low, Mid, High | 100 .. 140 (+20) | in BAND | -24 .. 24 dB | 0 dB | yes |
| Low, Mid, High | 101 .. 141 (+20) | above BAND | -60 .. 0 dB | 0 dB | yes |
| Low, Mid, High | 102 .. 142 (+20) | above ratio BAND | 1 .. 100 (log) | 1 | yes |
| Low, Mid, High | 103 .. 143 (+20) | below BAND | -80 .. 0 dB | -80 dB | yes |
| Low, Mid, High | 104 .. 144 (+20) | below ratio BAND | 1 .. 100 (log) | 1 | yes |
| Low, Mid, High | 105 .. 145 (+20) | attack BAND | 0.1 .. 300 ms (log) | 10 ms | yes |
| Low, Mid, High | 106 .. 146 (+20) | release BAND | 1 .. 3000 ms (log) | 100 ms | yes |
| Low, Mid, High | 107 .. 147 (+20) | out BAND | -24 .. 24 dB | 0 dB | yes |
| Lift | 7 | up max | 0 .. 60 dB | 30 dB | yes |
| Lift | 8 | floor | -150 .. -40 dB | -80 dB | yes |
<!-- /params -->

#### daw.mbdynamics: Multiband Compressor LP

Up to four bands split at linear phase, 8 ms late. Each band has a compressor
with a quadratic knee, a second limiting stage with its own knee and times, a gain
and a mix; then a global mix with the dry signal and an output gain. Changing
the bands or splits makes a new instance.

Its panel starts with a band display, as the Multiband Compressor's: the
crossover on top with a split between each two bands, then a row for each band,
the high band on top. Each band has its threshold as ▼ (pulled down over it) and
its limiting stage's threshold as a second ▼ in red, pulled down harder past it
(▽ and grey while the stage is off: `lim` turns it on). While it plays, a band's
row shows the level coming out of the crossover, then the level after its
compressor as its mix takes it. The splits and thresholds are set there, not
with knobs. Only as many bands as `bands` says are shown, and only one band's
knobs, as on the Multiband Compressor: the band whose row was clicked last.

<!-- params daw.mbdynamics -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Bands | 1 | bands | 1, 2, 3, 4 | 4 | no, rebuilds |
| Bands | 2 .. 4 (+1) | split N | 20 .. 20000 Hz (log) | 120 Hz, 1000 Hz, 8000 Hz | no, rebuilds |
| 1 .. 4 | 5 .. 44 (+13) | bandN threshold | -60 .. 0 dB | 0 dB | yes |
| 1 .. 4 | 6 .. 45 (+13) | bandN ratio | 1 .. 100 (log) | 2 | yes |
| 1 .. 4 | 7 .. 46 (+13) | bandN knee | 0 .. 30 dB | 0 dB | yes |
| 1 .. 4 | 8 .. 47 (+13) | bandN attack | 0.1 .. 1000 ms (log) | 20 ms | yes |
| 1 .. 4 | 9 .. 48 (+13) | bandN release | 1 .. 5000 ms (log) | 100 ms | yes |
| 1 .. 4 | 10 .. 49 (+13) | bandN lim on | off, on | off | yes |
| 1 .. 4 | 11 .. 50 (+13) | bandN lim threshold | -60 .. 0 dB | 0 dB | yes |
| 1 .. 4 | 12 .. 51 (+13) | bandN lim ratio | 1 .. 30 (log) | 10 | yes |
| 1 .. 4 | 13 .. 52 (+13) | bandN lim knee | 0 .. 30 dB | 0 dB | yes |
| 1 .. 4 | 14 .. 53 (+13) | bandN lim attack | 0.1 .. 1000 ms (log) | 20 ms | yes |
| 1 .. 4 | 15 .. 54 (+13) | bandN lim release | 1 .. 5000 ms (log) | 100 ms | yes |
| 1 .. 4 | 16 .. 55 (+13) | bandN gain | -24 .. 24 dB | 0 dB | yes |
| 1 .. 4 | 17 .. 56 (+13) | bandN mix | 0 .. 100 % | 100 % | yes |
| Out | 57 | detector | peak, rms | peak | yes |
| Out | 58 | mix | 0 .. 100 % | 100 % | yes |
| Out | 59 | output | -24 .. 24 dB | 0 dB | yes |
<!-- /params -->

#### daw.vintagecomp: Feedback Compressor

A feedback compressor: the detector reads the output, through a high pass, a bell
and a high shelf. Its analog-style peak detector leaks, so a steady level reads
short of itself. Three modes (sharp, balanced, smooth) set the knee; auto gain
makes up from the input and output levels.

<!-- params daw.vintagecomp -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Compressor | 1 | threshold | -60 .. 0 dB | -12 dB | yes |
| Compressor | 2 | ratio | 1 .. 20 (log) | 2 | yes |
| Compressor | 3 | attack | 0.1 .. 100 ms (log) | 20 ms | yes |
| Compressor | 4 | release | 30 .. 150 ms | 80 ms | yes |
| Compressor | 5 | mode | sharp, balanced, smooth | balanced | yes |
| Sidechain | 6 | sc high pass | 20 .. 400 Hz (log) | 20 Hz | yes |
| Sidechain | 7 | sc bell freq | 800 .. 9000 Hz (log) | 2000 Hz | yes |
| Sidechain | 8 | sc bell gain | -8 .. 8 dB | 0 dB | yes |
| Sidechain | 9 | sc bell q | 0.1 .. 4 (log) | 0.3 | yes |
| Sidechain | 10 | sc shelf freq | 4000 .. 12000 Hz (log) | 6000 Hz | yes |
| Sidechain | 11 | sc shelf gain | -8 .. 8 dB | 0 dB | yes |
| Out | 12 | auto gain | off, on | on | yes |
| Out | 13 | output | -24 .. 24 dB | 0 dB | yes |
<!-- /params -->

#### daw.maximizer: Mastering Limiter

A lookahead limiter per channel, partly linked, turning the lows down further
than the highs, with a soft clip at the ceiling. The knobs are its gain and its
ceiling.

<!-- params daw.maximizer -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Limiter | 1 | gain | 0 .. 20 dB | 0 dB | yes |
| Limiter | 2 | ceiling | -20 .. 0 dB | -0.1 dB | yes |
<!-- /params -->

#### daw.duck: Duck

A ducker keyed by another track's audio. Each onset on its side input plays its
curve once, as a tempo division or in ms, and the gain is the curve's level times
the depth. Before the first onset and after a cycle it rests at the curve's end,
so nothing pumps where nothing plays. The curve is drawn in the LFO editor; by
default it goes from silence back to unity. No latency.

<!-- params daw.duck -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Curve | 1 | depth | 0 .. 100 % | 100 % | yes |
| Cycle | 2 | sync | off, on | on | yes |
| Cycle | 3 | div | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/4 | yes |
| Cycle | 4 | length | 10 .. 4000 ms (log) | 250 ms | yes |
| Key | 5 | threshold | -60 .. 0 dB | -30 dB | yes |
| Key | 6 | guard | 5 .. 500 ms (log) | 40 ms | yes |

Not on the panel, and not saved: shape. 97 more hold drawn points or partials, set in an editor.
<!-- /params -->

### Time

#### daw.delay: Delay

Left and right times as tempo divisions or ms, linked or not, ping-pong, with a
band filter in the feedback. A time that moves glides, bending the repeats'
pitch as tape does. The wet can be ducked under the input and panned.

Its panel starts with its repeats: what an impulse comes out as through its own
lines over 2 s -- feedback, ping pong, the band and the tone included, the duck
not --, the left side's repeats up from the middle and the right's down, each on
a dB scale (-48 .. 0) against the loudest. The feedback is a ◀ handle up the picture's right edge.
Free (sync off), the times are handles across it: ▼ on the left's half and ▲ on
the right's, or one over both while linked; synced, the divisions' knobs set them
at the song's tempo. Clicking the picture moves the nearest handle to the
pointer.

<!-- params daw.delay -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Time | 1 | sync | off, on | on | yes |
| Time | 2 | div left | 1/32, 1/16T, 1/16, 1/16., 1/8T, 1/8, 1/8., 1/4T, 1/4, 1/4., 1/2, 1 bar | 1/8 | yes |
| Time | 3 | div right | 1/32, 1/16T, 1/16, 1/16., 1/8T, 1/8, 1/8., 1/4T, 1/4, 1/4., 1/2, 1 bar | 1/8. | yes |
| Time | 4 | time left | 1 .. 2000 ms (log) | 250 ms | yes |
| Time | 5 | time right | 1 .. 2000 ms (log) | 375 ms | yes |
| Time | 6 | link | off, on | on | yes |
| Feedback | 7 | ping pong | off, on, crossed | off | yes |
| Feedback | 8 | feedback | 0 .. 95 % | 40 % | yes |
| Feedback | 9 | filter | off, on | on | yes |
| Feedback | 10 | filter freq | 50 .. 18000 Hz (log) | 1000 Hz | yes |
| Feedback | 11 | filter width | 0.5 .. 9 oct | 4 oct | yes |
| Out | 12 | dry/wet | 0 .. 100 % | 50 % | yes |
| Out | 13 | duck | 0 .. 100 % | 0 % | yes |
| Out | 14 | pan | -1 .. 1 | 0 | yes |
| Feedback | 15 | tone | -100 .. 100 % | 0 % | yes |
| Out | 16 | duck mode | compress, crossfade | compress | yes |
| Out | 17 | pan law | balance, into lines | balance | yes |
<!-- /params -->

#### udsp.delay: Simple Delay

A stereo delay with time, feedback and mix. The time jumps when moved.

<!-- params udsp.delay -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | time | 1 .. 2000 ms (log) | 250 ms | yes |
| 2 | feedback | 0 .. 0.95 | 0.4 | yes |
| 3 | mix | 0 .. 1 | 0.35 | yes |
<!-- /params -->

#### daw.chorus: Chorus

Two voices (chorus), three (ensemble) or one fully wet (vibrato), each a delay
swept by a sine, with feedback and width.

<!-- params daw.chorus -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | mode | chorus, ensemble, vibrato | chorus | yes |
| 2 | rate | 0.05 .. 10 Hz (log) | 0.8 Hz | yes |
| 3 | depth | 0 .. 10 ms | 2 ms | yes |
| 4 | delay | 1 .. 30 ms (log) | 7 ms | yes |
| 5 | feedback | -90 .. 90 % | 0 % | yes |
| 6 | width | 0 .. 100 % | 100 % | yes |
| 7 | dry/wet | 0 .. 100 % | 50 % | yes |
<!-- /params -->

#### daw.ensemble: Ensemble

Up to 16 copies of the input, each on a delay wandering 12 ms either side of a
centre 16.33 ms back, which is the device's latency. Motion pairs them as mirrors
or lets each wander alone; detune hurries them; spread leans them left and right.

<!-- params daw.ensemble -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | voices | 1 .. 16 | 6 | yes |
| 2 | detune | 0 .. 100 % | 25 % | yes |
| 3 | spread | 0 .. 100 % | 50 % | yes |
| 4 | motion | symmetric, random | symmetric | yes |
| 5 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.phaser: Phaser-Flanger

A phaser (pairs of allpasses swept round a frequency) or a flanger (a swept
delay), or a barberpole flanger whose two taps scroll without end, with feedback
and a phase offset between the LFO's sides.

<!-- params daw.phaser -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Main | 1 | mode | phaser, flanger | phaser | yes |
| Phaser | 2 | notches | 1 .. 12 | 4 | yes |
| Phaser | 3 | freq | 20 .. 18000 Hz (log) | 800 Hz | yes |
| Phaser | 4 | amount | 0 .. 100 % | 50 % | yes |
| Flanger | 5 | time | 0.1 .. 20 ms (log) | 2 ms | yes |
| Flanger | 6 | depth | 0 .. 10 ms | 2 ms | yes |
| LFO | 7 | rate | 0.01 .. 20 Hz (log) | 0.5 Hz | yes |
| LFO | 8 | phase | 0 .. 180 deg | 0 deg | yes |
| Main | 9 | feedback | -95 .. 95 % | 0 % | yes |
| Flanger | 10 | barberpole | off, on | off | yes |
| Flanger | 11 | scroll | -2 .. 2 Hz | 0.5 Hz | yes |
| Main | 12 | dry/wet | 0 .. 100 % | 100 % | yes |
| Phaser | 13 | stages | first order, second order | first order | yes |
| LFO | 14 | shape | sine, triangle | sine | yes |
| Flanger | 15 | scroll mode | crossfade, shift | crossfade | yes |
<!-- /params -->

#### daw.reverser: Reverser

Plays the input back backwards a slice at a time, each slice a tempo division or
ms long and crossfaded into the next. A slice is at most 2 s.

<!-- params daw.reverser -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Slice | 1 | sync | off, on | on | yes |
| Slice | 2 | division | 1/32, 1/16T, 1/16, 1/16., 1/8T, 1/8, 1/8., 1/4T, 1/4, 1/4., 1/2, 1 bar | 1/8 | yes |
| Slice | 3 | time | 10 .. 2000 ms (log) | 250 ms | yes |
| Slice | 4 | crossfade | 0 .. 100 % | 30 % | yes |
| Out | 5 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.reverb: Reverb

An eight-line feedback delay network with predelay, size, decay, damping,
diffusion, modulation and width, and low and high cuts on the wet. It offers a
linear or equal-power mix, damping as a low pass or a high shelf, and early
reflections.

Its Tail section starts with its decay: the energy of what an impulse comes out as
through its own tail, by log time from 1 ms to 60 s on -72 .. 0 dB, filled under
its line, its highs (over 4 kHz) a second line under it -- the damping makes them
fall faster. It's worked out for the first 4 s and carried on past that at the
decay's slope (dotted). The predelay is a ▼ handle across the upper half and the
decay a ▲ handle across the lower, both on the picture's time (the decay where the
tail is 60 dB down); clicking a half moves its handle to the pointer.

<!-- params daw.reverb -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Input | 1 | predelay | 0 .. 250 ms | 10 ms | yes |
| Tail | 2 | size | 20 .. 200 % (log) | 100 % | yes |
| Tail | 3 | decay | 0.2 .. 60 s (log) | 2.5 s | yes |
| Tail | 4 | damping | 500 .. 20000 Hz (log) | 6000 Hz | yes |
| Input | 5 | diffusion | 0 .. 100 % | 60 % | yes |
| Tail | 6 | modulation | 0 .. 100 % | 30 % | yes |
| Output | 7 | width | 0 .. 150 % | 100 % | yes |
| Output | 8 | low cut | 20 .. 2000 Hz (log) | 100 Hz | yes |
| Output | 9 | high cut | 1000 .. 20000 Hz (log) | 12000 Hz | yes |
| Output | 10 | dry/wet | 0 .. 100 % | 30 % | yes |
| Output | 11 | mix law | linear, equal power | linear | yes |
| Tail | 12 | damp mode | low pass, shelf | low pass | yes |
| Tail | 13 | shelf | 0 .. 120 dB/s | 30 dB/s | yes |
| Output | 14 | diffuse | -24 .. 24 dB | 0 dB | yes |
| Input | 15 | early | 0 .. 100 % | 0 % | yes |
<!-- /params -->

#### daw.convolver: Convolver

A signal convolved with an impulse response, with no latency: mono, stereo, or
four channels as true stereo (LL, LR, RL, RR). Start, end, stretch, pitch, attack,
decay, fade out, reverse, feedback and tone shape the response, and changing them
makes it again when a drag ends. Its loudness is normalised whatever the file's.
Predelay, width, low and high cut, gain and dry / wet are live. Load a response
from the browser onto a selected Convolver (a click on its picture opens it); `ctui-daw impulses` writes a factory
set (see [config.md](config.md)).

<!-- params daw.convolver -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Impulse | 1 | predelay | 0 .. 250 ms | 0 ms | yes |
| Impulse | 2 | stretch | 25 .. 400 % (log) | 100 % | no, rebuilds |
| Impulse | 13 | pitch | -24 .. 24 st | 0 st | no, rebuilds |
| Impulse | 3 | start | 0 .. 100 % | 0 % | no, rebuilds |
| Impulse | 4 | end | 0 .. 100 % | 100 % | no, rebuilds |
| Impulse | 5 | attack | 0 .. 1000 ms | 0 ms | no, rebuilds |
| Impulse | 6 | decay | 1 .. 100 % | 100 % | no, rebuilds |
| Impulse | 15 | fade out | 0 .. 100 % | 0 % | no, rebuilds |
| Impulse | 7 | reverse | off, on | off | no, rebuilds |
| Impulse | 14 | feedback | -100 .. 100 % | 0 % | no, rebuilds |
| Impulse | 16 | tone | -100 .. 100 % | 0 % | no, rebuilds |
| Output | 8 | width | 0 .. 200 % | 100 % | yes |
| Output | 9 | low cut | 20 .. 2000 Hz (log) | 20 Hz | yes |
| Output | 10 | high cut | 1000 .. 20000 Hz (log) | 20000 Hz | yes |
| Output | 11 | gain | -36 .. 12 dB | 0 dB | yes |
| Output | 12 | dry/wet | 0 .. 100 % | 30 % | yes |
<!-- /params -->

### Pitch and colour

#### daw.shifter: Shifter

Moves every partial by a number of Hz, not in pitch. Ring mode keeps both
sidebands; wide shifts the right side the other way.

<!-- params daw.shifter -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Shift | 1 | mode | shift, ring | shift | yes |
| Shift | 2 | shift | -5000 .. 5000 Hz | 0 Hz | yes |
| Shift | 3 | wide | off, on | off | yes |
| Shift | 4 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.pitchshift: Pitch Shifter

A granular pitch shifter: two taps half a grain apart, each faded over its
sweep. Jitter moves each grain's start. The wet is late by about the grain.

<!-- params daw.pitchshift -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Pitch | 1 | pitch | -24 .. 24 st | 0 st | yes |
| Pitch | 2 | grain | 5 .. 200 ms (log) | 50 ms | yes |
| Pitch | 3 | jitter | 0 .. 100 % | 0 % | yes |
| Out | 4 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.saturator: Saturation

A drive into one of seven curves, with bias, spread, dynamics, an output gain and
dry / wet. DC is filtered out after. Off, a hard drive aliases; oversampling runs
the curve at four times the rate.

Its panel starts with the curve: a sample out against a sample in, -1 .. 1 both
ways, over the dry line. It includes the drive, bias, dynamics (as a steady level
sees it), mix and output; with a spread the right channel's curve is drawn dim
beside the left's. The drive is a ◀ handle up the plot's right edge (-12 .. 36
dB) and the bias a ▼ handle across it; clicking the plot moves the nearest one to
the pointer. While it plays, the stretch of the curve the input sweeps (its peak
either way) is lit in its meter zone, and the peak is shown in dB.

<!-- params daw.saturator -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Shaper | 1 | drive | -12 .. 36 dB | 6 dB | yes |
| Shaper | 2 | curve | soft, hard, fold, tube, root, tanh, quintic | soft | yes |
| Out | 3 | output | -36 .. 12 dB | 0 dB | yes |
| Out | 4 | dry/wet | 0 .. 100 % | 100 % | yes |
| Shaper | 5 | bias | -1 .. 1 | 0 | yes |
| Shaper | 6 | spread | 0 .. 1 | 0 | yes |
| Shaper | 7 | dynamics | 0 .. 100 % | 0 % | yes |
| Out | 8 | dc filter | 10 Hz, 30 Hz, off | 10 Hz | yes |
| Out | 9 | oversampling | off, 4x, filtered | off | yes |
<!-- /params -->

#### udsp.clip: Soft Clip

One soft-clipping curve with a drive.

<!-- params udsp.clip -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | drive | 1 .. 20 (log) | 3 | yes |
<!-- /params -->

#### daw.bitcrush: Bitcrush

A sample-rate hold and a bit depth, with ADC and DAC filters, dither and quantize,
at four times the rate so that no images fold back.

<!-- params daw.bitcrush -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | rate | 172.266 .. 44100 Hz (log) | 6000 Hz | yes |
| 2 | bits | 1 .. 16 | 16 | yes |
| 3 | adc quality | 0 .. 100 % | 100 % | yes |
| 4 | dac quality | 0 .. 100 % | 0 % | yes |
| 5 | dither | 0 .. 100 % | 0 % | yes |
| 6 | quantize | 0 .. 100 % | 100 % | yes |
| 7 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.disperser: Dispersion

A chain of allpasses, up to 128, smearing a signal's phase around a frequency;
pinch is their Q, spread fans them over octaves.

<!-- params daw.disperser -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | amount | 0 .. 128 | 32 | yes |
| 2 | frequency | 20 .. 20000 Hz (log) | 1000 Hz | yes |
| 3 | pinch | 0.25 .. 20 (log) | 1 | yes |
| 4 | spread | 0 .. 6 oct | 0 oct | yes |
| 5 | dry/wet | 0 .. 100 % | 100 % | yes |
<!-- /params -->

#### daw.vocoder: Vocoder

The input is the modulator: its bands' envelopes shape the carrier's bands. The
carrier is noise, the side input (external), the modulator itself, or a saw or
pulse tracking its pitch. Between 4 and 100 log-spaced bands, precise or retro.
It has gate, formant, depth, attack and release, unison voices, freeze and hold,
and passes for the modulator and carrier. With `modulator` on sidechain the two
inputs swap.

Its panel's Filterbank section starts with the bands at their centres, from 20 Hz
to 20 kHz. While it plays each band is a bar of the modulator's envelope there,
on the gate's scale (-70 .. 0 dB); a band under the gate is dim, as it's
silenced. `low` and `high` are ▼ handles across the picture, outside them
shaded, and the gate is a ◀ handle up it, a line across once it's on. Clicking
the picture moves the nearest of the three to the pointer. The Noise section
(rate, density) shows only for the noise carrier, the Tracking section (its
range, wave and pitch) only for pitch tracking. Under kitty's graphics the bands
are drawn to the pixel, cells otherwise.

<!-- params daw.vocoder -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Carrier | 1 | carrier | noise, external, modulator, pitch tracking | noise | yes |
| Carrier | 2 | enhance | off, on | off | yes |
| Carrier | 3 | unvoiced | -70 .. 12 dB | -70 dB | yes |
| Carrier | 4 | sens | 0 .. 100 % | 50 % | yes |
| Carrier | 5 | speed | slow, fast | slow | yes |
| Noise | 6 | noise rate | 1 .. 100 % (log) | 100 % | yes |
| Noise | 7 | density | 1 .. 100 % (log) | 100 % | yes |
| Tracking | 8 | track low | 20 .. 2000 Hz (log) | 50 Hz | yes |
| Tracking | 9 | track high | 40 .. 5000 Hz (log) | 1000 Hz | yes |
| Tracking | 10 | wave | saw, pulse 1/2, pulse 1/4, pulse 1/8 | saw | yes |
| Tracking | 11 | pitch | -36 .. 36 st | 0 st | yes |
| Filterbank | 12 | bands | 4 .. 100 (whole) | 20 | no |
| Filterbank | 13 | low | 20 .. 18000 Hz (log) | 80 Hz | yes |
| Filterbank | 14 | high | 20 .. 18000 Hz (log) | 12000 Hz | yes |
| Filterbank | 15 | bw | 10 .. 400 % (log) | 100 % | yes |
| Filterbank | 16 | mode | precise, retro | precise | yes |
| Filterbank | 17 | gate | -70 .. 0 dB | -70 dB | yes |
| Filterbank | 18 | formant | -24 .. 24 st | 0 st | yes |
| Envelope | 19 | depth | 0 .. 200 % | 100 % | yes |
| Envelope | 20 | attack | 0.1 .. 300 ms (log) | 5 ms | yes |
| Envelope | 21 | release | 1 .. 3000 ms (log) | 150 ms | yes |
| Out | 22 | channels | mono, stereo, L/R | mono | yes |
| Out | 23 | level | -36 .. 36 dB | 0 dB | yes |
| Out | 24 | dry/wet | 0 .. 100 % | 100 % | yes |
| Filterbank | 25 | order | 1 .. 4 (whole) | 2 | no |
| Envelope | 26 | hold | 0 .. 500 ms | 0 ms | yes |
| Envelope | 27 | freeze | off, on | off | yes |
| Unison | 28 | voices | 1 .. 6 (whole) | 1 | yes |
| Unison | 29 | unison shift | 0 .. 12 st | 0 st | yes |
| Unison | 30 | unison pan | -100 .. 100 % | 0 % | yes |
| Levels | 31 | mod pass | -70 .. 12 dB | -70 dB | yes |
| Levels | 32 | mod high pass | 20 .. 20000 Hz (log) | 20 Hz | yes |
| Levels | 33 | car pass | -70 .. 12 dB | -70 dB | yes |
| Levels | 34 | car low pass | 20 .. 20000 Hz (log) | 20000 Hz | yes |
| Levels | 35 | noise | -70 .. 12 dB | -70 dB | yes |
| Levels | 36 | noise high pass | 20 .. 20000 Hz (log) | 20 Hz | yes |
| Carrier | 37 | modulator | input, sidechain | input | yes |
<!-- /params -->

#### daw.multifx: Multi FX

Three modules in series, each with a mix: a Downsample distortion (a plain hold,
aliasing), an EQ of two shelves, and a filter that is a comb or a bank of five
band-passes. Each module's output is held to +-4, then there's an output gain. No
latency.

Its EQ section starts with its frequency response: what an impulse comes out as
through the EQ and the filter as set (the Downsample left out), over 20 Hz ..
20 kHz on ±24 dB, raised tinted blue and cut red. The shelves are nodes on it, L
and H (dim while the EQ is off): a node is a pair of handles, its frequency across
and its gain up, grabbed where it's pressed and dragged both ways, as the
Parametric EQ's. The filter's frequencies -- the comb's, or the five formants' --
are ▼ handles on a row over the curve (dim while the filter is off).

<!-- params daw.multifx -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Distortion | 1 | dist on | off, on | off | yes |
| Distortion | 2 | hold | 1 .. 128 frames (whole) | 1 frames | yes |
| Distortion | 3 | dist mix | 0 .. 100 % | 100 % | yes |
| EQ | 4 | eq on | off, on | off | yes |
| EQ | 5 | low freq | 20 .. 20000 Hz (log) | 210 Hz | yes |
| EQ | 6 | low gain | -24 .. 24 dB | 0 dB | yes |
| EQ | 7 | low q | 0.1 .. 10 (log) | 0.4 | yes |
| EQ | 8 | high freq | 20 .. 20000 Hz (log) | 2041 Hz | yes |
| EQ | 9 | high gain | -24 .. 24 dB | 0 dB | yes |
| EQ | 10 | high q | 0.1 .. 10 (log) | 0.4 | yes |
| Filter | 11 | filter on | off, on | off | yes |
| Filter | 12 | filter type | Flg +, formants | Flg + | yes |
| Filter | 13 | filter mix | 0 .. 100 % | 100 % | yes |
| Filter | 14 | comb freq | 8 .. 13300 Hz (log) | 330 Hz | yes |
| Filter | 22 .. 30 (+2) | formantN freq | 20 .. 20000 Hz (log) | 1000 Hz | yes |
| Filter | 23 .. 31 (+2) | formantN q | 0.5 .. 40 (log) | 10 | yes |
| Filter | 40 | formant gain | -12 .. 12 dB | 0 dB | yes |
| Out | 41 | output | -24 .. 12 dB | 0 dB | yes |
<!-- /params -->

### Gain Tool and routing

#### daw.utility: Gain Tool

A stereo signal's plumbing: which input channels, either side's phase, a DC
filter; width (0 to 400 %) or a mid / side knob, mono, bass mono below a
frequency, stereoize; a gain (-70 dB is silence), balance, mute, a linear level
and a pan. Switches crossfade, so a mute or phase flip doesn't click.

Its panel's Output section starts with its levels: the peaks coming in and going
out, left over right, as bars on one scale (-60 .. +6 dB) in their meter zones,
shown while the panel is on screen (it only measures them then). Under them the
gain and the balance are ◆ handles on tracks of their own, ┼ marking 0 dB and the
centre; clicking a track moves its handle to the pointer. The gain is shown in dB
over the bars, with the louder peak out at the end.

<!-- params daw.utility -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Input | 1 | channel | left, stereo, right, swap | stereo | yes |
| Input | 2 | phase left | off, on | off | yes |
| Input | 3 | phase right | off, on | off | yes |
| Input | 4 | dc | off, on | off | yes |
| Width | 5 | width mode | width, mid/side | width | yes |
| Width | 6 | width | 0 .. 400 % | 100 % | yes |
| Width | 7 | mid/side | -100 .. 100 % | 0 % | yes |
| Width | 8 | mono | off, on | off | yes |
| Width | 9 | bass mono | off, on | off | yes |
| Width | 10 | bass freq | 50 .. 500 Hz (log) | 120 Hz | yes |
| Output | 11 | gain | -70 .. 35 dB | 0 dB | yes |
| Output | 12 | balance | -1 .. 1 | 0 | yes |
| Output | 13 | mute | off, on | off | yes |
| Output | 14 | level | 0 .. 100 % | 100 % | yes |
| Width | 15 | stereoize | off, delay, diffuse | off | yes |
| Width | 16 | stz time | 1 .. 20 ms | 6 ms | yes |
| Output | 17 | pan | -100 .. 100 % | 0 % | yes |
<!-- /params -->

#### daw.imager: Stereo Width

A multiband stereo imager at linear phase. Up to four bands, each with a width
from mono (-100) to twice as wide (+100). Stereoize adds a band's mid to its side
through a delay or a diffuser, as far as its width is past 0. Recover puts what a
narrowed band loses from its side into the mid. It's late by 8 ms, and 17.5 ms
more with recover. Changing the bands, splits or recover makes a new instance.

Its Bands section starts with a picture of its bands over 20 Hz .. 20 kHz: the
splits are ▼ handles on a row of their own on top, and each band's width is a bar
from the middle -- up and blue to twice as wide, down and red to mono -- with a
◆ handle up the band's own stretch. Clicking a band moves its width to the
pointer; clicking the splits' row moves the nearest split.

<!-- params daw.imager -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Bands | 1 | bands | 1, 2, 3, 4 | 4 | no, rebuilds |
| Bands | 2 .. 4 (+1) | split N | 20 .. 20000 Hz (log) | 140 Hz, 2000 Hz, 10000 Hz | no, rebuilds |
| Width | 5 .. 8 (+1) | width N | -100 .. 100 % | 0 % | yes |
| Stereo | 9 | stereoize | off, delay, diffuse | off | yes |
| Stereo | 10 | stz time | 1 .. 20 ms | 6 ms | yes |
| Stereo | 11 | recover | off, on | off | no, rebuilds |
| Stereo | 12 | recover gain | -60 .. 12 dB | 0 dB | yes |
<!-- /params -->

#### daw.receive: Receive

Another track's audio, from its side input, summed into this chain at a gain.
Unrouted, it passes the chain's signal unchanged.

<!-- params daw.receive -->
| ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- |
| 1 | gain | -70 .. 24 dB | 0 dB | no |
<!-- /params -->

## Monitors

Monitors show what passes through them and never touch it: no latency, no tail.
They go anywhere an effect goes, and the screen picks them from the same list.
Their parameters are the display's. In kitty with a look they're images; elsewhere
half blocks.

### daw.mon.loudness: Loudness Meter

EBU R128 momentary, short-term and integrated loudness, loudness range, true
peak and the maxima, with a history against a target. It measures every frame on
the realtime side; momentary and short-term move every 2.5 ms, integrated and
the range every 100 ms (the standard's step), and the history slides on
smoothly between its points. It counts while playing or always, and forgets at
Play.

<!-- params daw.mon.loudness -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Display | 1 | target | -36 .. -6 LU | -14 LU | no |
| Display | 2 | history | 5 .. 120 s (log) | 30 s | no |
| Display | 3 | measure | Playing, Always | Playing | no |
| Display | 4 | reset on play | off, on | on | no |
<!-- /params -->

### daw.mon.spectrum: Spectrum

Bars, a waterfall or both over a log-frequency axis with a piano whose keys light
with what's sounding, by channel (L+R, left, right, mid, side).

<!-- params daw.mon.spectrum -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Display | 1 | mode | Both, Bars, Waterfall | Both | no |
| Display | 2 | channel | L+R, Left, Right, Mid, Side | L+R | no |
| Display | 3 | resolution | Fast, Normal, Fine | Normal | no |
| Display | 4 | floor | -120 .. -40 dB | -90 dB | no |
| Display | 5 | tilt | 0 .. 6 dB | 3 dB | no |
| Display | 6 | release | 10 .. 2000 ms (log) | 250 ms | no |
| Display | 7 | keys | off, on | on | no |
| Display | 8 | freeze | off, on | off | no |
<!-- /params -->

### daw.mon.notes: Notes & Key

The root, the chord, the key, the strongest notes with their cents, and the
twelve pitch classes.

<!-- params daw.mon.notes -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Display | 1 | floor | -90 .. -20 dB | -60 dB | no |
| Display | 2 | key memory | 1 .. 120 s (log) | 20 s | no |
| Display | 3 | channel | L+R, Left, Right, Mid, Side | L+R | no |
<!-- /params -->

### daw.mon.scope: Oscilloscope

A waveform locked to its pitch or free over a time.

<!-- params daw.mon.scope -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Display | 1 | mode | Locked, Free | Locked | no |
| Display | 2 | time | 1 .. 500 ms (log) | 20 ms | no |
| Display | 3 | channel | L / R, L+R | L / R | no |
| Display | 4 | gain | -12 .. 36 dB | 0 dB | no |
| Display | 5 | freeze | off, on | off | no |
<!-- /params -->

### daw.mon.stereo: Vectorscope

Phosphor display with correlation, width and balance.

<!-- params daw.mon.stereo -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Display | 1 | zoom | -12 .. 36 dB | 0 dB | no |
| Display | 2 | decay | 20 .. 2000 ms (log) | 200 ms | no |
<!-- /params -->

## Racks

A rack holds chains side by side and is itself a device in a chain, so racks nest.
Each chain has a mixer (volume, pan, mute, solo) and, in a rack that takes notes,
zones: a key range, a velocity range and a selector range. Every rack has:

- **Eight macros** (0 to 127), each moving any number of knobs inside the rack
  between a min and a max of their own. `1` to `8` map the focused knob with the
  keyboard off.
- **A selector** (0 to 127) that chains answer by their selector range.
- **Eight modulators**, each off, an LFO, random or an envelope, worked out every
  32 frames. A route adds a modulator's value times a depth to a knob inside the
  rack or to the rack's own. Each LFO can have a drawn shape of up to 32 points.

### daw.instrument_rack: Layer Rack

Instruments in parallel, with their MIDI and audio effects, layered or split by
zones. The chains are summed.

<!-- params daw.instrument_rack -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Macros | 1 | selector | 0 .. 127 (whole) | 0 | yes |
| Macros | 2 .. 9 (+1) | macro N | 0 .. 127 | 0 | yes |
| Mod 1 .. Mod 8 | 100 .. 212 (+16) | modN kind | off, lfo, random, envelope | off | no |
| Mod 1 .. Mod 8 | 101 .. 213 (+16) | modN shape | sine, triangle, saw up, saw dn, square, drawn | sine | yes |
| Mod 1 .. Mod 8 | 102 .. 214 (+16) | modN rate | 0.01 .. 40 Hz (log) | 1 Hz | yes |
| Mod 1 .. Mod 8 | 103 .. 215 (+16) | modN sync | off, on | off | yes |
| Mod 1 .. Mod 8 | 104 .. 216 (+16) | modN div | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/4 | yes |
| Mod 1 .. Mod 8 | 105 .. 217 (+16) | modN phase | 0 .. 360 ° | 0 ° | yes |
| Mod 1 .. Mod 8 | 106 .. 218 (+16) | modN smooth | 0 .. 100 % | 0 % | yes |
| Mod 1 .. Mod 8 | 107 .. 219 (+16) | modN unipolar | off, on | off | yes |
| Mod 1 .. Mod 8 | 108 .. 220 (+16) | modN attack | 0.1 .. 10000 ms (log) | 10 ms | yes |
| Mod 1 .. Mod 8 | 113 .. 225 (+16) | modN attack slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 109 .. 221 (+16) | modN decay | 1 .. 10000 ms (log) | 300 ms | yes |
| Mod 1 .. Mod 8 | 114 .. 226 (+16) | modN decay slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 110 .. 222 (+16) | modN sustain | 0 .. 100 % | 50 % | yes |
| Mod 1 .. Mod 8 | 111 .. 223 (+16) | modN release | 1 .. 20000 ms (log) | 500 ms | yes |
| Mod 1 .. Mod 8 | 115 .. 227 (+16) | modN release slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 112 .. 224 (+16) | modN retrig | off, on, once | off | yes |

Not on the panel, and not saved: split 1, split 2, split 3, split 4. 776 more hold drawn points or partials, set in an editor.
<!-- /params -->

### daw.drum_rack: Pad Rack

An layer rack whose chains are pads: each takes one note and plays it as
another (C3 by default, so a sampler plays its sample as it is), with choke groups
among them. It can hold returns of its own, under its pads. Loading a folder of
drum samples with `shift+Enter` makes one. Its parameters are the Instrument
Rack's.

### daw.midi_rack: Note FX Rack

MIDI effects in parallel, with what each chain gives merged into what follows it;
an empty chain passes what it takes. Its parameters are the Layer Rack's.

### daw.effect_rack: FX Rack

Audio effects in parallel, the chains summed. Its menu can split the input instead
of feeding every chain the same audio:

| Split | Each chain gets |
| --- | --- |
| whole | everything |
| bands | a band of up to five, at the rack's split points, summing flat |
| bands at 12 dB | the same with a gentler slope |
| bands, linear phase | the same at linear phase |
| mid / side | mid, then side, decoded on the way out |
| left / right | left, then right |

Chains past the parts get nothing. Its Mix group is the chains' sum against what
came in, and a gain after; the dry is delayed to meet chains with latency.

<!-- params daw.effect_rack -->
| Group | ID | Parameter | Range | Default | Automated |
| --- | --- | --- | --- | --- | --- |
| Macros | 1 | selector | 0 .. 127 (whole) | 0 | yes |
| Macros | 2 .. 9 (+1) | macro N | 0 .. 127 | 0 | yes |
| Macros | 11 .. 14 (+1) | split N | 20 .. 20000 Hz (log) | 120 Hz, 2500 Hz, 6000 Hz, 12000 Hz | yes |
| Mod 1 .. Mod 8 | 100 .. 212 (+16) | modN kind | off, lfo, random, envelope | off | no |
| Mod 1 .. Mod 8 | 101 .. 213 (+16) | modN shape | sine, triangle, saw up, saw dn, square, drawn | sine | yes |
| Mod 1 .. Mod 8 | 102 .. 214 (+16) | modN rate | 0.01 .. 40 Hz (log) | 1 Hz | yes |
| Mod 1 .. Mod 8 | 103 .. 215 (+16) | modN sync | off, on | off | yes |
| Mod 1 .. Mod 8 | 104 .. 216 (+16) | modN div | 2 bars, 1 bar, 1/2, 1/4, 1/8, 1/16, 1/32, 1/4T, 1/8T, 1/16T, 1/4., 1/8. | 1/4 | yes |
| Mod 1 .. Mod 8 | 105 .. 217 (+16) | modN phase | 0 .. 360 ° | 0 ° | yes |
| Mod 1 .. Mod 8 | 106 .. 218 (+16) | modN smooth | 0 .. 100 % | 0 % | yes |
| Mod 1 .. Mod 8 | 107 .. 219 (+16) | modN unipolar | off, on | off | yes |
| Mod 1 .. Mod 8 | 108 .. 220 (+16) | modN attack | 0.1 .. 10000 ms (log) | 10 ms | yes |
| Mod 1 .. Mod 8 | 113 .. 225 (+16) | modN attack slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 109 .. 221 (+16) | modN decay | 1 .. 10000 ms (log) | 300 ms | yes |
| Mod 1 .. Mod 8 | 114 .. 226 (+16) | modN decay slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 110 .. 222 (+16) | modN sustain | 0 .. 100 % | 50 % | yes |
| Mod 1 .. Mod 8 | 111 .. 223 (+16) | modN release | 1 .. 20000 ms (log) | 500 ms | yes |
| Mod 1 .. Mod 8 | 115 .. 227 (+16) | modN release slope | -1 .. 1 | 0 | yes |
| Mod 1 .. Mod 8 | 112 .. 224 (+16) | modN retrig | off, on, once | off | yes |
| Mix | 2000 | dry/wet | 0 .. 100 % | 100 % | yes |
| Mix | 2001 | gain | -70 .. 24 dB | 0 dB | yes |

776 more hold drawn points or partials, set in an editor.
<!-- /params -->
