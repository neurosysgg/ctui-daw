# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: ctui-wm's `notes/daw.md` ("Order (sound design first)").

## State (2026-10-16, session 4 = ctui-wm session 223)

d2d built: the synth (`daw.synth`: 16 voices / mono / legato, glide,
FM, the ZDF filter, two envelopes, two LFOs, a four-slot matrix; bend,
mod wheel and pressure from MIDI as its parameters), its DSP in c-µdsp
(lfo, adsr, zdf, FM, udsp_exp2; c-µdsp d1140c3), the panel's groups;
HISTORY.md session 4. Tried by ear by the user ("a lot of fun with the
classic dual sine FM sound").

## Next: a help menu, then d2e -- the sampler and the drum rack

**A help menu ala ctui-mus** (the user's ask, session 4): `?` opens a
popup listing the keys by section, in two columns, closed by Esc or `?`
-- ctui-mus's `src/config/keyhelp.c` (`mus_keyhelp_lines`, sections as
header lines; `mus_keyhelp_split` evening the columns) shown through its
modal (`src/gui/widgets/modal.c`, `help_title` "KEYS"). Here the lines
would come from the screen's own keys (src/ui/keys.c's keyboard, the
transport, knobs, tracks, racks), headless-testable in src/ui/ like
keys.c and layout.c; the one-line help row at the bottom can then
shrink to "? help". Whether ctui's dialog serves as the popup or ctui-mus's modal
is worth promoting to ctui: decide when building it.

Then d2e, ctui-wm's notes/daw.md "The user's calls (session 216, d2)":
the multi-sample sampler (key / velocity zones, streaming long samples
from disk), the drum rack (the sampler with one-shot zones, pads). Then
d2f (effects), d2g (macros, presets, MIDI learn).

## Open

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
