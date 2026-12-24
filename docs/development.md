# Development

For contributors. `CLAUDE.md` has the working rules, commits included.

## Building

Needs a C11 compiler, make, pkg-config, libsndfile, libFLAC, libvorbisfile,
libopusfile, libpipewire and libxcb (for the plugin helper, `ctui-daw-vst3`,
only: `ctui-daw` doesn't link it). UMP MIDI needs PipeWire 1.1. Clang and
clang-format, clang-tidy, cppcheck, ruff and shellcheck are for the gates;
`tools/plugin_null.py` and `tools/utrk_golden.py` need numpy.

```sh
git submodule update --init
make -j$(nproc)        # ./ctui-daw, ./ctui-daw-vst3
```

The packages CI installs:

```sh
# Ubuntu 24.04, Debian 13
apt install build-essential git pkg-config python3 libsndfile1-dev libflac-dev \
  libopusfile-dev libvorbis-dev libpipewire-0.3-dev libxcb1-dev
# Fedora
dnf install gcc git make pkgconf-pkg-config python3 tar gzip libsndfile-devel \
  flac-devel opusfile-devel libvorbis-devel pipewire-devel libxcb-devel
# Arch
pacman -S --needed base-devel git python libsndfile flac opusfile libvorbis \
  libpipewire libxcb
```

python3 is for `make docs-check`; tar and gzip for `make dist`.

The default build is x86-64-v3 (AVX2), and the binaries are marked so: glibc's
loader refuses them on an older CPU. `make ARCH=` builds for any x86-64.

| Variable | Effect | Objects in |
| --- | --- | --- |
| `ARCH=` | SSE2 | `build-sse2/` |
| `SAN=1` | ASan + UBSan | `build-san/` |
| `TSAN=1` | ThreadSanitizer | `build-tsan/` |
| `COV=1` | clang coverage | `build-cov/` |
| `FUZZ=1` | libFuzzer's flags | `build-fuzz/` |
| `PROFILE=1` | the plan's own clock | `build-prof/` |
| `WIN=1` | Windows (x86-64, UCRT), cross-built by clang for mingw-w64, static; the codecs from `tools/win-deps.sh`'s prefix, the suites run under wine | `build-win/` |
| `HOST=` | without the window of its own: no Vulkan, Wayland, xkbcommon or fontconfig needed, and `-w` is ctui-host's or the terminal. The default, `auto`, builds it when they're there | |
| `UDSP_DIR=../c-µdsp` | against that checkout | |

Other targets: `make winhost` (the Windows plugin helpers, by mingw, into
`build/winhost/`), `make screens` (`tools/screens.py`'s runner), `make FUZZ=1 fuzz`
(the fuzzers), `make genproj` (the made-up projects' generator and the bench) and
`make compile_commands.json` (clangd's database).

## Gates

`make check` before a commit of C. In order:

| Step | Command |
| --- | --- |
| The suites under ASan + UBSan | `make SAN=1 test` |
| Under ThreadSanitizer | `make TSAN=1 test` |
| The SSE2 build's | `make ARCH= test` |
| Clang's | `make CC=clang BUILD=build-clang test` |
| The plain build and its suites | `make all test` |
| Lint | `make lint` |
| The generated docs current | `make docs-check` |

`make lint` runs `tools/lint.py` (clang's warnings, its analyzer, clang-tidy and
cppcheck against `tools/lint-baseline.txt`: only new findings fail), then
clang-format's check, ruff and shellcheck; each of the last three is skipped if not
installed. A finding stays only with a comment in the baseline saying why.
`make format` fixes the style; lifted code (`src/import/utrk/`, `src/io/decode/`)
keeps its own.

`make boundary`, which `make test` runs first, checks that:

- `src/engine/` includes no I/O or ctui;
- `src/ui/*.c` and `arrange/` include no ctui;
- only `src/vst3/` includes VST3;
- `src/engine/` includes nothing of `src/os/` but `os/thread.h`;
- `windows.h` is included only in `src/os/os_win.c` and the `*_win.c` files of `src/io/`,
  `src/io/plugins/`, `src/cli/` and `src/vst3/`;
- an `X_internal.h` is included only from its own directory.

## Tests

`tests/*_test.c`, run from `tests/` side by side by `tools/run_tests.sh`.

```sh
make test              # the suites; outputs in build/test-out/
make test T=plan       # those with "plan" in their name
TEST_JOBS=1 make test  # one at a time
```

`make test` doesn't build `src/ui/screen/`; `make` or `make check` does.

| Command | What |
| --- | --- |
| `make test-pw` | the PipeWire driver's cases, on a PipeWire of their own (`tools/pw-private.sh`) |
| `make WIN=1 test-wasapi` | Windows' drivers (WASAPI, WinMM) under wine, on a Pulse server of their own (`tools/pulse-private.sh`); the MIDI through the kernel's "Midi Through" |
| `make test-x` | the plugins' editors, on a headless X server (`tools/x-private.sh`); `make WIN=1 test-x`: the Windows program's, under wine there |
| `make WIN=1 dist-win` | the zip for Windows (`tools/dist-win.sh`): `ctui-daw.exe` the windowed program, `ctui-daw.com` the console's, the helper, presets, docs and the licences of what's linked in; the symbols stay in `build-win/dist/symbols/` |
| `make test-wine` | the Windows helper under wine, in a prefix of its own (`~/.cache/ctui-daw/winhost`, or `WINHOST_PREFIX`); needs mingw |
| `tools/screens.py [--rev REV] [--rev-cases] [CASE...]` | the screens as text, REV's build (HEAD) against the checkout's, diffed. The cases are in `tools/screens.c`, the checkout's for both (`--rev-cases`: REV's own for its side) |
| `make COV=1 coverage [T=NAME] [SCREENS=1]` | what the suites reach, per module; HTML in `build/cov/html/` |
| `make bench [BLOCK=N]` | three made-up projects (`tools/genproj.c`) timed a quantum at a time (`tools/dawbench.c`). `make` doesn't build dawbench: `make build/bin/dawbench` |
| `make PROFILE=1 bench` | the same, showing where the time goes |
| `make dirt`, `build/bin/dirt [e1..e5] [--csv FILE]` | a heavy dynamics chain's noise and aliasing measured: the engine's multiband squash and saturator stacked, at the rate and at 4x (`tools/dirt.c`, `notes/dirt.md`) |
| `tools/utrk_golden.py` | regenerates the goldens |

`tests/rt_guard.h` wraps the allocator and mutexes: a new realtime path gets a
guarded test. A new device gets a render test, a new importer a golden or a round
trip.

Never run the screen or `ctui-daw play` against your desktop's PipeWire from a
test: `make test-pw` is what's safe. The same for `ctui-daw.exe` under wine, whose
sound is the desktop's Pulse server: `tools/pulse-private.sh CMD`.

### tools/plugin_null.py

Real VST3 plugins through ctui-daw, each case a made-up project rendered offline. A
"known" case has an answer worked out without the plugin (the dry render shifted,
inverted or scaled), so a null shows that the plugin got its parameters, audio and
latency right. A "steady" case renders the same project again, on other threads and
after a save, and those must null. A changed parameter must not null.

```sh
tools/plugin_null.py [--bin ./ctui-daw] [--only WORD] [--wine] [--keep DIR]
```

It uses the installed plugins through the scan's cache, opens no display, keeps wine
off unless `--wine`, and has its state in a scratch folder. A plugin not installed
is skipped. Exit 1 on a failure.

## Fuzzing

Parsers of outside input have libFuzzer harnesses: `tools/fuzz/NAME.c`, linked with
the whole library.

| Name | Parser |
| --- | --- |
| `sfz` | the SFZ parser |
| `dawproject` | the `.dawproject` import |
| `flp` | the FL Studio import |
| `vstpreset` | the `.vstpreset` reader |
| `khs` | Kilohearts' states |
| `pack` | the package reader |
| `wav` | the audio decoders: WAV (its smpl chunk, Vorbis inside one), AIFF |
| `midi` | MIDI in: bytes and UMP in pieces, the SysEx assembled |
| `syx` | a `.syx` file's SysEx messages |
| `smf` | a MIDI file: its chunks, events, and the project made of it |

```sh
tools/fuzz.py [NAME|all] [--time SECONDS] [--jobs N]
tools/fuzz.py NAME --repro FILE     # one input
tools/fuzz.py [NAME|all] --replay   # every corpus input once
tools/fuzz.py [NAME|all] --merge    # the corpus shrunk
```

Corpora and crashes are in `~/.cache/ctui-daw/fuzz/`, seeded from
`tools/fuzz/seeds/NAME/`. A change to a parser gets a few minutes of its fuzzer and
an `all --replay`. A crash that was a real bug gets a regression test.

## Generated docs

`tools/gen_keys.py` writes `docs/keys.md` from `src/ui/help.c`. `tools/gen_devices.py`
fills the tables in `docs/devices.md` from the device table, linking the engine's
objects, so build first. Both take `--check`. `gen_devices.py` fails on a new device
without a table on the page.

## Install and release

```sh
make install [PREFIX=/usr/local] [DESTDIR=]
make uninstall
make dist
```

`make install` puts the binary in `bin/`, the helper (and `ctui-daw-vst3.exe` if built)
in `lib/ctui-daw/`, the presets in `share/ctui-daw/`, the licence, README.md,
CHANGELOG.md and docs/*.md in `share/doc/ctui-daw/`, and `docs/ctui-daw.1` in
`share/man/man1/`. The man page is written by hand: a change to the command line or
the config changes it too. Don't run it while `make check` runs: that relinks the binaries.

`make dist` writes `ctui-daw-VERSION.tar.gz`: HEAD and its submodules' pinned commits.
GitHub's own archives have empty `vendor/` folders, so a release attaches this one. The
version is `src/version.h`'s.

## Hard rules

**The engine boundary.** `src/engine/` does no I/O and never includes ctui, libsndfile
or PipeWire, bar ctui's libc-only `src/undo/` (edit.c's history). It's the same code on the realtime thread, in the offline render and in
the tests. Files, devices and screens belong to `src/io/`, `src/import/` and `src/ui/`.
The screen's logic (`src/ui/*.c`, `arrange/`) includes no ctui so that the suites can
test it; only `src/ui/screen/` draws, and only the binary links it.

**Realtime.** `daw_engine_process` and everything under it, including every device's
`process`, runs on the realtime thread: no allocation, no locks, no I/O, no waiting, no
recursion over the tree. Everything is allocated when a song is built on the UI side
and freed there after the realtime side hands it back. A device's state is what its
type's `size()` says, zeroed by the engine. `set_param` is the UI side's, before the
instance plays; after that every change comes through `process`. New devices follow
`src/engine/device.h` and smooth their own parameters.

**Same bits.** Built with `-ffp-contract=off`, a render is the same bits on every
compiler and target. Goldens are compared sample for sample, with no tolerance. A change
that moves a golden is a bug, or a deliberate change that says so in its commit. The
vector paths must give the scalar bits: `make ARCH= test` and clang's build are in
`make check`.

**Streaming.** The slots' protocol (`src/engine/stream.h`) is memory and atomics only,
each side owning its fields. A render with streamed samples must be the same bits as
with them whole.

**Submodules.** `vendor/ctui` and `vendor/c-µdsp` are pinned commits, never edited in
place. DSP blocks go into c-µdsp with its tests.

**Files.** A file growing past about 1000 lines is split by concern: a private
`X_internal.h` beside it, shared functions prefixed by module, the rest static. A new
device goes into `src/engine/effects/`, `instruments/`, `midifx/` or `monitors/`.

## Layout

```
src/version.h            the release's version
src/engine/              the engine: headless, no I/O, no ctui
  device.h               the device ABI
  devices.c              the built-in device table, the small devices
  param.c                a parameter's ranges, text and parsing
  model.c                the project as edited
  edit.c                 undo: the model's steps over ctui's src/undo/
  tempo.c                ticks and frames, exact; the tempo map
  scale.c                keys and scales
  control.c              macros, routes, MIDI learn
  modulator.c            a rack's modulators
  automation.c           a track's lanes
  midi.c                 MIDI coming in, decoded
  clips.c                audio clips as they play
  clipsx.c               a MIDI clip's SysEx messages
  noteex.c               a MIDI clip's notes' expressions (MPE)
  tonal.c                a clip's offline render: Tonal, a transpose, formants
  midisend.c             a device's notes and controllers out to hardware
  engine_midiout.c       MIDI going out, held to the output's clock
  score.c                notes stamped with their frames
  render.c               the offline transport
  engine.c               the realtime transport
  engine_ui.c            the engine's UI side
  engine_ahead.c         the ahead side of playing ahead
  pool.c                 the plan's threads
  adapt.c                the thread count, live
  missing.c              placeholders for plugins not here
  bridge.c               a plugin in its own process as a device
  stream.c               streaming's slots and rings
  capture.c              recording's lanes and rings
  ring.c                 the SPSC ring
  seqlock.h              the state out
  profile.c              the plan's clock (PROFILE=1)
  plan/                  the model compiled for rendering
    plan.c               its life, notes, meters
    plan_build.c         the ops built
    plan_gains.c         live gains, mute, solo
    plan_latency.c       sidechains, delay compensation
    plan_control.c       macros, controllers, modulators, automation
    plan_deps.c          the ops' dependencies, tasks
    plan_process.c       a block run
    plan_ahead.c         the two plans of playing ahead
  instruments/
    synth.c              daw.synth; synth_params.c its parameters
    fm.c                 daw.fm; fm_params.c its parameters
    sampler_device.c     daw.sampler
    granular.c           daw.granular
    external.c           daw.external, a hardware synth played as an instrument
    cr.h                 a gain ramped over a control period
  midifx/
    arp.c                daw.arpeggiator
    midifx.c             the other MIDI effects
    midi_out.c           daw.midi_out
  monitors/
    monitor.c            the monitors' realtime side
  effects/               one file a device, by its name, and:
    effects.c            daw.delay, chorus, saturator, disperser
    dynamics.c           daw.compressor, gate, limiter
    updown.c             daw.dynamics
    eq8.c eq3.c graphiceq.c multiband.c mbdynamics.c vintagecomp.c maximizer.c
    duck.c reverb.c convolver.c ensemble.c phaser.c reverser.c shifter.c
    pitchshift.c bitcrush.c vocoder.c utility.c imager.c receive.c multifx.c
    transient.c
    irgen.c              the factory impulse responses
    bands.c              an effect rack's split
    rackmix.c            an effect rack's dry / wet and gain
    fx.h                 what they share
src/import/              files in and out
  project.c              a project's text read
  project_write.c        its text written, samples collected
  project_files.c        the folder: is it one, saved, loaded, peeked
  project_import.c       another project's tracks, track presets
  project_outline.c      what the browser shows inside a project
  devjson.c              a device as JSON, for projects and presets
  preset.c               presets
  autosave.c             autosaves
  pack.c                 packages
  library.c              the scan of what recurs
  library_vary.c         what varies, on macros
  files.c                files read and written whole
  folder.c               a folder of samples by name
  sample_load.c          samples loaded
  audio_clip.c           a file as a clip's sample
  impulses.c             the Impulses folder
  zip.c                  a zip read
  syx.c                  a .syx file's SysEx messages
  utrk.c                 .utrk; utrk/song.c, utrk/fx_names.c its parser
  sfz/sfz.c              SFZ
  dawproject/            dawproject.c, dawproject_tracks.c, dawproject_clips.c,
                         dawproject_file.c
  flp/                   flp.c (its events), flp_build.c (the document into a
                         project), flp_mixer.c, flp_devices.c, flp_auto.c,
                         flp_file.c, flp_fx.c (FL's own effects), flp_khs.c,
                         flp_lfotool.c, flp_serumfx.c, flp_imager.c, flp_ozone.c,
                         flp_vocodex.c, flp_patcher.c, flp_live.c
  khs/                   khs.c (Kilohearts' states), khs_build.c, khs_racks.c
  smf/                   smf.c (a MIDI file's chunks and events), smf_build.c
                         (its tracks as a project), smf_write.c (a project's
                         MIDI as one)
src/io/                  files and devices
  audio.c                audio files read
  decode/                the decoders: any.c, wav.c, aiff.c, flac.c, mp3.c,
                         mp3_impl.c, ogg.c, pcm.c, format.c, id3.c
  wav.c                  WAV out, a clip's file cropped
  tonal_src.c            a clip's render's source read, renders made in place
  kitty.c                kitty's theme, for the window of its own
  driver.c               drivers, the null one
  pw.c                   PipeWire
  pw_midi.c              MIDI in
  wasapi_win.c           Windows' WASAPI: the driver, the endpoints kept up
  wasapi_open_win.c      its endpoints opened: formats, periods
  wasapi_rt_win.c        its realtime thread
  winmm_win.c            Windows' MIDI in and out, the realtime threads (MMCSS)
  streamer.c             streaming's reader
  recorder.c             recording's writer
  latency.c              the round trip measured
  export.c               export
  freeze.c               freezing
  loader.c               the screen's loads behind
  livehint.c             the thread count a project was left on
  cpu.c                  the machine's cores
  installed.h            files that come with the program
  futex.h
  plugins/
    plugins.c            the run's plugins
    vst3_bundle.c        bundles found
    vst3scan.c           scans, cached
    vst3dev.c            a class as a device type
    vst3host.c           an instance's helper
    vst3link_posix.c     its process, shared block, wakes and channel on Linux
    vst3link_win.c       the same on Windows
    vstpreset.c          .vstpreset
    wine.c               the helper under wine
    vst3proto.h, vst3proto_kinds.h   the control socket's messages
src/os/                  the platform layer: files, paths, threads
  os.c                   what's the same on every platform
  os_posix.c             POSIX (Linux)
  os_win.c               Windows, through UTF-16
src/ui/                  the screen's logic, no ctui
  keys.c                 the computer keyboard
  picker.c               the device picker
  layout.c               a chain's panels and knobs
  arrange/               arrange.c, arrange_audio.c, arrange_tracks.c
  roll.c                 the piano roll
  rollctl.c              a clip's controller lanes in the piano roll
  midifile.c             a MIDI file put into the song
  sysex.c                a dump received, the SysEx folder
  projinfo.c             project info, a line at a time
  winframe.c             the window's own frame
  pen.c                  the device views' lines anti-aliased (ctui's look/paint.h)
  mixer.c                the Mixer's strips
  envelope.c             automation lanes
  tempolane.c            the tempo lane
  timeedit.c             a time selection's edits
  record.c               takes
  inputs.c               audio inputs
  mapping.c              macros and MIDI learn
  modmatrix.c            a device's modulation matrix
  rackmod.c              a rack's modulators
  lfoedit.c              an LFO's drawn shape
  fmedit.c               FM's view
  irview.c               a convolver's response drawn
  bands.c                a multiband's band display: its parts, handles, readings
  bars.c                 a graphic EQ's bands as bars
  curve.c                an EQ's curve: its nodes, response, spectrum
  filterbank.c           a vocoder's filterbank: its bands live, handles
  shaper.c               a saturator's curve: handles, the input swept
  levels.c               a gain tool's levels in and out: handles
  onset.c                a transient shaper's hit shaped, its gain live
  taps.c                 a delay's repeats: handles, its response kept
  decay.c                a reverb's decay: handles, its response kept
  widths.c               a stereo imager's bands: splits and widths
  response.c             a device's frequency response: nodes, its own kept
  steps.c                an arpeggiator's pattern over a chord held
  transfer.c             a dynamics device's transfer curve: handles, meter
  paramlist.c            a plugin's parameters
  browser.c              the browser
  projects.c             the Projects view
  recent.c               the recent projects (recent.json)
  templates.c            the templates
  help.c                 the keys
  lanepaint.c            a lane as pixels
  detailpaint.c          a clip's waveform as pixels
  monitor.c, monpaint.c, monpng.c   what a monitor shows
src/ui/screen/           the screen itself, on ctui
  screen.c               helpers, the run
  screen_frame.c         the frame
  screen_keys.c, screen_mouse.c   keys and mouse handed out
  screen_file.c          undo, the project file, imports
  menubar.c              the menu bar
  glyphs.c               the glyphs the window's font lacks, from fontconfig
  menus.c                the grid's, tempo's and key's menus
  arranger.c             the Arrangement drawn
  arr_edit.c, arr_keys.c, arr_menu.c   its edits, keys, menus
  arr_glide.c            the Arrangement, the devices, the notes and the
                         lists gliding on scroll
  lane_view.c            lanes in pixels
  auto_view.c            automation
  auto_menu.c            the automation lane's chooser
  range_view.c           time selections
  tempo_view.c           the tempo lane
  mixer_view.c           the Mixer
  roll_view.c, roll_edit.c   the piano roll
  roll_lane.c            its panel: velocities or a controller lane
  roll_sysex.c           its SysEx lane
  clip_view.c            an audio clip's detail
  tonal_jobs.c           the clips' renders made behind
  detail_view.c          its waveform in pixels
  chain_view.c, chain_menu.c   the devices' knobs, menus
  param_view.c           a plugin's parameters
  mod_view.c, mod_menu.c   a device's matrix, the knobs' menu
  lfo_view.c             an LFO's editor
  fm_view.c              FM's view
  conv_view.c            a convolver's picture
  bands_view.c           a multiband's band display
  bars_view.c            a graphic EQ's bars
  curve_view.c           an EQ's curve
  fbank_view.c           a vocoder's filterbank
  shaper_view.c          a saturator's curve
  levels_view.c          a gain tool's levels
  onset_view.c           a transient shaper's hit
  taps_view.c            a delay's repeats
  decay_view.c           a reverb's decay
  widths_view.c          a stereo imager's bands
  response_view.c        a device's frequency response
  steps_view.c           an arpeggiator's pattern
  transfer_view.c        a dynamics device's transfer curve
  monitor_view.c         a monitor's panel
  browser_view.c         the browser
  library_view.c         the library in the browser
  projects_view.c        the Projects view
  start_view.c           the start screen
  input_view.c           inputs
  record_view.c          recording
  export_view.c          export
  midiexport_view.c      Export MIDI
  info_view.c            project info
  sysex_view.c           the librarian's box: a dump received
  freeze_view.c          freezing
  autosave_view.c        autosaves
src/vst3/                ctui-daw-vst3: the only code that includes VST3
  main.c                 its verbs
  host.c                 the host's objects
  lists.c                event lists, parameter changes
  module.c               a module loaded
  instance.c             an instance made
  scan.c                 a bundle scanned
  hostcore.c             an instance on the block
  hosting.c              `host`: its threads and socket
  editor.c               a plugin's window
  runloop.c              VST3's IRunLoop
  main_win.c, hosting_win.c, module_win.c, editor_win.c   the same for Windows
src/cli/                 the command line
  main.c                 usage, dispatch
  cli_project.c          save, import, tree, pack, unpack, take, library, map
  cli_render.c           render, export
  cli_play.c             play, latency
  cli_screen.c           the screen
  cli_sysex.c            sysex: ports, send, receive
  cli_tty.c              the terminal under play (cli_tty_win.c: Windows' console)
  cli_plugins.c          plugins
tests/                   *_test.c, data/, vst3/plugin.c (a plugin of the suites')
tools/                   the scripts above, fl_convert.py (a folder of FL projects),
                         flp_census.py, flp_verify.py, frozen_census.py, winhost/,
                         plugin_cost.py (real plugins against the devices that
                         replace them, CPU), pw_meter.py (an outside meter for
                         a PipeWire client), coverage.py (`make COV=1
                         coverage`'s report), winbits.py with libm_bits.c
                         (Windows' bits against Linux's), win-deps.sh (the
                         codecs cross-built for `WIN=1`), dist-win.sh (the
                         package), win-screen.sh with
                         winsend.c (ctui-daw.exe driven under wine)
vendor/                  ctui, c-µdsp, vst3_c_api (submodules), minimp3
presets/                 factory presets
```

Headers sit beside their sources; `X_internal.h` files aren't listed.
