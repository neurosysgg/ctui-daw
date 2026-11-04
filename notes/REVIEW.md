# ctui-daw — pre-beta review (2026-11-01)

Reviewed at HEAD 67a1e2e plus the uncommitted session-105 work (the menu bar,
multi-select, ctrl+alt chords). Method: `make check` on the working tree; the
architecture (device.h, engine.h, model.h, edit.c, model.c) read by hand; seven
focused passes — data safety, the realtime engine, the VST3 bridge, I/O + CLI,
release plumbing (a tarball built, tested and installed from scratch), the
uncommitted change, and the git history for private data. Every finding was
verified against the code path; what PLAN.md already lists as a leftover was
dropped. Line numbers are the working tree's at the review; re-find by name.

## Triage (2026-11-01, Opus, re-read against the code; nothing committed)

Every Tier 1 and Tier 2 finding was real except one that moved (the count-in).
Four proposed fixes were wrong or too narrow and were replaced: items 1, 3 and 5
and the `pcm.c` one; each says how below. Tier 1 is done, Tier 2 all but three,
deferred with their reasons. Tier 3 only where no decision was needed. The
vetting pass is untouched: it's the user's. Line numbers below are the review's.

## For whoever works through this

- Read CLAUDE.md first: the engine boundary, the realtime rules, "Bits", the
  gates. A fix on the realtime side gets a guarded test (tests/rt_guard.h) and
  `make TSAN=1 test`; a change to a parser gets its fuzzer; a change to a
  render's bits says so in its commit.
- Verify each item in the code before changing anything — the review was by
  reading, and the tree has moved since the line numbers were taken.
- Tick an item here when it's fixed, with the commit; strike one that turns out
  wrong, saying why. Nothing in this file is a decision the user has made: the
  "your call" items are theirs.
- `make check` before every commit; commit when asked, files staged explicitly.
- Fixing Tier 1 doesn't need the user; Tier 2 is worth asking the order of;
  Tier 3 and the vetting pass are theirs to decide.

Baseline at the review: `make check` green — 51 suites, 6582 assertions, 0
failed under ASan+UBSan, TSan, SSE2, clang and plain; lint 62 baseline / 0 new;
generated docs in sync. A dist tarball of HEAD builds warning-free, its suites
pass headless (no PipeWire, no X), `make install` / `uninstall` lay out exactly
the documented files, the installed binary finds its helper and presets,
dependency lists match the link lines, `.gitmodules` resolves to the pinned
GitHub commits.

Verdict: ready for a beta label once Tier 1 is done. The parts that protect the
user's work — atomic saves, undo's identity checks, the SPSC rings, the seqlock,
the pool's wakeups, the memfd + socketpair IPC — hold up to adversarial reading.

## Tier 1 — fix before the push

- [x] **1. The realtime thread trusts bus counts from shared memory the plugin can scribble.**
  `src/engine/bridge.c:284-296` loops `k < s->n_in` and indexes `s->in_ch[k]`,
  `s->in_active[k]` straight from the shared block (`s`); `daw_vst3_bridge_settle`
  (`src/io/plugins/vst3host.c:445-511`) never validates `n_in / n_out / in_ch /
  out_ch` — the clamp lives in the helper (`src/vst3/hostcore.c:300-326`), the
  untrusted process. The shm is a MAP_SHARED mapping inside the plugin's address
  space; glibc serves ≥128 KB allocations by mmap, so a plugin overrunning a large
  sample buffer can land in the block header: `n_in` 5-7 writes inputs over the
  output area, ≥8 or garbage → `daw_bridge_in` past the mapping → SIGSEGV on the
  DAW's realtime thread, the one failure the helper exists to prevent.
  Fix: copy `n_in / n_out / in_ch / out_ch` into HOSTED at settle, clamped to
  DAW_MAX_BUSES and 8 channels, and have bridge.c read the private copies
  (`frames` is already clamped; `latency` is safe through DELAY_MAX).
  Test: a test-plugin variant that corrupts the header after settle.
  **Triage:** Fixed, wider than written: `max_block` is read from the block too (the stride of every audio pointer), and `offline`, `rate` and `frames`; bridge.c now reads none of the layout from shared memory. Test: bridge_test's test_scribbled, no plugin variant needed.

- [x] **2. An install failing after a successful plan build frees instance states the playing song still uses (UAF on the RT / ahead thread).**
  `src/engine/engine_ui.c:160-181` (song_plans) and `:305-313`
  (daw_engine_install). `plan_build.c:1052-1058` hands the previous song's kept
  instances to the new plan once `build()` succeeds (`prev->inst[].given = 1`,
  new `borrowed = 0`). Anything failing after that and before the CMD_SONG push —
  `s->slots` (engine_ui.c:167-170), `s->ring` / `s->rec_meters` (:193-201),
  `s->held` / `s->held_ahead` (:306-313), or `daw_plan_build_around` failing
  after `daw_plan_build_ahead` succeeded (:162-166) — ends in `song_free(s)` →
  `daw_plan_free` → `fini(st); free(st)` (plan.c:7-13) on states the live side
  (and the ahead thread) is processing; prev later skips them (`given`), so no
  double free, just the RT thread reading freed memory. OOM-only, but that's a
  big project on a tight machine mid-edit.
  Fix: allocate held / held_ahead / slots / ring / rec_meters before building,
  or on failure hand the instances back the way build()'s own unwind does
  (`borrowed = 1` in the new plan, `given = 0` in prev / other) before song_free.
  **Triage:** Fixed: `daw_plan_hand_back` (plans mark what they kept), held arrays before the plans. Test: engine_test's test_install_oom fails each allocation of an install in turn (rt_guard's daw_rt_fail_in); with the hand-back removed ASan reports the use after free in synth_process.

- [x] **3. `pool_state` OOM leaves `n_async` set with NULL run-state arrays; the engine ignores `daw_plan_pool`'s failure.**
  `src/engine/plan/plan_deps.c:200-244`: `left / slots / freed` are re-malloc'd
  first, then `daw_plan_scratch_free` + `pl->n_async = n_async` happen before
  the scratch / busy / parks / n_park callocs; a failure returns 0 with those
  NULL and `n_async > 0`. `daw_plan_pool` (:258-262) sets `pl->pool = NULL` and
  returns 0; `engine_ui.c:210` casts it to void. A plan with bridged plugins
  then takes `process_pool` (`plan_process.c:949-950`, `on_tasks = pl->n_async`)
  → `pl->left[t]` / `n_park[thread]` NULL deref on the RT thread.
  Fix: set `n_async` only after the allocations succeed; have song_plans fail
  the install when `daw_plan_pool` fails for a plan with async instances.
  **Triage:** Fixed the other way: a failure leaves n_async 0 and no half-made state, so the song still plays on one thread instead of the install failing. Same sweep, with a device in two.

- [x] **4. `pw_close` frees the MIDI filter before the main filter whose `on_process` still reads it.**
  `src/io/pw.c:623-640`: `pw_thread_loop_stop` stops the main loop only; the
  context's data loop keeps calling `on_process` (`pw.c:152-153` →
  `daw_pw_midi_take(p->midi, …)`) until `pw_filter_destroy(p->filter)` (:639),
  but `daw_pw_midi_free(p->midi)` runs at :628. A cycle landing in the window
  at quit (`play`'s end, the screen's exit) is a use-after-free.
  Fix: destroy / disconnect the main filter first, then the MIDI one (or clear
  `p->midi` through the data loop).
  **Triage:** Fixed as written (`make test-pw`).

- [x] **5. Menu bar (uncommitted): `s->bar_open` is never reset, so every later popup counts as the bar's.**
  `src/ui/screen/menubar.c:135` (open_title sets it), `:140` (`is_open` =
  `bar_open >= 0 && popmenu open`), `:187-194` (bar_key), `:214-226`
  (bar_mouse); only `screen.c:858` sets -1, at start. After F10 + Esc, a track
  header's right-click menu → `→` on *Colour* makes `daw_screen_bar_key` see
  `is_open && depth == 1`, close the menu and open the "Create" title instead of
  the submenu (bar_key runs before popmenu in screen_keys.c); the same for every
  menu with a `.sub`; pointer motion over row 0 with any menu open closes it and
  opens a title; the stale title renders highlighted (:246).
  Fix: `s->bar_open = -1` in `daw_screen_menu_show` (`menus.c:28`), before
  `open_title` sets it. Add the F10 → Esc → header menu → `→` sequence to the
  `select` screens case.
  **Triage:** Fixed, not as written: resetting in menu_show after open_title set it would break the bar, so open_title sets it after; and five popups opened the menu directly (lfo_view, fm_view, mod_menu), now all through menu_show. Added to the `select` screens case.

- [x] **6. `project.json.bak` names plugin state files the same save deletes.**
  `src/import/project_files.c:88-91` copies project.json to .bak, writes the new
  text, then `prune_states()` (:40-61) removes every `plugins/*.vst3state` not
  quoted in the *new* text. States are named by content hash
  (`project_write.c:191-214`), so any plugin whose state changed since the last
  save gets a new file and its old one — the one the .bak references — is gone.
  docs/formats.md's "one step back is always there" doesn't hold for plugins
  (the .bak loads them "from their values alone", `project.c:101-112`). Same on
  save-as over another project (B's states not shared with A are deleted while
  B's .bak references them).
  Fix: prune only what neither the new text nor the .bak's text names. Test in
  project_test: save, change a plugin's state, save, the .bak's state file is
  still there.
  **Triage:** Fixed as written; an unreadable .bak prunes nothing. Autosaves are unaffected (states inline).

- [x] **7. The thread count is unbounded.**
  `src/io/cpu.c:39-41` (`daw_cpu_threads` returns any positive setting),
  `src/engine/pool.c:136-165` (creates N-1 threads until `pthread_create`
  fails, then `daw_pool_free` + NULL: silently one thread), callers
  `cli_render.c:25-30`, `cli_play.c:241-243`, `screen.c:834`. `--threads 99999`
  (a typo) or `"threads": 99999` in config.json spins tens of thousands of
  threads; `play --threads 500` asks rtkit for 500 realtime workers through
  `pw.c:752-779`. Also `--threads -5` silently means "config's".
  Fix: cap at 2 × `daw_cpu_cores()` (or 64) with a line on stderr; refuse a
  negative or non-numeric value.
  **Triage:** Fixed: twice the physical cores at most, `--threads` refuses what isn't a number, a config value past an int is safe.

- [x] **8. Export truncates the destination at open and unlinks it on cancel or failure, with no overwrite prompt.**
  `src/io/wav.c:88` (`sf_open(path, SFM_WRITE)` truncates), `src/io/export.c:138`
  (`daw_export_close`, `!done`) and `:406` (close failure) `unlink(o->path)`;
  `export_view.c`'s `start()` has no exists check; stems (`export.c:71-91`) can
  collide with unrelated files in the folder. Re-export to last week's mix.wav,
  Esc halfway (or ENOSPC) → the previous mix.wav is gone. Freeze and takes are
  safe (numbered past existing files).
  Fix: write to a temp name beside the target and rename when done (the
  recorder / impulses / resample cache already do), and ask before replacing.
  **Triage:** Fixed: written beside the target, all closed, then renamed (daw_wav_part / daw_wav_commit); the screen asks first, stems too; the CLI replaces, as documented. A link or device target (/dev/null) is written directly.

- [x] **9. An oversize control message desynchronises the helper's socket for good.**
  `src/io/plugins/vst3proto.h:59-61`, `src/vst3/hostcore.c:513-534`:
  `daw_vst3_recv` reads the 8-byte header, sees `len > DAW_VST3_MSG_MAX`
  (256 MB) and returns 0 with the body unread; every later header is body bytes.
  `get_state` has no cap on `8 + comp.len + ctl.len`. A plugin whose state
  exceeds 256 MB (sample-embedding samplers) → the first GET_STATE (adopt or
  save) wrecks the channel; audio continues (the futex path), but every later
  ask fails (`stuck()`), saves silently keep the stale state, texts and the
  editor die, status still says RUNNING.
  Fix: the helper refuses to send a reply over the max (an empty reply instead,
  logged); the DAW treats an oversize header as the helper gone (close
  `h->sock`, mark dead, the restart path takes over).
  **Triage:** Fixed: the helper replies empty and says why, the DAW's error line says the last state stands; a header past the limit kills the helper (recv returns -1).

## Tier 2 — worth doing for 0.1

- [x] **RLIMIT_CORE = 0 doesn't stop piped `core_pattern` handlers.**
  `src/vst3/hosting.c:200-201`. The kernel skips the core limit for pipe
  patterns (fs/coredump.c: "Normally core limits are irrelevant to pipes"); only
  the special value 1 aborts the dump. On systemd (`core_pattern` =
  systemd-coredump) a crashed helper is held while the core is collected — this
  is the *cause* of PLAN's known "found dead some blocks late (systemd-coredump
  holding the process)". Fix: `rlim_cur = 1`, or `prctl(PR_SET_DUMPABLE, 0)`;
  death is then seen within a block.
  **Triage:** Fixed: limit 1 (not PR_SET_DUMPABLE: it would change /proc and ptrace for plugins). The kernel logs one line per crash.
- [x] **Scan timeouts are cached as permanent failures.** `vst3scan.c:340-358,
  504-513`: a scan killed on the 20 s silence timeout is written to the cache
  under the module's stamp like a crash, never retried until the .so changes or
  `--rescan`. A loaded machine on first run, a plugin's one-time licence check,
  or a wine prefix updating itself after a wine upgrade (every Windows bundle
  times out together) hides plugins "forever", and the Plugins place shows no
  failures. Fix: don't cache timeouts, or cache them with a retry budget.
  **Triage:** Fixed: not cached, tried again next scan. The cache's comma logic counted bundles, it counts entries now.
- [x] **`make` then `make ARCH=` leaves `./ctui-daw` stale.** Both link the same
  `./ctui-daw` and `./ctui-daw-vst3` from build/ vs build-sse2/; after one, the
  binary is newer than the other tree's objects and make does nothing, so
  `make install` ships whichever ran *last*, silently — and the README lists
  both commands back to back. Same with SAN=1 / TSAN=1 builds of the binary.
  Fix: link into `$(BUILD)/bin` and copy, or a flavour stamp the binaries
  depend on. Document in development.md either way.
  **Triage:** Fixed: build/.flavour, a change of flavour relinks.
- [x] **No PipeWire → the screen refuses with no hint.** `pw.c:561-566`
  ("PipeWire: no connection") → `screen.c:823-831`, exit 1; no fallback to the
  null driver, the message doesn't mention `--driver null`, README and
  docs/cli.md say nothing about a missing daemon. Not a hang (connect fails
  fast; a daemon that never answers is bounded by the 2 s wait at pw.c:606-611).
  **Triage:** Fixed: the message says what to try; docs/cli.md too.
- [x] **CLI `render` / `export` have no SIGINT handler** (`cli_render.c`; only
  `play` has one, `cli_play.c:273-274`): ctrl+C leaves OUT.wav — and, in a
  normalizing export's second pass, every stem — half-written. `render`'s own
  write-failure path (`cli_render.c:91-96`) keeps the file where `export`
  (`export.c:400-408`) removes it. Install the handler; make render match export.
  **Triage:** Fixed: same temp file, ctrl+C leaves what was there, exit 1. Tried on a real project.
- [x] **`pcm.c:105-107` clamps the data size only when `st_size > data_start`.**
  A WAV whose `data` header is the last 8 bytes with size 0xFFFFFFFF
  (`wav.c:137-139`), or an AIFF whose SSND offset points past EOF
  (`aiff.c:112-117`), keeps a 4 GB data_size: hours of duration in the browser,
  and `audio.c:114,129` reallocs `seconds*rate*ch*4` (16 GB for 8-bit mono)
  before reading zero frames → "out of memory" instead of "no audio in it".
  Memory-safe (reads bounded by fread), wrong result. Fix: `>=`.
  **Triage:** Fixed, not with `>=`: that misses the AIFF case (data_start past EOF), so it clamps to what's there.
- [ ] **MP3: whole file in memory, `int` lengths.** `mp3.c:131-171` reads the
  entire file; `:35, :534` pass `(int)(len - *pos)` to minimp3; `frame_off` is
  uint32_t (:254). Over 2 GB minimp3 gets a negative length, over 4 GB seeks go
  wrong; a 500 MB mp3 costs 500 MB per open — and the streamer opens a file per
  note-on, so an mp3 sample streamed costs a whole-file read each note.
  **Triage:** Half done: files past 2 GB are refused, so the int and uint32_t paths can't be reached. Deferred past 0.1: the whole-file read per note-on of a streamed mp3 (a streaming mp3 reader, not a fix).
- [ ] **The UI thread can block in `daw_vst3_send` without a timeout.**
  `vst3host.c:555-557` via `set_state` (:772) at settle / restart: `ask()`'s
  10 s cap covers the reply only; the send blocks once the socket buffer
  (~200 KB) is full. A state blob above that, sent while the helper's main
  thread sits in a plugin call (a run-loop timer's licence check; `serve()`
  dispatches loop handlers before reading the socket, `hosting.c:179-184`),
  stalls the UI until the plugin returns. Fix: non-blocking socket + poll with
  the same deadline.
  **Triage:** Deferred past 0.1: past the deadline a half-sent message can only end in killing the helper, so a slow but healthy plugin dies where today the screen only stalls. Needs a decision on that deadline, not a patch.
- [x] **The second `q` deletes the autosave.** `screen_file.c:510`
  (`daw_screen_autosave_drop` before `ctui_app_quit`): the only path where
  unsaved work is unrecoverable, and key repeat reaches it. `.kept.json` exists
  for exactly this (`autosave.c:94-99`): rename instead of `remove()`.
  **Triage:** Fixed: moved to .kept.json. Holds what the last autosave held.
- [x] **The 64 MiB limit is off by 4 KiB between save and load; the autosave writer has no cap.**
  `files.c:25-27`: the read loop refuses once `n + 4097 > cap`, so a file of
  size ≥ max − 4096 is "too big" (probed: max 65536 → 61439 reads, 61440
  refused). `daw_project_save` accepts `strlen(text) <= 64 MiB`
  (`project_files.c:79`): a project.json of 67104768..67108864 bytes saves and
  can't be reopened. Same off-by-4K for MAX_STATE (256 MiB) and MAX_AUTOSAVE
  (1 GiB). `daw_autosave_write` (`autosave.c:37-56`) has no size check: an
  autosave past ~1 GiB is written but never restorable.
  **Triage:** Fixed; read to the byte, ferror checked, the autosave writer refuses past its cap.
- [x] **`pack` follows symlinks.** `pack.c:280` stat() then recursion at :287: a
  symlink to a folder is packed in full (`samples/lib -> ~/SampleLibrary` ships
  the library; a link to $HOME ships everything readable); a loop is bounded
  only by ELOOP (probed: 41 copies of the project from one link, no crash). The
  reader skips link entries *silently* (`pack.c:583-584`, not counted) where
  docs/formats.md says "links are refused": a project whose sample was a symlink
  unpacks with it missing and nothing says so. Use lstat; refuse or report.
  **Triage:** Fixed: a link to a folder refuses the pack, naming it; a link to a file goes in as the file (the note's "missing sample" case can't come from our writer); `unpack` says how many links a foreign package had.
- [x] **A project's plugin `state` may be any absolute path.** `project.c:58-66`
  (`path_in`), `:101-112`, `plugins.c:417-455`: a foreign project naming
  `/home/u/.ssh/id_ed25519` as a .vst3state reads it (≤ 256 MB), feeds it to the
  plugin, and the next save copies it into the project's plugins/ as
  HASH.vst3state. Restrict to inside the project folder.
  **Triage:** Fixed: absolute paths and `..` refused with a warning. Neither library has one.
- [x] **`e->a.song` is read by the live thread without synchronisation.**
  `engine.c:670` (`woken`) and `:796` (`rest`) read it when `e->song == NULL`;
  `engine_ahead.c:147` writes it from the ahead thread. Window: the cycles after
  start / first install until the first record arrives (threaded mode). Aligned
  pointer, the song alive, so benign on x86, but a C11 race TSan doesn't see
  because the suites spin on `daw_engine_ahead_ready` before each cycle
  (`engine_test.c:871, 907`). Fix: skip wake / rest on the ahead song when
  `e->threaded` (its plan has no pool then anyway).
  **Triage:** Fixed as written.
- [x] **Count-in at a 0-BPM tempo segment.** `engine_ahead.c:88`: `tr.bpm` is 0.0
  when the segment's `rate.num == 0` (`plan.c:143` guards that division;
  `tempo.c:29, 216` treat num 0 as possible) → `rate*60.0/0.0` = inf →
  `llround(inf)` UB → `count_beat` garbage, `segment()` (:227-229) yields a
  negative span cast to `uint32_t` into `daw_plan_process` past DAW_MAX_BLOCK on
  the RT thread. Only if a project can carry a 0-BPM segment: check the model's
  clamps; if it can't, strike this.
  **Triage:** 0 BPM can't come from project.json, but a huge tempo could: count_beat 0, a modulo by zero on the realtime thread. Guarded both; test_count_in_tempo.
- [ ] **Xvfb for wine helpers has no access control.** `wine.c:65-66`
  (`Xvfb -displayfd 3 -nolisten tcp`, no `-auth`): any local user can connect to
  the unix socket and snoop / inject into the plugins' hidden windows (licence
  dialogs render there). Only `atexit(xvfb_stop)`: a DAW crash orphans it.
  Multi-user machines only.
  **Triage:** Deferred past 0.1: multi-user machines only; the orphan after a crash stays.
- [x] **Uncommitted selection work, three small ones.**
  (a) `daw_arr_tracks_siblings` (`arrange_tracks.c:311`) counts a return
  (parent -1) as a sibling of top-level tracks, so Edit > "Group the tracks" and
  the header menu's item are enabled for {track, return} or a lone return;
  `daw_arr_tracks_group` / `_gather` then fail in `daw_arr_tracks_move`
  (`block_end` refuses `last >= first_return`) after `daw_arr_group` already
  ran — the callers do `daw_edit_cancel` (`arr_edit.c:415, :455`), so no
  corruption, but `daw_screen_tracks_step` says "Those tracks aren't on one
  level." (:416), untrue. Return 0 when any root is `>= first_return`; add a
  refused-gather test (none covers a refusal after a move).
  (b) shift+↑/↓ with picks set: `arr_keys.c:68-69` sets `s->anchor = s->track`
  without `daw_screen_tracks_one`; `daw_screen_arr_range` (`arranger.c:285`)
  takes the picks path while `picks > 0`, so the run never shows or acts.
  (c) `autosave_view.c:66` passes `s->w.h / 3` — a row relative to `s->w`,
  now one row high; every other opener passes an absolute row.
  **Triage:** Fixed, all three.
- [x] **Hostile or hand-edited project.json.** Automation points cast raw
  doubles — `(int64_t)ctui_json_num(...)`, `(float)ctui_json_num(...)` at
  `project.c:421-422, 428` — float-cast overflow UB on 1e300 (`ctui_json_llong`
  clamps, `json.c:379-386`, but isn't used here); SAN=1 would catch a test, the
  release build yields INT64_MIN. `files.c:36-41` never checks `ferror()`: an
  EIO yields a silently truncated buffer — a parse error for project.json
  (safe), a truncated blob handed to the plugin and re-saved for a state.
  **Triage:** Fixed: daw_reader_float at every such cast (six, not three), ferror in files.c.
- [x] **`pw_midi`'s node table takes every node.** `pw_midi.c:16, 183-191`: 128
  entries, no class filter (every stream is a node). On a busy desktop a MIDI
  bridge appearing after the 128th node isn't recorded, so `source()`
  (:125-129) rejects its ports: no MIDI from it, nothing said.
  **Triage:** Fixed: MIDI's nodes only.

## Tier 3 — docs, plumbing, CI

- [x] docs/manual.md:216-222 (uncommitted): "`[` `]` work from `[` `]` work
  from", and ctrl+G described twice in one paragraph.
  **Triage:** Fixed.
- [x] `ctui-daw --help` prints the usage to stderr with exit 0 (`--help | less`
  shows nothing); stderr is right for the exit-2 bad-usage path only.
  **Triage:** Fixed: stdout.
- [x] `src/io/installed.h` isn't self-contained under `-std=c11` (`readlink`
  implicit); works only because its three includers define `_GNU_SOURCE`.
  Matters on musl. Add the feature macro guard in the header.
  **Triage:** Fixed.
- [x] CI (`.github/workflows/ci.yml`): no Arch job though README claims "built
  and tested on … Arch"; `fedora:latest` isn't the claimed Fedora 44 (pin or
  reword); runs `make` + `make test` + `--version` only — no `make check`, no
  `make ARCH= test` (the SSE2 build and the bit-for-bit claim untested in CI),
  no `make docs-check`, no `make install DESTDIR=… && …/bin/ctui-daw
  --version`, no dist-tarball build. The suites need no PipeWire or X
  (verified headless), so the containers are fine. Lint would need clang +
  clang-tidy + cppcheck installed.
  **Triage:** Fixed (session 114): Arch added, Fedora pinned to 44; each image
  also runs `ARCH= test`, `docs-check`, an install into DESTDIR (its binary's
  --version, the helper, the presets) and the dist tarball built and tested
  from scratch; a sanitizer job (ASan + UBSan, Arch's gcc). TSan and lint left
  out (TSan in GitHub's containers is flaky; lint's tools). Tried locally in
  docker, ubuntu:24.04 and archlinux:latest: green.
- [x] gcc 16 `-Wstringop-overread` from PipeWire's own header
  (`spa/pod/builder.h:164`) inlined into `tests/driver_test.c:199`: pass the
  pkg-config include dirs as `-isystem` so system headers' warnings are off.
  **Triage:** Fixed in the test: tried `-isystem` first, gcc warns anyway (the
  warning is raised after inlining, where the header's system status is
  gone), so driver_test's pragma around keys_process takes it too.
- [x] `make test` leaves an empty `tests/ctui.log` in an unpacked tarball
  (gitignored, so harmless to `git archive`).
  **Triage:** Fixed: run_tests.sh removes it when nothing was logged.
- [x] `ctui-daw help` tries to open a project named "help" ("can't open it",
  exit 1); docs/cli.md's line on `export SONG` with no output file is ambiguous
  (reality: usage, exit 2); development.md's "needs libxcb" doesn't say it's
  the helper's only (ldd: the main binary doesn't link it).
  **Triage:** `help` fixed before; both docs lines now (session 114), and the
  README says the same.
- [x] `screen.c:106-154` uses `path[1024]` for the config path where everything
  else is 4096: a long `XDG_CONFIG_HOME` truncates and the config is silently
  not found. `export.c:71-91` stem names can truncate near PATH_MAX.
  **Triage:** Fixed for the config path; stem names near PATH_MAX left.
- [x] A freeze or take made before the project's first save, and every save-as,
  collects into `samples/` root (`collect()` uses SAMPLES only,
  `project_write.c:159, 514`), not the `samples/frozen/` / `recorded/`
  formats.md draws. Cosmetic.
  **Triage:** The doc made true instead: moving them would change what a save
  writes (the corpus's save hashes) for a cosmetic gain.
- [x] Save-as into an existing folder that holds no project.json isn't asked
  about (`screen_file.c:75-82` checks `daw_project_is` only) and writes
  project.json / samples / plugins into it, pruning any `plugins/*.vst3state`
  there.
  **Triage:** Fixed (session 113): a folder with files in it asks first, as a
  project does (daw_folder_used).
- [x] Decoders: ctui-mus fuzzes the shared ones (aiff.c identical, pcm.c 8
  lines, id3.c 2, wav.c +34); the un-fuzzed delta is `wav.c:46-65 read_smpl`
  and the Vorbis-in-WAV handoff (`any.c:34-59` → `ogg.c:128-153`), both
  bounds-checked by reading. A `wav` harness here seeded with FL's Vorbis-in-WAV
  and smpl files covers it cheaply. `tests/audio_test.c` has no AIFF case.
  **Triage:** Fixed: tools/fuzz/wav.c over daw_audio_load (a WAVE, or an AIFF
  by its FORM), seeds of PCM 16 / 24 / float, smpl, Vorbis in a WAVE and an
  AIFF; 240 s, 20811 inputs, nothing found. audio_test's test_aiff.
- [x] Argument nits: `--tail-ms` / `--rate` are `strtoul` cast to uint32
  (`cli_render.c:52, 118, 130`: 4294968296 → 1000); `plugins --editor NAME abc`
  → `atof` 0 → closes at once (`cli_plugins.c:204`); `latency --input X:0` gives
  channel UINT32_MAX and the message "X has N channels" (`cli_play.c:528,
  543-547`); `daw_cli_cmd_play` plays on with the old install when the pool
  re-install fails (`cli_play.c:257-259`).
  **Triage:** Fixed: daw_cli_count / daw_cli_number (cli_render.c) read every
  option's number whole and in its range, exit 2 naming it (docs/cli.md
  lists them); latency's channel read before the driver opens; play says it
  plays on one thread when the pool's install fails.
- [x] `tools/screens.py` runs the checkout's `tools/screens.c` against HEAD's
  build too: with every case a row taller it's uninformative for the menu-bar
  commit (the comparison was done by hand against 67a1e2e's dumps). The new
  `select` case covers F10 / click / Right / Esc, ctrl+click ×2, ctrl+G, undo —
  not the ctrl+alt aliases nor redo.
  **Triage:** Fixed: `--rev-cases` runs REV's side with REV's own
  tools/screens.c; `select` goes on with redo and ctrl+alt+R / M sent as
  kitty sends them (CSI u: a legacy ESC + ctrl+M is alt+Enter).
- [ ] (the comment's in; the wine orphan stands) `PR_SET_PDEATHSIG` is per parent *thread* (`hosting.c:199`): it works
  because every `bridge_open` runs on the main thread or the screen's one loader
  thread (freed only at exit). Worth a comment — an open from a pool / ahead
  thread would SIGKILL the helper when that thread exits. The wine helper has
  no death signal; it leaves on pipe EOF unless the plugin is hung → orphan.
- [x] Log fallback is silent: if the state dir can't be made (`screen.c:696-716`)
  ctui keeps `ctui.log` in the cwd; if that fails too, stderr under the TUI.
  **Triage:** Fixed: the line says where the log went and why (and the log
  too); seen headless with XDG_STATE_HOME a file.
- [x] docs/formats.md "up to 1 GiB of tar": the cap is on gzip bytes
  (`pack.c:800` WHOLE_MAX); the inflated tar (up to 4 GiB, ISIZE) is malloc'd
  whole (`:716`) on top — an OOM vector on a hostile .tar.gz, not a
  write-outside one.
  **Triage:** Fixed the wording; the whole-tar malloc stands.
- [x] PLAN.md "cheap cleanups" stand: FNV-1a in 8 copies, `has_ext` in 5, 5
  unused functions, lint's 62.
  **Triage:** Done (session 114): engine/hash.h's daw_fnv (16 copies across
  src, tools and tests), daw_file_has_ext for ours (decode/'s two are
  ctui-mus's, kept as lifted), the 5 removed (daw_plan_dropped kept: the
  only reader of a counter worth showing), failures on the line logged too
  (daw_screen_fail, 32 places). Lint's 62 re-read: each still the false
  positive or the choice its comment says; kept (57 now: the hash loops were 5).

## Publishing — the vetting pass (the user's calls)

- [ ] **Commit before `make dist`**: the tarball is HEAD; the 41 modified files
  and the untracked `src/ui/screen/menubar.c` aren't in it, and HEAD's README
  still documents the ctrl+shift chords.
- [ ] **Author email on all 214 commits** (author and committer) — public on
  GitHub as is; a rewrite costs nothing today (no remote yet, no tags).
- [ ] **Kilohearts factory-preset JSON in the fuzz seeds**:
  `tools/fuzz/seeds/khs/disperser.state`, `multipass.state`, `multipass.json`
  (~140 KB, `"author":"Niclas"` — a Kilohearts preset author) — a
  redistribution question; `tools/fuzz/seeds/flp/lfotool.flp` (95 KB, a
  Cableguys LFOTool plugin state) too. The `neuro.SYS`-authored
  (`convolver.state`, `snapheap.state`, `trancegate.state`, `snapheap.json`)
  and `made-*.state` seeds are the owner's own. Replace the third-party ones
  with synthetic or own states before the push (the corpora in
  ~/.cache/ctui-daw/fuzz aren't shipped).
- [ ] **Song and project names**: ~20 commit messages ("who are u idea 2",
  "ill's growls / BASSES WET LAYER / SNARE 2", "take me away's SNARE / hihat /
  KICK POST", "mcdonalds against FL's render", "dubstep id"); in source
  `flp_file.c:25`, `flp_internal.h:34`, `flp_mixer.c:555, 747`,
  `flp_live.c:16, 221`; in tests `khs_test.c:455` ("the WNA bootleg"),
  `plan_test.c:1731`, `flp_test.c:352, 3224`; the seed `live.flp` embeds
  `C:\Rendered\GROWL (consolidated)_2.wav`; HISTORY.md (take me away 13,
  mcdonalds 9, who are u 10, ill 12, alien house 4, Chaos 3, …) and PLAN.md
  (:9, :190, :203, :250). "Proof of progress" or private — one decision.
- [ ] `HISTORY.md:454` has `/run/media/neuroSYS/nvme/neuro.SYS PROJECTS`;
  `HISTORY.md:692` the old Windows drive layout; `flp_file.c:99-101` the same
  anonymised to "me"; the `pack` tar seeds (`gnu`, `gnu-long`, `pax`.tar.gz)
  carry `neuroSYS/neuroSYS` as tar owner / group names (`ours.tar.gz` has 0/0).
- [ ] 173 `ctui-wm` / 151 `notes/` references in src/, tools/, tests/, docs/
  (targets: notes/vst-replace.md 58, daw-threads.md 41, render-tests.md 16,
  flp.md 15, daw.md 13, daw-library.md 5, dsp-cache.md 1 — all in ctui-wm).
  Known: the studies need a home here (this folder) first.
- [ ] `Claude-Session` links on 187/214 commits, `Co-Authored-By` on all; nothing
  else personal in the messages beyond the song names above.
- [ ] No secrets, keys, tokens or emails in the tree or any added line of
  history (checked); no blob over 1 MB ever committed; the repo has never been
  gc'd (5274 loose objects, 67 MB → ~3.5 MB packed; GitHub packs on push).
- [ ] `https://github.com/neurosysgg/ctui-daw` doesn't exist yet and the repo
  has no `origin`. `.gitmodules`' relative URLs resolve to
  `github.com/neurosysgg/ctui` and `/c-udsp` for the GitHub clone — correct,
  both have `main` at the pinned commits (f09a7659, f55b0904). A *local*
  `git clone --recursive ~/Projects/ctui-daw X` fails on `../c-udsp` (the
  checkout is `c-µdsp`). The non-ASCII path `vendor/c-µdsp` builds fine on
  Linux; a trap for Windows checkouts of contributors.
- [ ] vendor/vst3_c_api at v3.8.1_build_84, its BSD-style LICENSE.txt in the
  tarball — fine with the notice kept. The tarball also ships CLAUDE.md,
  PLAN.md, HISTORY.md (tracked) — intentional, presumably.

## What's solid (so nothing here gets re-audited)

`files.c`'s write is a correct atomic write: temp beside the target named per
pid, fwrite + fflush + fsync + fclose, rename over the old file, fsync of the
directory, the temp removed on any failure; nothing touches project.json before
the whole new text exists and the .bak copy (itself temp + fsync + rename) has
succeeded, so ENOSPC, a read-only folder, a failed fsync and a crash all leave
the old file. Paths with spaces / unicode / trailing slashes and symlinked
folders are handled as byte strings; realpath only keys the autosave. The pack
reader refuses absolute paths, `..`, `.` and empty components, never creates
links or devices, writes only into a folder it required empty, unpacks beside
through FOLDER.part; pack_test covers traversal, a broken member, a cut-short
package and the .part flow. zip.c bounds-checks every offset and size against
the file, caps counts and inflate size, verifies CRCs; both extractors
(dawproject, flp) write into the cache, never the project folder. Version > 1
and an unknown non-plugin device id are refused before anything is built or
written. Missing samples and states are kept by name and re-saved as they were.
The autosave path is atomic, never touches project.json, is moved aside before
the question and kept as .kept.json after the answer.

`edit.c`'s undo is sound: byte snapshots for data, detach / attach with identity
checks (`got == s->obj`) for structure, failed runs rolled back, strict LIFO so
eviction can never free what a younger command still points at; the one
fragility — an array step over a container (`p->tracks`, `c->devices`) plus a
structure step on the same container in one command breaks redo — is handled by
ordering in `daw_arr_tracks_group` (group first, then the moves) and covered by
arrange_test's `check()` (text after undo and redo). `model.c`'s detach / attach
keep parent indices consistent and refuse what the identity checks rely on.
`DAW_TRACK.picked` needs no copy handling (tracks are only calloc'd).

`ring.c` is a correct SPSC queue (power-of-two cap, 64-bit modular indices,
release / acquire both sides); every ring is single-producer / single-consumer
by thread. `seqlock.h` is the Boehm variant done right. `pool.c`'s sleepers /
gen and busy / open Dekker pairs are seq_cst: no lost wakeup, no worker runs
after `daw_pool_run` returns, exactly one push per task, shutdown joins before
anything is freed. The ahead bell can't lose a wakeup; R_SONG records order the
ahead switch before the live one, so no instance, delay or clock is ever touched
by both threads; the garbage room check and `daw_engine_free` free each song
exactly once. stream.h's slot fields are single-owner in every state. capture.c
and recorder.c are correct. Both MIDI parsers are bounded on garbage, SysEx and
truncated packets. Teardown order in screen.c and cli_play.c is right (driver →
engine → recorder / streamer / streams → pools).

The IPC is a memfd + AF_UNIX socketpair passed by inheritance — no path, no
other user can connect or map; the helper checks magic / version / size /
max_block ≤ 65536 against fstat before trusting the block; every message length
is checked on both sides (set_state's cl / tl, text len == 12, parse ≥ 4,
editor ≥ 4 / 16, GET_PARAMS n % 12, state ≥ 8, events ≥ 4 / 12); ids are
mapped by lookup never by index; bridge.c's process is allocation- and
lock-free, its wait bounded live by deadline × block and offline by 30 s +
SIGKILL; a dead helper is detected via pidfd, quit() is bounded (2 s then
SIGKILL + waitpid), fds closed on every failure path; bogus latency / tail can't
OOM (DELAY_MAX); the scan runs each bundle in its own process with a silence
timeout, hang and crash variants tested, the cache version-checked, keyed by
mtime + size, written tmp + rename, a corrupt cache just rescans; vstpreset.c
bounds every offset and its fuzzer hits the exact entry point; wine is spawned
via argv (no shell), the prefix env scrubbed; the run loop's handlers are
re-entrancy-safe and cross-thread edits go through a mutex + pipe wake.

PCM / AIFF arithmetic is 64-bit throughout, channels 1..64, rate 1..1536000,
bits validated per encoding, data clamped to whole frames; tag chunks bounded;
id3's frame walk and every sub-parser bounds-checked; flac.c and mp3.c stop on
a channel change; ogg.c's callbacks check bounds; a 0-channel / 0-rate file is
refused before any division. Writers (export, freeze, impulses, recorder, the
resample cache) go through temp names and unlink what's unfinished. XDG handling
matches config.md; `installed.h` uses /proc/self/exe; PipeWire teardown (bar the
MIDI filter) is in order, a vanished default sink falls back to the first, and
`on_process` guards `n > PW_MAX_FRAMES`, NULL buffers and inputs; loader,
streamer and recorder stop by flag + join; latency.c's test signal is 4 frames
at 0.5 every half second. docs/cli.md matches the usage verb for verb and flag
for flag; docs/config.md's keys match the code; the log path matches; exit codes
0 / 1 / 2 match on every path read. The lint baseline's 62 are honestly triaged.
