# The device view's overhaul (pre-v0.1, decided 2026-11-22)

Two complaints from daily use, taken as v0.1 polish rather than features
(contained work, next to no engine): nested racks slide off the screen,
and the built-ins are "collections of knobs" -- the Multiband Compressor
barely usable. Plus: the vendored ctui bumped (its windows can ask for
server-side decorations now, or draw a frame of their own), and a look at
decorating ctui-daw's own window.

Order: g1 racks (done), g2 the panels, one device at a time, before
v0.1; g3 a device in a window of its own and g4 the window's frame after
it (decided 2026-11-22).

## g1: racks drawn as Ableton's (done, session 120)

Before: a rack was a box with its devices inside, one row down and two
taller per level, with knob rows fixed at most 3. Six deep (SNARE in
"ill" and "die motherfucker") put the innermost knobs off the bottom; each
level also cost the chain list's 14 columns, wanted or not.

Now (src/ui/layout.c, chain_view.c's strip()): a strip down the rack's
left edge -- bracket, ● on / off, ▾ fold, ≡ chain list, ◎ its knobs, the
name upright -- its own part (list, knobs) framed only if shown, then the
shown chain's devices on the rack's own rows, a bracket closing it. Three
columns a level when its part is hidden; the height never grows with
depth. The list and the knobs are each shown by default when they have
something to say (layout.h's daw_ui_rack_list / daw_ui_rack_knobs: the list
for more than one chain, a Pad Rack's pads always; the knobs for a macro
mapped, a modulator in use, a split, a knob off its default), overridden
from the strip or the rack's menu and saved (`rack_view`, the view's like
`folded`: no undo step). An empty shown chain has its own [+] (adds into
it: with the knobs hidden there's no knob to focus for `a`). `g` keeps the
focus on the grouped device's knob, not the new rack's first (hidden).

Looked at on the real thing: SNARE (six deep) through the screens runner,
every panel on one row band. The nested case in tools/screens.c holds it.

Open: the bracket colours by depth (only the panels' tint does now); the
upright name is cut at the panel's height (the frame's title has it whole
when shown); a rack with no chains has no [+] (adding needs a chain
made first, its menu's Add a chain).

## g2: the built-ins' panels

The mechanism exists: a type's `pictures` (device.h's DAW_PICTURE; `cols >
0` a picture the panel's height, its knobs after it), drawn by the screen
(FM's algorithm and waves, the convolver's response, the monitors), pixels
under kitty (monpaint.c / monpng.c), cells elsewhere. What a real panel
adds: a picture per kind, the knobs placed around it rather than in
parameter order, and live readings where they matter (read the way the
monitors read theirs: the UI side looking at the plan's state, nothing
added to the realtime path).

The audit (visible knobs, from tools/gen_devices.py's dump), each with
what would help:

Tier 1 -- many knobs, the panel is the problem:
- Multiband Compressor (32) and its LP (59): a band display -- a row a
  band, below / above thresholds as handles, the input level, the squash
  or lift live --, a crossover strip with the splits draggable, then a
  short column of knobs a band. Today one row reads "in below release in
  below release": the band only in the bottom border.
- Parametric EQ (42): the curve, its bands' nodes draggable (frequency,
  gain; the wheel q), the spectrum behind; only the selected band's knobs
  (Ableton's EQ Eight) -- 135 columns now. A window candidate (g3).
- Graphic EQ (65): the 31 gains as a bar graph drawn with the pointer
  (A / B curves), not 31 knobs.
- Vocoder (37): the bands' levels live; sections: carrier, bands,
  envelope, voices, mix.
- Synth (282 with its matrix), FM, Granular: have their views (FM view,
  the matrix, the LFO editor); the Synth's envelopes and filter as
  pictures would follow FM's.

Tier 2 -- a picture says what the knobs can't:
- Compressor, Feedback Compressor, Dynamics, Gate, Limiter, Mastering
  Limiter: the transfer curve with the level on it, a gain-reduction
  meter.
- Saturation: the shaper's curve. Transient Shaper: the envelope it
  follows. Stereo Width: the width per band. Delay: the taps in time.
  Reverb: the decay. Multi FX, Arpeggiator (its steps), Gain Tool (a meter).

Tier 3 -- eight knobs or fewer, fine as they are: Bitcrush, Chorus,
Ensemble, Dispersion, Shifter, Pitch Shifter, Filter, Simple Delay, Soft
Clip, Receive, the small MIDI effects.

Order: Multiband Compressor first (the complaint), then Parametric EQ,
then the dynamics family (one picture, six devices), then the rest by use
in the corpus.

**Multiband Compressor (done, session 121).** A picture's parameters can be
*handles* now (device.h's DAW_PICTURE.handles): not knobs, but slots of
their own (layout.h's DAW_UI_SLOT_HANDLE) on a track inside the picture,
w columns across, its ends' values and log or not in the slot. So the keys,
the knob's menu, automation, macros, learn and the matrix take them as any
knob (daw_ui_slot_knob); a press is the nearest handle on that track and
puts it at the pointer, a drag follows it (shift: the knob's fine drag,
across). The picture (ui/bands.h, screen/bands_view.c, DAW_PICTURE_BANDS):
the crossover's track (20 Hz .. 20 kHz by log, the splits ┃, their values
under them), then a band a track (the high one on top, -80 .. 0 dB): ▲ its
below, ▼ its above, the zones past them tinted, the level coming in a bar
over them, under it the level after its gain (taken off ░, added lit), the
thresholds and the gain in figures, the scale last -- three rows a band at
three knob rows, two (no figures) at two, one at one. The readings: the
device publishes each band's peak after its in gain and its compressor's
gain at the block's end in relaxed atomics (Loudness's way; nothing in the
output moved), daw_multiband_read; the screen holds the level and lets it
fall (24 dB/s), and takes readings that stop for 0.25 s as none. A band's
knobs: in, down, up (the ratios, renamed from two "ratio"s), attack,
release, out. 114 columns (98 before), the picture 40 of them.

Then, from a look at it: the bars in a level meter's zones (green, yellow
from -12 dB, red from -3: daw_ui_bands_zone, a cell's colour by the level
at its middle); under kitty a band's two rows of bars an image
(daw_ui_bands_paint: the zones past the thresholds tinted, the bars, the
thresholds as lines with their triangles, the gain's cut grey and its lift
blue -- a dark well, as the monitors'), a PNG a band flipped between two
files as monitor_view.c's, the cells when there's no image or it's partly
off; and every panel's groups apart, a column between them
(DAW_UI_GROUP_GAP) with a thin line joining the edges (┬ ┴; the look's etch
the line alone) -- a column a group wider, every device.

**The benchmark (decided 2026-11-22).** The Multiband Compressor's panel
is the bar the other overhauls are held to: what the knobs set drawn as a
picture, its parameters there as handles (keys, menus, automation as a
knob's), what it does live (meter zones, pixels under kitty, cells
elsewhere), only the knobs a picture can't say left as knobs, the sections
apart.

**Multiband Compressor LP (done, session 122).** The same picture, a band's
second threshold its limiting stage's instead of an upward one (ui/bands.h's
DAW_UI_BANDS: below or lim, NONE the other; the kind of the pair is bands.c's
knowledge of the type, as its readings are): ▼ its threshold, a second ▼ in
the limit's red past which the zone is tinted harder, ▽ grey while `lim`'s off
(still a handle). Its count of bands (1..4) says how many are drawn and get
handles, the splits between them; the figures "▼-20.0 lim -6.0" (" off"
after). Readings: daw_mbdynamics_read, each band's peak out of the crossover
(8 ms late) and its compressor's gain at the block's end as its band mix takes
it, published only by a process() that made a block (128 frames: one of 64
would publish none every other time); the shared float-in-an-atomic helpers in
fx.h now (daw_fx_publish / daw_fx_reading). A type's groups its parameters
leave unused (device.h's `unused`, from the parameters as they are, so undo
follows): not on the panel -- the LP's bands past its count. And the screen
keeps the focus on the same device's parameter when the slots move under it
(fewer bands, fewer handles; a device moved with alt+arrows, which used to
leave the focus on its neighbour).

Width: 11 knobs a band (ratio, knee, attack, release, lim, lim's ratio, knee,
attack, release, gain, mix), four columns at three rows -- a four-band LP was
~210 columns.

**One band's knobs (session 122).** A band display names its bands' groups
(DAW_PICTURE.band_group: the low band's, the rest after it) and the panel shows
only the selected band's (DAW_DEVICE.band, the view's: saved as `"band"`, not an
undo step, out of the library's hash). The band is picked by focusing one of its
handles -- a click on its track, or the keys -- (screen_frame.c, before the
layout); its name lit in the accent. Both multibands: the LP ~120 columns from
~210, the Multiband Compressor ~86 from 114. The bracket the EQ needs: the same
selection for its bands.

**Parametric EQ (session 122).** DAW_PICTURE_CURVE (ui/curve.h,
screen/curve_view.c): the response (daw_eq8_curve) over 10 Hz .. 22 kHz by log
on ±18 dB, in braille in the cells (an odd number of rows: 0 dB a row's middle)
or painted under kitty (the lift and cut tinted, the grid, discs with their
numbers in a 3 x 5 font, the picked band ringed, the focused white), the
picked band's figures on a row over it. A node is a pair of handle slots on the
whole plot (layout.h's DAW_UI_SLOT.axis, .pair: the frequency's across, the
gain's up from the bottom row); a cut's, a notch's, a band pass's its
frequency's alone, on the curve. A press takes the nearest node both ways (a
row two columns) and grabs it where it is (.node: no jump to the cell's
middle); a drag sets both as one undo step (s->key_param); the wheel over the
focused node its Q. The picture's in Out's group, and a picture naming its
bands' groups has its own group's knobs first (layout.c's slots(): lead), so
the curve comes before the band's knobs though their parameters come first.
135 columns before, ~82 now (the curve 64, Out, the picked band's on, shape,
q). Looked at painted to a PNG and in the screens case (the drag, the keys,
the wheel).

**Its spectrum (session 122, decided: the reduced buffer).** The monitors'
ring is 64 k frames (512 KB an instance) written every block; an EQ's is a
DAW_MON_TAP (engine/monitors/monitor.h): 8 k frames (64 KB, the Spectrum's
shortest analysis, 4 x 2048) written only while watched -- the UI sets `watch`
to half a second of frames every frame it draws the curve, process() counts it
down (relaxed atomics; a lost refresh is the next frame's) -- so an EQ off
screen costs a load a block. Its output, after the band's gains. The UI feeds
the frames to the Spectrum's own analysis (daw_mon_view_feed, at its defaults
but its size), its 512 bands on their own scale (-90 .. 0 dB, foot to head)
behind the curve: block eighths in the cells, a column of px under kitty.
monitor_test (unwatched nothing; watched its output, the watch run out; fed, a
tone's level; silence falling), ui_test (its heights, its pixels). Painted with
noise and a tone and looked at.

**The dynamics family (session 123).** One picture for six devices:
DAW_PICTURE_TRANSFER (ui/transfer.h, screen/transfer_view.c) on the
Compressor, the Feedback Compressor, the Gate, the Dynamics, the Limiter and
the Mastering Limiter. The level out against in on one dB scale both ways
(-60 .. 0; the Gate and the Dynamics -80 for their thresholds' range, the
limiters -48), the unity line under it, a plot ~square at three knob rows (20 x
10 cells in a picture of one slot, 24 columns). The curve is the engine's
(dynamics.h's daw_dynamics_curve, from the parameters: c-µdsp's own static
curves, the gains, makeup and mix in it; the Feedback Compressor's solved for its
detector reading the output, short of a steady level by its charge and leak --
e = v c L / (1 - L + c L) -- its auto gain left out, the curve the transients
see). fx_test holds each curve to what the device renders for a steady square
(0.05 dB). Handles: thresholds across the plot (▼ acting above, ▲ under -- the
Gate's, the Dynamics' low), a ceiling ◀ up it: an axis-1 handle alone, so the
hit test takes it by the rows and a drag by `up` (layout.c, chain_menu.c). The
zones past a handle shaded the way the curve moves a level (daw_ui_transfer_way:
the gain 6 dB past it against at it), the Gate's return dashed. Live: each device
publishes its detector's peak over a block and its gain at the block's end (fx.h's
DAW_FX_METER, the float-in-an-atomic helpers; nothing in the output moved, the
goldens the same); the screen shows the level as a dot on the curve in its meter
zone and the gain in a GR meter down from its head (24 dB the whole of it; -inf a
gate shut at no floor, said so). Pixels under kitty as the others. Width: the
Compressor and the Dynamics 68 columns from 44, the Limiter 42 from 18 (it had no group: one,
"Limiter", for the picture to sit in). A group whose parameters come again after
another's (the Dynamics' lookahead after Out) gets its picture once.

**Graphic EQ (session 123).** DAW_PICTURE_BARS (ui/bars.h,
screen/bars_view.c): one curve at a time, its 31 bands as bars up or down from 0
dB on ±16 (an even number of rows: 0 dB between two), the other curve dim behind
(dots in the cells, a line in the pixels), the output's spectrum behind both (a
DAW_MON_TAP as the Parametric EQ's, written while watched). The curve shown is
DAW_DEVICE.band (the band groups A and B), picked from tabs over the bars named
by its mode (Mid / Side, Left / Right) -- a picture's click now reaches the
screen with its place (daw_screen_bars_click); it drops the focus, which would
pick its curve back. Only the shown curve's bands are handles: a column each
(axis 1, .draw), so the keys go through 31, not 62. **Drawing**: a press puts the
band at the pointer; a drag across the bars sets every band whose column the
pointer passes, the heights between the last column set and this one
interpolated (a fast stroke leaves no gaps), all one undo step (key_param, as an
EQ node's pair). A handle up its track takes the shift fine drag vertically now
(the ceiling's too). Width: ~50 columns, from about 190 (62 knobs past a
200-column screen).

**Vocoder (session 123).** DAW_PICTURE_FILTERBANK (ui/filterbank.h,
screen/fbank_view.c) at the head of its Filterbank section: the bands at their
centres over 20 Hz .. 20 kHz by log (daw_vocoder_band_hz, the tuning's own
arithmetic: low and high swapped when crossed, a semitone at least), each a bar
of the modulator's envelope there on the gate's scale (-70 .. 0 dB), dim under
the gate (it silences them). The readings: each band's follower envelope at a
block's end, the louder side's, in relaxed atomics (daw_vocoder_read; the bits
the same). Handles: low and high across by log, the gate up (shaded outside the
range, a line once on). **Sections**: its carrier's own knobs in groups of their
own, appended (a group's index is what a fold is saved by) -- Noise (rate,
density), Tracking (its range, wave, pitch) -- shown only for their carrier
(`unused`). And, for every device, **a group's knobs gathered at its first**
(layout.c's slots(): an order by group of first appearance) -- the Vocodex
knobs appended after Out came back as second Filterbank, Envelope and Carrier
sections; the Dynamics' lookahead a second Dynamics; the Reverb's Input / Tail
alternating five times. Rack types have 919 parameters (the order's buffer
2048; past it, as they come). Width ~128 (130), its sections each once.

Tier 1 done. Next, in a fresh session (decided 2026-11-22): tier 2 by use in
the corpus (Saturation's shaper, the
Transient Shaper's envelope, Stereo Width, Delay's taps, Reverb's decay, Multi
FX, Arpeggiator, Gain Tool).

**Tier 2 (session 124).** By use in the corpus (its projects' device counts):
the Gain Tool 595, the Transient Shaper 115, Saturation 90, the Delay 85, the
Reverb 40, Stereo Width 25, Multi FX 8, the Arpeggiator none. Two ways of
drawing what the knobs set came out of it: a **closed form** from the engine
where there is one (Saturation's curve, daw_saturator_curve, held to a render
of a ramp to the bit), and the **device's own code run on a made-up input**
on the UI side where there isn't (the Transient Shaper's followers on a hit,
the Delay's lines and the Reverb's FDN on an impulse: daw_transient_response,
daw_delay_response, daw_reverb_response -- an instance calloc'd, set, fed,
freed; never the playing one). The heavy ones (the Delay's 2 s, the Reverb's
up to 4 s) are kept by the screen and worked out again only when a parameter,
the tempo, the rate or the picture's width changes. And readings **taken only
while watched** (the EQ's tap's way: the UI sets a countdown each frame it
draws, process() counts it down) wherever a device is common enough that a
block's loop would cost: the Gain Tool's peaks in and out (fx.h's
DAW_FX_LEVELS), the Transient Shaper's trace. Saturation's input peak is a
DAW_FX_METER (one loop over the input a block, as the dynamics').

- **Saturation** (ui/shaper.h, DAW_PICTURE_SHAPER): a sample out against in,
  -1 .. 1, over the dry line; the right's curve dim beside the left's with a
  spread; drive a ◀ handle up the right edge (-12 .. 36 dB), bias a ▼ across;
  live, the stretch of the curve the input's peak sweeps lit in its meter zone.
  It had no groups: Shaper and Out now. 24 columns.
- **Gain Tool** (ui/levels.h, DAW_PICTURE_LEVELS): peaks in and out, left over
  right, on -60 .. +6 dB in their meter zones; gain and balance ◆ handles on
  tracks of their own under them (gain's track its whole -70 .. +35). In the
  Output section.
- **Transient Shaper** (ui/onset.h, DAW_PICTURE_TRANSIENT): a hit (-6 dB,
  falling 60 dB a second) dim and the same through its followers over 0.4 s,
  raised blue, cut red; attack, pump and sustain handles each up its own
  stretch of the time (onset, dip, tail; a slot's columns are its hit area, so
  three axis-1 handles side by side need no pairing), the pump's reversed
  (down as it deepens: lo 100, hi 0); under it a history of the gain it puts on
  (an entry each 256 frames, 128 of them: 0.7 s), the level it follows dim
  behind. 32 columns (cols 2).
- **Delay** (ui/taps.h, DAW_PICTURE_TAPS): an impulse's repeats over 2 s, the
  left's up from the middle, the right's down, against the loudest (the band
  filter lowers an impulse's peak a lot), three px wide at least; feedback ◀ up;
  the times across their halves only while free, one over both while linked
  (layout.c places the tracks from the parameters: a synced time has no handle,
  the divisions' knobs set it). The song's tempo at its start.
- **Reverb** (ui/decay.h, DAW_PICTURE_DECAY): energy by log time 1 ms .. 60 s,
  the wet whole and its highs over 4 kHz (a one-pole's high pass) -- damping
  shows as the highs falling faster; worked out for predelay + 1.2 decays (at
  most 4 s), carried on at the decay's slope past that, dotted. Predelay ▼
  across the upper half, decay ▲ across the lower, both log on the one time
  (the slots' ends in ms and in s). The predelay's knob left Input for it.
- **Stereo Width** (ui/widths.h, DAW_PICTURE_WIDTHS): the bands over 20 Hz ..
  20 kHz by log, splits ▼ on a row of their own on top, each band's width a bar
  from the middle (up blue, down red to mono) with a handle up its own columns
  (moving with the splits: layout.c lays them out from the parameters each
  time). A group whose parameters are all handles has no slot for a picture:
  it sits in Bands, before the count. No live reading (linear phase, static).

- **Multi FX** (ui/response.h, DAW_PICTURE_RESPONSE): its frequency response --
  an impulse through its EQ and filter (the Downsample left out: a hold isn't a
  response), 16 k frames FFT'd (c-µdsp's), each point the loudest bin in its
  stretch --, raised blue, cut red on ±24 dB; the shelves as node pairs (the
  Parametric EQ's slots), the filter's frequencies (the comb's, or the five
  formants') ▼ on a row of their own over it. In the EQ group.
- **Arpeggiator** (ui/steps.h, DAW_PICTURE_STEPS): what it plays of a Cmaj7
  held for two bars at 120 BPM (daw_arp_pattern: the device's process() driven
  with a tempo map, its notes out back into steps), a piano roll in half blocks
  or pixels, the rows fitted to its pitches (an octave at least), brighter the
  louder. No handles (rate, gate, style are lists and knobs; a picture alone).

Tier 2 done. Left: the Gain Tool's width, mid / side and pan as knobs still;
Saturation's dynamics drawn as a steady level sees it; the Delay's duck not in
its picture; the Arpeggiator's held keys (a playing instance's) not shown, its
step not live; a live reading for Stereo Width (per band side against mid)
would need the mid split too.

## g3: a device in a window of its own (after v0.1)

For the EQ and the analyzers: a VST's editor has one; ours could too.
Open: how. ctui-daw's screen is one CTUI_SCREEN in one ctui_app loop;
ctui_hostwin_open makes a window over a link to ctui-host, but a second
screen in the same process is untried in ctui. Choices: a second
hostwin + screen if ctui can run two (a ctui change, in ../ctui first),
or a helper process as the plugins' editors are (state over a pipe:
heavier). Without ctui-host (a plain terminal) there's no window either
way: the panel stays in the chain, or opens full-size in the detail area.

## g4: the window's frame (v0.2, moved up 2026-11-30)

vendor/ctui at 8b849c5 (from b972126): xdg-decoration asked for by every
toplevel, `ctui_wl_decorate()` for a frame of the app's own. ctui-daw
doesn't open a Wayland surface itself: `-w` asks ctui-host for a window
over the link (link/hostwin.h), so the compositor's frame comes through
ctui-host as rebuilt. A frame of ctui-daw's own (the menu bar as a header
bar: the project's name, minimize / maximize / close, a drag moving the
window) needs the link to carry move / resize / minimize / maximize to the
host -- a hostwin message, ctui and ctui-wm's change before it's ours.

Moved up to v0.2 (2026-11-30) by going round the link: ctui-daw opens its
own window through ctui's CTUI_HOST (vk/host.h, ctui-mus's way) when no
ctui-host is there, and draws its frame on that; the link's frame waits on
ctui-wm as before. The steps g4a-g4c: notes/roadmap.md "The frame".
