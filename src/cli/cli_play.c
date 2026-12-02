#define _GNU_SOURCE

#include "cli_internal.h"

#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "analysis/analyze.h"
#include "engine/engine.h"
#include "engine/pool.h"
#include "engine/stream.h"
#include "import/pack.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "io/cpu.h"
#include "io/driver.h"
#include "io/latency.h"
#include "io/livehint.h"
#include "io/plugins/plugins.h"
#include "ui/screen/screen.h"

/* the live commands: play from the terminal, the screen, latency */

/* --- play: the engine live, the transport from the keyboard ---------- */

/* play --stats: each cycle's processing time at the quantum asked for,
 * by the microsecond (the realtime thread's; read once it stopped) */
#define STATS_US 20000
static struct {
  uint32_t quantum; /* 0: off */
  uint32_t us[STATS_US + 1];
  uint64_t cycles;
} stats;

static uint64_t ns_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  DAW_ENGINE *e = user;
  daw_engine_report(e, c->load, c->xruns);
  if (frames != stats.quantum) {
    daw_engine_process(e, out, frames);
    return;
  }
  const uint64_t t0 = ns_now();
  daw_engine_process(e, out, frames);
  const uint64_t us = (ns_now() - t0) / 1000;
  stats.us[us < STATS_US ? us : STATS_US]++;
  stats.cycles++;
}

/* the cycle a fraction q of them took at most (us) */
static uint32_t stats_at(double q) {
  const uint64_t want = (uint64_t)ceil(q * (double)stats.cycles);
  uint64_t seen = 0;
  for (uint32_t us = 0; us <= STATS_US; us++) {
    seen += stats.us[us];
    if (seen >= want && seen) {
      return us;
    }
  }
  return STATS_US;
}

static double cpu_s(void) {
  struct rusage ru;
  getrusage(RUSAGE_SELF, &ru);
  return (double)ru.ru_utime.tv_sec + (double)ru.ru_stime.tv_sec +
         (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
}

static volatile sig_atomic_t quit;

static void on_signal(int sig) {
  (void)sig;
  quit = 1;
}

static struct termios saved_tty;
static int raw_tty;

static void tty_raw(void) {
  struct termios t;
  if (!isatty(0) || tcgetattr(0, &saved_tty) != 0) {
    return;
  }
  t = saved_tty;
  t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
  t.c_cc[VMIN] = 0;
  t.c_cc[VTIME] = 0;
  raw_tty = tcsetattr(0, TCSANOW, &t) == 0;
}

static void tty_restore(void) {
  if (raw_tty) {
    tcsetattr(0, TCSANOW, &saved_tty);
  }
}

/* the bar a tick is in, from 1, and back */
static int64_t bar_of(const DAW_PROJECT *p, int64_t tick) {
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&p->tempo, tick, &bar, &beat, &rest);
  return bar;
}

int64_t daw_cli_bar_tick(const DAW_PROJECT *p, int64_t bar) {
  int64_t lo = 0, hi = 1;
  while (bar_of(p, hi) < bar && hi < ((int64_t)1 << 40)) {
    hi *= 2;
  }
  while (lo < hi) { /* the first tick of the bar */
    int64_t mid = lo + (hi - lo) / 2;
    if (bar_of(p, mid) < bar) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

int daw_cli_bar_range(const DAW_PROJECT *p, int a, int b, int64_t out[2]) {
  if (a < 1 || b < a) {
    return 0;
  }
  out[0] = daw_cli_bar_tick(p, a);
  out[1] = daw_cli_bar_tick(p, (int64_t)b + 1);
  return 1;
}

static float db(float a) { return udsp_analyze_dbfs(a); }

/* a line rewritten in place on a terminal, else a line a second */
/* the ahead side's late cycles, when it plays ahead (a3) */
static const char *late_text(const DAW_ENGINE_STATE *st) {
  static char buf[32];
  buf[0] = 0;
  if (st->ahead) {
    snprintf(buf, sizeof buf, " (ahead late %u)", st->ahead_late);
  }
  return buf;
}

static void status(const DAW_PROJECT *p, const DAW_ENGINE_STATE *st,
                   const DAW_DRIVER_INFO *di, DAW_METER m, int tty) {
  int64_t tick = daw_tempo_map_tick(&p->tempo, st->frame);
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&p->tempo, tick, &bar, &beat, &rest);
  double s = (double)st->frame / p->rate;
  fprintf(stderr,
          "%s%s %3lld.%lld.%03lld  %2d:%06.3f  %s%s q %u x%u  load %3.0f%%  "
          "xruns %u%s  L %5.1f R %5.1f dB%s",
          tty ? "\r" : "", st->playing ? ">" : "#", (long long)bar,
          (long long)beat, (long long)rest, (int)(s / 60), fmod(s, 60.0),
          st->looping ? "loop " : "", st->metronome ? "click " : "",
          di->quantum, st->threads, (double)st->load * 100.0, st->xruns,
          late_text(st), (double)db(m.peak[0]), (double)db(m.peak[1]),
          tty ? " \x1b[K" : "\n");
}

int daw_cli_cmd_play(int argc, char **argv) {
  const char *driver = "pipewire";
  uint32_t quantum = 256;
  int loop_from = 0, loop_to = 0, metronome = 0, threads = -1, want_stats = 0;
  int ahead_ms = -1;
  double seconds = 0;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
      if (!daw_cli_threads(argv[++i], &threads)) {
        return 2;
      }
    } else if (strcmp(argv[i], "--ahead") == 0 && i + 1 < argc) {
      uint32_t ms;
      if (!daw_cli_count(argv[i], argv[i + 1], 0, 10000, &ms)) {
        return 2;
      }
      ahead_ms = (int)ms;
      i++;
    } else if (strcmp(argv[i], "--stats") == 0) {
      want_stats = 1;
    } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }
      i++;
    } else if (strcmp(argv[i], "--loop") == 0 && i + 1 < argc &&
               sscanf(argv[i + 1], "%d-%d", &loop_from, &loop_to) == 2) {
      i++;
    } else if (strcmp(argv[i], "--metronome") == 0) {
      metronome = 1;
    } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
      if (!daw_cli_number(argv[i], argv[i + 1], 0, 1e9, &seconds)) {
        return 2;
      }
      i++;
    } else {
      daw_cli_usage();
      return 2;
    }
  }
  DAW_PROJECT *p = daw_cli_load(argv[0]);
  if (!p) {
    return 1;
  }
  char err[256];
  DAW_ENGINE *e = daw_engine_new(p->rate);
  static DAW_HOST host;
  daw_plugins_bridge(&host, 0);
  if (e) {
    daw_engine_set_host(e, &host);
    /* playing ahead (notes/daw-threads.md "a"): --ahead MS,
     * else config.json's "ahead" (ms; 0 off), DAW_ENGINE_AHEAD_MS
     * without one */
    const int ms =
        ahead_ms >= 0
            ? ahead_ms
            : (int)daw_screen_config_number("ahead", DAW_ENGINE_AHEAD_MS);
    daw_engine_set_thread_start(e, daw_driver_rt_thread);
    if (ms > 0 && !daw_engine_set_ahead(e, 1, (uint32_t)ms)) {
      fprintf(stderr, "ctui-daw: no thread to play ahead on\n");
    }
  }
  if (!e || !daw_engine_install(e, p, err, sizeof(err))) {
    fprintf(stderr, "ctui-daw: %s\n", e ? err : "out of memory");
    daw_engine_free(e);
    daw_project_free(p);
    return 1;
  }
  stats.quantum = want_stats ? quantum : 0;
  DAW_DRIVER_CONFIG cfg = {"ctui-daw", p->rate, quantum, on_cycle, e, 0};
  DAW_DRIVER *d = daw_driver_open(driver, &cfg, err, sizeof(err));
  if (!d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(e);
    daw_project_free(p);
    return 1;
  }
  /* the ops on threads (notes/daw-threads.md p3): --threads
   * N all along, else up to config.json's "threads" (0 a physical core
   * each) as the song needs them, from the count it last ran on (the
   * hint, a project folder's by the folder); the song built again to run
   * on them */
  unsigned rt = 0;
  const int set =
      threads >= 0 ? threads
                   : daw_cpu_setting(daw_screen_config_number("threads", 0.0));
  DAW_POOL *pool = daw_driver_pool(d, daw_cpu_threads(set), &rt);
  char folder[4096];
  const char *song =
      daw_project_is(argv[0], folder, sizeof folder) ? folder : argv[0];
  unsigned hinted = 0;
  if (pool) {
    daw_engine_set_pool(e, pool);
    hinted =
        threads >= 0 ? 0 : daw_live_hint(song, quantum, daw_pool_threads(pool));
    daw_engine_threads(e,
                       threads >= 0 ? daw_pool_threads(pool)
                       : hinted     ? hinted
                                    : 1,
                       threads < 0);
    if (!daw_engine_install(e, p, err, sizeof(err))) {
      /* the first install, on one thread, plays on */
      fprintf(stderr, "ctui-daw: %s: playing on one thread\n", err);
    } else {
      fprintf(stderr, "%u threads%s, %u workers realtime\n",
              daw_pool_threads(pool), threads >= 0 ? "" : " at most", rt);
    }
  }

  const double cpu0 = cpu_s();
  int64_t loop[2] = {0, p->length};
  int looping = daw_cli_bar_range(p, loop_from, loop_to, loop);
  if (looping) {
    daw_engine_loop(e, 1, loop[0], loop[1]);
  }
  daw_engine_metronome(e, metronome);
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  tty_raw();
  if (raw_tty) {
    fputs("space play/stop  0 start  , . a bar back/on  l loop  m click  "
          "q quit\n",
          stderr);
  }
  daw_driver_active(d, 1);
  daw_engine_play(e);
  int playing = 1;
  struct timespec t0;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  DAW_ENGINE_STATE st = {0};
  const int tty = isatty(2);
  int printed = -1;
  while (!quit) {
    struct pollfd pfd = {0, POLLIN, 0};
    char key = 0;
    if (raw_tty && poll(&pfd, 1, 50) > 0 && read(0, &key, 1) != 1) {
      key = 0;
    } else if (!raw_tty) {
      poll(NULL, 0, 50);
    }
    daw_engine_collect(e);
    const uint32_t threads_was = st.threads;
    daw_engine_state(e, &st);
    if (pool && st.threads != threads_was) {
      fprintf(stderr, "%son %u threads at %.1f s\n", tty ? "\r\x1b[K" : "",
              st.threads, (double)st.frame / p->rate);
    }
    int64_t tick = daw_tempo_map_tick(&p->tempo, st.frame);
    switch (key) {
    case ' ':
      playing = !playing;
      /* the small quantum only while playing */
      if (playing) {
        daw_driver_active(d, 1);
        daw_engine_play(e);
      } else {
        daw_engine_stop(e);
        daw_driver_active(d, 0);
      }
      break;
    case '0':
      daw_engine_locate(e, 0);
      break;
    case ',':
    case '.': {
      int64_t bar = bar_of(p, tick) + (key == '.' ? 1 : -1);
      daw_engine_locate(e, daw_cli_bar_tick(p, bar < 1 ? 1 : bar));
      break;
    }
    case 'l':
      looping = !looping;
      daw_engine_loop(e, looping, loop[0], loop[1]);
      break;
    case 'm':
      metronome = !metronome;
      daw_engine_metronome(e, metronome);
      break;
    case 'q':
      quit = 1;
      break;
    }
    DAW_DRIVER_INFO di;
    daw_driver_info(d, &di);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double el = (double)(now.tv_sec - t0.tv_sec) +
                (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
    if (tty || (int)el != printed) {
      status(p, &st, &di, daw_engine_meter(e, 0), tty);
      printed = (int)el;
    }
    if (seconds > 0 && el >= seconds) {
      break;
    }
  }
  if (tty) {
    fputc('\n', stderr);
  }
  tty_restore();
  if (pool && threads < 0 && st.threads) {
    daw_live_hint_save(song, quantum, st.threads); /* where it starts next */
  }
  daw_engine_stop(e);
  struct timespec t1;
  clock_gettime(CLOCK_MONOTONIC, &t1);
  const double wall =
      (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
  const double cpu = cpu_s() - cpu0;
  DAW_DRIVER_INFO di;
  daw_driver_info(d, &di);
  daw_driver_close(d);
  if (stats.quantum && stats.cycles) {
    fprintf(stderr,
            "%llu cycles of %u frames (%.0f us)  xruns %u  cpu %.1f%%\n"
            "cycle us: p50 %u  p99 %u  p99.9 %u  max %u\n",
            (unsigned long long)stats.cycles, stats.quantum,
            1e6 * stats.quantum / p->rate, di.xruns, 100.0 * cpu / wall,
            stats_at(0.5), stats_at(0.99), stats_at(0.999), stats_at(1.0));
    if (daw_engine_state(e, &st) && st.ahead) {
      fprintf(stderr, "ahead %.0f ms, late for %u cycles\n",
              1e3 * st.ahead / p->rate, st.ahead_late);
    }
  }
  daw_engine_free(e);
  daw_pool_free(pool);
  daw_project_free(p);
  return 0;
}

/* --- the screen ------------------------------------------------------- */

/* what the screen opens without a song: a synth track (the synth into a
 * delay) and a rack layering two chains of tracker voices */
static DAW_PROJECT *starter(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  if (!p) {
    return NULL;
  }
  DAW_TRACK *t = daw_track_add(p, "Synth", DAW_TRACK_MIDI, -1);
  DAW_TRACK *l = daw_track_add(p, "Layers", DAW_TRACK_MIDI, -1);
  if (!t || !l) {
    daw_project_free(p);
    return NULL;
  }
  t->chain.mixer.volume = 0.5f;
  daw_chain_add(&t->chain, "daw.synth");
  DAW_DEVICE *d = daw_chain_add(&t->chain, "udsp.delay");
  daw_device_set(d, "mix", 0.2f);

  l->chain.mixer.volume = 0.4f;
  DAW_DEVICE *rack = daw_chain_add(&l->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *a = rack ? daw_rack_add_chain(rack, "Sine") : NULL;
  DAW_CHAIN *b = rack ? daw_rack_add_chain(rack, "Square") : NULL;
  if (a && b) {
    daw_chain_add(a, "utrk.voice");
    d = daw_chain_add(b, "utrk.voice");
    daw_device_set(d, "wave", 1.0f); /* square */
    d = daw_chain_add(b, "udsp.svf");
    daw_device_set(d, "cutoff", 800.0f);
    b->mixer.volume = 0.5f;
  }
  daw_chain_add(&l->chain, "udsp.delay");
  return p;
}

int daw_cli_cmd_screen(int argc, char **argv) {
  const char *driver = "pipewire", *song = NULL;
  uint32_t quantum = 256;
  int window = 0;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--window") == 0) {
      window = window ? window : DAW_SCREEN_WINDOW_OWN;
    } else if (strcmp(argv[i], "--ctui-host") == 0) {
      window = DAW_SCREEN_WINDOW_HOST;
    } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }
      i++;
    } else if (argv[i][0] != '-' && !song) {
      song = argv[i];
    } else {
      daw_cli_usage();
      return 2;
    }
  }
  /* a package opens as the folder beside it, unpacked there first */
  char beside[4096];
  if (song && daw_pack_is(song)) {
    char err[512];
    if (!daw_pack_open_beside(song, beside, sizeof beside, err, sizeof err)) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return 1;
    }
    song = beside;
  }
  /* a project's folder whole: an autosave names its files as the model
   * does, and may be read from elsewhere */
  char whole[4096], found[4096];
  if (song && daw_project_is(song, found, sizeof found) &&
      realpath(found, whole)) {
    song = whole;
  }
  DAW_PROJECT *p = song ? daw_cli_load_head(song, DAW_SAMPLE_HEAD) : starter();
  if (!p) {
    if (!song) {
      fprintf(stderr, "ctui-daw: out of memory\n");
    }
    return 1;
  }
  /* a project's folder is where ctrl+S saves; a .utrk's song is named
   * by the file */
  char dir[4096];
  const int project = song && daw_project_is(song, dir, sizeof dir);
  const char *name = project ? dir : song;
  const char *slash = name ? strrchr(name, '/') : NULL;
  return daw_screen_run(p, name ? (slash ? slash + 1 : name) : "new project",
                        project ? dir : NULL, driver, quantum, !song, window,
                        daw_cli_load_warnings());
}

/* --- latency: clicks out, found again in an input ----------------------- */

static void on_latency_cycle(void *user, float *out, uint32_t frames,
                             const DAW_DRIVER_CYCLE *c) {
  daw_latency_cycle(user, out, frames, c->in[0]);
}

static void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000};
  nanosleep(&ts, NULL);
}

int daw_cli_cmd_latency(int argc, char **argv) {
  const char *driver = "pipewire", *input = NULL;
  uint32_t quantum = 256;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }
      i++;
    } else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
      input = argv[++i];
    } else {
      daw_cli_usage();
      return 2;
    }
  }
  /* SOURCE:CHANNEL's channel, 1-based */
  const char *colon = input ? strrchr(input, ':') : NULL;
  uint32_t channel = 1;
  if (colon && !daw_cli_count("--input", colon + 1, 1, 64, &channel)) {
    return 2;
  }
  const uint32_t rate = 48000;
  DAW_LATENCY m;
  if (!daw_latency_init(&m, rate, 8)) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    return 1;
  }
  char err[256];
  DAW_DRIVER_CONFIG cfg = {"ctui-daw", rate, quantum, on_latency_cycle, &m, 0};
  DAW_DRIVER *d = daw_driver_open(driver, &cfg, err, sizeof err);
  if (!d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_latency_fini(&m);
    return 1;
  }
  /* the source: named (SOURCE or SOURCE:CHANNEL, 1-based), else the
   * default one's first channel */
  DAW_DRIVER_PATCH patch = {{0}, 0};
  if (input) {
    snprintf(patch.name, sizeof patch.name, "%.*s",
             (int)(colon ? (size_t)(colon - input) : strlen(input)), input);
    patch.channel = channel - 1;
  }
  DAW_DRIVER_SOURCE src[DAW_DRIVER_SOURCES];
  const DAW_DRIVER_SOURCE *pick = NULL;
  for (int i = 0; i < 50 && !pick; i++) {
    size_t n = daw_driver_sources(d, src, DAW_DRIVER_SOURCES);
    for (size_t k = 0; k < n && !pick; k++) {
      if (input ? strcmp(src[k].name, patch.name) == 0 : src[k].is_default) {
        pick = &src[k];
      }
    }
    if (!pick) {
      sleep_ms(20);
    }
  }
  if (!pick || patch.channel >= pick->channels) {
    fprintf(stderr,
            pick ? "ctui-daw: %s has %u channels\n"
                 : "ctui-daw: no source %s (%u)\n",
            input ? patch.name : "by default", pick ? pick->channels : 0);
    daw_driver_close(d);
    daw_latency_fini(&m);
    return 1;
  }
  snprintf(patch.name, sizeof patch.name, "%s", pick->name);
  daw_driver_patch(d, &patch, 1);
  daw_driver_active(d, 1);
  fprintf(stderr, "listening on %s, channel %u; 8 clicks out...\n", pick->desc,
          patch.channel + 1);
  sleep_ms(1000); /* linked, the quantum taken */
  atomic_store(&m.go, 1);
  for (int i = 0; i < 1000 && !atomic_load(&m.done); i++) {
    sleep_ms(10);
  }
  DAW_DRIVER_INFO info;
  daw_driver_info(d, &info);
  daw_driver_close(d);
  if (!atomic_load(&m.done)) {
    fprintf(stderr, "ctui-daw: the driver stopped running\n");
    daw_latency_fini(&m);
    return 1;
  }
  DAW_LATENCY_RESULT r = daw_latency_result(&m);
  daw_latency_fini(&m);
  const double ms = 1000.0 / rate;
  const int64_t reported = (int64_t)info.out_latency + info.in_latency[0];
  printf("reported:   %lld frames (%.2f ms): out %u + in %u, quantum %u\n",
         (long long)reported, (double)reported * ms, info.out_latency,
         info.in_latency[0], info.quantum);
  if (!r.heard) {
    printf("heard:      none of the 8 clicks -- is the output cabled (or a "
           "mic near the speaker) into that input?\n");
    return 1;
  }
  const int64_t off = r.frames - reported;
  printf("round trip: %lld frames (%.2f ms), %u of 8 clicks heard, spread "
         "%lld frames\n",
         (long long)r.frames, (double)r.frames * ms, r.heard,
         (long long)r.spread);
  printf("offset:     %+lld frames (%+.2f ms): in config.json, "
         "\"record_offset_ms\": %.2f\n",
         (long long)off, (double)off * ms, (double)off * ms);
  return 0;
}
