#define _GNU_SOURCE

#include "daw_test.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/engine.h"
#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/render.h"

/* playing ahead (notes/daw-threads.md a2): every engine made
 * here plays its songs split while live_ahead is set -- main runs the
 * transport's cases both ways */
static int live_ahead;

static DAW_ENGINE *new_engine(uint32_t rate) {
  DAW_ENGINE *e = daw_engine_new(rate);
  if (e) {
    daw_engine_set_ahead(e, live_ahead, 0);
  }
  return e;
}
#define daw_engine_new(rate) new_engine(rate)
#include "engine/ring.h"
#include "import/utrk.h"
#include "io/driver.h"
#include "io/wav.h"
#include "late_device.h"
#include "rt_guard.h"

/* The realtime engine: the ring, plans kept across edits, the transport,
 * and the engine playing utracker's songs to the same bits as the offline
 * render -- with a song swapped in mid-play too. What the realtime side
 * runs is run under rt_guard: no allocation, no mutex. */

#define RATE 48000
#define BEAT 24000 /* frames, 120 BPM */

static int16_t *read_pcm(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long bytes = ftell(f);
  fseek(f, 0, SEEK_SET);
  int16_t *pcm = malloc((size_t)bytes);
  *n = fread(pcm, 2, (size_t)bytes / 2, f);
  fclose(f);
  return pcm;
}

/* the pool the songs play on (NULL: the one thread), and every how many
 * cycles its count changes (0: never; 4, 1, 2, 3 in turn) */
static DAW_POOL *live_pool;
static int live_switch;

/* the realtime side, guarded -- every thread with a pool */
static void process(DAW_ENGINE *e, float *out, uint32_t frames) {
  daw_rt_guarded = 1;
  atomic_store(&daw_rt_guard_all, live_pool != NULL);
  daw_engine_process(e, out, frames);
  atomic_store(&daw_rt_guard_all, 0);
  daw_rt_guarded = 0;
}

static DAW_PROJECT *load(const char *name) {
  char path[256], err[256], warn[512];
  snprintf(path, sizeof(path), "data/utrk/%s.utrk", name);
  return daw_utrk_import(path, err, sizeof(err), warn, sizeof(warn));
}

static void test_ring(void) {
  DAW_RING r;
  daw_ring_init(&r, sizeof(int), 3);
  DAW_TEST_ASSERT(r.cap == 4 && daw_ring_space(&r) == 4,
                  "a ring of 3 rounds up to 4 slots");
  int ok = 1;
  for (int round = 0; round < 3; round++) {
    for (int i = 0; i < 4; i++) {
      ok &= daw_ring_push(&r, &i);
    }
    int x = 9;
    ok &= !daw_ring_push(&r, &x);
    for (int i = 0; i < 4; i++) {
      const int *v = daw_ring_peek(&r);
      ok &= v && *v == i;
      daw_ring_pop(&r);
    }
    ok &= daw_ring_peek(&r) == NULL;
  }
  DAW_TEST_ASSERT(ok, "full refuses, items come out in order, around again");
  daw_ring_fini(&r);
}

/* a note at tick 0 on a track with a voice and a delay */
static DAW_PROJECT *delay_project(DAW_DEVICE **delay) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  *delay = daw_chain_add(&t->chain, "udsp.delay");
  DAW_CLIP *c = daw_clip_add(t, 0, 16 * DAW_PPQN);
  daw_clip_note(c, 0, DAW_PPQN / 4, 69, 1.0f);
  p->length = 16 * DAW_PPQN;
  return p;
}

static void test_plan_keeps(void) {
  DAW_DEVICE *delay;
  DAW_PROJECT *p = delay_project(&delay);
  char err[128];
  DAW_PLAN *a = daw_plan_build(p, NULL, err, sizeof(err));
  DAW_PLAN *b = daw_plan_build(p, a, err, sizeof(err));
  DAW_TEST_ASSERT(a && b && daw_plan_kept(b) == 2 &&
                      daw_plan_state(a, delay->id) ==
                          daw_plan_state(b, delay->id),
                  "a plan built from another keeps both instances");
  daw_device_set(delay, "feedback", 0.1f);
  p->tracks[0]->chain.mixer.mute = 1;
  DAW_PLAN *c = daw_plan_build(p, b, err, sizeof(err));
  DAW_TEST_ASSERT(c && daw_plan_kept(c) == 2 && daw_plan_instances(c) == 2,
                  "a muted track's devices stay in the plan, kept (d9a)");
  p->tracks[0]->chain.mixer.mute = 0;
  DAW_PLAN *d = daw_plan_build(p, c, err, sizeof(err));
  DAW_TEST_ASSERT(d && daw_plan_kept(d) == 2 &&
                      daw_plan_state(d, delay->id) ==
                          daw_plan_state(a, delay->id),
                  "unmuted: the same instances still");
  /* free in the order the realtime side hands them back */
  daw_plan_free(a);
  daw_plan_free(b);
  daw_plan_free(c);
  daw_plan_free(d);
  daw_project_free(p);
}

/* a song played by the engine, `block` frames a cycle, with the same
 * project installed again every `swap` cycles (0: never) */
static size_t ahead_slots; /* the last song played's tracks ahead */

static int16_t *play_song(DAW_PROJECT *p, size_t total, uint32_t block,
                          int swap) {
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_set_pool(e, live_pool);
  daw_engine_set_ahead(e, live_ahead, 0);
  if (!daw_engine_install(e, p, err, sizeof(err))) {
    printf("  install: %s\n", err);
    daw_engine_free(e);
    return NULL;
  }
  daw_engine_play(e);
  float *buf = malloc((size_t)block * 2 * sizeof(float));
  int16_t *pcm = malloc(total * 2 * sizeof(int16_t));
  int cycle = 0;
  for (size_t done = 0; done < total; cycle++) {
    uint32_t k = total - done < block ? (uint32_t)(total - done) : block;
    if (swap && cycle % swap == swap - 1) {
      daw_engine_install(e, p, err, sizeof(err));
    }
    if (live_switch && cycle % live_switch == 0) {
      static const unsigned counts[] = {4, 1, 2, 3};
      daw_engine_threads(e, counts[cycle / live_switch % 4], 0);
    }
    process(e, buf, k);
    daw_pcm16(buf, pcm + done * 2, (size_t)k * 2);
    done += k;
  }
  const DAW_PLAN *with = daw_plan_with(daw_engine_plan(e));
  ahead_slots = with ? daw_plan_slots(with) : 0;
  free(buf);
  daw_engine_free(e);
  return pcm;
}

static void sleep_ms(int ms);

/* until the ahead side's caught up, at most 5 s (by the clock: a sleep of
 * 0 is a syscall's time on Linux, next to nothing under wine) */
static void wait_ready(DAW_ENGINE *e) {
  struct timespec t0, t;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  while (!daw_engine_ahead_ready(e)) {
    sleep_ms(0);
    clock_gettime(CLOCK_MONOTONIC, &t);
    if ((t.tv_sec - t0.tv_sec) * 1000000000L + (t.tv_nsec - t0.tv_nsec) >
        5000000000L) {
      break;
    }
  }
}

/* a3: the ahead side on a thread of its own, ms ahead: the song played
 * in cycles of block (each when it's caught up, so none finds a record
 * missing) into total frames and the window more -- what came before the
 * song's record is the window's silence; NULL on failure */
static int16_t *play_ahead(DAW_PROJECT *p, size_t total, uint32_t block,
                           uint32_t ms, uint32_t *window, int *late) {
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  if (!daw_engine_set_ahead(e, 1, ms)) {
    daw_engine_free(e);
    return NULL;
  }
  *window = daw_engine_window(e);
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_play(e);
  const size_t all = total + *window;
  float *buf = malloc((size_t)block * 2 * sizeof(float));
  int16_t *pcm = malloc(all * 2 * sizeof(int16_t));
  *late = 0;
  for (size_t done = 0; done < all;) {
    const uint32_t k = all - done < block ? (uint32_t)(all - done) : block;
    wait_ready(e);
    *late |= !daw_engine_ahead_ready(e);
    process(e, buf, k);
    daw_pcm16(buf, pcm + done * 2, (size_t)k * 2);
    done += k;
  }
  free(buf);
  daw_engine_free(e);
  return pcm;
}

static void test_golden(const char *name) {
  DAW_PROJECT *p = load(name);
  char path[256];
  snprintf(path, sizeof(path), "data/utrk/%s.pcm", name);
  size_t nw = 0;
  int16_t *want = read_pcm(path, &nw);
  if (!p || !want) {
    DAW_TEST_ASSERT(0, "%s loads", name);
    daw_project_free(p);
    free(want);
    return;
  }
  const size_t total = nw / 2;
  int before = atomic_load(&daw_rt_violations);
  int16_t *got = play_song(p, total, 256, 0);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: played live, 256 frames a cycle, every sample the "
                  "reference's",
                  name);
  free(got);
  got = play_song(p, total, 333, 7);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: installed again every 7th cycle while playing, still "
                  "every sample (instances and held notes carried over)",
                  name);
  free(got);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "%s: the realtime side never allocated or locked", name);
  /* on a live pool's threads (p3): woken at each cycle, resting after */
  live_pool = daw_pool_new_with(4, &(DAW_POOL_OPTS){.spin_ns = 50000});
  got = play_song(p, total, 256, 0);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: on four threads, every sample the reference's", name);
  free(got);
  got = play_song(p, total, 333, 7);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: four threads, installed again every 7th cycle", name);
  free(got);
  live_switch = 3; /* the adaptive count's moves, made often */
  got = play_song(p, total, 256, 5);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: 4, 1, 2, 3 threads in turn every 3rd cycle, every "
                  "sample still",
                  name);
  free(got);
  live_switch = 0;
  daw_pool_free(live_pool);
  live_pool = NULL;
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "%s: nothing allocated or locked on any of them", name);
  /* split: the tracks that can in an ahead plan, the rest around it */
  live_ahead = 1;
  got = play_song(p, total, 256, 0);
  DAW_TEST_ASSERT(got && ahead_slots > 0 && memcmp(got, want, nw * 2) == 0,
                  "%s: %zu tracks ahead, every sample the reference's", name,
                  ahead_slots);
  free(got);
  got = play_song(p, total, 333, 7);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: ahead, installed again every 7th cycle", name);
  free(got);
  live_pool = daw_pool_new_with(4, &(DAW_POOL_OPTS){.spin_ns = 50000});
  got = play_song(p, total, 256, 0);
  DAW_TEST_ASSERT(got && memcmp(got, want, nw * 2) == 0,
                  "%s: ahead, on four threads", name);
  free(got);
  daw_pool_free(live_pool);
  live_pool = NULL;
  live_ahead = 0;
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "%s: split, nothing allocated or locked", name);
  /* the ahead side on its thread, 50 ms ahead */
  uint32_t w = 0;
  int late = 1;
  for (int k = 0; k < 2; k++) {
    const uint32_t block = k ? 64 : 256;
    got = play_ahead(p, total, block, DAW_ENGINE_AHEAD_MS, &w, &late);
    int quiet = got != NULL;
    for (size_t i = 0; got && i < (size_t)w * 2; i++) {
      quiet &= got[i] == 0;
    }
    DAW_TEST_ASSERT(got && w == RATE * DAW_ENGINE_AHEAD_MS / 1000 && !late &&
                        quiet && memcmp(got + (size_t)w * 2, want, nw * 2) == 0,
                    "%s: ahead on its thread, %u frames a cycle: %u frames "
                    "late (the window), then every sample the reference's",
                    name, block, w);
    free(got);
  }
  free(want);
  daw_project_free(p);
}

static void sleep_ms(int ms);

/* a live pool's hooks (p3; the driver's daw_driver_pool): its threads
 * made by create, start run on each before the pool's handed out */
static atomic_int made, started;

static int count_create(void *user, pthread_t *t, void *(*fn)(void *),
                        void *arg) {
  (void)user;
  atomic_fetch_add(&made, 1);
  return pthread_create(t, NULL, fn, arg);
}

static void count_start(void *user, unsigned i) {
  atomic_fetch_add((atomic_int *)user, (int)i); /* 1 + 2 + 3 */
  atomic_fetch_add(&started, 1);
}

/* every thread in, the caller waiting for them (a second at most): a
 * worker coming late finds the job over and skips it */
static void count_job(void *arg, unsigned i) {
  atomic_fetch_add((atomic_int *)arg, (int)i + 1);
  for (int k = 0;
       i == 0 && atomic_load((atomic_int *)arg) != 1 + 2 + 3 + 4 && k < 1000000;
       k++) {
    daw_pool_pause();
  }
}

static void test_live_pool(void) {
  atomic_int workers = 0;
  DAW_POOL *pool = daw_pool_new_with(
      4, &(DAW_POOL_OPTS){count_create, count_start, &workers, 10000});
  DAW_TEST_ASSERT(pool && atomic_load(&made) == 3 &&
                      atomic_load(&started) == 3 &&
                      atomic_load(&workers) == 1 + 2 + 3,
                  "three workers made by the hook, each started before "
                  "the pool's handed out");
  atomic_int sum = 0;
  int seen = 0;
  for (int rep = 0; pool && rep < 50; rep++) {
    daw_pool_wake(pool);
    atomic_store(&sum, 0);
    const unsigned n = daw_pool_run(pool, count_job, &sum);
    if (n != 4 || atomic_load(&sum) != 1 + 2 + 3 + 4) {
      break;
    }
    daw_pool_rest(pool);
    if (rep % 10 == 0) {
      sleep_ms(1); /* asleep in between: woken again */
    }
    seen = rep + 1;
  }
  DAW_TEST_ASSERT(seen == 50, "50 jobs woken and rested, all four in each (%d)",
                  seen);
  daw_pool_free(pool);
  daw_pool_wake(NULL);
  daw_pool_rest(NULL);
}

static void test_guard_works(void) {
  int before = atomic_load(&daw_rt_violations);
  void *volatile x; /* else gcc drops the pair */
  daw_rt_guarded = 1;
  x = malloc(16);
  free(x);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before + 2,
                  "the guard counts a malloc and a free");
  atomic_store(&daw_rt_violations, before);
}

static DAW_ENGINE_STATE state(DAW_ENGINE *e) {
  DAW_ENGINE_STATE st;
  memset(&st, 0, sizeof(st));
  daw_engine_state(e, &st);
  return st;
}

static float block_peak(const float *b, size_t frames) {
  float m = 0;
  for (size_t i = 0; i < frames * 2; i++) {
    m = fabsf(b[i]) > m ? fabsf(b[i]) : m;
  }
  return m;
}

static void test_transport(void) {
  DAW_DEVICE *delay;
  DAW_PROJECT *p = delay_project(&delay);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float buf[BEAT * 2];
  DAW_TEST_ASSERT(daw_engine_state(e, &(DAW_ENGINE_STATE){0}) == 0,
                  "no state before the first cycle");
  daw_engine_install(e, p, err, sizeof(err));
  process(e, buf, 512);
  DAW_ENGINE_STATE st = state(e);
  DAW_TEST_ASSERT(st.generation == 1 && !st.playing && st.frame == 0 &&
                      st.song_end == 16 * BEAT && block_peak(buf, 512) == 0,
                  "installed, stopped: silence, the playhead at 0");

  daw_engine_play(e);
  process(e, buf, BEAT);
  st = state(e);
  DAW_METER m = daw_engine_meter(e, 1), master = daw_engine_meter(e, 0);
  DAW_TEST_ASSERT(st.playing && st.frame == BEAT &&
                      block_peak(buf, BEAT) > 0.1f,
                  "playing: a beat in, the note heard");
  DAW_TEST_ASSERT(m.peak[0] > 0.1f && m.rms[0] > 0.0f &&
                      master.peak[0] == m.peak[0] &&
                      daw_engine_meter(e, 2).peak[0] == 0.0f,
                  "the track's meter and the master's move (peak %.3f, rms "
                  "%.3f), no track 2",
                  (double)m.peak[0], (double)m.rms[0]);

  daw_engine_locate(e, 4 * DAW_PPQN);
  process(e, buf, 100);
  DAW_TEST_ASSERT(state(e).frame == 4 * BEAT + 100, "located to beat 5");

  /* a loop over beats 1-2: 3 beats in, the playhead is a beat in again */
  daw_engine_locate(e, 0);
  daw_engine_loop(e, 1, 0, 2 * DAW_PPQN);
  for (int i = 0; i < 3; i++) {
    process(e, buf, BEAT);
  }
  st = state(e);
  DAW_TEST_ASSERT(st.looping && st.frame == BEAT,
                  "looping two beats: after three, a beat in (%lld)",
                  (long long)st.frame);
  daw_engine_loop(e, 0, 0, 0);

  /* the note sounding while stopped: the delay's tail rings on (an
   * effect isn't stopped), the voice is let go */
  daw_engine_locate(e, 0);
  process(e, buf, 2000);
  daw_engine_stop(e);
  process(e, buf, 64);
  DAW_TEST_ASSERT(!state(e).playing && state(e).frame == 2000,
                  "stopped where it was");

  /* a note played live, stopped: heard; on a track that isn't there:
   * nothing */
  daw_engine_install(e, p, err, sizeof(err)); /* quiet the tail first */
  for (int i = 0; i < 20; i++) {
    process(e, buf, BEAT);
  }
  daw_engine_note(e, 999999, (DAW_NOTE_EVENT){1, 60, 1.0f, 0});
  process(e, buf, 1024);
  float none = block_peak(buf, 1024);
  daw_engine_note(e, p->tracks[0]->id, (DAW_NOTE_EVENT){1, 60, 1.0f, 0});
  process(e, buf, 1024);
  DAW_TEST_ASSERT(none < 1e-4f && block_peak(buf, 1024) > 0.1f,
                  "a live note on the track's id sounds, an unknown id not "
                  "(%g)",
                  (double)none);
  daw_engine_free(e);
  daw_project_free(p);
}

/* an edit while a note sounds: the delay's tail survives a parameter
 * change, the new value lands at the switch */
/* a note held across the playhead starts there, at a locate and at play;
 * the marks read the same from any event */
static void test_chase(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "t", DAW_TRACK_MIDI, -1) : NULL;
  if (!t || !daw_chain_add(&t->chain, "daw.synth")) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(p);
    return;
  }
  p->length = 16 * DAW_PPQN;
  DAW_CLIP *c = daw_clip_add(t, 0, 16 * DAW_PPQN);
  daw_clip_note(c, 0, 8 * DAW_PPQN, 60, 1.0f);
  for (int i = 0; i < 300; i++) { /* past a mark */
    daw_clip_note(c, (int64_t)i * DAW_PPQN / 32, DAW_PPQN / 64, 90, 1.0f);
  }
  char err[256];
  DAW_SCORE *sc = daw_score_build(p, err, sizeof err);
  DAW_NOTE_EVENT ev[DAW_SCORE_CHASE];
  uint32_t tr[DAW_SCORE_CHASE];
  if (!sc) {
    DAW_TEST_ASSERT(0, "%s", err);
    daw_project_free(p);
    return;
  }
  const int64_t at = daw_tempo_map_frame(&sc->tempo, 7 * DAW_PPQN);
  DAW_TEST_ASSERT(daw_score_held(sc, at, ev, tr) == 1 && ev[0].pitch == 60 &&
                      ev[0].on == 1 && tr[0] == 0 && ev[0].id == 1,
                  "the long note (the first, id 1), the short ones over");
  /* m1: every note numbered from 1, its off with its on's id */
  int paired = sc->n_events == 2 * 301;
  uint32_t ons = 0;
  for (size_t i = 0; paired && i < sc->n_events; i++) {
    const DAW_EVENT *o = &sc->events[i];
    paired = !o->ctl && o->ev.id >= 1 && o->ev.id <= 301;
    ons += o->ev.on == 1;
    int found = o->ev.on == 1;
    for (size_t j = 0; paired && !found && j < i; j++) {
      found = sc->events[j].ev.on == 1 && sc->events[j].ev.id == o->ev.id &&
              sc->events[j].ev.pitch == o->ev.pitch;
    }
    paired = paired && found;
  }
  DAW_TEST_ASSERT(paired && ons == 301,
                  "301 notes numbered 1-301, each off after its on's id");
  DAW_TEST_ASSERT(
      daw_score_held(sc, daw_tempo_map_frame(&sc->tempo, 8 * DAW_PPQN), ev,
                     tr) == 0 &&
          daw_score_held(sc, daw_tempo_map_frame(&sc->tempo, 9 * DAW_PPQN), ev,
                         tr) == 0,
      "at its end and past it: none");
  daw_score_free(sc);
  DAW_ENGINE *e = new_engine(RATE);
  char why[256];
  static float buf[2 * 4096];
  DAW_TEST_ASSERT(e && daw_engine_install(e, p, why, sizeof why), "installed");
  daw_engine_play(e);
  process(e, buf, 256);
  daw_engine_locate(e, 7 * DAW_PPQN);
  process(e, buf, 256);
  process(e, buf, 4096);
  DAW_TEST_ASSERT(block_peak(buf, 4096) > 0.01f, "located into it: heard");
  daw_engine_stop(e);
  process(e, buf, 4096);
  process(e, buf, 4096);
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_edit_while_playing(void) {
  DAW_DEVICE *delay;
  DAW_PROJECT *p = delay_project(&delay);
  daw_device_set(delay, "mix", 1.0f);
  daw_device_set(delay, "feedback", 0.9f);
  daw_device_set(delay, "time", 50.0f);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float buf[BEAT * 2];
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_play(e);
  process(e, buf, BEAT); /* the note is over at 6000 */
  daw_device_set(delay, "time", 60.0f);
  daw_engine_install(e, p, err, sizeof(err));
  process(e, buf, 4800);
  DAW_TEST_ASSERT(state(e).generation == 2 && block_peak(buf, 4800) > 0.05f,
                  "after an edit the delay still repeats the old note "
                  "(%.3f)",
                  (double)block_peak(buf, 4800));
  /* a muted song and an unmuted one keep the instance (d9a) */
  p->tracks[0]->chain.mixer.mute = 1;
  daw_engine_install(e, p, err, sizeof(err));
  p->tracks[0]->chain.mixer.mute = 0;
  daw_engine_install(e, p, err, sizeof(err));
  process(e, buf, 4800);
  DAW_TEST_ASSERT(state(e).generation == 4 && block_peak(buf, 4800) > 0.05f,
                  "muted and unmuted by new songs: the delay still repeats");
  daw_engine_free(e);
  daw_project_free(p);
}

/* d9a: mute and solo while it plays -- no new song; a glide to silence,
 * not a step; the delay's tail ringing on underneath, heard again */
#define GLIDE (RATE / 50) /* plan.c's GLIDE_MS */
/* ahead: the song split (a2), the tracks ahead muted and soloed from
 * the live plan around them */
static void test_live_mute(int ahead) {
  DAW_DEVICE *delay;
  DAW_PROJECT *p = delay_project(&delay);
  daw_device_set(delay, "mix", 1.0f);
  daw_device_set(delay, "feedback", 0.9f);
  daw_device_set(delay, "time", 50.0f);
  DAW_TRACK *b = daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  daw_chain_add(&b->chain, "utrk.voice");
  b->chain.mixer.volume = 0.0f; /* in the tree, never heard */
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float buf[BEAT * 2];
  daw_engine_set_ahead(e, ahead, 0);
  daw_engine_install(e, p, err, sizeof(err));
  const DAW_PLAN *with = daw_plan_with(daw_engine_plan(e));
  DAW_TEST_ASSERT(!ahead || (with && daw_plan_slots(with) == 2),
                  "split: both tracks ahead");
  daw_engine_play(e);
  process(e, buf, BEAT); /* the note's over, its repeats go on */
  const uint32_t gen = state(e).generation;
  const uint32_t id = p->tracks[0]->id;
  daw_engine_track(e, id, 1, 0);
  process(e, buf, 4800);
  DAW_TEST_ASSERT(block_peak(buf, 32) > 0.05f &&
                      block_peak(buf + GLIDE * 2, 4800 - GLIDE) == 0.0f,
                  "muted live: it glides out (%.3f in the first frames), "
                  "then silence",
                  (double)block_peak(buf, 32));
  daw_engine_track(e, id, 0, 0);
  process(e, buf, 4800);
  DAW_TEST_ASSERT(block_peak(buf, 4) < 0.05f &&
                      block_peak(buf + GLIDE * 2, 4800 - GLIDE) > 0.05f,
                  "unmuted: it glides in, the tail rang on meanwhile");
  daw_engine_track(e, b->id, 0, 1);
  process(e, buf, 4800);
  DAW_TEST_ASSERT(block_peak(buf + GLIDE * 2, 4800 - GLIDE) == 0.0f,
                  "another track soloed: this one out");
  daw_engine_track(e, b->id, 0, 0);
  process(e, buf, 4800);
  DAW_TEST_ASSERT(block_peak(buf + GLIDE * 2, 4800 - GLIDE) > 0.05f &&
                      state(e).generation == gen,
                  "unsoloed: back; no new song all along");
  daw_engine_free(e);
  daw_project_free(p);
}

/* d9b: a song with a late track played live -- what comes out is the
 * render's (which drops the latency's first frames) LATE_N frames
 * later, bit for bit, the song built again every few cycles (the delay
 * lines kept, nothing lost); the playhead shown is what's heard; the
 * metronome's click with the music */
static void test_live_latency(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 2 * DAW_PPQN;
  for (int i = 0; i < 2; i++) {
    DAW_TRACK *t = daw_track_add(p, i ? "late" : "a", DAW_TRACK_MIDI, -1);
    daw_chain_add(&t->chain, "utrk.voice");
    if (i) {
      late(&t->chain);
    }
    t->chain.mixer.volume = 0.5f;
    DAW_CLIP *c = daw_clip_add(t, 0, p->length);
    daw_clip_note(c, 0, DAW_PPQN / 2, 69, 1.0f);
  }
  enum { TOTAL = 12000 };
  static float want[TOTAL * 2], got[(TOTAL + LATE_N) * 2];
  DAW_RENDER r;
  char err[128];
  daw_render_open(&r, p, 0, err, sizeof err);
  daw_render_next(&r, want, TOTAL);
  daw_render_close(&r);
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  const int before = atomic_load(&daw_rt_violations);
  int shown = 1, cycle = 0;
  for (size_t done = 0; done < TOTAL + LATE_N; cycle++) {
    const uint32_t k =
        TOTAL + LATE_N - done < 256 ? (uint32_t)(TOTAL + LATE_N - done) : 256;
    if (cycle % 3 == 2) {
      daw_engine_install(e, p, err, sizeof err);
    }
    process(e, got + done * 2, k);
    done += k;
    const int64_t heard = (int64_t)done - LATE_N;
    shown &=
        state(e).frame == (heard < 0 ? 0 : heard) && state(e).latency == LATE_N;
  }
  DAW_TEST_ASSERT(block_peak(want, TOTAL) > 0.1f &&
                      !memcmp(got + LATE_N * 2, want, sizeof want) &&
                      block_peak(got, LATE_N) == 0.0f,
                  "played live: the render's frames LATE_N later, bit for "
                  "bit, built again every third cycle");
  DAW_TEST_ASSERT(shown, "the playhead: what's heard (LATE_N back), never "
                         "before the start");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the delays allocated and locked nothing");
  daw_engine_free(e);
  /* the metronome alone: its first click at LATE_N, with the music */
  for (size_t i = 0; i < p->n_tracks; i++) {
    p->tracks[i]->chain.mixer.mute = 1;
  }
  e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_metronome(e, 1);
  daw_engine_play(e);
  process(e, got, 1024);
  size_t first = 0;
  while (first < 1024 && got[2 * first] == 0.0f) {
    first++;
  }
  /* a sine from phase 0: its first frame is 0 */
  DAW_TEST_ASSERT(first == LATE_N + 1, "the first click at frame %zu - 1",
                  first);
  daw_engine_free(e);
  daw_project_free(p);
}

/* d9c: a lookahead switched while it plays (daw_engine_param): the
 * plan says its latency moved; the song built again, as the screen does
 * then, plays that much later, and nothing moved any more */
static void test_latency_moved(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 2 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  DAW_DEVICE *d = later(&t->chain);
  daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  char err[128];
  static float buf[1024 * 2];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  process(e, buf, 256);
  const int still = !daw_plan_latency_moved(daw_engine_plan(e));
  const int before = atomic_load(&daw_rt_violations);
  daw_engine_param(e, d->id, 0, 1.0f);
  d->params[0] = 1.0f;
  process(e, buf, 256);
  const int moved =
      daw_plan_latency_moved(daw_engine_plan(e)) &&
      daw_plan_device_latency(daw_engine_plan(e), d->id) == LATE_N &&
      state(e).latency == 0;
  daw_engine_install(e, p, err, sizeof err);
  process(e, buf, 256);
  DAW_TEST_ASSERT(still && moved && state(e).latency == LATE_N &&
                      !daw_plan_latency_moved(daw_engine_plan(e)) &&
                      daw_plan_track_latency(daw_engine_plan(e), t->id) ==
                          LATE_N &&
                      atomic_load(&daw_rt_violations) == before,
                  "switched live: seen, built again LATE_N late (the "
                  "track's figure too), settled");
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_metronome(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 64 * DAW_PPQN;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float buf[BEAT * 9 * 2];
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_metronome(e, 1);
  daw_engine_play(e);
  process(e, buf, 300); /* clicks needn't line up with cycles */
  process(e, buf + 600, BEAT * 9 - 300);
  int onsets = 0, ok = 1;
  for (int b = 0; b < 9; b++) {
    const float *c = buf + (size_t)b * BEAT * 2;
    ok &= c[0] == 0.0f && fabsf(c[2]) > 0.0f; /* a sine from phase 0 */
    ok &= b == 0 || c[-2] == 0.0f;            /* the one before died out */
    onsets++;
  }
  /* zero crossings in the first 10 ms: 1500 Hz on a bar, 1000 Hz else */
  int cross[2] = {0, 0};
  for (int b = 0; b < 2; b++) {
    const float *c = buf + (size_t)b * BEAT * 2;
    for (int i = 2; i < 480; i++) {
      cross[b] += (c[2 * i] < 0) != (c[2 * i - 2] < 0);
    }
  }
  DAW_TEST_ASSERT(ok && onsets == 9,
                  "a click on every beat's frame, silence between");
  DAW_TEST_ASSERT(cross[0] >= 29 && cross[0] <= 31 && cross[1] >= 19 &&
                      cross[1] <= 21,
                  "the bar's click is 1500 Hz, a beat's 1000 Hz (%d, %d "
                  "crossings)",
                  cross[0], cross[1]);

  /* 3/4 at 60 BPM from bar 3: the clicks follow the map */
  daw_tempo_map_set(&p->tempo, 8 * DAW_PPQN, daw_tempo_bpm(60000, RATE), 3);
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_locate(e, 8 * DAW_PPQN);
  process(e, buf, RATE * 4);
  int at[4];
  for (int b = 0; b < 4; b++) {
    at[b] = buf[(size_t)b * RATE * 2] == 0.0f &&
            fabsf(buf[(size_t)b * RATE * 2 + 2]) > 0.0f;
  }
  DAW_TEST_ASSERT(at[0] && at[1] && at[2] && at[3],
                  "after the tempo change, a click every second");
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_tempo_swap_keeps_beat(void) {
  DAW_DEVICE *delay;
  DAW_PROJECT *p = delay_project(&delay);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float buf[BEAT * 2];
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_play(e);
  process(e, buf, BEAT);
  process(e, buf, BEAT); /* beat 3 */
  daw_tempo_map_set(&p->tempo, 0, daw_tempo_bpm(60000, RATE), 4);
  daw_engine_install(e, p, err, sizeof(err));
  process(e, buf, 10);
  DAW_TEST_ASSERT(state(e).frame == 2 * RATE + 10 &&
                      state(e).song_end == 16 * RATE,
                  "half the tempo: beat 3 is now at 2 s, the song 16 s");
  daw_engine_free(e);
  daw_project_free(p);
}

/* the two sides on their own threads: the null driver calls the engine
 * while this thread installs edits and moves the transport */
typedef struct {
  DAW_ENGINE *e;
  atomic_int calls;
} RT;

static void rt_process(void *user, float *out, uint32_t frames,
                       const DAW_DRIVER_CYCLE *c) {
  RT *rt = user;
  daw_rt_guarded = 1;
  daw_engine_report(rt->e, c->load, c->xruns);
  daw_engine_process(rt->e, out, frames);
  daw_rt_guarded = 0;
  atomic_fetch_add(&rt->calls, 1);
}

static void sleep_ms(int ms) {
  struct timespec ts = {0, ms * 1000000L};
  nanosleep(&ts, NULL);
}

/* a4: a song installed split mid-play, then whole again -- every track
 * moving between the two plans with its instances, players, delays (on
 * the realtime thread, W = 0: the same bits as never moved); installed
 * again whole at the same cycles, the same too */
static void play_moving(DAW_PROJECT *p, float *out, size_t cycles, int move) {
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  for (size_t k = 0; k < cycles; k++) {
    if (k == cycles / 3 || k == 2 * cycles / 3) {
      daw_engine_set_ahead(e, move && k == cycles / 3, 0);
      daw_engine_install(e, p, err, sizeof err);
    }
    process(e, out + k * 256 * 2, 256);
    if (move && k == cycles / 3) {
      const DAW_PLAN *with = daw_plan_with(daw_engine_plan(e));
      DAW_TEST_ASSERT(with && daw_plan_slots(with) > 0 &&
                          daw_plan_kept(daw_engine_plan(e)) +
                                  daw_plan_kept(with) ==
                              daw_plan_instances(daw_engine_plan(e)),
                      "split mid-play: every instance kept, across the two "
                      "plans");
    }
  }
  daw_engine_free(e);
}

static void test_moves(void) {
  DAW_PROJECT *p = load("fixture");
  enum { CYCLES = 300 };
  static float x[CYCLES * 256 * 2], y[CYCLES * 256 * 2], z[CYCLES * 256 * 2];
  play_moving(p, x, CYCLES, 0);
  play_moving(p, y, CYCLES, 1);
  memset(z, 0, sizeof z);
  play_moving(p, z, CYCLES, 0);
  DAW_TEST_ASSERT(block_peak(x, CYCLES * 256) > 0.0f &&
                      !memcmp(x, y, sizeof x) && !memcmp(x, z, sizeof x),
                  "whole, split mid-play, whole again: the same bits as "
                  "installed whole all along");
  daw_project_free(p);
}

/* a4: a track played on the keyboard while it's ahead, a window ahead
 * on a thread: its note a window late, the UI asked (ahead_wants); kept
 * live and installed again, it's live a window later -- its next note
 * at once */
static void test_handover(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  daw_chain_add(&a->chain, "utrk.voice");
  DAW_TRACK *b = daw_track_add(p, "b", DAW_TRACK_MIDI, -1);
  daw_chain_add(&b->chain, "utrk.voice");
  p->length = 64 * BEAT;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_set_ahead(e, 1, DAW_ENGINE_AHEAD_MS);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_midi_track(e, a->id); /* selected: still ahead */
  static float buf[256 * 2];
  const uint32_t w = daw_engine_window(e);
  int heard_at = -1, gone = -1;
  for (int k = 0; k < 400; k++) {
    wait_ready(e);
    if (k == 20) {
      const DAW_MIDI_EVENT on = {0, DAW_MIDI_NOTE_ON, 0, 60, 1.0f, 0, 0, NULL};
      daw_engine_midi(e, &on, 1);
    }
    process(e, buf, 256);
    const DAW_ENGINE_STATE st = state(e);
    if (k >= 20 && heard_at < 0 && block_peak(buf, 256) > 0.0f) {
      heard_at = k;
    }
    if (k == 21) {
      DAW_TEST_ASSERT(st.ahead_wants == a->id, "played while ahead: asked for");
      daw_engine_keep_live(e, a->id);
      daw_engine_install(e, p, err, sizeof err);
    }
    if (k > 21 && gone < 0 && st.ahead_wants == 0) {
      gone = k;
    }
  }
  const DAW_PLAN *with = daw_plan_with(daw_engine_plan(e));
  DAW_TEST_ASSERT(heard_at >= 20 + (int)(w / 256) - 1 &&
                      heard_at <= 20 + (int)(w / 256) + 2,
                  "its note heard a window late (cycle %d, the window %u "
                  "frames)",
                  heard_at, w);
  DAW_TEST_ASSERT(gone > 21 && with && !daw_plan_ahead_has(with, a->id) &&
                      daw_plan_ahead_has(with, b->id),
                  "kept live and installed again: live a window later "
                  "(cycle %d), the other track still ahead",
                  gone);
  /* live now: a note on the other pitch heard in its own cycle */
  const DAW_MIDI_EVENT off = {0, DAW_MIDI_NOTE_OFF, 0, 60, 0.0f, 0, 0, NULL};
  daw_engine_midi(e, &off, 1);
  for (int k = 0; k < 41; k++) {
    wait_ready(e);
    if (k == 40) {
      const DAW_MIDI_EVENT on = {0, DAW_MIDI_NOTE_ON, 0, 64, 1.0f, 0, 0, NULL};
      daw_engine_midi(e, &on, 1);
    }
    process(e, buf, 256);
  }
  DAW_TEST_ASSERT(block_peak(buf, 256) > 0.0f, "live: its next note at once");
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_threads(void) {
  DAW_PROJECT *p = load("fixture");
  if (!p) {
    DAW_TEST_ASSERT(0, "fixture loads");
    return;
  }
  char err[128];
  RT rt = {daw_engine_new(RATE), 0};
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", RATE, 128, rt_process, &rt, 0};
  int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER *d = daw_driver_open("null", &cfg, err, sizeof(err));
  DAW_TEST_ASSERT(d != NULL, "the null driver opens (%s)", d ? "" : err);
  if (!d) {
    return;
  }
  /* the songs on the driver's pool (p3): null's workers, none realtime */
  unsigned realtime = 9;
  DAW_POOL *pool = daw_driver_pool(d, 4, &realtime);
  DAW_TEST_ASSERT(pool && daw_pool_threads(pool) == 4 && realtime == 0,
                  "the null driver's pool: four threads, none realtime");
  daw_engine_set_pool(rt.e, pool);
  daw_driver_active(d, 1);
  daw_engine_play(rt.e);
  daw_engine_metronome(rt.e, 1);
  int installed = 0;
  for (int i = 0; i < 60; i++) {
    DAW_DEVICE *voice = p->tracks[i % p->n_tracks]->chain.devices[0];
    voice->params[0] = (float)(i % 4);
    p->tracks[1]->chain.mixer.mute = i % 5 == 0;
    installed += daw_engine_install(rt.e, p, err, sizeof(err));
    if (i % 10 == 0) {
      daw_engine_locate(rt.e, i * DAW_PPQN);
    }
    sleep_ms(2);
  }
  DAW_ENGINE_STATE st;
  for (int i = 0; i < 200; i++) {
    sleep_ms(5);
    daw_engine_collect(rt.e);
    if (daw_engine_state(rt.e, &st) && st.generation == (uint32_t)installed) {
      break;
    }
  }
  DAW_DRIVER_INFO info;
  daw_driver_info(d, &info);
  daw_driver_close(d);
  DAW_TEST_ASSERT(installed == 60 && st.generation == 60 && st.playing,
                  "60 edits installed while playing, the last one playing");
  DAW_TEST_ASSERT(info.quantum == 128 && info.cycles > 20 &&
                      atomic_load(&rt.calls) > 20,
                  "the null driver ran its cycles at the quantum asked "
                  "(%llu)",
                  (unsigned long long)info.cycles);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked on its thread");
  daw_engine_free(rt.e);
  daw_pool_free(pool);
  daw_project_free(p);
}

static DAW_PREVIEW *preview_of(uint32_t n, float level) {
  DAW_PREVIEW *pv = malloc(sizeof(*pv));
  pv->frames = malloc(n * sizeof(float));
  for (uint32_t i = 0; i < n; i++) {
    pv->frames[i] = level;
  }
  pv->frame_count = n;
  pv->rate = RATE;
  pv->channels = 1;
  return pv;
}

/* the browser's preview: beside the song (none here), handed back and
 * freed once played, a new one replacing it, nothing allocated on the
 * realtime side */
static void test_preview(void) {
  DAW_ENGINE *e = daw_engine_new(RATE);
  static float out[2 * 4096];
  DAW_TEST_ASSERT(daw_engine_preview(e, preview_of(3000, 0.5f)),
                  "a preview sent");
  daw_rt_guarded = 1;
  daw_engine_process(e, out, 1024);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(fabsf(out[2 * 100] - 0.5f * 0.7f) < 1e-6f &&
                      out[2 * 100 + 1] == out[2 * 100],
                  "it plays at its level (times the preview's 0.7), both "
                  "sides");
  daw_rt_guarded = 1;
  daw_engine_process(e, out, 4096);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(out[2 * 4000] == 0.0f, "then it's done: silence");
  daw_engine_preview(e, preview_of(RATE, 0.25f));
  daw_rt_guarded = 1;
  daw_engine_process(e, out, 512);
  daw_rt_guarded = 0;
  daw_engine_preview(e, preview_of(RATE, 0.1f)); /* replaces the 0.25 */
  daw_rt_guarded = 1;
  daw_engine_process(e, out, 512);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(fabsf(out[2 * 10] - 0.1f * 0.7f) < 1e-6f,
                  "a new one replaces the one playing");
  daw_engine_preview(e, NULL);
  daw_rt_guarded = 1;
  daw_engine_process(e, out, 512);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(out[2 * 10] == 0.0f, "NULL stops it");
  daw_engine_free(e); /* the handed-back ones freed (ASan's leak check) */
  DAW_TEST_ASSERT(daw_rt_violations == 0, "the realtime side allocated "
                                          "nothing for it");
}

/* --- inputs (d4a) ----------------------------------------------------------
 */

/* frames of out where left == l[i] and right == r[i] (r NULL: l on both) */
static int heard(const float *out, const float *l, const float *r,
                 uint32_t frames) {
  for (uint32_t i = 0; i < frames; i++) {
    if (out[2 * i] != l[i] || out[2 * i + 1] != (r ? r[i] : l[i])) {
      return 0;
    }
  }
  return 1;
}

static void test_inputs(void) {
  enum { N = 4096 };
  static float l[N], r[N], out[N * 2];
  for (int i = 0; i < N; i++) {
    l[i] = 0.25f * (float)i / N; /* ramps: a frame out of place shows */
    r[i] = 0.5f * (float)i / N;
  }
  const float *in[DAW_ENGINE_INPUTS] = {NULL, l, r};
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 64 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "Vox", DAW_TRACK_AUDIO, -1);
  t->input.source = strdup("mic");
  t->slot[0] = 1;
  t->slot[1] = 2;
  t->arm = 1;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);

  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  process(e, out, N);
  DAW_METER m = daw_engine_input_meter(e, 0);
  DAW_TEST_ASSERT(heard(out, l, r, N),
                  "armed on Auto, stopped: the input heard, left and right");
  DAW_TEST_ASSERT(m.peak[0] > 0.24f && m.peak[1] > 0.49f &&
                      daw_engine_meter(e, 1).peak[1] > 0.49f,
                  "its input meter (%.3f %.3f) and the track's move",
                  (double)m.peak[0], (double)m.peak[1]);
  process(e, out, N);
  DAW_TEST_ASSERT(block_peak(out, N) == 0.0f,
                  "a cycle without daw_engine_input: silent");

  daw_engine_play(e);
  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  process(e, out, N);
  DAW_TEST_ASSERT(block_peak(out, N) == 0.0f &&
                      daw_engine_input_meter(e, 0).peak[1] > 0.49f,
                  "Auto while playing back (not recording): the clips, not "
                  "the input -- still metered");

  t->monitor = DAW_MONITOR_IN;
  t->arm = 0;
  daw_engine_install(e, p, err, sizeof err);
  process(e, out, 64);
  /* live MIDI cuts the cycle into blocks (no MIDI track: nothing plays) */
  const DAW_MIDI_EVENT cuts[3] = {{.kind = DAW_MIDI_NOTE_ON, .offset = 100},
                                  {.kind = DAW_MIDI_NOTE_ON, .offset = 1001},
                                  {.kind = DAW_MIDI_NOTE_ON, .offset = 3333}};
  daw_engine_midi(e, cuts, 3);
  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  process(e, out, N);
  DAW_TEST_ASSERT(heard(out, l, r, N),
                  "In, not armed, playing: heard, every frame in its place");

  t->monitor = DAW_MONITOR_OFF;
  t->arm = 1;
  daw_engine_stop(e);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  process(e, out, N);
  DAW_TEST_ASSERT(block_peak(out, N) == 0.0f &&
                      daw_engine_input_meter(e, 0).peak[0] > 0.24f,
                  "Off, armed: never heard, its meter still moves");

  t->monitor = DAW_MONITOR_AUTO;
  t->slot[1] = -1;
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  process(e, out, N);
  DAW_TEST_ASSERT(heard(out, l, NULL, N), "a mono input: on both sides");

  free(t->input.source);
  t->input.source = NULL;
  daw_engine_install(e, p, err, sizeof err);
  for (int i = 0; i < 40; i++) {
    daw_engine_input(e, in, DAW_ENGINE_INPUTS);
    process(e, out, N);
  }
  DAW_TEST_ASSERT(block_peak(out, N) == 0.0f &&
                      daw_engine_input_meter(e, 0).peak[0] < 1e-2f,
                  "no input: nothing heard, its meter fallen (%g)",
                  (double)daw_engine_input_meter(e, 0).peak[0]);
  daw_engine_free(e);
  daw_project_free(p);
}

/* a device with process in two, as a bridged plugin's: what pool_state's
 * async arrays are for (it answers at once) */
static int async_start(void *st, const DAW_PROCESS *p) {
  (void)st, (void)p;
  return 0;
}
static int async_ready(const void *st) {
  (void)st;
  return 1;
}
static void async_finish(void *st, const DAW_PROCESS *p) { (void)st, (void)p; }

/* a song with an instrument, an effect and a device in two, on two tracks */
static DAW_PROJECT *oom_song(const DAW_DEVICE_TYPE *async) {
  DAW_PROJECT *p = daw_project_new(RATE);
  for (int k = 0; k < 2; k++) {
    DAW_TRACK *t = daw_track_add(p, k ? "b" : "a", DAW_TRACK_MIDI, -1);
    daw_chain_add(&t->chain, "daw.synth");
    daw_chain_add(&t->chain, "udsp.clip");
    if (k) {
      daw_chain_add(&t->chain, "udsp.clip")->type = async;
    }
    DAW_CLIP *c = daw_clip_add(t, 0, 16 * DAW_PPQN);
    daw_clip_note(c, 0, 16 * DAW_PPQN, (uint8_t)(48 + 12 * k), 100);
  }
  p->length = 16 * DAW_PPQN;
  return p;
}

/* each allocation of a second install fails in turn: the song playing goes
 * on, every sample as if the install had worked -- under SAN=1, a use after
 * free of what the failed plans took from it */
static void test_install_oom(int ahead, int threads) {
  DAW_DEVICE_TYPE async = *daw_device_type("udsp.clip");
  async.id = "test.async";
  async.start = async_start;
  async.ready = async_ready;
  async.finish = async_finish;
  DAW_PROJECT *p = oom_song(&async);
  char err[128];
  enum { B = 256, BEFORE = 8, AFTER = 16 };
  static float want[B * 2 * AFTER], got[B * 2 * AFTER], buf[B * 2];
  DAW_POOL *pool = threads > 1
                       ? daw_pool_new_with((unsigned)threads,
                                           &(DAW_POOL_OPTS){.spin_ns = 50000})
                       : NULL;
  long fired = 0, refused = 0, wrong = 0, n;
  for (n = 0; n < 20000; n++) {
    DAW_ENGINE *e = daw_engine_new(RATE);
    daw_engine_set_pool(e, pool);
    daw_engine_set_ahead(e, ahead, 0);
    if (!daw_engine_install(e, p, err, sizeof err)) {
      printf("  install: %s\n", err);
      wrong++;
      daw_engine_free(e);
      break;
    }
    daw_engine_play(e);
    for (int k = 0; k < BEFORE; k++) {
      process(e, buf, B);
    }
    daw_rt_fail_in = n;
    const int ok = daw_engine_install(e, p, err, sizeof err);
    const int hit = n > 0 && daw_rt_fail_in == 0;
    daw_rt_fail_in = 0;
    fired += hit;
    refused += !ok;
    wrong += !hit && !ok;
    for (int k = 0; k < AFTER; k++) {
      process(e, buf, B);
      memcpy((n ? got : want) + k * B * 2, buf, sizeof buf);
    }
    wrong += n && memcmp(want, got, sizeof want) != 0;
    daw_engine_free(e);
    if (n && !hit) {
      break;
    }
  }
  DAW_TEST_ASSERT(fired > 20 && refused > 0 && !wrong,
                  "ahead %d, %d threads: %ld allocations of an install failed "
                  "in turn, %ld refused it, the song played on every time "
                  "(%ld wrong)",
                  ahead, threads, fired, refused, wrong);
  daw_pool_free(pool);
  daw_project_free(p);
}

/* a tempo no beat can be counted at: no count-in, no division by nothing */
static void test_count_in_tempo(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TEMPO fast = {1, UINT64_C(1) << 40};
  DAW_TRACK *t = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  (void)t;
  p->length = 4 * DAW_PPQN;
  daw_tempo_map_fini(&p->tempo);
  daw_tempo_map_init(&p->tempo, fast);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  float buf[256 * 2];
  DAW_TEST_ASSERT(daw_engine_install(e, p, err, sizeof err), "installed");
  process(e, buf, 256);
  daw_engine_play_count(e, 2);
  for (int k = 0; k < 8; k++) {
    process(e, buf, 256);
  }
  daw_engine_free(e);
  daw_project_free(p);
  DAW_TEST_ASSERT(1, "a count-in at a tempo past a frame a beat: none");
}

int main(void) {
  test_install_oom(0, 1);
  test_install_oom(1, 1);
  test_install_oom(0, 4);
  test_install_oom(1, 4);
  test_count_in_tempo();
  test_chase();
  test_guard_works();
  test_ring();
  test_plan_keeps();
  test_golden("fixture");
  test_golden("fixture-hot");
  /* the transport's cases twice: the songs whole, then split (their
   * MIDI-free tracks ahead) */
  for (live_ahead = 0; live_ahead < 2; live_ahead++) {
    test_transport();
    test_edit_while_playing();
    test_live_latency();
    test_latency_moved();
    test_metronome();
    test_tempo_swap_keeps_beat();
    test_inputs();
  }
  live_ahead = 0;
  test_live_mute(0);
  test_live_mute(1);
  test_threads();
  test_live_pool();
  test_preview();
  test_moves();
  test_handover();
  return daw_test_summary();
}
