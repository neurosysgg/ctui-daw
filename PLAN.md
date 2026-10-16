# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: ctui-wm's `notes/daw.md` ("Order (sound design first)").

## State (2026-10-16, session 8 = ctui-wm session 226)

d2g built: macros (8 a rack, min / max a mapping, nested, onto the
selector), MIDI learn (CCs, 14-bit pairs, notes as toggles; consumed
before the instruments), presets (devices and whole racks as JSON by
parameter id, in the browser), grouping a device into a rack;
HISTORY.md session 8. Committed on the user's word; MIDI learn not yet
played from their keyboard.

## Next

d3: the Arrangement view, the project file
(it reuses preset.c's device writer), undo, `.dawproject` import
(ctui-wm's notes/daw.md "d3").

## Open

- Macros and learn (d2g's leftovers): 8 macros (16 later); their names
  are fixed ("Macro 1"), not renameable; a rack always shows its nine
  knobs (Ableton folds them away); no "map mode" overview listing a
  rack's mappings (only the tags and `r` per knob); a macro on a
  selector rebuilds the song (no live crossfade between chains); the
  chain mixers' volume / pan can't be mapped (they aren't live
  parameters yet); learned controllers are the project's but the
  project isn't saved yet (d3); a learned controller isn't shown while
  it moves (no "last touched"); no takeover modes (a controller's
  jump on its first move: Ableton's pickup / value scaling).
- Presets: utrk.voice's sample isn't saved (it comes from a .utrk); no
  preset browser of their own (names, types, tags: the file browser
  lists them); a preset loaded onto a device replaces it (a new
  instance: its tail is cut); FL's .fst and VST's .vstpreset aren't
  read.

- The effects (d2f's leftovers): no meters on the screen (a compressor's
  reduction, a limiter's: `daw_dynamics_reduction` reads the instance,
  the engine would have to publish it through its atomics); no EQ curve
  drawn; EQ Eight is stereo only (no L / R, M / S), no adaptive Q, a band
  switched on or off steps; the compressor's ratio top shows "100.00"
  for infinity, no auto makeup or release, no expander; changing a
  lookahead clears its delay (a click) and nothing compensates latency
  yet (PDC); the delay has no modulation, freeze or fade / jump modes,
  its filter jumps; the saturator doesn't oversample (a hard drive
  aliases); the reverb has no early reflections, freeze or plate (the
  user's "later"), costs 73 ns a frame, and its size steps a period at
  a time.
- Sidechains: only tracks are sources (not a rack's chains), stereo
  buses only, outputs past the main one written and dropped (no
  multi-out routing); a loop is a build error (the screen skips such a
  source; a project file loading one would refuse to build).
- The screen's editing: effects only (no instruments, no racks' chains
  added), no moving, no undo; with four more keys the help scrolls at
  30 rows.

- The sampler and its loads (d2e's leftovers): loading runs on the UI
  thread (a piano ~0.2 s; a big library would stall the screen); what's
  loaded stays in the project until it's freed (a pad's replaced sample
  too: freeing it once the engine hands back the songs using it wants a
  generation count); one envelope per sampler (an SFZ's per-region
  ampeg_* aren't kept, the first region's set the knobs); the SFZ
  subset leaves out CC-driven opcodes, keyswitches, curves, per-region
  filters and effects, loop crossfades; a streamed sample's loop must
  sit in its head (a looped file is read whole); 64 streaming slots
  (more notes play their heads, counted as refused); underruns are
  counted but not shown; the reader opens a file per note on (a FLAC's
  or Vorbis's seek each time).
- The drum rack: up to 8 rows of pads (32), no banks, pads can't be
  moved or deleted from the screen, no per-pad sends / returns (d5); a
  multi-mic kit's names make many pads.
- The browser: no search, no auto-preview, no favourites; a file
  loaded with a sampler focused (not a pad) makes a new track rather
  than replacing its keymap; FL's .fst presets aren't read.

- MIDI in (d2c's leftovers): every channel of every keyboard plays the
  selected track (Ableton's "All Channels", no arm or per-track input
  yet); poly pressure isn't routed (no event for it, no keyboard here sends
  it);
  stop and locate end live notes too (they share the held set); a note
  lands a cycle late when the graph runs the MIDI filter after the
  stream (same offsets: steady, not jittery); no MIDI clock, no
  recording (d4). The screen's MIDI path itself is checked on the
  private PipeWire through the driver (`make test-pw`), not the screen.

- The synth (d2d's leftovers): its LFOs are global (a per-voice LFO
  for vibrato that starts with each note: later); no unison / spread
  (voices are mono, the device's output centred); osc 1's PolyBLEP
  assumes the unmodulated rate, so a saw or square under FM aliases
  somewhat; the voices run one after another (~1 % of a core at 16
  with FM: their lanes in a vector can wait); the controllers'
  parameters aren't smoothed by the controller's own rate (20 ms like
  a knob); the panel is wide (20 columns at
  three rows: it scrolls).
- The help (session 5): its keys are fixed text (no keymap, nothing
  rebindable yet); no one-line hints on hover the way ctui-mus's status
  row has; drawn in text, not the look's dialog frame (ctui-mus's modal
  draws one under kitty -- promoting that modal to ctui would give both
  the same popup, worth it once a third app wants one).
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
- Latency and tail are reported but nothing uses them yet (PDC;
  stopping a silent tail, freeze).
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
