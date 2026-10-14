# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: ctui-wm's `notes/daw.md` ("Order (sound design first)").

## State (2026-10-14, session 1 = ctui-wm session 215)

d0 done: the engine's tree (groups, chains, racks, zones, solo / mute),
exact tempo, the plan, the offline render, µOS's tracker voice and
effects over c-µdsp's new synthesis half, `.utrk` import rendering
bit-identical to µOS's export. No screen, no realtime yet.

## Next: d1 -- realtime

- The I/O adapter interface (process N frames: inputs, outputs, MIDI,
  latency) with a null driver (tests, the offline render behind it).
- The `pw_filter` adapter (notes/daw.md "I/O": PipeWire's own API first,
  JACK later): `node.latency` requested while playing / armed and given
  back when idle; rtkit priority; FTZ/DAZ on the thread.
- Plans handed to the realtime thread: an SPSC command ring (ctui-mus's
  `router/ring_buffer.h` shape) UI -> RT, a seqlock state out RT -> UI
  (playhead, meters, xruns, load); a new plan swapped in by pointer, the
  old one freed by the UI after the RT side acks; **device instances
  kept across plans** (matched by a stable device id), so a delay's tail
  survives an edit.
- The transport: play / stop / locate, loop range; the tempo map
  (segments, each a rational from its start); a metronome (an osc + the
  ramp).
- Meters: peak and RMS per track (c-µdsp's analysis), out through the
  state channel.
- An RT-safety check in the tests: allocation / locks on the render
  thread abort (an interposed malloc flag).
- `ctui-daw play SONG.utrk` (no screen yet: the transport from the
  terminal).

## Open

- Clip semantics for the arranger (d3): a note crossing its clip's end
  is cut there (Ableton's rule) -- the `.utrk` importer makes one clip
  per lane for the whole song meanwhile.
- utracker's automation (per-pattern breakpoints) isn't imported; it
  comes with automation lanes (d5).
- The device ABI grows with d2's parameter model: units / scales,
  smoothing, display; latency and tail reports; state save / load;
  macros on racks (8, then 16; each mapping to parameters with min /
  max).
- The delay's maximum (2 s) is fixed by its type's `size()`.
