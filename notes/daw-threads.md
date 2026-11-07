# ctui-daw on several cores

(Moved from the repo ctui-daw grew in; session numbers are
HISTORY.md's.)

The idea (session 55): the engine's work spread over cores by
reading the project's tree -- tracks that don't depend on each other
computed at the same time, a group once its children are done; a v2 that
fills each thread's free time ("mix and match"). And whether the screen,
the MIDI and the event loop would gain from threads of their own.
Steps p0-p5 and u1 below; p0, p1 and p2 built in session 55, p3 in 56, p4
in 57, p5 in 58.

## What's there (session 55)

- **The plan** (`src/engine/plan.c`): the project compiled on the UI
  thread into a flat list of ops over numbered stereo buffers (clear,
  copy, device, mix, scale, meter, stem, delay, audio, split), run in
  order by `daw_plan_process` on the realtime thread. A group: its
  children each built into a buffer of their own, summed into its buffer
  in track order, then its chain. A sidechain's source is built ahead
  into a buffer that lives the whole process (`sidechains()`); a
  return's input is a buffer every track's sends are summed into as each
  track goes. Before the ops, four steps over the whole plan: the
  automation, the MIDI (the MIDI effects), the modulators, the faders'
  glides -- ~0.1 % of the render each.
- **Buffers as a stack** (`buf_take` / `buf_give`): a nested chain takes
  the next and gives it back, so siblings reuse the same buffer -- in
  order that's free, on two threads it's a race.
- **Blocks split at events**: the render (`daw_render_next_stems`) and
  the live engine (`segment()`) end a process at every note event, the
  loop's end, a metronome click; notes then start at a process's first
  frame. Each split would be a fork and a join of its own. On genproj's
  songs 1.01-1.06 processes a block (64 and 256 frames): the made-up
  songs' notes sit on the grid, the block's edge; a played part's won't.
- **Threads today**: the UI (ctui's loop), the realtime one (PipeWire's
  data thread; MIDI in comes on it through PipeWire, d2c), the streamer
  (disk reads for streamed clips), the recorder's writer, the plugin
  rescan, a VST3 plugin's helper process each (its process thread
  SCHED_FIFO 70). VST3 plugins are run one after another from the
  realtime thread, each a round trip (~20 us for a cheap one).
- **The bench** (`make bench`, HISTORY.md "Session 51"): three made-up
  songs of 48 tracks in five groups and four returns; ~10.5 % of a core
  at 256 after session 54, the worst block ~1.1 ms of 5.33.

## How it would run

The op list as a graph: what each op waits for is the last op to write
what it reads (`daw_plan_op_deps`). Ops in a run (each waiting only for
the one before, the only one waiting for that) are a task; a group's sum
is where its children's tasks meet. Threads take ready tasks; the one
that finishes a task goes on with what it made ready (no hand-off), the
rest go in a queue the others take from, the task with the longest path
still after it first. That is the "mix and match" already: no thread is
given tracks ahead, an idle one takes what's ready -- the v2 shrinks to
the queue's order, and the plan's clock (`make PROFILE=1`) measures what
each op costs.

The same bits as one thread: every sum is made in the order it is now
(a group sums its children's buffers in track order once they're there;
a return's input the sends in track order), and each op computes what it
computed -- only when changes. A float sum in another order would differ
in the last bits; nothing here sums in another order.

## p0: on paper (built, session 55)

No threads yet: the plan's dependencies, each op timed, and the blocks
played again on paper on 2, 4 and 8 threads.

- `daw_plan_op_deps(pl, i, &n)` (plan.h): op i's dependencies, worked out
  at the build (`deps()`): for what it reads -- a buffer, an instance's
  state (a band split's parts read its first's), a meter, a stem, an
  audio track's player -- the last op before it to write that (p1 added
  the rest: for what it writes, that op too and every op that read it
  since; p0 had assumed a buffer written whole was a new one, but a
  rack copies its input out and then clears that same buffer). The
  discard, the zero buffer and the delayed stem's scratch don't count (per thread
  then, or never written). `daw_plan_op` names an op (its kind, its
  device). plan_test's test_deps: siblings wait for nothing of each
  other, their group for both, a keyed device for its key and not its
  key's sibling, a return for every track, the master for everything.
- `daw_plan_profile_hook` (PROFILE=1): told at the end of each process
  every op's time in it and the four steps'.
- `dawbench --graph [--handoff NS]` (PROFILE=1): one run more, the tasks
  played per process on 2, 4, 8 threads and endless ones (the critical
  path), what's outside the ops (the four steps, the render's own) on one
  thread, a task picked up from the queue NS later (500 by default);
  the blocks as the bench shows them, then what the critical paths were
  made of, by track.

Each op's time is measured on one thread, so on paper means without
what several threads add: caches (a buffer moved to another core: 2 KB
at 256 frames), memory bandwidth, an SMT sibling's share. A ceiling to
aim at, not a promise.

The three songs, 610 ops in 420 tasks, 614 waits, the widest level 77
(a level: the tasks at the same depth; with p1's write-after-read waits
424 tasks and 636 waits, every figure below within ~1-2 %):

| 64 frames (1.33 ms) | % core | blk p99 | blk max | speedup |
|---|---|---|---|---|
| 1 thread (measured) | 13.5-14.2 | 430-495 us | 640-805 us | 1 |
| 2 | 7.7-8.1 | 290-348 | 499-592 | 1.76x |
| 4 | 5.2-5.5 | 289-348 | 499-571 | 2.58-2.60x |
| 8 | 4.1-4.2 | 289-348 | 499-561 | 3.31-3.36x |
| critical path | 3.8-4.0 | 289-348 | 499-558 | 3.53-3.61x |

| 256 frames (5.33 ms) | % core | blk p99 | blk max | speedup |
|---|---|---|---|---|
| 1 thread (measured) | 10.4-10.9 | 884-933 us | 1.03-1.10 ms | 1 |
| 2 | 5.7-6.0 | 552-570 | 655-715 | 1.81x |
| 4 | 3.7-3.8 | 412-444 | 547-599 | 2.80-2.83x |
| 8 | 2.8-2.9 | 412-439 | 547-599 | 3.72-3.77x |
| critical path | 2.6-2.8 | 412-439 | 547-599 | 3.93-4.04x |

The hand-off (dubstep, 64 frames, 8 threads): 100 ns 3.36x, 500 ns
3.31x, 2 us 3.15x, 5 us 2.58x. A futex wake costs a few us; threads
spinning a while before they sleep keep it near the top.

**What the critical path is** (the same at both sizes): the four
returns' reverbs and delay (C Hall, A Reverb, D Room, B Delay) ~38-45 %,
the master's chain ~10 %, then the heaviest single track (Bass's 12
devices, an audio track's warped clips in house) ~17-25 %, the sums
(~100-150 mixes) ~5-6 %. 8 threads come within 5-8 % of it, so beyond
8 threads nothing's left to gain; the path itself is what to shorten.

**Why the returns are on it**: every track's sends are in the plan,
off or not (an off send glides in when it's turned up, d9a), so a
return's input waits for every track -- groups too -- and the reverbs
start only once the last track is done. Measured with the off sends
(level 0 at the build) not waited for -- an experiment, not kept: the
critical path at 64 frames 3.5-3.6x -> 4.5-4.8x, 8 threads 3.3x ->
4.1-4.2x, the worst block 499-558 -> 312-382 us, p99 289-348 -> 184-201
us. An off send can't simply leave the graph (it turns on without a
build), so p2 drops its wait at run time: a send whose gain is 0 and
not gliding counts as already summed when the process starts.

**What it's worth today**: the native devices are ~10.5 % of a core at
256, so the gain is headroom -- small quanta (at 64 the worst block 0.8
of 1.33 ms on one thread, ~0.36-0.5 on 8), heavier projects -- rather
than anything audible now. Where it pays more: VST3 plugins, each a
round trip into its helper process one after another now, overlapped
when their tracks run on different threads (Serum 2 and the like
dominate a real project); and the export, no deadline, all speedup.

## p1: every buffer its own (built, session 55)

Still one thread, the same bits.

- `buf_take` hands out a new buffer every time (`buf_give` and the
  builder's depth gone): siblings, a rack's chains, a group's children
  never share one. genproj's songs: 68 buffers (0.56 MB at DAW_MAX_BLOCK).
  The bench unchanged (10.0 / 10.1 / 10.1 % of a core before and after,
  run twice each; the same hashes).
- The dependencies with write-after-read (above): exact for the buffers
  as they are, so they'd hold with shared buffers too (tried: every
  buffer past the third squeezed into one, the shuffle below still the
  same bits) -- the unique buffers only take the false waits away.
- `daw_plan_shuffle(pl, seed)` (plan.h; the UI side's, before the plan
  plays): the ops put in a random order their dependencies allow (Kahn's,
  a seeded pick), the dependencies made again. plan_test's test_shuffle
  (groups, a rack in parallel and one split into bands, sends into two
  returns, a sidechain, delays carrying state): 16 orders, the same bits;
  without the write-after-read waits it fails. `dawbench --shuffle SEED`:
  genproj's three songs under seeds 1, 2, 3 and 12345 give their hashes.
- What the ops share besides buffers, found for p2: `ramp2` (two gliding
  gains' product, made and used inside one op), `stem_buf` (a delayed
  stem's, the same), the discard (devices' unrouted outputs, written
  only), `prof_inner` (PROFILE) -- per thread there; the streamer's
  `daw_stream_claim` (a voice or a clip taking a FREE slot: two threads
  could take the same one -- a compare-and-swap FREE -> taken; which slot
  each gets then depends on timing, the bits only once all 64 are taken,
  `refused`). Not shared: the gains' ramps (made in `glide()`, before the
  ops), FM's tables (built at init, the UI side), the meters, stems,
  delays, instances (one op each).

## p2: the threads, the export first (built, session 55)

Decided (session 55): a physical core each by default, not the
SMT siblings; the export on threads by default, a setting to turn it
off; an off send's wait dropped at run time in p2 itself. Asked about
pairing the UI with the realtime thread's sibling: no -- siblings share
a core's execution units and caches, so the UI drawing there slows the
audio thread's block; the realtime thread is PipeWire's and the kernel
moves it anyway. What's worth it: each worker on its own physical core
and the UI left to the kernel (on the siblings once the workers are
busy) -- measured in p3, not guessed.

- **The pool** (`src/engine/pool.[ch]`): `daw_pool_new(threads)` on the
  UI side (threads - 1 workers), `daw_pool_run(pool, fn, arg)` runs fn
  on the caller (thread 0) and every worker and returns when all have.
  A job: fn and arg written, `open` set, `gen` moved on (seq_cst); a
  worker counts itself `busy`, then reads `open`; the caller clears
  `open` once its fn returned and waits until `busy` is 0 (Dekker's
  pair of stores and loads: a worker either is waited for or sees the
  job over). Workers spin 200 us after a job (`SPIN_NS`), then sleep on
  a private futex on `gen`. A second caller while a job runs runs alone
  (`taken`). No locks, nothing allocated in a job.
- **The tasks** (plan.c's `tasks()`, made with the dependencies, again
  after a shuffle): runs of ops as in p0, each task's ops, its waits,
  who waits for it, a priority (the longest path from it, a device
  counting 8, another op 1). Per process (`process_pool`): each task's
  waits reset, the ready ones queued, `daw_pool_run(tasks_run)`. A
  thread that ends a task goes on with the costliest one it made ready
  and queues the rest; the queue is a ticket each (`tail`), taken in
  order (`head`, a compare-and-swap), a slot holding the process's gen
  with the task so a taker knows it's written.
- **Off sends freed** (`mix_src`, `drop_op`, `mix_silent`): an OP_MIX
  waiting for its source's writer only through its source -- the task
  edge that brings that wait, marked at the build; per process, a mix
  that adds nothing (its gains 0, none gliding: op_run's own test, made
  before the ops) has the edge freed both ways (its task's waits one
  less, its source's task not counting it down). A muted track's sum
  into its group the same way.
- **The scratch per thread** (`SCRATCH`: `ramp2`, `stem_buf`, the
  discard; thread 0's the plan's own), made by `daw_plan_pool`.
  `daw_stream_claim` a compare-and-swap FREE -> TAKING -> CLAIMED (the
  reader leaves TAKING alone).
- **Where it runs**: `DAW_HOST.pool`, attached by `daw_render_open_host`
  (export, freeze, bounce, `ctui-daw render` / `export`, dawbench) --
  live playing untouched until p3. The screen makes one pool at start
  (config.json's `"threads"`: 0 or missing a physical core each, 1
  none); the CLI the same or `--threads N`. `src/io/cpu.[ch]`: the
  physical cores from sysfs (`thread_siblings_list`'s first = the CPU).
  A PROFILE=1 build keeps the ops on one (the clock's counters).
- **Checked**: plan_test's test_threads -- the busy project on 2, 4, 8
  threads, four renders each, the same bits as on one, also with a send
  turned up from 0, a track muted then soloed while it renders, nothing
  allocated or locked on any thread (rt_guard's new `daw_rt_guard_all`:
  every thread counted); with every mix's source wait freed (silent or
  not) it fails. Suites on v3, SAN, TSAN, SSE2 and clang; TSAN over two
  genproj songs on 8 threads (thousands of blocks): no report.
  `ctui-daw render` (dubstep) and `export --stems` (house, FLAC, 49
  files) on 1 and 8 threads: the same bytes.

Measured (`dawbench --threads N`, the 5800X, the desktop running):

| 256 frames | % core | blk p99 | blk max |
|---|---|---|---|
| 1 | 9.9-10.3 | 874-897 us | 0.99-1.14 ms |
| 2 | 5.6-5.7 | 509-535 | 701-730 |
| 4 | 3.5-3.6 | 428-439 | 506-763 |
| 8 | 2.7-2.8 | 377-389 | 524-584 |
| 16 (the siblings too) | 3.9-4.2 | 1.6-2.1 ms | 5.6-10.2 ms |

| 64 frames | % core | blk p99 | blk max |
|---|---|---|---|
| 1 | 11.6-12.1 | 431-469 us | 596-786 us |
| 4 | 5.0 | 268-293 | 502-551 |
| 8 | 4.2 | 266-287 | 451-835 |
| 16 | 6.5-6.8 | 493-563 | 4.2-9.4 ms |

8 threads at 256: 3.7x, as p0 said. At 64, 2.8x against p0's 4.1x with
the off sends freed: the hand-offs weigh more in small blocks (p3's to
look at). 16 threads on 8 cores: a worker the desktop takes the CPU
from mid-task holds the whole block up -- the worst block 10 ms; why
the default is a core each, and what p3's realtime priority is for.
Wall time: `ctui-daw render` dubstep 1.25 -> 0.57 s, `export --stems`
house 2.2 -> 1.55 s (the 49 files' FLAC encoding still on one thread).

**Found on the way, not threads'**: a project loaded a second time in a
process renders differently -- a rack's modulators seed their randoms
from its device id (`daw_mods_init(r->mods, r->id)`), and ids come from
model.c's process-wide `next_id` at load. dawbench with the same song
three times: three hashes; HEAD the same. The bench's hashes hold for
the order they're run in (dubstep, house, dnb). In the app: an export
after reopening a project can differ from one before. A fix changes
renders (CLAUDE.md "Bits"): a call still to make (PLAN.md).

## p3: live (built, session 56)

Decided (session 56), with the fixed counts measured below:
**adaptive** -- as many threads as the song needs -- and the count a
project ran on kept as a **hint**, "eval'd at project load, ignored
(recalculated as it plays) if invalid or missing".

- **Realtime here is rtkit's**: RLIMIT_RTPRIO 0, PipeWire's data loops
  RR 20 through rtkit, RLIMIT_RTTIME 200 ms (module-rt sets it for
  rtkit): a realtime thread that runs 200 ms without blocking is killed.
  The pool's workers nap 20 us every 50 ms awake for that.
- **Who makes them realtime**: PipeWire's module-rt, through the
  context's thread utils -- but it makes realtime only threads it made
  (-ESRCH otherwise: rtkit wants the thread id, which it records as its
  threads start), so the pool takes a hook making its threads
  (`DAW_POOL_OPTS.create`) and the driver makes them there
  (`daw_driver_pool`), asking once they run. Three traps on the way:
  module-rt answers 0 also when rtkit refuses (its burst limit, 25
  requests in 20 s a user -- a run of tests hits it), it asks from a
  thread of its own (the answer comes later), and glibc's
  pthread_getschedparam answers from a cache blind to rtkit's change --
  so the driver reads the kernel's policy by thread id
  (`SYS_sched_getscheduler`; musl's libc function is a stub) for up to
  0.5 s. The VST3 helper's own `pthread_setschedparam(SCHED_FIFO, 70)`
  fails here the same way (RLIMIT_RTPRIO 0): p4 below.
- **A cycle on the pool**: the realtime thread wakes the workers at the
  cycle's start (`daw_pool_wake`: spinning by the time the ops start,
  the serial steps before them hiding the wake-up) and tells them at its
  end that nothing more comes (`daw_pool_rest`: asleep now, not after
  their spin). Without the rest, 8 threads at 64 frames cost 90 % of a
  core; with it 44 %. What's left is mostly the threads with nothing
  ready spinning while the critical path (the returns' reverbs) ends.
- **Measured**, fixed counts (`ctui-daw play --threads N --stats` under
  tools/pw-private.sh: the client's realtime thread and workers RR 20,
  a dummy driver; three genproj songs, 10 s each, the desktop running):

| 64 frames (1.33 ms) | % core | cycle p50 | p99 | max | xruns |
|---|---|---|---|---|---|
| 1 | 11.9-12.5 | 153-158 us | 327-394 | 614-939 | 0 |
| 2 | 16.9-17.6 | 111-114 | 281-345 | 502-754 | 0 |
| 4 | 22.9-26.1 | 75-85 | 245-300 | 514-738 | 0 |
| 8 | 43.0-46.3 | 67-73 | 295-298 | 563-907 | 0 |

| 256 frames (5.33 ms) | % core | cycle p50 | p99 | max | xruns |
|---|---|---|---|---|---|
| 1 | 11.4-12.1 | 615-667 us | 1044-1126 | 1230-1603 | 0 |
| 2 | 13.3-14.2 | 353-380 | 689-738 | 747-1030 | 0 |
| 4 | 17.6-19.4 | 227-254 | 622-645 | 695-875 | 0 |
| 8 | 28.6-28.7 | 177-183 | 604-620 | 691-966 | 0 |

  (128 frames in between: p50 333-358 -> 101-109 us at 8.) No xruns at
  all, one thread included: these songs fit one core, so the threads
  are headroom. 4 threads reach 8's p99 at half the extra CPU; the p99
  floor is the critical path. Live costs more than p2's offline blocks
  (one thread's p99 at 256 1044-1126 against 874-897): cycles spaced 5
  ms apart, caches and clocks cooler.
- **Adaptive** (`engine/adapt.[ch]`): one thread until a cycle's
  estimate passes 0.5 of its period -- then every thread, from the next
  cycle. Down is a try: on the pool the one-thread estimate (the cycle's
  time with the pool's part replaced by its threads' summed work,
  `daw_plan_cost`) reads high -- its median 0.25 against one thread's
  measured 0.12 on dubstep and house at 64 frames, 3.3-3.5 % of the
  cycles past 0.35 against 0.17-0.32 % --, the work spread over cores
  costing more (shared counters, data moving between L2s). It bounds
  one thread's cost, it can't measure it: so a window (5 s playing) with
  no cycle past 0.8 tries one thread; a try that goes back up before its
  wait doubles the wait (to 80 s), one that held resets it. Stopped,
  nothing counts. A first version stepped down on the estimate (0.1 %
  of a window past 0.35) and stuck on 8 threads for songs that fit one.
  genproj's songs at 64 and 256 frames: one thread (12-13 % of a core,
  no xruns); at 32 frames (0.67 ms) eight, their worst cycles on one
  ~0.6-0.7 of the period.
- **The hint** (`io/livehint.[ch]`): `~/.cache/ctui-daw/live/<FNV-1a of
  the project's real path>.json` with the path, the quantum and the
  count, saved when a project is left (quit, another opened, `play`'s
  end -- saving as the count moved raced the switch to another
  project's state), read when it's opened; another project's, another
  quantum's (a cycle's load is the quantum's: a count from 32 frames
  held 64 on 8 threads), out of range or broken: not taken, one thread
  and the rule above. Only project folders have one.
- **Checked**: the goldens played on a live pool, and with the count
  moved every 3rd cycle (4, 1, 2, 3): every sample the reference's;
  nothing allocated or locked on any thread; adapt's arithmetic and the
  hint's file (threads_test); the realtime workers as the kernel has
  them (test-pw). Suites on v3, SAN, TSAN, SSE2, clang; TSAN over a live
  run on 8 threads. TSAN found one race: the state's publish read the
  UI side's pool pointer -- the realtime side now gets its own through
  the command ring.

## p4: the plugins (built, session 57)

A bridged plugin's block is a round trip to its helper (ctui-daw-vst3
host, a process of its own): the block written into the shared memory,
the helper woken on a futex, its answer waited for -- ~15 us each on one
thread even for a cheap plugin (LSP's Compressor Stereo), most of it the
two wake-ups, one plugin after another.

- **process in two** (device.h's `start` / `ready` / `finish`, appended
  slots; NULL for every built-in): start up to the block handed off (0:
  done whole -- no helper, a late answer still out, the fallback), ready
  whether the answer's there, finish the rest (waiting within the
  deadline, as process did). bridge.c's process is start + finish.
- **A task parks**: reaching such a device (task_on), its thread hands
  the block off and parks the task (its op, the block -- a slot per
  plugin per thread, made with the plan), then takes other ready tasks.
  Each turn a parked task whose answer came goes first (it's on its
  path, its buffers warm), then the queue; with nothing in either, the
  oldest parked one is waited for. A plan with plugins runs on tasks on
  one thread too (no pool, or the live count at one): the overlap is the
  helpers', not ours.
- **The bell**: in such a plan a thread with nothing to take spins 5 us,
  then sleeps on a futex word rung by every push and by the last task's
  end (Dekker's pair: the word read before the queue is looked at, so a
  ring in between makes the wait return at once). Spinning, the workers
  held the cores the helpers needed -- live, realtime workers (RR 20)
  against helpers that aren't (their `SCHED_FIFO 70` fails: RLIMIT_RTPRIO
  0), and at 8 threads a song with plugins was **killed** at its first
  cycles (RLIMIT_RTTIME: a cycle spinning past 200 ms; p3's nap is
  between jobs only). HEAD before p4 did that; now it plays.
- **The estimate** (daw_plan_cost): a parked task's answer waited for is
  idle, not work -- 8 threads overlapping the same helpers summed it 8
  times, the count stuck on 8 for a song one thread plays at 18 % of a
  core. Now it reads the engine's own work; adapt's try at one thread
  (which backs off when it doesn't hold) covers what that leaves out.
- **Realtime helpers**: not done. rtkit here runs with its defaults -- 15
  processes and 25 threads a user, 10 taken by the desktop -- so 43
  helpers can't all be; the bell gives them the cores instead.
- **Measured**: genproj's house (16 bars) with an LSP Compressor Stereo
  at the end of each of its 43 tracks (43 helpers). Offline
  (`dawbench --plugins`, new: the cache's plugins through their helpers
  as `ctui-daw render` has them), 256 frames:

| threads | before p4 p50 / p99 / max | p4 |
|---|---|---|
| 1 (no plugins: 545 / 922 / 1330) | 1210 / 1935 / 2727 us | 649 / 1114 / 1588 |
| 4 | -- | 257 / 676 / 1623 |
| 8 (no plugins: 133 / 393 / 571) | 272 / 3148 / 6075 | 251 / 1044 / 3186 |

  The plugins' cost on one thread +665 -> +104 us a block; the render's
  hash the same in every run. Live (tools/pw-private.sh, `play --stats`,
  10 s; p50 / p99, % of a core):

| | before p4 | p4 |
|---|---|---|
| 256 frames, 1 thread | 1266 / 1914 us, 18 % | 765 / 1241, 15 % |
| 256, 8 | killed (RLIMIT_RTTIME) | 301 / 719, 33 % |
| 64, 1 | 519 / 935, 29 % | 228 / 494, 18 % |
| 64, 4 | -- | 131 / 361, 36 % |
| 64, 8 | killed | 159 / 517, 66 % |

  (Before the bell, p4 at 8 threads: 256 p99 5596 us at 97 % of a core,
  64 p99 1909.) Adaptive at 64 frames: 8 threads for the first cycles
  (the plugins cold), one from 10 s; at 32 frames 8 (p99 357 of 667 us).
  No xruns anywhere.
- **Checked** (bridge_test): six tracks of a voice and two of the test
  gain each (x0.5 then x2: exact, a task parked twice in a row) the
  same bits as without them on no pool, 2, 4 and 8 threads, nothing
  allocated or locked on any thread; four sines stalled 50 ms in one
  block take 50 ms on one thread (200 without p4 -- the test fails
  then). Suites on v3, SAN, TSAN, SSE2, clang; test-pw.
- **Left**: a thread waits for its oldest parked task in order, though a
  younger one may answer first (the queue goes on meanwhile on the other
  threads); a block's deadline counts from its finish, not its hand-off
  (late by the tasks taken in between, inside the same cycle); offline
  at 8 threads the p99 is still the scheduler's (the helpers on the SMT
  siblings); the 5 us spin not tuned; heavier plugins (Surge XT, Serum 2)
  not measured.

## p5: fewer splits (built, session 58)

The render and the engine ended a process at every note of the score
(daw_plan_note queued it at the next process's start) -- on the pool a
fork and a join each side of it. Everything under the plan took notes at
an offset already: the devices through daw_process_split, the MIDI
effects' walks, the bridge; the modulators and automation tick on grids
of their own, not at the blocks.

- **At their frames**: `daw_plan_note_at` (plan.h) and score.h's
  `daw_score_take` (what a process of up to N frames takes from the
  score). render.c and engine.c hand them in at their offsets;
  engine.c's `segment()` no longer stops at the next note. At most
  `DAW_PLAN_NOTES_AT` (64) a process, a cut past that where the next
  frame starts -- an instance's queue holds 128, a MIDI effect's notes
  on top.
- **A bug it found**: the Arpeggiator looked for its next step from the
  last step on, not from the key (or off, or change) it had just taken
  -- a key just after a step of the map, in a block that began before
  that step, played it at the block's start, before the key. With every
  score key at offset 0 only an automated rate change could show it.
  Fixed (arp.c: the search from the event's frame on).
- **Measured** on `genproj --humanize 20` (new: each note's start moved
  up to 20 ticks, ~0.25 ms -- a played part), the same hashes as HEAD at
  64 and 256 frames, 1 and 8 threads. genproj's own songs gain little:
  their notes share a few frames (1892 -> 1796 processes for 1794
  blocks at 256). Offline, 256 frames, 8 threads: p50 ~143 -> ~132 us,
  p99 425-440 -> 369-385. Live (pw-private, house, 10 s):

| | HEAD p50 / p99, % of a core | p5 |
|---|---|---|
| 256 frames, 1 thread | 649 / 1115 us, 11.9 % | 665 / 1102, 11.7 % |
| 256, 8 | 185 / 626, 30.8 % | 167 / 573, 26.4 % |
| 64, 1 | 159 / 388, 12.7 % | 163 / 406, 12.6 % |
| 64, 8 | 69 / 310, 44.8 % | 61 / 286, 38.4 % |

  One thread the same: a cut there costs no fork. No xruns.
- **Checked** (midifx_test): the arp's key at 6014 in a block from 5120
  (fails without the fix); every MIDI effect at 70 made-up settings
  with keys off the grid -- blocks of 256 and 97 the same notes as
  blocks of one frame; the render and the engine a process a block,
  each note at its frame, 100 a tick apart cut past 64. The goldens
  unmoved. Suites on v3, SAN, TSAN, SSE2, clang; test-pw.
- **Left**: live MIDI in (the driver's events) still cuts a cycle at
  each; the metronome's clicks and the loop's end do too.

## Steps

- **p1, p2, p3, p4, p5** built (above).
- Left from p2: the stems' FLAC encoding on threads of its own. (A small
  plan on one thread: p3's adaptive count is that, live; the export
  still takes every thread.)
- Left from p3: the count on the screen; a task's home thread (the same
  task on the same worker each cycle: warm caches -- the estimate's
  inflation says what moving costs); 16 threads (the SMT siblings) live
  not tried.
- **u1, the UI thread's stalls**: below.
- **o, an offline render pipelined over blocks** (session 112): below;
  the screen's export on a thread of its own built, o0-o3 not.

Not threaded: the screen (ctui's one loop; the frame's flush is cheap
since s1-s3), the MIDI (on the realtime thread, where it's wanted).

## u1: the UI thread's stalls (session 58: measured, decided; u1a-d, u1f built; u1e in 60)

Measured before deciding (genproj's songs, Surge / Dexed / LSP through
`ctui-daw plugins --try`):

- **The plan's build per edit: 0.3 ms.** The 53 ms of dawbench's "plan
  ms" is the first build only, every instance made; a rebuild keeps them
  (daw_screen_reinstall, the edits' path). A new built-in instance is
  cheap: the FM ~5 ms (its tables), the convolver ~1.4, the rest under
  0.5. The build stays on the UI thread.
- **A plugin's load**: Surge XT 148 ms cold (2855 parameters read back),
  Dexed 12, LSP's compressor 9 -- inside the plan's build (vst3host.c
  waits for the helper's READY, up to 30 s), one after another: a
  project with five Surges stops the screen ~3/4 s.
- **The rest, from ctui-daw's PLAN.md**: an audio clip's import (a
  10-minute file ~2.5 s), a sampler's instrument (an SFZ piano ~0.2 s),
  an impulse response, a project opened from the browser (genproj's: 23
  ms to load + 53 to build; a big one more), a plugin's state and its
  parameters' texts (a round trip to its helper each, drawn).

Decided (session 58):

- **A placeholder at once**: the clip or device is in the model the
  moment it's asked for, marked loading, silent until its data comes;
  editing goes on; the insert is the undo step, the data's arrival not.
- **A plugin silent until it's ready**: the plan doesn't wait for the
  helper -- the instance gives silence (an effect its input) until
  READY, then plays; a project's plugins load side by side.
- **A project opened while one plays**: the old one plays on, usable,
  until the new one's loaded; then the swap (Esc cancels).

How: one loader thread (`src/io/loader.[ch]`): jobs of a function run
there and one applied on the UI thread, posted back through an eventfd
ctui's loop watches (`ctui_io_watch`); a job names what it's for by id,
so an edit meanwhile (the clip deleted, an undo) drops its result.
Plugins need no thread: the helper is a process already.

- **u1a** (built) `src/io/loader.[ch]`: one thread, run() there and
  apply() on the UI thread when ctui's loop sees the eventfd; keys to
  cancel by; progress.
- **u1b** (built) an audio clip's import: the sample a placeholder
  (`loading`, its length the header's -- the sinc's formula without its
  table) no plan plays, filled in place once read (its pointer kept: the
  undo history's snapshots stay right). A 10-minute 44.1 kHz file: 0.05
  ms on the UI thread, 1.8 s behind.
- **u1c** (built) SFZs, single samples, pads, impulse responses: the
  keymap or response a placeholder; the plan gives its instance nothing
  meanwhile, so the filled one makes a new instance (the keep rule
  compares the data); `daw_keymap_take` moves what a scratch project
  read in. Not a folder yet (a kit's drum rack is shaped by its names).
- **u1d** (built) plugins: the live host doesn't wait for the helper;
  `daw_vst3_bridge_settle` from the tick gives it its state, reads its
  values (keeping what the device asked meanwhile) and only then lets
  the realtime side send it blocks; asks before fail at once. Five
  Surge XTs: the UI's install 395 -> 0.7 ms, all five up 79 ms later
  side by side; five Dexeds 66.5 -> 4.3 ms. Offline still waits.
- **u1e** (built, session 60) the control channel's requests in
  flight: a queue per bridge of what each reply's for (the helper
  answers in order, on its own thread beside the blocks'), so a text
  is never waited for past 2 ms -- a slow controller's comes on a later
  tick, the parameter's last text shown meanwhile -- and a helper that
  stops answering (its oldest request 250 ms old) costs one wait, then
  asks fail at once until it catches up; a reply come too late is
  dropped (before, it was taken for the next request's). A save asks every
  plugin's state, then takes each against one 10 s deadline. Measured
  first: a state 0.08 ms (Dexed) to 1.6 (Surge XT, 50 kB), a text
  ~20 us -- small; what mattered was a hung helper, 10 s a request on
  the UI thread, each text one. Ten Surges' states 13.4 -> 2.7 ms, eight
  Dexeds 0.6 -> 0.14, four Serum 2s 1.1 -> 0.3. `ctui-daw plugins --try`
  prints the state's and the texts' times.
- **u1f** (built) a .dawproject import converted, saved and loaded
  behind, swapped in (Esc stops it; a plugin rescan's result waits;
  model.c's id counter atomic); a save / export / freeze waits for the
  loads first, an import finishing then held to the next tick.
- **Checked**: bridge_test's test_inflight (u1e: a helper SIGSTOPped
  -- the last text at once, then none, asks failing at once, a late
  state dropped; SIGCONT -- the late text kept, each ask its own reply;
  two states side by side), loader_test, audio_clip_test, behind_test (new: silent /
  dry on a placeholder, then the bits of a load at once; an engine's
  instance made again), bridge_test (behind: the input through, a
  value asked while loading sent, a helper killed while loading); suites
  on v3, SAN, TSAN, SSE2, clang, test-pw, test-x; screens the same (the
  import case through the loader).

## a: playing ahead (decided in session 93)

The v2 the plan kept for later ("tracks not armed or monitored rendered
ahead, Reaper's anticipative FX"), taken up after notes/dsp-cache.md
found a test project's convolver making a 2.5-4 ms block every 4096
frames (past a 64-frame quantum's 1.33 ms on any number of threads). The
general fix first, the convolver's own (dsp-cache.md k6) after, measured
with this switched off. Not taken: the whole mix buffered seconds ahead
and thrown away on an edit -- throwing it away means going back, and a
device's state can't go back (ours would need snapshots of up to 99 MB;
a VST3's saved state is its preset, not its voices and tails).

**Decided**:
- transport changes (play, stop, locate, loop) take effect a window
  late for the whole song, live tracks too: everything stays in step,
  stop rings out as it does now, and it's heard W late;
- W 50 ms by default (a setting);
- the tracks picked automatically, one switch to turn it off (also
  for profiling).

**The cut**: a track's chain output, before its fader (build_children's
`tb`). Ahead: what makes it -- an instrument track's chain, an audio
track's clips and chain, a group's children summed and its chain.
Live: its sends, meter, stem, fader mix, mute and solo, so those stay
instant; a device's knob (and a rack chain's volume) on an ahead track
is heard W late, its automation not (read ahead with the song).

**Live, never ahead**: the master and the returns (every track's sends
reach them); an armed or monitored track (an input); the MIDI
keyboard's track; a track whose devices are keyed by a track outside it
or that keys one outside it (a sidechain across the cut); a group with
any live track inside (its children then decided one by one).

**The timeline**: the ahead side is the transport's master. It takes the
transport commands, keeps the song position and the score's cursor, and
cuts blocks as the live cycle does now (the quantum, the loop's end,
the score's note capacity); each block it renders is a record in a ring
-- its frames, position, transport, generation, the ahead tracks'
audio and their meters. The live cycle replays the records: its
transport and block cuts are the record's (cut further at live MIDI),
the ahead tracks' audio read where their chains were, the rest run as
now. So stop / seek / loop are heard W late and consistent, and with no
live input the bits are the same as with it off (the same blocks, the
same ops on each instance).

**Around it**:
- a device's parameter on an ahead instance goes to the ahead side
  (it owns those instances), heard W late; the faders' are the live
  side's;
- a new plan (an edit) goes to both: the ahead side switches at its
  next block, the live side at the first record of the new
  generation; the old plan freed once both have left it;
- a track turning live while playing (the MIDI keyboard's, armed): the
  ahead side stops it at a frame F it hasn't rendered yet, its records
  say so, the live side plays it from F -- W later; turning ahead
  again waits for a stop or a new plan;
- starting: the ahead side renders as fast as it can, the live side
  rolls from the first record (a start's delay one quantum's render,
  not W), the window fills faster than realtime;
- a record missing (the ahead side late): an xrun of its own, counted;
  the live side goes on silent for the ahead tracks, the ahead side
  skips to catch up.

**Steps** (a1-a4a built in session 93; the design moved
on the way, as below):
- **a1, the project in two plans** (a9fd8d3) -- not one plan in two
  parts as first drawn: two plans built from the one project, each with
  its own run state (gains, meters, lanes, the pool's queue), so the two
  threads never share one. `daw_plan_ahead_tracks` picks the tracks;
  `daw_plan_build_ahead` builds them, each one's chain output copied
  into a slot where its sends would read it (a group's sum meeting it
  may delay it in place later, after the sends); `daw_plan_build_around`
  builds the rest, an ahead track's output taken (OP_TAKE) where its
  chain was, an ahead group's children's too for their sends, in the
  whole plan's order -- each return's sum the same bits. A slot as late
  as the ahead plan made it (compensation); an ahead group's tracks'
  fader lanes read as far back as there. A live plan links its ahead
  one (`daw_plan_with`): the UI side's lookups by device or instance
  look in both. Checked: genproj's songs (34 of 48 tracks ahead) and the
  35 test projects (project A 60 of 71) the same hashes split as whole
  (`dawbench --split`), plan_test's cases on one thread and four.
- **a2, the transport on the ahead side** (27dec35, d19f183): the engine
  plays songs split; the ahead side (engine_ahead.c) is the transport's
  master and hands every block over as a record (frames, position,
  transport, clicks, the slots' frames in the song's ring, the ahead
  plan's meters); a change of the transport is a record of its own (in
  order: a stop then a locate isn't a locate then a stop for a take); a
  new song too, none skipped. The live side (engine.c) replays them:
  the live tracks' notes off, the capture's marks, the playhead, the
  live plan, cut further at live MIDI. Commands after a new song wait
  until it's switched to (they're for it). A track whose device a
  learned controller moves stays live (turned on hardware: at once).
  W = 0 (the ahead side first each time the live side runs out): every
  suite the same with every engine split -- but the MIDI track picked
  after the install, which went ahead (a4).
- **a3, the thread** (1b325ff): records made up to what the live side
  has replayed plus the window, on its cycles' grid, asleep on a futex
  between; no record: a cycle of silence, counted. The ahead plan
  without a pool (the realtime workers are the live side's).
  `daw_engine_set_ahead(e, on, ms)`, `play --ahead MS`, config.json's
  `"ahead"`. **Measured**, project A live at 64 frames (pw-private, 30 s):
  off p50 136 / p99 1588 / p99.9 1970 / max 4878 us against 1333, on 8
  threads, 66.8 % CPU; 50 ms ahead p50 145 / p99 250 / p99.9 339 / max
  765, the realtime side on one thread, 35.8 % CPU, never late.
- **a4a, handing a track over** (78d1f48): a rebuild keeping its
  instances takes ~1 ms (project A 0.7, genproj 0.3; from scratch 840 / 54: a
  device's init is the cost), so a track moves by building the song
  again. Ahead -> live is seamless that way: the ahead side renders it
  in the old song up to the switch's frame, the live side replays those
  records and plays it itself from there, from the state the ahead side
  left. A track moving sides keeps its instances, players, delays and
  racks' modulators from the previous song's other plan (BUILD.other).
  What makes one live is playing it, not selecting it: a live note (or
  the computer keyboard's) for an ahead track is heard a window late
  and asks (`DAW_ENGINE_STATE.ahead_wants`); the screen keeps it live
  (`daw_engine_keep_live`) and installs again. A track live in the
  previous song stays live while the ahead side runs a window ahead
  (live -> ahead can't be done then: the ahead side would start on an
  instance the live side is still playing).
- **a4b, back ahead** (next): live -> ahead at a stop -- the ahead side
  parks once the transport stops, the live side drains the window and
  runs it on its own thread (W = 0, where any move is safe), the tracks
  go back, the thread takes over again at the next play. Until then a
  track played once stays live for the session (a project opened again
  starts fresh).
- **a5, the ahead plan on a pool** of its own (plugins overlapped there
  as p4 does now): the heaviest projects on one ahead thread may not
  keep up.
- **a6, the rest measured**: the other test projects live at 64 and
  32; the CPU; Serum-heavy ones (their helpers on the ahead side).
- Then k6 (notes/dsp-cache.md), measured with this switched off.

## o: an offline render pipelined over blocks (session 112: measured, nothing built)

An export from the screen ran at ~120 % CPU on 8 cores: did the
offline render use one thread? It doesn't. The plan runs on the pool
(p2), but one chain decided the time.

**Measured** on a test project, project B (175 s, 5800X: 8 cores, 16
threads; its VST3s loaded, Serum 2 under wine):

| | wall | CPU |
|---|---|---|
| `ctui-daw export`, 8 threads (the default) | 40 s | 244 % |
| `ctui-daw export --threads 1` | 47 s | 173 % |
| `dawbench`, built-ins only (`--plugins` off), 1 / 4 / 8 threads | 41 / 17.7 / 18.2 s | |
| `dawbench --plugins`, 8 threads | 45 s | |
| the screen's export, HEAD (25 ms slices a 33 ms tick) | 43.5 s | 145 % |
| the screen's export on a thread of its own (built, below) | 39.9 s | 154 % |

`dawbench --graph --plugins` (PROFILE=1): 83 s of ops on one thread, the
critical path 38.8 s, so 2.14x at most, the same on 4 threads as on 8.
85 % of that path is one track, a bass layer: Serum 2 (14.9 s), the
vocoder (6.2 s), ~20 devices, Serum 2 FX (8.7 s), one after the other.
Another bass track's Serum 2 (10.4 s) runs beside it, off the path. Without
the plugins the path was 12.8 s (2.41x); the chain was still most of it.
Block size barely matters (`--plugins`, 1024 frames 43.3 s vs 256 frames
45.3 s).

On the way: `dawbench --threads 16` (the SMT siblings too) is slower
than 8: 31-35 s against 18 s, 284-487 blocks over the deadline, max
blocks 22-23 ms. One worker preempted while it holds a task on the path
holds up the whole block. The default (a thread per physical core, p2's
call) avoids it; a `"threads"` above the core count gets it.

**Built (3)**: the screen's export renders on a thread of its own
(ctui-daw's export_view.c) instead of 25 ms slices on the UI tick. The
dialog is modal (keys, mouse and menu blocked), and `on_tick` holds back
what would write the model while the thread reads it (a plugin's values
adopted or moved, learned controllers, step input, a reinstall, the
takes, autosave): each waits in its own queue until the export is done.
The same bits as before (md5 of the WAV), Esc joins and removes the
files. It gained less than the slices' 25/33 suggested (43.5 -> 39.9 s):
the long chain hid most of the gaps. The freeze still renders in slices
(freeze_view.c, the same pattern, not moved yet).

**The idea (2)**: offline, every block waits for the one before it to be
done everywhere, the master included. Nothing needs that: a device's
block n depends on its input's block n and on its own state after block
n-1, and on nothing of block n-1 elsewhere. Unrolled over blocks, the
graph's edges are the plan's (within a block) plus each task's edge to
itself one block back. Run with a window of B blocks in flight, a chain
of k devices becomes a pipeline. Serum 2 works on block n+2 while the
vocoder is on n+1 and Serum 2 FX on n, so the chain costs its slowest
device instead of their sum. Live, the window is latency, which is why
it's offline only. The live side has "a" (ahead) for that.

What it takes:
- **Tasks at device boundaries.** p0's tasks are runs of ops, so a track's
  chain is one task; the pipeline needs a task per device (or per run up
  to a heavy device: a cost threshold, as p5's priority counts a device 8).
- **Buffers per block in flight.** Each task's outputs need B copies, the
  buffer between two stages a ring. 143 buffers x 8 KB at 1024 frames is
  ~1.1 MB a block, ~4.6 MB at B = 4.
- **The plan-wide steps per block.** The automation, MIDI, modulators and
  glides run once per process before the ops, for the whole plan. Each
  block in flight needs its own copy of what they produce (the values a
  device reads at block n), or the steps cut per track and run as the
  first stage of the track's chain.
- **Edges across tracks stay within a block.** A sidechain key (the keyed
  device's block n waits for its key's block n), sends into returns,
  groups' sums, a rack's chains and its dry / wet mix are all in the
  plan's deps already. A modulator reading another device's audio (an
  envelope follower) is a same-block edge across stages too.
- **The same bits.** Each op gets the same inputs in the same order and
  sums in the same order, so the hash must match the barrier's. Checkable
  the way a1 was (`dawbench --split`): genproj's songs and the test
  projects, hashed both ways.
- **Plugins.** p4's parking already overlaps a round trip with other
  tasks in the same block; here a bridged plugin's next block can be
  handed off while its previous answer is consumed downstream. Its
  helper is one process, so its blocks stay in order (the self-edge).
- **Where.** `daw_render_*` (export, freeze, `ctui-daw render`, dawbench),
  not the engine.

**What it would give** on project B: the path drops from 38.8 s to
about its heaviest device, Serum 2 at ~15 s. The ops total 83 s, ~10.4 s
on 8 threads, so ~15-18 s for the export against 40 s now, if Serum 2's
helper keeps up with being driven back to back.

**Steps**:
- **o0, on paper**: `dawbench --graph --pipeline B` plays the unrolled
  graph from the profile (as p0 did) with tasks split at devices, the
  speedup for B = 1..8 over project B, project A and genproj's songs. That
  says whether o1 is worth it before anything moves.
- **o1, the schedule**: tasks split at devices offline, B blocks of
  buffers, the self-edge, the pool's queue taking (task, block) pairs;
  the plan-wide steps per block. Hashes against the barrier's.
- **o2, plugins in it**: the bridged ones handed off a block ahead.
- **o3, the freeze** on a thread (as the export now) and on o1.
- Then the test projects measured (render-tests.md's set): the time,
  the CPU, the memory.
