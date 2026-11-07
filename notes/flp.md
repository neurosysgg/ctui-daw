# FL Studio projects into ctui-daw

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

The question (session 61): how close to a 1:1 FL Studio ->
ctui-daw converter can we get, what an (zipped) .flp holds, and whether
to write our own reader. Answer: the structure, notes, audio, mixer and
routing, and every third-party VST3 that exists on Linux (with its
patch) can come across faithfully; FL's own plugins (Sytrus, Harmor,
Effector, Gross Beat, Patcher, ...) can't -- their states are private,
and the limit is them, not the file. Our own reader, in C in ctui-daw
next to the `.dawproject` import, straight into a project: not through
DawVert and `.dawproject` (flp2bitwig's route), which
loses the routing, the tempo and the automation on the way. Steps
fl1-fl5 below; fl1 and fl2 built in sessions 61 and 62.

## The corpus (session 61)

The import corpus (a drive of FL projects: the loose .flp and those
inside FL's zipped packages): 1251 files, FL 2 to
26.1 (12: 345, 20: 173, 24: 111, 25: 383, 26: 14), PPQ 96 in all but 14
(48 or 72). Backups repeat projects, so the counts below are weights,
not songs. The probes (Python, scratch) census event ids, plugin names
and the wrapper's records; worth keeping as a ctui-daw tool
(`tools/flp_census.py`) with fl1.

Test material besides: project A (FL 25.2, 71 tracks, ~15000 notes, 365
audio clips, flp2bitwig's reference), a riddim (FL 26.1), project B (a
DnB song, FL 25.2, a FLAC render beside it: 16 bars at 178 BPM, 21.84
s), "hello world MIDI" (an older FL that crashes DawVert on a 24-byte
note), an FL VM to make files with one knob changed (ground truth for
the layouts).

## The file

- **Container**: `FLhd` (length 6: format i16, channels u16, PPQ u16),
  then `FLdt` (length u32) holding one stream of events: an id byte,
  then by its range 0-63 a byte, 64-127 a u16, 128-191 a u32, 192-255 a
  LEB128 length and that many bytes. No nesting: state is positional --
  event 64 starts a channel, 65 a pattern, 99 an arrangement, 236 a
  mixer insert, and what follows belongs to the last one started.
  Little-endian throughout.
- **The quirk found here**: FL 25.2+ (all 272 such files) writes event
  172 near the top with **3** bytes (`01 01 00`), not 4. A reader that
  trusts the size rule slips a byte, reads FL's UTF-16 "FL Studio ..."
  string as pairs of byte events, and comes back in step a few events
  later -- after the tempo. That's why DawVert reads 120 BPM for every
  FL 25.2+ project (flp2bitwig's riddim: it's at 150; its comment's 135
  is stale). With 172 read as 3 bytes every file parses to its end and
  every one has its tempo.
- **Text**: UTF-16LE from FL 11.5-ish, ASCII/UTF-8 before (a channel's
  name decoded the wrong way shows as CJK mojibake); decide per string
  (even length ending in `00 00`, zero high bytes).
- **The zip package**: the .flp and the samples it uses, flat (one
  folder). The .flp's paths stay Windows paths (`C:\Users\...`,
  `%FLStudioFactoryData%\...`, `%USERPROFILE%\...`): a sample is found by
  its file name among the zip's members, then under the installed packs
  (notes/daw.md's FL Studio packs), else reported missing.

### What the events hold (DawVert's reader as the map, checked here)

DawVert (its `objects/file_proj/proj_flp.py`, `_flp/*.py`) and PyFLP
document most layouts; both are GPL-3 and ctui-daw is MIT, so they're
read as documentation, nothing copied.

- **Project**: 156 tempo x1000 (older: 66 coarse + 93 fine); 17 / 18
  signature; 80 main pitch; 11 swing; 9 loop on; 194 title, 195
  comment, 206 genre, 207 artist; 199 version string, 159 build; 216 /
  225 the initial values of automatable controls (12-byte records:
  u32, a target id, an i32 value; `main/tempo`, target 0x40000005, holds
  the tempo again in x1000).
- **Channels** (the channel rack; 64 = index): 21 type (0 sampler, 2
  plugin, 3 layer, 4 audio clip, 5 automation clip), 203 name, 128
  colour, 0 enabled, 22 the mixer insert it feeds, 196 its sample's path,
  135 root note (60 = C5), 143 sample flags (8 loop), 219 volume / pan /
  pitch, 215 the long params block (arp, stretching, key range, ...),
  218 envelopes / LFOs, 221 polyphony, 94 a layer's children, 201 the
  plugin's internal name ("Fruity Wrapper" for third-party), 212 its
  window, 213 its state.
- **Patterns** (65 = index): 224 notes, 24 bytes each -- position u32
  (ticks), flags u16 (8: a slide), the channel u16, length u32, key u16,
  group u16, fine pitch u8 (120 = 0), u8, release u8, MIDI channel u8,
  pan u8 (64 = centre), velocity u8 (100 = FL's default, 128 max), mod X,
  mod Y; 193 name, 150 colour; 223 pattern-recorded automation.
- **Arrangements** (99 = index; the first is "the" playlist): 241 name;
  233 the playlist items -- 32 bytes (old), 60 (FL 20.99+), 80 (FL
  25.2+: 20 bytes more, ending in a double 1.0, meaning unknown), 88
  (FL 26.1: 8 more, `ffffffff 00000000`; DawVert's patch doesn't know
  it); the size is found by u16 20480 (`patternbase`) at offset 4 of
  each. Each:
  position u32 and length u32 (ticks), the item u16 (> 20480: pattern
  `item - 20480`, else a channel: an audio or automation clip), track
  u32 (playlist track = 500 - it; FL 12: 200 - it), flags u16 (0x2000
  muted -- FL 25-26, session 82: what Consolidate leaves under its
  render; 0x1000, read as muted before, is on clips that play), start / end offsets (a pattern's: u32 ticks, 0xffffffff none;
  an audio clip's: f32 **milliseconds into the sample** -- checked: 3
  beats at 178 BPM stored as 1011.236), then id, fade in / out lengths
  (ms) and tensions, volume (f32). 238 / 239 a playlist track's
  settings and name. 148 a time marker (type << 24 | position; 8 a
  signature change with 33 / 34), 205 its name.
- **Audio stretching** (215, the channel's params, at 96): FL 25+
  writes the time as an **f32**: the whole sample spans `time / 192`
  beats, times `2^(mult / 10000)` (the multiplier at 104, i32); pitch
  (cents) at 100, the mode at 108 (-2 most, 5 seen; which keep pitch is
  unknown). Checked on project A's clips against each item's own
  sample span (end - start offset) over its length: a cymbal 2.000
  predicted / 1.999 measured, the tom roll 1.067 / 1.067, a rain layer
  1.143 / 1.143, a second cymbal with a multiplier of 760 1.138 / 1.138.
  Older files write an integer there (DawVert's /384), unchecked.
- **Mixer inserts** (236 each, in order from the master; FL 25 stores
  only up to the last one used, project B 23): 236's data an f32 (its
  latency) and u32 flags (1 polarity, 2 swap L/R, 4 effects on, 8
  enabled -- off: muted --, 64 / 128 docked, 1024 separator, 4096 solo).
  The insert's **name (204), colour (149) and icon (95) come before its
  236** (DawVert's reading; checked: read that way the routing makes
  sense -- the kick -> its post insert -> the pre-master -> master --,
  read the other way the snare would feed the kick); after it its slots
  -- a plugin's 201 / 212 / 213 (203 its name), then 98 the slot's index
  (an empty slot: 98 alone) --, 235 the routing (a byte per insert, only
  up to the last one set: 1 = routed to it), 154 / 147 audio in / out.
- **A channel's insert**: FL 25 writes it as **event 104** (u16), no
  longer 22 -- why DawVert sends every channel to the master. Checked on
  project B: the kick -> 6 (its insert), the foley -> 7 (the snare's),
  the hats -> 8 (the percussion's), a bass -> 11 (the main bass bus),
  MIDI Out -> 0.
- **The mixer's values** (225: 12-byte records, a u32, a target, an
  i32). FL 2025's targets (DawVert's `unknown3`): the high half `0x7000
  + insert * 64 + slot`, the low half what -- `0x1f00` a slot on,
  `0x1f01` its mix (12800 = 100 %); for the insert itself (slot 0's
  group) `0x1fc0` volume (12800 the default, 16000 the top: FL's 0 dB
  at 80 % of the fader, +5.6 dB at its top), `0x1fc1` pan, `0x1fc2`
  stereo separation, `0x1fd0-2` its EQ's levels, `0x1fd8-a` their
  frequencies, `0x1fe0-2` their widths, `0x2000 + target` a route's
  level (written only when not 100 %: 0 = a sidechain-only route).
  The high half `0xed40 + slot` is a further insert (FL's "current",
  likely). A channel's volume is 219's second u32 (12800 = 100 %, FL's
  default 78 % = 10000), its pan the first. **The curves aren't in the
  file**: which dB a fader's value is (DawVert squares it, a guess) --
  a test project from the VM says.
- **Automation clips** are channels of type 5: 234 their points (f64
  position in beats, f64 value 0..1, tension, type), 227 the targets
  ("remote controls": target id, the clip's channel). The target ids
  decode as DawVert's `auto.py`, FL 2025's mixer targets as above (what
  flp2bitwig's 11 mixer clips were stuck on) -- fl3's.

### Third-party plugins (event 213 of a "Fruity Wrapper")

After a u32, records of (u32 id, u64 length, bytes): 1, 2 flags; 30-32
I/O; 50 the plugin's info; 51 a VST2's four-cc; 52 a VST3's class id
(16 bytes); 53 its state; 54 name; 55 its path on Windows; 56 vendor; 57
(FL 24+). ~42500 instances in the corpus, half VST2, half VST3.

- **VST3 state** (record 53): itself (u32, records): 1 a 64-byte
  header, **3 the component's state, 2 the controller's**, 4 FL's own
  (its parameter links, likely). Exactly what ctui-daw's host loads:
  `daw_vstpreset_make` (io/vstpreset.h) turns the pair into a
  .vstpreset, and `daw_plugins_resolve` loads placeholders from one (d6c4).
- **The class id** is stored in Windows' COM byte order: swapping the
  first u32 and the two u16s gives the canonical id. Checked: FL's Serum
  2 `58455356 7366 7350 6572756d20320000` is the Linux build's
  `56534558667350736572756D20320000` in ctui-daw's scan (vst3.json).
  So an FL Serum 2 comes back as Serum 2, its patch with it.
- **VST2 state**: FL's own wrapping (`f7ffffff ...`) around the
  plugin's chunk or its parameters; ctui-daw hosts no VST2, so these are
  placeholders keeping it.
- **Most used** (all FL versions): Serum (VST2) 6182, OTT 5979, LFOTool
  5262, Ozone Imager 2 4211, Serum 2 2928, Ozone Imager 2877, Disperser
  1765, kHs Limiter 1566, kHs Transient Shaper 1516, kHs Distortion 783,
  Multipass 484, Ozone 11 447, Kontakt 7/8 620, Phase Plant 337, Reaktor
  6 255. Of these only Serum 2 has a Linux build; the rest would need
  yabridge's bundles (Windows plugins as Linux VST3s, the same class ids)
  -- the states are real VST3 states, so they'd load as they were if our
  host takes yabridge's bundles (untried).

### FL's own plugins (event 201's name, instances)

Parametric EQ 2 17067, Limiter 5381, Effector 4155, WaveShaper 2932,
Reeverb 2 2758, Maximus 2073, Delay 2 1571, MIDI Out 1006, Sytrus 997,
Convolver 880, Vocodex 639, FLEX 606, LuxeVerb 488, Chorus 469, Phaser
454, Edison 241, PanOMatic 192, Harmless 185, 3x Osc 116, Delay 3 114,
Harmor 113, Multiband Compressor 100, Soundgoodizer 97, Gross Beat 51,
Patcher 60, DirectWave 57, ... Their 213 is each plugin's private
layout: worth working out (one knob at a time in the VM) only where we
have an equivalent and it's common.

## How far each part goes

| Part | Fidelity | How |
|---|---|---|
| Tempo, signature, its changes, markers, the loop | exact | |
| Notes (slides, fine pitch, pan, mod X/Y per note) | exact / as expressions | |
| Patterns -> clips | exact in sound | a pattern on the playlist split into a MIDI clip per channel, on the channel's track; FL's free playlist tracks don't survive as a layout (Bitwig and DawVert do the same) |
| Audio clips | close | offsets, fades, reverse exact; FL's stretch modes onto d7's warping |
| Channel -> insert -> insert routing | mostly exact | many channels on one insert: a group; insert-to-insert sends: returns / sends; a general graph needs "Audio To" a track, which ctui-daw lacks |
| Volume, pan, mute, slot wet | exact | |
| Automation clips | close (fl3) | onto lanes, shapes through extra points, FL 2025's targets decoded; FL's tension formula guessed, the master's none |
| VST3 with a Linux build (Serum 2) | exact, its patch | |
| VST3, Windows only (Kilohearts, Ozone, Kontakt, Phase Plant) | exact if yabridge's bundles load | untried |
| Parametric EQ 2, Limiter, Delay 2, Reeverb 2 | approximate (fl4a) | EQ Eight, limiter / compressor, delay, the FDN reverb; DawVert's layouts, scales partly guessed (the VM pins them) |
| FPC, Slicex, the channel sampler | approximate | drum rack, sampler |
| Channel arp, swing, time shift | approximate | baked into notes, or our arpeggiator |
| Patcher | its plugins as a slot's (session 94) | a rack: a chain per way through its graph; see "Patcher" below |
| Sytrus, Harmor, FLEX, Effector, Gross Beat, LuxeVerb, Maximus | no | a placeholder and a report line; or frozen to audio in the VM first |

## Steps

- **fl1 -- the reader and the structure**: `src/import/flp*.c` (the
  events, the quirk, text; channels, patterns, the first arrangement);
  the tempo, signature and markers; channels as tracks, the playlist's
  pattern items as their MIDI clips, audio clip channels as audio
  tracks with their clips (samples from the zip); the instruments --
  the sampler channel as our sampler, a VST3 as itself with its state
  (a .vstpreset made from records 3 and 2), the rest placeholders; the
  report; `ctui-daw import X.flp|X.zip FOLDER` and the browser, as
  `.dawproject`'s; a fuzzer and seeds; `tools/flp_census.py`.
- **fl2 -- the mixer**: inserts as groups / returns, routing and send
  levels, volume / pan / mute from 225, the slots' VST3s with their
  states, the rest placeholders; FL's per-channel volume / pan.
- **fl3 -- automation**: clips (234 / 227) onto lanes, tension as
  curves, multi-target clips duplicated, FL 2025's targets decoded;
  pattern automation (223); tempo automation.
- **fl4 -- FL's devices**: Parametric EQ 2 first (17000), Limiter,
  Delay 2, Reeverb 2; FPC / Slicex into the drum rack and sampler; the
  channel's arp, swing and envelopes.
- **fl5 (optional)**: "Audio To" routing, VST2 hosting, yabridge tried.

## fl1: the calls (session 61; answered: the first option of each)

1. **Tracks**: a track per channel, the patterns split into a clip
   per channel (Ableton's shape, Bitwig's and DawVert's FL import) / a
   track per playlist row.
2. **Plugins in fl1**: VST3s now, their FL state as a .vstpreset (Serum
   2 plays with its patch) / every plugin a placeholder until fl2.
3. **The sampler**: as FL plays it -- to the sample's end whatever the
   note's length, unless it loops or its volume envelope is on / the
   note's length.
4. **Leftovers**: muted playlist clips and the other arrangements
   skipped, a report line each / imported anyway.

## fl1 built (session 61)

HISTORY.md session 61 has the detail (1ef83e2).

- **The reader** (`src/import/flp.c`): FLhd, the chunks to FLdt, the
  events (172 as 3 bytes) into a document -- channels (to the first
  mixer insert), patterns, the first arrangement's items (32 / 60 / 80
  / 88 bytes), its markers; text UTF-16 from FL 11, bytes before (UTF-8
  kept, Latin-1 converted).
- **The project** (`flp_build.c`): the tempo (156, else 66 + 93, else
  FL's 140), the signature and the playlist's changes, markers; a track
  per channel in the rack's order (no track for a layer, an automation
  clip, an audio clip channel never placed: FL keeps them all, hidden;
  a disabled channel muted); a pattern item a MIDI clip per channel,
  its notes in the item's window (the start offset), a layer's on each
  of its channels, length 0 a step; an audio item from its offset (ms),
  fades, gain, a stretched one warped (its BPM from the time above,
  re-pitched); the sampler (a keymap of the sample, root key, one shot
  or looping), a VST3 placeholder with a .vstpreset (class id swapped
  from COM order), a VST2 (`.fst`) or FL's own (`.flstate`) placeholder
  keeping its state.
- **Files** (`flp_file.c`): a zip's .flp (named as the zip, else the
  first), samples by file name in the zip (extracted under
  ~/.cache/ctui-daw/flp/NAME-HASH), else beside the .flp; the work
  folder helper shared with .dawproject's (`files.c`).
- **Ways in**: `ctui-daw import X.flp|X.zip FOLDER`, any SONG argument,
  the browser (an .flp, a zip holding one: ▣).
- **Checked**: tests/flp_test.c (104: files written event by event --
  every item size, the quirk, both kinds of text, every channel kind,
  windows, the mixer's events, a .vstpreset's bytes, every truncation
  of a file; a zip and a loose .flp imported, saved, loaded back),
  `make fuzz` flp, `tools/flp_census.py --check` over the corpus.
- **Measured on the test projects**: project A (FL 26.1) 80 tracks, its
  21 Serum 2s with their patches, 8 s (its audio converted); project B
  (FL 25.2) 32 tracks in 0.05 s. Project B rendered against FL's own
  render (the FLAC beside it): the intro (audio clips) 0 ms apart,
  within 0.7 dB a bar; the drop -- Serum 2 playing its FL patches --
  within 1.5 dB with no mixer imported; the tail missing (the mixer's
  reverbs).
- Left for fl2+: the mixer and the channels' volume / pan, automation,
  FL's own devices, per-note pan / fine pitch / mod X Y, slides, an
  audio clip's pitch and reverse, the stretch modes that keep pitch
  (which are they: one knob in the VM), older files' stretch unit.

## fl2: the calls (session 62)

1. **The mixer's shape** (taken: the first): an insert a group track
   (its channels, the inserts routed into it inside), a bus only ever
   routed to beside somewhere else a return fed by sends, a route that
   fits neither reported / every insert a return (Bitwig's FX tracks;
   past 12 it breaks, insert-to-insert chains lost) / "Audio To" built
   first (fl5's), FL's graph 1:1.
2. **An insert of one channel** (taken: the first): flattened -- its
   effects after the channel's instrument on the channel's track, its
   fader folded in / always a group of one.
3. **A slot's mix below 100 %** (taken: the first): an Audio Effect
   Rack, the plugin in one chain at the wet level, an empty one at the
   dry / ignored, reported.
4. **The curves** (provisional, from memory: "100 % in FL is +6 dB"):
   a power curve through 12800 = 0 dB and 16000 = +5.6 dB for the
   faders and the route levels, a square law for the channels' volume
   knobs (12800 = 100 %), reported -- a test project from the VM can
   still pin them.

Sidechain-only routes (level 0) key the target's first effect (not
asked: the obvious default).

## fl2 built (session 62)

HISTORY.md session 62 has the detail (54129f8).

- **Read** (`flp.c`): past the first 236 the mixer's events -- an
  insert's name (204, before it), flags, slots (201 / 203 / 213, then
  98), routing (235); the channels' 104 (FL 25's insert; 22 before) and
  219 (pan, volume); 216 / 225's values in both encodings (FL 2025's
  0x7000 + insert * 64 + slot, the older 0x2000 + (insert + 128) * 64):
  slot on / mix, volume, pan, separation, the EQ's levels, route levels.
- **Built** (`flp_mixer.c`, `flp_devices.c` split from `flp_build.c`):
  what sounds (fed by a channel, or by an insert that is), the returns
  (no channel of their own, never a fed insert's only target; 12 at
  most), each other insert's place (a bus before the master), the tree
  in FL's order -- the master's channels, its inserts' groups with
  their channels then their inserts; flattened inserts on their
  channel's track; returns last. The master's slots on the project's
  master. Slots: placeholders as fl1's (a VST3 its state), off ->
  bypassed (the insert's effects switch too), a mix below 100 % a rack.
  Faders, pans, an insert off -> muted, solo; a route's level folded
  into the fader, a send's into the send. A placeholder keeps a
  sidechain route now (`daw_device_route`: the plan reads only the
  buses a type has, so it's inert until the plugin's there) -- else a
  save / load dropped it before the plugin resolved.
- **Measured**: project B's tree as FL's routing has it (the kick in
  its post insert, the snare and percussion groups with their samplers,
  a wet bass layer inside the main bass bus); project A 95 tracks, its
  drums' inserts off as FL has them (the drums consolidated to audio);
  the riddim's hat in its percussion group. Against FL's render the drop stays
  within 1.4 dB; the intro and bar 5 are 14 and 36 dB down now -- the
  chains they pass through are FL's own effects and Kilohearts'
  (placeholders at unity here: a Fruity Limiter's makeup, Snap Heap ->
  Disperser -> Multipass feeding Serum 2 FX), so the level can't be
  judged until those exist (fl4, yabridge). The curves stay unverified.
- The mixer's own EQ: an EQ Eight (session 83, notes/render-tests.md;
  its curves guessed).
- Left: stereo separation, polarity / swap
  (reported); a second route that isn't a send (reported); sends from a
  return to an earlier one; MIDI Out channels' notes don't reach a
  slot's plugin; the curves (the VM).

## fl3: the calls (session 63)

The corpus first (1248 files): 812 hold automation clips, 21982 targets
(227, all 20 bytes; flags 8 but for 12). By target: a plugin's
parameter 8791 (an insert slot's 4929 + 690 in FL 2025's encoding, a
channel's 3172), a slot's on / mix 3424, the channel's volume 1933,
its param 17 1915 (FL 12 mostly; DawVert's "adjust pan" -- doubtful),
an insert's fader / pan 1954, the main pitch 1277 and volume 1067,
FL 9-11's old plugin form (`chan/grp32`) 697, the channel's
envelopes / LFOs ~400, tempo 64, route levels ~40. A clip with one
target 18417, two 1065, more 270. Points: a median of 3 a clip (2153
at most); type 0 (single curve) 187k, 2 17k, 10 16k, 1 681, the rest a
few dozen each; tensions mostly 0, the rest in -1..0. Pattern
automation (223): 342 patterns, FL 9-12 mostly.

1. **Curves** (taken: the first): exact through extra points -- a
   single curve our bend fitted to its tension, a hold a jump, double /
   smooth / stairs / pulse / wave expanded into points, thinned to a
   tolerance (the shapes pinned in the VM) / one segment each, the
   nearest bend, the rest reported.
2. **Plugin lanes** (taken: the first): kept on every device, a
   placeholder's too, by FL's parameter index -- inert until the plugin
   is there (a VST3 at once, FL's own in fl4, yabridge's later; index
   -> a VST3's parameter checked with Serum 2 in the VM) / VST3s only,
   the rest reported.
3. **A folded fader automated** (taken: the first): the automated one
   the track's volume lane, the other's static level added to each
   point in dB (clamped at +6, reported) / that insert left a group of
   one / the static level in a one-chain rack in front.
4. **Pattern automation** (taken: the first): onto the lanes at every
   placement of the pattern, steps between its values / reported.

Not asked (the obvious defaults): a clip with several targets a lane
each; a clip placed several times its window of points at each
placement, the value held between them (FL's and ours); tempo onto
the tempo map's points (linear ramps; curves expanded); a route's level
its send's lane; the main pitch, the channel's envelopes / arp / echo
and anything undecoded reported. Two meant defaults turned out to have
no home and are reported instead: the main volume and anything on the
master (ctui-daw's master is a chain, not a track: no lanes), and a
slot's mix (a rack chain's level isn't a parameter; no gain device).

## fl3 built (session 63)

HISTORY.md session 63 has the detail (be13dc8).

- **Found first**: a point's time is beats from the point before
  (DawVert sums them); an automation item's start / end offsets are f32
  beats (-1 none) in FL 12, 20 and 25 alike (not ticks, not an audio
  clip's milliseconds); the remote controls (227) come before the clips'
  points (234) and name the clip by channel number; **FL's tempo
  automation is 60 + 120 x the value in BPM**, past 1 too (checked
  against the projects' own tempos: 0.9333 = 172, 0.8333 = 160, 1.0833
  = 190, 1.1667 = 200); FL repeats a remote (project B lists one target
  eight times); 223's values are in the control's own units (12800 /
  16000 scales), a plugin's and a slot's partly f32 bits.
- **Read** (`flp.c`): 234 into absolute beats, 227, 223.
- **Built** (`flp_auto.c`): the targets decoded (a channel's volume /
  pan / plugin, an insert's fader / pan / slot / route / plugin in both
  encodings, main's tempo; the rest named in the report); a lane each,
  values converted (a fader's and a channel knob's dB by fl2's curves, a
  folded part's static dB added, clipped at +6 dB and counted); each
  placed item its window, the value held before it a jump into it.
  Shapes: straight and single-curve segments one point when the
  conversion is linear (our bend = -tension: a guess), a double curve
  two, a hold a jump, the rest sampled 32 a segment and thinned to
  0.002 of the travel (0.05 BPM for the tempo). The tempo's events
  merged with the signature's changes as the .dawproject import's are.
- **The model** (ctui-daw): a placeholder's lane keeps the parameter's
  index -- saved as `"index"`, read back, moved onto the plugin by
  `daw_plugins_resolve` (before, a save dropped it and a resolve lost
  its device).
- **Measured**: project C 13 lanes (Serum 2's onto its parameter at
  import, FL's own plugins' kept by index); project A 11 lanes, 3981
  points, the import 7.8 s as before (the audio); project B's 27
  clips aren't on its playlist (said so). The corpus under ASan clean.
- **For the VM** (one knob each): the tension formula; which segment a
  point's shape belongs to -- the one ending at it, assumed: a clip's
  last point carries a tension in 45 % of the corpus' clips, its first
  in 9 %; smooth (taken as a cosine), stairs / pulse / wave (drawn
  straight); FL's index of a VST3's parameter (taken as the plugin's:
  ctui-daw's scan filters none); and fl2's curves.
- Left (reported): the master's automation, a slot's on / mix, the main
  pitch, the channel's envelopes / arp / pitch / mod X Y, a plugin's
  values in a pattern (their units).

## fl4: the calls (session 64)

The corpus first: FL's own plugins by instances (files) -- Parametric
EQ 2 18005 (1041), Limiter 5631 (922), Effector 4155, Reeverb 2 3037
(699), Waveshaper 2958, Maximus 2128, Delay 2 1725 (808), Sytrus,
Convolver, Vocodex, FLEX, LuxeVerb, Chorus 469, Phaser 454; FPC 50,
Slicex 63, Slicer 70; the channel arpeggiator on in 91 of 62031
channels. So fl4 is FL's effects; FPC / Slicex / the arp wait. DawVert's
`data_main/datadef/fl_studio.ddef` has ~50 of the states' layouts (not
Effector, Waveshaper's curve, Maximus), its `dataset/fl_studio.dset`
each parameter's raw range and **FL's automation index** (`num`), its
`universal__n_flstudio.py` some scales (EQ 2's 20 x 1000^(raw/65536) Hz,
raw / 100 dB, width -> Q by type; Reeverb 2's; the compressor's).

1. **Scope** (taken: the first): the big four -- Parametric EQ 2 -> EQ
   Eight, Limiter -> limiter / compressor, Reeverb 2 -> reverb, Delay 2
   -> delay -- and the small ones where ours fits (Balance, Soft
   Clipper, Compressor, Stereo Enhancer); scales from DawVert, else
   read off the projects' defaults, checked in the VM last / the four /
   EQ 2 alone.
2. **EQ 2's +-18 dB** (taken: EQ Eight widened to +-18; 2298 of 124081
   bands past 15) / clamped and reported / the excess into a free band.
3. **Band pass** (899 bands; taken: a band-pass shape in c-µdsp's EQ,
   appended) / a low + high cut pair / reported.
4. **Separate dry and wet** (Reeverb 2, Delay 2; taken: a rack, the
   effect wholly wet in one chain at FL's wet level, an empty one at its
   dry) / our mix with the level folded.

## fl4a built (session 64)

HISTORY.md session 64 has the detail (45f5a9b, c-µdsp 97539b3).

- **c-µdsp**: `UDSP_EQ_BAND_PASS` appended (the SVF's band output times
  k: 0 dB at its centre, 12 dB an octave each side).
- **EQ Eight**: nine shapes (the band pass), gains +-18 dB (Ableton's
  15 widened for FL's; a lane on an EQ Eight gain made before keeps its
  0..1 and so moves a little).
- **`flp_fx.c`**: a mixer slot's Fruity plugin made ours when its state
  has the layout -- Parametric EQ 2 -> EQ Eight (gain raw / 100 dB,
  frequency 20 x 1000^(raw / 65536), width -> Q by type as DawVert,
  types -> shapes, |order| >= 2 a 48 dB cut: a guess, the level);
  Limiter -> our limiter (gain and ceiling 1000 = a linear 1.0 -- the
  projects' 1040 / 1084 / 1261 read as +0.3 / +0.7 / +2.0 dB --, release
  raw / 100 ms: a guess), in its compressor mode (byte 152) our
  compressor (threshold, makeup, times; ratio and knee not decoded);
  Reeverb 2 (versions 10000 and 10001) -> the reverb, Delay 2 -> the
  delay, each wholly wet in a rack at FL's wet level beside an empty
  chain at its dry (levels / 128); the delay's time 192 a beat (the
  projects' 192 and 144: a quarter, a dotted eighth), a division when
  it is one; Compressor (DawVert's scales), Soft Clipper (the saturator,
  guessed), Balance and Stereo Enhancer (a rack chain's level / 256 and
  pan / 128).
- **Their automation**: FL's index (DawVert's dataset's `num`) onto
  ours -- EQ 2's gains (0-6) and frequencies (7-13), Reeverb 2's first
  seven, Delay 2's feedback, the compressor's five, the value 0..1 of
  FL's raw range then our scale; Balance's level and pan onto the
  track's own volume and pan (the rack's static level out of it, the
  track's the offset): the "SIDECHAIN" track's 955-point duck in project C
  is a Balance's. Reeverb 2's dry / wet automated is reported (a rack
  chain's level isn't a parameter).
- **Measured**: project B against FL's render, the drop (bars 6-13)
  within 0.4 dB a bar (fl2: 1.4), the intro 10 dB down (14), bar 5 and
  the tail still far (Effector and Kilohearts' placeholders on that
  path). The corpus under ASan clean.
- **For the VM** (added to fl3's list): the limiter's scales and modes,
  Delay 2's time / feedback / cut, Reeverb 2's size and predelay, EQ 2's
  widths and slopes, the soft clipper; FL's automation value as 0..1 of
  the raw range.
- **Left**: Effector, Waveshaper, Maximus (no layouts: the VM), Chorus,
  Phaser, Fast Dist and the rest placeholders; FPC, Slicex, the arp
  (few). A gain device in ctui-daw would carry a rack chain's level,
  fl3's slot mix and the master's automation at once.

## Checked against FL (session 91)

The start: project D's pre-master looked "grossly wrong" (an active
Multipass with reversers from the wet bass chain on it); so FL taken as
the reference, written to our format, read back, checked for
differences. `tools/flp_verify.py` (ctui-daw) does that: FL's file read
on its own, in Python -- channels (merged by number: FL 26.1 writes a
few early records under channels' numbers), inserts (name, flags,
slots, the 225 values: on, mix, route levels), patterns' notes, the
first arrangement's items, automation clips' targets -- held against
`ctui-daw import --map` (which track each insert / channel became,
which device each slot) and project.json, then project.json saved
again and compared as text.

**Project D's pre-master is right**: FL's file has the Multipass
there (slot 6, the wet layer's chain copied), off at 0 %, with an OTT
and a Parametric EQ 2 off too; ours the same, bypassed -- the render
with and without them bit-identical. No automation clip moves them.

**What the 34 projects turned up** (all fixed, session 91):

- **Routes past a parent dropped**: an insert routed to two buses (FL
  sums every route that's on: a classic double) kept only its first
  bus; the rest reported only for named inserts (`also routed ...: left
  out`), unnamed ones silently -- a main bass bus into a wet bass layer,
  inserts into a melody bus, hat / [C] inserts into the master beside
  their bus (8 unsaid, 7 said). Now each such route is a **Receive**
  (`daw.receive`: the source track after its mixer summed in at a gain)
  at the start of the other bus's chain, the master's too, its gain that
  route's level over the parent route's (which the fader already has
  folded in).
- **FL 26.1 sets bit 8 in a slot's index** (event 98 = 263 for slot 7):
  read as out of range, the plugin dropped -- project C's master Emphasizer,
  a WaveShaper. The low byte is the slot.
- **A sidechain-only route into the master** never wired (the loop
  started at insert 1); and a sidechain went into the target's first
  effect even when that one has no side input (an EQ Eight), saved and
  then dropped on reading back (the round trip caught it). Now the
  first effect that takes one -- the insert's first if it does, else the
  next in the chain; a placeholder keeps what it was fed.
- **Muted playlist items** left out (218 across the corpus): now muted
  clips (decided), their notes and audio kept; the song's
  length still what plays; what's counted (slides, fine pitch) not
  counted twice.
- **An audio clip channel played by a pattern's notes** (FL plays its
  sample as a sampler's): the notes dropped, the channel without a
  track when it had no clips of its own (7 channels: a wob bass in
  four projects, project A's reverbed vocal). Now its sample on
  our sampler on a MIDI track ("NAME (notes)" beside its clips' track
  when it has both; that insert is never flattened then).

Left as they are, checked: a Kilohearts module switched off inside
while FL's slot is on (the module's own switch); a slot automated by a
clip that isn't on the playlist (FL loads it as saved: off); the step
sequencer's patterns (ours reads them, the checker doesn't: more clips
than items is fine).

## Patcher (session 94)

FL's Patcher among the eight render-test projects: project E x5 (a growl
chain insert's first three slots, its post chain insert's, and one on
insert 30, which gets no track: nothing plays into it) and project A x2
-- the census' 22 counted the corpus' copies of the same songs
(project C, another project, a sound-design session). Three patches: the
growl chain (Trash, Phasis, OTT, SerumFX, Ozone Imager 2, OTT, SerumFX,
OTT, Parametric EQ 2 x2, in a line), its second half (Flair, Trash, OTT,
Parametric EQ 2 x3, Ozone 11 Equalizer, OTT; a Bitcrush and an LFOTool
on branches at 0) and project E's post chain (OTT, Ozone Imager 2, kHs
Limiter; a Parametric EQ 2 and an LFOTool on a branch whose end is at
0). Project C (FL 26) has a fourth: a Frequency Splitter's bands through
Fruity Sends -- not ours yet (a plugin feeding two).

**The state** (event 213, FL 25-26 alike): a u32 4, then records -- u32
id, u64 length, the bytes (the wrapper's layout). Record 0 holds
records of its own:

- **a node**: 5000 first (40 bytes: 2, its id, ...; the field at 12 is
  no plugin / surface flag: 8 / 9 in FL 25's files, 0 / 1 in FL 26's),
  5004 the plugin's internal name ("Fruity Wrapper", "Fruity Parametric
  EQ 2", "Control Surface" the knobs' node), 5008 its name, 5010 the one
  shown ("OTT_2"), all UTF-16LE; 5005 its state -- exactly event 213's
  for a slot (a wrapper's records 1, 2, 51-57; an FL plugin's own) --,
  5007 (40 bytes, the same everywhere but a window's position), 5009 a
  port each (u32 1 events / 0 audio, its index, its id, 0, then its
  kind: 3 the audio in, 2 out, 0 a side input; a Frequency Splitter's
  bands outs 1-4), 5001 empty, the end.
- **FL's side**: 1400 (its port's id -- 1000 / 1001 --, at 12 its kind:
  7 the audio coming in, 6 the output), 1402 its name ("Audio input"),
  1401 the end. Port ids and node ids are separate spaces (a node 1000
  beside FL's port 1000 in project C).
- **a cable**: 1300 (32 bytes: the port into at 0, the port out of at 8,
  its gain an f32 at 16 -- 1 or 0 in the corpus --, 2 at 20), 1301.
- 1000-1004, 1500 and 1600 (a node's position, two floats) the window.

**Built** (ctui-daw `src/import/flp/flp_patcher.c`): the graph read, the
cables at 0 and the plugins not on a way from FL's audio to the output
dropped, what's left made as a rack -- a chain per cable out of FL's
input, followed along the cables (a plugin made by `daw_flp_plugin` as a
slot's: ours where we have it, else its placeholder with its state; the
states named "mixer III-S.N" by the node's place), the gains along the
way the chain's volume, FL's audio straight to the output an empty
chain. A plugin fed by two or feeding two (after the pruning) leaves the
whole Patcher a placeholder, reported; so does one nested past four
deep. All three patches of the eight come across: project E's growl
chain is now Trash, Phasis, Multiband (OTT), SerumFX, Utility (Imager
2), Multiband, SerumFX, Multiband, EQ Eight x2 -- four placeholders left
(Trash, Phasis, SerumFX x2) -- and the second Flair, Trash, Multiband,
EQ Eight x3, Ozone 11's Equalizer, Multiband.

**Found on the way**: Ozone 11's Equalizer alone (the VST2 id "UZAZ",
8 in the corpus besides the Patchers') is Ozone 11's state with one
module in its chain: the Ozone 11 reader takes it as it is.
