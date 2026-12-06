# A DAW of our own: what's missing (study)

(Moved from the repo ctui-daw grew in; session numbers are HISTORY.md's.)

Before ctui-daw's own log (2026-10-08), the question: which individual
pieces are we missing to (theoretically) build our own DAW, and is the
generator work in the hobby OS (utone, utracker) reusable? This is an
inventory and a gap list. Session 1 (2026-10-14): the remaining calls,
Ableton's groups / racks / macros in the model, and **d0 built**
(ctui-daw 22eaaa3, c-µdsp 427f161; "d0 built" at the end).

## Short answer

Less than it sounds, because two halves exist already in two places:
**ctui-audio** (`apps/audio/`, ~5.3k lines) is a working one-take
editor -- PipeWire record and play on the realtime thread, a spool +
piece list, non-destructive edits with undo, waveform / spectrogram
lanes, WAV/FLAC export -- and **the hobby OS's utracker** (~4.1k lines) is a
working sequencer -- a tick-based song model with a text format, a
sampler, oscillators, an effect vtable (gain/pan, SVF, delay, clip),
breakpoint automation and a deterministic offline render. The portable
parts of both lift as they are (checked below).

What neither has, and what makes a DAW a DAW: a **multitrack mixer
graph** with a realtime-safe way to change it while it plays, a
**tempo map** (bars/beats <-> samples), **duplex I/O with latency
compensation** (record in time against playback), **MIDI** in any form,
**polyphonic instruments** (voices, envelopes), a **parameter model**
with smoothing for effects and automation, a **project file**, and the
**arranger / piano roll / mixer** screens. Plugin hosting (LV2/CLAP)
and time-stretch are optional on top. Ranked by size, the engine core
and the arranger UI are the two big pieces; the rest is S-M each.

## What we have (inventory)

| piece | where | state | reuse |
|---|---|---|---|
| PipeWire output, RT pull callback | `apps/audio/play.c` | works; F32, `PW_STREAM_FLAG_RT_PROCESS`, node latency 2048/rate (~43 ms), snapshot of the piece list at play start | the callback shape; latency must go down |
| PipeWire capture, RT write into a mmapped spool | `apps/audio/rec.c`, `take.c`, `spool.c` | works; 10 s pre-faulted ahead, drops counted, crash-recoverable sidecar | as is, per recording track |
| clip model: piece list, gain, linear / equal-power ramps, snapshot undo | `apps/audio/doc.c` | works for one take | becomes the audio clip; undo as is |
| decode / export | `apps/audio/decode.c`, `export.c` (libsndfile) | WAV, FLAC, mp3, ogg, opus in; WAV f32/24/16, FLAC out; only 2 channels kept | as is; dither missing |
| waveform / spectrogram summaries + raster | `apps/audio/summary.c`, `lane.c` | incremental, thread-safe reads | arranger clip bodies |
| time ruler, zoom at cursor, drag select | `apps/audio/ui/view.c`, `input.c` | app-local | seed of the arranger |
| SPSC lock-free ring, seqlock snapshot | the music player's `router/ring_buffer.h`, `router/snapshot.h` | works (player) | the RT command / state channels |
| gapless decode, ReplayGain, R128 scan | the music player (a ctui app) | works | the browser / preview player |
| analysis DSP: FFT, RMS/peak, LUFS, R128, spectrum, scope, ballistics | c-µdsp (R128 only in the music player's newer pin) | works, no alloc, SIMD | meters, analyzers |
| oscillators: sine (poly), PolyBLEP saw/square, triangle, xorshift noise; 32-bit phase | the hobby OS's `user/utone/osc.c` (218) | tested (16/16 natively) | generators, as is |
| sampler voice: Q32 position, linear interp, loop / one-shot, pitch = one multiply | the hobby OS's `user/utracker/sampler.c` (100) | tested | sampler instrument, as is |
| song model: ticks, lanes, events, patterns, order, automation breakpoints; `.utrk` text round-trips | the hobby OS's `user/utracker/song.c` (871) | tested (110/110 natively) | the pattern / MIDI-clip model's seed |
| effect vtable `UTRK_PLUGIN` + gain/pan, Chamberlin SVF, delay (500 ms), soft clip | the hobby OS's `user/utracker/fx.c` (410) | tested | the internal effect ABI's seed |
| sample-accurate tick firing inside a block, Q16 frames/tick with carried remainder | the hobby OS's `engine.c` (`fire_tick`, export loop) | tested bit-exact against a numpy model | the transport's core idea |
| WAV writer (16-bit, round-to-nearest) | the hobby OS's `wavout.c` | tested | superseded by libsndfile here |
| drawn controls: SLIDER, LEVEL, BUTTON, TOGGLE, SPLITTER, ... | ctui `src/look/control.h` | works | mixer strip parts; no knob, no vertical fader |
| draggable splitters, seek/volume sliders, scope / spectrum / spectrogram / loudness widgets | the music player's GUI (`splitbox.c`, `toolbar.c`, viz widgets) | works | mixer + arranger chrome |
| pixel mouse (`px`/`py`, motion) | ctui `core/event.h` | works | clip drag, piano-roll note drawing |
| plugin loader (dlopen, vtable, slots appended) | `src/base/plugin.h` | works; no audio slot | a DSP-ops slot if effects come from a .so |
| 46 audio effects + R128 (EQs, comp, multiband, limiter, gate, de-esser, reverbs incl. convolution, delays, chorus, phaser, pitch, mastering) | filmcraft-audio-dsp (Rust, 0 deps, 12k lines) | not pinned | the effect library, through ctui-rs |

This machine: PipeWire 1.6.9 with pipewire-jack, clock 48 kHz, quantum
1024 (min 32, max 2048), rtkit 0.14, a `PREEMPT_DYNAMIC` kernel running
full preemption; lv2 1.18.10 + lilv 0.28 (headers, **no LV2 plugins
installed**), no CLAP headers; libsndfile, libsamplerate, rubberband 4,
soundtouch, fluidsynth 2.6 installed. The ALSA sequencer is there
(only "Midi Through" and PipeWire-System on it).

## The hobby OS's generators: reusable, checked

`osc.c/h`, `song.c/h`, `fx.c/h`, `sampler.c/h`, `wavout.c/h` include
nothing but `<stdint.h>` and each other, own no memory (caller buffers,
a static instance pool in fx.c), and are MIT (the OS's LICENSE, the
same author's). Built here natively with `-std=c11 -Wall -Wextra -Wpedantic`:
**no warnings**; their host tests pass (`utracker_host_test` 110/110,
`utone_host_test` 16/16; both need `-D_DEFAULT_SOURCE` for `M_PI`, and
utracker's needs fx.c + sampler.c + osc.c linked, which its build
comment leaves out). `-Wconversion` finds 6 in fx.c; our CFLAGS don't
use it.

What stays in the OS: `utone/main.c` (its `/proc` controls and audio slot),
`utracker/engine.c`'s plumbing (`sys_audio_group_*`, `sys_shm_*`,
`/proc`) and `utracker/main.c` (the uui GUI). The engine's DSP loop
and export path are small to port -- export already mixes the lanes
itself -- and are worth porting as the *reference renderer* (below).

What they are and aren't, so nobody expects more:

- utone is an **oscillator bank**, not a synth: no envelope, filter,
  voice or modulation. Parameters are integers (`freq_millihz`, 0..1000
  amplitude). Triangle is naive (aliases).
- utracker's lanes are **monophonic** (one note per lane), envelopes a
  fixed 3 ms linear attack/release, 8 lanes, 16 patterns of 512 events,
  4 effects per lane with 6 integer parameters each, automation
  evaluated **once per block** (960 frames = 20 ms: zipper noise on fast
  moves), no tracker effect columns. Samples up to 8 s, loaded whole.
- What's genuinely good and worth keeping as a rule: events land on
  their exact sample (the block is split at tick boundaries), tempo in
  Q16 with the remainder carried (no drift), and the offline render is
  deterministic enough that an independent model matches it **bit for
  bit** (`verify_utracker_export.py`). A DAW built on that discipline
  can test its engine headless, against golden renders, the way ctui's
  tests work.
- The OS's own open list for utracker (E9: loop points, multi-pattern
  editing, MIDI file import/export, the octave/volume columns) and
  `docs/history/daw-stretch-goal.md` (a 2-operator FM "wub" synth,
  equal-power fades, FTZ) overlap with the gaps below.

webSynth (TypeScript, Web Audio, ~600 lines, stubs for VCA / ADSR /
sequencer) has no DSP of its own: nothing to lift.

## The pieces, one by one

Effort: S = days, M = a week or two, L = several weeks (sessions of the
size this repo's phases have been).

### 1. The engine core (L) -- missing

The heart, and what ctui-audio's "copy the piece list at play start"
can't grow into.

- **A graph of tracks and buses**: per track a source (audio clips,
  an instrument fed by MIDI clips, or an input), an insert chain, fader
  (gain), pan, mute / solo, sends to buses (pre/post fader), buses into
  the master; a fixed topological order, recomputed off the RT thread.
- **Realtime-safe changes while playing**: the UI thread builds a new
  graph / parameter state and hands it over; the RT thread never locks,
  allocates or blocks. Two channels: an SPSC **command ring** UI -> RT
  (param set, note on/off from the keyboard, transport) and **state
  out** RT -> UI (meters, playhead, xruns) -- the music player's ring and
  seqlock are exactly these. Whole-graph swaps by pointer exchange, the old one
  freed on the UI side after the RT thread acks (a grace "epoch").
- **Block processing with sample-accurate events**: utracker's split-
  at-event-boundary loop, generalised from ticks to any event time.
- **Plugin delay compensation (PDC)**: each node reports its latency
  (a lookahead limiter, linear-phase EQ, a resampler); parallel paths
  get delay lines to line up. Absent until something has latency, but
  the graph needs the field from day one.
- **Denormals**: FTZ/DAZ set on the RT thread (`_mm_setcsr`; on ARM
  FPCR) -- the stretch-goal doc's warning; utracker's chunk D did it.
- **Offline render = the same engine** pulled faster than realtime
  (utracker's export, ctui-audio's export path), so bounce, freeze and
  the tests all go through one code path.
- **Threading**: one RT thread first. Parallel tracks on a worker pool
  (Ardour's / Reaper's approach) is a later optimisation; design the
  graph so independent tracks *could* run in parallel (no shared
  scratch).

### 2. Transport and time (M) -- partly (utracker's ticks)

- **Tempo map**: tempo changes (steps, later ramps) and time signatures;
  musical time (bar:beat:tick, PPQN 960) <-> sample position both ways;
  utracker's Q16 frames-per-tick is the constant-tempo case.
- Play / stop / locate, **loop range**, **punch in/out**, pre-roll,
  **metronome** (a click generator: utone's sine + an envelope).
- **Snap / grid** (bars, beats, divisions, triplets; off), used by every
  editing screen.
- Sync to others (JACK transport, MIDI clock, Ableton Link): out of v1.
  (v0.2's MIDI update sends MIDI clock out; following one stays out: "m0:
  the calls" below.)

### 3. Duplex I/O with latency compensation (M) -- partly

ctui-audio records *or* plays; a DAW records while playing and puts the
take where the performer heard it.

- **One PipeWire filter node with in and out ports** (`pw_filter`),
  so capture and playback come in the same cycle -- not two `pw_stream`s
  with independent timing. Or the JACK API through pipewire-jack (a
  sample-synchronous duplex callback for free, the ecosystem's route;
  costs a libjack dependency, which is pipewire's shim here).
- **Latency**: request a small quantum (`node.latency` 128/48000 or
  256/48000 = 2.7-5.3 ms) while the DAW is armed / playing; PipeWire
  raises the graph's quantum to the largest request, and the desktop's
  quantum is 1024 now. RT priority comes through rtkit (installed).
- **Round-trip compensation**: query the ports' latency (`pw_filter`'s
  latency params / `jack_port_get_latency_range`), shift recorded takes
  by it; a loopback measurement (a click out, recorded back) as a check.
- Multichannel inputs (an interface's 8 inputs -> 8 tracks), per-track
  input monitoring (software, through the graph).
- PipeWire restarts: reconnect (ctui-audio doesn't, PLAN.md).
- The spool's playback side pre-faulted ahead, as recording already is
  (PLAN.md's parked madvise item makes it necessary).

### 4. Clips and the project (M) -- partly

- **Audio clips**: ctui-audio's piece (source, start, length, gain,
  ramps) placed on a track at a timeline position; trim, split, move,
  fades and crossfades (equal-power, exist), clip gain, loop a clip.
  Sources of any rate: see 9.
- **MIDI clips**: note events (start, length, pitch, velocity), CC /
  pitch bend lanes, quantize. utracker's pattern is a MIDI clip in all
  but name (its events are note-on with a length implied by the next
  event / OFF); one clip type could serve both the piano roll and a
  tracker view.
- **The project file**: JSON (ctui's json) of tracks, clips, routing,
  tempo map, plugin states, automation; sources referenced by path +
  hash, recorded takes in the project's folder (spool -> FLAC on save,
  or kept raw). utracker's `.utrk` reads in (import), it can't hold
  the rest.
- **Undo**: ctui-audio's snapshot-per-edit, scaled to a project
  (structural sharing, or snapshots of the edited track only).

### 5. MIDI (M) -- missing entirely

- **Input**: PipeWire's MIDI ports (one route, same graph as the audio,
  timestamps in the cycle) or the ALSA sequencer (`snd_seq`, works
  without PipeWire); hotplug.
- **The computer keyboard as a MIDI keyboard** (the tracker's way;
  kitty's key release events make it playable).
- **SMF import / export** (format 0/1, tempo map, tracks -> MIDI
  clips) -- small, a parser that wants a fuzz case.
- **MIDI out** to hardware / other apps: later (v0.2's MIDI update, m4).
- MIDI learn (a controller knob -> a parameter): with 7.

### 6. Instruments (M) -- generators exist, the synth around them doesn't

- **Voices**: polyphony with allocation and stealing, mono / legato
  modes, glide; per-voice note / velocity / pitch bend.
- **Envelopes** (ADSR, exponential segments), **LFOs**, a small
  **modulation matrix** (LFO -> cutoff / pitch / FM index: the
  stretch-goal's wub).
- From the hobby OS: utone's oscillators (fix the triangle: integrate the
  PolyBLEP square), the SVF as the voice filter, the sampler voice.
- To add: **2-operator FM** (the stretch-goal's first target), later
  wavetable; a **multi-sample sampler** (key / velocity zones, streaming
  long samples from disk instead of 8 s whole); a **drum machine** is
  the sampler with one-shot zones and a step grid.
- SoundFonts: fluidsynth is installed (LGPL, a library); an instrument
  plugin over it would give General MIDI sounds cheaply -- a call to
  make (own-code stance vs. a quick GM rack).

### 7. Effects and the parameter model (M) -- seeds exist

- **The parameter model first**: float values with range, default,
  unit, scale (linear / log / dB / Hz), display formatting, and
  **smoothing** in the RT thread (a one-pole ramp per parameter) so
  moves don't zipper. `UTRK_PARAM_INFO` (integer min/max/def) becomes
  this. The same descriptions drive the generic plugin panel, the
  automation lanes and MIDI learn.
- **The internal effect ABI**: `UTRK_PLUGIN` (create / destroy / reset /
  process in place / param set/get) grows a latency report, a tail
  length (for freeze / bounce and stopping silent tails), state save /
  load, channel layout (mono / stereo / sidechain) and event input (for
  instruments). Shaping it like CLAP's (a C header, MIT) makes wrapping
  CLAP later almost free -- see 8.
- **The effects**: utracker has gain/pan, SVF, delay, soft clip. A DAW
  wants at minimum a **parametric EQ** (biquads), **compressor / limiter
  / gate**, **reverb**, chorus. Two routes: write them in C (biquads
  and a compressor are small; a good reverb is not), or bridge
  **filmcraft-audio-dsp**'s 46 (the Rust crates' #1 pick, 0 deps, M):
  one bridge, most of a mixing toolbox, self-describing parameters that
  map onto the model above. Simple C ones belong in **c-µdsp** (no
  alloc, no threads: an SVF, biquads, a delay line over a caller
  buffer all fit its rules); utone's oscillators could move there too.
- Meters per strip: peak with hold + RMS / LUFS (c-µdsp has all of it;
  the drawn LEVEL control lacks the held peak, PLAN.md wants it).

### 8. Plugin hosting (M-L) -- optional, missing

- **LV2**: lilv is installed; LV2 is GPL-ecosystem-heavy on Linux
  (x42, LSP, Calf, ...) but none are installed here. Host side: URID
  map, atom ports for MIDI, worker, state, options -- many small
  extensions.
- **CLAP**: one MIT C header, the cleanest ABI to host; the open
  plugins (Surge XT, ...) ship it. Not installed.
- **VST3**: C++ SDK, skip.
- Their **GUIs are X11 / GTK / Qt windows**: in a TUI we show the
  generic parameter panel from 7; an "open the plugin's window" button
  could embed nothing but launch it as a floating XWayland window --
  later, if ever.
- **Crash isolation**: a third-party plugin crashing takes the RT
  thread with it. Hosting out of process (a child per plugin, shared-
  memory buffers, a semaphore per cycle -- what Bitwig does) costs
  latency and code; in-process first, decided.
- Our own instruments / effects as `.so`s through `src/base/plugin.h`
  (an appended `audio` slot listing UTRK_PLUGIN-style vtables) keeps
  heavy ones (the Rust effects, fluidsynth) out of the binary.

### 9. Resampling and time-stretch (S-M) -- missing

- **Sample-rate conversion** of imported files to the project rate
  (ctui-audio requires the doc rate; PipeWire only converts the output):
  libsamplerate (BSD, installed) or our own windowed-sinc / polyphase
  in c-µdsp. Offline at import is enough for v1; realtime varispeed
  later.
- **Time-stretch / pitch-shift** (warp a loop to tempo, transpose a
  vocal): rubberband 4 (GPL / commercial) or soundtouch (LGPL) are
  installed; our own WSOLA / phase vocoder is a project in itself
  (c-µdsp has the FFT but no inverse / overlap-add yet). Out of v1.

### 10. Automation (S-M) -- seed exists

utracker's breakpoints (16 points, linear, per block) -> per-parameter
lanes on the timeline, curve shapes (linear, exponential, S),
evaluated per sample or per small sub-block with the parameter
smoothing from 7; **recording** automation from moved controls / MIDI
(touch / latch / write modes); drawing and thinning points in the UI.

### 11. Mixdown and export (S) -- mostly exists

libsndfile WAV/FLAC (exists) through the offline engine; **TPDF dither**
when going to 16/24-bit (utracker rounds, no dither); normalize / loudness
target with R128 (c-µdsp); **stems** (each track or bus to its own
file); range / loop export. MP3 / Opus / AAC export: filmcraft or
effectcraft encoders, later.

### 12. The screens (L) -- the second big piece

All drawn with ctui's look (kitty images for the lanes, as ctui-audio
does), mouse in pixels:

- **Arranger**: a track header column (name, mute / solo / arm,
  fader mini) and a multi-lane timeline with clips (waveform from
  ctui-audio's summaries, MIDI clips as note dots), ruler in bars and
  in time, playhead, loop / punch markers, zoom / scroll, drag to move
  / trim / fade, snap. ctui-audio's view is one lane of this; the
  **summary pyramid** PLAN.md parks (zoom and many clips cost screen
  columns, not take length) becomes a must here.
- **Piano roll**: keys down the side, grid, draw / move / resize notes
  with the mouse, velocity lane, CC lanes. New, M.
- **Tracker view** of the same MIDI clip (utracker's `draw_grid` as the
  idea; the keyboard-only way of entering notes, at home in a
  terminal).
- **Mixer**: vertical strips -- fader, pan **knob**, meters with peak
  hold, insert / send slots, mute / solo. Missing controls in ctui's
  look: **KNOB**, a **vertical fader**, LEVEL with a held peak.
- **Plugin / instrument panel**: the generic parameter list (sliders /
  knobs from the model), presets.
- **Browser**: files and samples with preview (the music player's core
  plays them; a file manager's thumbnails).
- Redraw cost: wavebench measured 7-14 ms a full lane redraw, mostly
  kitty transmit + present; a moving playhead must be its own small
  placement over unchanged lanes, not a redraw (~30-60 updates/s).

### 13. Testing and tooling (S, but from day one)

- **Golden renders**: a project rendered offline, compared sample for
  sample (or within -120 dB) against a stored result -- utracker's
  bit-exact model is the precedent; Goertzel checks per note
  (`verify_utracker.py`) for pitch and timing.
- **RT-safety check**: a test build where malloc / free / locks on the
  RT thread abort (an interposed allocator flag, or a ctui hook), the
  engine driven by a fake clock.
- xrun counters and a load meter (time in the callback / cycle time).
- A headless duplex test: PipeWire null sink / source in a private
  PipeWire instance (like the private bus), a click through and back.
- Fuzz: the project file, SMF, `.utrk`.

## The calls (before ctui-daw's own log)

1. **Home: a separate repo** (`ctui-daw`, beside the music player; ctui as a
   submodule the same way). The DSP blocks' home (c-µdsp's new half or
   a sibling library) follows from it: see "Layout".
2. **Audio / sound design first**, the workflow **inspired by
   Ableton's Arrangement view** (the "playlist view" asked for, confirmed):
   the linear timeline of tracks and clips (FL Studio calls its own
   "Playlist"), not the Session view's clip-launch grid; plus Ableton's
   **device chain** under the selected track (instrument -> effects,
   side by side, each a panel of knobs) -- the sound-design screen.
3. **Effects: own C code**, an eventual **VST bridge**.
4. **Third-party plugins: eventually, yes** (through that bridge;
   in-process vs. isolated stays open until then).
5. **I/O: weigh both first** -- below.
6. and 7. (libraries for resampling / stretch / GM; the OS's utracker
   going on there or not) not answered yet; they don't block d0-d2.

### I/O: PipeWire's own API (`pw_filter`) or the JACK API (pipewire-jack)

Facts here: `libjack.so` on this machine *is* pipewire-jack's
(`/usr/lib/libjack.so.0.3.1609`, jack.h installed), so either API ends
up in the same PipeWire graph; the question is only which API the
engine's adapter speaks. PipeWire's MIDI is now UMP (`SPA_CONTROL_UMP`;
`SPA_CONTROL_Midi` deprecated), `spa/control/ump-utils.h` converts.

**`pw_filter`**

- \+ The API our stack already speaks: ctui-audio's `pw.c` and
  plugins/viz's `pwgraph.c` (devices, defaults, `clock.rate`), one
  library, one way of doing things across ctui-audio, the music player and the
  DAW; musl and basu builds unaffected.
- \+ Per-node control: `node.latency` set on the DAW's node while armed
  / playing and released when idle (the desktop goes back to 1024),
  `node.lock-quantum` / `node.force-quantum` if needed, the node's own
  name, media class, autoconnect choices; port latency params for
  compensation; `spa_io_position` in the cycle (clock, rate, quantum,
  xrun count).
- \+ Devices and hotplug from the same connection (the registry):
  pick the interface, follow a USB interface coming and going.
- \+ MIDI ports in the same node and cycle, native UMP (MIDI 2.0 ready).
- − Lower-level and verbose (spa pods for formats, port params,
  latency); fewer examples; its MIDI is UMP to convert to and from.
- − Only PipeWire: no real JACK2 server, no other OS. (Neither matters
  for us today.)
- − No JACK transport / timebase: syncing to another DAW's transport
  isn't there (out of v1 anyway).

**JACK API**

- \+ Small, stable for 20 years, and built for exactly this: register
  ports, one `process(nframes)` with every input and output in the same
  cycle (duplex aligned by construction), `jack_port_get_latency_range`
  for compensation, MIDI events with frame offsets, transport and
  timebase, freewheel mode (offline render faster than realtime, for
  bounces).
- \+ Every Linux audio app (Ardour, Bitwig, Carla, VST hosts) and the
  plugin world assume it; runs against real JACK2 too.
- \+ Raw MIDI 1.0 bytes, what a VST bridge wants anyway.
- − Less control: the buffer size is global (`jack_set_buffer_size`
  changes the whole graph; under PipeWire, `PIPEWIRE_QUANTUM` /
  `PIPEWIRE_LATENCY` in the environment or `jack.properties` instead),
  no per-client rate, devices only as ports (no hotplug info, no
  defaults; that still needs PipeWire's registry or ALSA).
- − A second audio API in the stack beside ctui-audio's; pipewire-jack
  quirks (its own config file, the port naming, idle-time behaviour)
  are ours to learn.

**Weighing.** The engine's I/O is a thin adapter either way (process a
block of N frames with these inputs, produce these outputs, these MIDI
events, here's the latency) with a null driver for tests and the
offline render; the second adapter is a few hundred lines later. What
decides the first one: we need PipeWire's registry anyway (device
picking, the default nodes, hotplug -- ctui-audio has it), and
per-node latency is what lets a DAW sit at 128 frames while armed
without the desktop living there all day. JACK's real advantages --
transport sync, freewheel, the convention other apps expect -- are all
past v1, and freewheel is our own offline render already.
**Recommendation: `pw_filter` first, behind the adapter; a JACK adapter
when the VST bridge or syncing with another app wants it.**

## Layout (separate repo)

- **`ctui-daw`** (its own repo, ctui as a submodule): the engine as a
  headless C library (graph, transport, tempo map, clips, project,
  offline render; no UI, no PipeWire inside), the I/O adapters
  (`pw_filter`, null), the app on ctui's look. Tested by golden renders
  and RT-safety checks.
- **The DSP blocks** (oscillators, SVF, biquads, delay, envelopes,
  dynamics, reverb, the sampler voice): portable C, no alloc -- either
  c-µdsp grows a `synth/` and `fx/` half (one DSP library, vendored by
  the music player, the shell and ctui-daw; the hobby OS could vendor it
  back) or they live in ctui-daw's tree until a second user appears (this
  stack's promotion rule). The latter is the stack's habit; the former
  the OS's stretch-goal doc's "DSP playground". Small call, at d0.
- **ctui-audio** stays the small recorder here; the spool, the
  summaries and the lane raster are taken into ctui-daw (copied first,
  shared once both use them, like a promoted widget).
- **The VST bridge** later: VST3 is a C++ SDK (its licence: Steinberg
  moved the VST3 SDK to MIT in 2025, to verify when it's due), so a
  small C++ shim in its own directory exposing our C effect ABI, linked
  only into the bridge's `.so`. Native Linux VST3s (Surge XT, Vital,
  u-he, ...) then load; Windows ones only through yabridge, out. Their
  editors are X11 windows (`IPlugView` with an X11 parent): a floating
  XWayland window from a "Show editor" button, the generic knob panel
  always there.

## The calls (session 1)

6. **Own code**, as an exercise: resampling, time-stretch, GM-style
   sounds and the rest are written here, not taken from libsamplerate /
   rubberband / fluidsynth; c-µdsp's vector work (`simd.h`, the bench
   matrix, the scalar reference build) is what they are written on.
7. **ctui-daw is the Linux version and the study for the hobby OS's**:
   it is built and proven here first; the OS's DAW (utracker's successor)
   follows it, vendoring c-µdsp back.
8. **The DSP blocks live in c-µdsp** (a `synth/fx` half beside the
   analysis), so ctui-daw, the music player, the shell and the OS share
   one library.
9. **Ableton's grouping and racks** are part of the model from d0 (the
   next section), and VST support stays the eventual goal (d6+).

## Groups, racks, macros (Ableton's model)

What the engine's graph has to be, decided before the first line of it
because a flat "track -> inserts -> fader -> master" can't grow into it:

- **Group tracks**: a track can hold tracks; a group is a bus that sums
  its children, then runs its own device chain and mixer, and folds
  them away in the arranger. Groups nest. The graph is a **tree of
  buses** (master at the root), not a list summed into the master.
- **Device chains**: every track has one chain of devices in series:
  at most one instrument at the head (on a MIDI track), effects after.
- **Racks** are devices that hold **parallel chains**, each a full
  device chain of its own with its own **chain mixer** (volume, pan,
  mute, solo); the rack sums them. Racks nest (a rack in a chain of a
  rack), so a device chain is recursive.
  - *Instrument rack*: notes go to every chain whose **zones** take
    them -- key range, velocity range and the **chain selector** (one
    value 0..127 the rack has; a chain answers a range of it, the way
    Ableton crossfades or switches sounds).
  - *Audio effect rack*: every chain gets a copy of the input
    (parallel processing: dry / wet, multiband splits, ...).
  - *Drum rack*: an instrument rack whose chains each answer one note
    (a pad), plus the rack's own **return chains** fed by per-pad
    sends. Modelled as an instrument rack with one-note key zones and,
    from d5, returns.
- **Macros**: a rack has 8 (later 16) macro knobs; each maps to any
  number of parameters anywhere inside it, each mapping with its own
  min / max. Macros are what gets automated and MIDI-mapped, and what a
  saved rack (a preset) exposes. They need the parameter model (d2):
  the structure is there from d0, the mappings come in d2.
- **The engine side**: the editable model (tracks, chains, devices,
  clips; the UI thread's, allocating freely) is **compiled into a plan**
  -- flat arrays, every buffer preallocated, the tree in an order a
  render can walk without recursion or allocation -- and the plan is
  what renders. d0 renders it offline; d1 hands new plans to the
  realtime thread and keeps device instances (a delay's tail) across
  rebuilds.

Third-party plugins (the VST3 bridge) are then one more device kind
inside a chain; nothing about racks changes for them.

On the screen (session 120, notes/daw-gui.md g1): a rack is drawn as
Ableton's -- a strip down its left edge and a bracket, the chain it
shows on the same rows as everything else, its chain list and its own
knobs shown only when they have something to say (or asked for) -- so
a chain is as tall six racks deep as it is flat. Before, a rack was a
box around its chain, a row lower and two taller a level.

## Order (sound design first)

- **d0** -- the repo (ctui-daw, ctui and c-µdsp as
  submodules); the hobby OS's DSP lifted into c-µdsp (oscillators, the sampler
  voice, SVF, delay, soft clip, gain / pan, pitch ratios) with tests;
  the engine skeleton with the **tree from day one** (group tracks,
  device chains, racks with parallel chains and zones), tempo as an
  exact rational, sample-accurate notes, offline render only; `.utrk`
  imported (song.c lifted) and rendered **bit-identical to the OS's
  `--export`** (the first golden, against verify_utracker_export.py's
  independent reference).
- **d1** (built, session 2) -- realtime: the `pw_filter` adapter, command ring / state out,
  FTZ, transport, tempo map, metronome, meters; a project plays live.
- **d2** -- sound design: the parameter model (float, units, smoothing),
  **macros**, a polyphonic synth (osc + ADSR + LFOs + SVF + 2-op FM + a
  small mod matrix), the multi-sample sampler and a drum rack, the C
  effects (EQ, compressor / limiter / gate, delay, reverb, chorus,
  saturation), played from MIDI input and the computer keyboard; the
  **device chain** screen with knobs (KNOB in ctui's look), racks shown
  Ableton's way (chain list beside the devices, macros on the left),
  presets.
- **d3** -- the Arrangement-style main view (tracks down, time across,
  clips on lanes, groups folding, the device chain under it), audio and
  MIDI clips (ctui-audio's model; warp off: clips at the project rate,
  resampled at import by our own resampler), piano roll, project file,
  undo; **`.dawproject` import** (the open interchange format
  `flp2bitwig` already turns FL projects into: tracks,
  notes, clips, audio).
- **d4** -- recording: duplex, arm, latency compensation, recording
  into clips on the timeline, punch and loop.
- **d5** -- mixer: vertical faders, held peaks, sends / return tracks
  (and a drum rack's returns), automation lanes, export with dither,
  stems.
- **d6+** -- the VST3 bridge (then in-process vs. isolated), a JACK
  adapter if wanted, warping / stretch (our own), MIDI out, more
  instruments.

## d0 built (session 1)

- **c-µdsp's synthesis half** (427f161): pitch (exact equal temperament
  in integers), osc (the hobby OS's utone: sine, PolyBLEP saw / square, naive
  triangle, noise; vectorised over `phase + k * inc`), the sampler
  voice, the note ramp, Chamberlin SVF, delay (the caller's ring), soft
  clip, gain / pan / mix sum. State in caller-owned structs; every
  vector loop the same bits as its scalar tail. With AVX2 the
  oscillators run 2.5-5.7x the plain-C build (sine 3926 -> 795 ns per
  2048 samples with clang), mix_add 7x; the SVF (4.7 ns a sample,
  serial) waits for d2's voices in vector lanes. c-µdsp's bench/README.md
  "The synthesis half".
- **ctui-daw** (22eaaa3, ~1900 lines with the importer and I/O): the
  model with the tree from this section's design (group tracks nesting,
  chains, racks of parallel chains with key / velocity / selector zones,
  racks in racks); the device ABI (`size / init / set_param / note /
  process` over engine-allocated state) and the built-in devices; the
  **plan** (the tree compiled to CLEAR / COPY / DEVICE / MIX / SCALE ops
  over a stack of buffers, note routes with the zones ANDed through
  nested racks; mute / solo / selector applied at build); the tempo as
  an exact rational (frames per tick = num / den, floor in 128 bits: no
  drift); the offline render, blocks cut at every note.
- **The first golden**: a `.utrk` imported (song.c lifted; the tempo
  kept as utracker's Q16, num = frames_per_tick_q16, den = 65536 * 960 /
  ticks_per_beat, so ticks fire on utracker's frames) renders
  **bit-identical** to the OS's independent reference renderer (copied
  from verify_utracker_export.py into tools/utrk_golden.py) -- 276000
  samples, both fixtures (one with 6.7 % clipped), on the first run, in
  gcc / clang, SSE2 / AVX2, scalar and ASan builds, at any block size.
- Next is d1 (realtime); ctui-daw's PLAN.md has it and what's open.

## d1 built (session 2)

ctui-daw's HISTORY.md session 2 has the details; in short:

- **Tempo map**: segments, each an exact rational from its start (its
  frame where the one before reaches it), a meter per segment; one
  segment is d0's tempo frame for frame.
- **The realtime engine** (`src/engine/engine.c`): a song (plan, score,
  held notes) built on the UI side, handed over through an SPSC command
  ring, switched at a cycle's start, handed back through a second ring
  to be freed on the UI side -- the "epoch" of "The engine core" above,
  as two rings. **Instances kept across plans** by a stable device id
  (the new plan takes the old one's instance untouched; changed
  parameters set by the realtime side at the switch), held notes
  carried by a stable track id, the playhead kept on its beat across a
  tempo change. Transport, loop, metronome, per-track peak / RMS
  meters, the state in a seqlock.
- **The PipeWire driver** behind a driver interface (and a null
  driver for the tests) -- a playback `pw_stream`, not the `pw_filter`
  recommended under "I/O" above: WirePlumber treats every Stream/* node
  as an adapter wanting a node-level format and leaves a filter
  unlinked ("no usable format found"), so it never runs; a filter must
  link its own ports, JACK-style. Same-cycle capture (d4) reopens it.
  The node asks for its quantum (256 by
  default) only while playing and gives the desktop's 1024 back when
  stopped -- measured on a private PipeWire graph; FTZ / DAZ on its
  thread; `ctui-daw play SONG.utrk` with keys and a status line.
- **Checked**: the engine plays the goldens bit-identical live (and
  with the song re-installed every 7th cycle); the realtime side runs
  with the allocator and mutexes wrapped in the suites (no calls); a
  threaded test under TSan (which caught the old song being handed back
  too early).
- Left for later (ctui-daw's PLAN.md "Open"): MIDI in and a parameter
  command (d2), chasing notes on a locate, reconnecting after a PipeWire
  restart, rates other than the project's.

## The calls (session 2, d2)

After d1 played live ("works now"):

1. **The screen early**: right after the parameter model (d2a), KNOB in
   ctui's look and a first device-chain screen; every later step shows
   up there as it's built.
2. **Own code only**: no fluidsynth / SoundFonts; General MIDI sounds,
   if ever, from our own sampler.
3. **The synth first** among the instruments, and **the core API close
   to VST** -- easy to retrofit a VST3 bridge onto.

So d2's order:

- **d2a** -- the parameter model and the device ABI shaped like VST3's
  processor: parameters with stable ids, plain values inside and
  VST's normalized 0..1 at the edge (`to_norm` / `from_norm`), scales
  (linear, log, dB, integer, toggle, list), units and text both ways;
  `process()` taking one struct like VST's `ProcessData` -- the block,
  the **note events and parameter changes with their frame offsets**
  (IEventList, IParameterChanges), the transport context
  (ProcessContext: tempo, position, playing) -- instead of separate
  `note()` / `set_param()` calls on the realtime thread; `setup` (rate,
  largest block: setupProcessing), latency and tail reports
  (getLatencySamples, getTailSamples); smoothing helpers the devices
  use (a VST plugin smooths its own parameters); a parameter command
  in the engine (a knob's move without a new song). Buffers stay
  interleaved stereo inside (c-µdsp's kernels); a VST bridge copies to
  its planar buffers, a few hundred floats a block.
- **d2b** -- the screen: KNOB (and a small vertical fader) in ctui's
  look, the device chain under a track (devices side by side, each a
  panel of knobs from its parameter list, racks with their chains),
  the computer keyboard as a MIDI keyboard there (kitty's key
  releases).
- **d2c** -- MIDI in through PipeWire (UMP -> note events).
- **d2d** -- the synth: voices (allocation, stealing, mono / legato,
  glide), ADSR, LFOs, the SVF, 2-op FM, a small modulation matrix; its
  DSP blocks in c-µdsp.
- **d2e** -- the multi-sample sampler and the drum rack.
- **d2f** -- the effects in our own C (EQ, compressor / limiter / gate,
  delay, chorus, saturation, reverb).
- **d2g** -- macros (8 per rack, mappings with min / max) and presets
  (a device's state saved / loaded: VST's getState / setState).

## d2a built (session 2)

- **The device ABI after VST3's processor** (ctui-daw's
  `src/engine/device.h` has the mapping table): `process(DAW_PROCESS)`
  carrying the notes and parameter changes at their frame offsets and
  the transport context; `DAW_SETUP` (rate, largest block) to size /
  init; latency and tail reports; `set_param` only before an instance
  plays. Plain values inside, VST's normalized 0..1 at the edge.
- **The parameter model**: stable ids, linear / log / int / toggle /
  list scales, units, text both ways ("1.20 kHz", "1.2k").
- **Smoothing** is each device's own over c-µdsp's new `smooth.h` (a
  20 ms glide that lands on its target exactly; c-µdsp uncommitted);
  a settled device runs its old path, so the goldens held to the bit.
- **A parameter command**: `daw_engine_param` moves a knob live
  without a new song.
- Next: d2b, the screen.

## d2b built (session 3)

ctui-daw's HISTORY.md session 3 has the details (ctui-daw d2a6cd4, with d2c).

- **ctui** (6794322, 4d89722): `CTUI_LOOK_CTL_KNOB`
  in the look -- the pick of three (cap + arc): a raised round
  cap with a pointer, a sunken 270-degree groove lit in the accent from
  its start, or from the top for a parameter around 0 (a pan) -- and
  `CTUI_LOOK_CTL_SLIDER` upright when taller than wide (the fader).
  Kitty's key events: `ctui_kitty_keys_enable_events()` (flags 15),
  releases as a `CTUI_KEYRELEASE_EVENT` of their own, repeats flagged,
  `base` the key's place on a US layout -- a QWERTZ keyboard types
  other letters, and notes go by place.
- **ctui-daw's screen** (`ctui-daw [SONG.utrk]`): the transport, the
  tracks with meters and mute / solo, the selected track's chain
  (devices side by side, a knob per parameter, a toggle for a switch),
  racks Ableton's way (the chain list and the rack's own knobs, the
  shown chain's devices inside the rack's frame, nesting), the track's
  mixer (fader, pan), the computer keyboard by Ableton's layout with
  releases (300 ms notes elsewhere), a piano strip. Knobs drag, step,
  take typed values, reset on a double click; the look is the
  desktop's (the shell's config) unless ctui-daw has its own.
- Left (ctui-daw's PLAN.md "Open"): a screens case, adding / moving
  devices, the rack chains' own volume and pan, a mixer moving live
  with a glide instead of by a new song.
- Next: d2c, MIDI in.

## d2c built (session 3)

- **MIDI in through PipeWire**, as "I/O" planned it, but a filter of
  its own beside the playback stream: a UMP input port that links
  itself (WirePlumber links no filter) to every MIDI output of a
  Midi/Bridge node or a physical port -- the test keyboard
  through the ALSA sequencer bridge, Bluetooth MIDI -- and not Midi
  Through; events reach the stream's next cycle at their offsets.
- **The engine** plays live events at their frames inside the cycle
  (the same bits as a note at a cycle cut there), into the selected
  track; a note's off follows it; CC 64 sustains, CC 120 / 123 end
  notes. MIDI 1.0 bytes and UMP, MIDI 2.0's resolution kept.
- Left (ctui-daw's PLAN.md "Open"): per-track input / arm, MIDI learn
  (d2g, with macros), bend and pressure (the synth's, d2d), recording.
- Next: d2d, the synth.

## d2d built (session 4)

ctui-daw's HISTORY.md session 4 has the details (ctui-daw 2863b7c,
c-µdsp d1140c3).

- **c-µdsp**: `udsp_exp2` and `udsp_note_inc` (a gliding, bent pitch
  without libm: libm's exp2 isn't the same bits in every libc),
  `udsp_osc_render_pm` (FM as phase modulation, vectorised), `UDSP_LFO`,
  `UDSP_ADSR`, and `UDSP_ZDF` -- Simper's trapezoidal SVF as the voice
  filter rather than the Chamberlin SVF planned above: that one is
  stable only below fs / 4 (12 kHz at 48 kHz), too low for a synth's
  sweeps; the ZDF holds to 0.49 fs under any modulation, at ~3.4 ns a
  sample.
- **The ABI** keeps VST3's shape for MIDI's controllers: bend, pressure
  and the mod wheel arrive as the instrument's hidden parameters through
  `midi_param()` (IMidiMapping), not as new events. Parameters gained a
  group and a short name (VST3's units, shortTitle) for the panel.
- **The synth** (`daw.synth`): 16 voices (stealing the quietest
  released, then the oldest held) or one, mono / legato, glide; osc 1 a
  2-op FM carrier, osc 2 detuned; the ZDF (low, band, high, notch) with
  an envelope and key tracking; amp and mod envelopes; two LFOs, free
  or synced to the tempo; a four-slot matrix. Its control rate counts
  from the instance's start, so a render is the same bits at any block
  size (the engine's live cycles = the offline render) and on every
  build (a hash pinned). ~1 % of a core at 16 voices with FM: voices in
  vector lanes aren't needed yet.
- **The screen**: a device's groups each from a column, named in the
  panel's border; three knob rows when tall enough.
- Left (ctui-daw's PLAN.md "Open"): per-voice LFOs, unison / spread,
  poly pressure, presets (d2g).
- Played ("a lot of fun with the classic dual sine FM
  sound").
- Then (session 5) the keys' help, `?` as the music player has it (ctui-daw's
  src/ui/help.c), and d2e ("d2e built" below).

## d2e planned (session 5): the calls

Asked before building (session 5):

1. **Instruments from SFZ and folders**: our own parser for an SFZ
   subset (the open plain-text format: `<global>` / `<group>` /
   `<region>`, sample, key ranges, velocity, root, tune, volume / pan,
   loops, ampeg, round robins, chokes, release triggers), and a folder of
   samples mapped by its names ("v3", "rr2", "#4", note names, numbers).
2. **Streaming from disk now**: every sample's head in RAM, the rest
   read ahead by a disk thread into per-voice rings (the engine defines
   the rings and slots -- memory and atomics, no I/O; src/io/ runs the
   thread and the decoders; the offline render fills them between
   blocks so a render stays the same bits).
3. **Decoders: the music player's**, lifted (its MUS_DECODER vtable, its own
   WAV / AIFF / PCM, libFLAC, minimp3, its Ogg decoder over
   libvorbisfile / libopusfile, compiled in rather than a plugin), plus
   what samples need: WAV's `smpl` chunk (root, loops) and Ogg Vorbis
   inside a RIFF WAVE (format 0x674f-0x6771, FL Studio's packs: a plain
   Ogg stream in the data chunk, read through the Ogg decoder over that
   byte range).
4. **A browser pane** in the screen: folders, a preview on the cursor,
   Enter loads into the selected sampler or pad, a folder into a new
   drum rack or sampler track.

The steps:

- **e1** decoders lifted (src/io/decode/), smpl + Vorbis-in-WAV; tests,
  fuzz cases.
- **e2** c-µdsp: a cubic (4-point Hermite) resampling kernel over a
  contiguous window at a fractional Q32 step (bend, tune), its bits row
  and bench.
- **e3** `daw.sampler`: the keymap (regions) as the device's data;
  voices with stealing, an amp envelope, the ZDF filter, velocity
  layers, round robins (sfizz's per-region counters), random layers
  from a seeded PRNG, release triggers, off_by chokes; the SFZ parser
  (a fuzz case) and the folder mapper.
- **e4** streaming: the engine's slot / ring protocol, the disk
  thread, the offline pump; rt_guard and TSAN tests, underruns counted.
- **e5** the drum rack: an instrument rack whose chains each take one
  note and play it as C3 (Ableton's receive / play), choke groups;
  a kit folder into pads (GM's notes by name: kick 36, snare 38, ...).
- **e6** the screen: the browser pane and its preview (an engine
  command playing a sample beside the song, handed back to be freed as
  songs are), the drum rack's 4x4 pads.

Test material: a set of FL Studio packs (3150 samples: kits with
velocity layers and round robins, multi-sampled keys), all Vorbis in
WAV.

## d2e built (session 6)

ctui-daw's HISTORY.md session 6 has the detail; in short:

- e1: the music player's decoders lifted into ctui-daw's src/io/decode/
  (WAV with its smpl chunk, AIFF, FLAC, MP3, Ogg, and Vorbis inside a
  WAVE for FL Studio's packs); libsndfile writes only.
- e2: c-µdsp's cubic resampler (a window, a fractional Q32 step) and
  YIN (c-µdsp a1951ac).
- e3: `daw.sampler` over SFZ-model keymaps; the SFZ parser (fuzzed: two
  real bugs found and fixed) and the folder mapper (smpl roots unless
  all alike, YIN otherwise with the names keeping it honest; kits on
  GM's notes). The test FL packs map right: the 88-key pianos, the
  basses in thirds, the choirs, the HQ kits.
- e4: streaming -- slots and rings in the engine, the reader in
  src/io/; DAW_SETUP.host (VST3's IHostApplication) and the device's
  `fini` (terminate); a streamed render is the same bits as whole,
  offline and live.
- e5: the drum rack -- play notes, choke groups (DAW_NOTE_CHOKE).
- e6: the browser pane (ctrl+B), previews, the pad grid.
- Left (ctui-daw's PLAN.md "Open"): loads on the UI thread, loaded
  samples kept till the project goes, one envelope per sampler, the SFZ
  subset's edges, 64 streaming slots, the pads' banks.
- Tried ("confirmed working"); committed: ctui-daw 9bcb41e.
- Next session: d2f, the effects. The calls (end of session 6): the
  channel strip first (EQ, then compressor / limiter / gate); the EQ a
  parametric of N bands (Ableton's EQ Eight); the reverb an FDN (a
  plate later); a sidechain now, the device ABI expanded to n buses as
  close to VST3's as reasonable (ProcessData's inputs / outputs of
  AudioBusBuffers, main and aux buses) -- ctui-daw's PLAN.md has the
  brief.

## d2f built (session 7)

ctui-daw's HISTORY.md session 7 has the detail; in short, on the
calls (the strip first, EQ Eight, an FDN, a sidechain through buses
after VST3's):

- c-µdsp: eq.c (a band, eight shapes, its curve, a per-frame ramp so a
  glide doesn't zipper), dyn.c (log2 / exp2 without libm, the
  compressor's and gate's gain from a key, a lookahead brickwall
  limiter), line.c (a fractional delay line), fdn.c (the reverb), shape.c's
  saturator curves.
- ctui-daw: EQ Eight, Compressor, Gate, Limiter, Delay, Chorus,
  Saturator, Reverb (src/engine/eq8.c, dynamics.c, effects.c); the same
  bits at any block size and on every build.
- The ABI's buses, checked against the SDK's headers
  (ivstaudioprocessor.h, ivstcomponent.h): the host prepares an
  AudioBusBuffers for every bus whatever its activation, indices as
  getBusInfo's, kMain before kAux, inactive unless kDefaultActive,
  activateBus on the UI thread. Here a type's DAW_BUS_INFO list, every
  process given a DAW_BUS per bus (data, channels, active, silence),
  the main ones `io` in place; activation a flag with each block (a
  bridge calls activateBus when it flips).
- The routing: DAW_ROUTE per input bus (a track, post FX or post mixer);
  tapped tracks built ahead of everything into buffers of their own, in
  dependency order, so a device hears its source in the same block
  wherever the two sit; loops refused; a muted track still keys post FX.
- The screen: `a` an effect after the focused device, `x` remove, `k` /
  `K` the sidechain's source and tap, shown in the panel's title.
- Left (ctui-daw's PLAN.md "Open"): meters, the EQ's curve on screen,
  PDC, oversampling, rack chains as sources, the reverb's plate.
- Tried ("confirmed working"); committed: c-µdsp 73a35cd,
  ctui-daw 7e39498. Next session: d2g (macros, presets, MIDI learn).

## d2g planned (session 8): the calls

Asked before building (session 8), each the recommended option:

1. **Macros on racks only** (Ableton's model, as planned): a rack has 8
   (16 later), each mapped to any number of parameters inside it, each
   mapping with its own min / max. A lone device gets macros by being
   grouped into a rack (Ableton's ctrl+G).
2. **Presets as JSON by parameter id**: the type, its version and
   {id: plain value}, plus what isn't a parameter (a sampler's keymap
   source). Readable and diffable, and what the project file (d3)
   reuses for its devices -- not VST's opaque getState blob (a bridge
   maps that onto one field later).
3. **Device and rack presets**: one device's, and a whole rack's
   (chains, devices, zones, macros and their mappings: Ableton's .adg),
   under `~/.local/share/ctui-daw/presets/<type>/`, in the browser.
4. **MIDI learn on any knob, CCs and notes**: a learn key, the knob,
   then a controller -- a CC (7-bit, or a 14-bit pair n / n + 32) or a
   note (on toggles between min and max); per project, each with min /
   max; macros are knobs like any other.

The design (decided while reading the engine):

- A rack's macros are its parameters 1..8 (ids 2..9, 0..127), after
  the selector (0, id 1): the rack panel's own knobs, automatable (d5)
  and learnable like any parameter.
- A mapping interpolates in the target's normalized travel (so a
  cutoff's sweep is logarithmic, as a knob's); min > max inverts. A
  parameter belongs to one macro at most (a new mapping replaces the
  old), and a macro-mapped knob can't be learned (learn the macro).
- Resolved on the realtime side: the plan compiles each rack's
  mappings and the project's learned controllers into flat tables; a
  macro's change fans out there (through nested racks' macros without
  recursion: a bounded work list), a learned controller is consumed
  before the track's instruments see it. The UI side mirrors both in
  the model with the same pure functions (from the events the engine
  hands back), so the model is what plays and the next song agrees.
- The selector stays applied when building: a macro on it rebuilds the
  song (no live crossfade yet).

## d2g built (session 8)

ctui-daw's HISTORY.md session 8 has the detail; in short:

- **Macros**: the racks' parameters 1..8; DAW_MACRO_MAP on the rack,
  engine/control.c's arithmetic (normalized interpolation, nested
  racks, the rack's own selector), the plan's tables fanning a macro out
  on the realtime side through a bounded work list; a lone device
  grouped into a rack (ctrl+G's `g`, its id and instance kept).
- **MIDI learn**: DAW_LEARN on the project; daw_plan_learn consumes a
  learned CC / 14-bit pair / note in the cycle it arrives, before the
  instruments' own controllers; the UI side mirrors the same events into
  the model, checked to the same bits as the realtime side's values.
- **Presets**: src/import/preset.c over ctui's JSON -- a device's
  params by id, a sampler's keymap source (SFZ, folder, file, a kit's
  pad by name), a rack's chains and macros (targets by path); the
  shortest float text that reads back to the same bits; in the browser
  (◆, a Presets place).
- **The screen**: `g`, `1`-`8` (tags `M3`, `•`), `l` learn mode, `r` a
  range, `w` save; a macro-mapped knob refuses to turn.
- Left (ctui-daw's PLAN.md "Open"): 16 macros, names, folding the macro
  strip, a map-mode overview, live selector crossfades, the chain
  mixers as targets, takeover modes, the project file (d3) to keep the
  learned controllers.
- Committed: ctui-daw 0e962e7. Next session: d3.

## d3 planned (session 9): the calls

Asked before building (session 9), each the recommended option:

1. **The foundation first**: d3a the project file and undo (every edit
   a command), d3b the Arrangement view (lanes, groups folding, the
   device chain under it), d3c the piano roll, d3d audio clips
   (resampled at import), d3e `.dawproject` import; each step on the
   screen as it's built.
2. **The project a JSON folder**: NAME/project.json (tracks, clips,
   notes, devices as preset.c writes them, the learned controllers)
   and NAME/samples/, imported audio copied in (Ableton's "collect"):
   readable, diffable, moved as one folder. Not `.dawproject` as the
   native format (its devices are opaque state, and it's harder to
   diff); that stays an import (d3e).
3. **Undo as reversible commands**: each edit a command with its
   inverse, a knob's or a note's drag one step; small, and the way a
   d5 automation edit or a remote one would go through too. Not model
   snapshots.
4. **The Arrangement view only**: no Session / clip-launcher view (later,
   if ever).

Decided while building: only single files are copied (a tracker
voice's sample, a sampler's one file or pad); SFZs and sample folders
are libraries, named by path (relative inside the folder) -- a "collect
all" later.

## d3a built (session 9)

ctui-daw's HISTORY.md session 9 has the detail; in short:

- **Undo** (src/engine/edit.c): commands of steps -- data touched
  before it changes (regions, arrays of plain elements: mappings,
  learned controllers, notes), structure put in or taken out (devices,
  rack chains, tracks, clips, a group) through the model's new detach /
  attach calls; nothing taken out is freed while an undo can bring it
  back, so a device comes back as itself and its instance plays on. A
  knob's gesture merges; a cancel runs back; 500 kept; the saved state.
- **The project folder** (src/import/project.c): every device as its
  preset (the writer and reader moved to devjson.c, with hooks), file
  ids numbered by the writer (the same project, the same text), exact
  tempo rationals, notes as arrays; single files collected into
  samples/ ("-2" for a clash); missing files load with a warning, their
  instruments empty but still named.
- **The screen**: every edit a command; ctrl+Z, ctrl+shift+Z / ctrl+Y,
  ctrl+S (asks the first time: ~/Music/ctui-daw/NAME), ctrl+shift+S;
  `•` for unsaved changes; quitting with them asks once. `ctui-daw save
  SONG FOLDER`; a folder is a SONG everywhere.
- **Checked**: undo against the project's text to the byte, the
  goldens round trip to the same text and bits, folders saved, moved
  and loaded; SAN, TSAN, clang; the screen through ctui's C harness.
- Left (ctui-daw's PLAN.md "Open"): no autosave, collecting only single
  files, the history neither saved nor listed.
- Next: d3b, the Arrangement view.

## d3b built (session 10)

ctui-daw's HISTORY.md session 10 has the detail; in short (built
overnight on d3a's uncommitted tree; neither committed yet):

- **The Arrangement** (ctui-daw's src/ui/arrange.c, headless and
  tested; src/ui/screen/arranger.c draws it): track headers (meters,
  M / S, groups folding), a ruler in bars and beats over an adaptive
  grid (1/32 .. 64 bars), clips in their track's colour with their
  notes as braille dots, the playhead (followed), the cursor (Ableton's
  insert marker: play starts there), the loop; the devices under it at
  full width, the line between them dragged.
- **Clips, Ableton's rules**: never overlapping (what one lands on is
  cut back, split or replaced), trimming keeps the notes (hidden, back
  when dragged out), a split partitions them. Move (onto other tracks
  too, by mouse or keys), trim either edge, split, duplicate, copy /
  cut / paste, a new empty clip, delete -- each an undo step; a clip
  moved to another track is a copy there (the history keeps the
  original, so ownership stays plain).
- **Tracks**: a new MIDI track after the selected one (in its group),
  a range grouped, deleted, renamed; groups fold (saved with the
  project, not an undo step). An empty track takes an instrument from
  `a` (the synth, the racks) or the browser.
- **The keys**: one part at a time has them (Esc the Arrangement, Tab
  the devices, F6 either); the Arrangement's are Ableton's where a
  terminal allows (ctrl+D / E / shift+M / C / X / V / G / R / L, Del;
  ctrl+T for a track, since ctrl+shift+T is kitty's).
- **Tooling**: the screen split by concern first (screen.c,
  chain_view.c, browser_view.c, arranger.c; every screen identical
  across the split), and the music player's screens runner ported
  (tools/screens.c + screens.py: four cases, the text tier).
- Left (ctui-daw's PLAN.md "Open"): clip names, track colours of their
  own, a time selection, track reordering / ungrouping, per-track
  heights, the song's end marked.
- Next: d3c, the piano roll.

## d3c built (session 10)

In the same night, after d3b (ctui-daw's HISTORY.md session 10):

- **The piano roll** (ctui-daw's src/ui/roll.c headless and tested,
  src/ui/screen/roll_view.c): a clip's notes where the devices are
  (Enter or a double click on the clip; shift+Tab switches the two, as
  Ableton's detail view), a keyboard down the left, the song's bars
  across, notes by velocity in the track's colour, the clip's end, the
  velocities along the bottom.
- **Edits**, each one undo step on the clip's notes: made / deleted
  (Enter at the cursor, a double click), moved and transposed, trimmed
  and resized (by keys or by dragging a note's edges, a ghost until the
  release), duplicated, quantized on the song's grid (ctrl+U), their
  velocities; Ableton's rule on a pitch (what a note lands on gives
  way).
- Left (ctui-daw's PLAN.md "Open"): rubber-band selection, a draw mode,
  velocity dragging, CC / bend lanes (d5), folding to the keys in use,
  step input (d4's recording).
- Next: d3d, audio clips; then d3e, `.dawproject` import.

## d3d: the calls to make (session 10; answered in session 11)

The calls (session 11): the first option of each -- audio tracks
a kind of their own; clips rendered as the track's source before its
devices; long files streamed past a head (stream.h); a windowed-sinc
resampler in c-µdsp at import; gain, fades and trims (no looping or
warping yet).

Written overnight, to be decided before d3d is built
(each with the option recommended first):

1. **Audio tracks**: a track kind of their own (Ableton's: audio clips
   and effects, no instrument; a MIDI track keeps MIDI clips) -- or any
   track holding either kind of clip (Bitwig's hybrid tracks).
2. **How clips play**: the plan renders a track's audio clips into its
   buffer before its devices (a source, like the notes are a score) --
   or a hidden "clip player" device at the chain's head (one more device
   type, but the chain shows something that isn't one).
3. **Long files**: the streaming that samplers use (stream.h: the head
   in memory, the rest from a slot's ring; 64 slots) for clips past a
   head -- or whole files in memory (simple; a 10-minute stereo take is
   ~230 MB as float).
4. **Resampling at import** (the study's "warp off, resampled at
   import, our own resampler"): a windowed-sinc kernel in c-µdsp
   (offline, bit-exact on every build, the quality a mastering
   resampler gives) writing a copy at the project's rate into samples/
   -- or the cubic Hermite c-µdsp already has (e2; quick, but audible
   droop and aliasing on 44.1 -> 48 kHz material).
5. **What a clip does in d3d**: gain, fades in / out and trims from
   either edge (ctui-audio's pieces and ramps), the waveform drawn in the
   Arrangement from a summary pyramid, the detail view a waveform with
   the gain and fades as knobs -- or also looping and warping (Ableton's
   warp modes; the study put warping at d6+).

## d3d built (session 11)

On the calls above (ctui-daw's HISTORY.md session 11); tried,
committed (c-µdsp b71792d):

- **The resampler** (c-µdsp's src/sinc.c, b71792d):
  a polyphase Kaiser-windowed sinc, 120 dB, 128 zero crossings (the
  passband to 20.7 kHz at 44.1), rows normalised for DC, the table with
  no libm and the dot product in four fixed lanes -- the same bits on
  every build (bench/ulp.py); ~44 ns an output frame a channel, a
  10-minute stereo file in ~2.5 s.
- **Import** (ctui-daw's src/import/audio_clip.c): a file at another
  rate converted in pieces into ~/.cache/ctui-daw/resampled/
  (NAME-HASH.RATE.wav, found again), the waveform (a min / max pyramid)
  and the exact length counted on the way; saving collects the copy
  into the project's samples/.
- **Playing** (src/engine/clips.c): an audio track's clips rendered into
  its buffer ahead of its devices, a player kept across plans, streaming
  slots claimed ahead (the next clip, the loop's start, the playhead
  while stopped) -- offline the same bits as the sample whole, live no
  underrun around a loop, from a stop or across an edit.
- **Editing**: audio tracks (ctrl+T now, ctrl+shift+T a MIDI one:
  Ableton's), a file from the browser onto one as a clip, the clips'
  edits with their offsets following and a 4 ms declick on a cut edge,
  waveforms in the lanes, an opened clip's gain and fades.
- Left (ctui-daw's PLAN.md "Open"): the import on the UI thread, no
  peaks file, a missing sample's clip dropped on save, fade handles in
  the Arrangement, warping and the rest of a clip's settings (d6+).
- Next: d3e, `.dawproject` import.

## d3e: the calls to make (session 12; answered: the first option of each)

Recon (session 12): a `.dawproject` is a zip -- `project.xml`,
`metadata.xml`, `audio/` (and, from Bitwig, `plugins/` with each
device's state). flp2bitwig's DawVert route, run on a test
project (FL 25.2): 24 tracks (FL's mixer inserts
as nested `contentType="tracks"` groups with no clips, 12 note tracks,
2 audio), 29 clips / 119 notes, 2 audio clips, no devices, every member
*stored* (no compression). What it holds:

- Clips in beats (`<Lanes timeUnit="beats">`), notes as `<Note time
  duration key vel rel channel>` inside `<Clip time duration
  playStart>`; an audio clip is a clip wrapping a clip (the outer one a
  window, `playStart` into the inner) holding `<Warps>` over
  `<Audio><File path>` with fades in beats, gain as a `Points` lane.
- Audio is warped: "haha shit" is 1.5 s spread over 2.65 beats (1.32 s
  at the file's tempo), i.e. stretched -- d3d chose no warping.
- DawVert's faults to survive (flp2bitwig's to fix later): the tempo
  written 120 (the project's comment says 135), `denominator="0"`, a
  clip 5898752 beats long, the note tracks all routed to the master
  (FL's channel -> insert routing lost); "hello world MIDI" (an older
  FL) crashes it on a 24-byte note record.
- Ours already: the shell's `src/markup/xml.c` (a lenient pull reader,
  fuzzed) and `src/xdg/png.c`'s inflate (puff.c's shape, whole
  buffers); ctui has only a compress-side deflate. ctui-daw has neither.

The calls, each with a recommended option:

1. **The readers**: promote the shell's XML reader and inflate to ctui
   (ctui-daw the second consumer; the shell switches to them) /
   zlib + an XML reader in ctui-daw.
2. **Warped audio**: a clip at its own speed from its start, the
   window kept, a stretch that isn't 1:1 listed in an import report /
   varispeed (resampled to fit: pitch moves) / skipped.
3. **Devices**: our built-ins for the spec's EQ / compressor /
   limiter / gate; a plugin kept as a named placeholder (shown missing,
   its state file copied in for d6), its track otherwise empty / a
   default instrument on every note track / plugins dropped.
4. **The rest**: volume, pan, mute, tempo + signature (sanitised),
   groups, markers; automation and sends counted in the report for d5 /
   automation kept in project.json now, unplayed.
5. **Where**: `ctui-daw import FILE.dawproject DIR` and the browser
   opening one into a new project folder, import only (no export) /
   export too.

Asked as four (4 and 5 together); the first option of
each. The readers' promotion: ctui d9b9c67 (`json/xml.h`, `core/deflate.h`'s
`ctui_inflate_raw` / `_zlib`), the shell switched over (its markup/xml.c
and xdg/png.c's inflate gone; feeds and web screens identical).

## d3e built (session 12)

On the calls above; ctui-daw's HISTORY.md session 12 has the
detail. Committed (c-µdsp b71792d pushed).

- **The readers** (ctui d9b9c67): `json/xml.h` and `core/deflate.h`'s
  inflate, promoted from the shell (markup/xml.c, xdg/png.c), the shell
  switched over (e18b017). ctui-daw's own zip.c (central directory,
  zip64, stored / deflated members, CRC-32).
- **The import** (dawproject.c): the tracks (nested ones groups, the
  master found by its role), volume / pan / mute / solo, the tempo and
  signature with their automation as stepped segments, markers, MIDI
  clips (a window per clip intersected down the nesting, playStart,
  loops unrolled), audio clips (placed by playStart and the first warp,
  cut at the file's end, gain, fades; converted as d3d's), Equalizer /
  Compressor / NoiseGate / Limiter as EQ Eight / compressor / gate /
  limiter, plugins as placeholders (`daw.missing`, `_instrument`: audio
  through, or silent) keeping format, name, vendor, id and the state
  file (project.json's `"plugin"`, the file in plugins/). Everything
  else a line of the report: automation, sends, per-note expressions,
  clip transpose / formant, stretches, a looped audio clip, the session
  view, DawVert's oddities.
- **Where**: `ctui-daw import FILE FOLDER` (and any SONG argument); the
  browser's Enter on a `.dawproject` (▣) imports into
  ~/Music/ctui-daw/NAME, writes import.txt, opens it in place (the old
  project kept to the end: the realtime side may hold a plan of it).
- **Checked**: tests/dawproject_test.c (58: a full hand-made project,
  DawVert's shapes, odd input, zips incl. zip64 and a bad CRC, a whole
  import saved and loaded back), `make fuzz-dawproject` (~10 min; two
  bugs found and fixed), the screens case "import", the riddim end to
  end (23 tracks, both audio clips, a 189 s render).
- Left (ctui-daw's PLAN.md "Open"): no export; automation and sends wait
  for d5; tempo ramps stepped; deflated audio inflated whole; the import
  on the UI thread; DawVert's faults are flp2bitwig's to fix (its tempo
  above all: the riddim imports at 120 BPM because DawVert wrote 120).
- Next: d4, recording (its calls first).

## d4: the calls (session 13; answered: the first option of each)

1. **Capture**: a self-linking `pw_filter` with input ports, as MIDI in
   (pw_midi.c), linked to the chosen source's channels; a track's "Audio
   From" (device + channel: 1, 2, 1/2) / a capture `pw_stream` on the
   default source / the JACK API.
2. **Scope**: audio and MIDI, Ableton's arrangement overdub (MIDI merged
   into the clip under it on a loop pass) and the piano roll's step
   input / no step input / audio first.
3. **Takes**: take lanes (Ableton 12): every loop pass, or a recording
   over a clip, a take on a lane under the track, the newest playing,
   a take picked per range (comping), the lanes unfolding under the
   track / a new clip replacing (undo keeps the old) / one long take.
4. **Monitoring**: In / Auto / Off per track, in software through the
   graph / on-off / none.

Defaults stated with them (not objected to): takes shifted by the
latency PipeWire reports for the ports plus a manual offset, with a
loopback check (`ctui-daw latency`: a click out, recorded back); takes
as 32-bit float WAV at the project rate in the project's
`Samples/Recorded/`, written by a thread of their own; a count-in (off,
1 or 2 bars, the metronome); punch in / out on the loop brace.

The steps:

- **d4a** -- inputs: the driver's capture filter (the system's sources
  and their channels, linked as a track asks), the cycle's input
  frames to the engine; per audio track its input, arm, monitoring and
  an input meter; the null driver's input injectable for the suites.
- **d4b** -- audio recording: the armed tracks' input through a ring
  per track to a writer thread, WAV files, clips placed where the
  performer heard them (latency), count-in, punch; `ctui-daw latency`.
- **d4c** -- MIDI recording: notes into a new clip, overdub on a loop
  pass, step input in the piano roll.
- **d4d** -- take lanes: a take per pass, the newest playing, comping
  by range, the lanes under the track.

## d4a built (session 13)

ctui-daw's HISTORY.md session 13 has the detail. Tried;
committed in session 14 (ctui-daw 52d3195).

- **Duplex, at last**: the playback `pw_stream` (d1's, "I/O" above)
  replaced by one `pw_filter` -- two outputs, 16 mono inputs -- linking
  itself from the registry as MIDI in does: its outputs to the default
  sink (the `default` metadata, followed), its inputs to the source
  channels the tracks' inputs name. What's played and captured share
  one process(). The latency comes only with
  `PW_FILTER_FLAG_CUSTOM_LATENCY` (a filter keeps Latency to itself
  otherwise); on the test interface: 1 quantum + 512 frames each way
  (16 ms in, 16 out at 256).
- **Per audio track**: its input (a source's channel or pair, Ableton's
  "Audio From"; a new track the default source's 1/2), arm (exclusive),
  monitoring In / Auto / Off in software, an input meter (what an armed
  track's meter shows); the header's second row (`● Auto 1/2` and
  the interface's name), ctrl+shift+R / O / I, an input picker. Saved
  with the project.
- **Checked**: on a private PipeWire with a virtual source (the
  channels heard in the right slots, repatching, nothing allocated in
  the cycle), the engine's monitoring under the realtime guard (every
  frame in place across block cuts), a silent probe on the real graph
  (the test interface's sink and input linked, 256 / 1024 quanta, its
  noise floor).
- Left (ctui-daw's PLAN.md "Open"): 16 input ports always there, MIDI
  in still a separate filter (a cycle late at worst), a graph at another
  rate plays at the wrong speed (no adapter any more), no MIDI arm yet.
- Next: d4b, audio recording.

## d4b built (session 14)

ctui-daw's HISTORY.md session 14 has the detail. Tried;
committed in session 15 (ctui-daw 7e8ef94).

- **The capture** (engine/capture.h): stream.h's protocol the other
  way. A take is a lane per armed track (its slots, a 5.5 s ring), the
  engine writing while the transport rolls and a tail after the stop
  (the round trip's worth), a writer thread (io/recorder.c) draining it
  into 32-bit float WAVs -- no lock anywhere, nothing allocated in the
  cycle. Marks put the file's frames on the timeline (the start, each
  loop pass, a locate), so a take is segments: frame j + latency sounds
  where frame j was played. A loop's passes are clips of one file, the
  latest on top -- d4d's take lanes need nothing more from the engine.
- **Placed by the latency**: the driver's out + the slot's in (768 +
  768 frames on the test interface at 256) plus `record_offset_ms` from
  ctui-daw's config.json, which `ctui-daw latency` measures: clicks out,
  found again in an input (a cable from an output into it), the median
  round trip less the reported one. On the private PipeWire with the
  node's output linked into the virtual mic: 8 of 8 clicks, spread 0,
  one cycle (256 frames) where the graph reports 0. On the real graph
  it makes sound: run by hand only.
- **The screen**: Ableton's F9 (and the transport's ●; the metronome
  became ♩): stopped, the next play records after the count-in
  (shift+F9: off / 1 / 2 bars, the clicks at the playhead's tempo, the
  playhead held); playing, from then; again, or a stop, ends it. ctrl+F9
  punches on the loop brace (what's outside it dropped when the take is
  placed). The take grows red on its lanes; finished, it's one undo
  step. Takes go into the project's samples/recorded/ (or
  ~/.local/share/ctui-daw/recorded/ until the first save collects them).
- Left (ctui-daw's PLAN.md "Open"): a ring overrun drops frames (the
  rest slip), 1024 marks at most, no RF64, the latency by a take's first
  slot, `latency` at 48 kHz only, no live waveform while recording.
- Next: d4c, MIDI recording.

## d4c built (session 15)

ctui-daw's HISTORY.md session 15 has the detail. Tried;
committed in session 16 (ctui-daw f06f847).

- **What's recorded**: what the engine plays live on the take's MIDI
  track, as heard -- a note's off when it ends (the sustain pedal's
  release, a restrike, CC 120 / 123), the computer keyboard's notes as
  MIDI in's. Stamped in the realtime cycle at the timeline's tick (in
  the tempo of the time, so a tempo change mid-take moves nothing
  before it), the driver's out latency taken off (what the performer
  heard when they played: Ableton compensates the same way), not before
  the pass began. Notes held over a loop's end, a locate or a tempo
  swap are cut there and struck again where the playhead lands; a stop
  ends them. capture.h's take got a list of 65536 ons and offs beside
  its lanes (none for an audio-only take; no lanes for a MIDI-only one).
- **Placed** (Ableton's arrangement overdub): each note into the clip
  under its start, merged by the roll's rule for a pitch (a new note
  shortens the one it lands in); where the take played over no clip, a
  clip across that stretch if a note starts in it -- a loop's passes
  are one clip, every pass's notes in it. Punch keeps the notes
  starting in the brace, ended at its end. One undo step with the
  audio lanes'.
- **Which track**: a MIDI track arms now (the second header row,
  `● All ins`); an armed one takes the keyboard and MIDI in whatever's
  selected (Ableton's arm routing the input); with no track armed the
  selected MIDI track records (Ableton's auto-arm, its ● in the accent).
  Only the first armed MIDI track records.
- **Step input** (Ableton's): the piano roll showing a clip of the
  armed track, stopped -- a note played (keyboard or MIDI in) goes in at
  the cursor a grid step long; the cursor steps on once the chord's let
  go.
- **Checked**: tests/record_test.c (16 new: the engine under rt_guard,
  the placing, step input's chords), the screens case "midirec".
- Left (ctui-daw's PLAN.md "Open"): notes only (controllers, bend,
  pressure wait for d5's envelopes), one MIDI track at a time, MIDI
  in's cycle-late filter not compensated, no empty clip for a silent
  take, no live drawing of the notes, no rest / step-back keys.
- Next: d4d, take lanes.

## d4d built (session 16)

ctui-daw's HISTORY.md session 16 has the detail. Tried;
committed (ctui-daw 9fd6ff6). d4 is whole with it.

- **What a take lane is**: a track of the owner's kind held in its
  `takes`, outside the project's list -- the plan, the score, the meters
  never see it, while every clip edit (clear, split, new audio part)
  works on it unchanged. Its own undo step (STEP_TAKE); saved under the
  track (`"takes"`, `"takes_shown"`).
- **Made by recording** (Ableton 12's): a loop's passes a lane each, or
  a take that went over clips -- those clips kept on a lane of their
  own first, while the track has none (after that its clips are comps
  of lanes). The track's own lane still gets the newest pass on top: the
  comp to start from. A MIDI loop's passes become lanes too (each with
  its own notes: the capture's notes carry their pass), beside the
  overdub the track's clip gets (d4c's call kept; both, no switch).
- **Comping**: the take at the cursor (Enter, a click), a grid step of
  it (ctrl+Enter, the cursor moving on: swiping by key), or a dragged
  range -- copied into the track's own lane where it lies (audio from
  where the take played, a declick on each cut; notes), an empty stretch
  leaving silence. One undo each. What the track plays is lit on its
  takes (the same audio at the same place; MIDI: the same notes), the
  rest dim. ctrl+alt+U shows / hides the lanes (Ableton's), ↑ ↓ walk
  them, Del / ctrl+Del a take clip / the lane.
- **Checked**: arrange, project and record suites (comps undone to the
  byte, lanes saved and loaded, recording's lanes), the screens case
  "takes".
- Left (ctui-daw's PLAN.md "Open"): lanes as tall as tracks, no
  audition / rename / reorder of takes, the comp's source shown by
  comparison only, no take colours on the comp, no lanes from a
  .dawproject.
- Next: d5, the mixer (its calls first).

## d5: the calls (session 17; answered: the first option of each)

1. **The mixer's place**: a view of its own, Ableton's Mixer (a strip
   per track: groups folding, the returns, the master on the right;
   fader, held peak + RMS meter, pan, sends, mute / solo / arm), Tab
   switching Arrangement <-> Mixer, the device chain under both / a
   mixer in the track headers / both.
2. **Sends**: Ableton's return tracks (A, B, ...: a device chain and a
   fader each), a send knob per track to each, post-fader by default
   with a pre toggle per return, a return sending only to the returns
   after it (no loops); a drum rack's own returns fed by per-pad sends
   / any track as an aux bus / returns, post-fader only.
3. **Automation**: Ableton's envelopes -- a lane under the track per
   parameter (any device parameter, a macro, the mixer's volume / pan /
   sends), breakpoints with curved segments, drawn and thinned;
   recorded from moved knobs / MIDI while automation-arm is on, a hand
   move overriding the lane until "back to arrangement"; clip envelopes
   later / write, touch, latch, read modes / drawing only.
4. **Export**: Ableton's -- a dialog and `ctui-daw export`: the whole
   song or the loop brace, WAV or FLAC, 16 / 24 / 32f, the rate, TPDF
   dither at 16 / 24, normalize (peak) or a loudness target (R128);
   stems: the master and every track, group and return a file each,
   all from the same start / WAV only / the master only.

The steps:

- **d5a** -- the Mixer view: strips with vertical faders (ctui's
  fader), held peak + RMS meters, pan, mute / solo / arm, groups
  folding, Tab between the views.
- **d5b** -- returns and sends: return tracks in the model, the plan
  and the project file, a send per track per return (pre / post), the
  drum rack's returns; their strips and send knobs.
- **d5c** -- automation: envelopes in the model (breakpoints, curves),
  evaluated in the render through the parameters' smoothing, lanes
  under the track (drawing, thinning), recording moves (automation-arm,
  the override, back to arrangement); `.dawproject`'s automation read.
- **d5d** -- export: the dialog and the CLI, range, formats, dither,
  normalize / LUFS, stems.

## d5a built (session 17)

ctui-daw's HISTORY.md session 17 has the detail. Tried;
committed (ctui-daw e6ccbf3, ctui 09de9c7).

- **Faders live**: a track's and the master's volume and pan are gain
  slots in the plan, read by their ops; `daw_engine_mixer` moves them
  while it plays, gliding 20 ms frame by frame (c-µdsp's smoother), no
  new song built. Rack chains' mixers still build one. The goldens kept
  their bits (the master's scale always emitted: at 1 the same).
- **The Mixer**: Tab in the Arrangement's place; a strip per track
  (folded groups' tracks out), the master's at the right; the name on
  the track's colour, the pan knob, M / S / ●, the fader beside a meter
  per channel (RMS lit, the peak held 1.5 s, the clip), the loudest
  peak since a click, the volume. Keys and the mouse as Ableton's,
  roughly (help's "The Mixer"); F6 now gives the devices the keys.
- **ctui** (09de9c7): `CTUI_LOOK_CTL_ZONED`, the
  meter upright in the level meter's zones; `CTUI_CELL.kitty_col` --
  two identical images side by side drew once (kitty takes a
  placeholder's column from its left neighbour), so each run's first
  cell names its column.
- Left (ctui-daw's PLAN.md "Open"): the fader linear in dB (no taper),
  no dB scale, mute / solo still rebuild, the master's strip reached by
  keys past the last track, no routing on the strips yet (d5b).

## d5b built (session 18)

ctui-daw's HISTORY.md session 18 has the detail. Tried;
committed (ctui-daw e089500).

- **Return tracks**: a track kind kept after every other (twelve, A-L,
  never grouped); every mixer has twelve sends (a fixed array: undo
  covers it), a return's Pre / Post for the sends into it. The plan
  sums the sends into a buffer per return where each track is built;
  post-fader is the fader's gains times the send's, both gliding; a
  send moves live like a fader (one turned on from off builds a song).
  A solo leaves the returns playing; a return feeds only those after it.
- **A drum rack's returns**: return chains of its own, fed by the pads'
  sends, summed into the rack's output; listed under the pads, the pad
  or return shown with a Mixer panel (volume, pan, sends) -- the first
  place a rack chain's volume and pan can be set.
- **The screens**: the Mixer's return strips pinned before the master,
  a send a row (a slider) under the pan, alt+up / down picking what the
  keys move; the devices' Mixer panel a knob a send; ctrl+alt+T a return
  (Ableton's) -- a track's in the Arrangement / Mixer, the drum rack's in
  the devices.
- **`.dawproject`**: Bitwig's effect tracks become returns, their sends
  read (dB or linear, pre / post from the first).
- Left (ctui-daw's PLAN.md "Open"): rack sends not live, Pre / Post per
  return not per send, no send scrolling in a short strip, returns not
  reorderable.
- **Later (session 119): a return into a group.** Decided: Bitwig's
  group FX tracks rather than Ableton's (returns into the master only) or
  a group's own returns (a drum rack's kind): a return's `into` names a
  group, it's summed there before the group's devices, and only that
  group's tracks reach it. The returns stay last in the list, in the
  master, so the plan's order still builds every send before its return;
  a send from outside would need the graph reordered, so it's not
  offered. What a pre-master group needed.

## d5c: the steps (session 19), d5c1-2 built

d5c split: **d5c1** the lanes in the model and the engine, **d5c2** the
Arrangement's automation mode (Ableton's A), **d5c3** recording moves
(automation arm, MIDI-learned controllers), **d5c4** a `.dawproject`'s
automation. ctui-daw's HISTORY.md session 19 has d5c1-2's detail; the
user tried them, committed (ctui-daw d77d028).

- **Lanes**: a track's, each moving a device's parameter on it or its
  own mixer's (volume, pan, a send); points along the parameter's
  travel (0..1: a cutoff's lane bends as its knob turns) with a curve
  per segment. The plan evaluates them at each process's start (a
  device's parameter queued, a fader's gains gliding; the first jumps,
  so a song starts where its lanes are). A hand move overrides a lane
  (Ableton's), R puts them back. Saved; points undoable.
- **The screen**: Ableton's automation mode rather than lanes of their
  own -- each track's lane shows one envelope over its clips (a braille
  line, points ◆), the shown one picked by E, a focused knob or the
  Mixer's picked control; points made, moved, bent, thinned by keys and
  the mouse. Knobs and the Mixer follow their lanes.

## d5c3-4 built (session 20)

ctui-daw's HISTORY.md session 20 has the detail. Tried;
committed (ctui-daw 5859e41). d5c is whole with them.

- **Recording moves** (d5c3): Automation Arm (alt+F9, ∿); recording, a
  knob / fader / pan / send moved by hand or a MIDI-learned controller
  writes a stretch into its lane at the playhead -- Ableton's touch: the
  lane off while moved, back to its old line after (a snapshot of it),
  the stretch thinned as it goes, ended by a 400 ms pause, a loop or the
  recording's end; one undo a gesture. The Arm with nothing armed
  records the automation alone.
- **A `.dawproject`'s automation** (d5c4): Points on a channel's Volume,
  Pan or a Send's Volume become lanes (dB, linear, normalized; a hold a
  step); device parameters' and clip envelopes reported.

## d5d built (session 21)

ctui-daw's HISTORY.md session 21 has the detail. Tried;
committed (ctui-daw 23a6f34, c-µdsp b8a261e). d5 is whole with it.

- **One render for everything**: a stem op beside each track's meter
  takes what its group or the master gets (after its fader; its sends'
  returns are theirs), so the master and every stem come out of one
  pass, summing to the mix bit for bit. A range renders from the song's
  start and drops the pre-roll (a tail from before it is in).
- **The exporter** (ctui-daw's io/export.c): WAV or FLAC, 16 / 24 bits
  with TPDF dither (c-µdsp's new dither.h) or 32 float, another rate
  through c-µdsp's sinc (streamed), normalized to a peak or a loudness
  (c-µdsp's r128; measured in a first render, written in a second: the
  same bits), never past 0 dBFS. Done in steps: `ctui-daw export` loops,
  the screen's Export Audio dialog (ctrl+shift+E) pumps a slice a frame
  under a progress bar; a stopped export's files are removed.

## Refinements, round 1 (session 22)

Before d6, the first round of refinements (ctui-daw's HISTORY.md session 22 has
the detail): a right-click menu for device parameters (reset; an
automation lane added when there's none, holding the value it's set to);
the synth's LFO matrix unified and made to look like Serum's / Phase
Plant's -- the LFOs' shapes shown (an editor later, from the automation
lane's), a source dragged onto a knob adds its modulation, modulated
knobs marked. The calls (asked first):

1. **A drag makes a modulation route**, not an automation lane.
2. **Every continuous knob a target**: the six destinations kept (their
   numbers: projects and goldens unchanged), the rest a knob each along
   its travel, the rows' amounts too.
3. **16 rows** (appended parameters; the table lists those in use and
   one more).
4. **A ring and a lane dot**: ctui's KNOB got a modulation sweep (the
   warm colour inside its groove: `mod_lo / mod_hi`), an automated knob
   a dot before its name (grey while overridden); as text a `~`.

Built: device.h's `DAW_MOD_MATRIX` (the synth's), the panel's views and
table (`ui/modmatrix.c`, `ui/layout.c`), the drag and the menu
(`screen/mod_view.c`, ctui's popmenu; shift+F10 by key). The synth's
render hash unchanged on every build. Its leftovers are in ctui-daw's
PLAN.md ("The matrix", "The knobs' menu"). Tried;
committed (ctui-daw baf0b7d, ctui 9e50359).

**The LFO editor** (the round's "editor later", session 22; ctui-daw's
HISTORY.md session 23). The calls: in the part under the
Arrangement (the piano roll's place); the shape stored as parameters (32
points an LFO: undo, presets, projects and live edits as knobs'); a
"custom" shape added to the list (the others' renders unchanged); a
grid of sixteenths, alt for free. Edited as an automation lane is:
points made, moved, bent, taken out; a list shape to start from. Committed (ctui-daw 6bfb851).

## d6+: the calls (session 24)

Asked first:

1. **Order**: the VST3 bridge (d6), then warping (d7), then more
   instruments (d8). A JACK adapter and MIDI out not wanted now.
2. **Hosting: isolated**, one helper process per plugin instance
   (Bitwig's "individually"): a crash or a hang takes that device, never
   the DAW or the other plugins; the memory a process costs is accepted.
3. **The headers: Steinberg's generated C API** (`vst3_c_api.h`, one
   header, its own repo; its licence BSD-3 style, "MIT based", since
   3.8 -- verified, session 24), pinned as a submodule
   (`vendor/vst3_c_api`, v3.8.1_build_84): the helper stays C, no C++
   SDK.
4. **Editors in d6**: a "Show editor" opens the plugin's own window
   (`IPlugView` on an X11 window of the helper's, through XWayland,
   floating), the generic knob panel always there beside it.
5. **Test plugins**: a tiny VST3 of our own in C for the suites (a gain
   effect with a separate controller, a sine instrument as one object,
   a crash and a hang switch); for live checks a local install has
   surge-xt-vst3, lsp-plugins-vst3 and dexed-vst3 (Arch extra).
6. **Warping: Re-Pitch only** (speed and pitch together through the
   sinc resampler there is: Ableton's Re-Pitch); Beats / Tones /
   Complex not wanted now.
7. **Instruments: an FM synth after Ableton's Operator** first (4
   operators and algorithms, beyond the synth's 2-op FM).

How the bridge sits in what there is (worked out, session 24):

- **A plugin is one more device type**, but made at run time: the
  scan's parameter list, buses and role become a `DAW_DEVICE_TYPE`
  built on the heap (`vst3.<class id>`), found by `daw_device_type`
  beside the built-ins. VST3's parameter ids are already what a
  project stores (uint32); values stay normalized (0..1) on the bridge's
  parameters -- the plugin's text both ways through its controller.
- **The helper** `ctui-daw-vst3`: loads one module, hosts one instance
  (component, processor, controller, connected through IConnectionPoint
  with host-made IMessage / IAttributeList), the editor's X11 window and
  Linux's IRunLoop on its main thread, the processing on a thread of its
  own; `ctui-daw-vst3 scan BUNDLE` prints what a bundle holds (classes,
  buses, parameters) as JSON, so a plugin crashing at load fails only
  its scan. Scans cached by path and mtime.
- **The handoff**: per instance a shared-memory block (the block's
  input buses, notes and parameter changes at their offsets, the
  transport; the outputs back) and a futex each way. The device's
  `process` writes the block, wakes the helper and waits for it --
  synchronously (no added latency, Bitwig's way), the one waiting the
  realtime side does, bounded by a deadline live (a late or dead helper:
  silence for the block, the device marked) and unbounded offline (an
  export or a test is the same bits every time). The engine's side is
  memory and atomics; the wait and wake are a host service
  (DAW_SETUP.host, as streaming's are), so `src/engine/` stays free of
  syscalls.
- **State**: VST3's opaque component and controller state saved as
  blobs with the device (projects, presets, undo), set back on load.
- **Edits from the plugin's editor** (performEdit) come back as
  parameter moves: the knob follows, automation-arm records them, undo
  takes them.

The steps:

- **d6a** -- the header vendored; the helper's module loading (bundles
  under ~/.vst3, /usr/lib/vst3, /usr/local/lib/vst3, $VST3_PATH), the
  host's objects (IHostApplication, IBStream, IMessage, IAttributeList,
  IComponentHandler), `scan` as JSON; the test plugin in C; the scan
  run as a child with a timeout and cached.
- **d6b** -- the bridge: the shared block and its futexes, the helper
  hosting one instance (setupProcessing, buses, events, parameter
  queues, the process context), the run-time device type, the deadline
  and a crashed / late device's state; render tests against the test
  plugin (the same bits offline every time), TSAN.
- **d6c** -- in the DAW: the browser's Plugins, a plugin added to a
  chain, its generic panel (the controller's text, groups by unit),
  state in projects / presets / undo, latency and tail, a crashed one
  restarted from its menu.
- **d6d** -- editors: the X11 window, IRunLoop, IPlugFrame's resize,
  performEdit back to the DAW (knobs, automation recording, undo).
- **d6e** -- live with Surge XT, LSP and Dexed; IMidiMapping for the
  controllers; what they find.

## d6a built (session 24)

ctui-daw's HISTORY.md session 24 has the detail; in short:

- `vendor/vst3_c_api` pinned (v3.8.1); only src/vst3/ includes it.
- **`ctui-daw-vst3`**, the helper: the host's objects in C (UTF-16,
  class ids, IBStream, IMessage / IAttributeList, IHostApplication),
  a module loaded (the bundle's .so, ModuleEntry, the factory and its
  host context), an instance made as the SDK's PlugProvider makes one
  (a separate controller or the component itself, connected, given the
  component's state), and `scan`: each audio class's buses, parameters
  and units as JSON, a class at a time.
- **The suites' VST3** in C (a gain with its own controller and a
  sidechain, a sine that is its own controller; crashing and hanging
  builds).
- **The DAW's side**: bundles found, each scanned in a child killed
  after 20 s of silence (LSP's 198 classes take ~17 s whole), crashes
  and hangs an error of the bundle, cached by its module's mtime and
  size; `ctui-daw plugins`. Surge XT, Surge XT Effects, Dexed and LSP all
  scan (17.6 s, then 0.2 s from the cache).
- Tried; committed (ctui-daw fb68f0e).

## d6b built (session 25)

ctui-daw's HISTORY.md session 25 has the detail; in short:

- **The bridge as designed above**: a scanned class is a run-time
  device type (`vst3.<cid>`; `DAW_SETUP.type` and
  `DAW_DEVICE_TYPE.plugin` appended to the ABI, `DAW_HOST`'s
  `bridge_open` / `bridge_close`), each instance a `ctui-daw-vst3 host`
  on a memfd block and a control socket; blocks handed over
  synchronously on futexes (a ~20 us round trip), live a deadline of the
  block's length (missed: the effect's input passed or the instrument
  silent, the next block not waited for), offline unbounded (30 s, then
  killed); a pidfd tells a crash from a slow plugin.
- **Found**: VST3's ParameterInfo defaults aren't a plugin's patch (sent
  back, Surge XT and Dexed went silent), and JUCE plugins carry 2080
  "MIDI CC" stand-ins (IMidiMapping) that mustn't be sent as values. So
  values are read back as a plugin starts and only differences sent; the
  stand-ins hidden. A device's model values must come from the plugin
  (d6c), never from the scan.
- **Measured** (`ctui-daw plugins --try`): Surge XT loads in 69 ms, 0.1
  ms a 1024-frame block; Dexed 8 ms; Surge XT Effects, LSP's compressor
  and 32-band EQ pass a sweep untouched at their defaults.
- Tried; committed (ctui-daw d05631b).

## d6c: the calls (session 26)

Asked first:

1. **The panel: Ableton's Configure, plus a list.** Knobs only for the
   parameters picked (all of them for a plugin of 32 or fewer), and a
   searchable list of every parameter grouped by the plugin's units,
   to pick from or edit in place (Surge has 774 automatable, Dexed 156).
2. **Scanning: the cache now, the rest behind.** At start the cache's
   plugins are there at once; bundles new or changed are scanned in
   the background and appear when done (LSP's first ~17 s doesn't
   block).
3. **The browser: a Plugins place** -- Instruments / Effects, then the
   vendor, then the plugins (Ableton's Plug-Ins); Enter adds one to the
   selected track.
4. **Imports: loaded in d6c.** A `.dawproject`'s VST3 placeholder whose
   plugin is installed becomes it, its `.vstpreset` state read (the
   component's and controller's chunks).

The steps:

- **d6c1** -- plugins in the DAW: the types registered at start from
  the cache, a background rescan; the browser's Plugins place; a plugin
  added to a track (its model values read back from the instance the
  plan made: never the scan's defaults); DAW_HOST's bridge in the
  screen's engine, the export and the command line.
- **d6c2** -- the panel: the configured knobs, the list (search, units),
  the plugin's own text both ways over the socket.
- **d6c3** -- state: saved with projects and presets, set back on load,
  undo across it; a crashed plugin shown and restarted from its menu;
  latency reported.
- **d6c4** -- `.dawproject`'s VST3 placeholders loaded, their
  `.vstpreset` states read.

## d6c1 built (session 26)

ctui-daw's HISTORY.md session 26 has the detail; in short: the run's
plugins (`io/plugins.c`) -- the cache's types before any project loads,
the full scan on a thread behind the screen, taken on its tick; the
bridge in the live engine, the export and the command line; the
browser's Plugins place (`vst3:`: kind, vendor, plugin); a plugin put on
a track (an effect after the focused device, an instrument on a track of
its own) and adopted -- its instance takes no set_param while fresh,
its values and state read back into the model once the plan has made
it. The screens cases scan only their sandbox's plugins now; a
"plugins" case on the suites' VST3. Tried; committed
(ctui-daw 6c3abc4).

## d6c2 built (session 27)

ctui-daw's HISTORY.md session 27 has the detail: a plugin's knobs are
the parameters picked (Ableton's Configure; a plugin of 32 or fewer
shows all until configured), `c` opens the list of every parameter in
sections by the plugin's units -- search, pick, ← → values -- and values
are shown and typed in the plugin's own words over its socket ("-6.0
dB", "On"). Tried; committed (ctui-daw a72d833).

## d6c3 built (session 28)

ctui-daw's HISTORY.md session 28 has the detail. A plugin's state is
taken from its live instance before a save, a preset, an export and
before the instance goes (a removal: its undo brings it back as it
was); a project keeps it as `plugins/<FNV-1a of its bytes>.vst3state`
(the same state the same file; files the text no longer names removed
after a save), a preset inline (base64), both with the device's picked
knobs and a `"plugin"` description, so a project opened where the
plugin isn't installed keeps it as a placeholder with its state (saved
back as it was; d6c4 turns placeholders into plugins once installed,
a `.vst3state` or a `.vstpreset`). The panel's top edge shows the
latency (not compensated yet: no PDC), or "✕ crashed" / "✕ didn't
load"; shift+C or a click there restarts the plugin from its last
state (a new instance: a copy of its data). Tried;
committed (ctui-daw db5b2be).

## d6c4 built (session 28)

ctui-daw's HISTORY.md "Session 28, later" has the detail. A
`.vstpreset` (Steinberg's chunk file: "Comp", "Cont") is read into the
bridge's state blob (`io/vstpreset.c`, fuzzed); a placeholder whose
format is vst3 and whose id names a type here becomes that plugin in
place -- on every project opened, a `.dawproject` imported, and when
the scan behind finds it while nothing's been edited -- its bypass and
sidechains kept, the instance started from the state, its values read
back. The same covers d6c3's own placeholders (a `.vst3state`). CLAP,
VST2 and AU stay placeholders (only VST3 is hosted). d6c is whole with
it; next d6d, the editors (call 4 above). Tried; committed
(ctui-daw 98979f6).

## d6d built (session 28)

ctui-daw's HISTORY.md "Session 28, later: d6d" has the detail. The
user asked whether the windows have to be X11: VST3 3.8's header has a
`WaylandSurfaceID` window type, but every plugin here (Surge XT, Dexed,
LSP) names only `X11EmbedWindowID`; of three ways -- X11 through
XWayland, that plus Wayland first when a plugin offers it, an editor
drawn in the terminal from a hidden X server -- call 4's first stands.
The helper's xcb window is mapped once the view is attached (its size
settled), its size hints fixed at the plugin's -- plugins/river's WM
floats a fixed window at its size, centred, and tiles others -- and
follows the plugin's resizes. Its main loop serves the plugin's
IRunLoop; the controller is told what the DAW sends the processor
(a lock-free table the process thread fills); the controller's edits
come back unasked over the socket and go through the knob's path
(undo per gesture, automation recording), a preset it loads is read
back. Tested on an X server of the suites' own (tools/x-private.sh:
headless river with a window manager, else sway); Surge, Dexed and LSP
drawn headless in the WM's frame. Tried with Surge;
committed (ctui-daw c533057).

## d6e built (session 28)

ctui-daw's HISTORY.md "Session 28, later: d6e" has the detail. The
plugins' IMidiMapping becomes their type's `midi_param` (device.h's
now takes the type), so the MIDI track's live CCs, mod wheel, channel
pressure and pitch bend reach a plugin as they reach the built-ins;
JUCE's "MIDI CC" stand-ins are sent only as such a controller moves
them (never from the model: d6b's silence), a bend centred on the
stand-in's 0..1. Surge XT and Dexed map 128 CCs, the wheel, bend and
pressure; LSP's effects nothing. `--try`: Surge 0.11 ms a 1024-frame
block, Dexed and LSP 0.03, nothing late. With it d6 is whole once
tried; d7 (Re-Pitch warping, call 6) next. Tried;
committed (ctui-daw e6534d3): d6 whole.

## d7: the calls (session 28; answered: the first option of each)

Call 6 (session 24) made it Re-Pitch only: speed and pitch together.
The rest, asked first:

1. **Scope: a clip's tempo, then warp markers** (Ableton's). d7a: a
   clip has its own BPM and follows the song's tempo, tempo changes
   included; d7b: markers pinning a beat of the audio to a beat of the
   song, the speed varying between them, dragged in the clip view.
2. **A live varispeed sinc in c-µdsp**: the import kernel's kind at any
   ratio, changing as it plays, wider when faster (no aliasing), the
   same bits live and in an export -- not the cubic live and the sinc
   at export.
3. **New clips: loops warped, long files not** (Ableton's): a short
   file gets warp on with a BPM guessed from its length (the nearest
   power-of-two bar count around 120 BPM); a long one (a take, a song)
   stays off; either editable per clip.
4. **`.dawproject` warps imported**: a clip's `<Warps>` become its
   markers (its BPM where there are two), played Re-Pitch; the report
   says when the source kept pitch (its stretch sounds different here).

The steps:

- **d7a1** -- c-µdsp's `udsp_vsinc`: one finely sampled Kaiser sinc
  (512 points a zero crossing, 32 zeros each side, ~100 dB), positions
  in 32.32 fixed point, the kernel widened by the speed up to 4x, each
  output normalised; speed 1 at a whole frame copies.
- **d7a2** -- ctui-daw: a clip's warp (on / off, its BPM), the player
  reading at the tempo's ratio through it (the streaming ahead at the
  read rate), the project's fields, the default by length and a BPM
  guess, the clip view's Warp and BPM (x2, /2), the Arrangement's
  lengths in beats for a warped clip.
- **d7b** -- warp markers: the model (a beat of the clip -> a frame of
  the file, kept in order), the player's speed per stretch (a block cut
  at a marker), the clip view's markers (add, drag, delete).
- **d7c** -- `.dawproject`'s `<Warps>` imported as markers.

## d7a built (session 28)

ctui-daw's HISTORY.md "Session 28, later: d7's calls; d7a" has the
detail. c-µdsp's `udsp_vsinc` (one finely sampled Kaiser sinc, 32.32
positions, the kernel widened when faster; 2e-6 off an ideal sine,
-110 dB on what would alias, the same bits however cut) plays warped
clips: a clip with `warp` and its `bpm_milli` is a region per tempo
segment, its position exact at the start (128-bit rationals), read
through a sliding window so a slot still streams in order -- the same
bits offline, streamed, live around a loop. A loop dropped on a track
(32 s or less) is warped at the power-of-two beats nearest 120 BPM;
the clip view has Warp and BPM (* and / double, halve). Tried;
committed (c-µdsp 05b404f, ctui-daw 0d239ef).

## d7b built (session 28)

ctui-daw's HISTORY.md "Session 28, later: d7b" has the detail. A warp
marker pins a beat of a warped clip to a frame of its file; the clip's
map is stretches -- its BPM's before the first marker and past the
last, the joining speed between two -- so a marker added changes
nothing until it's moved, and the regions are per tempo segment and
stretch, each exact at its start. The clip view shows them (▼): a
double click or m adds, a drag or alt+← → moves (16ths; shift free),
a right click or Del takes out; undone, carried through splits and
trims, saved. Tried; committed (ctui-daw 75895d5).

## d7c built (session 28)

ctui-daw's HISTORY.md "Session 28, later: d7c" has the detail. A
`<Warps>` with two warps or more in seconds of its file is a warped
clip: its BPM from the first warp to the last; two, that BPM and the
offset from the first (within 0.5 % of a steady tempo, the tempo's:
a plain copy); more, warp markers too (those in the clip and the one
either side; a clip holds 1024 at most now). Cut to the window and to
the file through that map. A stretch past 8x or slower than 1/64, or a
BPM outside 20 .. 999 (DawVert's millions of beats), stays placed at
the file's speed and reported; a warp going back is dropped. Played
Re-Pitch; an `algorithm` other than repitch (Bitwig's "stretch", ...)
is reported as having kept pitch, none named too. The fuzzer reads
audio now (silent files). By hand: a 440 Hz second warped 0.5x, 1x,
then its BPM's 0.75x rendered 220 / 439 / 331 Hz. Tried;
committed (ctui-daw e43db40): d7 whole.

## d8: the calls (session 29; answered: the first option of each)

Call 7 (session 24) made it an FM synth after Ableton's Operator. The
rest, asked first:

1. **Operator's shape**: four operators A-D and Operator's 11
   algorithms, feedback on each, coarse / fine or a fixed frequency,
   level, velocity and key scaling; over the voice a filter, an LFO and
   a pitch envelope; glide, spread, voices -- not the DX7's 6 operators
   and 32 algorithms, nor a lean sine-only 4-op.
2. **Operator's waveforms and drawn partials**: sine, saw, square,
   triangle, noise and a user wave of up to 64 harmonics (Operator's
   partial editor), band-limited tables per octave so a modulated saw
   doesn't alias.
3. **Operator's envelopes**: initial, peak and sustain levels, attack /
   decay / release times and slopes, the loop modes (none, loop, beat,
   sync, trigger); the same envelope for the filter, the pitch and the
   LFO's amount; drawn and dragged as the LFO editor is.
4. **The panel and an FM view**: the knobs on the device panel (a
   group per operator), and a detail view drawing the algorithm (boxes
   and lines, picked by click or keys), the picked operator's envelope
   and its partials, edited with the mouse.

Not asked (ours): a device of its own, `daw.fm` ("FM": not Ableton's
product name), with the synth's voice rules, control period and ramps,
and later its ZDF filter, LFOs and matrix -- not an FM mode of
`daw.synth`.

The steps:

- **d8a** -- c-µdsp: a wave as harmonics (Operator's shapes as
  recipes, a user's 64) built into band-limited tables, one per octave,
  read at a 32-bit phase, phase-modulated, an operator's own feedback
  sample by sample; Operator's envelope (levels, times, slopes, the
  loop modes) beside UDSP_ADSR.
- **d8b** -- ctui-daw's `daw.fm`: four operators through the 11
  algorithms, their frequencies, levels, feedback, velocity and key
  scaling, an envelope each; voices, glide, spread, time, transpose;
  the same bits at any block size (a hash pinned).
- **d8c** -- the voice's filter (the ZDF and its envelope), the LFO,
  the pitch envelope, the matrix, presets.
- **d8d** -- the screen: the panel's groups; the FM view (the
  algorithm drawn, an operator's envelope and partials edited).

## d8a, d8b built (session 29)

ctui-daw's HISTORY.md "Session 29" has the detail. c-µdsp: `wtab.c`
(a wave of up to 64 harmonics as seven band-limited tables, a level per
octave, from the oscillator's polynomial sine; `UDSP_FMOP`, an operator
over one or the exact sine, phase-modulated, its feedback the DX7's
average of two) and `openv.c` (Operator's envelope: levels, sloped
segments, hold / loop / trigger, restarts for beat and sync); all ten
builds. ctui-daw: `daw.fm` -- four operators through eleven algorithms
(D > C > B > A down to all four heard), their waves (the band-limited
saws and squares, the digital ones raw, 4- / 8-bit sines, noise, a user
wave of 64 partials rebuilt live), ratio or fixed frequency, level by
velocity and key, feedback, phase, an envelope each; 16 voices or
mono / legato, glide, spread, transpose, time. The same bits at any
block size and on gcc, AVX2, clang (a hash pinned); ~4 % of a core at
16 voices (6.7 % spread). The picker offers it second; its panel is
the plain knobs until d8d. Tried; committed (c-µdsp
6d4fdbf, ctui-daw bd08272).

## d8c built (session 29)

ctui-daw's HISTORY.md "Session 29, later: d8c" has the detail. FM gets
the synth's filter (off by default) with an envelope of Operator's
shape, a pitch envelope on the operators switched on for it, an LFO per
voice (retriggered or joining a free one, synced or not), and an
eight-row matrix of the synth's kind (`DAW_MOD_MATRIX`: its sources
drawn, dragged onto knobs). A voice now ends at a control period's
start, so a filter's ring is the same at any block size. Factory
presets came with it: seven FM sounds in ctui-daw's `presets/daw.fm/`,
the browser's Factory place (presets/ beside the binary). d8b's render
hash unchanged; d8c's pinned. Tried; committed (ctui-daw
7622d7d).

## d8d built (session 29)

ctui-daw's HISTORY.md "Session 29, later: d8d" has the detail. A type
can name pictures for its groups (`DAW_PICTURE`): FM's panel draws its
algorithm in Voice, each operator's wave and envelope in theirs, a
click opening FM's view -- the algorithm as boxes and lines (an
operator, or the filter's / pitch envelope, picked in it), the picked
one's envelope dragged by its corners on a log scale of time (alt: a
segment bent), an operator's 64 partials painted (another wave becomes
the user one from its recipe on the first edit). Every edit an undo
step, sent live. Tried; committed (ctui-daw 3296e8b): d8
whole.

## Refinements, round 2 (session 30)

After d8, the second round (ctui-daw's HISTORY.md session 30 has
the detail): mouse controls for the common actions (new devices,
tracks, clips) and right-click menus where they make sense; grids of
1/4, 1/2, 1/3 ... for the Arrangement and the piano roll, with snap;
the tempo changeable (its automation later), the meter too (3/4); a
key lock for the piano roll. Not asked first -- each taken as Ableton
has it:

- **The grid** per view (the Arrangement's, the roll's): adaptive at a
  width or fixed (8 Bars .. 1/32), triplets named as Ableton names them
  (1/3 a half's, 1/6, 1/12, ...: the "1/3" asked for), snap on / off with
  alt the other way; ctrl+1 .. 5; its lines drawn; kept with the
  project.
- **The tempo** on the transport (dragged, wheeled, typed with the
  meter: "97.5 3/4"), changes from a bar (the ruler's menu) -- steps;
  the tempo lane is the "later". **Meters** with a denominator (6/8's
  beats are eighths: the ruler, the metronome, VST3's context).
- **The key lock**: the song's key (a root, 15 scales; project-wide,
  where Ableton 12 also has a clip's); the roll shades what's out of it,
  locked keeps the cursor, moves (by degrees) and new notes in it; fit
  to the key.
- **The mouse**: menus on clips, lanes, headers (and the Mixer's
  strips), the ruler, the devices, the roll; double clicks make clips,
  tracks, rename; "+ MIDI + Audio + Return" after the lanes, "[+]"
  after the devices; draw mode in the roll (b), velocities dragged.

Tried; committed (ctui-daw fc6b73b). Its leftovers are in
ctui-daw's PLAN.md ("Round 2").

## Serum 2 (session 31)

Xfer's Linux beta (Serum 2 2.1.5, VST3 3.7.12; installed
in /usr/lib/vst3, its presets in ~/Documents/Xfer). Its requirements,
looked at here: AVX2 (the test machine's CPU has it), glibc >= 2.38
(2.44; the .so asks for GLIBC_2.38 / GLIBCXX_3.4.32, X11 / xcb / cairo /
pango / curl, no GL), an X11 + VST3 host giving
IPluginFactory3::setHostContext,
kdialog or zenity (zenity) for its file dialogs.

- **Found**: "setHostContext" means more than the call: the context
  must answer IRunLoop. Serum runs everything on that loop -- per
  instance a 16 ms timer, with its editor open four more (16, 100,
  300 ms) and its X connection's fd -- never the frame's. ctui-daw's
  context answered only IHostApplication, its loop lived on an
  editor's frame: Serum printed "cannot function because no global
  IRunLoop was provided", played anyway (-10.9 dBFS from --try), drew
  its window once and took no input there.
- **Built** (ctui-daw `src/vst3/runloop.c`): one run loop a helper
  process, on the host context and on an editor's frame (a loop of its
  own over the same tables: what an editor's plugin leaves registered
  goes with the editor), served by the helper's main loop an editor
  open or not, let go before the module unloads. The suites' sine
  ticks a timer on the context's loop (Ticks, hidden, read-only);
  vst3_test tests the loop itself. `ctui-daw plugins` takes the
  factory's vendor for a class without one (Serum's are empty).
- **Live** (a headless sway, Xwayland): the editor shown (1190 x 740),
  taking clicks now -- its authorization page's OK (tools/vptr)
  authorized the machine at once, no login asked, the licence in
  $XDG_STATE_HOME/Serum2/Serum2.lic (a scratch one: a click that should
  have been asked first; revoked since). It was then
  authorized in ctui-daw by hand and played: everything
  works. Committed (ctui-daw f8ec4ce).

## Tempo automation (session 32)

The "later" from round 2: a lane for the tempo, ramps. Their
calls (asked first, the first option of each):

1. **Ramps as fine exact steps**: linear in BPM over the beats, played
   as exact rational steps every 128th note -- the tempo map stays
   exact (every tick one frame), the score, clips, warping and export
   unchanged. (Not a closed-form curve in doubles.)
2. **A global lane under the ruler** (Bitwig's / Logic's tempo track),
   shown or hidden, edited like the automation lanes; meters stay on
   the ruler. (Not the master's lane as Ableton has it, nor the ruler
   alone.)
3. **Drawn only for now**: points drawn and edited, a `.dawproject`'s
   linear ramps imported as ramps; recording the transport's moves
   later.

- **Built** (ctui-daw ba27772, confirmed by hand): a
  point ramps to the next (`DAW_TEMPO_SEG.ramp`), the map filling the
  ramp with steps of its own (a 128th, the first half a step in, each
  the line's tempo at its middle, the rate in exact integers) and
  carrying the frames' fraction through it -- 120 -> 60 over 4 bars
  lands a frame from the curve's 16 ln 2 s (the floors alone had lost
  260 frames, a step's start tempo 0.12 %). What walks the points skips
  the steps (bars, beats, the snap, the ruler, the menus, the file);
  maps without ramps keep their bits. The lane (alt+T, the menus;
  saved): the line in braille over the points' range, a click makes
  and drags a point, a double click takes it out, a right click ramps
  or steps it; a point made inside a ramp ramps on. `.dawproject`'s
  linear points are ramps now (a meter change inside one a point of
  it). A warped clip's regions allocated by the segments under it (a
  ramp's thousands would have been megabytes a clip). Leftovers in
  ctui-daw's PLAN.md "Tempo automation".

## d9: the calls (session 33; answered: the first option of each)

The order's last entry (d6+: the bridge, warping, more instruments)
done, d9 picked from what's open (asked: delay compensation and a live
mixer, over a session view, an editing round 3 and MIDI CC lanes /
clip envelopes -- those stay for d10+). Why first: latency is reported
and nothing compensates it (a lookahead limiter, LSP's, Serum's own
pull their track early or late against the rest), and mute, solo, a
send turned on from off, a rack chain's mixer and the selector still
build a new song (a gap, tails cut). The calls, asked first:

1. **Compensation over the whole graph** (Ableton's): tracks, groups,
   returns, sends, sidechains and a rack's parallel chains aligned
   where they meet; automation and notes shifted with it, so a move
   lands on the beat it was drawn on. (Not tracks-only.)
2. **Mute and solo a gain** (Ableton's): a muted track still processed
   at gain 0, gliding, so unmuting is instant and tails ring on; the
   CPU of muted tracks accepted. (Not skipped as today.)
3. **Monitoring: an option, off by default** (Ableton's "Reduced
   Latency When Monitoring"): off, a monitored track is compensated as
   the others; on, it skips its delay. Takes land right either way
   (d4b's latency).
4. **Freeze and bounce at d9's end**: a track frozen (rendered offline
   with its tail, its devices off), flattened (the audio kept as clips),
   a track or a group bounced to a new track -- the latency and tail
   figures this brings in used there.

What there is (session 33's look): the plan (`src/engine/plan.c`) is
a flat list of ops over buffers (CLEAR, COPY, DEVICE, MIX, SCALE,
METER, AUDIO, STEM); fader, pan and an already-on send move live
(`daw_plan_mixer` / `daw_plan_send`, d5a/b); the devices' `latency()`
and `tail()` exist (the dynamics' lookahead, the bridge's from the
plugin, read once at start); restartComponent is ignored.

The steps (the mixer first: with nothing left out of the plan, the
paths PDC aligns stop changing with a click):

- **d9a** -- the live mixer: every track, chain and send always in the
  plan; mute, solo (Ableton's rules, a group's and a chain's), a send
  on / off, a rack chain's volume / pan and the selector as gains in
  the ops, gliding (the fader's glide); engine commands for each, no
  song built; tests that a toggle builds no plan and doesn't click (a
  glide, not a step), the same bits at any block size.
- **d9b** -- compensation: a path's latency summed through the plan at
  build (devices, racks' chains the longest of them, groups, returns
  through their sends, sidechain sources); OP_DELAY (a ring a buffer,
  allocated at build) where shorter paths meet longer ones; the plan's
  total latency; notes, automation and parameter changes reaching a
  device at the time its input is from; the playhead, meters, the
  metronome and recording's placement taking the total into account;
  an impulse through tracks, groups, sends, a sidechain and a rack of
  unequal latencies arriving on one frame, at any block size, offline
  and live.
- **d9c** -- latency changing: a lookahead switched, a plugin's
  restartComponent(kLatencyChanged) acted on (the bridge passes it
  up), a new plan with the delays resized (the rings kept where they
  can be); the monitoring option (the project's, the Options menu);
  latency shown -- a device's on its title, a track's and the total on
  the Mixer.
- **d9d** -- freeze, flatten, bounce: a track rendered offline (its
  devices, sends left out as Ableton does, the tail until silence or
  the devices' figure) to a file in the project, played as audio while
  frozen (its devices greyed, not processed), unfrozen back; flatten
  making its clips of the file; bounce a track or group to a new audio
  track; undo steps and the project's fields. **Before building it:
  how it should look on the screen is still to be talked
  through first** (session 33).

## d9a built (session 33; ctui-daw e4d63e5)

ctui-daw's HISTORY.md session 33 has the detail. Every track, chain,
return and send is in the plan whether heard or not; a live gain is
keyed by a track or by a rack and its chain's index, and a fader (or a
send taken before it) follows `on`. What's heard is the plan's own copy
of mute / solo / selector ranges, worked out on the realtime side by
Ableton's rules in two passes over the tree (no recursion), the
builder running the same code; `daw_engine_track`, `_chain`,
`_chain_send`, `daw_engine_send` from off. A settled zero is skipped,
so renders keep their bits (every golden the same). The screen's M / S,
a chain's mixer, a send turned on and the selector (knob, macro,
learned controller, lane) build no song. Tested: each change made at
frame 1500 equals, after the glide, a song built with it, bit for bit;
a mute glides out, the delay's tail rings on under it. Leftovers in
ctui-daw's PLAN.md "The live mixer".

## d9b built (session 33; ctui-daw c0c53f4)

ctui-daw's HISTORY.md session 33 has the detail. A pass after the
build walks the ops as a process runs them, following each buffer's
latency (a device adds its own to its input's); where two paths meet
-- a sum into a group, the master or a return, a device's sidechain, a
rack's chains -- the earlier is delayed in place. The master's latency
is the plan's; stems get delays of their own up to it. Delays are keyed
by the op they serve and handed from plan to plan like instances, so
an edit doesn't empty them. The render runs that far ahead and drops
the first frames; the engine shows the heard playhead, sounds the
click with the music, and places takes the latency later. Lanes are
read at their target's input latency. Tested bit for bit with a pure
delay device on every kind of path, a real limiter's lookahead, and
live against the render with rebuilds every third cycle. Leftovers in
ctui-daw's PLAN.md "Delay compensation".

## d9c built (session 34; ctui-daw 9ef3199)

ctui-daw's HISTORY.md session 34 has the detail. The realtime side asks
each device's latency again after its process; a figure other than
the plan's is kept and flagged, and the screen builds the song again --
a kept instance bringing the figure it last said, a delay by the same
key at a new length taking the old ring's newest frames at the swap
(grown: silence for the rest; shrunk: seamless). A plugin's
restartComponent(kLatencyChanged) restarts its processing in the helper
(setActive off / on, the figures read again under a lock its process
thread takes per block) and the figure reaches the engine as any
device's. Reduced latency when monitoring (call 3: Ableton's, off by
default, the project's, a track header's menu): in live plans a
monitored track -- audio on In or on Auto armed, MIDI armed -- isn't
delayed where it meets the rest, nor the rest for it; renders align
everything. Shown: a device's latency on its panel's edge (the bottom
one when the name fills the top), a track's own and the song's on the
Mixer (a row while there's any; the header's total says when monitored
tracks are early). Leftovers in ctui-daw's PLAN.md "Latency changing".

## d9d: the look (session 35; the calls)

Asked before building (session 33's note); the answers, close
to Ableton's throughout:

1. **Where**: Ableton's -- a track header's menu (the Mixer strip's
   too): Freeze Track, Unfreeze Track, Flatten (on a frozen track),
   Bounce to New Track; their keys.
2. **A frozen track**: its clips tinted (Ableton's icy blue) and
   locked, its device panels greyed, a ❄ on its header and its Mixer
   strip.
3. **Locked while frozen** (Ableton's): no edits to its clips or
   devices -- an edit there says it's frozen (unfreeze first); fader,
   pan, sends, mute and solo still work (the frozen file is taken
   before the fader, sends left out as Ableton does).
4. **Rendering**: in a progress box like the export's, cancellable
   (nothing changed when cancelled).
5. **Bounce**: the new audio track right under the original, the
   original left as it was; the whole song for now -- a time range (the
   loop, a selection) in a later round of refinements.
6. **The tail**: until silence or the devices' reported tail, whichever
   comes first -- shown and settable: the progress box says how long the
   tail came out, and the project keeps a setting (Auto, or fixed
   seconds) in the same menus.

Steps: d9e freeze / unfreeze (the offline render of one track to the
project's folder, played as an audio region while frozen, its devices
out of the plan, the tint, the lock, ❄, the progress box, undo);
d9f flatten and bounce (clips from the file; a new track under it, a
group's sum too); the tail setting with both.

## d9e built (session 35; ctui-daw 27ad4b6)

ctui-daw's HISTORY.md session 35 has the detail. Freeze renders the song
as an export does and keeps the track's stem raw (before the fader,
heard or not, still aligned to the song's latency) in a 32-bit float
file, the tail by the setting (auto: quiet at -100 dBFS for 100 ms or
the devices' summed figure, a minute at most; or 1 .. 16 s). Frozen, the
plan plays it as one region from frame 0 and leaves the chain out; the
song renders to the same bits frozen or not (tested with a late device,
a delay and a send). The screen: the header menu's Freeze / Unfreeze
track and Freeze tail (no keys: Ableton has none), the box with Esc,
the icy clips and ❄, the greyed panels, the lock at the edits' entry
points (the mixer, sends and mixer lanes live). Leftovers in ctui-daw's
PLAN.md "Freeze".

## d9f built (session 36; ctui-daw c316e6e)

ctui-daw's HISTORY.md session 36 has the detail. A file (a freeze's, a
bounce's) is laid out as clips a run of the original clips each, on
their ticks with the file's frame as the offset -- so flattened or
bounced, the song is the same bits -- running into the gap while the
peaks are loud, no fades. Flatten turns a frozen track into an audio
track of its file in one undo step (its devices, clips and takes out);
Bounce to new track renders a track or a group (its tracks through their
faders, before its own) onto a new audio track under it with its volume
and pan. d9 whole. Leftovers in ctui-daw's PLAN.md "Flatten / bounce".

## d10+: the wishlist (session 37; nothing picked yet)

The list, in no order, more to come; sizes are a rough guess in
sessions of the d-steps' kind (d2f's six effects were one). What
exists, from session 37's look: a device is a type of parameters,
groups (the panel's sections, a column each) and a process() over
interleaved stereo; the roles are instrument, effect and rack (parallel
chains with mixers, zones, a selector, macros -- Ableton's); notes go
from the score or the keys (`daw_plan_note`) straight to the
instruments a track's zones reach (plan.c's TARGET), nothing between;
c-µdsp has a forward FFT (complex, real, tabled; no inverse yet), SVFs,
ZDF filters, dynamics, delays, the sinc resampler; PDC is whole (d9),
so a device with latency is no longer a problem.

1. **MIDI effects** (Ableton's: Arpeggiator, Chord, Note Length, Pitch,
   Random, Scale, Velocity). New: a role (notes in, notes out, no
   audio), a chain's MIDI devices before its instrument (a rack chain's
   too, ahead of its zones), and a stage in the plan running them per
   block on the realtime side between the score / live notes and the
   targets; the transport they already get (an arp's rate synced to the
   beat, the song's key for Scale). Recording takes the notes before
   them (Ableton's). The arpeggiator is the big one (styles, rate,
   gate, steps / distance, retrigger, hold, repeats, velocity decay);
   the rest are small each. **~1.5-2 sessions** (role + stage + Arp, then
   the six). Doable, nothing outside.
   - Live 12's *generators* (Rhythm, Seed, Shape, Stacks, Euclidean:
     notes written into a clip, offline, from the clip view) are a
     different thing -- the roll's, not a device. **~1 session** more,
     if wanted.
2. **Convolver** (an IR reverb / cab: Ableton's Hybrid Reverb's half,
   Kilohearts' Convolver). New in c-µdsp: an inverse FFT and
   uniformly partitioned convolution (overlap-add, the vector lanes),
   later non-uniform partitions for a zero-latency head; here: an IR
   loaded as a sampler's sample is (WAV / FLAC, resampled by the sinc
   at load), mono / stereo / true stereo (4-channel) IRs, pre-delay,
   size (stretch), start / end, a decay envelope, low / high cut,
   dry / wet; the IR saved in the project folder as samples are; its
   latency reported (a partition) until the zero-latency head.
   **~1.5-2 sessions**. Doable; the CPU of a long true-stereo IR the
   thing to measure.
3. **OTT-like compressor** (Xfer's OTT = Ableton's Multiband Dynamics
   preset: three bands, each compressed down above a threshold and up
   below one, depth, time, in / out gain, a band's up / down amounts).
   New: a crossover (Linkwitz-Riley 4th order, the bands summing flat,
   c-µdsp's) and upward compression in c-µdsp's dyn.c; the panel its
   three bands with their meters. **~0.5-1 session**; the crossover
   shared with 4.
4. **Disperser** (Kilohearts': a chain of 2nd-order allpasses at one
   frequency, amount = how many, spread, pinch, a phase smear that
   sounds like a "laser"). Small: an allpass stage on the SVF or a
   biquad (c-µdsp), up to ~200 in series with the vector lanes; its
   parameters smoothed. **~0.3 session**.
5. **Multipass-like parallel** (Kilohearts' Multipass: a signal split
   into up to five frequency bands, a chain of effects on each, the
   bands summed; its Snap Heap the same without the split: parallel
   lanes). Most of it is our rack already (parallel chains, each a
   mixer -- gain, pan, mute, solo --, macros). New: a rack's *split*:
   off (as today: every chain gets the whole signal), bands (the
   crossover of 3: a chain per band, its split points dragged on a
   spectrum on the rack's panel), maybe mid / side and left / right;
   the plan filtering a chain's input by its band (complementary, so
   empty bands sum back to the input bit-close). Multipass's own
   modulators (LFOs, envelopes on the rack) would be a step past
   Ableton's racks. **~1-1.5 sessions** (with 3's crossover first),
   modulators **~1** more.
6. **Folding devices** (Ableton's: a device's title double-clicked
   folds it to a narrow column with its name upright; the chain gets
   shorter). New: a fold flag on a device (saved; an undo step or not
   -- Ableton's isn't), layout.c giving a folded panel a 3-cell column,
   its title row the toggle (double click, and a key), a folded rack
   showing neither its list nor its chain. **~0.3-0.5 session**.
7. **Folding a built-in's sections** (FM's operators B / C / D open
   only when needed). The groups are there already (a column each, the
   bottom border naming them): a group folded to a header column, its
   name the toggle, per device instance and saved, the same mechanism as
   6. A call: by hand only, or a type's default (FM opening only the
   operators its algorithm and levels use), or Operator's way (one
   operator shown, picked). **~0.3 session** on top of 6.

Synergies: 3 and 5 share the crossover (built once, 3 first is the
smaller proof); 6 and 7 are one mechanism (one step); 1 is independent
of all of them; 2 is independent but the biggest DSP piece.

A suggested order (still to pick): 6+7 first (small, and every
device added after widens the chain), then 4 and 3 (small effects, the
crossover proved), 5 on that crossover, 1 (its own track of work), 2
last or whenever a reverb / cab is wanted.

The calls to settle before each is built (asked when picked):

- MIDI effects: which of Ableton's seven (all, or Arp + a few); MIDI
  effect racks too (Ableton's), or chains only; the generators (Live
  12's clip ones) now or later.
- Convolver: zero latency (non-uniform partitions) from the start, or a
  partition's latency first; true stereo; IRs shipped (none, a few made
  ourselves -- a room's impulses are someone's recordings, so factory
  IRs would be synthetic ones).
- OTT: Ableton's Multiband Dynamics in full (thresholds and ratios per
  band, above / below) with OTT as its preset, or OTT's small panel.
- Multipass: the split on our racks (one rack kind gaining a mode) or a
  device of its own; which splits (bands only, or mid / side, left /
  right too); how many bands (Multipass's five); modulators now or
  later.
- Folding: the undo (Ableton: not an undo step), the key, and 7's
  default.

## d10a built (session 37; ctui-daw 5473d29)

ctui-daw's HISTORY.md session 37 has the detail. The calls: no undo step
(Ableton's; saved), the mouse only, FM's unused sections folded when
it's made (by hand after). A device folds to a 3-cell column of its
title, a section to one of its name (double clicks, the device menu);
a type's `folded(params)` slot gives a new instance's start. Next: d10b
the Disperser, d10c the OTT-like compressor.

## d10b-c built (session 38; ctui-daw d3999ec, c-µdsp aa11832)

ctui-daw's HISTORY.md session 38 has the detail. c-µdsp gained
`xover.c` (Linkwitz-Riley, up to five bands, flat in level -- the one
d10d's band split reuses), `disperse.c` and dyn.c's `UDSP_UDCOMP`.
`daw.disperser` is Kilohearts' Disperser; `daw.multiband` is Ableton's
Multiband Dynamics in full (thresholds and ratios above and below per
band), OTT its factory preset. Next: d10d the band split on racks (its
calls: on our racks or a device of its own, which splits, how many
bands, modulators now or later), then MIDI effects, the convolver.

## d10d: the calls (session 39; all the recommended ones)

- The split lives on our racks: an Instrument / Effect Rack gains a
  *split* mode -- off (as today: every chain the whole signal), bands
  (a chain per band), mid / side, left / right. Not a device of its own.
- Bands up to five (Multipass's, c-µdsp's UDSP_XOVER_BANDS); the split
  points dragged on the rack's panel.
- Mid / side and left / right: two chains each, summing back exactly.
- Modulators (LFOs, envelopes on a rack) later, a step of their own.

## d10d built (session 39; ctui-daw 837ce57)

ctui-daw's HISTORY.md session 39 has the detail. An effect rack's
`split` (saved, an undo step) and four split points as its parameters
after the macros; the plan's OP_SPLIT (a band from a `daw.bands`
instance per rack, kept plan to plan; mid / side, left / right per
frame, each part in both channels) and an OP_SCALE decoding mid / side
and left / right on the way out. The bands sum flat in level (the
crossover's allpass phase, as Multiband Dynamics'); mid / side sums
back to the float's rounding, left / right to the bit. The split is in
a rack's menu with Add a chain / Delete the shown chain (there was no
way to add an effect rack's chain on the screen before). Left: the
split points are knobs, no spectrum to drag them on yet.

## d11: the calls (session 40; all the recommended ones)

- All seven of Ableton's MIDI effects: the Arpeggiator first, with the
  new role (notes in, notes out, no audio) and the plan's MIDI stage,
  then Chord, Note Length, Pitch, Random, Scale, Velocity.
- Chains first: MIDI devices ahead of a MIDI track's instrument and of
  an instrument / drum rack chain's (its zones before them). A MIDI
  Effect Rack (parallel note chains, zones, macros) after, a step of
  its own on the rack code.
- Live 12's clip generators later, a step of their own (the roll's).

## d11a built (session 40; ctui-daw d0b1d01)

ctui-daw's HISTORY.md session 40 has the detail. A device role for MIDI
effects (notes in, notes out, no audio: VST3's event outputs) and a stage
in the plan running them before the audio each block, their notes
handed on at their offsets -- a MIDI effect is a node where an
instrument is a target, the zones before it applied, the ones after it
from scratch. The transport carries the tempo map, so the Arpeggiator's
synced steps fall on the frames a clip's notes on the same ticks have:
any block size, and the engine against the render, the same events.
All seven devices (`arp.c`, `midifx.c`); an off follows its on whatever
moved in between; a MIDI effect gone with notes held chokes its track's
instruments. The picker lists instruments, MIDI effects, audio effects
(Ableton's browser order) and scrolls. Left: the arp's groove, Scale's
12-key grid, the rate knobs shown whatever sync says; next the MIDI
Effect Rack, then the clip generators.

## d11b built (session 41; ctui-daw 83e4943)

ctui-daw's HISTORY.md session 41 has the detail. The MIDI Effect Rack
(Ableton's): chains of MIDI effects side by side after their zones,
each chain's end linked into a pass-through merge node that what
follows the rack hears (an empty chain passes what it takes); mute,
solo and the selector gate a chain's note ons live, its offs always
through. ctrl+G on a MIDI effect makes one; with a rack focused and its
shown chain empty, `a` fills it (any rack). d11 whole. Next: the
convolver (its calls first: notes/daw.md "d10+: the wishlist" item 2),
rack modulators, the clip generators.

## d12: the calls (session 42)

- Latency: uniform partitions first, one partition's latency reported to
  the delay compensation (d9b); the zero-latency head (smaller
  partitions ahead of the big ones) the next step, d12b.
- Responses: mono, stereo and true stereo (four channels: LL, LR, RL,
  RR).
- IRs: generated -- not shipped as recordings -- and written as files
  where the user keeps their own, Serum 2's way (its `~/Documents/Xfer/
  Serum 2 Presets/Impulses/{Factory,User}`): `~/Documents/ctui-daw/
  Impulses/Factory` ours, `User` the user's own.
- The device: a Convolver now; Ableton's Hybrid Reverb (the convolution
  beside the FDN reverb, serial / parallel, blended) a later step.

## d12a built (session 42; ctui-daw 9f2a93c, c-µdsp 050c1ef)

ctui-daw's HISTORY.md session 42 has the detail. c-µdsp gained the real
FFT's inverse and `conv.c` (uniformly partitioned, overlap-save; the
same bits in every non-FMA build; a 4 s response ~84 ns a frame per
input-output pair at AVX2, 0.4 % of a core, true stereo ~1.6 %).
ctui-daw's device ABI gained DAW_SETUP.data (a size() that depends on
the response), DAW_PARAM_REBUILD (a knob whose value makes a new
instance: built again at the drag's end, never automated) and a type's
`prepare`. `daw.convolver`: start, end, reverse, size (one varispeed
sinc pass from the file's rate), attack, decay, normalised; 512 frames
(10.7 ms) of latency, the dry delayed with it; predelay, width, cuts,
gain and dry / wet live. 17 factory responses generated (rooms, halls,
a cathedral, plates, a spring, cabinets, gated, a flutter tunnel; 4.8
MB of FLAC) at the first start, `ctui-daw impulses`; the browser's
Impulses place; a file loads onto a focused Convolver, or one under
Impulses makes one; the panel's picture draws the response as kept and
opens the Impulses. Saved into a project's `samples/`. Left: d12b, a
crossfade when a response's knob makes a new instance (now what rang
is cut), true stereo from two files, Hybrid Reverb. Tried
and confirmed; a local set of IRs (Kilohearts' and Serum 2's, 416
FLACs) went into Impulses/User.

## d12b built (session 43; ctui-daw 26f5384, c-µdsp 89d148c)

ctui-daw's HISTORY.md session 43 has the detail. No latency: the
response's first 64 taps direct (c-µdsp's `udsp_conv_direct`, the lanes
across outputs: the same bits at every vector width), partitions of 64
over [64, 512), of 512 from 512 on -- each stage's latency the frames
ahead of its partitions; the dry undelayed; ~10 % more CPU than d12a's
one stage (a 4 s stereo response ~1.4 % of a core). The call on
the stretch: Kilohearts' Stretch resamples (length and pitch together),
which `size` already did -- renamed `stretch`, 25-400 %; a `pitch`
(+-24 st) keeps the length: c-µdsp's new phase vocoder (`stretch.c`:
Hann frames ~21 ms, identity phase locking, its own atan2 / sin / cos)
stretches the span by the pitch's ratio, then the one varispeed pass
reads it that much faster. A time-only stretch is stretch plus the
pitch back up. Both rebuild the instance; a pitch costs ~125 ms of
prepare for a 4 s stereo response. The device ABI gained
DAW_SETUP.params (size() from the REBUILD knobs: an instance no longer
sized for the widest stretch). Tried and confirmed.

## d13: the calls (session 44; all the recommended ones)

Rack modulators, picked over the clip generators, Hybrid Reverb and a
mouse round.

- Where: on racks, as the macros are -- a rack's modulators reach
  whatever its macros may (its devices' knobs, plugins' parameters,
  its own macros, selector and split points); one device alone is put
  in a rack. Modulator devices in plain chains (Bitwig's) not now.
- Sources: an LFO (the synth's shapes and its points editor; free or
  synced, phase, retriggered by a note or the transport), a
  note-triggered envelope (ADSR from the rack's notes; an effect rack's
  from a MIDI sidechain, Multipass's way) and random / sample-and-hold
  (stepped or smoothed, free or synced). No envelope follower yet.
- Monophonic: one value per modulator for the whole rack, at the
  control rate, so every target takes it, plugins too. No per-voice
  modulation.
- The panel: up to 8 per rack, in a strip on the rack's panel by the
  macros; a drag from a modulator onto a knob makes a route (the
  synth's gesture), each route with its own bipolar depth, the knobs'
  rings and the knob menu's "Modulate with" as the synth's.

## d13a built (session 44; ctui-daw 0ffc569)

ctui-daw's HISTORY.md session 44 has the detail. A rack's eight
modulators are its parameters after the split points (so automation,
macros, learn, undo and saving take them as any other); routes are a
list on the rack like the macro mappings, onto anything a macro reaches
plus the rack's own macros. The plan keeps a modulated parameter's base
(its knob, lane, macro) and adds the routes' values times their depths
on its travel at a tick every 32 frames, each change at its offset in
the block; the modulators' state and the clock go from plan to plan as
an instance does, so a rebuild mid-song is the same bits. LFO (c-µdsp's
shapes, synced or free, phase, unipolar) and random (held or gliding).
~8 ns a frame for 16 routes. Two old bugs fixed on the way (a macro on
its own rack's selector pruned at any removal; a mapping's saved path
into a drum rack's return walked past the chains). Next: d13b, the note
envelope and the strip on the rack's panel.

## d13b's screen built (session 45; ctui-daw 102b3c6)

ctui-daw's HISTORY.md session 45. A rack's modulators are columns of
its panel (its type grouped: Macros, Mod 1-8): the view (shape, the ✥
handle) and the kind's knobs; "+ Mod" adds an LFO or a random one; the
view dragged onto a knob makes a route at +25 %; a knob's menu has
Modulate with and each route's depth (typed), Invert, Remove; the ring
is the routes' sweep. Tried and confirmed. Left for later
(decided): a live dot of the modulated value on the knob,
alt+drag of a route's depth. Next: the note-triggered envelope.

## d13b's envelopes built (session 46; ctui-daw 9d6d422): d13 whole

ctui-daw's HISTORY.md session 46. An envelope kind (ADSR, linear at the
tick's rate, 0..1) started by every note a rack hears and released
after the last; a Retrig for LFOs and random ones. An instrument, drum
or MIDI rack hears the notes reaching it (behind MIDI effects too); an
effect rack its track's, or a MIDI track's picked in its menu
("Modulators' notes from": the MIDI sidechain, saved with the project).
The modulators now tick after the MIDI effects (an arpeggiator's notes
start envelopes in the same block; a modulated MIDI effect's knob is a
block late). Tried and confirmed. Later (decided):
a live dot of the modulated value on a knob, alt+drag of a route's
depth; open: envelope curves, the LFO's drawn shape for rack
modulators.

## d13's leftovers and the polish built (session 49; ctui-daw cf02fcf, ctui 7f068ea)

ctui-daw's HISTORY.md "Session 49". Asked for: "the remaining
polish items": d13's later ones and session 48's open ones.

- A modulated knob shows a dot on its ring where the modulators have it
  now (ctui's knob: `CTUI_LOOK_CTL_MOD_AT`, `mod_at`); the plan
  publishes the values through atomics once a process. A rack LFO's
  view lights its phase's column.
- alt+drag on a knob sets a route's depth (the one picked in its menu
  last, else the innermost rack's first).
- The rack envelope's segments bent by A / D / R slopes, FM's curve;
  slope 0 the same bits as before.
- A rack LFO's sixth shape, "drawn": 32 points per modulator, edited in
  the synth's LFO editor (its view's menu, or E).
- The loop brace is the project's: saved, an undo step, moved by the
  time's edits in their command.
- A curved segment cut by a range's edge: each piece's bend fitted
  (exact where the power's self-similar, else through its middle: ~10x
  closer than keeping the curve).
- Still open: a modulated MIDI effect's knob a block late (both it and
  arpeggiated notes starting envelopes in the same block want the MIDI
  effects run in tick-sized pieces); no dot on the synth matrix's knobs
  (per voice); a tempo point off a bar line restarts its bars.

## The engine's speed: two calls (session 52)

Out of s7 (notes/self-improving.md "s7, the leads taken"):

1. **Automation every control period**, not once a block: each lane read
   at every DAW_FX_STEP (32 frames) of its own timeline (from the song's
   start, a late track's lane on its frames as drawn), and at a block's
   start after a jump. A device's value lands at its frame in the block;
   a fader's, pan's or send's moves its glide there. A render is now the
   same bits at any block size (blocks of 100 / 128 / 256 / 1024 agreed
   on the three made-up projects; a suite case at 6000 / 100 / 7). It
   moved every automated render's bits once and costs ~0.4 % of a core
   on them (automated devices take a change every 32 frames).
2. **Effects asleep in silence, live only**: the engine's plans (not a
   render's, an export's or a freeze's: offline every bit is computed)
   put an effect to sleep once its inputs have stayed under -90 dBFS for
   its tail plus its latency (a second when it says no tail) with its
   output under too; asleep it isn't run and gives silence, until an
   input reaches -90 again (a parameter or a note wakes it a block). A
   band split never sleeps (its bands are its state). Devices that keep
   time get `idle(frames)` while asleep (the chorus's sweep, the FDN's
   modulation, the control periods' place), so they wake in step: the
   realtime output then stays within -85 dB of the render (-14.7 dB
   before: the reverb's modulation stood still). The made-up projects
   16.5 -> 15.8 % of a core; a project with gaps more.

   Watched, not changed (decided: there's a charm to it, an
   emergent crunch): sleeping and waking step the output by at most the
   threshold's -90 dB (the projects' master within -85 dB of the
   render), but a strong upward compressor after a sleeping effect (OTT)
   lifts that step 30-40 dB -- a hiss floor going to silence, ~-55 dB at
   worst. If it ever shows: a worst-case test (a reverb asleep into OTT
   at full upward compression, the largest step at the wake), then a
   short fade on wake or a lower threshold before the upward stages.

## After v0.1: the MIDI update (decided 2026-11-28)

v0.2 starts with MIDI as one update: MPE, MIDI files in and out, MIDI out to
hardware (External Instrument, MIDI Out), controllers in clips and SysEx.
The steps (m0-m8): notes/roadmap.md "The MIDI update". The rest of the
post-v0.1 order stays a draft there.

## m0: the calls (session 129; all the recommended ones)

- Controllers live in the clip: a clip's own lanes (CC, bend, channel and
  poly pressure, program), moving, copying and splitting with it, played to
  the track's instrument and sent out as MIDI. **d6e's "CC lanes would be
  automation" is reversed**; the track's automation stays for the devices'
  knobs.
- MIDI out as two devices, Ableton's and Bitwig's: External Instrument (notes
  and controllers to a port / channel, the synth's audio back from an input,
  the round trip compensated) and MIDI Out (no audio back). One port and
  channel a device; no routing matrix, no per-track output setting.
- The clock: out only (clock, start / stop, song position, at their frame in
  the cycle). Following an outside clock waits: it's the tempo map's
  question.
- SysEx generic, all four: decoded in, sent out, timed events in clips, dumps
  received into `.syx` files and `.syx` files sent to a port. Nothing per
  synth (no librarian, no patch names).
- MPE's curves per note: pitch (semitones, relative), pressure, timbre, their
  times relative to the note's start, edited in a lane under the roll for the
  selected note. Transposed, the curves stay (pitch is relative); moved or
  quantized, they travel with the note; split, each half keeps its share;
  joined, they're joined.
- MIDI 2.0 later: MIDI 1.0 and MPE on the wire, but m1's events are wide
  (floats or 32-bit values, a note id on every note event), so 2.0 is a
  driver's change, not the model's.
- MIDI files: type 1 a track per SMF track, type 0 split by channel. Export
  leaves out automation with no CC and lists what it dropped.
- The order, hardware first (the user's Volca Bass, Volca Kick and TD-3: no
  MPE; DIN in on the Volcas, USB and DIN on the TD-3; CCs and clock in on
  all three): m1 events, m2 clips' controllers, m4 MIDI out and the clock,
  m3 MIDI in per track, m5 SysEx, m6 MIDI files, m7 MPE, m8 plugins' MIDI.
  The TD-3's slide is an overlap of two notes and its accent a velocity, so
  m4 keeps a note's off after the next one's on when they overlap, and puts
  offs before ons at one frame when they only touch.

## m1 built (session 129)

- device.h: a note event carries an id (VST3's noteId; 0 none, the note its
  pitch): the score numbers a project's notes from 1, the engine live ones
  (DAW_NOTE_ID_LIVE set), an off its on's. Beside the notes, DAW_CTL_EVENT /
  DAW_CTL_AT (`DAW_PROCESS.ctls`): CC, 14-bit CC, RPN, NRPN, bend, channel
  and poly pressure (its pitch and note id), program (bank in id), SysEx
  (bytes by pointer and length, owned by the sender for the block); a
  channel each; values floats (0..1, bend -1..1).
- The plan: `daw_plan_ctl_at` gives an event to a track's instruments, each
  once (a poly pressure to the zones its key is in, played as they play
  it), past its MIDI effects; a type that maps the event (midi_param, via
  `daw_ctl_controller`) gets its parameter's change at the offset instead,
  else the event in its queue (CTL_QUEUE a block). It replaces
  daw_plan_controller: live controllers take the same path at their frame.
- The score: an event is a note or a controller (ctl), controllers before
  notes at a frame; a SysEx pool beside (empty until m5).
- The engine: live CC, bend, pressures and programs as events (poly with
  the sounding note's id), the score's controllers to the plan.
- The bridge's block holds the wider note: DAW_BRIDGE_VERSION 3.
- No golden moved; nothing a built-in or a plugin hears changed.

## m2's data built (session 129)

- model.h: a clip's `ctls`, DAW_CLIP_CTL -- one flat array of points by
  lane (kind, number) then tick, so undo (daw_edit_touch_array), copies and
  cuts treat it as they treat the notes. Lanes: CC (0-127), 14-bit CC
  (0-31), bend (0.5 at rest), channel pressure, program (n / 127, held).
  A point is automation's (curve, shape); a tick has two at most.
- The score: a lane sends its value at its clip's start, then each change
  at its resolution (7 bits; 14 for the bend and a 14-bit CC) at its points
  and on a 1/64-beat grid inside a moving segment, cut at the clip's end;
  a program only at its points. The sort is total now (by track, then the
  event's kind and lane number -- a bank's CC ahead of its program -- then
  the order made: what glibc's sort gave the notes before, so no golden
  moved). A lane index per (track, kind, number) gives the chase: each
  lane's last value before a locate, sent before the held notes.
- The edits: a note goes where it starts, a lane is continuous -- a range
  copied takes the points inside it and a point at each cut with the value
  there (a curved segment cut is bent over its new length: close, not
  exact); a start trimmed keeps the points before it hidden, as the notes.
  A split plays the same bits as the clip whole (on the grid).
- The file: a clip's "ctls", [kind, number, tick, value, curve, shape],
  written only when there are some; a lane it can't have or a kind unknown
  skipped.
- The offline render reads the score too: it gives the controllers to the
  plans (it starts at 0, so it needs no chase).

## m2's roll: the calls (session 129; the recommended ones)

- The lanes in a panel at the roll's bottom, where the velocity row was: a
  few rows, one lane at a time -- the velocities, or a clip lane drawn as
  automation's braille line, its name and value in the keyboard's column --
  E going through them (vel, each lane the clip has, a new one), as E goes
  through the Arrangement's lanes. Not stacked lanes, not drawn over the
  notes.
- A new lane from a menu: bend, pressure, program, the common CCs by name
  (mod wheel, volume, pan, expression, cutoff ...) and "CC number..." for
  any other (the Volcas' and the TD-3's through it). No learning from the
  input yet.

## m2's roll built (session 129)

- ui/rollctl.c (roll.h's last section): a clip's lanes listed, named
  ("CC 74 Cutoff", briefly "CC74"), their values as sent (a bend's -8192 ..
  +8191), the new-lane menu (bend, pressure, program, 15 named CCs); a lane
  loaded into a DAW_ENVELOPE and stored back -- so envelope.h's point,
  curve and shape edits work on it unchanged, run with no history (its
  touch skips a NULL one) and the clip's points touched once on the way
  back: one undo step.
- screen/roll_lane.c: the panel (4 rows when the part has 14, 2 from 8,
  else 1), the line as automation's braille, ◆ its points, ▒ the cursor
  while it has the keys; shift+E through the lanes (past the last the menu,
  "CC number..." typed), shift+A its keys (automation mode's: Enter,
  alt+↑ ↓, ctrl+alt+↑ ↓, shift+J, shift+← →, Del; Esc back), a click a
  point, a drag it, a right click a point out or the menu.

## m2's recording built (session 129): m2 whole

- capture.h: the controllers beside the notes (DAW_CAPTURE_CTL: tick, the
  lane's kind and number, the pass, the lane's value), appended by the
  engine for midi_track at the notes' tick -- CCs (not the pedal, held into
  the notes; not 120 / 123), bend, channel pressure, programs.
- record.c: into the clip under each (none kept where there's no clip: a
  clip's still made only where a note starts), as held points -- the steps
  as they were sent -- a lane's recorded stretch (its first event to its
  last) replacing its points there; a loop's passes' clips each their
  pass's. One command with the notes.

## m4: the calls (session 130; the recommended ones)

- MIDI Out is a MIDI effect: it sits ahead of the instrument and passes
  its notes on (hardware layered with a synth on one track); alone on a
  track it only sends. External Instrument (m4c) is an instrument.
- Timing: what goes out is lined up with what's heard -- held back by
  what the plan delays the track's audio (its latency against the
  master's) plus the graph's output latency, with a trim of the device's
  own (ms) for the synth.
- The clock (m4b): set per output port (on / off, song position with it)
  in the MIDI outputs' list, whether a track sends there or not.
- An offline export renders hardware silent and says which tracks; a
  bounce through the hardware in real time later.
- The parts: m4a MIDI Out (the driver's output ports, the device, the
  delay queue, the loopback), m4b the clock, m4c External Instrument.

## m4a built (session 130)

- midi.h: the events back into MIDI 1.0 (daw_midi_note_bytes,
  daw_midi_ctl_bytes): a 14-bit CC its MSB then LSB, an RPN / NRPN
  101/100 (99/98) then 6/38, a program its bank's CC 0 / 32 first, a bend
  over -8192 .. 8191 as the decoder reads it; an on never at velocity 0, an
  off with none at 64.
- device.h: a type's `sends_midi` and DAW_PROCESS.midi_out (DAW_MIDI_OUT:
  messages at offsets, each with a `late` of its own). midifx/midi_out.c,
  daw.midi_out: channel and delay (+-100 ms); at a frame its parameters,
  the controllers, the offs, then the ons; it keeps what it holds, so a
  channel moved or a choke ends it; notes passed on as they came.
- The plan: a sender node gets its track's controllers too (beside the
  instruments) and its slot (TARGET.out_slot, from DAW_DEVICE.out_slot);
  midi_stage collects what it sends (DAW_PLAN_MIDI_OUT a process). A track
  with one is never ahead.
- The engine (engine_midiout.c): a queue on the output's clock (frames
  processed), each message due at its frame + the plan's latency + the
  graph's output latency (daw_engine_midi_delay) + its late; an off never
  before its on; what each slot's hardware sounds kept by device, so a
  MIDI Out gone from the song (or moved to another port) has its notes
  ended at the switch. daw_engine_midi_out after daw_engine_process gives
  the cycle's.
- The driver: 8 MIDI output ports on the audio node (midi_out_1..8, UMP
  from PipeWire 1.1, bytes before), each linked to the hardware input its
  patch names by alias (physical or bridge, not Midi Through); written in
  the cycle the process made them, at their frames. daw_driver_midi_ports,
  daw_driver_midi_patch; the null driver a "No device" port.
- The model and file: DAW_DEVICE.port (saved as "port", not an undo step,
  as an input), out_slot (the screen's, ui/inputs.c's daw_ui_midi_patch: a
  slot a port, shared).
- The screen: k (and the menu's MIDI Port...) the input picker's box
  listing the ports; the panel's bottom edge "→ port" ("(not here)"
  unplugged), the panel as wide as it; the delay kept up with the driver's
  out_latency each second. An export names the tracks sending to hardware
  (rendered silent: the offline render gives no midi_out).
- Left: a freeze of a MIDI Out track freezes its hardware as silence,
  unsaid; an armed track under Reduced Latency When Monitoring still has
  its MIDI held back the whole latency, and so does the keyboard played
  through a MIDI Out (thru to the hardware heard as late as the song);
  no program on the device itself (a clip's lane sends it); not played on
  the user's hardware yet.

## m4b built (session 131)

- The calls made on the way (the user's to revisit): the clock runs only
  while the transport rolls (not stopped, not in a count-in); 24 a
  quarter note whatever the meter (MIDI's beat), on the tempo map's ticks,
  ramps included; the ports it goes to saved with the project
  ("midi_clock", by alias; not an undo step), as a MIDI Out's port is,
  not in config.json.
- midi.h: the clock's messages, daw_midi_song_position (sixteenths, 14
  bits held), daw_midi_ump_word -- a system message a type-1 packet (pw.c
  sent everything as type 2 before: a clock would have been a malformed
  channel voice packet).
- engine_midiout.c's daw_engine_mout_clock, the live side per segment,
  before the plan's messages (a clock before a note at a frame), held back
  as they are: each slot started on a sixteenth -- a start at 0, else the
  song position and a continue, the first clock at once (a device plays
  that position on it); a jump (locate, the loop's wrap: R_JUMPED) a stop,
  then the same at the next sixteenth (a locate between them: no clocks
  until it); stopped or counting in a stop; a slot taken off a stop, one
  turned on joining at the next sixteenth in step with the others. A new
  song's map moving the next clock behind the playhead goes on from the
  playhead, no position sent. daw_engine_midi_clock (an atomic mask).
- The model: DAW_PROJECT.clock_ports, daw_project_clock / _set_clock;
  daw_ui_midi_patch gives the clock's ports a slot after the MIDI Outs'
  (shared when one names it) and the mask, sent to the engine with the
  patch.
- The screen: Edit > MIDI outputs..., the picker's box listing the
  hardware's ports, ● clock / ○ off, Enter, space or a click toggling (the
  box stays); a port the clock goes to that's unplugged listed "(not
  here)", to be turned off.
- Left: no clock while stopped (an arpeggiator following the tempo
  stopped); no per-port trim of the clock's timing (the MIDI Out's delay
  is its notes'); the song position past 1024 bars of 4/4 held at 14
  bits; an export or a freeze sends none; not tried on the user's
  hardware.

## m4c: the calls (session 131; the recommended ones)

- Audio From on the device (Ableton's), not the track's input: a MIDI
  track stays one, and External Instruments in a rack each have a synth.
- Always heard: the device is the instrument (no arm, no monitor).
- Its own latency a knob in ms (Hardware Latency), the input's added from
  the driver; a measured ping later.

## m4c built (session 131)

- midisend.h/.c: what MIDI Out did with a block, shared (its held notes,
  the order at a frame, a channel's move ending them); midi_out.c on it.
- instruments/external.c, daw.external: channel, gain (dB, glided),
  hardware latency (ms; its latency()); sends_midi and the new
  takes_audio (device.h). The picker's instruments list has it.
- The plan: an instrument that sends gets its own out buffer
  (INST.mo, INST_MOUT), written on whatever thread runs it and gathered
  after the ops in the instances' order (deterministic; no race with the
  pool), `direct` in DAW_PLAN_MIDI; a takes_audio one's io filled from
  its input slots before process (hardware_in; silence offline), and its
  input's latency (INST.extra, from DAW_DEVICE.in_latency) added
  wherever the plan reads an instance's latency -- not to `now`, so the
  moved-latency check stays the type's own. daw_plan_sends looks at the
  instruments too (a removed one's notes ended at the switch).
- The engine: a direct message goes out at once (its late only); the
  MIDI Outs and the clock are still held back by the plan's latency, which
  now includes the round trip.
- The model and file: DAW_DEVICE.audio_in (DAW_INPUT, moved ahead of it),
  in_slot (1-based), in_latency; "audio_from" in the project and not in a
  preset (library.c's skip list), daw_device_set_audio. The patch gives
  the devices' inputs slots after the tracks' (shared when the same
  channel); the screen sets in_latency from the driver's in_latency at
  every patch and every second (a move: the song again).
- The screen: shift+K (and Audio From... in its menu) the input picker
  for the device; k its port as a MIDI Out's; the panel's bottom edge
  "→ port ← input", the panel at least 30 wide. The export names its
  track (one with an input and no port too).
- Left: a freeze of its track freezes silence, unsaid (as a MIDI Out's);
  no input meter on the device; the MIDI's own way out (PipeWire's MIDI
  bridge) is in the knob, not measured; the input's latency follows the
  driver's per slot, its right channel's assumed the same; not tried on
  the user's hardware.

## m3: the calls (session 132; the recommended ones)

- Who hears the MIDI in: every armed MIDI track whose port and channel
  match (several armed at once), every one on Monitor In armed or not;
  with no MIDI track armed, the selected one as if it were. Monitor Off:
  recorded, not heard. Monitoring decides what a MIDI track hears, not
  whether its clips play (made without asking).
- A new MIDI track's input: every port's every channel ("All ins").
- Several armed MIDI tracks record at once, each what it heard into its
  own clips and take lanes.
- The computer keyboard is a port of its own: "Computer keyboard" in a
  track's list, and All ins includes it.

## m3 built (session 132)

- midi.h: DAW_MIDI_EVENT.port, the input slot it came in on (0 a port
  no slot names, 1..DAW_MIDI_IN_SLOTS = 8); the decoder leaves it 0.
- The driver: daw_driver_midi_sources (the hardware's MIDI outputs,
  pw_midi.c's) and daw_driver_midi_in_patch (the slots by alias).
  pw_midi.c's filter has 9 input ports, midi_in for the unnamed and
  midi_in_1..8; each source is linked to exactly one, moved when the
  patch names it or stops naming it; events tagged with the port they
  came on, running status per port. The null driver a "No keyboard".
- The engine: daw_engine_midi_listen (DAW_ENGINE_LISTENER: track, port
  -- a slot, ANY, NONE --, channel 0 / 1-16, play), staged command by
  command and put in place with the last (daw_engine_midi_track is one
  listener on everything). The live notes a pool (LIVE_NOTES 256: port,
  channel, pitch, track, id, play, sustained) instead of by pitch: a note
  from a port's channel to every listener hearing it, an id each; its off
  ends exactly those; a restrike ends them first. The pedal and CC
  120 / 123 a port's channel's. Controllers to every listener hearing
  them (poly pressure with its note's id on that track). A keyboard note
  (CMD_NOTE) to a listener with play 0 is recorded, not played.
- The capture: midi_track[DAW_CAPTURE_MIDI = 16] and n_midi, a lane each;
  a note and a controller carry their lane; the room kept for offs is
  128 a lane; daw_capture_midi_lane. rec_held / rec_vel per lane.
- The plan: a MIDI track on In is live (never ahead) and monitored for
  Reduced Latency (In, or Auto armed; armed and Off isn't).
- The model and file: DAW_TRACK.midi_in (alias, DAW_MIDI_IN_KEYS
  "@keys", DAW_MIDI_IN_OFF "@none", NULL all), midi_channel, midi_slot
  (the UI's); "midi_in" {port, channel} and "monitor" written when not
  the default. Found on the way: a MIDI track's "arm" was written but
  never read back.
- ui/inputs.c: daw_ui_midi_in_patch (a slot a port, shared),
  daw_ui_midi_listen, daw_ui_hears_keys, daw_ui_midi_rec,
  daw_ui_midi_in_label. ui/record.c: daw_ui_capture takes the MIDI
  tracks; a take's reader takes its track's lane.
- The screen: daw_screen_route sends the listeners (play_id gone); the
  keyboard's notes to each listener hearing it; step input only from
  what the selected track hears; a MIDI track's second row ● monitoring
  input, clicked as an audio track's; ctrl+shift+I the picker (All ins,
  Computer keyboard, the sources, a port not here, No input), then the
  channel; an undo step. ctrl+shift+O cycles a MIDI track's monitoring.
  A note off matching none from its port ends the channel's pitch from
  any port: a source the patch moved to another slot under a held key
  (its off on the new slot) leaves nothing stuck.
- Left: a ninth port across the project hears nothing (NONE); MIDI
  learn takes every port's; an armed MIDI track doesn't ask for the
  small quantum (as before); the roll's previews go where the keyboard
  does; MPE zones (e5) and an outside clock not yet; not tried on the
  user's hardware.

## m5: the calls (session 132; the recommended ones)

- The parts: m5a the wire (in and out), m5b the librarian (.syx to a
  port, a dump into a .syx), m5c SysEx in clips.
- A .syx sent to a synth goes a message at a time with a gap between
  (20 ms by default, set at the send and in config.json).
- A dump comes in through a box (Edit > SysEx...): its port picked, the
  messages and bytes counted as they come, Enter saves them to a .syx
  named then, Esc drops them.
- In clips, a lane of markers under the notes: each message at its time,
  labelled by its maker's ID and length; a .syx's messages put in at the
  cursor, moved, deleted; recording fills it. No byte editor.

## m5a built (session 132)

- midi.h: DAW_MIDI_SYSEX, an event's bytes (len, data: the caller's for
  the cycle); DAW_MIDI_IN, a port's decoding state (running status, the
  SysEx assembled, at most DAW_MIDI_SYSEX_MAX = 64 KB);
  daw_midi_in_bytes / _in_ump (the SysEx across calls, real-time bytes
  inside it, one cut short by a status or past the most dropped; UMP's
  7-bit packets, type 3); daw_midi_sysex_ok; daw_midi_sysex_ump (a
  message or a piece of one as packets: start, continue, end, complete
  from its F0 and F7). The plain decoders skip SysEx as before.
- device.h: DAW_MIDI_OUT_AT's sx / sx_len (len 0). midisend: a
  DAW_EV_SYSEX out as it came, on no channel (a MIDI Out, an External
  Instrument). Found on the way: put() filled a message field by field
  into a malloc'd list, so a new field kept garbage -- it writes the
  whole message now.
- The engine: a SysEx in to the tracks hearing it as a DAW_EV_SYSEX
  (the driver's bytes for the cycle; not recorded, m5c's; the UI's ring
  gets the event without its pointer). Out: the bytes copied into a pool
  (SX_POOL 256 KB, emptied once none waits), a long one a piece a cycle
  (DAW_ENGINE_SYSEX_CYCLE = 254: F0, 42 packets' data, F7), the slot's
  other messages after its end, real-time ones (the clock) between its
  pieces; DAW_ENGINE_MIDI_OUT's sx / sx_len.
- The driver: pw_midi.c a DAW_MIDI_IN a port, a byte ring beside the
  events, daw_pw_midi_take copying a SysEx's bytes into the cycle's
  buffer (one that doesn't fit waits for the next); pw.c writes a piece
  as UMP packets (bytes before PipeWire 1.1); DAW_DRIVER_MIDI_OUT's sx.
- tools/fuzz/midi.c: the decoder fed in pieces, every SysEx one, its
  packets decoding back to it.
- Found: PipeWire 1.6's own conversion of a raw-MIDI port to a UMP one
  doesn't carry a SysEx across buffers (a source sending bytes in
  pieces); one sending UMP, or bytes whole, comes through. Not ours to
  fix; driver_test sends it whole.
- Left: plugins get no SysEx (m8); a SysEx in a MIDI clip m5c's.

## m5b built (session 132)

- import/syx.c: a .syx's messages (each F0, 7-bit data, F7, at most
  64 KB; bytes outside one skipped, one cut short or too long dropped,
  both counted; a file at most 64 MB), written whole; a message's maker
  (one byte, or 00 xx yy). Fuzzed: tools/fuzz/syx.c.
- The engine: DAW_ENGINE_SYSEX, the librarian's send -- the next message
  queued once its slot's last SysEx has gone whole and `gap` frames
  after it, straight out (not held back), done after its last, cancelled,
  or replaced by another; its bytes copied as each is queued. What comes
  in goes to a ring for the UI too (DAW_ENGINE_SYSEX_SEEN, 1 MB, a
  message whole or not at all) with its input slot:
  daw_engine_sysex_seen.
- ui/sysex.c: the dump kept as it came; the SysEx folder
  ($CTUI_DAW_SYSEX, else ~/Documents/ctui-daw/SysEx), a name's file.
- The screen (sysex_view.c): Edit > SysEx... the receive box (the
  sources, the one under the cursor patched to a slot while it's open,
  the dump counted, Enter names and saves it, Esc drops it); a .syx in
  the browser (▦) the send box (the outputs, + / - the gap 5 ms a step
  from config.json's sysex_gap_ms, Enter sends, the count as it goes,
  Esc stops it); the incoming SysEx drained every frame.
- The command line: ctui-daw sysex ports / send FILE PORT [--gap MS] /
  receive FILE PORT [--idle S] (cli_sysex.c: the driver and an engine
  with an empty song; a port by its alias, or a part of one).
- Docs: manual (SysEx), cli.md, config.md (sysex_gap_ms), formats.md
  (.syx; and m3's midi_in and a MIDI track's monitor, missed then), the
  man page.
- Left: no place of its own in the browser (~/Documents reached as any
  folder); the CLI waits 300 ms for a link rather than knowing it's made;
  not tried on the user's hardware.

## m5c built (session 133): m5 whole

- model.h: a MIDI clip's `sysex` (DAW_CLIP_SYSEX: tick, at, len) by tick,
  the order put in at one tick, their bytes in the clip's `sx_data` in the
  same order (engine/clipsx.c: add -- checked whole --, remove, move either
  way with its bytes rotated along, copy over a range, keep before a tick).
  Two plain arrays, so an edit's undo is daw_edit_touch_array's and nothing
  points outside the clip.
- The score: each message an event (DAW_EV_SYSEX) at its frame, its bytes
  copied into the score's pool (`sysex`, sized first), cut at the clip's
  end, a muted clip's none; not a lane, so a chase never sends one (a dump
  isn't a value held: started mid-song, the one at the start isn't sent).
  The plan gives it to the MIDI Outs and instruments as any controller
  event; midisend sends it, engine_midiout copies it at take.
- The file: a clip's "sysex", [tick, the bytes as one hex string], only when
  it has some; one that isn't a whole message skipped.
- The edits: a message goes where it starts (daw_arr_copy_midi, split,
  trim, a start moved: as the notes), touched with the clip.
- Recording: the capture's DAW_CAPTURE_SYSEX (4096 messages, 1 MB of bytes,
  allocated with the notes), filled by rec_ctl from the cycle's bytes;
  the take puts each into the clip under it (none where there's none, as
  the controllers), a loop's pass into its pass's clip.
- The roll (rollctl.c, screen/roll_sysex.c): the lane {DAW_EV_SYSEX, 0},
  listed after the controllers' when the clip has any, in the new-lane menu
  after the program. Markers labelled "41 12B" ("+n" more in the cell), the
  bytes at the cursor under it; Enter the SysEx folder's .syx files (24 at
  most, by name) as a menu, the picked one's messages from the cursor on, each after
  the last would have gone at DIN's 3125 bytes a second and sysex_gap_ms;
  shift+← → a grid step, Del, a drag, a right click. The browser's send box
  takes `c`: the file into the open clip at the roll's cursor.
- Left: SysEx recorded with no note makes no clip (as the controllers); the
  Arrangement doesn't draw a clip's SysEx; the menu shows the first 24 .syx
  by name; m6's export will need to write them.

## m6: the calls (session 133; the recommended ones)

- The parts: m6a the reader (import/smf.c, fuzzed `smf`) and a file into a
  project -- `ctui-daw import`, SONG, the browser --, m6b the writer.
- An imported track gets the built-in Synth, so the file plays at once.
- A .mid in the browser goes into the song at the playhead: a one-track
  file a clip on the selected MIDI track, more tracks new ones; the file's
  tempo ignored there, its beats kept. As its own project (its tempo map,
  meters, markers): `ctui-daw import` and SONG.
- Export in three places: `ctui-daw export SONG OUT.mid` (by the
  extension), File > Export MIDI... for the song, a clip's menu for one
  clip.
- One clip a track on import: bar 1 to the bar after its last event.

## m6a built (session 133)

- import/smf/smf.c: the reader -- MThd (format 0-2, ticks a quarter or
  SMPTE's), every MTrk chunk whatever the count says; channel messages
  with running status (kept across metas, cleared by SysEx), SysEx whole
  or in packets (F0 then F7s, joined while nothing came between), other
  F7s skipped, system common and real-time bytes skipped and counted;
  ticks to DAW_PPQN rounded (SMPTE's seconds at 120 BPM); a track cut short
  kept to the cut, counted once; at most 4M events, 2^40 ticks.
- import/smf/smf_build.c: the project -- the tempo map exact (frames a tick
  rate * us / (10^6 * DAW_PPQN), reduced), meters, markers; a track a
  voice (format 0's a channel, "NAME N" / "Channel N"; format 1's and 2's a
  track, its channels merged and said; a conductor no track), the Synth on
  each; one clip from 0 to the bar line after its last event; notes first
  on first off, eight a channel's pitch at once (a ninth ends the oldest),
  the pedal held into them as recording does (a struck again ends the
  held one), CC 120 / 123 ending them, the rest ended at the track's end;
  the controllers as held points, sorted once into the clip (two a tick
  at most), the notes sorted by start; SysEx into the clip's lane.
- In: SONG and `ctui-daw import FILE.mid FOLDER` (its warnings the
  import.txt), the browser's Enter (ui/midifile.c: one track's onto the
  selected MIDI track, a Synth on it if empty, more tracks new ones, each
  clip pasted at the cursor, the song's tempo kept). Fuzzed:
  tools/fuzz/smf.c (the reader's invariants, then the project's text
  written, read and written the same).
- Left: a .mid isn't opened as its own project from the screen (the CLI's);
  RPN / NRPN come in as their raw CCs; key signatures and text metas
  aren't taken; m6b the writer.

## m6b: the calls (session 134; the recommended ones)

- A track's channel: its MIDI Out's or External Instrument's (the first in
  its chain), else its MIDI input's channel when one is set, else 1.
- The clips as written: every MIDI track's, muted clips left out, the
  tracks' mute and solo not looked at; MIDI effects not applied (the
  tracks that have them listed).
- Automation as CCs through MIDI learn: a lane on a parameter a learned CC
  (or 14-bit pair) drives is written as that CC on the learned channel,
  mapped back over the learn's range; every other lane listed as dropped.
  The clips' own controller lanes are written as they are.

## m6b built (session 134): m6 whole

- import/smf/smf_write.c: daw_smf_write (bytes) and daw_smf_export (a
  file, path.tmp renamed): format 1 at DAW_PPQN, no running status. The
  conductor: a meter and a tempo (us rounded from the rational) wherever
  either changes -- a ramp's steps each a tempo --, the markers; for the
  whole song every point and marker, past the song's end too. A track a
  MIDI track with something in the range, its name a meta: the clips'
  notes (velocity n / 127 rounded, 1 at least; an off at 64), their lanes
  walked as score.c's lane() walks them (the value at the clip's or
  range's start, then each change of the kind's steps, on
  DAW_SCORE_CTL_GRID inside a moving segment; written from the step, not
  the float: a 14-bit CC its MSB then LSB), their SysEx (F0, its length,
  the rest); at one tick controllers and SysEx first (by kind and number),
  then offs, then ons. The channel: the first sends_midi device's
  "channel" param, else midi_channel, else 1. Automation: a device lane
  whose parameter a DAW_LEARN (CC or CC14, not a placeholder's) drives, as
  that CC on the learn's channel, its value (norm - n0) / (n1 - n0) over
  the learn's min and max, walked the same way; the rest counted. Said: MIDI
  effects (a role-MIDI device not a sender, racks too) by track, automation
  lanes with no learned CC, muted clips, audio tracks with clips. Refused:
  nothing written ("no MIDI in it"), an audio clip.
- A range: a note written when it starts in it; a clip export from its
  start to its end, no markers or automation, named by the clip (else its
  track).
- Out: `ctui-daw export SONG OUT.mid [--range BAR-BAR]` (by daw_smf_is:
  .mid .midi .smf .kar; any other flag refused), what's left out a line
  each on stderr. The screen: File > Export MIDI... and a MIDI clip's menu's
  Export MIDI... open ui/screen/midiexport_view.c's box (the range -- song,
  loop, or the clip with its bars --, Save as, Export; Export Audio's keys),
  written at once, a file there replaced on a second Enter, the status line
  naming what was left out.
- Read back (m6a): the same score event for event (smfout_test), the tempo
  exact where the tempo's a whole microsecond; a lane's first value comes at
  its clip's start (where the score sent it anyway).
- Found by the fuzzer (`smf`, its harness now writing each project out and
  reading it back): a gap past a delta's four bytes (2^28 - 1 ticks) was
  written as five -- split with empty text metas now; an End of Track is
  kept to DAW_SMF_TICKS. m6a's: an on as a track's last event made a note
  at its clip's end, never played (a note's end is a tick past its start
  now, and the clip holds it); the reader's tick limit counted the file's
  ticks, not DAW_PPQN's, so a file at 96 a quarter made a project ten
  times past what a file holds (cut in DAW_PPQN now).
- Left: a ramp read back as its steps' points loses up to a frame a point
  (the map floors a point's start, not a ramp's steps: 60 frames over a
  bar's ramp of 130 steps); a 14-bit CC lane reads back as two 7-bit ones,
  a CC 64 lane as the pedal; same-pitch overlaps pair first-on first-off
  as any MIDI file does; no "open a .mid as a project" on the screen yet
  (m6a's).

## m7: the calls (session 134; the recommended ones)

- The order: e1 the model, e2 the engine, e3 the built-ins first (heard,
  render-tested, the curves from the file); then e4 the roll's lane; then
  e5 in and out (no MPE controller at hand: last).
- The built-ins: a note's pitch curve (semitones, +-48: MPE's default)
  bends its voice on every built-in, over the channel's bend, always.
  Pressure and timbre are per-voice sources in the Synth's mod matrix; FM,
  Sampler and Granular get a fixed pair, pressure to level and timbre to
  their filter or brightness.
- MIDI effects carry expression: a note made from a note keeps its curves
  (a chord's copies bend together, an arp's step plays the held note's
  curve from where it is at the step).

## m7 e1-e3 built (session 134)

- e1, the model (engine/noteex.c, model.h's DAW_NOTE_EXPR): a clip's flat
  array of points by note key, dimension (device.h's DAW_EXPR_PITCH,
  _PRESSURE, _TIMBRE: semitones +-48, 0..1, 0..1, all at rest 0) and tick
  from the note's start, automation's shapes and curves, a jump's two at a
  tick; the key a note's DAW_NOTE.ex (0 none), the clip's own, made the
  highest + 1, never saved. A note moved or transposed keeps it (the key
  travels in the notes array); daw_clip_note_copy gives a copy a new key
  and its points, which is what daw_arr_copy_midi (split, duplicate,
  paste, range copy, the clip's clone) and the roll's duplicate use.
  Deleted notes leave their points (pruned by daw_note_ex_prune; the file
  writes only the notes'). Undo: the array touched with the notes
  (daw_arr_touch_clip, the roll's touch). The file: a clip's "expr",
  [note index, dimension, tick, value(, curve, shape)], the index the
  note's in "notes" (a note the reader skips doesn't shift the rest), none
  written without points; an older build reads the notes and ignores it.
- e2, the engine: DAW_EV_EXPR (number the dimension, id the note's). The
  score walks each curve from the note's on to its off as a lane is
  walked (its value at the on, each change on DAW_SCORE_CTL_GRID inside a
  moving segment); at a frame the order is controllers, offs, ons, then
  the expressions (event_cmp's order_of), so a voice is there first.
  They're no lane's (is_lane) and a chase of lanes never gives them; the
  score's ex_at indexes them by note id, dimension and frame, and
  daw_score_expr gives a held note's last before a locate, sent after the
  chased ons (engine.c, engine_ahead.c). The plan queues them to a track's
  instruments as any unmapped controller (past its MIDI effects). The MIDI
  effects carry ids: DAW_MFX_SOUNDING keeps each output pitch's (an on
  carries its source's, the off its latest's), Chord's copies and strums,
  Note Length's notes, the movers' (Pitch, Random, Scale), the
  Arpeggiator's steps (a key's id kept with it). DAW_SPLIT has a ctl hook,
  called at its offset after the notes. MIDI Out sends none (e5).
- e3, the built-ins (instruments/voice_expr.h, shared): a voice's id and a
  UDSP_SMOOTH a dimension, gliding 8 ms (DAW_VOICE_EXPR_MS) a control
  period a step, the first after its on a jump (then voice_control at
  once). Synth: pitch onto p1 beside the channel's bend; matrix sources
  `note press` and `timbre` appended (SYN_SRC_NOTE_PRESSURE, _TIMBRE; the
  knob's range now SYN_SRCS - 1). FM: pitch with transpose and bend, the
  carriers' gain times 1 + pressure, the filter's semitones + 24 x timbre.
  Sampler: the same on its step, its voices' gains and its filter's cutoff
  (20 kHz at most); a release-triggered region's voice takes no id.
  Granular: pitch in its bend, pressure on its matrix's amp, timbre on its
  cutoff. At rest each adds 0 or multiplies by 1: no golden moved.
- Left: the roll's clipboard (copy / paste of notes) drops the curves (its
  notes are plain DAW_NOTEs: done in e4, below); a note split in the roll isn't a thing
  yet; a mono / legato voice going back to a key still down keeps the last
  note's id; MIDI files and .dawproject don't carry curves either way yet
  (e5); plugins get none (e5).

## m7 e4: the calls (session 134; mine, the user's "continue")

- The lane is a controller lane's (roll.h's DAW_ROLL_LANE {DAW_EV_EXPR,
  dim}): the same panel, keys, mouse and envelope edit, so nothing new to
  learn; one note's curve at a time, not every note's overlaid (a panel 4
  rows high can't tell them apart).
- Its note: the one selected alone, else the one at the cursor. An edit
  selects it alone, so the cursor walking off it along the lane keeps it.
- The pitch lane is +-12 semitones across (a slide's usual reach, a
  semitone a step), +-48 once a point is past 12, so a file's wide bend
  isn't clamped when it's stored back.
- The clipboard is a clip of its own (daw_roll_copy's), so the curves go
  with the notes through daw_clip_note_copy as everywhere else.

## m7 e4 built (session 134)

- ui/rollctl.c: daw_roll_expr_note / _at / _text / _step / _env / _store,
  the lanes listed when any note has a curve of the dimension, the menu's
  three after the SysEx; the store makes the note's key, keeps the ticks
  to its span, touches notes and curves (one undo step). ui/roll.c: the
  clipboard a DAW_CLIP; a compact (delete, what a note lands on) prunes
  the gone notes' points. screen/roll_lane.c: the lane drawn along its
  note alone, "no note" when there's none (the lane's edit keys kept from
  the notes' then, plain arrows the cursor's); roll_view.c marks a note
  with curves `~` in its second column.
- Left: a curve isn't recorded (e5); a note's curves aren't drawn on the
  note itself, only the `~`; several notes' curves aren't edited at once.

## m7 e5: the calls (session 134; the recommended ones)

- Split three ways: e5a MPE in (played live and recorded); e5b MPE out on
  a MIDI Out, MIDI files' MPE both ways and `.dawproject`'s expressions
  read; e5c plugins' note expressions (the scan's version bump; make
  test-x / test-wine), last.
- MPE in is a setting of a MIDI track's input: off, the lower zone
  (master 1, notes on 2-16) or the upper (master 16, notes on 15-1); a
  controller's configuration message (RPN 6) sets it on the tracks
  hearing it, its notes' bend range (RPN 0 on a note channel) too.
- A take's curves are thinned, as recorded automation is, to a small
  tolerance.
- MIDI files: a clip with curves written as MPE (the configuration
  message, notes spread over channels 2-16, each with its bend, pressure
  and CC 74), the rest as now; a file read as MPE only when it has the
  configuration message.

## m7 e5a built (session 134)

- The engine (engine.c): DAW_ENGINE_LISTENER's mpe and bend (the command's
  `on` carries them: bits 17-18, 19-25); a zone's listener hears every
  channel. On a note channel (mpe_member: the lower's 2-16, the upper's
  15-1) a bend (times the bend range, DAW_MPE_BEND 48 when 0), a channel
  or poly pressure and CC 74 are the expressions (mpe_dim) of the live
  notes sounding there on that port, sent to the plan as DAW_EV_EXPR with
  the note's id and recorded (rec_expr: while the note's being recorded),
  never as the channel's controllers; each port's channel's last values
  (mpe_last, mpe_has) are a note's start at its on, the ones at rest left
  out. The master channel's go as before. capture.h: DAW_CAPTURE_CTL's
  pitch, daw_capture_expr (an entry whole before it's published).
- The model: DAW_TRACK.midi_mpe (DAW_MPE_OFF, _LOWER, _UPPER) and mpe_bend
  (0: 48), saved in "midi_in" ("mpe": "lower" | "upper", "mpe_bend"), an
  undo step; the input picker's channel lines end with the two zones; the
  input's label "· MPE" / "· MPE upper".
- The configuration (ui/inputs.c): daw_ui_mpe_seen keeps each port's
  channels' RPN selected (CC 101 / 100) and reads a data entry (CC 6):
  RPN 6 on channel 1 or 16 a zone (0 note channels: off), RPN 0 on another
  the notes' bend range; daw_ui_mpe_apply onto a track (a zone off turns
  off only a track in that zone). screen.c's mpe_heard: from the events
  seen, onto the tracks hearing them, one undo step ("MPE from the
  controller"), the listeners sent again.
- Recording (ui/record.c): the controllers' lanes leave the expressions
  out; put_exprs puts each onto the note of its pitch sounding at its tick
  in the clip under it (the take lane's clip), a curve the take made
  replacing what it had, straight segments; thin_curve thins each with
  daw_env_thin in its units (0.05 semitone, 0.005), the points left kept
  exactly as they were, a curve that never left its rest dropped.
- Left: one zone per track and its notes on every other channel (a
  configuration's channel count isn't kept: a split of two zones on one
  port needs two tracks, each its zone); no picker line for the bend range
  (the file, or the controller's RPN 0); two notes of one pitch at once on
  two channels record as one restruck (the take pairs by pitch); a live
  expression reaches the live plan only (an ahead track's once it's live,
  controllers' way); poly pressure off an MPE input still isn't recorded.

## m7 e5b: the MIDI Out's calls (session 135; mine, the user's "continue")

- MPE out is a setting of the MIDI Out (mpe: off / lower / upper; voices,
  the zone's note channels, 15; bend range, 48), its channel not looked at
  while it's on. Off, nothing it sends changes.
- A note on a channel of its own: the free one given or freed a note
  longest ago, else the one with the fewest notes, given one longest ago.
  Its start values just before its on, a value its channel already has
  not sent again; the controllers on the master channel.
- The configuration (RPN 6 on the master, the bend range as RPN 0 on the
  first note channel, each followed by the null RPN) when it's turned on
  and whenever one of the three changes, what it holds ended first; the
  zone turned off says so (RPN 6 of 0).
- MIDI files: a track is MPE when a note written has curves, the lower
  zone always (15 channels, bend 48: a curve's whole reach); its
  controllers moved onto channel 1. A file is read as MPE when any track
  has the configuration (the file's zone, not a track's).
- .dawproject: a Note's Points on transpose (semitones), pressure /
  polyPressure and timbre are its curves, timed from its start; pitchBend
  inside a note stays reported (its scale isn't pinned down).

## m7 e5b built (session 135)

- engine/midisend.c (MIDI Out's and External Instrument's sender):
  DAW_MIDISEND's zone, voices and bend as sent and as wanted
  (daw_midisend_mpe), applied at a block's start and after a parameter's
  offset (mpe_apply: all off, the old zone's RPN 6 of 0, the new one's
  configuration, every channel's sent values forgotten). Notes by id in a
  table of 128 (DAW_MIDISEND_NOTES; past it an on isn't sent), each
  channel's notes and stamp; an on scans the block's controllers at its
  offset for its id's DAW_EV_EXPR to send its start (put_expr: bend over
  the range through daw_midi_ctl_bytes, a channel's last 14 / 7 bits kept
  in `sent`, -1 unknown); the expressions after the ons, by id. Off, the
  EXPR events are skipped as before. MIDI Out's params 3-5 (mpe, voices,
  bend range); External Instrument has none yet.
- import/smf/smf_write.c: the notes collected per track (NOTE_OUT, across
  its clips) and written after the lanes (notes()): as before, or MPE --
  the lanes' channel moved to 1, the configuration at 0, channels by start
  (the free one with the earliest end, else the one ending first), each
  dimension walked as the score walks it (expr_q's quantizing, the
  channel's last value kept), a new class CLS_PRE between the offs and the
  ons for a note's start. Said in warn.
- import/smf/smf_build.c: zone_of (the first RPN 6 on 1 or 16 in any
  track, an RPN 0 on a note channel its bend), voice() by a channel mask;
  on a note channel bend / pressure / poly pressure / CC 74 are expr_in's
  (the channel's value, a point on each of its sounding notes), a note's
  start the channel's values; curves() sorts them in (the last at a tick,
  repeats and all-rest curves dropped, a note with none keyless); the
  zone's RPN CCs no lane; format 0's zone one track "MPE".
- import/dawproject/dawproject_clips.c: note_points.
- Found on the way: the reader first gave a note only the values that
  changed after its on, so a curve held its first change from the start
  (the round trip's bytes differed); a note's start is now each
  dimension's channel value, rest included.
- Left: External Instrument sends no MPE; one zone a MIDI Out (no split
  of two zones on a port); a MIDI file's MPE track the lower zone always,
  the zone's channel count not kept on reading; the configuration isn't
  sent again on a stop (hardware switched on later doesn't hear it until
  a knob moves); a note sharing a channel (all busy) bends its neighbour.

## m7 e5c: the calls (session 135; the recommended ones)

- Both kinds: VST3 note expressions where the plugin lists them, else MPE
  over MIDI channels where its IMidiMapping gives each channel a bend
  parameter of its own (JUCE's), else the notes alone.
- The helper asks the plugin at load (its controller's
  INoteExpressionController, its physical mapping, its IMidiMapping):
  nothing new in the scan, no version bump.
- Mine on the way: only a note with expressions at its on goes on a
  channel of its own; the rest stay on channel 1, so a plugin listening
  on one channel plays as before.

## m7 e5c built (session 135)

- The bridge (engine/bridge.h, bridge.c; DAW_BRIDGE_VERSION 4): the
  block's DAW_EV_EXPR events as DAW_BRIDGE_EXPR {offset, id, dim, value},
  512 a block, after the notes at an offset.
- The helper (vst3/lists.c, the portable half; hostcore.c asks at start):
  DAW_VST3_NX. Note expressions: the X / Y / pressure physical mapping's
  types, else tuning (0.5 + semitones / 240) and brightness, pressure
  else poly pressure; a type that isn't tuning takes pitch over +-48.
  Each on given a noteId of the helper's (a table of 128 by the DAW's
  id), an off by id and pitch (a chord's copies share an id), by pitch
  alone only for the bridge's own offs (id 0); an expression onto every
  note of its id. The channels' way (e5c2): channels 2-16 each with a
  bend parameter of its own (checked distinct) -- a note with an
  expression at its on offset onto the free channel given or freed a
  note longest ago, its start and then its curve as the channel's bend
  (0.5 + v / 96), aftertouch and CC 74 parameters' changes (into the
  block's changes after the DAW's), a value the channel has not again.
- The suites' plugin: Test Sine lists tuning, brightness and a pressure
  of its own (kCustomStart), mapped onto X, Y and pressure, its voice
  tuned and pressed by its note's id; $DAW_TEST_PLUGIN_MPE makes it list
  none and map each channel's bend / aftertouch / CC 74 to parameters of
  their own (100 / 120 / 140 + channel).
- A real plugin: Surge XT's VST3 (JUCE) lists none and maps the channels,
  so it gets the channels' way; with its MPE off its bend range is 2, so a
  +48 curve is +2 semitones (tools/plugin_null.py's expression case).
- Left: the plugin's MPE mode and bend range are its own to set (no RPN
  reaches a JUCE plugin through parameters); a plugin's note expressions
  on other channels or buses than the first; a type's own value range
  (its valueDesc) not read; a late block's expressions dropped.

## m8: the calls (session 135; the recommended ones)

- In first, then out: m8a what a plugin is sent (poly pressure, SysEx,
  program changes; the clips' and the controller's CCs, bend and channel
  pressure already reach it through IMidiMapping, m2-m3), m8b what it sends.
- A plugin's MIDI output goes down its chain, as a built-in MIDI effect's
  notes do (a MIDI Out after it sends them to the hardware, an instrument
  after it plays them); a plugin with an event output and no audio output
  is a MIDI effect. Another track taking it as its input: not now.
- A program change goes to the plugin as its program parameter (VST3's
  kIsProgramChange); a plugin without one keeps its patch.

## m8a built (session 135)

- The bridge (engine/bridge.h, bridge.c; DAW_BRIDGE_VERSION 5): the
  block's DAW_BRIDGE_EXPR list became DAW_BRIDGE_EVENT {offset, kind, id,
  dim, value} -- expressions, poly pressures (dim the pitch), SysEx (id its
  bytes' place in the block's sx pool of 64 KiB, dim their count) -- 512 a
  block. A DAW_EV_PROGRAM is the program parameter's change at its offset
  (DAW_BRIDGE_PLUGIN.program: the first parameter the scan's flags mark
  kIsProgramChange with steps, sent; the number clamped to its steps, the
  bank not sent).
- The helper (vst3/lists.c's other()): a poly pressure as VST3's, its
  note's noteId and channel where the table has it; a SysEx as a data
  event of kMidiSysEx, its bytes inside F0 .. F7 (JUCE's way: its wrapper
  adds them back), one not so framed dropped.
- The suites' plugin: Test Sine's Program (hidden, 3, its output / (1 +
  it)) and its SysEx 7D 01 vv (the level vv / 127).
- Left: RPN / NRPN / 14-bit CCs and SysEx to an audio effect plugin (only
  the instruments are the track's targets); the bank of a program change.

## m8b built (session 135)

- The scan (scan version 3: every plugin scanned again once) records a
  class's event outputs ("events_out"); daw_vst3_class_note_fx: not an
  instrument, MIDI in and out, no audio out. vst3dev.c makes its type
  DAW_ROLE_MIDI: the plan runs it in its MIDI stage (synchronously, the
  bridge's process), what's after it hears what it sends.
- The bridge (version 6): the helper's out_notes -- the plugin's output
  note-ons and offs, in offset order, at most DAW_BRIDGE_NOTES -- and the
  device's midi_out: each checked (pitch, on 0/1, offset in the block and
  never before the last, a NaN velocity 0), ids none, an off for a note it
  never passed on dropped; a choke it's given passed on. Its out[128]
  counts what it passed on; not answering (loading, late, gone) its
  midi_fallback ends those and passes the input through. bridge.c's own
  note_put: the helper links bridge.c alone.
- The UI: the Plugins place's third kind, MIDI Effects (the browser
  info's midi); the picker lists a note-effect plugin among the MIDI
  effects of a MIDI track. `ctui-daw plugins` says "MIDI effect"; --try
  gives it the C4 and counts the notes it sends on.
- The suites' plugin: Test Fifth (no audio, no controller; each note on
  and a fifth above).
- Left: a plugin's controllers, poly pressure and SysEx out (notes only);
  an instrument's or effect's event output (only a note effect's is read);
  another track taking a track's MIDI as its input; a note effect's
  output notes carry no ids, so its notes' expressions don't follow.

## The frame and Windows: the calls (session 137, the user's)

- **The frame is v0.2** (g4, from v0.3): ctui-daw's own window through
  ctui's CTUI_HOST when there's no ctui-host, its frame drawn there; the
  link's waits on ctui-wm (notes/roadmap.md "The frame").
- **Reversed 2026-12-02 (session 140, the user's):** `-w` opens our own
  window first (our frame) and falls back to ctui-host's; `--ctui-host`
  asks ctui-host first. On the user's desktop ctui-host always runs, so
  the frame had never shown there. Teaching ctui-host the frame (ctui-wm's
  side) stays possible, not planned.
- **Windows is v0.3**: windowed only; clang (llvm-mingw, cross-built, the
  suites under wine), never MSVC (the vector extensions stay); WASAPI and
  ASIO, WinMM MIDI; Windows VST3s native, a helper process each; the same
  renders as Linux is the aim (w0 measures libm's part); a build to the
  user's Windows VM last (notes/roadmap.md "Windows").

## g4 built (session 137): the window's frame

- ctui (a17e489): `ctui_wl_frame_edges(wl, band)` -- within
  band logical px of an edge (4 bands' reach along each side at a
  corner) the pointer takes the edge's resize shape and a left press is
  xdg_toplevel_resize, neither queued for the app (its release neither),
  while the frame's the app's and the window isn't maximized, tiled or
  fullscreen. `ctui_host_frame(host, caption, ctx)`: the app's frame
  asked for, the edges at CTUI_HOST_EDGE (4), a left press on a cell
  caption() says is the title bar's a move (a second within 400 ms
  maximize / restore), its release swallowed; focus events on.
  ctui_host_own_frame / _states / _minimize / _maximize. present_test
  presses it in its headless sway with a virtual pointer (protocols/'s
  wlr-virtual-pointer, test-only): inside the app's, the edge a resize
  (wider, not heard), the title row a move (the old spot now inside the
  window's top rows), the frame given back.
- ctui-daw: the Makefile builds ctui's vk/ and wl/ (the protocols' glue,
  the shaders, the font generated in $(BUILD)/host-gen/) where Vulkan,
  glslc, xxd, wayland-client / -scanner / -protocols and xkbcommon are
  (HOST=auto; `make HOST=` none); screen.c (-DDAW_OWN_WINDOW) opens a
  CTUI_HOST when `-w` finds no ctui-host, its frame asked for before the
  first present. ui/winframe.c lays the row out (headless, ui_test): the
  title centred, pushed right of the menus, cut before the buttons,
  none under 4 cells; three 3-cell buttons at the right; the app's name
  and the gaps the caption, the menus not. menubar.c draws it (the
  title dim without the keyboard, a dot while unsaved; close lit red,
  the others as a menu's title) and takes the buttons' presses, acting
  on a release over the one pressed.
- Checked in a headless sway with ctui-wm's vptr: the title dragged
  moved the window by the drag, the corner resized it, the close button
  lit and quit; maximize sent, but sway ignores it for floating windows.

## Session 138's small items (v0.2's leftovers)

- The window: ctui's `ctui_host_ask_close(host, 1)` makes the
  compositor's close a CTUI_CLOSE_EVENT (ev_source "terminal") instead of
  the loop's end, ctui_wl_keep() clearing the flag; ctui-daw answers it
  with daw_screen_quit (asks once when unsaved). The title (own window or
  ctui-host's) is "• NAME - ctui-daw" while unsaved, set again from the
  tick when it changes.
- A track sending to hardware (export.c's daw_export_track_hardware: its
  chain, or a group's tracks) doesn't freeze -- the call: refused, not
  warned, since frozen its devices leave the plan and the hardware would
  stop as well as the file being silent. A bounce goes ahead and says
  what's missing, as an export does.
- An armed (or In) MIDI track asks for the small quantum, as an audio
  track with an input does.
- A port past the 8 input slots: its track's label "(past 8 ports:
  unheard)", and picking it says so.
- MIDI files: an MSB (CC 0-31) with its LSB straight after, same channel
  and tick, reads as one 14-bit point (smf_write's pairs); a lone one
  stays a 7-bit lane.
- The input picker's MPE zone asks for the notes' bend range next (2, 12,
  24, 48, 96; another set by a controller or a file shown as it is), an
  undo step with the zone.
- Not small, so left (PLAN.md): RPN / NRPN lanes (an 8-bit lane number
  everywhere), a MIDI file's key changes (one key a song).

## RPN / NRPN lanes built (session 139)

The calls (session 139, made while building; the user agreed to build the
lanes and leave key changes until after v0.2):

- Put together where they come in, not where they're sent: live input
  (engine.c, a DAW_MIDI_PARAM per port and channel) and the MIDI file
  reader (smf_build.c, per track and channel) share midi.c's
  daw_midi_param_in. The number CCs (101 / 100, 99 / 98) are the state's
  alone and reach nothing; a data entry (6, 38) with one selected is a
  DAW_EV_RPN / DAW_EV_NRPN, to the instruments, the MIDI Outs and the
  take; with none (or the null one, 127 / 127) a CC as it came. Nothing
  is lost for hardware: a MIDI Out sends the number and the data entry
  again (midi.c already did).
- The value is 14 bits: an MSB alone a value whose LSB is 0, an LSB after
  it the whole value (live: two points at one tick, a jump; the reader
  takes an LSB straight after its MSB as one point).
- Out (MIDI Out, MIDI files): the number every time, then 6 and 38 --
  robust to a locate, a loop, a synth switched on late. A CC 6 / 38 / 96 /
  97 lane of its own gets the null RPN first, so it reads back (and plays)
  as itself, not as the last parameter's.
- The lane's number is 16 bits through the model (DAW_CLIP_CTL), the file
  ("rpn", "nrpn", 0-16383), the score's lanes, capture and the writer.
  Old files read the same; an older build skips "rpn" / "nrpn" lanes (a
  kind unknown).
- The roll: the menu's "CC, RPN or NRPN number..." takes `74`, `cc14 1`,
  `rpn 0`, `nrpn 1234` or `nrpn 9:82` (MSB:LSB, as synth manuals list
  them); the lane "NRPN 1234 (9:82)", RPNs 0-6 named; the value the data
  entry's MSB, ":LSB" when not 0; alt+up / down 8 MSBs, shift one.
- Left: increment / decrement stay CCs (they'd need the parameter's value
  kept); MIDI 2.0's RPN / NRPN messages (UMP type 4) aren't decoded;
  plugins get no RPN / NRPN (VST3 has no event for them; before, their
  raw CCs went through IMidiMapping, which maps none of them usefully).

## Project info: the call (2026-12-04, the user's)

A song's info (title, artist, album, genre, year, track, comment,
copyright) in project.json, a window to set it, written into exports
and read from .dawproject and FL's projects: into v0.3 beside Windows
(notes/roadmap.md "Project info"). A library over tags and an index of
samples waits until after it ("The library by tags").

## Project info built (session 143)

- model.h's DAW_INFO: nine strings on the song (NULL unset; year and
  track text as typed), daw_project_set_info (trimmed, empty unsets) for
  builders, daw_edit_name for the screen (an undo step a field).
  project.json's "info" object, only the fields set.
- File > Project info... (screen/info_view.c; its logic src/ui/projinfo.c,
  headless: UTF-8 typing and backspace, the field put in, the same again
  no step). Enter types, Enter puts in, Esc leaves, ctrl+U clears, Del
  clears the field picked. A field past 8 KB (an import's comment) is
  shown, not edited.
- Exports: io/wav.c's daw_wav_tags before the first frames (libsndfile
  writes WAV's LIST/INFO ahead of the data, FLAC's Vorbis comments); the
  URL has no tag in either. A stem's title is its track's name. The
  samples don't move (export_test reads them back).
- `ctui-daw info SONG [KEY=VALUE...]` (a project's folder to set, saved in
  place); `export --tag KEY=VALUE` over the song's for that file.
- .dawproject: metadata.xml read with ctui's XML tokenizer
  (daw_dawproject_metadata, each field cut at 4096 bytes); MetaData.xsd's
  Composer, Songwriter, Producer, Arranger, OriginalArtist have no place.
  The fuzz harness runs every even input through it too.
- FL: 194 title, 207 author (the artist), 206 genre, 197 URL; the comment
  from 198 (RTF: destinations' groups left, \par a line, \'hh
  Windows-1252, \uN with its stand-in skipped) when it has text, else 195
  (its lines kept: CR, LF, CR LF each one). A seed (info.flp) from
  flp_test's builder.

## The sample editor's overhaul: the calls (2026-12-05, the user's)

The clip view (clip_view.c, detail_view.c) made more useful for the
user's projects. The calls, all the recommended ones but the algorithms
(the user picked three):

1. **Fades: handles and a curve.** Each fade's length dragged from a
   handle on the waveform; a curve each, -1 .. +1 (0 linear: the bits of
   today's), dragged up and down inside the fade or set as a control
   (Ableton's, Bitwig's). The shape is a rational one, x / (x + k (1 - x)),
   k = (1 - c) / (1 + c): no libm (the UCRT question), one divide a frame
   inside a fade; + fuller (rises fast: about equal power at +0.4), -
   slower (exponential-like), the same sense on both ends.
2. **Crop: markers, then an optional Crop.** The whole sample shown with
   the stretch the clip plays between a start and an end handle
   (non-destructive: its offset and length; the start keeps the clip's
   place on the timeline and the end's frame, Ableton's sample start);
   a Crop command writes just that stretch to a new file beside the
   project's samples and points the clip at it, the original untouched.
3. **Stretch and transpose: offline, high quality.** Wanted: Tonal /
   Complex (the phase vocoder with transients kept), a transpose in
   semitones and cents apart from the tempo, and a formant-preserving
   shift (vocals). Re-Pitch stays as it is, realtime. Not wanted now:
   Beats (slices at the transients).
4. **It follows the whole tempo map.** A clip in a mode other than
   Re-Pitch (or transposed) is rendered offline through its own map --
   the song's tempo segments and its warp markers -- into a sample of its
   own that then plays as an unwarped clip does (gain and fades on top);
   rendered again when the clip moves on a changing tempo, its markers or
   settings change. Cached by a hash of what it depends on.

The steps:

- se1 the fades' curves (model, engine, project.json, the pictures) and
  their handles on the waveform; In curve / Out curve controls
- se2 the whole sample: a view of the file with the start / end handles,
  Start / End controls, a Crop (a new WAV of the stretch)
- se3 the offline render: the clip's mode (Re-Pitch, Tonal), transpose
  (st, cents), a render through its map on a thread of the UI's side,
  cached; Re-Pitch plays until it's ready; stream_test's rule (the same
  bits streamed or whole) for the rendered sample too
- se4 c-µdsp's stretch.c: transients kept (a phase reset at an onset,
  the frames there shorter: Complex), its known values and bench
- se5 formants: the spectral envelope (cepstrum, through fft.h's inverse)
  held while the pitch moves, a Formant knob

## se1 built (session 149): the fades' curves

- model.h: DAW_CLIP.curve_in, curve_out (-1 .. 1 held to
  DAW_CLIP_CURVE_MAX, 0.95: k from 0.026 to 39); daw_clip_fade_k,
  daw_clip_fade inline there for the engine and the pictures alike. The
  region carries k (clips.h's k_in, k_out; a frozen track's 1), gain_at a
  divide more a frame inside a fade only.
- project.json: "curve_in", "curve_out", written when not 0.
- Edits: daw_arr_touch_clip touches them; a copy, a split's or range's
  pieces carry them; a declick edge (a split, a cut, a range copy's inner
  edges) gets 0.
- clip_view.c: In curve / Out curve controls (0.05, shift 0.01; Del: 0,
  shown "lin"). The mouse: a ◆ on the waveform's top row where each fade
  ends (within a cell; in kitty 6 px), dragged for its length (free, in
  frames); a press inside a fade below or beside it drags the curve, up
  +2 over the waveform's height. A drag is one undo (the knobs' gesture
  key). Warp markers win over a handle under the same cell.
- detailpaint.c: the fades as their gain from the foot to the top edge,
  anti-aliased (pen.h, 1.5 px, a point a px), a 7x7 handle where each
  ends, the dragged one white.

## se2 built (session 150): the whole sample, start, end, Crop

- arrange: daw_arr_clip_span (the frames it plays: offset to where it
  stops, a reversed clip's the mirror's), daw_arr_clip_start (Ableton's
  sample start: the clip stays put, its last frame kept, its length
  follows and replaces what it grows over; an unwarped clip's offset to
  the frame, a warped one with markers slides them by the ticks that bring
  the frame to its start), daw_arr_clip_stop (trim_end on the tick that
  reaches the frame), daw_arr_clip_crop (the clip on a new sample: its
  offset and markers back by the first frame, its normalizing kept by
  its gain). Held to the file's first frame, or where it starts when
  that's already before it (a warped clip's silence).
- io/wav.c's daw_wav_crop: float WAV, the sample's rate and channels;
  from memory when it holds the frames, else its file read past a
  streamed head; written beside and renamed.
- The screen: Start / End controls (10 ms, shift 1 ms; Del the file's
  ends); shift+W the whole sample (braille: the played part lit, [ ] at
  its ends; kitty: detailpaint's `whole`, the rest dimmed to a third, a
  bracket at each end, the dragged one white) with its own zoom (reset
  when the mode or clip changes); shift+C Crop into samples/cropped
  ("Crop NAME-N.wav", freeze_view.c's new-file helper shared:
  daw_screen_new_file), one undo. Crop takes what's inside the file.
  Keys with shift: the computer keyboard's notes take bare letters.

## se3-se5 built (session 151): Tonal, Pitch, Formants

- c-µdsp offline/pv.c: a phase vocoder driven by where each frame is read
  (pos[j]: the caller's map), hop win / 4; identity phase locking with the
  channels locked (one rotation for all, each peak's phase from the
  loudest channel); transients (se4) as a pass over the input first: an
  onset's frames read one to one, the first's phases reset, the frames
  either side held off it (the map bends by a window there: a tone under
  a hit dips briefly); formants (se5) as the cepstral envelope (its first
  ~1.5 ms) moved against the resample that follows. elem.h: sin, cos,
  atan2 (stretch.c's, moved) and ln, exp as series: every libc's bits.
  The stretcher (stretch.c, se4's first idea) is left as it was: the
  convolver's.
- engine/tonal.c: a clip plays a render when it's Tonal and warped, or
  transposed. The render: the clip's frames from its start (its sample's
  end cut), before gain and fades; its map sampled every 64 frames
  (daw_clip_source: the tempo map, the markers); the vocoder reads the
  sample along map(t / ratio) into ratio times as many frames, the
  varispeed sinc reads that back ratio times faster. A Re-Pitch clip
  transposed is first read along its map (the sinc a grid's run at a
  time), then shifted. Window twice the stretcher's (~43 ms at 48 kHz).
- Its key: the map's points, length, channels, settings, the sample and
  its reversal -- a clip moved on a steady tempo keeps its render. The
  project keeps them (not saved); daw_tonal_sync assigns each clip its
  own before an install, hands the missing ones over, and frees one no
  clip plays once the engine's retired generation (daw_engine_retired:
  the newest song freed; songs come back in order) has passed the last
  song that played it -- never while an export or freeze runs.
- The region plays the render forwards from 0 (the clip's REVERSE taken
  off: it's reversed already), its gain, fades and the rest as before.
- The screen (tonal_jobs.c): the missing renders posted to the loader
  (the source copied on the UI's thread when it's all in memory, else
  read from the file there), kept and reinstalled when done; Re-Pitch
  plays meanwhile, the info line says "(rendering...)". The command
  line's render, export and play make them first (daw_tonal_make_all).
- clip_view.c: Mode (Re-Pitch / Tonal: Tonal warps the clip), Pitch (a
  semitone, shift a cent; +-24 st), Formants; a click flips the switches.
  project.json: "tonal", "transpose" (cents), "formants".

## In the Arrangement (session 152)

- A render's waveform: its peaks counted on the loader after the render
  (import/audio_clip.c's daw_peaks_of), given to the kept render's sample
  and freed with it. A render made without the loader (the command line,
  a screen without one) has none: the lanes draw the sample then.
- lanepaint.c: daw_lane_clip_column_at / _range_at read the render's
  frames (the clip's timeline frames from its start, forwards: REVERSE
  already in it, INVERT not) once it has peaks, else the sample's along
  the map; both tiers use them. hash_clip has the render, its peaks and
  the settings: a render arriving repaints.
- The pixels' lanes draw each fade's curve (pen.h, 1.25 px, the clip's
  ink) when it spans 3 px or more; the text tier's waveform has the
  fades' gain.
- The title: `[Tonal +7 st, formants]`, ` (rendering)` while missing.
- Then the clip view the same (detailpaint.c's daw_detail_render: the
  render's frames one to one, its raw samples from memory; the whole
  sample's view the file), and fade handles on the selected clip in the
  pixels' lanes (lanepaint.h's daw_lane_fade / _fade_at: a square for
  the length, a ring on the curve halfway, as automation's tension; the
  drag arr_keys.c's, one undo a drag). The lanes' fade out ends at the
  sample's end when that's first, as the engine's (clips.c's sounds_to).

## Still open

- (In-process vs. isolated hosting: isolated, per instance -- d6+'s
  calls, session 24.)
