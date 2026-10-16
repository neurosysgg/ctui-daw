# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: ctui-wm's `notes/daw.md` ("Order (sound design first)").

## State (2026-10-16, session 3 = ctui-wm session 222)

d2b built (the screen: ctui's KNOB and fader, kitty's key releases, the
chain, racks, the mixer, the computer keyboard) and d2c (MIDI in: a
PipeWire MIDI port linking itself to the system's keyboards, notes at
their frames into the selected track, sustain, all-notes-off, MIDI 1.0
and UMP), HISTORY.md session 3; `vendor/ctui` on ctui 4d89722 (its
KNOB, the fader, the key events).

## Next: d2d -- the synth

ctui-wm's notes/daw.md "The user's calls (session 216, d2)": voices
(allocation, stealing, mono / legato, glide), ADSR, LFOs, the SVF, 2-op
FM, a small modulation matrix; its DSP blocks in c-µdsp. Pitch bend and
pressure (MIDI in carries them now) are its to take. Then d2e (sampler,
drum rack), d2f (effects), d2g (macros, presets, MIDI learn).

## Open

- MIDI in (d2c's leftovers): every channel of every keyboard plays the
  selected track (Ableton's "All Channels", no arm or per-track input
  yet); controllers reach the screen but move nothing (MIDI learn comes
  with macros, d2g); bend and pressure go nowhere until the synth (d2d);
  stop and locate end live notes too (they share the held set); a note
  lands a cycle late when the graph runs the MIDI filter after the
  stream (same offsets: steady, not jittery); no MIDI clock, no
  recording (d4). The screen's MIDI path itself is checked on the
  private PipeWire through the driver (`make test-pw`), not the screen.

- The screen (d2b's leftovers): no screens case yet (ctui's C harness,
  as ctui-wm's tools/screens: the starter project, a rack shown, the
  text fallback); devices can't be added, removed or moved from it (a
  browser), nor saved (the project file: d3); a rack chain's own volume
  and pan aren't shown (M / S are); the fader is linear in dB (a
  console's taper later); notes go to the selected track only, a switch
  ends the held ones.
- A mixer's volume / pan (and a rack's selector) change by a new song:
  no glide, so a fader drag steps (a zipper on a loud tone). A mixer
  command in the engine, smoothed like the devices' parameters, would
  take them live.

- Clip semantics for the arranger (d3): a note crossing its clip's end
  is cut there (Ableton's rule) -- the `.utrk` importer makes one clip
  per lane for the whole song meanwhile.
- utracker's automation (per-pattern breakpoints) isn't imported; it
  comes with automation lanes (d5).
- The device ABI's state save / load (VST3's getState / setState) and
  macros on racks (8, then 16; each mapping to parameters with min /
  max): d2g. Latency and tail are reported but nothing uses them yet
  (PDC; stopping a silent tail, freeze).
- The delay's maximum (2 s) is fixed by its type's `size()`.
- Events reach devices at offset 0 only (the engine cuts its blocks at
  notes); the offsets are there for MIDI in (d2c) and automation (d5).
  A full queue (128 notes, 64+ changes an instance a block) drops and
  counts (daw_plan_dropped), shown nowhere yet.
- MIDI in (d2): the PipeWire node's control port (UMP,
  `spa/control/ump-utils.h`) into the cycle; live notes now come only
  through daw_engine_note, at the next cycle's start.
- Notes aren't chased: a locate into the middle of a note doesn't start
  it (Ableton does).
- Duplex for recording (d4): the driver is a playback pw_stream, since
  WirePlumber doesn't link a pw_filter (HISTORY.md session 2). Capture
  in the same cycle wants either a filter that links its own ports to
  the default devices (JACK-style, following the default) or a capture
  stream in the same driver group. Weigh at d4.
- `make test-pw` can't see the session manager's side (its script links
  the ports): a driver change gets a check on the real graph with a
  silent probe too.
- The driver doesn't reconnect after a PipeWire restart; the engine
  runs only at the project's rate (the node asks for it with
  node.rate; resampling later).
- The engine publishes meters for 256 tracks (DAW_ENGINE_METERS).
- Tempo ramps; pre-roll / count-in and punch (d4).
