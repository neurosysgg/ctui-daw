# ctui-daw

A DAW of our own, in C, for Linux: Ableton's Arrangement view, groups and
racks, sound design first, VST support eventually. Built on
[ctui](../ctui) (the screens, from d2 on) and
[c-µdsp](../c-µdsp) (the DSP: oscillators, the sampler voice, filters,
effects, analysis), with µOS's utracker as its starting point: this is
the Linux version, and the study for µOS's own DAW.

The plan, the pieces and the reasoning behind them: ctui-wm's
`notes/daw.md` (sessions 170 and 215). Where this repo stands:
`PLAN.md`; how it got here: `HISTORY.md`.

## State: d4d

Take lanes and comping (d4d), MIDI recording and step input (d4c), audio recording (d4b), audio inputs (d4a), `.dawproject` import (d3e), audio clips (d3d), the piano roll (d3c), the Arrangement view (d3b), the project file and
undo (d3a), macros, MIDI learn and presets (d2g),
the effects (d2f), the sampler and the drum rack (d2e) beside the synth
(d2d), the screen (d2b) and MIDI in (d2c) over the engine, playing live
or offline, and a command line:

- **VST3 plugins, found** (d6a; `src/vst3/`, `src/io/plugins/vst3scan.c`):
  `ctui-daw-vst3`, the process a plugin lives in apart from the DAW,
  hosts VST3 over Steinberg's C API (`vendor/vst3_c_api`; no C++).
  `ctui-daw plugins [--rescan]` lists what's under ~/.vst3,
  /usr/lib/vst3, /usr/local/lib/vst3 (or $VST3_PATH): each bundle
  scanned by the helper in a process of its own -- every class made once
  for its buses, parameters and units -- so a plugin crashing or hanging
  at load fails only its own scan (killed after 20 s without a word);
  the results, failures too, cached in `~/.cache/ctui-daw/vst3.json`
  until the module changes.
- **VST3 plugins, played** (d6b; `src/engine/bridge.c`,
  `src/io/plugins/vst3host.c`, `src/io/plugins/vst3dev.c`, `src/vst3/hosting.c`): a
  scanned class is a device type made at run time (`vst3.<class id>`,
  the plugin's parameter ids its own), each instance a helper process of
  its own (`ctui-daw-vst3 host`) on a block they share (a memfd) and a
  control socket. A block is handed over synchronously -- inputs, notes
  and parameter changes at their offsets, the transport; the helper's
  answer back -- woken and waited for on a futex: no latency added, the
  same bits every time offline. Live, a block the plugin misses by its
  deadline goes without it (an effect's input passed, an instrument
  silent), the next one doesn't wait for it; a helper that's gone
  (crashed, killed) leaves the device that way. Its state (VST3's
  component and controller states) both ways; its values read back as
  it loads, so only what differs from its own patch is sent (the scan's
  defaults aren't one), and JUCE's 2080 "MIDI CC" stand-ins (from its
  IMidiMapping) are never sent as values -- only as live MIDI moves
  them (d6e): the MIDI track's CCs, mod wheel, channel pressure and
  pitch bend reach a plugin as its IMidiMapping says (a bend at rest the
  middle of its 0..1 stand-in), as they reach the built-in synth and
  sampler. `ctui-daw plugins` lists what each maps; `ctui-daw plugins
  --try NAME` plays one offline: a note or a sweep, its times and levels.
- **Windows VST3s, under wine** (`src/io/plugins/wine.c`, `src/vst3/*_win.c`):
  a wine prefix's `drive_c/Program Files/Common Files/VST3` is searched
  too -- `CTUI_DAW_WINE=PREFIX`'s, else `~/.cache/ctui-daw/winhost` when
  it's there (`CTUI_DAW_WINE=off`: none) -- and a bundle holding a Windows
  module is scanned and played by `ctui-daw-vst3.exe` (`make winhost`;
  beside ctui-daw, or `CTUI_DAW_VST3_EXE`) under wine in that prefix: the
  same bridge, its wakes on pipes (~7 us a round trip), no editor. Its
  helpers get an X display of their own, never the desktop's:
  `CTUI_DAW_WINE_DISPLAY=:N`'s, else an Xvfb ctui-daw starts the first
  time one's wanted and stops at exit (`xorg-server-xvfb`; NI's plugins
  die loading without a display, a load failing says so). `ctui-daw import --keep-plugins
  FL.zip DIR` keeps an FL project's Kilohearts and iZotope VST3s as
  themselves instead of ours -- the plugins and ours rendered from the
  same project, stem against stem (ctui-wm's notes/render-tests.md).
- **VST3 plugins in the DAW** (d6c1; `src/io/plugins/plugins.c`): the plugins
  known from the cache as ctui-daw starts (a project naming them
  loads), the rest scanned behind while the screen runs. The browser's
  Plugins place (ctrl+B) lists them Ableton's way -- Instruments /
  Effects, the vendor, the plugin -- and Enter puts one on: an effect
  after the focused device, an instrument on a track of its own. A
  plugin just added keeps its own patch: its values and state are read
  back from the instance the plan made (the scan's defaults aren't it).
  Live, exported or rendered from the command line, each instance plays
  in its own helper.
- **A plugin's panel** (d6c2; `src/ui/paramlist.c`,
  `src/ui/screen/param_view.c`), Ableton's Configure: its knobs are the
  parameters picked, in the order picked -- all of them for a plugin of
  32 or fewer until it's configured, none for a bigger one -- and `c`
  (or a click on the panel off its knobs) opens the list of every
  parameter, in sections by the plugin's units: typing searches (every
  word in a name or a section's), Enter puts one on the panel or takes
  it off, ← → move its value. Values are shown and typed in the
  plugin's own words ("-6.0 dB", "On"), asked over its socket once a
  value.
- **A plugin's own editor** (d6d; `src/vst3/editor.c`): `e` on a
  plugin's knob, or a click on the ⧉ at its panel's top edge (lit while
  it's shown), opens the plugin's own window -- an X11 one of its
  helper's, through XWayland (the only kind the plugins here draw into),
  floated at the plugin's size (fixed size hints: ctui-wm's WM and sway
  float such a window), resized when the plugin resizes itself; `e`
  again or the window's close button closes it. The helper serves the
  plugin's run loop (VST3's IRunLoop: its fds and timers; `src/vst3/
  runloop.c`) beside the DAW's requests, an editor open or not -- one a
  process, found on the editor's frame and on the host's context
  (IPluginFactory3::setHostContext: Serum 2 runs everything on that
  one, its window too) -- and keeps its controller told what the DAW
  sends the processor, so the editor shows the DAW's knob moves and
  automation.
  What's moved in the editor comes back as the knob would have: the
  model, an undo step a gesture, the automation recorded while armed;
  a preset the plugin loads itself is read back into the model (one
  undo step). `ctui-daw plugins --editor NAME [SECONDS]` opens one on
  its own (what its helper tells printed).
- **A plugin's state** (d6c3; `src/io/plugins/plugins.c`): saved with the
  project (its bytes in NAME/plugins/, a file named by them; files no
  longer named go at the next save) and inline in a preset, set back
  when either loads, its picked knobs too. Taken from the live instance
  before a save, a preset, an export, and before an instance goes (a
  device removed: an undo brings it back as it was). A project naming a
  plugin not installed here keeps it as a placeholder ("(vst3,
  missing)") with its state, saved back as it was -- and played once
  it's installed: a project opened (or a `.dawproject` imported) plays
  every placeholder whose VST3 is here, its `.vst3state` or
  `.vstpreset` read, its values read back from the instance; one the
  scan behind finds later too, while nothing's been edited yet. The panel's top edge
  shows a plugin's latency, or "✕ crashed" / "✕ didn't load": shift+C
  (or a click there) starts it again from the state it last gave.
- **The Arrangement** (`src/ui/arrange/arrange.c`, `src/ui/screen/arranger.c`),
  Ableton's: the tracks down (headers with meters, mute / solo, groups
  folding), time across (a ruler in bars and beats, a grid --
  adaptive, narrowest to widest, or fixed from 8 bars to 1/32, triplets
  (1/3 .. 1/48), snapping or not; the roll has its own -- its lines
  drawn), clips on the lanes in their track's colour,
  their notes drawn as dots, the playhead (followed), the cursor (the
  insert marker: play starts there), the loop; the selected track's
  devices under it. Clips move (onto other tracks too), trim from
  either edge (a window on their notes: trimmed notes come back),
  split, duplicate, appear and go; what a clip lands on is cut back,
  split or replaced, never overlapped. Tracks are added, grouped,
  renamed, deleted; every edit an undo step. Right-click menus on
  clips, lanes, headers, the ruler, the devices and the roll's notes;
  double clicks make clips and tracks, "+" adds tracks and devices.
- **Muted clips** (session 91; Ableton's clip activator): `0` or the
  clip's menu mutes / unmutes the clip at the cursor (an undo step); a
  muted clip is drawn grey, "(muted)", kept, copied, split and saved
  (`"muted": true`) as any, never played. FL's muted playlist clips come
  across so.
- **Audio clips** (`src/engine/clips.c`, `src/import/audio_clip.c`,
  `src/ui/screen/clip_view.c`), Ableton's with warping off: audio tracks
  (ctrl+T; ctrl+shift+T a MIDI one) hold clips of a sample that play at
  its own speed whatever the tempo, rendered into the track's buffer
  ahead of its effects. A file put on one from the browser (Enter, an
  audio track selected) is converted to the project's rate once, by
  c-µdsp's windowed sinc (120 dB, the passband to 20.7 kHz at 44.1), in
  pieces, into the cache (`~/.cache/ctui-daw/resampled/`; found there
  again), its waveform and length counted on the way; saving collects
  the copy into samples/. Clips stream past a head (`stream.h`), the
  slots claimed ahead -- the next clip, the loop's start, the playhead
  while stopped -- so a loop over a long take plays without a gap. They
  move, trim (their offset following, never past the sample's ends),
  split and paste as MIDI clips do, a cut edge getting a 4 ms declick;
  drawn as their waveform from a peaks pyramid, and opened (Enter) they
  show it as it sounds, with their gain and fades -- in kitty zoomed by
  ctrl+wheel or `-` `=`, shift+wheel or `[` `]` along it, `0` the whole
  clip, down to the samples themselves (`src/ui/detailpaint.c`,
  `src/ui/screen/detail_view.c`; a streamed clip's read from its file). In kitty the lanes are
  pixels (`src/ui/lanepaint.c`, `src/ui/screen/lane_view.c`): an image a
  lane, the waveform coloured by its bands (red highs, green mids, blue
  lows, a brighter RMS core) under the track's colour as a header, fades
  drawn, automation dragged by the pixel (snap off, or alt while
  dragging), grabbed within a few pixels, clips moved and trimmed the
  same way, their edges 6 px wide; elsewhere braille and cells.
  **Effects** (the sampler's Sample section's, in the clip's panel: a click
  or ↑ ↓; live and undoable, the file untouched): Rev plays the same
  stretch end to end -- a file of any length, the reader going backwards
  past the head --, trims, splits and warp markers working on as ever;
  Invert, Swap, Mono, and Norm to the whole file's loudest frame.
- **Warping** (d7; c-µdsp's `udsp_vsinc`, `src/engine/clips.c`),
  Ableton's Re-Pitch: a warped clip follows the song's tempo from its
  own BPM, sped up or slowed with its pitch, tempo changes included (a
  region per tempo segment, its position exact at its start). Read live
  through a varispeed windowed sinc (~100 dB; the kernel widened when
  faster, so nothing aliases), the same bits live, streamed, looped and
  exported. A loop put on a track (a file of 32 s or less) is warped at
  the BPM its length guesses (the power-of-two beats nearest 120) and
  made whole beats long; a longer file stays at its own speed. The clip
  view's Warp (on / off) and BPM (↑ ↓, shift a hundredth; * and /
  double and halve it); splits, trims and copies keep a warped clip's
  audio where it was. **Warp markers** (d7b) pin beats of a warped clip
  to frames of its file: between two the speed is what joins them,
  before the first and past the last its BPM's -- one added changes
  nothing until it's moved. In the clip view they're ▼ over the
  waveform: a double click (or m, at the playhead) adds one, a drag
  moves it (on 16ths; shift: free), alt+← → move the picked one (, and
  . pick), Del or a right click takes it out; each an undo step, saved
  with the project.
- **`.dawproject` import** (`src/import/dawproject/dawproject.c`, `zip.c`,
  `dawproject_file.c`; `src/engine/missing.c`): Bitwig's open
  interchange format -- what flp2bitwig's DawVert route makes of FL
  Studio projects, what Bitwig, Studio One and Cubase export -- read
  once into a project (the native format stays project.json). The
  tracks (nested ones as groups, the master), their volume, pan, mute
  and solo, the tempo and signature and their changes (linear points
  ramps, a meter change inside a ramp a point of it),
  markers (on the ruler), MIDI clips (nested clips flattened into the
  outer one's window, loops unrolled), audio clips (placed by their
  playStart, gain, fades; converted as d3d's are; their warps -- d7c --
  a warped clip: two its BPM, more its warp markers too, played
  Re-Pitch, a source that kept pitch reported), the
  spec's Equalizer / Compressor / NoiseGate / Limiter as EQ Eight and
  ours, every plugin (VST3, CLAP, VST2, AU, another DAW's built-in) as a
  placeholder keeping its name, id and state file (passing audio, or a
  silent instrument: "Serum 2 (vst3, missing)" on its panel); a VST3
  installed here is played instead (d6c4), its state read from the
  file's .vstpreset (`src/io/plugins/vstpreset.c`). What doesn't come across -- automation, sends, per-note
  expressions, a stretch past what a clip plays (8x) or its BPM's range
  (20 .. 999), a looped audio clip's repeats,
  the session view -- is a line of the report, saved as import.txt
  beside the project. From the browser (Enter on a `.dawproject`: a new
  folder under ~/Music/ctui-daw, opened) or `ctui-daw import`; every
  other command takes one as SONG too.
- **FL Studio import** (fl1-fl4; `src/import/flp/flp.c`, `flp_build.c`,
  `flp_file.c`; ctui-wm's notes/flp.md): an .flp, or FL's zipped
  package of one with its samples, read straight from its events --
  FL 25.2's three-byte event 172 and FL 26.1's 88-byte playlist items
  included -- into a project. The tempo and signature (and the
  playlist's signature changes), markers, a track per channel of the
  channel rack: the patterns placed on the first arrangement's playlist
  split into a MIDI clip per channel (windowed by an item's start
  offset; a layer's notes on each of its channels), an audio clip
  channel's clips on an audio track (from their offset in the sample,
  fades, gain; a stretched one a warped clip, its speed FL's; one played
  by a pattern's notes too, its sample on the sampler on a track of its
  own), muted items as muted clips, the
  instruments: a sampler channel's sample on the sampler (one shot, as
  FL plays it, unless it loops or its volume envelope is on; its root
  key), a VST3 a placeholder holding its FL state as a .vstpreset --
  played when it's installed here (Serum 2 comes back with its patch)
  --, a VST2 or one of FL's own a placeholder keeping its state. The
  mixer (fl2): an insert a group track holding the channels and inserts
  routed into it, one fed by a single channel flattened onto that
  channel's track, a bus only ever routed to beside somewhere else a
  return fed by sends; the slots its chain (placeholders as above, a
  slot off bypassed, a mix below 100 % an Audio Effect Rack of wet and
  dry -- one whose on switch or mix is automated too, a Utility in each
  chain carrying its level), the master's on the master; faders, pans, mute and solo, route
  levels, sends, a route past an insert's parent (FL sums every one
  that's on) a Receive at the start of that bus's chain (the master's
  too), a sidechain-only route keying the target's first effect that
  takes one (FL's curves guessed: 0 dB at 80 %, +5.6 dB at the top).
  Automation (fl3): each automation clip placed on the playlist lays its
  window of points onto the lanes of what it moves (several targets, a
  lane each) -- a channel's volume and pan, a fader (a flattened one the
  track's volume, the channel's level added in dB), a send, a plugin's
  parameter (a placeholder's by FL's index, moved onto the plugin when it
  loads), a slot's on switch or mix (its Utilities' gains, a lane each)
  --, its shapes through extra points (a single curve one of our
  bends, a hold a jump, the rest sampled and thinned; FL's tension
  formula guessed), the value held between clips; the tempo's clips onto
  the tempo map (60 + 120 x the value, ramps); a pattern's recorded
  values as steps. FL's own effects (fl4, `flp_fx.c`; DawVert's layouts,
  scales from it or the projects' defaults): Parametric EQ 2 as EQ Eight
  (a band pass and +-18 dB for it), Limiter as the limiter -- or the
  compressor in its compressor mode --, Reeverb 2 and Delay 2 as the
  reverb and the delay wholly wet in a rack at FL's separate dry and wet
  levels, Compressor, Soft Clipper (the saturator), Balance and Stereo
  Enhancer (a Utility: its gain and balance), Vocodex as the vocoder
  (`flp_vocodex.c`: the bus vocoding itself, its knobs by guessed units,
  the Soundgoodizer a limiter after it; a sidechained modulator our
  vocoder's modulator from its sidechain; two sidechains or its own synth
  kept placeholders); their automation by FL's index onto
  ours. Kilohearts' plugins (ctui-wm's notes/vst-replace.md
  v2-v3, `khs.c`, `khs_build.c`): their state's zip and state.json read --
  the module by its model's type, a Multipass' / Snap Heap's lanes and
  snap-ins, nested ones through --, Disperser, Limiter, Distortion and
  Convolver made ours (the disperser; the limiter with Utilities for its
  gains; the saturator; the convolver on the impulse from the user's
  Kilohearts folder -- Impulses/User/Kilohearts, by its factory path --
  or the sample its state carries), Gain a Utility, Dynamics our
  Dynamics (its slopes as ratios, its times' multipliers as ms by the
  measured laws, the power detector and its 2.9 ms lookahead); v4d's: Filter EQ Eight (a slope n
  as n 12 dB bands), Formant Filter EQ Eight exactly (its two formants a
  band each: a bell of Q's gain, or a 12 dB cut where Lows / Highs are
  off; measured under wine), Filter's band pass peaking at its Q (the
  output), Delay our delay (ducked, panned into its lines; a division
  we lack as ms at the song's starting tempo), Limiter ours at its
  release law, Chorus
  the chorus, Ensemble ours (measured: its voices, motion, spread and
  latency), Reverb the reverb (measured: its decay, damping, early
  reflections and mix), Stereo a Utility, 3-Band EQ
  EQ Three, Phaser and Flanger the Phaser-Flanger, Reverser, Frequency
  Shifter, Transient Shaper and Pitch Shifter ours (the last four the
  top-level kHs plugins too), Carve EQ our Graphic EQ (its curves,
  mode, mix as the amount, gain; measured); a module that's off
  bypassed; Multipass and Snap Heap as racks of ours (v4a: a Multipass'
  five bands a rack split at its frequencies, its lane 6 before them and
  7 after; a Snap Heap's lanes in series, those its routing links side by
  side; a lane's gain / pan its chain's, its mix a rack's dry / wet, its
  container's master -- a nested one's proxy -- its rack's dry / wet and
  gain; their macros our rack's, each modulation of a snap-in a mapping
  over its knob's travel), a snap-in we've no device for a placeholder
  inside (its model kept as a .json); the rest placeholders, reported. States kept twice under one
  name are numbered ("Kilohearts Resonator 2.json"). mda Overdrive (a VST2, its parameters as
  FL's wrapper keeps them) as the saturator on its root curve, mda's
  drive its dry/wet, an output past +12 dB in a Utility after it.
  Xfer's LFOTool (a VST2, its chunk read as the plugin keeps it) as an
  Audio Effect Rack whose drawn LFO moves a Utility's level -- its
  volume graph's gain over a cycle, LFOTool's curves and Smooth baked
  in, fitted into 32 points; synced or in Hz; retriggered once (Env) or
  on (Trig) by the notes of the FL MIDI Out channel on its MIDI port;
  its crossover split as the rack split into two bands at 12 dB at its
  frequency, the Utility in the band it ducks; its pan alone as the
  LFO on the Utility's pan. A duck (the volume alone, from its start,
  split or not) in a project with a kick becomes our **Duck** instead
  (session 91, the user's call): keyed by the kick's audio -- the
  outermost insert named "kick" that playing channels feed, else a
  playing channel named so; not on the kick's own path --, its curve the
  same fit, a cycle from each kick, nothing pumping where none plays. One
  with its filter, pan with the volume,
  MIDI gate / velocity / rate modes, swing, PWM or a graph's warp a
  placeholder, reported. iZotope's Ozone Imager 2 and Imager 1 (the
  VST2, or the VST3 wrapping it; their zlib'd JSON states, Imager 1's
  its own layout, its one stereoizer Imager 2's I) as a Utility: its
  band's width 100 + w %, its
  stereoize I our delay, II our diffuser, at its time; one with a switch
  off Ozone's defaults (mono, a bypass, more bands, a gain) a
  placeholder, reported. Ozone 11 Imager (the same JSON in up to four
  bands) as our Imager: its active bands' widths and splits, stereoize,
  Recover Sides and its gain; a band soloed or bypassed a placeholder.
  Ozone 11 (`flp_ozone.c`) as a rack of its modules in its chain's
  order: its Equalizer and Post Equalizer EQ Eights (a mid / side rack
  of two when the module works in mid / side; its bells, shelves and
  cuts by the laws measured: c-µdsp's matched shapes), a module off or
  neutral left out, its Dynamics our Multiband Dynamics LP (a mid / side
  rack of two the same way; the knee and Lim ratio by its laws), its
  Vintage Compressor ours (a mid / side rack of two Vintage
  Compressors), its Maximizer ours (a model of IRC IV), the rest
  (Clarity, Stabilizer, ...) an "izotope" placeholder each, passing
  audio; Ozone 11's Equalizer on its own (its state the same, one module)
  the same way. Xfer's SerumFX (Serum 1's effects, a VST2;
  `flp_serumfx.c`) as our **Serum FX** (`daw.serumfx`, measured through
  the plugin): its chunk's preset layout read (zlib; the parameters as
  floats, the rack's order, the compressor's off byte), the Distortion's
  Downsample (a plain hold, aliasing), the EQ's two shelves (RBJ's at
  Serum's Q law), the filter's Flg + (a feed-forward comb read through
  Catmull-Rom) or its Formant-I at the corpus' setting (five band-passes),
  Serum's mix law and its +-4 hold after each module, the master volume;
  anything else on keeps it a placeholder, reported. FL's Patcher (`flp_patcher.c`): its graph read -- a
  node per plugin, its state as a slot's, cables with their gains --,
  the cables at 0 and the plugins off the way from its input to its
  output left out, what's left an Audio Effect Rack with a chain per
  way through (side by side, a cable's gain its chain's volume), each
  plugin made as a slot's is; a plugin feeding two or fed by two a
  placeholder for the whole, reported. `ctui-daw import --live` plays
  FL's consolidated parts from their MIDI (`flp_live.c`): a render
  ("NAME (consolidated).wav") with muted pattern items under it -- its
  pattern's or its playlist track's name NAME -- is muted and they play,
  with the muted automation under them that moves only their channels
  or inserts on their way, and an insert on their way whose effects FL
  has off (so the render routed back through it isn't processed twice)
  has them on again unless a render still playing goes through it; a
  render with nothing under it plays as it was. What processed a render
  after it processes its parts too: the last of those switched-off
  inserts on their way is routed into the render's insert (ill's growls
  into [C] GROWLS' EQ and multiband); the render clip's gain and fades go
  where the parts meet its way, a Utility's gain lane at that insert's
  end (after a distortion chain, which would flatten them).
  `tools/frozen_census.py` lists the placeholders on the way of each part
  brought back.
  The samples found by their file
  name in the zip, else beside the .flp, else at FL's own path re-rooted
  (the drive FL saw mounted here: `C:\tekk samples\x.wav` below each
  folder the .flp is in, then with its leading folders dropped, never by
  the bare name). What doesn't come across yet -- the master's
  automation (no lanes there), the mixer's
  EQ and stereo separation, the other arrangements, slides and per-note pan / fine pitch /
  mod X Y, an audio clip's pitch and reverse, a stretch that keeps pitch
  (played re-pitched) -- is a line of import.txt. The same ways in as a
  `.dawproject`'s (the browser's Enter on an .flp or a zip holding one,
  `ctui-daw import`, SONG); `tools/flp_census.py` counts what a folder
  of projects holds (`--check`: the import under ASan on each).
- **The piano roll** (`src/ui/roll.c`, `src/ui/screen/roll_view.c`, `roll_edit.c`): a
  clip's notes under the Arrangement in place of the devices (Enter or a
  double click on the clip; shift+Tab switches, as Ableton's detail
  view): a keyboard down the left, the song's bars across, notes in the
  track's colour (darker when quieter, lit when selected, dim outside
  the clip), the clip's end, the velocities along the bottom. Notes are
  made and deleted (Enter at the cursor, a double click), moved,
  transposed, trimmed, resized, duplicated, quantized and their
  velocities changed, by keys or the mouse; what a note lands on gives
  way on its pitch (Ableton's rule); every edit an undo step. A drag
  from an empty spot is a rubber band (shift adds to what's selected);
  ctrl+C / X / V copy, cut and paste notes at the cursor, into any clip.
- **Moving things**: ctrl+alt+↑ ↓ or a drag of its name moves a track or the
  tracks selected, a group whole (a drag onto a group's lower half puts them
  inside; moved off its ends they leave it); returns stay last. alt+← → or a
  drag of its title moves a device along its chain, among its own: MIDI
  effects, the instrument, audio effects.
- **Notes chased**: playing or locating into a held note starts it there
  (at most 64 at once; not after a count-in, nor over a loop's wrap).
- **The browser's search**: / lists what's under the folder (from the places:
  under all of them), every word in a name or its folders, any case. Enter
  leaves the box for the results, / goes back to it, Esc or ← ends it.
- **A clip's name and colour**: its menu's Rename and Colour; empty or None
  and it follows its track again. Splits and copies keep them.
- **Projects** (`src/import/project.c`, `project_write.c`): a folder, NAME/project.json
  (readable, diffable JSON: tracks, groups, clips and notes, the tempo
  map, every device as its preset, sidechains, learned controllers),
  NAME/plugins/ (the plugins' states) and
  NAME/samples/, where each single audio file the project plays is
  copied when it's saved (Ableton's "collect"; SFZs and sample folders
  stay where they are, named by path). The same project writes the same
  file; read back, it renders the same bits; a missing file loads with
  a warning, its instrument empty but still named.
- **From another project** (the library, l1: ctui-wm's
  notes/daw-library.md; `project.c`'s `daw_project_import`,
  `project_outline.c`): the browser lists a project's folder as one (◈);
  Enter on it shows its tracks (a group's indented, the master last), →
  a track's devices, a rack's chains. Enter on a track brings it whole
  -- chain, mixer, clips, automation, takes, a group with its tracks --
  to the end (one undo step; frozen only at the same rate and tempo);
  its sends follow the returns by name (a return brought along takes
  them), a sidechain whose source stayed behind is dropped, said so.
  Enter on a device or rack builds it after the one in focus.
  `ctui-daw take FOLDER FROM TRACK...` does the same from the command
  line (tracks by name or index), FOLDER saved.
- **Track presets** (the library, l2; `daw_track_preset_*`): a track
  header's menu saves the selected tracks' sound -- chain, mixer, colour,
  a group with its tracks, sends by the returns' names, sidechains among
  them; no clips, automation or freeze -- as
  `presets/tracks/NAME.json`. Enter on one in the browser's Presets adds
  its tracks at the end (a send to a return not here: said so). Samples
  and a placeholder's state stay where they were (paths whole).
- **The Library** (l3-l5; `src/import/library.c`, `library_vary.c`,
  ctui-wm's notes/daw-library.md): the browser's Library place, or
  `ctui-daw library scan|list [--kind tracks|racks|runs|devices] [ROOT]`,
  ranks what recurs through the projects folder -- each track's chain,
  rack, device and run of 2-8 effects in a row, hashed as Merkle trees
  (exact, shape), kept per project by project.json's mtime and size in
  `~/.cache/ctui-daw/library.json` -- by projects x log2(1 + devices);
  a shape in two projects or more is a candidate, its exact hashes its
  variants. `r` scans; Enter brings a candidate in (a run: as a rack), →
  shows where it's used. `s` (`ctui-daw library save N NAME`) saves the
  most common variant as a preset with what varies on macros: parameters
  that move together share one, frequencies are compared octaves aside
  and become notes (the macro named Key, stepped in semitones, shown and
  typed as notes, at least an octave of them), a one-off tweak stays at
  the common value; effects not in a rack get one round them.
- **Packages** (`src/import/pack.c`; FL's zipped package as a
  .tar.gz): `ctui-daw pack FOLDER` writes FOLDER.tar.gz beside it --
  NAME/project.json, samples/, plugins/, every file but dot files --,
  any tar reads it (ustar, pax past 255 bytes; gzip members of 512 KiB,
  ctui's deflate or stored, each one's length in its extra field so the
  reader goes member by member). `ctui-daw unpack` and SONG read it back
  (a package as SONG: unpacked into the cache for `render` / `play` /
  `tree`; on the screen into the folder beside it, then that folder's
  the project). Nothing outside the folder is written (no absolute
  paths, no "..", no links). `tools/fl_convert.py SRC [DEST]` imports a
  folder of FL projects (.flp, FL's zips; FL's Backup/ autosaves left
  out) into DEST (the projects folder by default), SRC's subfolders
  mirrored, each zip's also packed beside it; a log per project in
  DEST/.convert/. `tools/flp_verify.py FILE|DIR...` holds an import
  against FL's own file, read on its own (channels, inserts, slots,
  routes, the playlist): every slot a device in FL's order, off / mix
  as FL has them, every route that sounds (a parent, a send, a
  Receive), sidechains keyed, channels on their insert, muted where FL
  has them off, a clip per item; and project.json saved again the same
  text (`ctui-daw import --map MAP` writes which track and device each
  insert, slot and channel became).
- **The Projects view** (ctrl+O; `src/ui/projects.c`,
  `src/ui/screen/projects_view.c`): the projects folder
  (config.json's `"projects"`, ~/Music/ctui-daw by default) a row each
  -- a project's BPM, length, tracks, size, when it was saved and
  whether its package is up to date (✓, "older" once it's saved since);
  a package alone; a folder of projects as a group (Enter / → in, ← /
  Backspace out). Enter opens one behind (the song plays on; unsaved
  changes ask once); a package alone is unpacked into the folder beside
  it first. `p` packs the project under the cursor (behind), `s` sorts by
  date or name, `r` reads the folder again. `ctui-daw` without a song
  opens on it when there are projects. ctrl+S's first folder and
  Export's default are under the projects folder too.
- **Undo** (`src/engine/edit.c`): every edit is a command of reversible
  steps -- data touched before it changes, devices / chains / tracks /
  clips put in or taken out (never freed while an undo can bring them
  back, so a device comes back as itself and its instance plays on); a
  knob's turns in one gesture are one step. ctrl+Z, ctrl+shift+Z /
  ctrl+Y; the last 500 kept.

- **Macros** (`src/engine/control.c`), Ableton's: every rack has eight
  beside its selector, each moving any number of knobs inside the rack
  between a min and a max of their own (inverted when min > max; a
  cutoff sweeps logarithmically, as its knob turns), through racks in
  racks and onto the rack's own selector. On the screen (the keyboard
  off): `g` puts the focused knob's device into a rack of its own, `1`
  to `8` the knob onto that macro (again: off it; tagged `M3`), `r`
  types the range. A macro's change fans out on the realtime side.
- **Modulators** (d13, Kilohearts' Multipass on our racks): every rack
  has eight (`src/engine/modulator.c`) -- an LFO (sine, triangle, saws,
  square; free in Hz or synced to a division, phase, unipolar) or a
  random one (a new value every turn, held or gliding) -- one value for
  the whole rack, worked out every 32 frames. A route adds a
  modulator's value times its depth (-1..1 of the knob's travel) to a
  knob inside the rack, or to the rack's own (a macro, the selector, a
  split point, another modulator's rate); the knob, its lane or its
  macro still set where it sits. Saved with the rack. On the screen
  (d13b) a strip on the rack's panel: "+ Mod", the view's ✥ dragged onto
  a knob, the knob's menu for depths, alt+drag on the knob a depth, the
  dot on its ring where the modulators have it now. An envelope (ADSR,
  each segment's slope) started by the rack's notes; an LFO's shape
  drawn by points in the LFO editor (its view's menu, or E). An LFO's
  retrigger (off / on / once): on, back to its phase at every note the
  rack hears; once (LFOTool's Env), then a cycle and held at its end
  until the next note.
- **Splits** (d10d, Kilohearts' Multipass on our racks): an Audio
  Effect Rack's menu (Split) gives its chains each a part of what comes
  in -- Bands (a chain a band, up to five, Linkwitz-Riley crossovers
  summing flat; the split points knobs, automatable, a macro's), Mid /
  Side (each part in both channels, decoded on the way out), Left /
  Right, or Bands at 12 dB (the same at Linkwitz-Riley's second order:
  LFOTool's split); the chains past the parts get nothing. A rack's menu adds and
  deletes chains.
- **Dry / wet and gain** (Kilohearts' containers; ctui-wm's
  notes/vst-replace.md v4b): an Audio Effect Rack's Mix group -- its
  chains' sum against what came in (the dry delayed to meet chains with
  latency) and a gain after, both automatable, a macro's or a
  modulator's to move; at 100 % and 0 dB the same bits as before.
- **MIDI learn**: `l`, then a controller -- a CC (a 14-bit pair n / n +
  32 too) or a note (it toggles between min and max) -- onto the
  focused knob, Tab to the next; `Del` forgets it. A learned controller
  is its knob's alone (the instruments don't get it) and acts in the
  same cycle it arrives.
- **Presets** (`src/import/preset.c`): a device or a whole rack (chains,
  zones, mixers, macros and their mappings) as JSON by parameter id
  under `~/.local/share/ctui-daw/presets/<type>/` -- `w` saves the
  focused knob's device (a rack's own knob: the rack), the browser's
  Presets loads one onto a device of its type, after the focused one
  (an effect) or onto a track of its own (an instrument); the
  browser's Factory place has the ones that come with ctui-daw
  (`presets/` beside the binary, or `$CTUI_DAW_FACTORY`). A sampler's
  SFZ, folder or file is loaded again by its path; a plugin's state is
  in the file (base64).
- **The monitors** (`src/engine/monitors/`, the screen's half
  `src/ui/monitor.c`, `monpaint.c`): devices that show what passes through
  them and leave it alone to the bit, anywhere an effect goes, racks too;
  no latency, no tail, they don't sleep. **Loudness Meter**: EBU R128's M,
  S and I, LRA, true peak and the maxima, the history against a target;
  counts while playing (or always), forgets at Play (or a click on it).
  **Spectrum**: Wave Candy's -- bars, a waterfall or both, over a piano
  on the log-frequency axis whose keys light with what's sounding (the
  song's key marked), by channel (L+R, L, R, mid, side), tilt, floor,
  release, freeze; two FFTs, the second at a quarter of the rate for the
  low notes. **Notes & Key**: the root under the harmonics, the chord, the
  key (over its memory, 20 s), the strongest notes with their cents, the
  twelve pitch classes. **Oscilloscope**: locked to the pitch or free over
  a time. **Vectorscope**: the phosphor, correlation, width, balance.
  Loudness is measured on the realtime thread (every frame counts); the
  others only copy their block to a ring there, their analysis runs on
  the UI side while they're on screen. In kitty with a look they're
  images in the cells; else half blocks.
- **The effects** (`src/engine/effects/eq8.c`, `dynamics.c`, `effects.c`;
  their DSP c-µdsp's), Ableton's: EQ Eight (eight bands: cuts at 12 and
  48 dB, shelves, bell, notch, band pass, a matched bell; +-18 dB; scale, output), Compressor (soft knee,
  peak or RMS, makeup, dry / wet, lookahead), Gate (return, hold,
  floor), Limiter (a lookahead brickwall: nothing past the ceiling;
  its release ours -- the gain back toward unity -- or Kilohearts'
  Limiter's, measured -- the level released toward the input's, a 2 ms
  lookahead),
  EQ Three (`eq3.c`, v4d2: a DJ mixer's three bands at two
  Linkwitz-Riley splits, a gain and a kill each),
  Graphic EQ (`graphiceq.c`, Kilohearts' Carve EQ's, measured: 31
  matched bells a third of an octave apart, their gains solved so the
  response passes through the curve drawn -- +-16 dB a band --; two
  curves, L / R or M / S; an amount scaling them in dB, an output; zero
  latency), Imager (`imager.c`, Ozone 11 Imager's, measured: up to four
  bands at linear phase -- Linkwitz-Riley's magnitudes, 8 ms late --,
  each band's side scaled by its width, stereoize adding its mid past 0
  %, recover turning what a narrowed band takes off its side a quarter
  behind into the mid, 17.5 ms later still; c-µdsp's partitioned
  convolution), Multiband Dynamics LP (`mbdynamics.c`, Ozone 11's
  Dynamics', measured: up to four bands split as the Imager's, 8 ms
  late; each a compressor -- a quadratic knee, the peak over ~5 ms held
  or the RMS, the reduction smoothed in dB -- with a second knee, Ozone's
  "Lim" stage, smoothed apart; a gain and a mix a band; mix, output),
  Vintage Compressor (`vintagecomp.c`, Ozone 11's, measured: a feedback
  design -- the detector reads the output through a high pass, a bell
  and a shelf -- with an analog peak detector that leaks, so a steady
  level reads short of itself; sharp / balanced / smooth; an auto gain
  from the input's and the output's levels), Maximizer (`maximizer.c`,
  Ozone 11's in IRC IV as a model fitted to it: a lookahead limiter a
  channel each, partly linked, the lows turned down about twice as far
  as the highs, a soft clip at the ceiling; gain and ceiling), Serum
  FX (`serumfx.c`, Serum 1's effects as measured: the Distortion's
  Downsample hold, the EQ's shelves, the filter's Flg + comb or a bank of
  five band-passes, Serum's mix law, each module's output held to +-4),
  Delay (synced or ms, linked or not, ping-pong, a band in the
  feedback; times glide like tape; the wet ducked under the input and
  panned -- balanced, or into the lines as Kilohearts' --, Kilohearts'),
  Chorus (chorus, ensemble, vibrato),
  Kilohearts' Ensemble (`ensemble.c`: up to 16 voices wandering 12 ms
  either side of a 16.33 ms centre -- its latency --, in mirrored pairs
  or each its own way; detune their pace, spread an equal-power lean),
  Phaser-Flanger (`phaser.c`, v4d3: allpass pairs swept round a
  frequency, or a swept delay -- or a barberpole's two taps scrolling
  without end; feedback, the LFO's phase between the sides; Kilohearts'
  too: second-order stages, a triangle LFO, the barberpole as a
  frequency shift),
  Vocoder (`vocoder.c`: Ableton's -- a noise, external, modulator or
  pitch-tracking carrier, enhance, unvoiced, 4-100 log bands, bw,
  precise / retro, gate, formant, depth, attack / release, mono /
  stereo / L/R -- then Vocodex's: the bands' order, hold, freeze,
  unison voices shifted and panned, the modulator and carrier passed
  through, added noise; its modulator from the main input or the
  sidechain (the inputs swapped); c-µdsp's bank and follower),
  Saturator (soft, hard, fold, tube, root -- mda Overdrive's; off, 4x
  or Kilohearts' Distortion's oversampling and filters), Kilohearts'
  Bitcrush (rate, bits, ADC / DAC, dither, quantize) and Reverb (`reverb.c`, an 8-line FDN:
  predelay, size, decay, damping, diffusion, modulation, width, low and
  high cut; Kilohearts' too: equal-power mix, a shelf's dB a second,
  the tail's level, its early reflections); Kilohearts' Disperser (up to 128 allpasses: amount,
  frequency, pinch, spread, dry / wet) and Multiband Dynamics (three
  Linkwitz-Riley bands, each pulled down above a threshold and up below
  another; amount, time, an OTT factory preset) and Dynamics
  (`updown.c`, v4c, Kilohearts': one band pulled down above its high
  threshold, up -- or expanded down, a ratio under 1 -- below its low
  one, a soft knee round both; in / out gain, attack, release, peak,
  RMS or power -- Kilohearts' own detector, measured: the channels' mean
  square, its level smoothed, held at -68 dB --, a lookahead, mix), Reverser (`reverser.c`, v4d4: each slice -- synced or ms --
  the one before it backwards, crossfaded), Shifter (`shifter.c`,
  v4d5: every partial moved by Hz through an IIR Hilbert pair; ring,
  wide), Transient Shaper (`transient.c`, v4d6: onsets and tails raised
  or lowered by followers' gaps; speed, pump, clip) and Pitch Shifter
  (`pitchshift.c`, v4d7: two taps sweeping a grain, faded; jitter);
  Utility (`utility.c`,
  v1, Ableton's: the input's channels -- left, stereo, right, swapped
  --, either side's phase, a DC filter; width 0-400 % or mid / side,
  mono, bass mono below a frequency through a Linkwitz-Riley crossover;
  gain to +35 dB, -70 its silence, balance, mute; the switches
  crossfaded; a linear level, 0-100 %, gliding a modulator's tick
  only, so a rack's LFO moves it as drawn: LFOTool's ducks, v6a;
  stereoize, Ozone Imager 2's, v6b: the mid added to the side through a
  delay or a velvet-noise diffuser -- c-µdsp's -- over 1-20 ms, as much
  as the width is past 100 %; a pan, -100..100 %, LFOTool's law --
  unity at the centre, +3 dB the side panned to --, gliding a
  modulator's tick like the level). Every other knob glides 20 ms (the
  stereoize time steps, its taps drawn anew); the same bits at any
  block size and on every build.
- **The Convolver** (`src/engine/effects/convolver.c`; d12; Ableton's Hybrid
  Reverb's convolution half, Kilohearts' Convolver): a signal through
  an impulse response (WAV / FLAC: mono, stereo, or four channels as
  true stereo -- LL, LR, RL, RR), with no latency: its first 64 taps
  direct, then c-µdsp's partitioned convolution in partitions of 64 up
  to 512, of 512 up to 4096 and of 4096 after (d12b; the third stage
  since session 50: a long tail ~1/3 the CPU). The response's knobs -- stretch
  (longer and lower or shorter and higher, Kilohearts' Stretch: one
  resampling from the file's rate, 25-400 %), pitch (+-24 semitones,
  its length kept: c-µdsp's phase vocoder first), start, end, attack,
  decay, fade out (the last share down to nothing, a line), reverse,
  feedback (+-100 %: what comes out sent back in through the predelay
  -- Kilohearts' resonators --, baked into the response by c-µdsp's
  irfb, its gain over the response's loudest frequency so it always
  rings out; to -90 dB, 30 s at most), tone (+-100 %: a tilt, two
  shelves round 1 kHz at +-6 dB, before the feedback so inside its loop
  -- Kilohearts' Convolver's Tone; its curve a guess until FL's render)
  --
  make it again when a drag ends (a new instance: not automatable); a
  file's loudness is normalised away. Live: predelay (gliding), the
  wet's width, low / high cut (off at their ends), gain, dry / wet.
  Its picture on the panel draws the response as kept; clicked, the
  browser opens at the Impulses folder. A response is loaded onto a
  focused Convolver from the browser (an undo step), and a file under
  Impulses opened makes a Convolver after the focused device; saved
  into the project's `samples/` as a sampler's file is.
- **Impulses** (`src/engine/effects/irgen.c`, `src/import/impulses.c`): Serum
  2's way, `~/Documents/ctui-daw/Impulses` (`$CTUI_DAW_IMPULSES`
  instead) -- `Factory/` generated at the first start (rooms, halls and
  a true-stereo one, a cathedral, plates, a spring, guitar and bass
  cabinets, a gated one, a flutter tunnel: 17 FLACs, 4.8 MB, the same
  samples everywhere; none overwritten), `User/` yours; the browser's
  Impulses place. `ctui-daw impulses` writes the missing ones.
- **MIDI effects** (`src/engine/midifx/arp.c`, `midifx.c`; d11), Ableton's
  seven: the Arpeggiator (18 styles, synced to the tempo map's ticks or
  free, gate, hold, offset, repeats, retrigger on a note or a beat,
  transposed steps in semitones or the song's scale, a velocity decay),
  Chord (six shifts, their velocities, strum with tension and
  crescendo), Note Length (a time or a division, from the note on or the
  note off), Pitch (in the song's scale too; a range blocked, folded or
  limited), Random, Scale (the song's key or one picked) and Velocity
  (drive, compand, ranges, clip / gate / fixed). They go ahead of a MIDI
  track's instrument (and a rack chain's, its zones first); the plan
  runs them first each block, their notes on to what follows at their
  frames. A note's off follows its on whatever moved in between. A MIDI
  Effect Rack runs chains of them side by side (zones, the selector,
  macros, mute and solo), every chain's notes merged into what follows;
  an empty chain passes what it takes.
- **Sidechains**: devices declare buses (VST3's main / aux, device.h);
  the compressor's and the gate's aux input takes another track's audio,
  after its devices (heard or not: a muted ghost kick keys) or after its
  mixer, the source built ahead of the device in the same block (a loop
  refuses to build).
- **Receive** (`daw.receive`, `src/engine/effects/receive.c`): another track's
  audio (its sidechain input) summed into the chain at a gain -- what an
  FL insert routed to two buses becomes on the second one.
- **Duck** (`daw.duck`, `src/engine/effects/duck.c`; c-µdsp's `fx/onset.c`): a
  sidechain ducker keyed by a track's audio: each onset there (over the
  threshold, a 6 dB jump over what it had been doing, the guard's ms
  after the last) plays its curve once -- a division synced, or ms --,
  its gain the curve's level times the depth; before the first onset and
  after a cycle it rests at the curve's end. The curve is points, drawn
  in the LFO editor (its view on the panel); by default silence back to
  unity, steep first. Sample-accurate, no latency.

- **The sampler** (`daw.sampler`, `src/engine/instruments/sampler_device.c`): a
  keymap of regions (SFZ's model: key and velocity ranges, roots, tune,
  volume / pan, loops -- continuous, sustain, one-shot -- round robins,
  random layers, release triggers, chokes), up to 64 voices, a cubic
  resampler (c-µdsp), an amp envelope, a filter; the same bits at any
  block size and on every build. Its Sample section works on the sample
  live and leaves the file alone: reverse (taken at a note's start,
  offset and loop mirrored), invert, swap sides, mono, normalize, fades
  in and out in the sample's own time. One file is kept whole up to ~3
  minutes; a streamed sample reverses and normalizes over its head.
- **The granular** (`daw.granular`, `src/engine/instruments/granular.c`):
  Phase Plant's and Serum 2's idea as an instrument of its own. One
  sample read whole; up to 16 voices, each a cloud of up to 64 grains
  (c-µdsp's `synth/grain.h`). Source: position, scan (1 the sample's
  speed, 0 frozen, negative backwards), spray, direction. Grain: timing
  (rate: density in Hz; note: the train at the note's frequency, tonal,
  transpose moving its formants; beat: a division of the tempo), jitter,
  length, window (hann, triangle, tukey, perc, swell). Sprays of pitch
  (free, semitones, octaves), pan, level. A grain's level follows its
  overlap, so density moves the texture and not the loudness. An amp
  envelope, a filter; a second envelope and two LFOs through an
  eight-row matrix (drag a source onto a knob). Add it from the
  instruments' picker, focus it and Enter a sample in the browser, or
  click its waveform; the spray's stretch is lit, the position marked.
  800 grains, stereo and filtered, take ~24 % of a core.
- **Instruments from SFZ and folders** (`src/import/sfz/sfz.c`, `folder.c`):
  our own parser for an SFZ subset (includes, defines, the
  global/master/group/region levels), and a folder of samples read by
  its names ("v3", "rr2", "#4", note names, numbers) -- one sound across
  the keys with its roots from the files' smpl chunks or found by ear
  (YIN), or several sounds as a kit on General MIDI's notes.
  `ctui-daw map FILE.sfz|FOLDER` prints what one becomes.
- **Streaming from disk** (`src/engine/stream.h`, `src/io/streamer.c`):
  every sample's first ~1.4 s in memory, the rest read ahead by a thread
  into the voice's ring (a piano of 88 long notes in ~46 MB, not ~500);
  the offline render pumps the reader between blocks, so a render is the
  same bits as with every sample whole.
- **The drum rack** (`daw.drum_rack`): pads that take one note each and
  play it as C3 (Ableton's receive / play), choke groups (the hats), a
  4-wide pad grid on the screen; a kit folder becomes one.
- **The browser** (ctrl+B): places (home, ~/Music and the config's),
  folders, a preview (space), Enter loads a sample onto the picked pad
  or as a track, an SFZ as a track, shift+Enter a folder as an
  instrument or a kit.
- **Decoders** (`src/io/decode/`, ctui-mus's): WAV (and its smpl chunk),
  AIFF, FLAC, MP3, Ogg Vorbis / Opus, and Vorbis inside a WAVE (FL
  Studio's packs).

- **MIDI in** (`src/io/pw_midi.c`, `src/engine/midi.c`): a PipeWire MIDI
  port of the screen's that links itself to every MIDI keyboard the
  system has (USB through the ALSA bridge, Bluetooth MIDI; not Midi
  Through) as they come and go. Notes play the selected track at their
  frames inside a cycle, the sustain pedal (CC 64) holds them, CC 120 /
  123 end them; MIDI 1.0 bytes and UMP (MIDI 2.0's velocities too). The
  transport bar names the keyboard and flashes with what it sends; the
  piano strip lights its notes.
- **The screen** (`ctui-daw [SONG]`; `src/ui/`): the transport, the
  Arrangement, the selected track's device chain as
  knobs drawn in the look (KNOB, ctui's; text bars without kitty or a
  look), racks Ableton's way (the chain list beside the devices, the
  chain shown inside the rack's frame), the track's mixer (a fader, a
  pan knob), and the computer keyboard played into the track, a piano
  strip showing what it holds. Without a song it opens a starter
  project (the synth into a delay, a rack layering two chains).
- **The synth** (`daw.synth`, `src/engine/instruments/synth.c`): up to 16 voices
  (stealing the quietest released, then the oldest held) or one, mono
  or legato, with glide; two oscillators, the first a 2-operator FM
  carrier; a zero-delay-feedback filter (low, band, high, notch) with
  its envelope and key tracking; amp and second envelopes; two LFOs,
  free or synced to the tempo; a sixteen-row modulation matrix (LFOs,
  the envelope, velocity, key, mod wheel, pressure onto pitch, amp and
  nearly any knob -- levels, cutoff, resonance, FM, the envelopes'
  times, the LFOs' rates, volume, the rows' own amounts). On the panel,
  Serum's way: the LFOs' and Env 2's shapes drawn in their groups, a
  drag from one onto a knob a row onto it, the rows a table after the
  knobs, a modulated knob ringed with its sweep; an LFO's own shape drawn
  by points (up to 32, curved segments) in an editor under the
  Arrangement. Pitch bend, the mod wheel and pressure
  come from MIDI as its parameters (VST3's way); its DSP is c-µdsp's.
  The same bits at any block size and on every build.
- **FM** (`daw.fm`, `src/engine/instruments/fm.c`; d8, after Ableton's Operator):
  four operators A-D through eleven algorithms (from D > C > B > A to
  all four side by side), each a wave -- a sine, saws and squares of 3
  .. 64 harmonics as band-limited tables (c-µdsp's `wtab.c`: nothing
  folds back high up) and their digital ones, a triangle, 4- and 8-bit
  sines, noise, a user wave of 64 partials -- at a ratio (0.5, 1 .. 48,
  fine in thousandths) or a fixed frequency, its level by velocity and
  key, its own feedback, its phase (retriggered or free); each its own
  envelope (c-µdsp's `openv.c`: initial, peak, sustain levels, slopes,
  none / loop / beat / sync / trigger); 16 voices or one (mono, legato),
  glide, spread (two detuned copies left and right), transpose, time
  (every envelope x0.1 .. x10). Over the voice (d8c): the synth's filter
  (low, band, high, notch) with an envelope of Operator's shape, key and
  velocity; a pitch envelope on the operators it's switched on for; an
  LFO per voice (retriggered, or joining a free-running one; synced to
  the tempo or not); an eight-row matrix as the synth's (the LFO, both
  envelopes, velocity, key, wheel, pressure onto pitch, the levels,
  feedback, cutoff, resonance, the envelopes' amounts, the LFO's rate,
  volume, the rows' amounts; dragged from their drawn sources onto the
  knobs). Seven factory presets (`presets/daw.fm/`: an electric piano,
  a bell, a bass, brass, a pad, a pluck, a kick). Its panel draws the
  algorithm, each operator's wave and envelope in their groups (d8d);
  a click (or E on a knob) opens its view: the algorithm as boxes and
  lines, an operator picked in it, its envelope dragged by its corners
  (alt: a segment bent), its 64 partials painted -- the filter's and
  the pitch envelope picked the same way. The same bits at any block
  size and on every build; ~4 % of a core at 16 voices of four
  operators.
- **The model** (`src/engine/model.h`): tracks in arranger order, group
  tracks that sum their children (nesting), a device chain per track
  with a mixer (volume, pan, mute, solo), racks holding parallel chains
  with zones (key, velocity, chain selector), racks in racks.
- **The plan** (`src/engine/plan/plan.h`): the model compiled into a flat
  list of buffer operations and note routes, all memory allocated up
  front; rendering it allocates nothing and recurses nowhere (the
  realtime thread's from d1). Mute and solo the Ableton way, and live:
  what isn't heard (muted, not soloed, outside its rack's selector) is
  still processed at gain 0, gliding out and back in 20 ms with its
  tails ringing on; sends turned on from off, a rack chain's fader, pan,
  mute and solo, and the selector move without a new song.
  Latency is compensated over the whole graph (Ableton's): where a
  device's latency (a lookahead, a plugin's) makes one path later than
  another -- tracks into groups, sends and returns, sidechains, a rack's
  chains -- the earlier one is delayed to it, the delay lines kept
  across edits; an export starts on the song's first frame, the
  playhead shows what's heard, the click and recorded takes line up.
  A latency changing while it plays -- a lookahead switched, a plugin's
  restart (VST3's kLatencyChanged: the helper restarts its processing)
  -- builds the song again for it, the delay lines resized keeping what
  they hold. Reduced latency when monitoring (Ableton's option, off by
  default; a track header's menu, saved with the project): an armed
  track, or an audio track on In, isn't delayed to the others live.
  Each device's latency shows on its panel's edge, each track's and the
  song's on the Mixer.
  Freezing (Ableton's; a track header's menu): Freeze track renders what
  its devices give -- before its fader, heard or not -- from the song's
  first frame with its tail (Freeze tail: until it's quiet or as long as
  its devices say, or 1 .. 16 s) in a box that Esc cancels; frozen, it
  plays that file instead of its devices (out of the plan: no CPU), its
  clips icy and locked, its devices greyed and locked, ❄ on its header
  and strip, its fader, pan, sends, mute and solo live. Unfreeze track
  thaws it; both are undo steps, the file saved with the project.
  Flatten track (a frozen one's) makes it an audio track of its file,
  its devices gone; Bounce to new track renders a track or a group the
  same way onto a new audio track under it (its volume and pan, no
  sends), the original left as it was. The file is laid out as clips on
  the original clips' ticks -- a piece a run of them, into the gap after
  it while it's loud -- to the frame what it played.
- **Time**: 960 ticks a beat, the tempo an exact rational (no drift at
  any length); notes start on their exact frame whatever the block size.
- **Devices** (`src/engine/device.h`): an ABI shaped after VST3's
  processor -- notes and parameter changes at their frames inside
  process(), the transport context, latency and tail -- and a parameter
  model (stable ids, linear / log / list scales, a knob's 0..1, text
  both ways, groups and short names for the panel); devices glide their
  own parameters; MIDI controllers map to parameters (IMidiMapping).
- **Time**: a tempo map (points, a meter per point: 3/4, 6/8, 7/16 --
  the metronome counting the meter's beats) over the same exact
  rationals; a point steps or ramps to the next one (linear in BPM,
  played as exact steps every 128th note, each its middle's tempo:
  every tick still one exact frame, a ramp within a frame of the
  curve); the tempo dragged, wheeled or typed on the transport, a
  change from any bar (the ruler's menu), the tempo lane, every one an
  undo step.
- **The song's key** (`src/engine/scale.c`, Ableton 12's): a root and
  a scale (15 of them); the piano roll shades what's out of it and,
  locked, keeps the cursor, moves (by degrees) and new notes in it;
  notes fitted to it.
- **The offline render** (`src/engine/render.h`): start to end plus a
  tail, faster than realtime (two minutes of the fixture in 38 ms).
- **The realtime engine** (`src/engine/engine.h`): a song (plan + score)
  handed to the realtime thread by pointer through a command ring, the
  old one handed back to be freed; device instances kept across edits
  (a delay's tail, a held note survive); play / stop / locate, a loop, a
  metronome on the tempo map, peak and RMS meters per track, the state
  out through a seqlock. It plays a song to the offline render's bits,
  edits swapped in mid-play included. The realtime side never
  allocates or locks: the suites run it with the allocator and the
  mutexes wrapped (`tests/rt_guard.h`).
- **Drivers** (`src/io/driver.h`): PipeWire -- one node, duplex (a
  `pw_filter` with two output and 16 mono input ports: what's played and
  what's captured in the same cycle), linking itself to the default sink
  (following it) and to the source channels the tracks' inputs name; a
  small quantum asked for only while playing or monitoring, the
  desktop's given back when stopped; the latency the graph reports, both
  ways; FTZ / DAZ on its thread -- and a null one (the tests; one silent
  source).
- **Inputs** (d4a; `src/ui/inputs.c`, `src/ui/screen/input_view.c`): an
  audio track's input -- a source's channel or stereo pair (Ableton's
  "Audio From"; a new track takes the system's default source's 1/2) --,
  its arm (exclusive, ctrl+click for more) and its monitoring, In /
  Auto / Off, Ableton's: on the track header's second row (● Auto 1/2
  Scarlett 2i2), ctrl+shift+R / O / I. An armed track's meter shows its
  input. Saved with the project.
- **Recording** (d4b; `src/engine/capture.c`, `src/io/recorder.c`,
  `src/ui/record.c`, `src/ui/screen/record_view.c`): F9 (or a click on
  the transport's ●) records the armed tracks -- stopped, from the next
  play (after a count-in, shift+F9: off / 1 / 2 bars); playing, from
  then on; F9 again or a stop ends the take. The realtime side copies
  each armed track's input into a ring, a thread of its own writes it
  out as 32-bit float WAVs (the project's `samples/recorded/`, or
  `~/.local/share/ctui-daw/recorded/` before it's saved), and the take
  lands as clips where it was played to: shifted by the latency the
  graph reports both ways plus a manual offset (`record_offset_ms` in
  `~/.config/ctui-daw/config.json`, from `ctui-daw latency`). Over a
  loop each pass is a clip, the latest on top (d4d makes them takes);
  punch (ctrl+F9) keeps only what's inside the loop brace. Auto
  monitoring hears the input while recording; the take shows red on its
  lanes as it grows. One undo takes it back (the files stay).
- **MIDI recording** (d4c): a MIDI track arms too (● on its second
  row, "All ins"), and an armed one takes the keyboard and MIDI in
  whatever's selected; with no track armed the selected MIDI track
  records (Ableton's auto-arm, its ● lit). The engine notes what it
  played live as heard -- the sustain pedal's release ending a note --
  at the tick the performer heard (the graph's out latency back); the
  notes go into the clip under them, merged with what's there
  (Ableton's arrangement overdub), or a new clip across what was
  played -- over a loop, one clip for every pass. Punch keeps the notes
  starting in the brace. **Step input**: stopped, the track armed, the
  piano roll open, a note played goes in at the cursor a grid step long
  and the cursor steps on once the chord is let go.
- **Take lanes** (d4d, Ableton 12's): a loop recorded puts each pass on
  a take lane of its own under the track ("Take 1", "Take 2", ...), and
  a take over clips first keeps those clips on a lane; the track's own
  lane plays the newest pass, as before. ctrl+alt+U shows or hides them;
  ↑ ↓ walk through them. **Comping**: Enter (or a click) on a take puts
  that take into the track where it lies, ctrl+Enter a grid step of it
  (the cursor moving on), a drag along a take lane the range dragged --
  the track's audio from where the take played, a declick at each cut;
  a MIDI take's notes. What the track plays shows lit on its takes, the
  rest dim. Del deletes a take's clip, ctrl+Del the lane. Saved with
  the project; every comp one undo.
- **µOS's utracker songs** (`.utrk`) import and render **bit-identical**
  to µOS's `tracker_core --export` (`tests/utrk_test.c` against the
  independent reference renderer in `tools/utrk_golden.py`), in every
  build: gcc and clang, SSE2 and AVX2, c-µdsp's scalar build, ASan.

```sh
ctui-daw [SONG] [--driver pipewire|null] [--quantum N]   # the screen
ctui-daw render SONG OUT.wav [--tail-ms N] [--float] [--threads N]
ctui-daw tree SONG               # the tracks, chains and plan
ctui-daw save SONG FOLDER        # as a project (a .utrk converted)
ctui-daw import FILE.dawproject|FILE.flp|FL.zip FOLDER   # the same, its report as import.txt
ctui-daw import [--keep-plugins] [--live] FILE.flp|FL.zip FOLDER  # FL: its plugins as themselves; consolidated parts live
ctui-daw pack FOLDER [OUT.tar.gz]  # a project packed (FOLDER.tar.gz beside it)
ctui-daw unpack PACKAGE.tar.gz FOLDER
ctui-daw play SONG [--driver pipewire|null] [--quantum N]
                   [--loop BAR-BAR] [--metronome] [--seconds S]
                   [--threads N] [--stats]
ctui-daw latency [--input SOURCE[:CHANNEL]] [--driver D] [--quantum N]
ctui-daw impulses                # the factory impulse responses, where missing
```

`latency` plays 8 clicks out of the default sink and listens on an
input (the default source's first channel, else the one named) --
cable the interface's output into it, or hold a mic to the speaker --,
then prints the round trip it heard, the latency the graph reports and
the difference: the `record_offset_ms` to put in config.json. It makes
sound.

A render, an export, a freeze and a bounce run their tracks on several
threads at once -- one per physical core by default, the same bits as
on one (ctui-wm's notes/daw-threads.md): config.json's `"threads"` (0
or missing: a core each, 1: one thread) or `--threads N` on the command
line. Playing live takes as many as the song needs, up to the same
count: one while every cycle stays under half its period, all of them
(realtime, as PipeWire's own thread) from the first cycle that doesn't,
one tried again once a window of playing shows it would fit. The count a
project was left on, at its quantum, is where it starts next time
(`~/.cache/ctui-daw/live/`, a file per project folder; only a hint).
`play --threads N` keeps N all along; `--stats` prints the cycles'
processing times when it ends.

Playing ahead (ctui-wm's notes/daw-threads.md "a"): the tracks that
can -- no input, not played on the keyboard, not a return, no sidechain
across, no learned controller -- are rendered 50 ms ahead on a thread
of their own, the realtime cycle mixing them in with the rest, so a
heavy block of theirs (a long convolver's) can't miss a small
quantum's deadline. Faders, pans, sends, mute and solo stay instant;
play, stop, a jump, the loop and an ahead track's knobs are heard the
window late. A track played on the keyboard while it's ahead is heard
late for that moment and then goes live (for the session). config.json's
`"ahead"` (ms, at most 200; 0 off) or `play --ahead MS` sets it.

SONG is a project's folder (or its project.json), a `.dawproject`, an
FL Studio project (`.flp`, or FL's zipped package) or a `.utrk`.

The screen has two parts with the keys: the Arrangement -- or the
Mixer in its place, Tab between them (Ableton's) -- (Esc, or a click
on it) and the devices (F6, or a click on them); F6 switches.
In the Arrangement: up / down the track (shift: a range), left /
right the cursor a grid step (ctrl: to a clip's edge; Home / End),
shift+left / right the clip at the cursor a step along, alt+up / down
onto the track of its kind above / below; ctrl+D duplicates it, ctrl+E
splits it at the cursor, ctrl+shift+M makes an empty clip a bar long,
Del deletes it, ctrl+L loops it; ctrl+T a new audio track, ctrl+shift+T
a MIDI one, ctrl+G groups the
tracks selected, Enter folds a group, ctrl+R renames, ctrl+Del deletes;
`-` `=` zoom, alt+`-` / alt+`=` the lanes' height, alt+shift+`-` / `=`
or a drag on a header's bottom edge a track's own (saved), alt+Z Auto
Zoom (the selected track enlarged, Bitwig's), alt+wheel the waveforms'
height, alt+G by dB (saved; the detail view too), ctrl+F follows the
playhead; ctrl+1 / ctrl+2 the grid narrower / wider, ctrl+3 triplets,
ctrl+4 snapping, ctrl+5 fixed / adaptive (Ableton's; the roll's its
own). The mouse: drag a clip (alt: the grid's snapping the other way)
or its edges, click the ruler to put the playhead there, shift+click a
range of tracks, ▾ folds, the wheel scrolls (shift: along, ctrl: zoom),
the line over the devices drags. A right click opens what's under it:
a clip's menu (open, cut, copy, paste, duplicate, split there, delete,
loop), an empty lane's (a MIDI clip there, paste, an audio file, new
tracks), a header's (new tracks, rename, group, delete, arm, mute,
solo, fold, take lanes, input, a device added), the ruler's (loop the
bar, a tempo / meter change from it, the grid); each has the grid's
submenu. A double click on an empty lane makes a MIDI clip there (an
audio track's opens the browser), below the lanes a MIDI track, on a
name renames it; the "+ MIDI + Audio + Return" row after the lanes adds
one. `a` on an empty track offers an instrument, and the browser loads
onto it.

The transport: a click on the tempo types it with the meter ("128",
"6/8", "97.5 3/4"; T too), a drag across it moves it a BPM a column
(shift: a tenth), the wheel a BPM; the wheel on the meter its beats, a
click types it; a right click doubles / halves it or makes a change
from the cursor's bar (the ruler shows them, ♩). A click on the key
picks the song's root and scale and locks the piano roll to it.

The tempo lane (alt+T, or the ruler's and the tempo's menus; saved
with the project): under the ruler, the tempo as a line over the
points' range -- a ramp a slope, a step a jump, the points ◆ -- its
header the tempo at the playhead (the cursor's while stopped). A click
makes a point at the line's height there (on the grid; alt: off it)
and drags it (shift: hundredths of a BPM), a double click takes one
out, a right click ramps a point to the next one or steps, or types a
tempo and meter there. A point made inside a ramp ramps on.

The Mixer (Tab): a strip per track in the Arrangement's order (a
folded group's tracks left out), the master's at the right -- the
track's name in its colour, the pan, M / S / arm, the fader beside the
left and right meters (RMS lit, the peak held 1.5 s, red once clipped),
the loudest peak since a click on it, the volume. Left / right the
strip (past the last: the master's; Home / End), up / down its volume
(shift: finer; PgUp / PgDn ten steps), alt+left / right its pan, Enter
types the volume in dB, Del puts it at 0 dB (shift+Del: the pan to the
centre), m / s mute and solo. The mouse: drag a fader or a pan (shift:
finer), the wheel on one steps it (elsewhere: scrolls the strips),
click M / S / ● (ctrl: arm another too), ▾ folds a group. A track's or
the master's fader and pan are heard at once, gliding 20 ms (no new
song built).

Return tracks (ctrl+alt+T; A, B, ... up to L) sit after every other
track; in the Mixer their strips are pinned left of the master's. A
strip has a send a row under its pan (a return's only to the returns
after it); alt+up / down picks what up / down, PgUp / PgDn, Del and
Enter work on -- the volume, the pan or a send -- and a click on a send
drags it. A return's Pst / Pre (a click, or shift+P) takes its sends
after or before the senders' faders. A solo leaves the returns playing.
In the devices a track's Mixer panel has a knob a send; a drum rack
lists returns of its own under its pads (ctrl+alt+T there makes one,
a click shows it, ctrl+Del deletes the one shown), and the pad or
return shown has a Mixer panel of its own: volume, pan, the pad's sends
to the rack's returns.

Automation (A, Ableton's automation mode): each track's lane shows one
of its envelopes over its clips -- its volume first; E the next (pan,
any with points), or the knob the devices' keys are on, or the Mixer's
picked control. On the selected track: Enter a point at the cursor (or
takes the one there out), alt+up / down moves its value, ctrl+alt+up /
down bends the segment, shift+left / right moves the point a grid step,
Del takes it out, H thins the lane. The mouse: a click makes a point
and drags it (alt: off the grid), alt+drag bends a segment, a double
click takes one out. A knob moved by hand overrides its lane (↺ in the
bar); R, or a click on ↺, puts every lane back. Knobs and the Mixer
follow their lanes while it plays. Automation Arm (alt+F9, ∿ in the
bar): recording (F9), a knob, fader, pan or send moved -- or a learned
controller -- writes its lane while you move it, then the lane goes on
as it was (Ableton's touch); with no track armed it records the
automation alone. A `.dawproject`'s volume, pan and send automation
comes in as lanes.

Export (ctrl+shift+E, Ableton's Export Audio): the song (its tail
after) or the loop brace, as WAV or FLAC, 16 / 24 bits (TPDF dither)
or 32 float, at the project's rate or another, normalized to a peak or
a loudness (LUFS, never past 0 dBFS) or not, with stems -- every
track, group and return a file beside it, all from the same start. On
the command line: `ctui-daw export SONG OUT.wav|.flac [--range
BAR-BAR] [--bits 16|24|32] [--rate HZ] [--no-dither] [--peak DB |
--lufs L] [--stems] [--tail-ms N] [--threads N]`.

An audio clip opened (Enter on it, or a double click): left / right
picks its gain, fade in or fade out, up / down (shift: finer) or the
wheel changes it, Del puts it back. The browser's Enter on an audio
file with an audio track selected puts it there as a clip at the
cursor.

The piano roll (Enter on a clip, or a double click; shift+Tab between
it and the devices): the arrows move the cursor (a pitch, a grid step;
ctrl+left / right to the notes' starts), Enter makes a note there a
grid step long or takes out the one there, shift+arrows move the notes
selected (else the cursor's), alt+up / down an octave, alt+left /
right shorter / longer, ctrl+up / down the velocity, ctrl+A all,
ctrl+D duplicates, ctrl+U quantizes, Del deletes, Esc deselects and
then goes back to the Arrangement. The mouse: drag a note (alt: off
the grid), its first column trims it, its last resizes it, shift+click
adds to the selection, a double click makes or deletes one, the
keyboard plays, the wheel scrolls (shift: along, ctrl: zoom). b (or
the menu) is draw mode (Ableton's B, ✎ in the corner): a press draws a
note, dragged longer, a press on one takes it out. A drag in the
velocities' row sets a note's velocity (the selection's with it). A
right click: add, delete, duplicate, transpose, velocity, quantize,
select, draw mode, the key, the grid (also a click on its name). With
the song's key set the rows out of it are dark and its notes' keys
dotted; locked, up / down and shift+up / down move by degrees of it,
new notes land in it.

The screen, in kitty (its key releases end held notes; other
terminals get 300 ms notes): the keys play notes Ableton's way, by
their place on the keyboard whatever its layout (the home row white
from A = C, W E T Y U O P black; Z X an octave, C V the velocity), shift+M
the keyboard off and on (off, the letters are commands: O the click, B a
device on / off, A add an effect after the knob's device, X remove it,
K its sidechain from the next track and shift+K post FX / post mixer, M
S mute / solo, Q quit). Space play from the cursor / stop (shift+Space
on from where it stopped); in the devices, tab or the arrows to a knob, up / down a step (shift fine), PgUp / PgDn ten, Enter
types a value ("1.2k", "-6"), Del the default, `[` `]` the track, ctrl+Q
quit. The mouse: drag a knob up / down (shift fine), the wheel steps, a
double click sets the default; click a device's dot to switch it off, a
rack's chain to show it, M / S to mute / solo. `?` lists all of it in
a popup (`?` or Esc closes it). ctrl+Z undoes, ctrl+shift+Z or ctrl+Y
redoes; ctrl+S saves into the project's folder (the first time it asks,
offering ~/Music/ctui-daw/NAME; a bare name goes there, `~` is home),
ctrl+shift+S into another; the transport bar's • means unsaved changes,
and quitting with them asks once.

Unsaved changes are autosaved every minute (config.json's `"autosave"`, in
seconds; 0 off) under `~/.local/state/ctui-daw/autosave`, one file a project
-- project.json stays what you saved, nothing is collected. A save or a
quit removes it, so one that's left means a session that ended early: the
next open of that project (or of a new one, for one never saved) offers it
in a menu. Restored, it counts as unsaved until ctrl+S; declined or Esc, it
stays there as `*.old.json`, the last one kept. A plugin's state is the one
it last gave (a save, a preset): what changed only inside its editor since
isn't in it.

The browser's places: home and ~/Music, plus a config's
(`~/.config/ctui-daw/config.json`, else ctui-wm's):

```json
{"projects": "~/Music/ctui-daw",
 "browser": {"places": [{"name": "FL packs", "path": "~/Desktop/FL-Studio/drive_c/Program Files/Image-Line/FL Studio 2025/Data/Patches/Packs"}]}}
```

`play` takes keys on a terminal: space play / stop, `0` to the start,
`,` `.` a bar back / on, `l` the loop, `m` the click, `q` quit; its
status line shows bar.beat.tick, time, the quantum, load, xruns and the
master's peaks.

## Build

```sh
git submodule update --init      # vendor/ctui, vendor/c-µdsp, vendor/vst3_c_api
make -j$(nproc)                  # ./ctui-daw, ./ctui-daw-vst3 (the plugins'
                                 # process: found beside ctui-daw, or
                                 # $CTUI_DAW_VST3); for x86-64-v3 (AVX2),
                                 # glibc refuses it on an older CPU
make ARCH= -j$(nproc)            # the portable build (SSE2, build-sse2/)
make test [T=NAME]               # tests/*_test.c, from tests/ (their data),
                                 # side by side (TEST_JOBS=1: one at a time)
make check                       # before a commit: SAN, TSAN, SSE2, clang,
                                 # the plain build's suites, lint (~75 s)
make lint                        # clang warnings + analyzer, clang-tidy,
                                 # cppcheck vs tools/lint-baseline.txt;
                                 # ruff, shellcheck
make COV=1 coverage [T=NAME]     # the suites' coverage per module
                                 # (SCREENS=1: the screens too; build/cov/)
tools/fuzz.py [NAME|all] --time S  # libFuzzer on the parsers (--replay,
                                 # --merge, --repro FILE; ~/.cache/ctui-daw/fuzz)
make SAN=1 test                  # ASan + UBSan (build-san/; tools/lsan.supp)
make TSAN=1 test                 # ThreadSanitizer (build-tsan/)
make test-pw                     # the PipeWire driver's cases, on a PipeWire
                                 # of their own (tools/pw-private.sh)
make test-x                      # the plugins' editors, on an X server of
                                 # their own (tools/x-private.sh: river with
                                 # ctui-wm's WM if ../ctui-wm is built, else
                                 # sway; headless)
make winhost                     # Windows hosts for plugins with no Linux
                                 # build (tools/winhost/, mingw): vst3host,
                                 # vst2host, the suites' plugin as a DLL,
                                 # ctui-daw-vst3.exe (the bridge's helper)
make test-wine                   # vst3host on that plugin under wine, then
                                 # bridge_test's cases on it through the
                                 # helper (CTUI_DAW_WINE: the scratch prefix)
tools/winhost/run.sh build/winhost/vst3host.exe BUNDLE params|sweep|state|proc ...
                                 # a plugin measured: its parameters' texts,
                                 # its state after a change, audio through it
                                 # (a scratch prefix, ~/.cache/ctui-daw/winhost)
make ARCH= test                  # the SSE2 paths (build-sse2/)
make UDSP_DIR=../c-µdsp test     # against the c-µdsp checkout
make boundary                    # src/engine/ includes no I/O, no ctui;
                                 # src/ui/'s logic no ctui (src/ui/screen/ does);
                                 # only src/vst3/ includes VST3; an
                                 # X_internal.h only from its directory
make format                      # clang-format our sources
make screens                     # build/bin/screens: the screens as text
tools/screens.py [--rev REV] [CASE...]  # ... REV's build (HEAD) vs the
                                 # checkout's, diffed (arrange, devices,
                                 # roll, starter, browser)
tools/utrk_golden.py             # regenerate the goldens (numpy)
make bench [BLOCK=N]             # three made-up real-sized projects
                                 # (tools/genproj.c: 48 tracks, automation,
                                 # racks; build/bench/) rendered a quantum
                                 # at a time (tools/dawbench.c): % of a
                                 # core, the blocks' median / p99 / worst
make PROFILE=1 bench             # the same with the plan's clock
                                 # (src/engine/profile.h; build-prof/):
                                 # where the time goes, by device type,
                                 # plan step, track and instance
```

Needs a C11 compiler, make, pkg-config, libsndfile (the WAV out), libFLAC,
libvorbisfile and libopusfile (the decoders), libpipewire (1.0 or newer: UMP
MIDI needs 1.1) and libxcb (the plugins' editors). The default build needs an
AVX2 CPU; `make ARCH=` builds for any x86-64. Built and tested on Ubuntu
24.04, Debian 13, Fedora 44 and Arch:

```sh
# Ubuntu / Debian
apt install build-essential pkg-config libsndfile1-dev libflac-dev \
  libopusfile-dev libvorbis-dev libpipewire-0.3-dev libxcb1-dev
# Fedora
dnf install gcc make pkgconf-pkg-config libsndfile-devel flac-devel \
  opusfile-devel libvorbis-devel pipewire-devel libxcb-devel
```

## Layout

```
src/engine/   the engine: headless, no I/O, no ctui (make boundary)
  tempo.c       ticks <-> frames, exact; the tempo map, meters, ramps
  scale.c       keys and scales (the song's key)
  model.c       the project as edited (the UI side's)
  edit.c        undo: commands of reversible steps
  device.h      the device ABI (instruments, effects, MIDI effects;
                racks)
  devices.c     the built-in devices over c-µdsp: the table
  modulator.c   a rack's modulators; control.c macros, routes, MIDI learn
  automation.c  a track's lanes
  midi.c        MIDI coming in, decoded; param.c a parameter's ranges,
                text and parsing
  profile.c     the plan's clock (-DDAW_PROFILE: make PROFILE=1)
  clips.c       audio tracks' clips as they play: regions, streaming
                slots claimed ahead
  score.c       the notes stamped with their frames
  render.c      the offline transport
  engine.c      the realtime one: songs swapped, transport, meters,
                the browser's preview, live MIDI (the realtime side);
                engine_ui.c the UI side (the engine made, songs
                installed, commands sent, state read); engine_internal.h
  pool.c        the plan's threads; adapt.c their count, live
  missing.c     placeholders for plugins not installed (VST3s played once
                they are: io/plugins/plugins.c)
  bridge.c      a plugin in its own process as a device: the shared
                block, the handoff (memory and atomics; the host waits)
  stream.c      streaming's slots and rings (the protocol, no I/O)
  capture.c     recording's lanes, rings and marks (the same)
  ring.c        the SPSC ring; seqlock.h the state out
  plan/         the model compiled for rendering (instances kept):
                plan.c (the plan's life, notes, meters, the mixer's
                calls), plan_build.c (the ops built: the tree walked,
                instances, racks, tracks), plan_gains.c (the live gains,
                what's heard: solo and mute), plan_latency.c (sidechains, delay
                compensation), plan_control.c (macros, learned
                controllers, modulators, automation), plan_deps.c (the
                ops' dependencies, tasks), plan_process.c (a block run:
                one thread or the pool); plan_internal.h
  instruments/  synth.c (daw.synth, the polyphonic synth: voices,
                control, rendering; synth_params.c its parameters
                described, the matrix's destinations; synth_internal.h),
                fm.c (daw.fm, the FM synth, Operator's shape: its sound;
                fm_params.c its parameters and type described;
                fm_internal.h), sampler_device.c
                (daw.sampler over a keymap), granular.c (daw.granular,
                grains over one whole sample), cr.h (a gain ramped over a
                control period)
  midifx/       arp.c (daw.arpeggiator, d11), midifx.c (the other MIDI
                effects: chord, note length, pitch, random, scale,
                velocity; what they share)
  effects/      the audio effects; fx.h what they share (glides, the
                control period)
    eq8.c         daw.eq8, EQ Eight
    eq3.c         daw.eq3, EQ Three (v4d2)
    graphiceq.c   daw.graphiceq, Kilohearts' Carve EQ's graphic EQ
    imager.c      daw.imager, Ozone 11 Imager's multiband imager
    mbdynamics.c  daw.mbdynamics, Ozone 11 Dynamics' linear-phase bands
    vintagecomp.c daw.vintagecomp, Ozone 11's Vintage Compressor
    maximizer.c   daw.maximizer, Ozone 11's Maximizer (IRC IV, a model)
    serumfx.c     daw.serumfx, Serum 1 FX's modules the projects use
    dynamics.c    daw.compressor, daw.gate, daw.limiter (sidechains)
    updown.c      daw.dynamics, Kilohearts' Dynamics (v4c)
    multiband.c   daw.multiband, Multiband Dynamics (OTT a preset)
    duck.c        daw.duck, a duck keyed by a bus's onsets
    effects.c     daw.delay, daw.chorus, daw.saturator, daw.disperser
    bitcrush.c    daw.bitcrush, Kilohearts' Bitcrush
    reverb.c      daw.reverb, the FDN (Kilohearts' Reverb's knobs too)
    convolver.c   daw.convolver, an impulse response's reverb / cab (d12)
    irgen.c       the factory impulse responses, generated
    ensemble.c    daw.ensemble, Kilohearts' Ensemble
    vocoder.c     daw.vocoder, Ableton's Vocoder and Vocodex's extras
    utility.c     daw.utility, Ableton's Utility (v1)
    phaser.c      daw.phaser, the Phaser-Flanger (v4d3)
    reverser.c    daw.reverser, Kilohearts' Reverser (v4d4)
    shifter.c     daw.shifter, the frequency Shifter (v4d5)
    transient.c   daw.transient, the Transient Shaper (v4d6)
    pitchshift.c  daw.pitchshift, the granular Pitch Shifter (v4d7)
    receive.c     daw.receive, another track's audio summed in
    bands.c       an effect rack's split into bands (the plan's, d10d)
    rackmix.c     an effect rack's dry / wet and gain
src/import/   files in and out: project.c (the project folder: read,
              saved), project_write.c (its JSON written, samples
              copied), project_internal.h,
              pack.c (a project as a .tar.gz package), preset.c
              (presets), devjson.c (a device as JSON, both share it),
              files.c; utrk.c (µOS's tracker), utrk/ (its song.c,
              lifted); folder.c (a folder of samples by name, a kit,
              YIN's roots), sample_load.c, impulses.c (the Impulses
              folder, its factory set written), audio_clip.c (a file
              as a clip's sample: converted, its waveform); zip.c (a
              zip read, a file's or in memory: zip64, stored /
              deflated)
  sfz/          sfz.c (SFZ)
  dawproject/   dawproject.c (.dawproject's project.xml into a project:
                the tree, time, tempo, markers, the whole),
                dawproject_tracks.c (devices, tracks),
                dawproject_clips.c (clips), dawproject_file.c (its zip's
                files), dawproject_internal.h
  flp/          flp.c (an FL Studio project's events into a document),
                flp_build.c (the document into a project: time, the
                playlist), flp_mixer.c (the tracks: channels, inserts as
                groups / returns), flp_devices.c (plugins, the sampler),
                flp_auto.c (automation onto lanes, the tempo's),
                flp_fx.c (FL's own effects as ours, mda Overdrive, OTT),
                flp_lfotool.c (Xfer's LFOTool), flp_serumfx.c (Xfer's
                SerumFX), flp_imager.c (iZotope's
                Ozone Imager 2, 1 and 11), flp_ozone.c (Ozone 11),
                flp_vocodex.c (FL's Vocodex), flp_khs.c (Kilohearts'
                plugins), flp_patcher.c (FL's Patcher as a rack),
                flp_live.c (consolidated parts played from their MIDI),
                flp_file.c (its zip's or folder's files),
                flp_internal.h
  khs/          khs.c (Kilohearts' states: the zip, state.json, the
                modules, a container's snap-ins), khs_build.c (their
                modules as our devices), khs_racks.c (the containers --
                Multipass, Snap Heap -- as racks, their modulations as
                macros), khs_internal.h
src/io/       files: audio.c (reading: decode/, ctui-mus's decoders --
              WAV with its smpl chunk, AIFF, FLAC, MP3, Ogg, Vorbis
              in a WAVE), wav.c (libsndfile's writer); drivers:
              driver.c (+ null), pw.c (PipeWire: the duplex node, its
              links), pw_midi.c (MIDI in); streamer.c (streaming's
              reader), recorder.c (recording's writer), latency.c (the
              round trip measured); export.c, freeze.c, loader.c (the
              screen's loads behind), livehint.c, futex.h
  plugins/      plugins.c (the run's plugins: the cache's, the scan
                behind, the hosts, a fresh device adopted, states kept,
                placeholders played), vst3_bundle.c (VST3 bundles found,
                their modules), vst3scan.c (scans run in the helper,
                cached), vst3dev.c (a class as a device type), vst3host.c
                (an instance's helper, block and socket: DAW_HOST's
                bridge), vst3proto.h (the control socket's messages),
                vstpreset.c (VST3's preset file), wine.c (the helper
                under wine)
src/ui/       the screen's logic, no ctui (the suites test it): keys.c
              (the computer keyboard), layout.c (a chain's panels and
              knobs), arrange/ (arrange.c: the Arrangement: the view,
              lanes, grid, ruler, hits, the clips' edits, a typed tempo;
              arrange_audio.c: audio clips, warps, take lanes;
              arrange_tracks.c: the clipboard, the tracks' edits,
              flatten and bounce; arrange_internal.h),
              roll.c (the piano roll: its view, hits, the notes' edits,
              in a key too), mapping.c,
              paramlist.c (a plugin's parameters as a list), browser.c,
              help.c, inputs.c (the driver's patch from the
              tracks, the input picker's choices), record.c (a take's
              capture from the armed tracks, its clips and notes placed,
              its take lanes, step input), fmedit.c (FM's view: the
              algorithms drawn, envelopes' corners, partials), irview.c
              (a convolver's response as its picture draws it),
              tempolane.c (the tempo lane: its range, line, points'
              edits)
src/ui/screen/  the screen itself (ctui): screen.c (helpers, the run),
              screen_frame.c (the frame: transport, piano strip, help,
              layout), screen_keys.c, screen_mouse.c (the keys and the
              mouse handed out), screen_file.c (undo, the project file,
              imports), menus.c (the grid's,
              tempo's and key's menus, the transport's mouse),
              arranger.c (the Arrangement drawn), arr_edit.c (its
              edits, take lanes, menu actions), arr_keys.c (its keys,
              the mouse), arr_menu.c (its menus),
              roll_view.c (the piano roll drawn), roll_edit.c (its
              edits, keys, menu, mouse), clip_view.c, chain_view.c (the chain's
              knobs), chain_menu.c (the devices' menus), browser_view.c,
              input_view.c (the inputs: the header row, the picker),
              record_view.c (the record button, takes placed),
              param_view.c (a plugin's parameters), fm_view.c (FM's
              view, its panel's pictures), conv_view.c (a convolver's
              picture, the Impulses opened), tempo_view.c (the tempo
              lane), mod_view.c (a device's modulation matrix),
              mod_menu.c (the knobs' menu: lanes, modulation, depths);
              screen_internal.h (what the files include: screen.c's
              and the smaller views' functions) over
              screen_state_internal.h (the screen's state),
              screen_devices_internal.h (the device part's files'
              functions), screen_arrange_internal.h (the
              Arrangement's)
src/vst3/     ctui-daw-vst3, the plugins' process (the only code that
              includes VST3 or loads a plugin): host.c (the host's
              objects: IHostApplication, IBStream, IMessage,
              IAttributeList; UTF-16, class ids), module.c (a module
              loaded), instance.c (an instance made and connected;
              portable, tools/winhost builds it too), scan.c,
              hostcore.c (an instance on the block: set up, a block,
              the requests; portable), hosting.c (`host`: its process
              thread and the control socket around it), lists.c
              (IEventList, IParameterChanges), main.c; *_win.c the
              same helper built for Windows (ctui-daw-vst3.exe, under
              wine: io/plugins/wine.h)
src/cli/      the command line: main.c (usage, the dispatch),
              cli_project.c (save, import, tree, pack, unpack, map; the
              loading every command shares), cli_render.c (render,
              export), cli_play.c (play, the screen, latency),
              cli_plugins.c (plugins: scan, --try, --editor);
              cli_internal.h
tests/        *_test.c (daw_test.h, rt_guard.h), data/ (fixtures, goldens),
              vst3/plugin.c (the suites' VST3: a gain, a sine; its
              crashing and hanging builds)
tools/        genproj.c (made-up real-sized projects), dawbench.c (a
              render timed a quantum at a time; make bench),
              screens.c / screens.py (the screens on ctui's pty harness),
              utrk_golden.py, pw-private.sh (+ .conf), x-private.sh,
              lsan.supp, run_tests.sh (the suites side by side),
              lint.py + lint-baseline.txt (make lint), coverage.py,
              fuzz.py + fuzz/ (libFuzzer on the SFZ parser, the
              .dawproject and FL Studio imports, the .vstpreset
              reader and Kilohearts' states; seeds/), flp_census.py (what FL projects hold),
              winhost/ (vst3host.c over src/vst3/'s portable half and
              vst2host.c: Windows plugins measured under wine; run.sh,
              check.sh: make winhost / test-wine; inc/ + json_lite.c:
              ctui's JSON writer for the Windows helper's scan)
vendor/       ctui, c-µdsp, vst3_c_api (Steinberg's, v3.8.1: BSD-3
              style) (submodules); minimp3 (CC0, via ctui-mus)
```

MIT (LICENSE).
