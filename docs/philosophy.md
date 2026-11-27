# Philosophy

What ctui-daw holds to, and how it gets made. Each principle here is enforced
somewhere, by a test, a build check or a rule in the working notes, and the
section says where.

## The same song is the same bits

A render is the same samples, bit for bit, on gcc and clang, on the default
AVX2 build and the portable SSE2 one, at any block size and any number of
threads. That isn't a tolerance. Golden renders are compared sample for
sample.

It holds because the code is written for it. The build uses
`-ffp-contract=off`, so the compiler never fuses a multiply and an add on one
target but not on another. Sums happen in a fixed order, whichever thread
finishes first. Vector code does exactly the operations of the scalar code, in
the same order, lane by lane. When eight EQ sections in a row needed to go
faster, they became a wavefront through vector lanes rather than a
reassociated sum.

What this buys is a test for every optimization. A change meant to make
something faster either leaves every render's hash where it was or it's wrong.
That's how the engine went from 22 % to about 11 % of a core on the same songs
without a single sample moving ([performance.md](performance.md)).

The same rule caught a real bug while this page was being written. A rack's
random modulator was seeded from a process-wide counter, so a project rendered
differently depending on what had been loaded before it. The hashes showed it.
It's fixed and has a test.

## The engine is pure

`src/engine/` does no I/O. It never includes the terminal library, the audio
file library or PipeWire, and `make boundary` fails the build if it does.
Files, devices and screens belong to `src/io/`, `src/import/` and `src/ui/`.
The screen's logic is kept headless too: only `src/ui/screen/` draws.

So the code the realtime thread runs is the code the offline render runs, and
the code the 51 test suites run, with no audio device and no terminal. A bug
heard live can be reproduced as a test.

## Realtime means realtime

The audio callback and everything under it never allocates, never takes a
lock, never does I/O and never waits. Everything a song needs is allocated
when the song is built, on the UI side, and freed there after the realtime side
hands it back.

The tests enforce this rather than trust it. Every suite is linked with
`malloc`, `free` and `pthread_mutex_lock` wrapped, and while a thread is
marked realtime, any call counts as a failure. The same wrapper fails
allocations on purpose, one after another, to prove that running out of memory
while building a song leaves the old song playing.

## Your work is not ours to lose

- Saves are written beside the file, flushed to disk and renamed into place,
  with a `.bak` of the previous save.
- Unsaved changes are autosaved every minute, and the recovery question waits
  until it's answered.
- A project from a newer format, or one naming a device this build doesn't
  know, is refused without being touched.
- A plugin that isn't installed stays as a placeholder that keeps its state,
  its automation and its mappings, written back exactly as they came.
- A missing sample keeps its clip, silent, and is saved under its name.
- Each plugin runs in a process of its own, so a crashing plugin takes down
  only itself.

The format is plain JSON in a folder, so a project can be read, diffed and
fixed with ordinary tools.

## Measure before building

Questions get measured before anything is built, and the answer is often "no".
Sometimes a proposal is turned down, sometimes it shrinks to a much smaller
change. A cache study found that a cycle after the CPU had idled was slower
mostly because the core had clocked down, not because the caches were cold. A
study of noise in a deep stack of compressors found the cause was makeup gain
compounding, not 32-bit floats, so no switch to 64-bit math was needed.

The studies are in [`notes/`](../notes/), including what went wrong. When a
measurement turns out to be flawed (an empty impulse response, a benchmark
pinned to one core, an xrun counter that missed late cycles), the note says
so, voids the figures and keeps the record.

## Lean where it's also simple

The interface is built on [ctui](https://github.com/neurosysgg/ctui), whose rule
is KISS, but clean and fast at the core: look for the version that's simple and
fast at once, rather than trading one for the other. One allocation backing
every widget's cells is simpler than one per widget, and faster too. Clever
micro-optimization isn't the point. Noticing when the elegant option is also
the cheap one is.

The engine follows the same instinct: a project compiles into a flat list of
operations over numbered buffers, and threads come from reading which tracks
don't depend on each other.

## Use decides

ctui-daw is driven daily on real projects, and most of what changes comes from
that: a list of what got in the way, worked through in order. Before v0.1 there
was a feature freeze, with only fixes, docs and items from daily use.

## Docs come from the code

Every claim in the README and `docs/` comes from the code. The key list and
the device tables are generated from the source, and `make check` fails when
they're stale. The README's "What's rough" is meant to be read.

## How it's made

ctui-daw is written by one person working with an AI model, Claude (made by
Anthropic), through Claude Code.

- **The person** sets the direction: what ctui-daw is for and what it
  isn't, the architecture and its rules (the boundaries, the bit-exactness, the
  realtime discipline, the order things are built in). They make the calls
  between options, and they start most of the research tangents: performance
  against real plugins, threads, caches, noise. They drive it every day and
  decide what's good enough.
- **The model** writes nearly all of the code, the tests and the docs, this page
  included. It runs the measurements and writes up the studies, and it proposes
  designs and options, often down to the algorithm, for the person to accept,
  change or turn down.

Every commit says so: all of them carry a `Co-Authored-By: Claude` line.
[`HISTORY.md`](../HISTORY.md) is the session-by-session log of what was built
and measured, and [`PLAN.md`](../PLAN.md) records the decisions still open.

The rules on this page are what make that collaboration trustworthy. A model's
code is held to the same tests as anyone's: bit-exact goldens, the realtime
wrapper, sanitizers, fuzzing of every parser of outside input, and a lint
baseline where every exception carries its reason.
