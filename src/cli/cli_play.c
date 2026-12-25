#define _GNU_SOURCE

#include "cli_internal.h"
#include "cli_tty.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
#include "os/os.h"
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
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *cycle) {
  DAW_ENGINE *engine = user;
  daw_engine_report(engine, cycle->load, cycle->xruns);

  if (frames != stats.quantum) {
    daw_engine_process(engine, out, frames);
    return;
  }

  const uint64_t start = ns_now();
  daw_engine_process(engine, out, frames);
  const uint64_t us = (ns_now() - start) / 1000;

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

static volatile sig_atomic_t quit;

static void on_signal(int sig) {
  (void)sig;
  quit = 1;
}

static float db(float amp) { return udsp_analyze_dbfs(amp); }

/* a line rewritten in place on a terminal, else a line a second */
/* the ahead side's late cycles, when it plays ahead (a3) */
static const char *late_text(const DAW_ENGINE_STATE *state) {
  static char buf[32];
  buf[0] = 0;

  if (state->ahead) {
    snprintf(buf, sizeof buf, " (ahead late %u)", state->ahead_late);
  }

  return buf;
}

static void status(const DAW_PROJECT *project, const DAW_ENGINE_STATE *state,
                   const DAW_DRIVER_INFO *info, DAW_METER meter, int tty) {
  int64_t tick = daw_tempo_map_tick(&project->tempo, state->frame);
  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&project->tempo, tick, &bar, &beat, &rest);

  double s = (double)state->frame / project->rate;
  fprintf(stderr,
          "%s%s %3lld.%lld.%03lld  %2d:%06.3f  %s%s q %u x%u  load %3.0f%%  "
          "xruns %u%s  L %5.1f R %5.1f dB%s",
          tty ? "\r" : "", state->playing ? ">" : "#", (long long)bar,
          (long long)beat, (long long)rest, (int)(s / 60), fmod(s, 60.0),
          state->looping ? "loop " : "", state->metronome ? "click " : "",
          info->quantum, state->threads, (double)state->load * 100.0,
          state->xruns, late_text(state), (double)db(meter.peak[0]),
          (double)db(meter.peak[1]), tty ? " \x1b[K" : "\n");
}

int daw_cli_cmd_play(int argc, char **argv) {
  const char *driver = DAW_DRIVER_DEFAULT;
  uint32_t quantum = 256;
  int loop_from = 0;
  int loop_to = 0;
  int metronome = 0;
  int threads = -1;
  int want_stats = 0;
  int ahead_ms = -1;
  double seconds = 0;

  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
      if (!daw_cli_threads(argv[++i], &threads)) {
        return 2;
      }
    }

    else if (strcmp(argv[i], "--ahead") == 0 && i + 1 < argc) {
      uint32_t ms;
      if (!daw_cli_count(argv[i], argv[i + 1], 0, 10000, &ms)) {
        return 2;
      }

      ahead_ms = (int)ms;
      i++;
    }

    else if (strcmp(argv[i], "--stats") == 0) {
      want_stats = 1;
    }

    else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    }

    else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }

      i++;
    }

    else if (strcmp(argv[i], "--loop") == 0 && i + 1 < argc &&
             sscanf(argv[i + 1], "%d-%d", &loop_from, &loop_to) == 2) {
      i++;
    }

    else if (strcmp(argv[i], "--metronome") == 0) {
      metronome = 1;
    }

    else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
      if (!daw_cli_number(argv[i], argv[i + 1], 0, 1e9, &seconds)) {
        return 2;
      }

      i++;
    }

    else {
      daw_cli_usage();
      return 2;
    }
  }

  DAW_PROJECT *project = daw_cli_load_played(argv[0]);
  if (!project) {
    return 1;
  }

  char err[256];
  DAW_ENGINE *engine = daw_engine_new(project->rate);
  static DAW_HOST host;
  daw_plugins_bridge(&host, 0);

  if (engine) {
    daw_engine_set_host(engine, &host);
    /* playing ahead (notes/daw-threads.md "a"): --ahead MS,
     * else config.json's "ahead" (ms; 0 off), DAW_ENGINE_AHEAD_MS
     * without one */
    const int ms =
        ahead_ms >= 0
            ? ahead_ms
            : (int)daw_screen_config_number("ahead", DAW_ENGINE_AHEAD_MS);

    daw_engine_set_thread_start(engine, daw_driver_rt_thread);
    if (ms > 0 && !daw_engine_set_ahead(engine, 1, (uint32_t)ms)) {
      fprintf(stderr, "ctui-daw: no thread to play ahead on\n");
    }
  }

  if (!engine || !daw_engine_install(engine, project, err, sizeof(err))) {
    fprintf(stderr, "ctui-daw: %s\n", engine ? err : "out of memory");
    daw_engine_free(engine);
    daw_project_free(project);

    return 1;
  }

  stats.quantum = want_stats ? quantum : 0;
  DAW_DRIVER_CONFIG config = {"ctui-daw", project->rate, quantum,
                              on_cycle,   engine,        0};
  DAW_DRIVER *other_driver = daw_driver_open(driver, &config, err, sizeof(err));

  if (!other_driver) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_engine_free(engine);
    daw_project_free(project);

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
  DAW_POOL *pool = daw_driver_pool(other_driver, daw_cpu_threads(set), &rt);
  char folder[4096];
  const char *song =
      daw_project_is(argv[0], folder, sizeof folder) ? folder : argv[0];
  unsigned hinted = 0;

  if (pool) {
    daw_engine_set_pool(engine, pool);
    hinted =
        threads >= 0 ? 0 : daw_live_hint(song, quantum, daw_pool_threads(pool));
    daw_engine_threads(engine,
                       threads >= 0 ? daw_pool_threads(pool)
                       : hinted     ? hinted
                                    : 1,
                       threads < 0);

    if (!daw_engine_install(engine, project, err, sizeof(err))) {
      /* the first install, on one thread, plays on */
      fprintf(stderr, "ctui-daw: %s: playing on one thread\n", err);
    }

    else {
      fprintf(stderr, "%u threads%s, %u workers realtime\n",
              daw_pool_threads(pool), threads >= 0 ? "" : " at most", rt);
    }
  }

  const double cpu0 = daw_cli_cpu_s();
  int64_t loop[2] = {0, project->length};
  int looping = daw_cli_bar_range(project, loop_from, loop_to, loop);

  if (looping) {
    daw_engine_loop(engine, 1, loop[0], loop[1]);
  }

  daw_engine_metronome(engine, metronome);
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  if (daw_cli_tty_raw()) {
    fputs("space play/stop  0 start  , . a bar back/on  l loop  m click  "
          "q quit\n",
          stderr);
  }

  daw_driver_active(other_driver, 1);
  daw_engine_play(engine);
  int playing = 1;
  struct timespec t0;
  clock_gettime(CLOCK_MONOTONIC, &t0);

  DAW_ENGINE_STATE state = {0};
  const int tty = daw_cli_tty_err();
  int printed = -1;

  while (!quit) {
    const char key = daw_cli_tty_key(50);
    daw_engine_collect(engine);
    const uint32_t threads_was = state.threads;

    daw_engine_state(engine, &state);
    if (pool && state.threads != threads_was) {
      fprintf(stderr, "%son %u threads at %.1f s\n", tty ? "\r\x1b[K" : "",
              state.threads, (double)state.frame / project->rate);
    }

    int64_t tick = daw_tempo_map_tick(&project->tempo, state.frame);
    switch (key) {
    case ' ':
      playing = !playing;
      /* the small quantum only while playing */
      if (playing) {
        daw_driver_active(other_driver, 1);
        daw_engine_play(engine);
      }

      else {
        daw_engine_stop(engine);
        daw_driver_active(other_driver, 0);
      }

      break;
    case '0':
      daw_engine_locate(engine, 0);
      break;
    case ',':
    case '.': {
      int64_t bar = daw_cli_bar_of(project, tick) + (key == '.' ? 1 : -1);
      daw_engine_locate(engine, daw_cli_bar_tick(project, bar < 1 ? 1 : bar));
      break;
    }

    case 'l':
      looping = !looping;
      daw_engine_loop(engine, looping, loop[0], loop[1]);
      break;
    case 'm':
      metronome = !metronome;
      daw_engine_metronome(engine, metronome);
      break;
    case 'q':
      quit = 1;
      break;
    }

    DAW_DRIVER_INFO info;
    daw_driver_info(other_driver, &info);

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    double el = (double)(now.tv_sec - t0.tv_sec) +
                (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
    if (tty || (int)el != printed) {
      status(project, &state, &info, daw_engine_meter(engine, 0), tty);
      printed = (int)el;
    }

    if (seconds > 0 && el >= seconds) {
      break;
    }
  }

  if (tty) {
    fputc('\n', stderr);
  }

  daw_cli_tty_restore();
  if (pool && threads < 0 && state.threads) {
    daw_live_hint_save(song, quantum, state.threads); /* where it starts next */
  }

  daw_engine_stop(engine);
  struct timespec t1;
  clock_gettime(CLOCK_MONOTONIC, &t1);

  const double wall =
      (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
  const double cpu = daw_cli_cpu_s() - cpu0;
  DAW_DRIVER_INFO info;
  daw_driver_info(other_driver, &info);
  daw_driver_close(other_driver);

  if (stats.quantum && stats.cycles) {
    fprintf(stderr,
            "%llu cycles of %u frames (%.0f us)  xruns %u  cpu %.1f%%\n"
            "cycle us: p50 %u  p99 %u  p99.9 %u  max %u\n",
            (unsigned long long)stats.cycles, stats.quantum,
            1e6 * stats.quantum / project->rate, info.xruns, 100.0 * cpu / wall,
            stats_at(0.5), stats_at(0.99), stats_at(0.999), stats_at(1.0));
    if (daw_engine_state(engine, &state) && state.ahead) {
      fprintf(stderr, "ahead %.0f ms, late for %u cycles\n",
              1e3 * state.ahead / project->rate, state.ahead_late);
    }
  }

  daw_engine_free(engine);
  daw_pool_free(pool);
  daw_project_free(project);

  return 0;
}

/* --- the screen ------------------------------------------------------- */

/* --- latency: clicks out, found again in an input ----------------------- */

static void on_latency_cycle(void *user, float *out, uint32_t frames,
                             const DAW_DRIVER_CYCLE *cycle) {
  daw_latency_cycle(user, out, frames, cycle->in[0]);
}

static void sleep_ms(int ms) {
  struct timespec now = {ms / 1000, (long)(ms % 1000) * 1000000};
  nanosleep(&now, NULL);
}

int daw_cli_cmd_latency(int argc, char **argv) {
  const char *driver = DAW_DRIVER_DEFAULT;
  const char *input = NULL;
  uint32_t quantum = 256;

  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    }

    else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }

      i++;
    }

    else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
      input = argv[++i];
    }

    else {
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
  DAW_LATENCY latency;

  if (!daw_latency_init(&latency, rate, 8)) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    return 1;
  }

  char err[256];
  DAW_DRIVER_CONFIG config = {"ctui-daw",       rate,     quantum,
                              on_latency_cycle, &latency, 0};
  DAW_DRIVER *other_driver = daw_driver_open(driver, &config, err, sizeof err);

  if (!other_driver) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_latency_fini(&latency);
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

  DAW_DRIVER_SOURCE sources[DAW_DRIVER_SOURCES];
  const DAW_DRIVER_SOURCE *pick = NULL;

  for (int i = 0; i < 50 && !pick; i++) {
    size_t count =
        daw_driver_sources(other_driver, sources, DAW_DRIVER_SOURCES);
    for (size_t k = 0; k < count && !pick; k++) {
      if (input ? strcmp(sources[k].name, patch.name) == 0
                : sources[k].is_default) {
        pick = &sources[k];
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
    daw_driver_close(other_driver);
    daw_latency_fini(&latency);

    return 1;
  }

  snprintf(patch.name, sizeof patch.name, "%s", pick->name);
  daw_driver_patch(other_driver, &patch, 1);
  daw_driver_active(other_driver, 1);
  fprintf(stderr, "listening on %s, channel %u; 8 clicks out...\n", pick->desc,
          patch.channel + 1);
  sleep_ms(1000); /* linked, the quantum taken */
  atomic_store(&latency.go, 1);

  for (int i = 0; i < 1000 && !atomic_load(&latency.done); i++) {
    sleep_ms(10);
  }

  DAW_DRIVER_INFO info;
  daw_driver_info(other_driver, &info);
  daw_driver_close(other_driver);

  if (!atomic_load(&latency.done)) {
    fprintf(stderr, "ctui-daw: the driver stopped running\n");
    daw_latency_fini(&latency);
    return 1;
  }

  DAW_LATENCY_RESULT result = daw_latency_result(&latency);
  daw_latency_fini(&latency);
  const double ms = 1000.0 / rate;
  const int64_t reported = (int64_t)info.out_latency + info.in_latency[0];

  printf("reported:   %lld frames (%.2f ms): out %u + in %u, quantum %u\n",
         (long long)reported, (double)reported * ms, info.out_latency,
         info.in_latency[0], info.quantum);
  if (!result.heard) {
    printf("heard:      none of the 8 clicks -- is the output cabled (or a "
           "mic near the speaker) into that input?\n");
    return 1;
  }

  const int64_t off = result.frames - reported;
  printf("round trip: %lld frames (%.2f ms), %u of 8 clicks heard, spread "
         "%lld frames\n",
         (long long)result.frames, (double)result.frames * ms, result.heard,
         (long long)result.spread);
  printf("offset:     %+lld frames (%+.2f ms): in config.json, "
         "\"record_offset_ms\": %.2f\n",
         (long long)off, (double)off * ms, (double)off * ms);

  return 0;
}
