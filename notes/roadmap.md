# After v0.1: the roadmap (draft, 2026-11-27; the MIDI update decided 2026-11-28, its calls made the same day; the frame into v0.2 and Windows as v0.3 decided 2026-11-30)

What comes after the beta tag, in a proposed order to argue with. Nothing
here is decided until it's marked so; a call made moves into PLAN.md (the
step) and notes/daw.md (the decision). Sources: PLAN.md's "After v0.1"
sections and leftovers, notes/REVIEW.md's deferrals, notes/daw-gui.md.

## Proposed order

1. **v0.1.x: what daily use finds.** Fixes only, from the beta's users,
   beside everything below.
2. **v0.2: the MIDI update (decided 2026-11-28; out as v0.2.0-beta 2026-12-02).** MPE, MIDI files in and
   out, MIDI out to hardware, controllers and SysEx (below). The CC /
   pitch-bend lanes in the roll come with it.
3. **The dirt (deferred past v0.2, 2026-12-02).** daw.multiband's floor
   gating its makeup; a better saw and square at the top octaves (c-µdsp);
   dirt reading a stem (notes/dirt.md). Moves goldens: one deliberate commit.
4. **v0.2: the window's frame (decided 2026-11-30; out with it).** g4, moved up from
   v0.3: ctui-daw in a Vulkan window of its own, its menu bar the header
   bar (below, "The frame").
5. **v0.3: Windows (decided 2026-11-30).** Windowed only, built with
   clang (below, "Windows"). g3, a device in a window of its own, stays
   v0.3 too (notes/daw-gui.md).
6. **Measure, then decide:** the wine bridge's process per instance
   (yabridge's groups if it's per-process cost); the three devices slower
   than what they replace (Bitcrush, Transient Shaper, Reverb); the live
   xrun count missing late cycles; convolvers' spikes.
7. **The review's deferrals** (notes/REVIEW.md): the UI's blocking send to a
   helper (a deadline to decide), a streaming mp3 reader, Xvfb's access,
   wine's orphaned helper.
8. **The library by tags (an idea, 2026-12-04).** The browser over an
   index of samples and projects instead of their folders (below, "The
   library by tags"); after Windows.

## The MIDI update

Wanted (2026-11-27, widened 2026-11-28): per-note pitch, pressure and timbre
drawn and edited in the roll, played by the built-ins, sent to plugins,
recorded from an MPE controller; MIDI files imported and exported; MIDI out
to hardware synths, with their CCs and SysEx -- the user has synths to test
against.

### Where it stands (the code, 2026-11-28)

- **The events.** A note is on / pitch / velocity (`DAW_NOTE_EVENT`,
  engine/device.h; a block's `DAW_NOTE_AT` list beside `DAW_PARAM_AT`); a
  clip's DAW_NOTE the same plus its time. Nothing else travels with notes:
  no controller, bend, pressure or program event, no note id, no per-note
  curve.
- **MIDI in.** io/pw_midi.c: a pw_filter with one MIDI input port, linking
  itself to every hardware / bridge MIDI output (not Midi Through), decoding
  MIDI 1.0 bytes and UMP (engine/midi.c: running status, MIDI 2.0's channel
  voice; **SysEx skipped**, midi.c's 0xf0 case). Every channel of every
  keyboard plays the selected track (no arm, no per-track input, no
  channel filter, no zone); live controllers reach only that track's
  instruments, on channel 1's mappings; poly pressure isn't routed; no MIDI
  clock.
- **Recording.** Notes only: controllers, bend, pressure and the pedal
  aren't recorded (the pedal is held into the notes' lengths); one MIDI
  track records (the first armed).
- **MIDI out.** None: no output port, nothing sent to hardware, no clock
  out. (FL's "MIDI Out" channels are read only as LFOTool's trigger.)
- **MIDI files.** None: no .mid import or export (the importers are
  .dawproject, FL, utracker, SFZ).
- **The instruments** (synth, FM, sampler, granular) take bend and pressure
  as hidden parameters for the whole instrument, not per voice.
- **Plugins.** Live CCs go through VST3's IMidiMapping to parameters
  (vst3dev.c); never from clips; poly pressure and note expressions not
  sent; a plugin's own event output not read. `.dawproject`'s per-note
  expressions reported, not played.
- **Serum 2 probed** (2026-11-28, 2.1.5 Linux, VST3 3.7.12; a probe on
  src/vst3/'s module and instance code, not kept): its controller offers
  INoteExpressionController and INoteExpressionPhysicalUIMapping (no
  IKeyswitchController, no IMidiLearn). Four note expressions, on channel 0
  only (channels 1-15: none): Volume (type 0, unipolar, default 0.25),
  "Expr. X" (type 1, kPan's id; bipolar, absolute), Tuning (type 2,
  bipolar), "Expr. Y" (type 5, kBrightness's id; bipolar, absolute). Its
  physical mapping: X movement -> Tuning, Y movement -> Expr. Y, pressure ->
  none (so pressure goes as VST3's poly pressure event). Its IMidiMapping on
  all 16 channels: CC 0-127 and aftertouch each a proxy parameter per
  channel ("CC74 Chan 3", "Aftertouch Chan 3"), but **pitch bend one shared
  parameter on every channel** (516000001), and CC 1 the Mod Wheel on every
  channel. So MPE as channel-per-note over IMidiMapping would lose per-note
  bend: Serum 2 takes MPE as note expressions -- notes on channel 0 with
  their ids, pitch as Tuning, timbre as Expr. Y, pressure as poly pressure.
  Event buses: 16 channels in, and an event output bus (16 channels).
- **The roll.** No CC / pitch-bend lanes; d6e's "clips hold notes; CC lanes
  would be automation", reversed by m0 (controllers live in the clip).

### The steps (in m0's order: hardware first)

- **m0 the calls**: made (session 129; below, and notes/daw.md "m0: the
  calls").
- **m1 the events** (built, session 129: notes/daw.md "m1 built"). One event stream for a block beside the notes:
  controller (7-bit and 14-bit / NRPN), bend, channel and poly pressure,
  program (with bank select), a note id on every note event, SysEx as a
  reference into a pool the song owns (allocated when it's built: the
  realtime rules). score.h's stream and the plan's per-block lists carry
  them; devices that don't take one ignore it. A guarded test.
- **m2 controllers in clips.** A clip's own controller lanes (CC, bend,
  pressure, program), saved, undone, copied, split and joined with the
  clip; played as events to the track's instrument; the roll's lanes under
  the notes, drawn and edited as the automation lanes are (points,
  tension). Recording fills them (d4c's leftovers: controllers, bend,
  pressure, the pedal).
- **m4 MIDI out.** An output port on the driver (the filter's), linked to
  the ports picked (as MIDI in links itself). Two devices, as Ableton's and
  Bitwig's: **External Instrument** (the track's notes and controllers out
  to a port / channel, the synth's audio back from an input, its latency
  compensated -- d9b's graph, the round trip measured or set) and a plain
  **MIDI Out** (no audio back). Events placed at their frame in the cycle;
  MIDI clock and start / stop / song position out (and in, later). Program
  changes from a clip or the track. `make test-pw` gets a loopback (out
  into in) to check the bytes and their timing.
- **m3 MIDI in, per track.** A MIDI track's input: a port (or all) and a
  channel (or all); arm and monitoring as audio tracks have; several MIDI
  tracks recording at once. Multitimbral hardware and a controller per
  track need it.
- **m5 SysEx.** Decoded on the way in instead of skipped; sent out; a
  clip's SysEx at a time (a patch sent at the song's start or a bar);
  a dump received into a file and a `.syx` file sent to a port (the browser
  and the CLI: a librarian's two halves, nothing per synth). The bytes are
  outside input: the parser fuzzed.
- **m6 MIDI files.** `.mid` import (SMF 0 and 1: a track per track or per
  channel, the tempo map and meters, notes, m2's controllers, programs,
  names, SysEx) through `ctui-daw import`, SONG and the browser (a file
  dropped onto a track a clip); export of a clip, a track or the song (the
  tempo map, every MIDI track's clips flattened, controllers and
  automation as CCs where they map). A new parser of outside input: fuzzed
  (tools/fuzz.py `smf`), a golden and a round trip.
- **m7 MPE.** On m1's note ids:
  - e1 the model: a note's expression curves (pitch in semitones,
    pressure, timbre / CC74; points as automation's, relative to the
    note's start), saved, undone, copied with the note. A clip's notes stay
    sortable as now.
  - e2 the engine: expression events keyed by the note id; a voice found by
    its id.
  - e3 the built-ins: per-voice bend / pressure / timbre as modulation
    sources (the synth's matrix gets them; FM, sampler, granular their bend
    and a destination or two).
  - e4 the roll: a lane under the notes for the selected note's curves
    (pitch drawn over the note itself, Bitwig's way, is the other choice),
    drawing and moving points as the automation lanes do.
  - e5 in and out: MIDI in as an MPE zone (lower / upper, a channel a
    note, the master channel's bend for all), recorded into e1's curves;
    MPE out to hardware on m4's port; plugins sent VST3 note expressions
    (tuning, brightness; pressure as poly pressure) where they take them --
    the scan records each plugin's (INoteExpressionController's list per
    channel, the physical mapping: a scan version bump) -- else MPE on MIDI
    channels (only where IMidiMapping gives bend a parameter per channel); `.dawproject`'s per-note expressions imported; m6's files
    with MPE in them.
- **m8 plugins' MIDI.** Clips' controllers to plugins (m2's lanes through
  IMidiMapping, or the parameter it names); poly pressure; a plugin's event
  output bus read, fed to another track or to m4's port (an arpeggiator
  plugin driving hardware).

m1 first: everything after it is events. m4 comes before m3 so the user's
synths (Volca Bass, Volca Kick, TD-3) play after three steps: notes, CCs and
clock out. m3 and m5 make the hardware playable both ways; m6 is
self-contained and could go anywhere after m2; m7 needs m1 and m2's lanes
in the roll. The numbers stay the names.

### The calls (m0, session 129; all the proposed ones)

- **Controllers** live in the clip (m2); automation stays for the devices'
  knobs. d6e reversed.
- **MIDI out**: External Instrument and MIDI Out as devices, one port and
  channel each.
- **The clock**: out only; following one is the tempo map's, later.
- **SysEx**: generic -- in, out, timed events in clips, `.syx` dumps and
  sends. No per-synth librarian.
- **MPE's curves**: per note, relative to its start, in a lane for the
  selected note; transposed they stay, moved or quantized they travel,
  split each half keeps its share, joined they're joined.
- **MIDI 2.0**: later; m1's events wide (floats / 32-bit, note ids) so it's
  the driver's change.
- **MIDI files**: type 1 a track per SMF track, type 0 by channel; export
  drops automation with no CC and lists it.
- **The hardware**: Volca Bass, Volca Kick, TD-3 (no MPE: m7 tested with a
  software synth or a controller). The TD-3's slide is two overlapping notes,
  its accent a velocity: m4 keeps overlaps as they are, offs before ons
  where notes only touch.

## The frame (v0.2; decided 2026-11-30)

Wanted: a window frame of ctui-daw's own when it runs windowed (`-w`) --
the menu bar as the header bar, the project's name, minimize / maximize /
close, a drag on it moving the window.

### Where it stands (the code, 2026-11-30)

- `-w` opens no window itself: it asks ctui-wm's ctui-host for one over
  the link (vendor/ctui/src/link/hostwin.h; screen.c's
  ctui_hostwin_open), the compositor's frame around it. Linux only
  (SCM_RIGHTS, memfd). The link carries no move / resize / minimize /
  maximize, so a frame drawn by ctui-daw couldn't act (notes/daw-gui.md
  g4: why it was v0.3, waiting on ctui-wm).
- ctui has a window inside the app as well: vendor/ctui/src/vk/host.h
  (ctui-mus uses it; its Makefile builds it only where Vulkan, glslc,
  wayland-client / -scanner / -protocols and xkbcommon are). Its Wayland
  half already asks for xdg-decoration and offers a frame of the app's
  own (wl.h: ctui_wl_decorate, _own_frame, _states, _move, _resize,
  _minimize, _maximize), but CTUI_HOST doesn't pass them on: host.h has
  no frame call. ctui-daw links neither vk/ nor wl/.

### The steps

- **g4a ctui's host frame** (in ../ctui, its tests; then the pointer
  bumped here): CTUI_HOST asks for the app's own frame before its first
  present and passes the states, move (from the press being handled),
  resize by edges, minimize and maximize through. A frame stays the
  app's to draw: ctui draws none.
- **g4b ctui-daw in a window of its own**: vk/ and wl/ linked where their
  dependencies are (ctui-mus's way: without them the binary is what it is
  now); `-w` takes ctui-host over the link when there is one (as now),
  else opens its own window through CTUI_HOST. The same screen either
  way; `make check` builds both.
- **g4c the frame**: the menu bar as the header bar -- the project's name
  (unsaved marked), minimize / maximize / close at its right, a drag on
  its empty part moving the window, a double click maximizing; the edges
  resizing; dimmed when not active, square when maximized or tiled, none
  when fullscreen. Close asks as quit does. Over ctui-host's link the
  compositor's frame stays (until the link carries the messages: ctui-wm's).
  Its logic headless in the suites (where a click lands: a part of the bar,
  an edge), the screen's cases in tools/screens.c.

g4a before g4b before g4c. Windows' window (w2) is the same CTUI_HOST
with a Win32 half, so the frame goes there unchanged.

### The calls (g4c, session 137; mine, the user's "get going")

- The frame is always ours in our own window (no key for the
  compositor's: one that insists on its own frame gets it anyway).
- The header bar is the menu bar's row: no row of its own.
- The window's buttons work whatever's open (a dialog, the Projects
  list): close asks as quit does.

Built: notes/daw.md "g4 built".

## Windows (v0.3; decided 2026-11-30)

Wanted: ctui-daw on Windows, windowed. Built and tested from Linux;
shipped at the end to the user's Windows VM for a test by hand.

### Where it stands (the code, 2026-11-30)

- **The compiler.** About 30 files (with c-µdsp's) use GCC / clang vector
  extensions (vector_size, __builtin_shufflevector / _convertvector,
  __builtin_shuffle) and attributes: MSVC can't build them; clang can,
  for Windows. The portable half of src/vst3/ already builds with mingw
  (tools/winhost/, `make test-wine`).
- **The engine.** Free of the OS but for pool.c / engine_internal.h
  (pthreads, a syscall for the thread's id, its core).
- **The bits.** -ffp-contract=off holds on clang; but the engine and c-µdsp
  call libm (sin, cos, tan, pow, exp, log, log2, log10: ~100 places), and
  Windows' libm (UCRT / mingw's) may round otherwise than glibc: the
  goldens could move. Not measured yet (w0).
- **The OS's calls** (src/io/, src/io/plugins/, src/vst3/, src/cli/,
  src/import/, src/ui/screen/): pthreads, poll, pipe2, socketpair,
  eventfd, posix_spawn, mmap, dlopen, clock_gettime, XDG paths.
- **Audio and MIDI**: PipeWire only (io/pw*.c).
- **The screen**: a terminal (termios, poll, kitty's graphics) or a
  window through ctui-host (Linux only). Windows' terminals have no
  kitty graphics, so windowed only.

### The calls (2026-11-30, the user's)

- **clang, not MSVC**: llvm-mingw, cross-built from Linux, the suites run
  under wine (a prefix of our own, as `make test-wine`'s); the vector
  code stays as it is.
- **Windowed only**: CTUI_HOST with a Win32 half (ctui's); no terminal
  mode on Windows for now.
- **Audio**: WASAPI and ASIO (Steinberg's SDK, opened up: its licence
  checked at w3). **MIDI**: WinMM (1.0); Windows MIDI Services (UMP)
  later.
- **Plugins**: Windows VST3s natively, still a helper process each (a
  crash stays the helper's); no wine bridge there.
- **The bits**: the same renders as Linux is the aim; w0 says what it
  takes.
- **The last step**: a build to the user's Windows VM, by hand.

### The steps

- **w0 measure**: the headless library and its suites cross-built with
  llvm-mingw, run under wine: what fails to build (the shim's size), and
  which goldens move (libm). Nothing of ctui's needed.
- **w1 the platform layer**: threads (the pool, MMCSS for the realtime
  ones), time, spawn / pipes / shared memory for the helpers, dlopen,
  the config's and cache's folders (%APPDATA% / %LOCALAPPDATA%), UTF-8
  paths (the manifest's code page). The bits fixed as w0 says.
- **w2 the window**: ctui's CTUI_HOST on Win32 + Vulkan (keys, the mouse,
  resizes), g4's frame on it (WM_NCHITTEST).
- **w3 audio and MIDI**: WASAPI (shared and exclusive), ASIO; WinMM MIDI
  in and out; the driver's tests against what wine offers, the rest by
  hand.
- **w4 plugins**: the helper as a Windows process, the scan of Windows'
  VST3 folders, the editors' windows parented to ours.
- **w5 the build**: a zip or an installer, the shaders and fonts inside;
  the user's VM, by hand.

### w0 measured (2026-12-02)

The toolchain: the system's clang (`--target=x86_64-w64-mingw32`) over the
mingw-w64 packages already here (headers, crt, winpthreads, gcc's libgcc)
builds and links; llvm-mingw isn't needed. It links against UCRT
(api-ms-win-crt-*). winpthreads must be linked static (`-static`), or wine
can't find libwinpthread-1.dll.

**What fails to build** (`-fsyntax-only` over every source, the POSIX
headers stubbed so the first missing one doesn't hide the rest): 291 of 340
files build as they are, all of src/engine/ but pool.c and all of c-µdsp's
vector code included. The 49 that don't, by kind:
- *the engine*: pool.c only (futex, gettid).
- *files* (import/, io/wav.c, ui/projects.c, ui/browser.c): `st_mtim` (32
  uses), `mkdir(p, mode)`, `O_CLOEXEC` / `O_DIRECTORY`, fsync, lstat,
  realpath, readlink (`/proc/self/exe`), symlink / link, utimensat, pread,
  strcasestr, strndup.
- *memory*: `aligned_alloc` / `posix_memalign` (10 places): UCRT has neither,
  and its `_aligned_malloc` needs `_aligned_free`, not free() -- each place's
  free must change with it.
- *processes and pipes* (io/loader.c, io/kitty.c, io/plugins/, the helper's
  side): posix_spawn (5 sites), pipe / pipe2, poll (11), socketpair,
  eventfd, mmap / shm_open / memfd_create, waitpid / kill, sigaction.
- *threads and scheduling*: io/driver.c's sched_getscheduler, io/cpu.c's
  sysconf.
- *ctui*: json.c's `locale_t` / newlocale / strtod_l, jsonedit.c's fchmod /
  realpath, look/drawn.c's getuid, and core/io.h's `fd_set` (json/buf.c and
  look/ include it); core/term.c, input.c, gfx.c are the terminal (not
  wanted on Windows). These are ../ctui's changes.
- *the tests*: the same calls, plus `system("rm -rf ...")` for cleanup in 20
  suites, and M_PI (mpe_test).
- *the names*: mingw's sys/stat.h pulls in io.h, whose `dup` clashes with
  model.c's static `dup`; `windows.h` anywhere shared breaks
  OUT, POINTS, ERROR, send (enum and type names of ours): the platform layer
  keeps windows.h inside its own .c files.

**What runs** (a throwaway shim -- futex on WaitOnAddress, the stat fields,
every allocation of ours on `_aligned_malloc` -- with libsndfile, libFLAC,
vorbisfile and opusfile stubbed out, and the realtime guard too): 45 of
the 58 suites link; under wine (11.23) 33 pass whole, and every failure in
the other 12 is the shim's: the stubbed codecs (an .ogg, a .flac, a WAV
written through sndfile: audio, convolver, freeze, export), the stubbed
guard (engine's and plan's out-of-memory runs), the `rm -rf` cleanups
(behind, flp, khs, record, monitor), one mkdtemp. utrk_test's goldens,
smf_test's, stream_test pass. The 13 that don't link are the processes,
pipes, mmap and PipeWire suites (bridge, driver, loader, plugins,
projects, threads, ui, vst3...): w1's.

**The bits.** Wine's libm (UCRT's under wine: musl's code, not
Microsoft's) against glibc's, a million inputs each, in the ranges the
engine uses: exp2, expf, logf, log2f, powf agree on every one; log, log2,
exp, pow, expm1 on all but a few hundred (glibc and musl share ARM's
optimized-routines there); sin, cos, tan, atan, log10, sinf, cosf, log10f
differ by 1 ulp on 1-4 % of inputs, tanh on 4 % (up to 2 ulps), hypot on
14 %. Yet 11 of the user's projects rendered (60 s each, no plugins, the
default x86-64-v3 build) came out the same bits on both, but one, whose
.flac sample the stubbed decoder refused: the engine computes those
functions in double and keeps floats, and a 1-ulp double rarely survives
the rounding to float. So the goldens hold under wine; what Microsoft's own
UCRT (on the VM, not wine) does is still unmeasured, and the suites alone
wouldn't show it: their only render goldens are utracker's fixtures
(sample playback, hardly any libm).

So for w1: the platform layer's list is the one above; the codecs need
mingw builds (libsndfile, libFLAC, libogg, libvorbis, opus / opusfile)
cross-built or taken prebuilt; the tests' cleanups go through a function of
ours instead of a shell. For the bits: the libm comparison and a render
harness run on the VM's real UCRT first -- if it agrees as wine does, the
engine's libm stays; if not, the functions that differ get our own
implementation, the same on every platform.

### The bits on the real UCRT (2026-12-22)

The kit on the user's VM (Windows 10.0.19044, a Ryzen 7 5800X on both
sides). The first run measured no render: ctui-daw.exe never started
(no output, no file; the VM's display is QXL, and with vulkan-1.dll hidden
wine fails the same silent way). The kit's exe now loads Vulkan at its first
call, and a render that fails is counted apart from one that differs.

libm, 262144 inputs each: 24 of 25 functions differ from glibc's (fmod
doesn't), nearly all by 1 ulp: exp2 and exp2f on 38 % of inputs (2 ulps at
most; under wine they agreed on every one), hypot 16 %, expm1 9 %, log1p 5 %,
tan, atan, log10 4 %, sin, cos 3 %, powf 0.08 %.

The renders, without plugins: the user's six the same bits; of genproj's
three (our synths; the user's projects have none of them) house the same,
dnb 3.87 % of samples apart by at most 6.0e-7 (-146.6 dB against the song),
dubstep 10.32 %, 7.0e-7 (-142.1 dB).

Which function: each nudged by an ulp at its measured rate on Linux
(LD_PRELOAD), genproj's three rendered. Only powf and cosf move anything;
the doubles, exp2 too, don't outlive the rounding to float (in these songs:
not a proof). On the audio's path they were called from three places:
automation.c's daw_mixer_db_gain and external.c's gain (powf), and c-µdsp's
fx/gain.c, the pans (cosf, sinf; sincosf in the Linux build).

So the engine's libm stays but for those, which are c-µdsp's own arithmetic
now (udsp_db_gain, udsp_pan_gains over udsp_sin_pi). Nudged again, no
function moves genproj's songs; no sinf, cosf or sincosf is left in the
program, and c-µdsp's one powf lays out the spectrum's bars.

### w1 built (2026-12-03)

The platform layer is src/os/ (`daw_os_*`; os.h, thread.h, os_posix.c,
os_win.c, os.c): files (mkdir, lstat, mtime to the nanosecond, same_file,
set_mtime, fsync, rename replacing, pread), paths (realpath, is_absolute,
exe_path), folders' entries (opendir's: mingw's own take no path past
MAX_PATH), the user's folders (XDG's, absolute only, as the spec says; on
Windows %APPDATA% for config and data, %LOCALAPPDATA% for cache and state,
an absolute XDG variable still first: the suites set them), a wake
(eventfd; an event), aligned memory, cores, the futex (WaitOnAddress),
gettid, an absolute sleep (a high-resolution waitable timer), whether a
thread is realtime, strcasestr, memmem. windows.h stays in os_win.c. The
engine takes thread.h alone (`make boundary`). Windows' paths go in and
come out UTF-8 with '/': the manifest (src/os/ctui-daw.manifest) makes UTF-8
the code page for the C runtime's own calls, the layer's go through the W
calls, and a long absolute path gets `\\?\` (Windows lifts MAX_PATH
without it only where a registry switch is on).

The codecs: tools/win-deps.sh cross-builds libogg, libvorbis, FLAC, opus,
opusfile and libsndfile (the versions this machine has, each tarball's hash
pinned) into ~/.cache/ctui-daw/mingw, and Vulkan's headers and import
library for w2. `make WIN=1` builds build-win/ and ctui-daw.exe; `make
WIN=1 test` runs the suites under wine in our own prefix: 54 suites pass
(the plugin helper's three and the driver's wait for w4 and w3). The tests'
`rm -rf` is daw_test_rm_rf().

Stand-ins until their step: src/io/plugins/vst3host_none.c (w4: every
bridge call says there's no plugin hosting yet), src/cli/cli_win.c (w3:
play and latency say they aren't there yet), kitty's palette none. Spawn,
pipes and shared memory, and loading a library, are only the plugin
helper's: they move to w4. MMCSS for the realtime threads moves to w3,
with the audio that runs them.

**The bits, the kit.** `tools/winbits.py kit` builds what the VM runs
(build/winbits/winbits-kit.zip, run.bat): libm_bits.exe (25 functions,
2^18 inputs each, against this machine's glibc by hash) and ctui-daw.exe
rendering seven of the user's projects (no plugins on either side: VST3_PATH
and the wine bridge off here), each render's data chunk hashed against
this machine's. Under wine all seven come out the same bits; the real
UCRT's answer waits for the VM.

### w2 built (2026-12-03)

ctui's window host on Windows (ctui's src/win/, uncommitted there with the
rest): win32.c gives the calls of wl.h that vk/host.c and present.c make,
over a Win32 window, so those two take either; present.c makes a Win32
surface, host.c's loop waits on a waitable timer and the thread's messages.
ctui's core loop on Windows waits with MsgWaitForMultipleObjectsEx
(win/wait.c: the source's handle, the io watches' handles -- a watch's fd is
a HANDLE's value there --, the messages). term.c, gfx.c and drawn.c build on
Windows with the terminal's parts off (no terminal there: ctui_init() says
so); win/hostwin_none.c says there's no ctui host.

Keys go through Windows' translation (WM_CHAR: the layout, dead keys,
AltGr), a chord that types nothing (ctrl+1) by ToUnicode with shift alone;
ctrl+letter its control byte, Backspace 0x7f, shift+Tab BACKTAB, as wl.c
gives them; `base` the US place by scancode. The mouse by cell, a drag kept
past the window's edge (SetCapture). The frame ours: WM_NCCALCSIZE takes
Windows' away, WM_NCHITTEST makes the edges resize, a caption drag is
Windows' own move (its snapping). Scale per monitor (per-monitor DPI aware
v2). The glyphs the window's font lacks come from Windows' own fonts
(Segoe UI Symbol first). The screen opens its own window by default on
Windows, the null driver until w3.

Checked under wine (`tools/win-screen.sh`: sway's private X server, lavapipe,
tools/winsend.c's SendInput, grim's pictures): the screen as on Linux, Esc,
`?` (shift through WM_CHAR), a click on the menu bar, the frame's close; 0 %
of a core idle. The clipboard and drops aren't the screen's on Linux either:
nothing to port. Not yet seen: the real Windows (the VM: the frame without
wine's caption, DPI, the console window a double click opens -- w5's), and
the window's contents while Windows moves or resizes it (its modal loop:
they follow when it's let go).

### w3 built (2026-12-22): WASAPI and WinMM; ASIO skipped for now

`wasapi` (shared, Windows' default driver) and `wasapi-exclusive`
(src/io/wasapi_win.c, _open_win.c, _rt_win.c); MIDI through WinMM and the
MMCSS threads apart from them (winmm_win.c, win_internal.h), so an ASIO
driver takes both as they are.

- Two threads: a realtime one runs the cycles on the output's event, a
  control one owns COM and hands it what's open as a set replaced whole.
  Without an output the cycles run by the clock and it's looked for once a
  second; the default output is followed.
- Shared: IAudioClient3's small periods when the mixer runs at the project's
  rate and the quantum fits them, else the engine's 10 ms with Windows'
  converter; a cycle is a whole number of periods. Exclusive: the device's
  own buffer, the first of float, 32, 24 and 16 bits it takes at the
  project's rate, refused otherwise. One stream throughout, idle too: a
  change of period would cut what still rings.
- Inputs: shared streams, one a device, read by the output's cycles through
  a ring.
- MIDI in is timed as it arrives and placed a cycle later at its frame. MIDI
  out is sent by a thread a port when due, a cycle on
  (DAW_DRIVER_INFO.midi_out_latency, taken off the engine's delay); a
  SysEx's pieces are put together and sent whole.
- `play` and `latency` are cli_play.c's on both systems, the terminal in
  cli_tty.c / cli_tty_win.c.

Measured under wine on a Pulse server of its own (tools/pulse-private.sh):
no xruns at 256; `latency` over the sink's monitor 1792 frames reported and
1792 measured at 256, 4320 and 3824 at 1440 (a period over). A CC and a note
240 frames apart came back 234 to 240 apart.

**ASIO's licence.** Since October 2025 the SDK is GPLv3 or Steinberg's own
agreement (royalty-free, signed by the licensee). GPLv3: MIT code may be
combined with it, but a build with ASIO in it is then distributed under
GPLv3. The agreement: signed by the user, its terms on the SDK's files to be
read before any go into a public repo.

Skipped for v0.3 (the user's call, 2026-12-22), to be reconsidered. The
user's idea for then: bring your own SDK, a build flag naming its folder
(`make WIN=1 ASIO_SDK=DIR`, say), so neither the repo nor our builds carry
any of it; whoever builds with it has the SDK's terms to keep. To check
then: what those terms say of our driver's own source calling it.

### w4 built (2026-12-24): the plugins' helper, the scan, the editors

`ctui-daw-vst3.exe`, the wine bridge's helper, beside ctui-daw.exe (`make
WIN=1` builds both; mingw's gcc for the helper, as `make winhost`). The DAW's
side is src/io/plugins/vst3link_win.c, behind the same vst3link.h as Linux's.

- The block is a file mapping, a block's wakes two events, the control
  channel a pipe each way (one duplex pipe would have the helper's blocked
  read hold up its writes), our ends overlapped so a read waits for a while
  and stays pending. The helper inherits those five handles and no others.
- A nap is bounded by a high-resolution timer, not the wait's own timeout
  (the system's tick, up to 15.6 ms, is past a block's deadline).
- The helpers are in a job that ends with the DAW, however it ends. No
  crash dialogs.
- The helper's block thread is MMCSS "Pro Audio", as the DAW's own.
- Searched: %LOCALAPPDATA%/Programs/Common/VST3, %COMMONPROGRAMFILES%/VST3,
  or VST3_PATH's (';').
- The editor (src/vst3/editor_win.c): a window of the helper's, not owned by
  the DAW's -- an owner in another process ties the two's input together, and
  a plugin that hangs would hold the DAW up. So it can end up behind ours.
  Per-monitor DPI, the scale told to the plugin (IPlugViewContentScaleSupport).
  Under the wine bridge there's still none.

Measured under wine, ctui-daw.exe hosting (n) against ctui-daw's wine bridge
(b), 93 blocks of 1024 (`plugins --try`): Dirt 1.181 ms a block (n), 1.152
(b); Phase Plant 0.061, 0.061; Carve EQ 0.133, 0.132; the same peaks, latency
and state sizes. A parameter's text 0.22-0.29 ms (n), 0.06-0.08 (b): wine's
pipes. A plugin that hangs live is late after 5.4 ms, the block 5.3. The
winhost prefix's plugins all scan (48 s, beside other work).

### w5 built (2026-12-24): the package

`make WIN=1 dist-win` (tools/dist-win.sh): ctui-daw-VERSION-windows-x64.zip,
5.7 MB, unpacked anywhere and run. A zip, no installer: nothing needs
registering, and an unsigned installer is asked about just the same.

- **Two programs of the same objects**, 6.2 MB each: ctui-daw.exe linked as
  a windowed program (no console opens with it) and ctui-daw.com as a
  console's. A shell looks for .com before .exe, so `ctui-daw render ...`
  prints and is waited for. One windowed program with AttachConsole isn't:
  the shell wouldn't wait. FreeConsole in a console program flashes one.
- Without a stderr (cli_gui_win.c) what's said there goes to a temp file,
  shown in a message box when the program ends in an error.
- **vulkan-1.dll loads at its first call** (a delay import library from the
  loader's .def). The screen looks for the DLL before opening its window (a
  delay load that fails is an exception) and says what's missing.
- An icon (src/os/ctui-daw.svg, the .ico made from it by hand: rsvg-convert,
  magick), a version resource.
- Shaders and the font were in the program already. The licences of what's
  linked in are in licenses/; libsndfile's LGPL, linked statically, is met by
  the public source and build: worth a second look before a release.
- Not signed.

Under wine, from a folder with a space and a u-umlaut in its name: the
window opens; started detached with no handles, without vulkan-1.dll and
with no driver, the box says which; a render without plugins is Linux's file
byte for byte.

A VM without a GPU driver needs the Vulkan runtime and lavapipe
(docs/windows.md); those steps haven't been tried on Windows.

## Project info (v0.3, beside Windows; decided 2026-12-04; built, session 143)

The user's: FL's project info window -- the common tags, set per song.
What's there (2026-12-04):
- The decoders read the tags (io/decode/format.h: title, artist, album,
  album artist, genre, date; ID3, FLAC, Ogg, RIFF); nothing writes them.
- The export writes WAV and FLAC through libsndfile (io/wav.c), whose
  sf_set_string covers both (LIST/INFO; Vorbis comments). No MP3 out: ID3
  only if that comes.
- .dawproject carries metadata.xml (title, artist, album, genre, comment,
  ...); dawproject/ doesn't read it. FL's project info is events the flp/
  parser skips.

The shape: a block on the song (title, artist, album, genre, year, track,
comment, copyright; BPM and key from the song where a format has them),
project.json's, absent in older files; File > Project info...; the export
and `ctui-daw render` (options over the block); both importers. A parser
change: fuzz.

## The library by tags (an idea, 2026-12-04; after Windows)

The user's: project info (above) as the start of a library -- the
browser over what's known about the files rather than where they are;
sample packs make it large. And an indexing engine of our own, from
ctui-files' (ctui-wm's notes/files-search.md, f6).

What's been measured:
- The user's places (2026-12-04, warm): 21 816 audio files in 950 folders
  (the FL packs, the two sample drives' folders, the projects); found by
  `find` in ~60 ms all told.
- ctui-files (f6, built, session 204 there): a name index doesn't pay
  while the cache is warm; the fields worth computing are what's worth
  keeping. Its index: one JSON file in sections (the folder tree, names,
  dense and sparse columns, a posting list per tag), mmap'd, a section
  parsed only when a query names it, by a scalar record reader; fresh
  without a daemon (folders' mtimes stat'ed, a change file appended, a
  rebuild past a share); tags in xattrs (`user.xdg.tags`, Dolphin's
  rating and comment), so they follow a move. Whole: fileindex.c,
  ixbuild.c, ixchanges.c, ixsearch.c, xtags.c; a fuzz target.
- Not built anywhere: ctui-wm's notes/json-cache-engine.md (a SIMD
  structural pass, a tape); files-search.md measured it as not needed
  behind a walk.

What that says for a DAW's library (to argue with):
- At ~20k files a walk is cheap; what's dear is what a sample's file
  doesn't say: its length, loop or one-shot, BPM and key, loudness, a
  kind (kick, hat, pad...), a fingerprint for duplicates across packs.
  Those are the "smart" part, worth an index: computed once per file
  (mtime + size keyed) in the background, read in milliseconds.
- Projects join it through their info block (above) and the library
  scan's per-project cache (import/library.c), already keyed the same
  way.
- f6's layout and freshness fit as they are. Lift them (as utrk/ was,
  keeping their names) or move them into ctui for both: to decide when
  it starts. xattrs aren't on Windows' NTFS as user.* (alternate data
  streams), nor on exFAT drives: a tags file of our own beside them
  there.
- The browser keeps the folders under it (a place stays a place); the
  index adds views: by kind, BPM, key, pack, tag, and a query line
  (ctui-mus's language or files-search's).

## Inbox

New ideas land here first, one line each, then get a place above.

(Empty: MPE (2026-11-27) and MIDI files / out / CC / SysEx (2026-11-28)
became the MIDI update.)
