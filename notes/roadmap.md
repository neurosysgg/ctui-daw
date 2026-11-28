# After v0.1: the roadmap (draft, 2026-11-27)

What comes after the beta tag, in a proposed order to argue with. Nothing
here is decided until it's marked so; a call made moves into PLAN.md (the
step) and notes/daw.md (the decision). Sources: PLAN.md's "After v0.1"
sections and leftovers, notes/REVIEW.md's deferrals, notes/daw-gui.md.

## Proposed order

1. **v0.1.x: what daily use finds.** Fixes only, from the beta's users.
2. **v0.2: expression.** MPE in the piano roll and the instruments (below);
   CC / pitch-bend lanes in the roll come with it (the same lanes, a
   channel's instead of a note's).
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

## MPE in the piano roll

Wanted (2026-11-27): per-note pitch, pressure and timbre drawn and edited in
the roll, played by the built-ins, sent to plugins, recorded from an MPE
controller.

Where it stands (the code, 2026-11-27):
- A note is on / pitch / velocity (`DAW_NOTE_EVENT`, engine/device.h); a
  clip's DAW_NOTE the same plus its time. No per-note curve anywhere.
- MIDI in decodes poly pressure and bend (engine/midi.h, MIDI 1.0 and UMP)
  but every channel plays the selected track as one (d2c's leftovers): no
  zone, no channel-per-note.
- The instruments (synth, FM, sampler, granular) take bend and pressure as
  hidden parameters for the whole instrument, not per voice.
- Plugins: poly pressure and VST3's note expressions not sent (d6e's
  leftovers); `.dawproject`'s per-note expressions reported, not played.

What it takes, roughly in order:
- e1 the model: a note's expression curves (pitch in semitones, pressure,
  timbre / CC74; points as automation's, relative to the note's start),
  saved, undone, copied with the note. A clip's notes stay sortable as now.
- e2 the engine: a note id on every event, expression events beside the
  note events (score.h's stream and the plan's per-block list), a voice
  found by its id; realtime rules as ever (allocated when the song's built).
- e3 the built-ins: per-voice bend / pressure / timbre as modulation
  sources (the synth's matrix gets them; FM, sampler, granular their bend
  and a destination or two).
- e4 the roll: a lane under the notes for the selected note's curves (pitch
  drawn over the note itself, Bitwig's way, is the other choice), drawing
  and moving points as the automation lanes do.
- e5 in and out: MIDI in as an MPE zone (lower / upper, a channel a note,
  the master channel's bend for all), recorded into e1's curves; plugins
  sent VST3 note expressions (tuning, pressure, brightness) where they take
  them, else MPE on MIDI channels; `.dawproject`'s per-note expressions
  imported.

Calls to make before building: curves per note or per clip lane keyed by
note id; pitch drawn on the note or in a lane; MIDI 2.0's per-note
controllers now or later; what a note's expression does when it's
split, joined, quantized or transposed.

## Inbox

New ideas land here first, one line each, then get a place above.

- MPE in the piano roll (2026-11-27): the section above.
