# Working on ctui-daw

`PLAN.md` first: the state, what's next, what's open. `HISTORY.md` is
how it got here (the session log, newest first, and what each step
measured) -- look things up there instead of re-deriving them. At the
end of a session its entry goes on top of HISTORY.md, PLAN.md is
brought up to date, done items leave it. The study behind the whole
thing (the pieces, the order d0-d6, the user's calls) is ctui-wm's
`notes/daw.md`; a decision that changes it is written there too.

Base conventions come from `vendor/ctui/CLAUDE.md` (philosophy, code
style, testing); only the differences are here.

## Names

`DAW_` types, `daw_` functions, prefixed by module (`daw_tempo_*`,
`daw_plan_*`, `daw_render_*`, ...). Lifted code keeps its own names and
style: `src/import/utrk/` is µOS's song.c / song.h / fx.h (utrk_*,
4-space indent; one change, a ternary with identical branches in
song.c's writer), and `make format` leaves it alone.

## The one hard boundary

**`src/engine/` does no I/O and never includes ctui, libsndfile or
PipeWire** (`make boundary`; snprintf for its error strings is all it
takes from stdio). It's what keeps the engine testable headless and
deterministic, and the same code the realtime thread (d1), the offline
render and the tests run. Files, devices and screens are `src/io/`,
`src/import/` and (from d2) `src/ui/`'s.

## Realtime rules (from d1; already kept)

`daw_plan_process`, `daw_plan_note` and every device's `process` /
`note` run on the render thread: no allocation, no locks, no I/O, no
recursion over the tree. Everything is allocated when a plan is built
(the UI side). A device's state is what its type's `size()` says,
zeroed by the engine.

## Bits

Built with `-ffp-contract=off`: a render is the same bits on every
compiler and target. Golden renders are compared sample for sample, no
tolerance (`tests/utrk_test.c`). A change to the engine's or c-µdsp's
arithmetic that moves a golden is either a bug or a deliberate change
-- the latter says so in its commit and regenerates the golden with the
reason. Check renders under `make BUILD=build-v3 ARCH=-march=x86-64-v3
test` and `CC=clang` too: the vector paths must give the scalar bits.

## Submodules

`vendor/ctui` and `vendor/c-µdsp` are pinned commits of the checkouts
`../ctui` and `../c-µdsp`, as in ctui-mus: never edit them in place.
DSP blocks (generators, filters, effects) go into c-µdsp (the user's
call, session 215) with its tests and bench (its CLAUDE.md: commit and
push only when asked); then `git -C vendor/c-µdsp pull` (or checkout
the commit) and commit the pointer here. `make UDSP_DIR=../c-µdsp`
builds against the checkout meanwhile. The submodule URLs are local
(`../ctui`, `../c-µdsp`) while this repo has no remote; with a GitHub
remote they become `../ctui` and `../c-udsp` (GitHub's ASCII name).

## Testing

`make test` (and `make SAN=1 test`) before calling anything done; a
change to rendering also under AVX2 and clang (above). A new device
gets known-value assertions in c-µdsp for its DSP and a render test
here; a new importer a golden or a round trip.

## Workflow

Commit when asked; stage files explicitly. No pushes (no remote yet).
