# After v0.1: the roadmap (draft, 2026-11-27; the MIDI update decided 2026-11-28)

What comes after the beta tag, in a proposed order to argue with. Nothing
here is decided until it's marked so; a call made moves into PLAN.md (the
step) and notes/daw.md (the decision). Sources: PLAN.md's "After v0.1"
sections and leftovers, notes/REVIEW.md's deferrals, notes/daw-gui.md.

## Proposed order

1. **v0.1.x: what daily use finds.** Fixes only, from the beta's users,
   beside everything below.
2. **v0.2: the MIDI update (decided 2026-11-28).** MPE, MIDI files in and
   out, MIDI out to hardware, controllers and SysEx (below). The CC /
   pitch-bend lanes in the roll come with it.
3. **v0.2: the dirt.** daw.multiband's floor gating its makeup; a better
   saw and square at the top octaves (c-µdsp); dirt reading a stem
   (notes/dirt.md). Moves goldens: one deliberate commit.
4. **v0.3: the device view's windows.** g3 a device in a window of its own,
   g4 the window's frame (notes/daw-gui.md; g4 waits on ctui / ctui-wm).
5. **Measure, then decide:** the wine bridge's process per instance
   (yabridge's groups if it's per-process cost); the three devices slower
   than what they replace (Bitcrush, Transient Shaper, Reverb); the live
   xrun count missing late cycles; convolvers' spikes.
6. **The review's deferrals** (notes/REVIEW.md): the UI's blocking send to a
   helper (a deadline to decide), a streaming mp3 reader, Xvfb's access,
   wine's orphaned helper.

## The MIDI update

Wanted (2026-11-27, widened 2026-11-28): per-note pitch, pressure and timbre
drawn and edited in the roll, played by the built-ins, sent to plugins,
recorded from an MPE controller; MIDI files imported and exported; MIDI out
to hardware synths, with their CCs and SysEx -- the user has synths to test
against.

### Where it stands (the code, 2026-11-28)

- **The events.** A note is on / pitch / velocity (`DAW_NOTE_EVENT`,
  engine/device.h; a block's `DAW_NOTE_AT` list beside `DAW_PARAM_AT`); a
  clip's DAW_NOTE the same plus its time. Nothing else travels with notes:
  no controller, bend, pressure or program event, no note id, no per-note
  curve.
- **MIDI in.** io/pw_midi.c: a pw_filter with one MIDI input port, linking
  itself to every hardware / bridge MIDI output (not Midi Through), decoding
  MIDI 1.0 bytes and UMP (engine/midi.c: running status, MIDI 2.0's channel
  voice; **SysEx skipped**, midi.c's 0xf0 case). Every channel of every
  keyboard plays the selected track (no arm, no per-track input, no
  channel filter, no zone); live controllers reach only that track's
  instruments, on channel 1's mappings; poly pressure isn't routed; no MIDI
  clock.
- **Recording.** Notes only: controllers, bend, pressure and the pedal
  aren't recorded (the pedal is held into the notes' lengths); one MIDI
  track records (the first armed).
- **MIDI out.** None: no output port, nothing sent to hardware, no clock
  out. (FL's "MIDI Out" channels are read only as LFOTool's trigger.)
- **MIDI files.** None: no .mid import or export (the importers are
  .dawproject, FL, utracker, SFZ).
- **The instruments** (synth, FM, sampler, granular) take bend and pressure
  as hidden parameters for the whole instrument, not per voice.
- **Plugins.** Live CCs go through VST3's IMidiMapping to parameters
  (vst3dev.c); never from clips; poly pressure and note expressions not
  sent; a plugin's own event output not read. `.dawproject`'s per-note
  expressions reported, not played.
- **Serum 2 probed** (2026-11-28, 2.1.5 Linux, VST3 3.7.12; a probe on
  src/vst3/'s module and instance code, not kept): its controller offers
  INoteExpressionController and INoteExpressionPhysicalUIMapping (no
  IKeyswitchController, no IMidiLearn). Four note expressions, on channel 0
  only (channels 1-15: none): Volume (type 0, unipolar, default 0.25),
  "Expr. X" (type 1, kPan's id; bipolar, absolute), Tuning (type 2,
  bipolar), "Expr. Y" (type 5, kBrightness's id; bipolar, absolute). Its
  physical mapping: X movement -> Tuning, Y movement -> Expr. Y, pressure ->
  none (so pressure goes as VST3's poly pressure event). Its IMidiMapping on
  all 16 channels: CC 0-127 and aftertouch each a proxy parameter per
  channel ("CC74 Chan 3", "Aftertouch Chan 3"), but **pitch bend one shared
  parameter on every channel** (516000001), and CC 1 the Mod Wheel on every
  channel. So MPE as channel-per-note over IMidiMapping would lose per-note
  bend: Serum 2 takes MPE as note expressions -- notes on channel 0 with
  their ids, pitch as Tuning, timbre as Expr. Y, pressure as poly pressure.
  Event buses: 16 channels in, and an event output bus (16 channels).
- **The roll.** No CC / pitch-bend lanes; the decision so far (d6e) was
  "clips hold notes; CC lanes would be automation" -- the first call below
  reopens it.

### The steps (a proposed order)

- **m0 the calls** (below), in a session of their own.
- **m1 the events.** One event stream for a block beside the notes:
  controller (7-bit and 14-bit / NRPN), bend, channel and poly pressure,
  program (with bank select), a note id on every note event, SysEx as a
  reference into a pool the song owns (allocated when it's built: the
  realtime rules). score.h's stream and the plan's per-block lists carry
  them; devices that don't take one ignore it. A guarded test.
- **m2 controllers in clips.** A clip's own controller lanes (CC, bend,
  pressure, program), saved, undone, copied, split and joined with the
  clip; played as events to the track's instrument; the roll's lanes under
  the notes, drawn and edited as the automation lanes are (points,
  tension). Recording fills them (d4c's leftovers: controllers, bend,
  pressure, the pedal).
- **m3 MIDI in, per track.** A MIDI track's input: a port (or all) and a
  channel (or all); arm and monitoring as audio tracks have; several MIDI
  tracks recording at once. Multitimbral hardware and a controller per
  track need it.
- **m4 MIDI out.** An output port on the driver (the filter's), linked to
  the ports picked (as MIDI in links itself). Two devices, as Ableton's and
  Bitwig's: **External Instrument** (the track's notes and controllers out
  to a port / channel, the synth's audio back from an input, its latency
  compensated -- d9b's graph, the round trip measured or set) and a plain
  **MIDI Out** (no audio back). Events placed at their frame in the cycle;
  MIDI clock and start / stop / song position out (and in, later). Program
  changes from a clip or the track. `make test-pw` gets a loopback (out
  into in) to check the bytes and their timing.
- **m5 SysEx.** Decoded on the way in instead of skipped; sent out; a
  clip's SysEx at a time (a patch sent at the song's start or a bar);
  a dump received into a file and a `.syx` file sent to a port (the browser
  and the CLI: a librarian's two halves, nothing per synth). The bytes are
  outside input: the parser fuzzed.
- **m6 MIDI files.** `.mid` import (SMF 0 and 1: a track per track or per
  channel, the tempo map and meters, notes, m2's controllers, programs,
  names, SysEx) through `ctui-daw import`, SONG and the browser (a file
  dropped onto a track a clip); export of a clip, a track or the song (the
  tempo map, every MIDI track's clips flattened, controllers and
  automation as CCs where they map). A new parser of outside input: fuzzed
  (tools/fuzz.py `smf`), a golden and a round trip.
- **m7 MPE.** On m1's note ids:
  - e1 the model: a note's expression curves (pitch in semitones,
    pressure, timbre / CC74; points as automation's, relative to the
    note's start), saved, undone, copied with the note. A clip's notes stay
    sortable as now.
  - e2 the engine: expression events keyed by the note id; a voice found by
    its id.
  - e3 the built-ins: per-voice bend / pressure / timbre as modulation
    sources (the synth's matrix gets them; FM, sampler, granular their bend
    and a destination or two).
  - e4 the roll: a lane under the notes for the selected note's curves
    (pitch drawn over the note itself, Bitwig's way, is the other choice),
    drawing and moving points as the automation lanes do.
  - e5 in and out: MIDI in as an MPE zone (lower / upper, a channel a
    note, the master channel's bend for all), recorded into e1's curves;
    MPE out to hardware on m4's port; plugins sent VST3 note expressions
    (tuning, brightness; pressure as poly pressure) where they take them --
    the scan records each plugin's (INoteExpressionController's list per
    channel, the physical mapping: a scan version bump) -- else MPE on MIDI
    channels (only where IMidiMapping gives bend a parameter per channel); `.dawproject`'s per-note expressions imported; m6's files
    with MPE in them.
- **m8 plugins' MIDI.** Clips' controllers to plugins (m2's lanes through
  IMidiMapping, or the parameter it names); poly pressure; a plugin's event
  output bus read, fed to another track or to m4's port (an arpeggiator
  plugin driving hardware).

m1 first: everything after it is events. m3-m5 make the hardware
playable both ways; m6 is self-contained and could go anywhere after m2;
m7 needs m1 and m2's lanes in the roll.

### Calls to make before building

- **Where controllers live**: in the clip (m2: they move with it, go out to
  hardware as MIDI, Ableton's clip envelopes / Bitwig's note-clip
  expressions) or as the track's automation onto the instrument's
  parameters (d6e's answer so far; nothing to send to hardware). Proposed:
  in the clip, automation staying for the devices' knobs.
- **MPE's curves**: per note, or per clip lane keyed by note id; pitch drawn
  on the note or in a lane; what a note's expression does when it's split,
  joined, quantized or transposed.
- **MIDI 2.0**: its per-note controllers and 32-bit values now (the
  events' resolution) or later (MIDI 1.0 and MPE on the wire).
- **MIDI out's shape**: External Instrument and MIDI Out as devices
  (proposed) or a MIDI track's output setting; one port a device or a
  routing matrix.
- **SysEx's reach**: pass-through, dumps and `.syx` files and timed events
  in clips (proposed) or a per-synth librarian (patch names, editors: not
  proposed).
- **The clock**: out only first, or in too (following an outside clock is
  the tempo map's question).
- **MIDI files**: a track per SMF track or per channel (type 0); what's
  exported of automation that has no CC.
- **The hardware at hand**: which synths (their MPE, SysEx and clock
  support) decide what's tested by hand first.

## Inbox

New ideas land here first, one line each, then get a place above.

(Empty: MPE (2026-11-27) and MIDI files / out / CC / SysEx (2026-11-28)
became the MIDI update.)
