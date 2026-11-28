# ctui-daw -- plan

Only what's open and next; what's done is in HISTORY.md. The order and
its reasoning: `notes/daw.md` ("Order (sound design first)").

## Beta v0.1: feature freeze (decided 2026-10-31)

No major features until v0.1 is out: fixes, docs and release work only, plus
the list from daily use (a test project). It's driven daily for
about a week; the public push comes when "it feels right".

The calls on going public: the whole history goes public, vetted at that
moment (proof of progress); no device, preset or on-screen name may reference
a third-party plugin (done; names of plugins imported from stay in import
reports and docs/import.md, where they describe compatibility); the relevant
notes go public too, perf numbers and methodology above all, so the studies in
notes/ need a home here and a pass, and the 196 pointers to them
resolve then. Open then: a `v0.1.0-beta` git tag (GitHub releases need one,
no-tags has been the rule). ~/.cache/ctui-daw/beta-corpus stays. Audit of 2026-10-31 at
bb6a0cc, re-read against the code (some findings fell, marked below).
The 21 projects, copied to ~/.cache/ctui-daw/beta-corpus (sweep.sh: save twice,
render), hash the same on Arch, Ubuntu 24.04, Debian 13 and Fedora 44. Not read line by line: flp/, khs/, dawproject/,
sfz/, zip.c (fuzzed), src/vst3/, most devices. musl not tried.

Data safety, first:
- [x] daw_track_add out of memory: put_at's failure was handled all along
  (NULL, parents_moved undone once); what the allocator failing in turn found
  was the names: a track's, a take lane's and every chain's unchecked, a track
  handed back with a NULL name. chain_init says so now, each caller refuses
  (session 127; plan_test's test_track_add_fails).
- [x] Missing samples: clips and voices kept silent (DAW_SAMPLE.missing), saved
  naming the file, shown on the line and in ctui.log; save elsewhere not
  stopped by them. Frozen files gone still unfreeze (the track plays its devices).
- [x] Save-as onto a project asks first (the CLI's `save` still replaces).
- [x] fsync of file and folder (files.c); project.json.bak; temp names per pid.
- [x] 64 MB: a save refuses past it; an autosave reads to 1 GB.
- [x] An unpack beside a package goes through FOLDER.part, renamed when whole.
- [x] The recovery question stays until answered (*.kept.json after).
- [x] A browser import over unsaved changes asks.
- Not a bug: a plugin's editor moves and its presets reach undo (param_view.c's
  EV_PERFORM, EV_RESTART), so quit asks. What changes only its state, reporting
  nothing, isn't seen; and the autosave's state is the last taken (above).
- Not for 0.1: an unknown device id refuses the project, cleanly, nothing lost.
  It takes a rename of ours: an alias then, or a version bump.

Bugs:
- [x] pax_parse: a crafted package crashed (ASan: SEGV); a regression test.
- [x] The ahead thread flushes denormals (daw_engine_set_thread_start).
- [x] rtkit refusing workers: said on the line; a fallback left out, a song
  on one thread may not keep up either way.
- [x] PipeWire: 1.0.5 builds (UMP behind PW_CHECK_VERSION); MIDI in on 1.0 not
  played yet, nor rtkit's message seen.

Release (session 127): a man page (docs/ctui-daw.1), CHANGELOG.md, screenshots
(docs/images/, kitty on an Xvfb of its own over genproj's house), the docs and
man page installed; the AI disclosure (README "How it's made"),
docs/philosophy.md, docs/performance.md (its figures dated: rerun `make bench`
when the engine's cost moves much). CHANGELOG dated, `make check` and
`make dist`'s tarball (built and tested on its own) on 2026-11-28, `v0.1.0-beta`
tagged. Left, the user's: both repos public, the tag pushed, the release
with the tarball.

Publishing:
- [x] c-µdsp pushed; .gitmodules relative to GitHub.
- [ ] The repo on GitHub: pushed private (2026-11-27); public is the user's flip.
- [ ] ctui-wm public too (decided 2026-11-27, its own session: ctui-wm's
  PLAN.md "ctui-wm goes public"): the docs' `-w`, ctui-term pane and shared
  config name it. The README credits it and the docs link it (2026-11-28). v0.1 doesn't
  wait on it.
- [x] LICENSE: what's vendored here.
- [x] `make install`, `--version` (src/version.h), `make dist`, CI (.github/).
- [x] The log in the state dir. Project format: v1 promised (docs/formats.md).

Docs:
- [x] README and docs/, checked against the code; keys.md and devices.md's
  tables generated (`make docs`, checked by `make check`).
- [x] Dependencies and package lists (README "Build"), kitty and wine / Xvfb's
  packages too; libxcb said to be the helper's.
- [x] help.c: shift+X where it's meant, plain keys lower case.
- [ ] Real plugins under wine through tools/plugin_null.py --wine; hardware
  (MIDI in on PipeWire 1.0, rtkit's message) by hand, later: a call to make.
- [x] 196 references to the parent project's private notes in src/, tools/
  and tests/: the studies moved into notes/, the pointers rewritten.
- [x] The vetting of history and notes (song titles, personal paths, session
  links): the history rewritten, the notes and seeds gone through; every flp
  seed made by tests/flp_test.c (notes/REVIEW.md "Publishing").
- [x] Layout: docs/development.md, checked against the tree.

Daily use, the first list (2026-11-01; uncommitted until confirmed):
- [x] Tracks picked apart (ctrl+click, either button; alt+click a run: kitty
  eats shift+click) and grouped when they share a parent.
- [x] Menu bar (src/ui/screen/menubar.c; F10). Context-dependent menus: later,
  a "major feature".
- [x] kitty's chords: ctrl+alt aliases (screen_keys.c's chord()).
- [ ] Serum 2's editor stops opening: NOT reproduced. 24 opens headless, closed
  every way, two instances, run loop counted: nothing. Fixed what that found
  (window destroyed from outside unnoticed; replies not read before "stuck";
  failed close losing the shown flag; a second show now raises; the reason on the
  line and in ctui.log, shift+C offered). Next time it happens: what the line
  says, and whether shift+C brings it back without a restart.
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
  hours of session, the pointer on the other output. Next time: `xprop -name
  "Serum 2 - TRACK"` at that moment says whether X has the window at all, and
  CTUI_DAW_VST3_LOG=FILE keeps the plugin's own output.
- [x] A plugin's automation lanes were lost when it wasn't in the scan cache at
  load (2026-11-02, a test project: the bass modwheel lanes gone on one
  launch, back on the next). Reproduced headless: `ctui-daw save` with a cache
  lacking Serum 2 kept the device ("isn't installed here: kept as it was") but
  wrote 6 device lanes of 10 -- its 4 (on three synth tracks, one twice;
  param 8) dropped, a save losing them for good: a file's lane is by the
  plugin's param id, and a placeholder has no params to look it up in. Fixed:
  such a lane is kept by the id (DAW_ENVELOPE's `by_id`, inert), written back
  as it came, bound to the index in plugins.c's resolve when the scan behind
  finds the plugin -- the launch's rescan already played found plugins without
  a reload ("N plugins found, loaded."), only the lanes were gone by then.
  plugins_test's test_resolve_lane_by_id; the project through a save without
  the plugin and one with it: 10 of 10. Trigger: session 108's slip, a
  wine-only `plugins --rescan` that left the native bundles out of
  ~/.cache/ctui-daw/vst3.json (the next launch rescanned them, 19:19; nothing
  saved, nothing lost). "Only the main one shows" was the lane picked to show
  (a synth track's shown lane its mixer volume), not a bug.
- [x] The same loss for the rest (session 113): MIDI learn, a rack's macro
  mappings and modulation routes onto a placeholder, and its pinned knobs, kept
  by the plugin's ids and bound when it's scanned (control.c's
  daw_control_rebind). The corpus swept with no plugins scanned: nothing lost.
- [x] The device picker sorted out (2026-11-03: "very chaotic on the FX
  side"; FL's plugin database). It was ~45 built-ins in the registry's order, no
  VSTs. Now ui/picker.c: folding categories (Instruments, MIDI effects, Analyzers,
  Delay & Reverb, Distortion, Dynamics, EQ & Filter, Modulation, Pitch & Creative,
  Utility & Stereo, Racks, Other), ours first then the plugins (vendor on the
  right) in each, A-Z; a plugin's category from its VST3 subcategories; typing
  searches names and vendors. The menus' Add: a submenu per category, ours only,
  and "All, plugins too..." for the picker. ui_test's test_picker; the screens'
  cases search by name now (and screens.py's list got the 7 cases it missed).
  Seen headless with a real scan cache: Dynamics 114, EQ & Filter 30, Other 3.
- [x] Several selected tracks dragged together, the Mixer's strips ctrl+click /
  alt+click (session 113); a fader, pan or send of one of several selected
  strips moves them all, each its distance kept, one undo (session 114).
- [x] Automation curves' tension (2026-11-07: FL's pseudo-point, its
  types by right click; modwheel basses). A handle per segment, dragged /
  double clicked / right clicked, shift+J; eight types (session 115, HISTORY).
  Left: FL's types and .dawproject's holds onto ours at import.
- [x] Automation points' right click: Delete point (2026-11-14); a lane's
  ctrl+V pastes at the cursor, a click drops the selection ("ctrl+C doesn't
  work": the paste went back onto the copied stretch). Session 117.
- [x] A track preset into the selected track (2026-11-20): shift+Enter in the
  browser puts its devices on it (Enter still adds tracks: a return's preset
  came back as a new return). Session 118. Left: a drop onto a track header.
- [x] Returns into a group (2026-11-22, "returns bypass my pre-master"):
  a return's Output (its header's menu) the master or a group, fed from
  inside it alone (Bitwig's group FX tracks); a device's Sidechain from in
  its title menu ("couldn't find a way to set what Receive receives from").
  Session 119. Left: the return's output not shown on its strip or header.
- [ ] The device view's overhaul (2026-11-22, pre-v0.1 polish: "the
  multiband compressor is barely usable GUI wise"; nested racks "slowly slide
  off screen"): notes/daw-gui.md. g1 racks as Ableton's (a strip, a bracket,
  the devices on the rack's rows; list and knobs shown when they've something
  to say, toggled, saved) done, session 120. g2, the built-ins' panels: the
  Multiband Compressor's band display (splits and thresholds as handles in
  the picture, its levels and gains live; the benchmark for the others, the
  note) done, session 121; its LP's (a limiter's threshold a band, only its
  count of bands shown; both multibands showing one band's knobs, picked in
  the picture; the Parametric EQ's curve, its bands nodes dragged both ways,
  and its output's spectrum behind, from a small tap written while watched)
  session 122; the dynamics family's transfer curve (six devices, their
  thresholds and ceilings handles, the level and gain live) and the Graphic EQ's
  bars (one curve at a time, drawn with the pointer), the Vocoder's filterbank
  (its bands live; a group's knobs gathered, every device) session 123 --
  tier 1 done; tier 2 by use in the corpus (the Gain Tool's levels, the
  Transient Shaper's hit and gain, Saturation's curve, the Delay's repeats,
  the Reverb's decay, Stereo Width's bands, Multi FX's response, the
  Arpeggiator's pattern) session 124 -- tier 2 done (its leftovers in the
  note); the pictures' lines anti-aliased (ctui's polyline through ui/pen.c)
  and their nodes' discs, the arranger's automation lines, session 125.
  After v0.1 (decided 2026-11-22): g3 a device
  in a window of its own (EQ, analyzers: how is open, the note); g4 the
  window's own frame (needs the link to carry move / resize: ctui's and
  ctui-wm's first).
- [ ] bridge_test's test_inflight ("a quick plugin's text in the frame that
  asks", ""): failed once under make check's ASan stage (every suite side by
  side), 5 of 5 alone. A text's one-frame budget under load; not looked into.
- [x] test-wine's "offline, the first question finds it" (0, not 64; there
  since f61c550, wine 11.20 and 11.21 alike, intermittent once rebuilt): a
  race in the helper. A restart a block asked for (kLatencyChanged from its
  process()) sets edits.relatch; the main loop's flush, woken by the edit,
  could take it and restart on its own thread while the processing thread's
  core_settled found no flag and the old figure, and answered: the DAW read 0
  before the main loop stored 64. Offline the flush leaves it to core_settled
  (hostcore.c). 6 of 6 test-wine runs clean after, 11 of 12 failed before. A render
  with a Windows plugin that says its latency from process() (native too, in
  principle) now aligns to it.

The pre-beta review (notes/REVIEW.md, 2026-11-01), triaged and worked through
(the note says what each fix became): Tier 1 done, Tier 2 done but three deferred
past 0.1 (the UI's blocking send, Xvfb's access, a streamed mp3's whole-file
read), Tier 3 done in session 114 but the wine helper's orphan when a plugin hangs
(no death signal under wine). Open from it: the GitHub repo itself (no origin
yet) and the tag at the push.

Cheap cleanups: done (session 114; notes/REVIEW.md says what each became).
Lint's 57 stay (62 less the copies removed), each with its reason. vendor/ctui's unchecked write()s (Ubuntu's
fortify warned) fixed in ctui (a1b700e: written whole). Rough
edges kept for now: the master's devices
aren't on the screen; `export --range A-B` stops
at B's start, `play --loop A-B` takes B in; `ctui-daw library` ignores config's
"projects".

## After v0.1: the roadmap

notes/roadmap.md: the order proposed (a draft), MPE's study, the inbox for
new ideas. The sections below are its sources.

## After v0.1: a stack of squashes' dirt (session 126; notes/dirt.md)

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
overwrite that tuning). The FL items below stay as a record, parked.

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

## State, the offline render's threads (session 112)

The screen's export renders on a thread of its own now (HISTORY.md "Session
112"); the freeze still in 25 ms slices on the tick (freeze_view.c, the same
move to make). An offline render's speedup is capped by its longest chain
(a test project: 2.14x, a synth's Serum 2 -> ... -> Serum 2 FX); the way past
it, blocks pipelined through a chain offline, is notes/daw-threads.md
"o" (o0 on paper first, nothing built). `"threads"` above the core count is
slower (the SMT siblings: blocks over the deadline in dawbench at 16).

## State, perf (session 110)

Our devices 16.5 -> 13.4 % of a core over the beta corpus, the same bits
(HISTORY.md "Session 109"); none slower than the plugin it replaces now. Session
110: the Utility's and Multiband Dynamics' settled paths, the delay ring, the
meters, slowed clips' sinc weights from c-µdsp's rows (op audio 12 -> ~7 %;
HISTORY.md "Session 110"). A cache of warped clips' frames measured and not
built (up to 920 MB a project, one pass plays a region once). Sped-up clips
still read a point a tap (their scale isn't a power of two). Left:
the FDN's whole-frame reads barely show on the corpus (its reverbs idle or in
silence, where zeros take the full read); the Vocoder's per-frame dot product
stays a sum in band order (any other order moves the bits); the 5-band
crossover's step isn't inlined (`wave_n`, 15 % of Multipass).

## State, perf (session 103)

notes/daw-perf.md. k6 built: engine alone, 32 frames at 4 threads
but for block 0 (cause open: not page faults). Plugins' helpers: their
SCHED_FIFO needs rtprio, a limits entry; not through rtkit.

## State, moves, chasing, search (session 103)

README, HISTORY.md "Session 103". Open: returns don't move (sends go by their
order); a device moves along its own chain only, not to another track or a
rack's chain; notes aren't chased after a count-in or over a loop's wrap; the
search covers files, not folders, the Plugins or Library places, nor a
linked folder; browser auto-preview and favourites still to do.

## State, clips' looks and the roll's rubber band (session 102)

A clip's own name and colour (its menu; saved, undone, kept by splits and
copies), a rubber band and a clipboard of notes in the roll (HISTORY.md
"Session 102"). Open: only the clip at the cursor is renamed or coloured, not
a time selection's; a folded group's lines, the overviews and take lanes'
tints stay the track's colour; a name has no key of its own (the menu);
the Arrangement's rubber band is ctrl+drag's time selection, there's no set
of clips picked apart.

## State, autosave (session 102)

README, HISTORY.md "Session 102". Open: a plugin's state is the last one it
gave (what changed only in its editor isn't in an autosave, nor counts as a
change: asking would wait, up to 10 s, on the UI's thread); two sessions of
one project, or two unsaved ones, share a file; only one `.old.json` kept.

## State, audio clips' effects (session 101)

Rev, Invert, Swap, Mono, Norm on audio clips (README, HISTORY.md "Session
101"), reversing a file of any length. Open: the sampler could stream
backwards the same way (daw_stream_claim_back) instead of its head alone;
a clip running past its sample's end shows the frames before its stretch
when reversed; nothing marks a reversed clip on the Arrangement but its
waveform; no import maps onto them (FL's reversed clips).

## State, the sampler's effects and the granular (session 100)

The sampler's Sample section and `daw.granular` (README, HISTORY.md
"Session 100"). Open: a long streamed sample reverses and normalizes over
its head alone (SFZ / folder regions; one file is whole up to ~3 min); no
waveform on the sampler's own panel; the granular's picture shows the
knob's position, not modulated or live grains, and isn't draggable; no
drawn LFOs, unison or glide on the granular; a key's zone map or a loop
range inside its sample; no FL / .dawproject mapping onto it.

## State, the lanes in pixels (session 99)

Waveforms and automation 1:1 with the screen in kitty, per-track heights
and Auto Zoom, the detail view zoomed to samples
(notes/daw-pixels.md, steps 1-6 built; HISTORY.md session 99). Automation
stretches (shapes, trim, copy / paste) and waveforms' log scale and
vertical zoom too: the study's eight steps are built. Open: a shape's one
cycle only (no repeats per grid); `s` in a stretch's menu is shared with
Insert silence; a segment cut by a stretch keeps its curve but not its
shape; a point stops at its
neighbour; the ruler's marks are cells; a clip's title has no room in a
1-row lane; samples are joined by a line, not a sinc; a hover shape for
a header's edge; the detail view has no playhead.

## State, the monitors (session 98)

Five monitor devices (README "The monitors", HISTORY.md "Session 98"),
c-µdsp's r128 meter, true peak and chroma. Open: a full-size
view of a picture (a panel is at most 12 rows high: the devices' line
dragged is all there is); hover readouts on the spectrum (a frequency, a
note); `render` printing a Loudness Meter's figures; a chord or key name
is read from a ~0.7 s window, so it lags a fast change.

## State, the library (session 97)

Import from projects, track presets, the scan, macros from what varies,
the Library place: built (README "The Library", HISTORY.md "Session
97"). Open: presets aren't self-contained (samples, placeholders' states
stay where they were); the scan and a big clip's import on the UI
thread; a macro's name not editable; overlapping runs thinned further if
the list proves long. Serum 2's
garbled editor titles: not reproduced, a screenshot needed.

## State, growls live (session 96)

`--live` routes a render's parts through its insert and keeps its
fades (HISTORY.md "Session 96"); daw.vocoder's sidechain modulator; the
wine bridge on by default (an Xvfb of its own). Next: installing
xorg-server-xvfb -> NI's Phasis / Flair / Dirt play in the bridge (a long
render: NI's demo mode?), then measured to be made ours. Open: a test
project's bar-17 buildup curve (FL's render rises inside the chain, ours
flat: a bass high-pass's frequency lands on a band pass going the wrong way;
the modwheel track vs its frozen copy), the growls' rhythm (envelope
correlation 0.0-0.6).

## State, the screen in the look (session 95)

Groups as panels with wells, folded tracks slim, toggles, etched device
frames, the splitter, the lanes' and the devices' scrollbars (HISTORY.md
"Session 95"). Open: the screens case `audio` failed its quiet wait 2 of
40 runs after this against 0 of 45 before -- not significant, nothing
new writes in the text tier; if it shows again, record its output's
timing (CTUI_PTY_RECORD) round the conversion's step.
Also open (session 95, last): a test project's bass top end over bars
33-40 above FL's v25 bass stem by more than after bar 46 -- compare with
a stem from the project as it is now before chasing it (v25 is older).

## State, playing ahead (session 93)

The tracks that can are rendered 50 ms ahead on a thread of their own
(notes/daw-threads.md "a": a1-a4a built; README "Playing
ahead"; on by default, config.json's "ahead" / play --ahead). Next: a4b
-- tracks back ahead at a stop (the ahead side parks, the live side
drains the window and runs it inline, any move safe there); until then
a track played once stays live for the session. Then a5 (the ahead plan
on a pool: the heaviest projects on one ahead thread may not keep up),
a6 (the other test projects live at 64 and 32, Serum-heavy ones).

## State, the caches (session 93)

dawbench measures the caches (--census, --evict, --gap [--spin], --pin,
the pool's work; blocks of the size asked again, --grid for the song's
grid; HISTORY.md "Session 93", notes/dsp-cache.md).

## State, the cleanliness pass (session 92)

The tree in folders by what a file is (README "Layout", CLAUDE.md
"Files"), every file over ~1100 lines split (HISTORY.md "Session 92").
Open: bridge_test's plugin text (line 215) can time out under heavy
load -- a longer wait or a retry there if it shows up again.

## State, FL checked, the Duck (session 91)

Muted clips, `tools/flp_verify.py` (clean on the 34), Receive for FL's
extra routes, the Duck for LFOTool's ducks (HISTORY.md "Session 91").
c-µdsp's `fx/onset.c` committed there (52740ce) and vendored. Open: a project
whose kick is only consolidated audio under a name without "kick" gets
no Duck (the rack stays); the Duck's key is post-mixer (a muted kick bus
ducks nothing); channels' volume automation doesn't reach an audio clip
channel's "(notes)" track.

## State, projects (session 90)

Packages (.tar.gz: `pack`, `unpack`, SONG), the Projects view (ctrl+O,
the start screen; config.json's `"projects"`), FL's sample paths
re-rooted, `tools/fl_convert.py`: the 34 FL test projects in
~/Music/ctui-daw (HISTORY.md "Session 90"). Next (later):
the Projects view's deep view -- a project's samples, chains, plugins
(placeholders, what's missing) without opening it. Open: a sample
search across the browser's places for an FL path that doesn't re-root
(one project's foley, one folder deeper on disk); the list read on
the UI thread (87 ms for 23: a cache by mtime if it grows); packing
on one thread (~35 MB/s; members are independent, so threads would
scale); a package isn't re-packed on save (its row says "older").

## State (2026-10-18, session 28)

d6 committed whole (VST3 plugins in the DAW). d7a committed (0d239ef,
c-µdsp 05b404f): warping by a clip's tempo (Re-Pitch). d7b committed
(75895d5): warp markers -- a beat of a warped clip pinned to a frame
of its file, the speed between two what joins them; added, dragged and
deleted in the clip view (▼), each an undo step, saved. d7c committed
(e43db40): `.dawproject`'s `<Warps>` imported as warped clips --
two warps their BPM, more warp markers too; the source's algorithm
reported when it kept pitch: d7 whole.

## State, d8 (session 29)

d8's calls asked (notes/daw.md "d8: the calls":
Operator's shape, its waveforms and partials, its envelopes, a panel
and an FM view). **d8a and d8b committed**: c-µdsp's
band-limited tables and FM operator (`wtab.c`) and Operator's envelope
(`openv.c`; c-µdsp 6d4fdbf, vendored); `daw.fm`, four operators through
11 algorithms, their waves, envelopes, voices and spread
(`src/engine/instruments/fm.c`). **d8c committed** (7622d7d): FM's filter and its
envelope, the pitch envelope, a per-voice LFO, an eight-row matrix,
factory presets (`presets/daw.fm/`, the browser's Factory place).
**d8d committed** (3296e8b; d8 whole): FM's panel draws the algorithm, each
operator's wave and envelope in their groups (a type's `pictures`);
FM's view (`src/ui/fmedit.c`, `src/ui/screen/fm_view.c`): the
algorithm as boxes and lines, an operator (or the filter's / pitch
envelope) picked in it, its envelope dragged by its corners, its 64
partials painted.

## State, refinements round 2 (session 30)

**Committed** (fc6b73b): right-click menus and double clicks across
the Arrangement, the Mixer, the devices and the roll, "+" for tracks
and devices; the grid per view (adaptive widths or fixed, triplets,
snap: ctrl+1 .. 5, drawn); the tempo and meter editable (the
transport, changes from a bar on the ruler), meters with a
denominator; the song's key and the roll locked to it, draw mode, a
velocity drag (HISTORY.md "Session 30").

## State, Serum 2 (session 31)

**Committed** (f8ec4ce): the host context's run loop (setHostContext's
IRunLoop, one a helper process, served with or without an editor):
Xfer's Serum 2 Linux beta loads, plays, and its editor works --
authorized from inside ctui-daw (HISTORY.md "Session 31").

## State, tempo automation (session 32)

**Committed** (ba27772; confirmed by hand): tempo ramps (exact
steps every 128th, each its middle's tempo, the fraction carried), the
tempo lane under the ruler (alt+T: points made, dragged, taken out,
ramped from a right click), `"ramp"` and `"tempo_lane"` saved,
`.dawproject`'s linear points as ramps (HISTORY.md "Session 32").

## State, d9a (session 33)

d9's calls settled (notes/daw.md "d9: the calls"). **d9a
committed (confirmed by hand)**: the live mixer -- nothing
heard or not leaves the plan; mute, solo, the selector, a chain's
mixer and sends from off move gains, gliding 20 ms, no new song
(HISTORY.md "Session 33"). **d9b committed (confirmed by
hand)**: delay compensation over the whole graph -- a pass over the
plan's ops delays the earlier path where two meet, the delay lines kept
from plan to plan; the render drops the latency's first frames, the
engine shows the heard playhead, sounds the click with the music and
places takes the latency later; lanes read at their target's input
latency (HISTORY.md "Session 33").

## State, d9c (session 34)

**d9c committed (confirmed by hand)**: a latency
changing while it plays is seen on the realtime side and the song built
again for it, its delays resized keeping what they hold; a plugin's
kLatencyChanged restarts its processing in the helper; Reduced latency
when monitoring (off by default, a track header's menu); latencies shown
on the devices' edges and the Mixer (HISTORY.md "Session 34").

## State, FL Studio import (sessions 61-64)

fl1 built (notes/flp.md; HISTORY.md "Session 61"): an .flp
or FL's zip read from its events into a project -- a track per channel,
patterns as clips, audio clips (FL 25's stretch as warping), the
sampler, VST3s with their FL state as a .vstpreset, the rest
placeholders; `ctui-daw import`, SONG, the browser. fl2 built (session
62): the mixer as groups, flattened inserts and returns, the slots,
levels, sends, sidechains (FL's curves guessed). fl3 built (session
63): automation clips and patterns' values onto lanes, placeholders'
lanes by FL's index, the tempo's clips onto the tempo map. fl4a built
(session 64): FL's own effects -- Parametric EQ 2, Limiter, Reeverb 2,
Delay 2, Compressor, Soft Clipper, Balance, Stereo Enhancer -- made
ours, their automation by FL's index; EQ Eight widened to +-18 dB with
a band pass (c-µdsp). Next: the VM test project as late as possible
(the curves, tension, shapes, a VST3's index, fl4's scales), then
what's left of fl4 (Effector / Waveshaper / Maximus need the VM's
layouts; FPC, Slicex, the arp: few).

v1 built (session 65; notes/vst-replace.md): `daw.utility`,
Ableton's Utility; FL's Balance / Stereo Enhancer as one, an automated
slot's on / mix through two of them. v2 built (session 66): the
Kilohearts reader (`src/import/khs/khs.c`: the zip in memory, state.json,
the modules by their model's type, a container's snap-ins); FL's
Kilohearts plugins read and reported. v3a built (session 66,
`khs_build.c`): Disperser, kHs Limiter, kHs Distortion made ours (3326
instances in the FL 24+ corpus). v3b built: the convolver's feedback
(baked, c-µdsp's irfb) and fade out, Kilohearts' Convolver onto it (187
of 193; a local Grains folder copied in: all of them, session 67).
mda Overdrive made ours (session 67): the saturator on c-µdsp's root
curve, a Utility for its +20 dB. The Convolver's tone (session 68): the
convolver's own tilt, inside the feedback's loop (decided; its
curve a guess, FL's render to calibrate it). v4's calls in
(notes/vst-replace.md "v4"); v4a built (session 68): Multipass and Snap
Heap as racks of ours -- all 472 in the corpus; inside, 3656 snap-ins
ours, 11074 placeholders (Dynamics 5016). Effect racks' own dry / wet and
gain built (v4b's first part, decided; daw.rackmix). v4b's import
built too: the containers' mixes on those knobs, their macros onto our
racks' (Kilohearts' knob ranges guessed past mix and the macros; the
modulators left, reported). v4c built (session 69): daw.dynamics,
Kilohearts' Dynamics over c-µdsp's up / down compressor by its slopes
(expansion too) and a knee; the import makes all 5016 of the corpus'
ours, their macros mapped (the high ratio's knob (1 - n)^2 from the
corpus, the rest guessed; attack and release read as ms -- the FL VM
to say). v4d built (session 70, the calls made): the delay's duck and
pan; Filter, Delay, Chorus, Ensemble, Reverb, Stereo onto what exists;
new daw.eq3 (EQ Three), daw.phaser (Phaser-Flanger), daw.reverser,
daw.shifter, daw.transient, daw.pitchshift and their Kilohearts
modules: inside the containers 6058 -> 459 placeholders (Carve EQ 456
left: not now, decided), top-level Transient Shaper / Pitch
Shifter / Frequency Shifter / Phaser / Flanger ours (2245). Their knobs'
scales past mix are guesses -- the FL VM to settle with the rest. v5 built
(session 71): Xfer's OTT measured under wine (its own displays and
curves) and made our Multiband Dynamics -- given an up max and a floor
(none for OTT's endless lift) -- all 3972 of the corpus' ours. v6a built
(session 72): Xfer's LFOTool measured through the plugin and made an
effect rack's drawn LFO on a Utility's new linear level, retriggered
once (LFOTool's Env) by the MIDI Out channel's notes: 1741 of the
corpus' ours (its filter / split / pan ones placeholders). v6b built
(session 73): iZotope's Ozone Imager 2 measured under wine and made a
Utility -- its width, and a stereoize of the Utility's own (the mid into
the side through a delay or c-µdsp's velvet-noise diffuser, as much as
the width is past 100 %). Step 2's triage (session 74,
notes/vst-replace.md "Step 2"): an empty FL wrapper left out, Ozone
Imager 1 made ours as Imager 2, LFOTool's split (a rack split into bands
at 12 dB, c-µdsp's LR2) and pan (the Utility's new pan) ours -- its
placeholders 1174 -> 641, those heard 450 -> 20. Then a VST3 host under
wine (tools/winhost/, `make winhost` / `test-wine`) for the VST3-only
plugins; the Formant Filter measured through it and made EQ Eight,
exactly (all of the corpus'); Kilohearts' Dynamics measured and
daw.dynamics given its power detector and a lookahead (0.38 dB rms on
the corpus' setups, 5.19 before). Session 75: Kilohearts' Transient
Shaper measured and daw.transient made its model (0.28 dB rms on the
corpus' 59 enabled setups, 6.9 before). Session 76: the Distortion
(daw.saturator's curves, bias / spread / dynamics, DC filter: 4.55 ->
0.55 dB) and the Delay (crossed ping pong, tone, crossfade duck: 13.26
-> 0.19) measured and made Kilohearts'. Session 77: the Ensemble
measured and made daw.ensemble (2.90 -> 2.33 dB weighted, its floor
2.08); the Reverb measured and daw.reverb given its laws (4.39 ->
3.49); the Phaser (3.86 -> 0.19) and the Flanger's barberpole (6.40 ->
0.43) the plugin's. Session 78: the bespoke vocoder, daw.vocoder
(Ableton's Vocoder's layout, Vocodex's extras; c-µdsp's bank), and FL's
Vocodex onto it (flp_vocodex.c: 171 of the relevant corpus' ours, its
units guessed). Session 79: Kilohearts' Carve EQ measured and made
daw.graphiceq (31 matched bells, their gains solved; the template
0.003 dB off; all 456 ours) and Ozone 11 Imager daw.imager (up to four
bands at linear phase, stereoize, recover; 0.16 dB off; all 226 ours);
Ozone 11 a rack of ours, its EQs EQ Eights (0.042 dB off), its
Dynamics daw.mbdynamics (mid / side; the chain 0.13 dB off). Session
80: its Vintage Compressor daw.vintagecomp (a feedback design, a leaky
peak detector; mid / side; 0.10 dB at +6 dB) and its Maximizer
daw.maximizer (IRC IV as a fitted model: a per-channel lookahead limiter
weighted by band, a soft clip; 0.93 dB off on songs) -- all 243 Ozone
11s wholly ours. Session 81: Kilohearts' leftovers -- the Delay's pan
into its lines and a division we lack as ms at the starting tempo, the
Filter's band pass at its Q, the Limiter's release toward the input's
level (c-µdsp's UDSP_LIMITER_LEVEL: 1.79 -> 0.016 dB at +20 dB); then
the render tests (notes/render-tests.md: eight of the test
projects rendered and measured, FL's start values fixed). Session
82: FL's mute bit (0x2000, not 0x1000): consolidated parts no longer
play twice. Sessions 83-85: FL's mixer EQ, kHs Distortion's
oversampling, kHs Bitcrush. Session 86: Windows VST3s through the
bridge under wine (`$CTUI_DAW_WINE`, `ctui-daw-vst3.exe`, hostcore.c
shared) and `import --keep-plugins` -- the real Kilohearts / iZotope
plugins beside ours in the same engine; a send no longer delays its
track. Session 87: a rack's modulators as late as its input;
plugins with more than four buses (Multipass), a load failure said,
bands at linear phase (a rack option), a split's latency
compensated, a plugin's latency its state moves (or its run loop says
after: Serum 2) taken before a render plans. Next:
notes/vst-replace.md "Next".
bridge_test's plugin text came back empty once under `make check`'s
SAN run (passed alone 5 times, then the whole check again): a reply's
wait under load, worth a look if it shows again.

## State, quality (session 59)

The gates ported from a sibling project (HISTORY.md "Session 59"):
`make check` (SAN, TSAN, SSE2, clang, plain, lint), `make lint` + its
baseline, the suites side by side, tools/fuzz.py, `make COV=1 coverage`; the files past ~1400
lines split (plan.c into six, screen.c into five, arranger.c, fm.c,
dawproject.c, chain_view.c, arrange.c). Formatting committed apart,
lint checks it since. Next: the noted DAW items (folder loads, v2), in the
order decided; u1e built in session 60.

## State, threads (session 55)

The engine on several cores: `notes/daw-threads.md`. p0 built
(the plan's dependencies, `dawbench --graph`; HISTORY.md "Session 55"):
3.5-4x at most on genproj's songs, the returns waiting for every track
the path to shorten. p1 built: every buffer its own, the dependencies
with write-after-read, `daw_plan_shuffle` (any order they allow: the
same bits). p2 built: the pool (`src/engine/pool.h`), export / freeze /
render on a physical core each (config.json's `"threads"`, `--threads
N`), 3.7x at 256 on 8 threads, the same bits. p3 built (session 56):
live on the pool, its workers realtime as PipeWire's thread (rtkit),
the count adaptive (`engine/adapt.h`: one until a cycle passes half its
period, a try at one once it'd fit, backing off), a project's last count
its hint at load (`io/livehint.h`, `~/.cache/ctui-daw/live/`). p4 built
(session 57): a task waiting on a plugin's helper parks, its thread
taking other work (device.h's `start` / `ready` / `finish`), one thread
too; idle threads sleep on the plan's bell instead of spinning (live on
8 threads a song with plugins was killed by RLIMIT_RTTIME before). p5
built (session 58): a part's notes at their frames inside one process
(`daw_plan_note_at`, score.h's `daw_score_take`, at most 64 a process),
the render and the engine no longer cutting a block at each -- the same
bits; the Arpeggiator's step search after a key inside a block fixed on
the way. u1 built (session 58, u1a-d and u1f): the screen's slow loads
on a loader thread (`src/io/loader.h`) -- audio clips, SFZs / single
samples / pads, impulse responses as placeholders filled in place (no
plan plays them meanwhile), plugins not waited for (silent / through
until their helper's up, settled from the tick), a .dawproject import
converted and loaded behind, swapped in.

u1e built (session 60): the control channel's requests in flight
(vst3host.c's queue), a text never waited for past 2 ms, a hung helper
one wait, a save's states asked side by side (HISTORY.md "Session 60").

Open from u1: a save still waits for the states (the slowest's time,
10 s at most for all); a folder's load (instrument or kit) still on the UI thread (a
kit's drum rack is shaped by its names); a lossy clip's length is the
decoder's guess until read (the clip keeps it); a file that won't read
leaves its silent placeholder (the reason shown); a save, export or
freeze waits for the loads in flight.

Open from p5: live MIDI in (the driver's events) still cuts the cycle
at each; the metronome's clicks and the loop's end do too (rare).

Open from p4: the helpers aren't realtime (rtkit's defaults allow 15
processes / 25 threads a user); a thread waits for its parked tasks
oldest first; a block's deadline counts from its finish, not its
hand-off; Surge / Serum not measured; `make format` under clang-format
23 reformats ~50 untouched files (the tree's format is older's).

Open from p3: the screen doesn't show the count (the state carries it:
`DAW_ENGINE_STATE.threads`); a `.dawproject` / `.utrk` opened as such
has no folder, so no hint; the estimate on the pool reads about twice
one thread's (why the step down is a try, not a reading); 16 threads
(SMT siblings) not tried live.

Open, for later: **the modulators' seed** -- a rack's random
modulation is seeded by its device id, and ids come from model.c's
process-wide counter at load, so a project loaded a second time in one
process (reopened, a second song in dawbench) renders differently.
Decided (session 55): seed from **the rack's place in the tree**
(track, chain, position: stable across reloads, no ids), later, not
now -- a deliberate change of renders that use random modulators
(CLAUDE.md "Bits"), its commit saying so.

## State, measuring (sessions 51-54)

Real-sized made-up projects (`tools/genproj.c`), the bench (`make
bench`, `tools/dawbench.c`, its render hash) and the plan's clock (`make
PROFILE=1`, `src/engine/profile.h`): HISTORY.md "Session 51". Session
52: EQ Eight, the reverbs and the warped clips (22.3 -> 16.5 % of a
core, the same bits; needs c-µdsp's uncommitted eq chain / FDN / vsinc,
then a vendor bump). Then two calls: automation every control period (renders
block-size independent), effects asleep in silence live (`daw_plan_sleep`,
-90 dBFS; an `idle` slot). Watched: an upward compressor (OTT) after a
sleeping effect lifts its -90 dB step (~-55 dB at worst; kept as is,
decided -- notes/daw.md "The engine's speed: two calls").
Session 53: the synth's and FM's control code (a gliding bitset, the
matrix's active rows, exp2 memos), Multiband (c-µdsp's crossover
wavefront, whole blocks), the chorus (runs of reads), the reverb's taps:
16.8 -> 14.5 % of a core, the same bits (HISTORY.md "Session 53";
c-µdsp ee8dca4 vendored). Next (notes/self-improving.md "s7,
next session"): why clang's renders differ from gcc's (before this
too); the compressors' recurrences side by side (Multiband's three
bands, the 23 Compressors: c-µdsp dyn.c); the synth's audio half
(oscillators, envelopes, the cutoff's exp2 while env 2 moves); the
sampler (7 %); then the reverb, the convolver, the audio clips. Done
since, between sessions 53 and 54. Session 54: x86-64-v3 the
default build (SSE2 `make ARCH=`): 12.3-12.5 -> 10.3-10.6 % of a core,
the same bits (HISTORY.md "Session 54"); the Disperser and the band
split a whole block once settled (29 -> 19 ms); the delay a chunk at a
time (69.5 -> 39.7 ms); the Saturator's settled blocks in c-µdsp's lanes
(56.5 -> 22.4 ms). Next:
notes/self-improving.md "s7, next session".

## State, speed (session 50)

c-µdsp 80fbdd4 vendored (1.3-9x on its kernels, the same bits but the
import's sinc) and the convolver's third stage (a long tail ~1/3 the
CPU): HISTORY.md "Session 50". Later: FM feedback across voices (an
operator of every voice in one c-µdsp call); the VST3 scan at a
render's start.

## State, polish (session 49)

**Committed (tried by hand)**: the live dot on a modulated knob
(ctui 7f068ea's knob dot, vendored), alt+drag of a route's
depth, envelope slopes, a rack LFO drawn by points (the LFO editor),
the loop brace in the project (saved, an undo step), cut curves fitted
(HISTORY.md "Session 49"). Open: a modulated MIDI effect's knob a block
late; no dot on the synth matrix's knobs; a tempo point off a bar line
restarts its bars (the tempo map's rule).

## State, the time's edits (session 48)

**Committed (tried by hand and confirmed)**: session 47's three open
items -- a range's clipboard carries its tracks' automation (the
ruler's the tempo too), cut and delete clear the lanes there; Delete
Time, Insert Silence, Cut / Paste / Duplicate Time over every track
(`src/ui/timeedit.c`); the Mixer's faders, pans and sends take the
wheel only once clicked (HISTORY.md "Session 48"). Open: a tempo
point off a bar line restarts its bars (the tempo map's rule, the tempo
lane's too). (The curved cut and the loop brace: session 49.)

## State, knobs and a time selection (session 47)

**Committed (22f01c8; tried by hand and confirmed)**: the wheel
turns only a focused knob, a click off the knobs or Esc lets go; a time
selection (ctrl+drag on the lanes, or the ruler for every track), its
menus, keys and clipboard (HISTORY.md "Session 47").

## State, d13b envelopes (session 46)

**Envelopes committed (tried by hand and confirmed): d13 whole**: a modulator
kind of its own (ADSR, started by the notes a rack hears), Retrig on
LFOs and random ones, an effect rack's notes from another MIDI track
(its menu). HISTORY.md "Session 46". d13 whole once committed. Later
(decided): a live dot of the modulated value on a knob, alt+drag
of a route's depth; open: an envelope's curves (linear only), the LFO's
drawn shape for rack modulators, a modulated MIDI effect's knob a block
late. (All but the last: session 49.)

## State, d13b screen (session 45)

**The strip committed (tried by hand and confirmed)**: a rack's
modulators on its panel -- "+ Mod", a column each (view + knobs), the
view dragged onto a knob for a route, the knob's menu for depth /
invert / remove, the rings. HISTORY.md "Session 45". Next: the
note-triggered envelope (an instrument rack's notes, an effect rack's
MIDI sidechain). Open: no alt+drag of a route's depth on the knob (the
menu types it); no live dot of the modulated value on the knob
(`daw_plan_modulated` is there for it).

## State, d13a (session 44)

**d13a committed (tried by hand: nothing changed, as meant)**: rack
modulators' engine -- eight a rack as its parameters (LFO, random;
synced or free), routes onto anything a macro reaches and the rack's
own macros, a tick every 32 frames with each change at its offset,
kept across rebuilds; saved, undone, pruned. HISTORY.md "Session 44".
Nothing on the screen yet. Next: d13b -- the note-triggered envelope
(an instrument rack's notes, an effect rack's MIDI sidechain) and the
strip on the rack's panel (a drag onto a knob making a route, its
depth, the rings: `daw_plan_modulated`). Open: the LFO's drawn shape
(the synth's points editor) not offered yet (its 97 parameters a
modulator); no retrigger by a note until d13b; `make format` reflows
the tree under clang-format 23.

## State, d12b (session 43)

**d12b committed (confirmed by hand; 9992f35, c-µdsp 89d148c)**: the
Convolver without latency -- 64 taps direct, partitions of 64 up to
512, of 512 after; `size` became **stretch** (25-400 %, Kilohearts'
Stretch: longer and lower) and **pitch** joined it (+-24 st, the
length kept: c-µdsp's phase vocoder, `stretch.c`); an instance sized
from its parameters (DAW_SETUP.params). HISTORY.md "Session 43".
Next: rack modulators, the clip generators, Hybrid Reverb.

## State, d12a (session 42)

d12's calls settled (notes/daw.md "d12: the calls"). **d12a
committed (confirmed by hand)**: the Convolver -- uniform
partitions, a block of latency, mono / stereo / true stereo, the
response's knobs, the factory Impulses generated into
~/Documents/ctui-daw/Impulses (c-µdsp 050c1ef: conv.c and the inverse
FFT; HISTORY.md "Session 42"). Next: d12b the zero-latency head; then
rack modulators, the clip generators, Hybrid Reverb.

## State, d11b (session 41)

**d11b committed (confirmed by hand)**: the MIDI Effect Rack --
parallel note chains merged, zones, selector, macros, mute / solo; an
empty rack chain filled with `a` (HISTORY.md "Session 41"). d11 whole.
Next session: the convolver (its calls first), then rack modulators,
the clip generators.

## State, d11a (session 40)

d11's calls settled (notes/daw.md "d11: the calls"). **d11a
committed (confirmed by hand)**: the MIDI effects -- a role, the
plan's stage, the seven devices, the picker's placement (HISTORY.md
"Session 40"). Next: a MIDI Effect Rack, the convolver, rack
modulators, the clip generators.

## State, d10d (session 39)

**d10d committed (confirmed by hand)**: an Audio Effect
Rack's split -- bands (up to five), mid / side, left / right -- from its
menu, the split points knobs (HISTORY.md "Session 39"). Next: MIDI effects (a new
session; their calls first), the convolver, rack modulators.

## State, d10b-c (session 38)

**d10b and d10c committed (confirmed by hand)**: the Disperser and
Multiband Dynamics with OTT as its preset, over c-µdsp's crossover,
allpass chain and up / down compressor (HISTORY.md "Session 38"). Left
from the wishlist: d10d a band split on racks (Multipass-like, on the
same crossover), MIDI effects, a convolver.

## State, d10a (session 37)

The d10+ wishlist written down and ordered
(notes/daw.md "d10+: the wishlist"): folding, Disperser, an OTT-like
compressor, a Multipass-like split on racks, MIDI effects, a convolver.
**d10a committed (confirmed by hand)**: folding devices and their
sections (HISTORY.md "Session 37"). Next: d10b the Disperser, d10c the
OTT-like compressor (its calls asked when there).

## Next

d9's calls settled (session 33; notes/daw.md "d9: the
calls"): delay compensation over the whole graph, mute / solo as
gains, "Reduced Latency When Monitoring" off by default, freeze and
bounce at d9's end. Steps: d9a the live mixer (nothing left out of
the plan, mute / solo / sends / chains / selector as gliding gains),
d9b compensation (OP_DELAY where paths meet, events shifted, the
total), d9c latency changing live and shown, d9d freeze / flatten /
bounce (the GUI thoughts talked through before d9d is
built). d9d's look settled (notes/daw.md
"d9d: the look": Ableton's menus, tint + lock + ❄, a cancellable
progress box, bounce under the original, the tail shown and settable).
Next: d9e freeze / unfreeze, then d9f flatten and bounce.

## State, d9e (session 35)

**d9e committed (confirmed by hand)**: Freeze /
Unfreeze track and Freeze tail in a track header's menu; the render in
a cancellable box; a frozen track plays its file, its devices out of the
plan, its clips icy and locked, its devices greyed and locked, ❄
(HISTORY.md "Session 35").

## State, d9f (session 36)

**d9f committed (confirmed by hand)**: Flatten track
(a frozen one: an audio track of its file, its devices gone) and Bounce
to new track (a track or a group onto a new audio track under it), the
file laid out as clips on the original clips' ticks (HISTORY.md "Session
36"). d9 whole. Next session: the wishlist for d10+ (left from
d9's calls too: a session view, an editing round 3, MIDI CC lanes /
clip envelopes).

## Open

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
  automation); sustain stays the DAW's (held notes), not sent; poly
  pressure and VST3's note expressions not sent.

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
- MIDI recording (d4c's leftovers): notes only -- controllers, pitch
  bend, pressure and the pedal aren't recorded (the pedal's held into
  the notes' lengths; clip envelopes are d5); only one MIDI track
  records (the first armed); MIDI in's own filter makes its notes up to
  a cycle late, not compensated (the keyboard's are on time); a take
  over no clip with no notes makes none (Ableton makes an empty one);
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

- MIDI in (d2c's leftovers): every channel of every keyboard plays the
  selected track (Ableton's "All Channels", no arm or per-track input
  yet); poly pressure isn't routed (no event for it, no keyboard here sends
  it);
  stop and locate end live notes too (they share the held set); a note
  lands a cycle late when the graph runs the MIDI filter after the
  stream (same offsets: steady, not jittery); no MIDI clock, no
  recording (d4). The screen's MIDI path itself is checked on the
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

- The piano roll (d3c's leftovers): no CC / pitch-bend lanes (with
  automation, d5), no fold to the keys in use (or to the song's scale),
  one clip at a time, the clip's length not set from it (its end trims in the
  Arrangement); a pitch a row, so an octave and a bit in view at the
  default height (the line over it drags taller).
- Clip semantics (d3b): a note crossing its clip's end is cut there
  (Ableton's rule); trimmed notes stay in the clip, hidden (a start
  before 0 or past its length); a split partitions them. The `.utrk`
  importer still makes one clip per lane for the whole song.
- utracker's automation (per-pattern breakpoints) isn't imported; it
  comes with automation lanes (d5).
- Tails are reported but nothing uses them yet (stopping a silent
  tail, freeze: d9d).
- The delay's maximum (2 s) is fixed by its type's `size()`.
- Events reach devices at offset 0 only (the engine cuts its blocks at
  notes); the offsets are there for MIDI in (d2c) and automation (d5).
  A full queue (128 notes, 64+ changes an instance a block) drops and
  counts (daw_plan_dropped), shown nowhere yet.
- MIDI in (d2): the PipeWire node's control port (UMP,
  `spa/control/ump-utils.h`) into the cycle; live notes now come only
  through daw_engine_note, at the next cycle's start.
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
