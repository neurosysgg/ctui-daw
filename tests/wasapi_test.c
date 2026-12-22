#include "daw_test.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/midi.h"
#include "engine/pool.h"
#include "io/driver.h"
#include "rt_guard.h"

/* Windows' drivers (Windows' build alone has this suite): the null one
 * always; WASAPI and WinMM under wine on a Pulse server of the test's own
 * (tools/pulse-private.sh sets DAW_TEST_WASAPI; `make WIN=1 test-wasapi`)
 * -- never the desktop's. The MIDI goes to the kernel sequencer's "Midi
 * Through" alone, which hands it back. */

static void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

/* a cycle's: 0.25 out on the left, 0.5 on the right, and what came in */
typedef struct {
  atomic_int cycles, frames;
  atomic_int in[2]; /* the slots' last sample, thousandths; -1 silent */
  atomic_int send;  /* 1 a CC and a note, 2 a SysEx, 3 and 4 one in two */
  atomic_int ons, pitch, port, cc, gap; /* gap: frames, CC to note */
  atomic_int sx200, sx401, sysex;
  uint64_t at; /* frames before this cycle */
  uint64_t cc_at;
} RIG;

static void sx_make(uint8_t *b, size_t n) {
  b[0] = 0xf0;
  for (size_t i = 1; i + 1 < n; i++) {
    b[i] = (uint8_t)(i & 0x7f);
  }
  b[n - 1] = 0xf7;
}

static int sx_is(const uint8_t *b, size_t n, size_t want) {
  static uint8_t x[1024];
  if (n != want || n > sizeof x) {
    return 0;
  }
  sx_make(x, n);
  return memcmp(b, x, n) == 0;
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  RIG *r = user;
  daw_rt_guarded = 1;
  for (uint32_t i = 0; i < frames; i++) {
    out[2 * i] = 0.25f;
    out[2 * i + 1] = 0.5f;
  }
  for (int k = 0; k < 2; k++) {
    atomic_store(&r->in[k],
                 c->in[k] ? (int)(c->in[k][frames - 1] * 1000.0f + 0.5f) : -1);
  }
  for (uint32_t i = 0; i < c->n_midi; i++) {
    const DAW_MIDI_EVENT *e = &c->midi[i];
    if (e->kind == DAW_MIDI_CC && e->data1 == 74) {
      r->cc_at = r->at + e->offset;
      atomic_store(&r->cc, (int)(e->value * 127.0f + 0.5f));
    } else if (e->kind == DAW_MIDI_NOTE_ON) {
      atomic_store(&r->gap, (int)(r->at + e->offset - r->cc_at));
      atomic_store(&r->pitch, e->data1);
      atomic_store(&r->port, e->port);
      atomic_fetch_add(&r->ons, 1);
    } else if (e->kind == DAW_MIDI_SYSEX) {
      atomic_fetch_add(&r->sx200, sx_is(e->data, e->len, 200));
      atomic_fetch_add(&r->sx401, sx_is(e->data, e->len, 401));
      atomic_fetch_add(&r->sysex, 1);
    }
  }
  static uint8_t a[200], b[401];
  const int send = atomic_load(&r->send);
  if (send && c->midi_out) {
    sx_make(a, sizeof a);
    sx_make(b, sizeof b);
    DAW_DRIVER_MIDI_OUT *m = c->midi_out;
    uint32_t n = 1;
    if (send == 1) {
      m[0] = (DAW_DRIVER_MIDI_OUT){5, 2, 3, {0xb2, 74, 100}, 0, NULL};
      m[1] = (DAW_DRIVER_MIDI_OUT){245, 2, 3, {0x92, 60, 90}, 0, NULL};
      n = 2;
    } else if (send == 2) {
      m[0] = (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 200, a};
    } else {
      m[0] = send == 3 ? (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 253, b}
                       : (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 148, b + 253};
    }
    *c->n_midi_out = n;
    atomic_store(&r->send, send == 3 ? 4 : 0);
  }
  r->at += frames;
  daw_rt_guarded = 0;
  atomic_store(&r->frames, (int)frames);
  atomic_fetch_add(&r->cycles, 1);
}

static int wait_for(const atomic_int *v, int want, int ms) {
  for (int i = 0; i < ms / 10 && atomic_load(v) != want; i++) {
    sleep_ms(10);
  }
  return atomic_load(v) == want;
}

static void test_null(void) {
  static RIG r;
  char err[128];
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 64, on_cycle, &r, 0};
  DAW_DRIVER *d = daw_driver_open("null", &cfg, err, sizeof err);
  DAW_TEST_ASSERT(d && wait_for(&r.frames, 1024, 3000), "null: idle at 1024");
  daw_driver_active(d, 1);
  DAW_TEST_ASSERT(wait_for(&r.frames, 64, 3000), "null: active, at the 64");
  daw_driver_close(d);
  DAW_TEST_ASSERT(!daw_driver_open("pipewire", &cfg, err, sizeof err) &&
                      strstr(err, "wasapi"),
                  "no PipeWire here: %s", err);
}

static void test_audio(uint32_t rate, uint32_t quantum) {
  static const RIG NONE;
  static RIG r;
  r = NONE;
  char err[128] = "";
  const int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", rate, quantum, on_cycle, &r, 0};
  DAW_DRIVER *d = daw_driver_open("wasapi", &cfg, err, sizeof err);
  DAW_TEST_ASSERT(d != NULL, "%u Hz, %u: it opens %s", rate, quantum, err);
  if (!d) {
    return;
  }
  sleep_ms(300);
  DAW_DRIVER_INFO a, b;
  daw_driver_info(d, &a);
  sleep_ms(1000);
  daw_driver_info(d, &b);
  const double ran = (double)(b.cycles - a.cycles) * b.quantum / rate;
  printf("  %s; quantum %u, latency %u, xruns %u, %.3f s ran in a second\n",
         b.state, b.quantum, b.out_latency, b.xruns, ran);
  DAW_TEST_ASSERT(strstr(b.state, "streaming") && b.rate == rate &&
                      b.quantum >= quantum && ran > 0.8 && ran < 1.2,
                  "it streams at the project's rate, its quantum at least "
                  "the one asked for");

  /* what's played, heard in the sink's monitor */
  DAW_DRIVER_SOURCE src[DAW_DRIVER_SOURCES];
  const size_t n = daw_driver_sources(d, src, DAW_DRIVER_SOURCES);
  const DAW_DRIVER_SOURCE *mon = NULL;
  int defaults = 0;
  for (size_t i = 0; i < n; i++) {
    printf("  source: %s, %u channels%s\n", src[i].desc, src[i].channels,
           src[i].is_default ? ", the default" : "");
    mon = strstr(src[i].desc, "onitor") ? &src[i] : mon;
    defaults += src[i].is_default;
  }
  DAW_TEST_ASSERT(mon && mon->channels == 2 && defaults == 1,
                  "the sources listed, one the default (%zu)", n);
  if (mon) {
    DAW_DRIVER_PATCH patch[2] = {{"", 0}, {"", 1}};
    snprintf(patch[0].name, sizeof patch[0].name, "%s", mon->name);
    snprintf(patch[1].name, sizeof patch[1].name, "%s", mon->name);
    DAW_TEST_ASSERT(atomic_load(&r.in[0]) == -1, "nothing patched: silent");
    daw_driver_patch(d, patch, 2);
    DAW_TEST_ASSERT(wait_for(&r.in[0], 250, 5000) &&
                        wait_for(&r.in[1], 500, 1000),
                    "patched: the left on slot 0, the right on 1 -- %d %d",
                    atomic_load(&r.in[0]), atomic_load(&r.in[1]));
    daw_driver_info(d, &b);
    DAW_TEST_ASSERT(b.in_latency[0] > 0 && b.in_latency[2] == 0,
                    "the slots' latency said (%u)", b.in_latency[0]);
    patch[0].channel = 1;
    daw_driver_patch(d, patch, 1);
    DAW_TEST_ASSERT(wait_for(&r.in[0], 500, 3000) &&
                        wait_for(&r.in[1], -1, 3000),
                    "repatched: slot 0 the right, slot 1 silent -- %d %d",
                    atomic_load(&r.in[0]), atomic_load(&r.in[1]));
    DAW_DRIVER_PATCH gone = {"nothing", 0};
    daw_driver_patch(d, &gone, 1);
    DAW_TEST_ASSERT(wait_for(&r.in[0], -1, 3000), "one not there: silent");
  }
  unsigned rt = 9;
  DAW_POOL *pool = daw_driver_pool(d, 3, &rt);
  DAW_TEST_ASSERT(pool && rt <= 2, "a pool of three (%u realtime)", rt);
  daw_driver_close(d);
  daw_pool_free(pool);
  const int ran_to = atomic_load(&r.cycles);
  sleep_ms(50);
  DAW_TEST_ASSERT(atomic_load(&r.cycles) == ran_to, "no cycle once closed");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
}

/* wine takes few exclusive formats: it runs, or says why it can't */
static void test_exclusive(void) {
  static RIG r;
  char err[128] = "";
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &r, 0};
  DAW_DRIVER *d = daw_driver_open("wasapi-exclusive", &cfg, err, sizeof err);
  DAW_DRIVER_INFO info = {0};
  if (d) {
    sleep_ms(500);
    daw_driver_info(d, &info);
    daw_driver_close(d);
  }
  printf("  exclusive: %s (%llu cycles of %u)\n", d ? info.state : err,
         (unsigned long long)info.cycles, info.quantum);
  DAW_TEST_ASSERT(d ? info.cycles > 10 : strstr(err, "WASAPI: ") != NULL,
                  "exclusive runs, or says why not");
}

/* whether the kernel under wine has a Midi Through (Z: is its root) */
static int kernel_through(void) {
  FILE *f = fopen("Z:/proc/asound/seq/clients", "r");
  char line[256];
  int found = 0;
  while (f && fgets(line, sizeof line, f)) {
    found |= strstr(line, "\"Midi Through\"") != NULL;
  }
  if (f) {
    fclose(f);
  }
  return found;
}

static void test_midi(void) {
  static RIG r;
  char err[128] = "";
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &r, 1};
  DAW_DRIVER *d = daw_driver_open("wasapi", &cfg, err, sizeof err);
  DAW_TEST_ASSERT(d != NULL, "it opens with MIDI in %s", err);
  if (!d) {
    return;
  }
  DAW_DRIVER_PORT ports[DAW_DRIVER_PORTS], srcs[DAW_DRIVER_PORTS];
  const size_t np = daw_driver_midi_ports(d, ports, DAW_DRIVER_PORTS);
  const size_t ns = daw_driver_midi_sources(d, srcs, DAW_DRIVER_PORTS);
  const char *to = NULL, *from = NULL;
  for (size_t i = 0; i < np; i++) {
    to = strstr(ports[i].name, "Midi Through") ? ports[i].name : to;
  }
  for (size_t i = 0; i < ns; i++) {
    from = strstr(srcs[i].name, "Midi Through") ? srcs[i].name : from;
  }
  if (!to || !from) {
    DAW_TEST_ASSERT(!kernel_through(), "the kernel's Midi Through listed");
    printf("  (MIDI: skipped -- no Midi Through among %zu outputs, %zu "
           "inputs)\n",
           np, ns);
    daw_driver_close(d);
    return;
  }
  char names[512] = "";
  for (int i = 0; i < 300 && !strstr(names, from); i++) {
    sleep_ms(10);
    daw_driver_midi_inputs(d, names, sizeof names);
  }
  DAW_TEST_ASSERT(strstr(names, from) != NULL, "the inputs opened");
  const char *patch[3] = {NULL, NULL, to};
  daw_driver_midi_patch(d, patch, 3);
  sleep_ms(300);
  atomic_store(&r.send, 1);
  DAW_TEST_ASSERT(wait_for(&r.ons, 1, 3000) && atomic_load(&r.pitch) == 60 &&
                      atomic_load(&r.cc) == 100 && atomic_load(&r.port) == 0,
                  "slot 2's CC and note come back, on slot 0");
  printf("  240 frames apart sent, %d heard\n", atomic_load(&r.gap));
  DAW_TEST_ASSERT(atomic_load(&r.gap) > 120 && atomic_load(&r.gap) < 480,
                  "as far apart as they were sent, near enough (%d of 240)",
                  atomic_load(&r.gap));
  const char *in[3] = {"", "", from};
  daw_driver_midi_in_patch(d, in, 3);
  atomic_store(&r.send, 1);
  DAW_TEST_ASSERT(wait_for(&r.ons, 2, 3000) && atomic_load(&r.port) == 3,
                  "its input named on slot 3: they come in there (%d)",
                  atomic_load(&r.port));
  atomic_store(&r.send, 2);
  DAW_TEST_ASSERT(wait_for(&r.sx200, 1, 3000), "a SysEx whole");
  atomic_store(&r.send, 3);
  DAW_TEST_ASSERT(wait_for(&r.sx401, 1, 3000) && atomic_load(&r.sysex) == 2,
                  "and one in two pieces, as one (%d heard)",
                  atomic_load(&r.sysex));
  daw_driver_midi_patch(d, NULL, 0);
  sleep_ms(100);
  atomic_store(&r.send, 1);
  sleep_ms(300);
  DAW_TEST_ASSERT(atomic_load(&r.ons) == 2, "unpatched: no more of them");
  daw_driver_close(d);
}

int main(void) {
  test_null();
  if (!getenv("DAW_TEST_WASAPI")) {
    printf("  (WASAPI: skipped -- `make WIN=1 test-wasapi` runs it on a "
           "Pulse server of its own)\n");
    return daw_test_summary();
  }
  test_audio(48000, 256);
  test_audio(44100, 1024);
  test_exclusive();
  test_midi();
  return daw_test_summary();
}
