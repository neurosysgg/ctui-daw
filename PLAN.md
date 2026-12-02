# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: `notes/daw.md` ("Order (sound design first)"); after v0.1,
`notes/roadmap.md`.

## Next: the MIDI update (v0.2; decided 2026-11-28)

MPE, MIDI files in and out, MIDI out to hardware, controllers and SysEx:
one update (notes/roadmap.md "The MIDI update": where the code stands, the
steps, the calls). The calls are made (m0, session 129; notes/daw.md "m0:
the calls"): controllers in the clip (d6e reversed), External Instrument
and MIDI Out as devices, clock out only, SysEx generic, MPE's curves per
note, MIDI 2.0 later on wide events, SMF type 1 per track / type 0 per
channel. The order is hardware first:

- [x] m1 the events (session 129; notes/daw.md "m1 built"). Left for later:
  the score's controllers have no producer until m2 (their chase at a locate
  is m2's too); SysEx is a kind and a score
  pool nothing fills (m5); MIDI effects pass controllers by and make id-0
  notes (MPE through them: m7); plugins still get noteId -1 and no
  controller events (m7, m8); live controllers reach the live plan only, as
  before (an ahead track's once it's live)
- m2 controllers in clips:
  - [x] the lanes' data (session 129; notes/daw.md "m2's data built"): the
    model, the file, the score's events and their chase, the clips' edits
  - [x] the roll's lanes (session 129; notes/daw.md "m2's roll built").
    Left: no copy / paste of a lane's stretch (the Arrangement's ctrl+drag
    range), no thinning; the lane's points can't be made before the clip's
    start (envelope.h clamps to 0)
  - [x] recording fills them (session 129: notes/daw.md "m2's recording
    built"). Left: poly pressure isn't recorded (MPE's, m7)
- m4 MIDI out and the clock (session 130's calls: notes/daw.md "m4: the
  calls" -- MIDI Out a MIDI effect, lined up with what's heard, the clock
  per port, an export silent with a warning):
  - [x] m4a MIDI Out (session 130; notes/daw.md "m4a built"): the device,
    the delay queue, 8 output ports, the port picker, the `make test-pw`
    loopback. Left: an armed track under reduced latency, and the
    keyboard through a MIDI Out, held back the whole latency; no program on
    the device
  - [ ] by hand, m5 too: a TD-3 pattern dump received (`ctui-daw sysex
    receive` or Edit > SysEx...) and sent back
  - [ ] by hand, m3 too: a track's input set to the TD-3's port and a
    channel (only it plays the track), two tracks armed on two channels
    of one keyboard recording at once
  - [ ] by hand: the Volca Bass, Volca Kick and TD-3 played from a clip
    (the user's). Done (2026-11-30, the user): notes out to two synths at
    once, on time and in step with each other; the TD-3's slide on held
    (overlapping) notes, as its monophonic legato. Left: a CC lane, stop's
    offs, the delay knob against the speakers; the clock
    (m4b) driving a Volca's or the TD-3's sequencer: start, a locate, the
    loop's wrap, stop; an External Instrument (m4c) on one of them, its
    audio back through the interface, the latency knob set against a drum
    track
  - [x] m4b the clock (session 131; notes/daw.md "m4b built"): 24 a
    quarter note while rolling, start / song position + continue on a
    sixteenth, a jump's stop and position, Edit > MIDI outputs... per port,
    saved with the project. Left: none while stopped, no trim of its own
  - [x] m4c External Instrument (session 131; notes/daw.md "m4c: the
    calls", "m4c built"): its MIDI out at once, the synth's audio back
    from the device's own input (shift+K), always heard, the round trip
    its latency. Left: no input meter
- [x] m3 MIDI in per track (session 132; notes/daw.md "m3: the calls",
  "m3 built"): a port and channel a MIDI track, All ins by default, the
  computer keyboard a port of its own; armed and In tracks hear it (else
  the selected one), Off records unheard; several record at once. Left:
  a ninth port across the project hears nothing (said since, session
  138); MIDI learn takes every port's
- m5 SysEx (session 132's calls: notes/daw.md "m5: the calls" -- a gap
  between messages sent, a box to receive a dump into, a lane of markers
  in clips):
  - [x] m5a the wire (session 132; notes/daw.md "m5a built"): decoded in
    across buffers and UMP packets, out a piece a cycle, the slot's other
    messages after it; fuzzed (`midi`)
  - [x] m5b the librarian (session 132; notes/daw.md "m5b built"):
    Edit > SysEx... receives a dump into a .syx, a .syx from the browser
    sent a message at a time, `ctui-daw sysex`; fuzzed (`syx`)
  - [x] m5c SysEx in clips (session 133; notes/daw.md "m5c built"): the
    roll's lane of markers, a .syx put in at the cursor, recorded, played
    to the MIDI Outs, saved
- m6 MIDI files (session 133's calls: notes/daw.md "m6: the calls" -- a
  Synth on each imported track, the browser's into the song, export in
  three places, one clip a track):
  - [x] m6a in (session 133; notes/daw.md "m6a built"): the reader (fuzzed
    `smf`), SONG, `ctui-daw import`, the browser's Enter into the song, a
    golden. RPN / NRPN lanes since (session 139; notes/daw.md "RPN / NRPN
    lanes built"). Left: a key change past the first (the song has one key:
    keys by position would be a model change) -- after v0.2 (session 139's
    call). The user does change keys; FL projects imported so far do it by
    pitching a pattern (notes transposed), not by a key, so none showed it.
    RPN / NRPN's own leftovers: increment / decrement (CC 96 / 97) stay
    CCs; MIDI 2.0's RPN / NRPN messages (UMP type 4) aren't decoded;
    plugins get none (VST3 has no such event)
  - [x] m6b out (session 134; notes/daw.md "m6b: the calls", "m6b
    built"): `ctui-daw export SONG OUT.mid`, File > Export MIDI..., a MIDI
    clip's menu; format 1, a track's channel its MIDI Out's / input's / 1,
    the clips as written, learned automation as its CC. Left: a ramp read
    back drifts a frame a step; CC 64 reads back as
    the pedal (live input's way too: the pedal lengthens recorded notes,
    so only a drawn CC 64 lane meets it)
- m7 MPE (session 134's calls: notes/daw.md "m7: the calls" -- e1-e3
  first, pitch always and pressure / timbre routed, MIDI effects carrying
  expression):
  - [x] e1-e3 (session 134; notes/daw.md "m7 e1-e3 built"): a note's
    curves in the model and the file, played by id through the MIDI
    effects, voiced by the Synth, FM, Sampler and Granular
  - [x] e4 (session 134; notes/daw.md "m7 e4 built"): the roll's Note
    pitch / pressure / timbre lanes, one note's curve (the one selected,
    else the cursor's) edited as a controller lane; the clipboard carries
    them, a deleted note's go. Left: recorded (e5), drawn on the note
  - e5 in and out (session 134's calls: notes/daw.md "m7 e5: the calls"):
    - [x] e5a (session 134; notes/daw.md "m7 e5a built"): an input's MPE
      zone, set or from the controller's RPN 6 / RPN 0, played live by
      note id, recorded into the notes' curves, thinned. Left: one zone a
      track
    - [x] e5b (session 135; notes/daw.md "m7 e5b built"): MPE out on a
      MIDI Out; MIDI files' MPE both ways; .dawproject's expressions read.
      Left: External Instrument's MPE; a file's zone always lower out
    - [x] e5c (session 135; notes/daw.md "m7 e5c built"): plugins' note
      expressions -- VST3's where listed, else MPE over the channels JUCE's
      MIDI mapping gives, asked at load. Left: the plugin's own MPE mode
      and bend range
- m8 plugins' MIDI (session 135's calls: notes/daw.md "m8: the calls"):
  - [x] m8a (session 135; notes/daw.md "m8a built"): poly pressure, SysEx
    and program changes to plugins
  - [x] m8b (session 135; notes/daw.md "m8b built"): note-effect plugins
    as MIDI effects, their notes down the chain. Left: controllers out, an
    instrument's MIDI out, track-to-track MIDI

Hardware synths are at hand for testing it (the user's), and so is the
MIDI-in-on-PipeWire-1.0 check below. The by-hand checks above stay open
until the user has the time (a few days from 2026-12-02); Windows (v0.3)
doesn't wait on them.

Beside it, v0.1.x: fixes from use, as they come.

## Next: the window's frame (v0.2; decided 2026-11-30)

g4, moved up from v0.3: ctui-daw in a Vulkan window of its own (ctui's
CTUI_HOST, not ctui-host's link), its menu bar the header bar
(notes/roadmap.md "The frame": the code, the steps, the calls left):

- [x] g4a ctui's host frame (session 137; notes/daw.md "g4 built"):
  ctui_host_frame() -- the edges ctui's, a caption callback the app's
  (ctui a17e489, vendor/ctui bumped)
- [x] g4b ctui-daw in a window of its own (session 137): vk/ and wl/
  linked where their dependencies are (`make HOST=` leaves them out); `-w`
  takes ctui-host when there is one, else its own
- [x] g4c the frame (session 137): the menu bar the header bar; the
  compositor's close asks as quit does, the title follows the project
  (session 138; ctui's ctui_host_ask_close()); by hand on the user's
  compositor (2026-12-02: minimize, maximize and close from the frame's
  buttons). Left: ctui-host's window (over the link) still ends on its
  close unasked
- [x] g4d a frame of our own look (the user, 2026-12-02: "the normal" frame
  for the WM, wanted "slightly cooler" -- in the app's style, showing
  something of the DAW's). Built (session 140): the title the transport's
  state, bar.beat, tempo, name (the name alone when narrow; the transport
  row's copy gone when framed), the load meter (the look's LEDs, else
  bars), the buttons the look's chips; `-w` our own window first now
  (`--ctui-host` the link's); kitty's colours and fallback glyphs in it,
  no tempo in the title; a line under the bar, the buttons at the left.
  Seen live by the user (2026-12-02); ctui 872a5e9 (ctui_host_set_glyph_fn)
- [ ] "The engine is busy" every tick for minutes in one run (ctui.log,
  seen 2026-12-02; HISTORY.md "Session 140"): the command ring full, the
  latency check likely retrying. Why the engine stopped draining it: not
  known -- next time, what was playing / open and whether sound stopped

## Then: Windows (v0.3; decided 2026-11-30)

Windowed only, clang (llvm-mingw from Linux, the suites under wine), WASAPI
and ASIO, WinMM MIDI, Windows VST3s natively in a helper each; the last
step a build on the user's Windows VM (notes/roadmap.md "Windows": the
code, the calls, w0-w5):

- [ ] w0 measure: the headless library and suites cross-built, run under
  wine (what doesn't build; which goldens move: libm)
- [ ] w1 the platform layer (threads, time, spawn / pipes / shared
  memory, dlopen, folders, UTF-8 paths; the bits as w0 says)
- [ ] w2 the window (ctui's CTUI_HOST on Win32 + Vulkan; g4's frame)
- [ ] w3 audio and MIDI (WASAPI, ASIO; WinMM)
- [ ] w4 plugins (the helper on Windows, the scan, the editors)
- [ ] w5 the build, and the user's VM by hand

## v0.1.0-beta: out (2026-11-28)

Tagged `v0.1.0-beta`, the repo public, released with `make dist`'s tarball
(HISTORY.md "Session 127"). The feature freeze ends with it.
~/.cache/ctui-daw/beta-corpus stays (sweep.sh: save twice, render; its 21
projects hash the same on Arch, Ubuntu 24.04, Debian 13 and Fedora 44). Not
read line by line in the beta's audit: flp/, khs/, dawproject/, sfz/, zip.c
(fuzzed), src/vst3/, most devices. musl not tried.

Open from the beta:
- [ ] ctui-wm public too (decided 2026-11-27, its own session: ctui-wm's
  PLAN.md "ctui-wm goes public"): the docs' `-w`, ctui-term pane and shared
  config name it; the README credits it and the docs link it.
- [ ] By hand: real plugins under wine through tools/plugin_null.py --wine;
  hardware -- MIDI in on PipeWire 1.0 (not played yet), rtkit's message seen.
- [ ] Serum 2's editor stops opening: NOT reproduced. 24 opens headless, closed
  every way, two instances, run loop counted: nothing. Fixed what that found
  (window destroyed from outside unnoticed; replies not read before "stuck";
  failed close losing the shown flag; a second show now raises; the reason on the
  line and in ctui.log, shift+C offered).
  Seen 2026-11-01: the line says "editor open (e closes it)", no window,
  audio fine. So the helper's open succeeded and the window goes missing past
  it. Suspect, unconfirmed: the river WM puts a new window on the output
  under the POINTER (rwm_window.c, first_manage), not the focused one's; pointer
  on HDMI-A-1 with something fullscreen there = behind it or just on the other
  screen. But nothing was fullscreen when it happened.
  Rerun checking the window itself (X map state, its picture, grim on the
  compositor; audio blocks running, private river + its WM, pixman): 83 of
  83 shown, every close gone; then over a big focused window on two outputs:
  83 of 83. Not tried: the GPU's Xwayland, an authorized Serum, a real project,
  hours of session, the pointer on the other output. Next time: what the line
  says, whether shift+C brings it back without a restart, `xprop -name
  "Serum 2 - TRACK"` at that moment (does X have the window at all), and
  CTUI_DAW_VST3_LOG=FILE keeps the plugin's own output. Serum 2's garbled
  editor titles (session 97): not reproduced either, a screenshot needed.
- Not yet: an unknown device id refuses the project, cleanly, nothing lost.
  It takes a rename of ours: an alias then, or a version bump.
- Not a bug: a plugin's editor moves and its presets reach undo (param_view.c's
  EV_PERFORM, EV_RESTART), so quit asks. What changes only its state, reporting
  nothing, isn't seen; and the autosave's state is the last taken.
- Daily use's leftovers: FL's tension types and .dawproject's holds onto
  ours at import; a track preset dropped onto a track header;
  context-dependent menus (a
  major feature).
- Rough edges (the README says them): the master's devices aren't on the
  screen.
- The device view (notes/daw-gui.md): g1-g2 done (sessions 120-125); g3 a
  device in a window of its own (EQ, analyzers: how is open, the note) --
  the roadmap's v0.3; g4 the frame moved to v0.2 (above).
- From the pre-beta review (notes/REVIEW.md): three deferred (the UI's
  blocking send, Xvfb's access, a streamed mp3's whole-file read) and the
  wine helper's orphan when a plugin hangs (no death signal under wine).
  Lint's 57 stay, each with its reason.

## After v0.1: the roadmap

notes/roadmap.md: the order proposed (a draft past the MIDI update), the
MIDI update's study, the inbox for new ideas. The sections below are its
sources.

## Later: a stack of squashes' dirt (session 126; notes/dirt.md; not v0.2, the user's call 2026-12-02)

- daw.multiband's floor gating its makeup too (a band under it at unity, not
  +out): a band with nothing loud in it now gains its out gain every stage
  (+10.3 dB in 3-Band Squash), from any seed -- f32 rounding, aliases, a
  sample's noise. Before and after with `make dirt` (e4, e5); the goldens with
  squashes in them say what moved.
- A better saw and square at the top octaves (minBLEP or a mipmapped
  wavetable, c-µdsp's): PolyBLEP is -31 dB off-harmonic at C6.
- dirt reading a stem (a WAV in), for the measurement on real material.

## Found by the outside meter (session 107; notes/daw-compare.md)

- **The live xrun count misses late cycles.** `pw.c` counts `clock.xrun` only;
  on the dummy driver a node missing its deadline never moves it: 270 of 1079
  overloaded runs late by pw-profiler, 0 reported. Not checked on ALSA. A fix
  reads the skip from the position, or the node's own error count.
- Convolvers: spikes limit them, not load (64 at q128, ~50 % of a core, p99 ~2000
  of 2667 us); try staggering each instance's long stage (k6 spreads its MACs; partition 0
  and the transforms at the period's boundary stay in step across instances). Session 108
  again against the real kHs Convolver: ours 29 at q64, 128 at q256, the
  real one >= 64 at both (its p99 flat, ~40-60 us), the same CPU for both.
- **The wine bridge: a whole Windows process per instance** (after v0.1, the
  user's call: measure in detail first, then decide). Each real plugin's own
  vst3host.exe, ~200 MB (RSS: shared pages counted again in each?), which capped
  the round at 64 helpers (Ozone 11: 32); live, the Limiter cost ~0.73 % of a
  core each against 0.19 % of DSP, while the bridge's crossing itself costs
  nothing measurable (Test Gain, 64 instances: wine 4.8 %, native 4.9 %). First
  measure: one idle helper's CPU and wake-ups, PSS vs RSS per helper, the gap
  across quanta. Then, if it's per-process cost: several instances in one helper
  (yabridge's plugin groups), one wake per cycle, a helper per worker thread; a
  fragile plugin kept in its own.
- **Ours stopped at ~250-350 % CPU of 1600** in session 108's headroom round
  (N independent tracks, one device each, hard realtime -- ahead 0; every
  failure's busy p99 at the budget) -- but plugin_cost.py / pw_meter.py run
  `--threads 4` by default, so that was the round's setup. Rerun at q128
  (ours, 4 / 8 = the default, a physical core each / 16 threads): the Limiter
  2048 / 3968 / 4864, the Distortion 352 / 768 / 1024 -- near linear to the
  cores, SMT +25-33 %; 1270 % of a core at 16. Left (decided: analysis
  only, then decide on the release): the plan as generated and the threads
  traced over a cycle, if a real project's tail ever shows it.
- The Saturator's Kilohearts mode: 0.65 % of a core each, no gain from vectors.

## The FL importer: finished for now (decided, session 98)

The test projects are hand-tuned from here: no more import work, and
never `tools/fl_convert.py --force` over ~/Music/ctui-daw (it would
overwrite that tuning). The FL items below stay as a record, parked;
what the replaced plugins left: notes/vst-replace.md "Next".

## Parked: frozen tracks (decided after session 93; session 94 built the first part)

The imported projects' frozen (consolidated) tracks rebuilt from
scratch. Session 94: FL's Patcher a rack of ours (flp_patcher.c), Ozone
11's Equalizer alone ours, `import --live` (flp_live.c: consolidated
parts from their MIDI, their automation and their inserts' effects
back), `tools/frozen_census.py` (the placeholders on their way). Left
(notes/render-tests.md "Frozen tracks
rebuilt"): SerumFX ours since (daw.serumfx, flp_serumfx.c: 34 of the
corpus' 36 states; open: the filter's saturated wet path, other filter
types / modules, Formant-I beyond the corpus' setting); Native
Instruments under wine -- Kontakt 8, Phasis, Flair; deferred, Native
Access's login done by hand --; then LuxeVerb, LFOTool's other modes, Effector, Ozone's
Clarity / Rebalance / Stabilizer. Open in flp_patcher.c: a plugin
feeding two or fed by two (a test project's Frequency Splitter into Fruity
Sends) leaves the whole Patcher a placeholder; the control surface's
knobs and their automation aren't read.

## Open

From the sessions' states (what each built: HISTORY.md, by session):

- The offline render's threads (session 112): the freeze still renders in
  25 ms slices on the tick (freeze_view.c: the export's thread is the move
  to make); an offline render's speedup is capped by its longest chain (a
  test project: 2.14x, a synth's Serum 2 -> ... -> Serum 2 FX) -- the way
  past it, blocks pipelined through a chain offline, is notes/daw-threads.md
  "o" (o0 on paper first, nothing built); `"threads"` above the core count
  is slower (the SMT siblings: blocks over the deadline in dawbench at 16).
- Perf (sessions 103, 110; notes/daw-perf.md): a cache of warped clips'
  frames measured and not built (up to 920 MB a project, one pass plays a
  region once); sped-up clips still read a point a tap (their scale isn't a
  power of two); the FDN's whole-frame reads barely show on the corpus; the
  Vocoder's per-frame dot product stays a sum in band order (any other order
  moves the bits); the 5-band crossover's step isn't inlined (`wave_n`, 15 %
  of Multipass). The engine alone runs 32 frames at 4 threads but for block
  0 (cause open: not page faults). Plugins' helpers: their SCHED_FIFO needs
  rtprio, a limits entry; not through rtkit. Later (session 50): FM feedback
  across voices (an operator of every voice in one c-µdsp call); the VST3
  scan at a render's start. What's left of s7: notes/self-improving.md
  "s7, next session".
- Moves, chasing, search (session 103): returns don't move (sends go by
  their order); a device moves along its own chain only, not to another
  track or a rack's chain; notes aren't chased after a count-in or over a
  loop's wrap; the search covers files, not folders, the Plugins or Library
  places, nor a linked folder; browser auto-preview and favourites.
- Clips' looks and the roll's rubber band (session 102): only the clip at
  the cursor is renamed or coloured, not a time selection's; a folded
  group's lines, the overviews and take lanes' tints stay the track's
  colour; a name has no key of its own (the menu); the Arrangement's rubber
  band is ctrl+drag's time selection, there's no set of clips picked apart.
- Autosave (session 102): a plugin's state is the last one it gave (what
  changed only in its editor isn't in an autosave, nor counts as a change:
  asking would wait, up to 10 s, on the UI's thread); two sessions of one
  project, or two unsaved ones, share a file; only one `.old.json` kept.
- Audio clips' effects (session 101): the sampler could stream backwards the
  same way (daw_stream_claim_back) instead of its head alone; a clip running
  past its sample's end shows the frames before its stretch when reversed;
  nothing marks a reversed clip on the Arrangement but its waveform; no
  import maps onto them (FL's reversed clips).
- The sampler's effects and the granular (session 100): a long streamed
  sample reverses and normalizes over its head alone (SFZ / folder regions;
  one file is whole up to ~3 min); no waveform on the sampler's own panel;
  the granular's picture shows the knob's position, not modulated or live
  grains, and isn't draggable; no drawn LFOs, unison or glide on the
  granular; a key's zone map or a loop range inside its sample; no FL /
  .dawproject mapping onto it.
- The lanes in pixels (session 99; notes/daw-pixels.md): a shape's one cycle
  only (no repeats per grid); `s` in a stretch's menu is shared with Insert
  silence; a segment cut by a stretch keeps its curve but not its shape; a
  point stops at its neighbour; the ruler's marks are cells; a clip's title
  has no room in a 1-row lane; samples are joined by a line, not a sinc; a
  hover shape for a header's edge; the detail view has no playhead.
- The monitors (session 98): a full-size view of a picture (a panel is at
  most 12 rows high: the devices' line dragged is all there is); hover
  readouts on the spectrum (a frequency, a note); `render` printing a
  Loudness Meter's figures; a chord or key name is read from a ~0.7 s
  window, so it lags a fast change.
- The library (session 97): presets aren't self-contained (samples,
  placeholders' states stay where they were); the scan and a big clip's
  import on the UI thread; a macro's name not editable; overlapping runs
  thinned further if the list proves long.
- Growls live (session 96; parked with the FL import): NI's Phasis / Flair /
  Dirt played in the bridge (a long render: NI's demo mode?), then measured
  to be made ours; a test project's bar-17 buildup curve (FL's render rises
  inside the chain, ours flat: a bass high-pass's frequency lands on a band
  pass going the wrong way; the modwheel track vs its frozen copy); the
  growls' rhythm (envelope correlation 0.0-0.6).
- The screen in the look (session 95): the screens case `audio` failed its
  quiet wait 2 of 40 runs after it against 0 of 45 before -- not
  significant; if it shows again, record its output's timing
  (CTUI_PTY_RECORD) round the conversion's step. A test project's bass top
  end over bars 33-40 above FL's v25 bass stem by more than after bar 46 --
  compare with a stem from the project as it is now before chasing it.
- Playing ahead (session 93; notes/daw-threads.md "a"): a4b -- tracks back
  ahead at a stop (the ahead side parks, the live side drains the window and
  runs it inline, any move safe there); until then a track played once stays
  live for the session. Then a5 (the ahead plan on a pool: the heaviest
  projects on one ahead thread may not keep up), a6 (the other test projects
  live at 64 and 32, Serum-heavy ones).
- FL checked, the Duck (session 91): a project whose kick is only
  consolidated audio under a name without "kick" gets no Duck (the rack
  stays); the Duck's key is post-mixer (a muted kick bus ducks nothing);
  channels' volume automation doesn't reach an audio clip channel's
  "(notes)" track.
- Projects (session 90): the Projects view's deep view (a project's samples,
  chains, plugins -- placeholders, what's missing -- without opening it); a
  sample search across the browser's places for an FL path that doesn't
  re-root; the list read on the UI thread (87 ms for 23: a cache by mtime if
  it grows); packing on one thread (~35 MB/s; members are independent, so
  threads would scale); a package isn't re-packed on save (its row says
  "older").
- The slow loads (u1, sessions 58-60): a save still waits for the states (the
  slowest's time, 10 s at most for all); a folder's load (instrument or kit)
  still on the UI thread (a kit's drum rack is shaped by its names); a lossy
  clip's length is the decoder's guess until read (the clip keeps it); a file
  that won't read leaves its silent placeholder (the reason shown); a save,
  export or freeze waits for the loads in flight.
- The threads (p3-p5, sessions 56-58): live MIDI in (the driver's events)
  still cuts the cycle at each, the metronome's clicks and the loop's end too
  (rare); the helpers aren't realtime (rtkit's defaults allow 15 processes /
  25 threads a user); a thread waits for its parked tasks oldest first; a
  block's deadline counts from its finish, not its hand-off; Surge / Serum
  not measured; the screen doesn't show the thread count
  (`DAW_ENGINE_STATE.threads` carries it); a `.dawproject` / `.utrk` opened
  as such has no folder, so no hint; the estimate on the pool reads about
  twice one thread's (why the step down is a try, not a reading); 16 threads
  (SMT siblings) not tried live; `make format` under clang-format 23
  reformats ~50 untouched files (the tree's format is older's).
- Modulation (sessions 44-49): a modulated MIDI effect's knob is a block
  late; no live dot on the synth matrix's knobs; a tempo point off a bar
  line restarts its bars (the tempo map's rule, the tempo lane's too).
- Left from d9's calls (session 36): a session view, an editing round 3
  (MIDI CC lanes / clip envelopes: the MIDI update).

From the steps' leftovers:

- FL Studio import (fl1's and fl2's leftovers; notes/flp.md "Steps"):
  FL's fader / knob curves guessed (a test project from the VM pins
  them), the mixer's own EQ's curves (session 83: guessed), stereo
  separation, polarity / swap, a
  second route that isn't a send, a return sending to an earlier one,
  MIDI Out channels' notes not reaching a slot's plugin; automation
  (fl3's leftovers): FL's tension formula guessed (a power bend), the
  shape on the segment ending at its point assumed, smooth taken as a
  cosine, stairs / pulse / wave drawn straight, FL's index of a VST3's
  parameter taken as the plugin's (all for the VM), the master's
  automation (no lanes on the master: the Utility can't carry it
  without them), the main pitch, the channel's
  envelopes / arp / pitch / mod X Y, a plugin's values in a pattern
  (their units); FL's own effects (fl4a's leftovers): the scales read
  off defaults (the limiter's 1000 = 1.0, its times / 100 ms; Delay 2's
  192 a beat, its feedback cut; Reeverb 2's size and predelay; EQ 2's
  widths -> Q and slopes; the soft clipper) for the VM, the limiter's
  ratio / knee / saturation and its sidechain set not decoded,
  Reeverb 2's and Delay 2's dry / wet levels automated (FL's indices of
  them not known; a Utility in each chain would carry them, as a slot's
  do since v1), the Stereo Enhancer's separation (onto the Utility's
  width once its scale is known), Effector / Waveshaper / Maximus / Chorus / Phaser /
  Fast Dist placeholders, and
  FPC / Slicex, the channel's arp / swing / envelopes (fl4); slides and
  per-note pan / fine pitch / mod X Y left out; an audio clip's pitch
  and reverse left out, the stretch modes that keep pitch played
  re-pitched (which modes keep it: one knob in the VM), an older file's
  integer stretch time not read; samples looked for only in the zip and
  beside the .flp (not sample packs elsewhere); the import on the loader's
  thread but whole (no progress).

- Freeze (d9e's leftovers): the file is in frames from the song's start
  -- a tempo change afterwards leaves it where it was (not refrozen,
  not refused), silence before the first clip is in it too; the whole
  song always (a range with bounce's, later); a group isn't offered (its
  tracks are); the browser refuses every load while a frozen track is
  selected (one making a new track too); the auto tail's quiet is fixed
  (-100 dBFS for 100 ms); frozen files never pruned (an unfreeze keeps
  its file for the undo; unsaved ones pile up in
  $XDG_DATA_HOME/ctui-daw/frozen); its panels show ○ as bypassed ones do.
- Flatten / bounce (d9f's leftovers): the whole song (a range: the
  refinements round); a bounce copies volume and pan only (its sends,
  its mute / solo, its lanes not); a flattened track's device lanes stay
  (their devices gone: dropped at the next save); a piece's end is the
  peaks' 64-frame step (rounded up to a tick); audio before a run's
  first clip (a pre-delay, a sound with no notes) isn't kept; no
  "Bounce Track in Place" (Live 12.2's) or "Paste Bounced Audio".

- Latency changing (d9c's leftovers): an export doesn't build its plan
  again (a lookahead automated or a plugin's restart mid-render stays
  misaligned from there); a rebuild after a move is a jump in time (a
  grown delay silent for the part it didn't hold); a rack's panel shows
  no latency (its longest chain's); the Mixer's figures are the plan's
  (a tick behind the device's own); the live-played MIDI track that's
  only selected (auto-arm) isn't "monitored" for the option (an armed
  one is); a restart's block waits in the helper (late: the bridge's
  deadline); kIoChanged still not acted on, the tail read again but not
  used yet (d9d).

- Tempo automation (session 32's leftovers): ramps linear in BPM only
  (no curves); not recorded (the transport's moves while recording
  write nothing: "drawn only for now", decided); a ramp ends at the
  next point, a meter change too (an import's or the lane's made inside
  one ramps on, one set from the ruler on a later bar of a ramp too);
  the lane's height fixed (three rows), its range the points' (no zoom
  of its own), no keys of its own (the mouse and the menus), no
  selection of several points, no copy / paste; a drag installs the
  song again each move; a warped clip under a ramp gets a region a
  step (4096 at most a ramp).
- Round 2 (refinements): the transport's tempo is the playhead's
  point's; a meter changed before a later change leaves that one
  where it was (a short bar before it); an unwarped audio clip keeps
  its length in ticks at a new tempo (its sound at its own speed: cut
  or silence after); a tempo drag installs the song again each column;
  no tap tempo. The grid: not an undo step; bars aren't tripled; the
  lanes draw its lines only two columns apart and more. The key:
  project-wide (Ableton 12 has a clip's too), no fold to the scale, notes
  played (step input, recording) aren't moved into it. The mouse: no
  drag on an empty lane making a clip, a take lane has no menu; draw mode draws at the
  keyboard's velocity.

- FM (d8's leftovers so far): the operators' tables read in scalar code
  (~4 % of a core at 16 voices; vector lanes across voices would cut
  it); a table's level from the unmodulated pitch (deep FM still folds
  some back, as Operator's does); the pitch envelope and the matrix at
  the control rate (32 frames); Operator's other filter types (ladder,
  morph, the 24 dB ones) not there; the LFO's own envelope (fade-in)
  not there; factory presets only FM's. The view (d8d): an envelope's
  time dragged in steps of a column on its log scale (~1.5x a column
  at 200 cells; the keys and the knobs finer); the loop modes not drawn
  (named); the user wave amplitudes alone (a triangle made the user
  wave loses its phases); the times drawn as the knobs say, not scaled
  by Voice's time.

- `.dawproject` warps (d7c's leftovers): played Re-Pitch whatever the
  source's algorithm (reported); warps in beats of content still placed
  at their first; a source's stretch past 8x or a BPM outside 20 ..
  999 played unwarped; no export of our own `.dawproject`.
- Warp markers (d7b's leftovers): no snapping to transients (16ths or
  free); no "warp from here" helpers (Ableton's straight / auto-warp);
  the markers drawn only in the clip view, not on the Arrangement's
  clip; a marker can't be moved past a neighbour (held a tick inside).
- Warping (d7a's leftovers): Re-Pitch only (Beats / Tones / Complex not
  wanted now); past 8x a warped
  stretch is silent, past 4x the kernel stays 4x wide; a split of a
  warped clip drops its position's fraction (under a frame); the BPM is
  guessed from the length alone (no beat detection); the vsinc's
  weights computed in plain C (~1.4 % of a core a warped clip).

- Live controllers to plugins (d6e's leftovers): they go only to the
  MIDI track's instruments (as the built-ins' do), on channel 1's
  mappings, never from clips (clips hold notes; CC lanes would be
  automation); sustain stays the DAW's (held notes), not sent.

- The plugins' editors (d6d's leftovers): no Wayland view yet (a
  plugin offering `WaylandSurfaceID` would be asked first: none here
  does), no editor inside the terminal (a hidden X server's pixels in
  kitty: weighed, left); a window's edges don't resize it (fixed hints,
  for the WMs to float it; a plugin's own zoom does); under sway a shown
  window doesn't follow a plugin's resize (a river WM does); the ⧉
  shows on a plugin without an editor too (asked only when pressed);
  kIoChanged restarts aren't acted on (kLatencyChanged is: d9c); a knob drag faked in a headless run didn't
  take in Dexed (its click did) -- to see live.

- Placeholders played (d6c4's leftovers): CLAP / VST2 / AU stay
  placeholders (only VST3 is hosted); a `.dawproject`'s plugin
  parameters' automation isn't imported (d3e never took it); no
  `.dawproject` export, so no `.vstpreset` written yet
  (`daw_vstpreset_make` is there for it); an imported `.vstpreset`
  stays in the project's plugins/ once its plugin's played (only
  `.vst3state` files are pruned).
- A plugin's state (d6c3's leftovers): a crashed plugin restarts from
  the state it last gave (taken at a save, a preset, an export, a
  removal -- what changed only inside it since is lost: d6d's editor
  makes that matter); a preset of a plugin not installed is refused; a
  save waits for the states (asked side by side since u1e: the slowest's
  time).
- A plugin's panel (d6c2's leftovers): picking knobs isn't an undo
  step; the list has no drag on a value (← → and
  typing on the panel's knob only), no reordering of the picked knobs,
  no "touch a control in the editor to pick it" (d6d); automation
  lanes' values and the knob menu's texts are still the type's, not the
  plugin's words; a slow controller's text comes a tick or more
  late (u1e: waited for 2 ms, the last one shown meanwhile); a dead,
  unloaded or hung plugin's text falls back to the bare value.
- Plugins in the DAW (d6c1's leftovers): a
  project naming a plugin the cache doesn't know yet loads it as a
  placeholder (until the next open after the scan); types
  of a bundle that changed keep their old parameters until the next
  run; the Plugins place shows no failures (`ctui-daw plugins` does).
- The bridge (d6b's leftovers): each block a round trip (~15-20 us for
  a cheap one, measured by --try), overlapped across tracks since p4
  but not within a chain; the controller isn't told the changes the
  processor gets (VST3 wants the host to keep it in step: d6d, with the
  editor's edits coming back); outputParameterChanges and output events
  dropped; the helper's process thread asks SCHED_FIFO 70 and goes on
  without it; buses past DAW_MAX_BUSES or channels past 8 refuse the
  plugin; a mono bus gets the mean of the stereo one; no
  setBusArrangements renegotiation once it plays; IComponentHandler's
  restartComponent acted on for parameter values and latency only;
  process context without
  the cycle, chords or the system time.
- VST3 (d6a's leftovers): bundles scanned one after another (LSP's 198
  classes ~17 s the first time, 0.2 s from the cache); the cache holds
  the bundles of the last scan only; a scan doesn't ask a class's
  latency or tail (setupProcessing comes with hosting, d6b); no
  IPlugInterfaceSupport, IComponentHandler2 / 3 or IUnitHandler on the
  host's side yet; Windows bundles (yabridge) out of scope.

- Export (d5d's leftovers): no MP3 / Opus / AAC (rust-bridge.md's
  encoders, later); stems are every track or none (no picking); the
  range is the song or the loop brace (no selection of its own);
  normalizing renders twice; a resampled export's ends are the sinc's
  (its length ceil(n * up / down), the last outputs reading silence
  past the input); loudness is integrated R128, no true peak (a sample
  peak caps it); the master's own stem is the master file; the dialog
  doesn't remember its choices across runs of the program.

- Automation (d5c's leftovers): lanes evaluated once a process (the
  driver's block, smoothed by the parameter's glide) -- not sample by
  sample; the master has no lanes; a lane's line is drawn in the
  track's own lane (Ableton's automation mode) -- no lanes of their own
  under the track; recording is touch only (no latch or write modes; a
  stretch ends after a 400 ms pause), written at the UI's rate (a frame,
  ~16 ms) at the playhead as the screen last saw it; a `.dawproject`'s
  device-parameter automation and clip envelopes aren't read (only a
  mixer's volume, pan and sends); a device deleted keeps its lane until
  the project is saved
  (dropped then; an undone delete finds it again); no clip envelopes;
  no copy / paste of points, no selection of several; a rack chain's
  volume / pan can't be automated; the line has the lane's dots (8 per
  two rows) for its height.

- Delay compensation (d9b's leftovers): a device's latency is read when
  its song is built -- a lookahead switched or a plugin's latency
  changing live isn't followed until the next song (d9c), and a kept
  instance keeps its first figure; nothing shows the latency yet (d9c);
  a monitored input is always compensated (d9c's option); notes aren't
  shifted (an instrument after a latent device hears them early: none
  of ours sits there); the count-in's clicks aren't delayed (its last
  bar the latency early against the music); lanes are read once a block
  as before (at their target's input latency: a rack's macro lanes not
  shifted, a send's by its track's fader); the meters show each track
  as late as it is (not aligned to the master); a stem earlier than the
  master runs its delay every block, exported or not; delays past 2^20
  frames are cut there.
- The live mixer (d9a's leftovers): an undo or redo of a mute, a solo
  or a fader builds a song (its gains jump, no glide: the new plan
  starts where the model is); a muted track, chain or one outside the
  selector costs its devices' CPU (decided), and a muted
  sampler streams on; the selector fades whole chains in and out
  (Ableton's fade ranges between zones aren't there), an instrument
  rack's out-of-zone chain still gets its notes; the master has no
  mute.
- The Mixer (d5a's leftovers): the fader's travel is linear in dB
  (-60..+6: 0 dB sits high, no Ableton taper); no dB scale beside the
  meters; the master's strip is reached by keys past the last track
  (it isn't a track: no devices shown for it); a group's strip doesn't
  show its tracks as nested beyond the fold; no input / output routing
  on the strips.
- Returns and sends (d5b's leftovers): a return's sends reach only the
  returns after it (Ableton allows any,
  off by default); a return into a group is reached only from inside it,
  and returns can't key a sidechain (built after every send); Pre / Post is per return, not per send (a
  .dawproject's mix reported); the Mixer's strips show as many sends as
  fit (no scrolling through them); the rack's returns can't be renamed
  or reordered, nor a project return reordered; macros can map into a
  rack's returns but a preset's paths into them are untested by a
  golden.

- Recording (d4b's leftovers): a full ring (the disk 5.5 s behind)
  drops frames, counted and reported, but the take's frames after it
  slip (no gap written); a take ends after 1024 passes or locates (the
  marks' room); a WAV past 4 GB (~3 h of stereo at 48k) isn't handled
  (no RF64 / W64 yet); the latency is the first slot's (a stereo pair
  across two sources would differ) and taken at the take's start;
  `latency` runs at 48 kHz only and listens on one channel; the take's
  waveform is counted again once it's done (a pass through the file)
  and its live drawing on the lanes is a red bar, no waveform; the
  count-in uses the tempo at the playhead (a change inside it isn't
  followed); undoing a take leaves its files (as Ableton); no record
  the passes over a loop are clips, the older ones cut where the newer
  lie (take lanes: d4d).
- Take lanes (d4d's leftovers): a lane is as tall as a track's lane (no
  smaller take rows); no renaming, reordering or soloing a take to hear
  it alone (Ableton's audition); comping copies, so a take's later edit
  doesn't reach the comp; a take over clips keeps them on a lane only
  while the track has none (after that its clips are comps); the comp's
  source isn't kept, only shown by comparing the audio's place (MIDI:
  the notes); the main lane's clips carry no take colour; a MIDI loop's
  passes become lanes beside the overdub (Ableton's overdub switch
  isn't there: both kept); take lanes come in from no .dawproject.
- MIDI recording (d4c's leftovers): the pedal isn't recorded (it's held
  into the notes' lengths); MIDI in's own filter makes its notes up to
  a cycle late, not compensated (the keyboard's are on time); a take
  over no clip with nothing played makes none (Ableton makes an empty one);
  a take's notes are drawn once it's done (the lanes show it red
  meanwhile); notes before the take's first pass (played in the
  count-in) are dropped; a tempo change while recording ends and
  strikes again the notes held; 65536 ons and offs a take (past it
  counted, reported); step input has no rest key or step back (Ableton's
  arrows: here they move the cursor without deleting) and steps a grid
  step whatever the note's length was held.
- Inputs (d4a's leftovers): the node always has 16 input ports (unused
  ones unlinked; a patchbay shows them); MIDI in is still a filter of
  its own (its events a cycle late when the graph runs it after the
  main node); a graph held at a rate other than the project's plays at
  the wrong speed (DSP ports carry the graph's rate; the stream's
  adapter resampled); an imported or older project's
  audio tracks have no input until one is picked; the input meter is
  peaks only (no RMS) and a muted track has none; no input gain or
  phase invert; the sources' list refreshes once a second.

- `.dawproject` (d3e's leftovers): no export (decided: import
  only); device-parameter automation, per-note expressions, clip
  transpose / formant and a stretch that isn't 1:1 are reported, not
  played (d5, d6+); tempo ramps are stepped; a looped audio clip plays
  once; the session view (scenes, clip slots) is dropped; a deflated
  audio member is inflated whole in memory (the ones seen are stored);
  a project opened from the browser
  keeps the one it replaced in memory until the screen ends (the
  realtime side may still hold a plan of it). DawVert's faults
  (flp2bitwig's to fix): the tempo written 120 (the riddim's is 135),
  the signature over 0, a negative playStart, the note tracks all routed
  to the master; an older FL file crashes it on a 24-byte note.

- Audio clips (d3d's leftovers): the
  waveform is counted again at every load (a pass through the file: no
  peaks file beside it, Ableton's .asd); a clip whose sample is missing
  on load is left out (a warning) and so lost on the next save; a
  locate while playing into a clip past its head waits for the reader
  (a few ms of silence, counted as underruns); fades are linear and
  only set in the clip's view (no handles on the clip in the
  Arrangement); no warping, transposing, reversing or looping a clip
  (d6+); an audio file dropped elsewhere than on an audio track still
  loads a sampler (Ableton makes an audio track for it); the cache
  isn't cleaned (old copies stay in ~/.cache/ctui-daw/resampled).
- Macros and learn (d2g's leftovers): 8 macros (16 later); their names
  are fixed ("Macro 1"), not renameable; a rack always shows its nine
  knobs (Ableton folds them away); no "map mode" overview listing a
  rack's mappings (only the tags and `r` per knob); the chain mixers'
  volume / pan can't be mapped (they aren't parameters); a learned controller isn't shown while
  it moves (no "last touched"); no takeover modes (a controller's
  jump on its first move: Ableton's pickup / value scaling).
- Presets: utrk.voice's sample isn't saved in a preset (a project
  copies it); no preset browser of their own (names, types, tags: the file browser
  lists them); a preset loaded onto a device replaces it (a new
  instance: its tail is cut); FL's .fst and VST's .vstpreset aren't
  read.

- The effects (d2f's leftovers): no meters on the screen (a compressor's
  reduction, a limiter's: `daw_dynamics_reduction` reads the instance,
  the engine would have to publish it through its atomics); no EQ curve
  drawn; EQ Eight is stereo only (no L / R, M / S), no adaptive Q, a band
  switched on or off steps; the compressor's ratio top shows "100.00"
  for infinity, no auto makeup or release, no expander; changing a
  lookahead clears its delay (a click), and the plan's compensation
  follows it only at the next song built (d9c); the delay has no modulation, freeze or fade / jump modes,
  its filter jumps; the saturator doesn't oversample (a hard drive
  aliases); the reverb has no early reflections, freeze or plate (the
  user's "later"), costs 73 ns a frame, and its size steps a period at
  a time.
- Sidechains: only tracks are sources (not a rack's chains), stereo
  buses only, outputs past the main one written and dropped (no
  multi-out routing); a loop is a build error (the screen skips such a
  source; a project file holding one loads, but the screen won't start
  on it).
- The screen's editing: effects, and an instrument on a track without
  one (the synth, the racks); no racks' chains added, no devices moved;
  the help scrolls below ~60 rows (two columns).
- The Arrangement (d3b's leftovers): one clip selected at a time (the one
  under the cursor; a time selection takes a range); no ungrouping; the song's end isn't marked on the ruler, the length
  only grows (deleting the last clip leaves it); a clip dragged moves at
  the column's resolution (zoom in for finer), a press on a narrow clip
  can't trim its start; the follow and the folds aren't undo steps (the
  folds are saved; the loop is both since session 49); no scrollbars (the wheel,
  the arrows); the lanes are drawn whole each frame (a few thousand
  cells, no kitty images yet).
- The project file and undo (d3a's leftovers): only single files are
  collected (an SFZ or a sample folder
  stays where it is: a "collect all" later); after a save the model
  still names the originals (each save compares the copies, byte for
  byte); keymaps no device uses any more stay in memory until the
  project closes; an undo installs the whole song again (instances kept
  by id: tails ring on); learned controllers' moves aren't undo steps;
  the history isn't saved with the project, and there's no list of it
  on the screen.

- The sampler and its loads (d2e's leftovers): a folder's (an
  instrument, a kit) still loads on the UI thread (u1: SFZs and single
  files don't); what's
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
- The browser: no auto-preview, no favourites; a file
  loaded with a sampler focused (not a pad) makes a new track rather
  than replacing its keymap; FL's .fst presets aren't read.

- MIDI in (d2c's leftovers): stop and locate end live notes too (they share the held set); a note
  lands a cycle late when the graph runs the MIDI filter after the
  stream (same offsets: steady, not jittery). The screen's MIDI path itself is checked on the
  private PipeWire through the driver (`make test-pw`), not the screen.

- The LFO editor (session 23): 32 points an LFO; one point selected at a
  time (the cursor's: no rubber band, no copy / paste); no snapping of
  values, a grid of sixteenths only (alt: free); no undo of the cursor;
  the drawn shape can't be saved as a shape of its own (a preset of the
  whole synth carries it); the random shape made points is fixed (its
  seed), no per-cycle randomness in a drawn one; a drawn LFO's
  retrigger and sync are the knobs' as for the others.
- The matrix (refinements round 1): a view doesn't show where the LFO is (no playhead dot: the
  engine would publish its phase); one ring per knob, every row's sweep
  summed (Serum shows the selected source's); a source dragged onto
  another device's knob (or a mixer's) does nothing -- the matrix is the
  synth's own; the LFOs' rates are moved by the newest voice's
  envelope, velocity and key (they're the synth's); glide is moved at a
  note's start only, the envelopes' times each control period (32
  frames); the table's rows don't scroll (past its height they take
  another column); a row has no curve or a second source (Serum's aux).
- The knobs' menu: no MIDI learn, macros or presets in it yet (their
  keys); a rack chain's mixer can't be automated (greyed).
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
  rebindable yet); no one-line hints on hover the way a sibling music
  player's status row has; drawn in text, not the look's dialog frame (that
  player's modal draws one under kitty -- promoting that modal to ctui would give both
  the same popup, worth it once a third app wants one).
- The screen (d2b's leftovers): tools/screens.c's cases run the text
  tier only (no kitty: the look's drawn knobs and meters aren't in
  them); a rack chain's own volume
  and pan aren't shown (M / S are); the fader is linear in dB (a
  console's taper later); notes go to the selected track only, a switch
  ends the held ones.

- The piano roll (d3c's leftovers): no fold to the keys in use (or to the song's scale),
  one clip at a time, the clip's length not set from it (its end trims in the
  Arrangement); a pitch a row, so an octave and a bit in view at the
  default height (the line over it drags taller).
- Clip semantics (d3b): a note crossing its clip's end is cut there
  (Ableton's rule); trimmed notes stay in the clip, hidden (a start
  before 0 or past its length); a split partitions them. The `.utrk`
  importer still makes one clip per lane for the whole song.
- utracker's automation (per-pattern breakpoints) isn't imported (the
  import says so).
- The delay's maximum (4 s) is fixed by its type's `size()`.
- A full event queue (128 notes, 64+ changes an instance a block) drops
  and counts (daw_plan_dropped), shown nowhere yet.
- `make test-pw` can't see the session manager's side (its script links
  the ports): a driver change gets a check on the real graph with a
  silent probe too.
- The driver doesn't reconnect after a PipeWire restart; the engine
  runs only at the project's rate (the node asks for it with
  node.rate; resampling later).
- The engine publishes meters for 256 tracks and the master
  (DAW_ENGINE_METERS).
