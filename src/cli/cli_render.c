#define _GNU_SOURCE

#include "cli_internal.h"

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "engine/pool.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/project.h"
#include "import/smf/smf.h"
#include "io/cpu.h"
#include "io/export.h"
#include "io/plugins/plugins.h"
#include "io/wav.h"
#include "ui/screen/screen.h"

/* render and export: a song offline, into a file */

/* --tail-ms at most: a minute of reverb tail */
#define TAIL_MAX 60000u

/* the bar a tick is in, from 1, and back */
int64_t daw_cli_bar_of(const DAW_PROJECT *project, int64_t tick) {
  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&project->tempo, tick, &bar, &beat, &rest);

  return bar;
}

int64_t daw_cli_bar_tick(const DAW_PROJECT *project, int64_t bar) {
  int64_t lo = 0;
  int64_t hi = 1;

  while (daw_cli_bar_of(project, hi) < bar && hi < ((int64_t)1 << 40)) {
    hi *= 2;
  }

  while (lo < hi) {
    /* the first tick of the bar */
    int64_t mid = lo + (hi - lo) / 2;
    if (daw_cli_bar_of(project, mid) < bar) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  return lo;
}

int daw_cli_bar_range(const DAW_PROJECT *project, int a, int b,
                      int64_t out[2]) {
  if (a < 1 || b < a) {
    return 0;
  }

  out[0] = daw_cli_bar_tick(project, a);
  out[1] = daw_cli_bar_tick(project, (int64_t)b + 1);
  return 1;
}

int daw_cli_threads(const char *text, int *out) {
  char *end;
  errno = 0;
  const long value = strtol(text, &end, 10);

  if (!*text || *end || errno || value < 0) {
    fprintf(stderr, "ctui-daw: --threads %s: a number, 0 for one a core\n",
            text);
    return 0;
  }

  const unsigned most = daw_cpu_threads_max();
  if ((unsigned long)value > most) {
    fprintf(stderr, "ctui-daw: --threads %ld: %u at most here\n", value, most);
  }

  *out = (unsigned long)value > most ? (int)most : (int)value;
  return 1;
}

int daw_cli_number(const char *opt, const char *text, double lo, double hi,
                   double *out) {
  char *end;
  errno = 0;
  const double value = strtod(text, &end);

  if (!*text || *end || errno || !isfinite(value) || value < lo || value > hi) {
    fprintf(stderr, "ctui-daw: %s %s: a number from %g to %g\n", opt, text, lo,
            hi);
    return 0;
  }

  *out = value;
  return 1;
}

int daw_cli_count(const char *opt, const char *text, uint32_t lo, uint32_t hi,
                  uint32_t *out) {
  char *end;
  errno = 0;
  const unsigned long long v = strtoull(text, &end, 10);

  if (!*text || *end || errno || *text == '-' || v < lo || v > hi) {
    fprintf(stderr, "ctui-daw: %s %s: a whole number from %u to %u\n", opt,
            text, lo, hi);
    return 0;
  }

  *out = (uint32_t)v;
  return 1;
}

/* a render's threads (notes/daw-threads.md p2): --threads N,
 * else config.json's "threads", 0 (either) a physical core each; NULL
 * for one */
static DAW_POOL *render_pool(int asked) {
  const int set =
      asked >= 0 ? asked
                 : daw_cpu_setting(daw_screen_config_number("threads", 0.0));
  const unsigned count = daw_cpu_threads(set);
  return count > 1 ? daw_pool_new(count) : NULL;
}

/* a render's or an export's plugin that wouldn't load plays its input
 * through (an instrument silence): said, the last one's why */
static void plugin_failed(void) {
  const char *why = daw_plugins_error(1);
  if (why && why[0]) {
    fprintf(stderr, "ctui-daw: a plugin didn't load, played through: %s\n",
            why);
  }
}

/* ctrl+C in a render or an export: the file it replaces stands */
static volatile sig_atomic_t stop_asked;

static void on_stop(int sig) {
  (void)sig;
  stop_asked = 1;
}

static void catch_stop(void) {
  signal(SIGINT, on_stop);
  signal(SIGTERM, on_stop);
}

int daw_cli_cmd_render(int argc, char **argv) {
  if (argc < 2) {
    daw_cli_usage();
    return 2;
  }

  uint32_t tail_ms = 1000;
  DAW_WAV_FORMAT fmt = DAW_WAV_PCM16;
  int threads = -1;

  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--tail-ms") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 0, TAIL_MAX, &tail_ms)) {
        return 2;
      }

      i++;
    }

    else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
      if (!daw_cli_threads(argv[++i], &threads)) {
        return 2;
      }
    }

    else if (strcmp(argv[i], "--float") == 0) {
      fmt = DAW_WAV_FLOAT;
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

  char err[512];
  DAW_RENDER render;
  DAW_HOST host = {.pool = render_pool(threads)};

  daw_plugins_bridge(&host, 1);
  if (!daw_render_open_host(&render, project, tail_ms, &host, err,
                            sizeof(err))) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_pool_free(host.pool);
    daw_project_free(project);

    return 1;
  }

  plugin_failed();
  char part[4400];
  daw_wav_part(argv[1], part, sizeof part);
  DAW_WAV_WRITER *writer =
      daw_wav_create(part, project->rate, fmt, err, sizeof(err));

  if (!writer) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_render_close(&render);
    daw_pool_free(host.pool);
    daw_project_free(project);

    return 1;
  }

  static float buf[4096 * 2];
  size_t len;
  size_t total = 0;
  catch_stop();
  int ok = 1;

  while (!stop_asked && (len = daw_render_next(&render, buf, 4096)) > 0) {
    ok = daw_wav_write(writer, buf, len) && ok;
    total += len;
  }

  ok = daw_wav_close(writer) && ok;
  daw_render_close(&render);
  daw_pool_free(host.pool);

  if (!ok || stop_asked) {
    if (strcmp(part, argv[1])) {
      unlink(part);
    }

    if (stop_asked) {
      fprintf(stderr, "ctui-daw: stopped: %s not written\n", argv[1]);
    }

    else {
      fprintf(stderr, "ctui-daw: %s: write failed\n", argv[1]);
    }

    ok = 0;
  }

  else if (!daw_wav_commit(part, argv[1], err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    ok = 0;
  }

  else {
    printf("%s: %zu frames, %.3f s\n", argv[1], total,
           (double)total / project->rate);
  }

  daw_project_free(project);
  return ok ? 0 : 1;
}

/* export to a MIDI file (m6b): the song's, or --range's bars */
static int export_midi(int argc, char **argv) {
  int from_bar = 0;
  int to_bar = 0;

  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--range") && i + 1 < argc &&
        sscanf(argv[i + 1], "%d-%d", &from_bar, &to_bar) == 2) {
      i++;
    }

    else {
      fprintf(stderr, "ctui-daw: %s: a MIDI file takes --range only\n",
              argv[i]);
      return 2;
    }
  }

  DAW_PROJECT *project = daw_cli_load(argv[0]);
  if (!project) {
    return 1;
  }

  DAW_SMF_OUT smf_out = {0, 0, NULL};
  int64_t span[2];

  if (daw_cli_bar_range(project, from_bar, to_bar, span)) {
    smf_out.from = span[0];
    smf_out.to = span[1];
  }

  char err[512];
  char warn[1024];
  const int ok = daw_smf_export(project, &smf_out, argv[1], err, sizeof err,
                                warn, sizeof warn);

  if (!ok) {
    fprintf(stderr, "ctui-daw: %s\n", err);
  }

  else {
    for (char *w = warn, *nl; *w; w = nl + 1) {
      nl = strchr(w, '\n');
      fprintf(stderr, "ctui-daw: %.*s\n", (int)(nl - w), w);
    }

    printf("%s\n", argv[1]);
  }

  daw_project_free(project);
  return ok ? 0 : 1;
}

/* export (d5d): the file's kind from its extension, the rest as asked */
int daw_cli_cmd_export(int argc, char **argv) {
  if (daw_smf_is(argv[1])) {
    return export_midi(argc, argv);
  }

  DAW_EXPORT_SET set;
  daw_export_defaults(&set, argv[1]);

  const char *dot = strrchr(argv[1], '.');
  set.file =
      dot && !strcasecmp(dot, ".flac") ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
  int from_bar = 0;
  int to_bar = 0;
  int threads = -1;
  const char *tags[DAW_INFO_FIELDS] = {0}; /* --tag's, over the song's */

  for (int i = 2; i < argc; i++) {
    const char *value;
    int pair;

    if (!strcmp(argv[i], "--range") && i + 1 < argc &&
        sscanf(argv[i + 1], "%d-%d", &from_bar, &to_bar) == 2) {
      i++;
    }

    else if (!strcmp(argv[i], "--tag") && i + 1 < argc &&
             (pair = daw_cli_info_pair(argv[i + 1], &value)) >= 0) {
      tags[pair] = value;
      i++;
    }

    else if (!strcmp(argv[i], "--bits") && i + 1 < argc) {
      uint32_t bits;
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 32, &bits)) {
        return 2;
      }

      set.bits = (int)bits;
      i++;
    }

    else if (!strcmp(argv[i], "--rate") && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 8000, 768000, &set.rate)) {
        return 2;
      }

      i++;
    }

    else if (!strcmp(argv[i], "--no-dither")) {
      set.dither = 0;
    }

    else if (!strcmp(argv[i], "--peak") && i + 1 < argc) {
      set.norm = DAW_NORM_PEAK;
      double db;

      if (!daw_cli_number(argv[i], argv[i + 1], -96, 0, &db)) {
        return 2;
      }

      set.target = (float)db;
      i++;
    }

    else if (!strcmp(argv[i], "--lufs") && i + 1 < argc) {
      set.norm = DAW_NORM_LUFS;
      double lufs;

      if (!daw_cli_number(argv[i], argv[i + 1], -96, 0, &lufs)) {
        return 2;
      }

      set.target = (float)lufs;
      i++;
    }

    else if (!strcmp(argv[i], "--stems")) {
      set.stems = 1;
    }

    else if (!strcmp(argv[i], "--tail-ms") && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 0, TAIL_MAX, &set.tail_ms)) {
        return 2;
      }

      i++;
    }

    else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
      if (!daw_cli_threads(argv[++i], &threads)) {
        return 2;
      }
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

  int64_t span[2];
  if (daw_cli_bar_range(project, from_bar, to_bar, span)) {
    set.from = span[0];
    set.to = span[1];
  }

  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    if (tags[i] && !daw_project_set_info(project, (DAW_INFO)i, tags[i])) {
      fprintf(stderr, "ctui-daw: out of memory\n");
      daw_project_free(project);
      return 1;
    }
  }

  char err[512];
  DAW_HOST host = {.pool = render_pool(threads)};
  daw_plugins_bridge(&host, 1);
  DAW_EXPORT *export = daw_export_open(project, &set, &host, err, sizeof err);
  int rc = export ? 1 : -1;
  char hw_name[512];

  if (export && daw_export_hardware(project, hw_name, sizeof hw_name)) {
    fprintf(stderr,
            "ctui-daw: sending to hardware, not in the file: %s (record it "
            "first)\n",
            hw_name);
  }

  catch_stop();
  while (rc > 0 && !stop_asked) {
    rc = daw_export_step(export, 4096, err, sizeof err);
  }

  if (rc > 0) {
    rc = -1;
    snprintf(err, sizeof err, "stopped: %s not written", argv[1]);
  }

  plugin_failed();
  if (rc < 0) {
    fprintf(stderr, "ctui-daw: %s\n", err);
  }

  else {
    for (size_t k = 0; k < daw_export_count(export); k++) {
      int capped;
      const float gain = daw_export_gain(export, k, &capped);

      if (set.norm != DAW_NORM_OFF) {
        printf("%s (%+.2f dB%s)\n", daw_export_file(export, k), gain,
               capped ? ", held under 0 dBFS" : "");
      }

      else {
        printf("%s\n", daw_export_file(export, k));
      }
    }
  }

  daw_export_close(export);
  daw_pool_free(host.pool);
  daw_project_free(project);

  return rc < 0 ? 1 : 0;
}
