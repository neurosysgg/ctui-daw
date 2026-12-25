# Working on ctui-daw

`PLAN.md` first: the state, what's next, what's open. `HISTORY.md` is
how it got here (the session log, newest first, and what each step
measured) -- look things up there instead of re-deriving them. At the
end of a session its entry goes on top of HISTORY.md, PLAN.md is
brought up to date, done items leave it. The study behind the whole
thing (the pieces, the order d0-d6, the calls made) is
`notes/daw.md`; a decision that changes it is written there too.
The other studies sit beside it in `notes/` (vst-replace.md the plugins
replaced on import, daw-threads.md the engine on several cores,
render-tests.md and flp.md the FL import, dsp-cache.md, daw-perf.md,
daw-compare.md, daw-library.md, daw-pixels.md, daw-gui.md the device view's overhaul, self-improving.md's s7,
dirt.md the noise and aliasing of a stack of squashes,
settings.md the settings, themes, keybinds and the start screen,
roadmap.md what comes after v0.1);
`notes/REVIEW.md` the pre-release review.

Commit messages: a headline saying what the commit does, then a bullet per
file or folder (`- path: what changed`), tests grouped as `- tests/: ...`;
no measurements, reasons or session notes -- those go in HISTORY.md or
notes/ -- and no third-party plugin names ("the reference plugin").

Base conventions come from `vendor/ctui/CLAUDE.md` (philosophy, code
style, testing); only the differences are here.

## Names

`DAW_` types, `daw_` functions, prefixed by module (`daw_tempo_*`,
`daw_plan_*`, `daw_render_*`, ...). Lifted code keeps its own names and
style: `src/import/utrk/` is utracker's song.c / song.h / fx.h (utrk_*,
4-space indent; one change, a ternary with identical branches in
song.c's writer), and `make format` leaves it alone.

A name says what the thing is (`track`, `n_frames`, `is_recording`), a
library's or a format's own words and the letters of a formula excepted
(`cid`, a filter's `b0`). The short ones that stay are in `NAMES.md`: a
new one goes there too, in plain words. Struct fields keep the names they
have.

Layout is ctui's (`.clang-format`, `make format`): always braces, `else` on
its own line after a blank one. By hand: a declaration and a statement a
line, a blank line between steps, a comment above what it's about.

## The one hard boundary

**`src/engine/` does no I/O and never includes ctui, libsndfile or
PipeWire** (`make boundary`; snprintf for its error strings is all it
takes from stdio). The one exception is ctui's `src/undo/`, which is libc
only: `edit.c` includes `undo.h` through `-Ivendor/ctui/src/undo`, the
only part of ctui on the engine's include path. It's what keeps the engine testable headless and
deterministic, and the same code the realtime thread (d1), the offline
render and the tests run. Files, devices and screens are `src/io/`,
`src/import/` and `src/ui/`'s. The screen's logic (`src/ui/*.c`, `arrange/`:
keys, layout) includes no ctui either, so the suites test it headless (bar
`src/ui/pen.c`, the pictures' lines through ctui's `look/paint.h`: pure
pixels); only `src/ui/screen/` draws with ctui, and only the binary links it
(`make boundary` checks both).

## Realtime rules

`daw_engine_process` and everything under it -- `daw_plan_process`,
`daw_plan_note`, `daw_plan_param`, `daw_plan_start`, every device's
`process` -- run on the realtime thread: no allocation, no locks, no
I/O, no waiting, no recursion over the tree. Everything is allocated
when a song is built (the UI side) and freed there after the realtime
side hands it back (never before it's done reading it: engine.c's
CMD_SONG, engine_ui.c's side of it). A device's state is what its type's `size()` says, zeroed by
the engine; a device's `set_param` is the UI side's, before the instance
plays -- afterwards every change reaches it through `process` (a kept
instance's through the plan's pending list, a knob's through
`daw_engine_param`). New devices follow VST3's processor (device.h's
table) and smooth their own parameters (c-µdsp's smooth.h). The suites
check it: `tests/rt_guard.h` (wrapped malloc / free / mutexes, counted
while a thread is guarded); a new realtime path gets a guarded test,
and a change to the engine's threads a `make TSAN=1 test`.

## Bits

Built with `-ffp-contract=off`: a render is the same bits on every
compiler and target. Golden renders are compared sample for sample, no
tolerance (`tests/utrk_test.c`). A change to the engine's or c-µdsp's
arithmetic that moves a golden is either a bug or a deliberate change
-- the latter says so in its commit and regenerates the golden with the
reason. Check renders under `make ARCH= test` (the default build is
x86-64-v3, AVX2; this one SSE2, in build-sse2/) and `CC=clang
BUILD=build-clang` too: the vector paths must give the scalar bits.

## Submodules

`vendor/ctui` and `vendor/c-µdsp` are pinned commits of the checkouts
`../ctui` and `../c-µdsp`: never edit them in place.
DSP blocks (generators, filters, effects) go into c-µdsp (decided,
session 1) with its tests and bench (its CLAUDE.md: commit and
push only when asked); then `git -C vendor/c-µdsp pull` (or checkout
the commit) and commit the pointer here. `make UDSP_DIR=../c-µdsp`
builds against the checkout meanwhile. The submodule URLs are relative to
this repo's GitHub remote: `../ctui` and `../c-udsp` (GitHub's ASCII name),
so a push of a pointer needs the commit pushed there first.

## Streaming

A sample longer than its head streams past it (engine/stream.h): the
slots' protocol is memory and atomics only, each side owning its fields
-- keep it that way (no lock, no I/O in the engine). The voice claims
and releases from the realtime thread, the reader (io/streamer.c)
fills and frees; an instance dropped from a plan lets its slots go in
its type's `fini`. A render with streamed samples must stay the same
bits as with them whole (tests/stream_test.c, offline with the pump,
live with the thread); a change to the protocol gets `make TSAN=1
test`.

## Testing

`make` doesn't build dawbench: `make build/bin/dawbench` after a change
before measuring; its --pin with --plugins pins every helper to one core.

`make check` before a commit of C: the suites under ASan+UBSan, under
TSan, the SSE2 build's and clang's (the same bits, below), the plain
build and its suites, then `make lint`, then `docs-check` (~3 min). `make test` alone runs
the suites side by side (tools/run_tests.sh; `T=NAME` narrows,
`TEST_JOBS=1` one at a time, outputs in build/test-out/). Lint
(tools/lint.py): clang's warnings with
-Wshadow and -Wmissing-prototypes, its analyzer, clang-tidy, cppcheck,
against tools/lint-baseline.txt -- only new findings fail; fix them, or
add them to the baseline under a comment saying why they stay (never
`--update` alone); then clang-format's check (`make format` fixes it;
the lifted utrk/ and decode/ keep their own style), ruff and shellcheck
on the tools' scripts.
`make compile_commands.json` is clangd's database.

A change to a parser of outside input -- the SFZ parser, the
.dawproject import (src/import/dawproject/, zip.c), the FL Studio import
(src/import/flp/), the .vstpreset reader, the package reader (pack.c), the MIDI
in decoder (midi.c), the .syx reader (syx.c), the MIDI file reader
(src/import/smf/), the audio file reader (src/io/audio.c over
src/io/decode/: WAVE, Vorbis inside one, AIFF) -- gets a few minutes of
`tools/fuzz.py NAME` (sfz, dawproject, flp, vstpreset, khs, pack, wav, midi, syx, smf; `all`) and a `tools/fuzz.py all --replay` (every corpus
input once). The harnesses are tools/fuzz/NAME.c, linked with the whole
library (`make FUZZ=1`, build-fuzz/); the corpora and crashes live in
~/.cache/ctui-daw/fuzz/, seeded from tools/fuzz/seeds/NAME/; a crash
that was a real bug gets a regression test. `make COV=1 coverage [T=]
[SCREENS=1]` shows what the suites reach, per module (HTML in
build/cov/html/).

A change to rendering also under SSE2 and clang (in `make check`); a
change to the PipeWire driver `make test-pw` (a PipeWire of its own:
never the desktop's -- `ctui-daw play` against the real one makes
sound, and is the user's to run); a change to Windows' drivers
(src/io/*_win.c) `make WIN=1 test-wasapi` (a Pulse server of its own; wine's
sound is otherwise the desktop's); a change to the plugins' editors or
the helper (src/vst3/) `make test-x` (an X server of its own: never the
desktop's display -- a plugin's window is opened by hand only under
tools/x-private.sh, its config dirs scratch: LSP writes its settings on
first open); a change to src/vst3/'s portable half (host.c, lists.c,
instance.c) or tools/winhost/ `make test-wine` too (mingw and wine; a
prefix of its own in ~/.cache/ctui-daw/winhost, never the user's -- a
plugin's installer, licence or sign-in is the user's to run). A new device gets known-value assertions in c-µdsp for its
DSP and a render test here; a new importer a golden or a round trip. A
change to the screen gets `tools/screens.py` (its cases' dumps against
HEAD's build: "same" for a refactor, the diff read for a change) and,
for what's new on it, a step in tools/screens.c's cases; `make test`
doesn't build src/ui/screen/ (`make` or `make check` does).

## Files

A file growing past ~1000-1200 lines gets split by concern:
a private `X_internal.h` beside it with the shared types and the
functions the files share, prefixed by module (`daw_plan_*` in
plan_internal.h, `daw_screen_*` in screen_internal.h, `daw_dp_*`,
`daw_arr_*`, `daw_fm_*`, `daw_khs_*`, `daw_cli_*`, `daw_project_*`,
`daw_engine_*`, `daw_flp_*`, `daw_synth_*`, `daw_mon_*`; library_internal.h
holds only `LIB_*` types), the rest static. An `X_internal.h` is
included only from its own directory (`make boundary`). On the
realtime side keep a per-sample helper in its caller's file (it
inlines): plan_process.c holds a block's whole run for that reason.
Tests aren't split.

Folders by what a file is (docs/development.md "Layout"): a new device goes into
`src/engine/effects/`, `instruments/` or `midifx/` (Ableton's three
kinds) or `monitors/` (reads, never writes), the engine's own machinery stays in `src/engine/` (the plan in
`plan/`); a format's reader gets a folder of its own under
`src/import/` once it's more than a file or two (`flp/`, `khs/`,
`dawproject/`); the plugins' host side is `src/io/plugins/`, the
command line `src/cli/`. A folder past ~30 modules is split the same
way.

## Docs

README.md and docs/ are for users; every claim in them comes from the code.
docs/keys.md and devices.md's tables are generated (`make docs`, from
src/ui/help.c and the device types; `make check` fails when they're stale). A
change to behaviour changes the page that says it. New real-plugin behaviour:
tools/plugin_null.py (known answers: a null that can't fail says nothing).

## Workflow

Commit when asked; stage files explicitly. Push only when asked (`origin` is
GitHub; a submodule's pointer goes up after its commit, above).
