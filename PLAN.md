# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: ctui-wm's `notes/daw.md` ("Order (sound design first)").

## State (2026-10-16, session 6 = ctui-wm session 224)

d2e built: the sampler (`daw.sampler` over SFZ-model keymaps), SFZ and
folder imports (YIN for roots, GM notes for kits), streaming from disk,
the drum rack, the browser pane with previews, ctui-mus's decoders
(Vorbis in WAV for FL's packs); HISTORY.md session 6. Committed
(ctui-daw aeab024, vendor/c-µdsp a1951ac, pushed).
Tried by the user: "confirmed working".

## Next session: d2f -- the effects

ctui-wm's notes/daw.md "The user's calls (session 216, d2)": EQ,
compressor / limiter / gate, delay, chorus, saturation, reverb -- our
own C, the kernels in c-µdsp (its CLAUDE.md: tests, a ulp.c row, a
bench row each), the devices here behind the device ABI (DAW_SPLIT,
smoothed parameters, groups for the panel, latency and tail reported;
a limiter's lookahead is the first real latency -- PDC is still open).
What exists to start from: c-µdsp's svf.c / zdf.c (filters), delay.c
(a feedback delay, its ring the caller's), shape.c (soft clip),
ballistics.c / analyze.c (levels: a compressor's detector), r128.c; the
built-in udsp.svf / udsp.delay devices (devices.c) are the shape to
follow. The user's calls (end of session 6 / ctui-wm 224):

1. **The channel strip first**: EQ, then the compressor (limiter, gate),
   then delay, chorus, saturation, reverb.
2. **The EQ a parametric of N bands**, Ableton's EQ Eight.
3. **The reverb an FDN** for now; a plate later.
4. **A sidechain now, by expanding the ABI to n buffers** -- check how
   VST3 does it and get reasonably close. What to verify against the
   SDK first: ProcessData's `inputs` / `outputs` arrays of
   AudioBusBuffers (numChannels, silenceFlags, channelBuffers32), one
   per bus; buses declared by the component (kMain / kAux,
   addAudioInput / addAudioOutput; the host's setBusArrangements,
   activateBus -- a sidechain is an aux input, off until activated);
   in-place processing only allowed, never assumed. Here: a type's
   buses (count, channels, main / aux), DAW_PROCESS's inputs /
   outputs, the plan routing a track's (or a rack chain's) output into
   another device's aux input (Ableton's "Sidechain: Audio From"); the
   built-in devices keep working through their main bus. Interleaved
   stereo stays inside (c-µdsp's kernels); a VST3 bridge copies.

Then d2g
(macros, presets, MIDI learn).

## Open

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
  yet); controllers other than an instrument's own (the synth's bend,
  mod wheel, pressure) move nothing (MIDI learn comes with macros, d2g);
  poly pressure isn't routed (no event for it, no keyboard here sends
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
  a knob); no presets until d2g; the panel is wide (20 columns at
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
