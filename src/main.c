#define _GNU_SOURCE

#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "analysis/analyze.h"
#include "engine/bridge.h"
#include "engine/effects/irgen.h"
#include "engine/engine.h"
#include "engine/model.h"
#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/audio_clip.h"
#include "import/dawproject/dawproject.h"
#include "import/files.h"
#include "import/flp/flp.h"
#include "import/folder.h"
#include "import/impulses.h"
#include "import/pack.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "import/sfz/sfz.h"
#include "import/utrk.h"
#include "io/cpu.h"
#include "io/driver.h"
#include "io/export.h"
#include "io/latency.h"
#include "io/livehint.h"
#include "io/plugins/plugins.h"
#include "io/plugins/vst3_bundle.h"
#include "io/plugins/vst3dev.h"
#include "io/plugins/vst3host.h"
#include "io/plugins/vst3scan.h"
#include "io/wav.h"
#include "ui/screen/screen.h"

/* ctui-daw's command line: the screen (d2b), or a song rendered, shown
 * as a tree, played from the terminal. */

static void usage(void) {
  fputs("usage: ctui-daw [SONG] [--driver pipewire|null] [--quantum N]\n"
        "       ctui-daw render SONG OUT.wav [--tail-ms N] [--float]\n"
        "                       [--threads N]\n"
        "       ctui-daw export SONG OUT.wav|OUT.flac [--range BAR-BAR]\n"
        "                       [--bits 16|24|32] [--rate HZ] [--no-dither]\n"
        "                       [--peak DBFS | --lufs LUFS] [--stems]\n"
        "                       [--tail-ms N] [--threads N]\n"
        "       ctui-daw tree SONG\n"
        "       ctui-daw save SONG FOLDER\n"
        "       ctui-daw import FILE.dawproject|FILE.flp|FL.zip FOLDER\n"
        "       ctui-daw pack FOLDER [OUT.tar.gz]  (the project packed:\n"
        "                       FOLDER.tar.gz beside it unless named)\n"
        "       ctui-daw unpack PACKAGE.tar.gz FOLDER\n"
        "       ctui-daw import --keep-plugins FILE.flp|FL.zip FOLDER  (its\n"
        "                       Kilohearts and iZotope VST3s as themselves,\n"
        "                       where ours stand in: under wine with\n"
        "                       $CTUI_DAW_WINE)\n"
        "       ctui-daw import --map MAP.json FILE.flp|FL.zip FOLDER  (what\n"
        "                       FL's mixer and channels became, for\n"
        "                       tools/flp_verify.py)\n"
        "       ctui-daw map FILE.sfz|FOLDER\n"
        "       ctui-daw plugins [--rescan]  (the VST3 plugins there are)\n"
        "       ctui-daw plugins --editor NAME|CID [SECONDS]  (its own\n"
        "                        editor, until its window's closed)\n"
        "       ctui-daw plugins --try NAME|CID  (one played offline: a note\n"
        "                       or a test signal, its times and levels)\n"
        "       ctui-daw play SONG [--driver pipewire|null] [--quantum N]\n"
        "                     [--loop BAR-BAR] [--metronome] [--seconds S]\n"
        "                     [--threads N] [--stats]\n"
        "       ctui-daw impulses  (the factory impulse responses, where\n"
        "                        missing: ~/Documents/ctui-daw/Impulses)\n"
        "       ctui-daw latency [--input SOURCE[:CHANNEL]] [--driver D]\n"
        "                        [--quantum N]  (clicks out, back in: the\n"
        "                        round trip vs the reported latency)\n"
        "SONG: a project's folder (or its project.json), a packed one\n"
        "      (.tar.gz), a .dawproject, an FL Studio project (.flp, or FL's\n"
        "      zipped package) or a .utrk\n",
        stderr);
}

/* a render's threads (ctui-wm's notes/daw-threads.md p2): --threads N,
 * else config.json's "threads", 0 (either) a physical core each; NULL
 * for one */
static DAW_POOL *render_pool(int asked) {
  const int set =
      asked >= 0 ? asked : (int)daw_screen_config_number("threads", 0.0);
  const unsigned n = daw_cpu_threads(set);
  return n > 1 ? daw_pool_new(n) : NULL;
}

/* the last import's report (save writes it as import.txt) */
static char *import_report;
/* an FL project's import flags (DAW_FLP_KEEP_PLUGINS) */
static unsigned import_flags;
/* import --map FILE: where an FL project's map goes (flp.h) */
static const char *import_map;

/* a .dawproject or an FL Studio project brought in (its report on
 * stderr) */
static DAW_PROJECT *imported(const char *path, int flp, uint64_t head,
                             char *err, size_t errlen) {
  char work[4096], cache[4096], *report = NULL;
  if (!(flp ? daw_flp_work_dir(path, work, sizeof work)
            : daw_dawproject_work_dir(path, work, sizeof work)) ||
      !daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(err, errlen, "%s: no cache folder for it", path);
    return NULL;
  }
  char *map = NULL;
  DAW_PROJECT *p =
      flp ? daw_flp_import_map(path, 48000, work, cache, head, import_flags,
                               &report, import_map ? &map : NULL, err, errlen)
          : daw_dawproject_import(path, 48000, work, cache, head, &report, err,
                                  errlen);
  if (report && report[0]) {
    fprintf(stderr, "%s: what didn't come across:\n%s", path, report);
  }
  if (map) {
    char why[512];
    if (!daw_file_put(import_map, map, why, sizeof why)) {
      fprintf(stderr, "ctui-daw: %s\n", why);
    }
    free(map);
  }
  free(import_report);
  import_report = report;
  return p;
}

/* a project's folder, a .dawproject, an FL project or a .utrk; samples'
 * heads of head frames (0: whole) */
static DAW_PROJECT *load_head(const char *path, uint64_t head) {
  char err[512], warn[2048] = "", dir[4096];
  if (daw_pack_is(path)) { /* unpacked into the cache, read from there */
    if (!daw_pack_unpacked(path, dir, sizeof dir, err, sizeof err)) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return NULL;
    }
    path = dir;
  }
  DAW_PROJECT *p =
      daw_project_is(path, dir, sizeof dir)
          ? daw_project_load(path, head, err, sizeof err, warn, sizeof warn)
      : daw_dawproject_is(path) ? imported(path, 0, head, err, sizeof err)
      : daw_flp_is(path)
          ? imported(path, 1, head, err, sizeof err)
          : daw_utrk_import(path, err, sizeof(err), warn, sizeof(warn));
  if (!p) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return NULL;
  }
  if (warn[0]) {
    fprintf(stderr, "%s", warn);
  }
  /* the placeholders whose plugin is installed now: played (d6c4) */
  char report[2048] = "";
  daw_plugins_resolve(p, report, sizeof report);
  fprintf(stderr, "%s", report);
  return p;
}

static DAW_PROJECT *load(const char *path) { return load_head(path, 0); }

static int cmd_save(const char *song, const char *dir) {
  DAW_PROJECT *p = load(song);
  char err[512];
  if (!p) {
    return 1;
  }
  int ok = daw_project_save(p, dir, err, sizeof err);
  if (ok && import_report && import_report[0]) {
    char file[4200];
    snprintf(file, sizeof file, "%s/import.txt", dir);
    ok = daw_file_put(file, import_report, err, sizeof err);
  }
  free(import_report);
  import_report = NULL;
  if (ok) {
    printf("%s/project.json: %zu tracks\n", dir, p->n_tracks);
  } else {
    fprintf(stderr, "ctui-daw: %s\n", err);
  }
  daw_project_free(p);
  return ok ? 0 : 1;
}

static void print_chain(const DAW_CHAIN *c, int depth) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    printf("%*s%s%s\n", depth * 2, "", d->type->name,
           d->bypass ? " (off)" : "");
    for (size_t k = 0; k < d->n_chains; k++) {
      const DAW_CHAIN *ch = d->chains[k];
      printf("%*s[%s] keys %u-%u\n", depth * 2 + 2, "", ch->name,
             (unsigned)ch->key_lo, (unsigned)ch->key_hi);
      print_chain(ch, depth + 2);
    }
  }
}

static void print_tracks(const DAW_PROJECT *p, int parent, int depth) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    if (t->parent != parent) {
      continue;
    }
    size_t notes = 0;
    for (size_t c = 0; c < t->n_clips; c++) {
      notes += t->clips[c]->n_notes;
    }
    printf("%*s%s%s  vol %.3f%s  %zu notes\n", depth * 2, "",
           t->kind == DAW_TRACK_GROUP ? "group " : "", t->name,
           (double)t->chain.mixer.volume, t->chain.mixer.mute ? " muted" : "",
           notes);
    print_chain(&t->chain, depth + 1);
    if (t->kind == DAW_TRACK_GROUP) {
      print_tracks(p, (int)i, depth + 1);
    }
  }
}

static int cmd_tree(const char *path) {
  DAW_PROJECT *p = load(path);
  if (!p) {
    return 1;
  }
  printf("%u Hz, %lld ticks (%lld frames)\n", p->rate, (long long)p->length,
         (long long)daw_tempo_map_frame(&p->tempo, p->length));
  print_tracks(p, -1, 0);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof(err));
  if (pl) {
    printf("plan: %zu ops, %zu buffers, %zu instances\n", daw_plan_ops(pl),
           daw_plan_buffers(pl), daw_plan_instances(pl));
    daw_plan_free(pl);
  } else {
    printf("plan: %s\n", err);
  }
  daw_project_free(p);
  return pl ? 0 : 1;
}

/* a project's folder packed (FOLDER.tar.gz beside it, or out) */
static int cmd_pack(const char *folder, const char *out) {
  char dir[4096], pkg[4200], err[512];
  if (!daw_project_is(folder, dir, sizeof dir)) {
    fprintf(stderr, "ctui-daw: %s: not a project's folder\n", folder);
    return 1;
  }
  size_t n = strlen(dir);
  while (n > 1 && dir[n - 1] == '/') {
    dir[--n] = '\0';
  }
  snprintf(pkg, sizeof pkg, "%s", out ? out : dir);
  if (!out) {
    snprintf(pkg + n, sizeof pkg - n, ".tar.gz");
  }
  DAW_PACK_STATS st;
  if (!daw_pack_write(dir, pkg, &st, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }
  printf("%s: %zu files, %.1f MB in %.1f MB\n", pkg, st.files,
         (double)st.bytes / 1e6, (double)st.packed / 1e6);
  return 0;
}

static int cmd_unpack(const char *pkg, const char *folder) {
  char err[512];
  DAW_PACK_STATS st;
  if (!daw_pack_read(pkg, folder, &st, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }
  printf("%s: %zu files, %.1f MB\n", folder, st.files, (double)st.bytes / 1e6);
  return 0;
}

/* a keymap's regions, a line each */
static void print_keymap(const DAW_KEYMAP *k, const char *indent) {
  static const char *const LOOPS[] = {"", " one-shot", " loop",
                                      " sustain-loop"};
  for (size_t i = 0; i < k->n_regions; i++) {
    const DAW_REGION *r = &k->regions[i];
    const char *b = strrchr(r->sample->path, '/');
    printf("%skeys %3d-%-3d vel %3d-%-3d root %3d%s%s", indent, r->lokey,
           r->hikey, r->lovel, r->hivel, r->root, LOOPS[r->loop_mode],
           r->trigger == DAW_TRIGGER_RELEASE ? " release" : "");
    if (r->seq_length > 1) {
      printf(" rr %u/%u", r->seq_position, r->seq_length);
    }
    if (r->group || r->off_by) {
      printf(" group %u off_by %u", r->group, r->off_by);
    }
    printf("  %s\n", b ? b + 1 : r->sample->path);
  }
}

static int cmd_map(const char *path) {
  DAW_PROJECT *p = daw_project_new(48000);
  char err[512];
  size_t len = strlen(path), missing = 0;
  int ok;
  if (len > 4 && strcasecmp(path + len - 4, ".sfz") == 0) {
    DAW_KEYMAP *k = daw_sfz_load(p, path, 1, &missing, err, sizeof err);
    if ((ok = k != NULL)) {
      printf("%s: %zu regions, %zu samples", k->name, k->n_regions,
             p->n_samples);
      printf(missing ? ", %zu missing\n" : "\n", missing);
      print_keymap(k, "  ");
    }
  } else {
    DAW_FOLDER f;
    if ((ok = daw_folder_load(p, path, 1 << 15, &f, err, sizeof err))) {
      if (f.kind == DAW_FOLDER_INSTRUMENT) {
        printf("%s: an instrument, %zu regions, roots from %s\n", f.map->name,
               f.map->n_regions,
               f.roots_from == 's'   ? "the files' smpl chunks"
               : f.roots_from == 'y' ? "their pitch (YIN)"
                                     : "their names");
        print_keymap(f.map, "  ");
      } else {
        printf("a kit of %zu pads\n", f.n_pads);
        for (size_t i = 0; i < f.n_pads; i++) {
          printf("  pad %d: %s\n", f.pads[i].note, f.pads[i].map->name);
          print_keymap(f.pads[i].map, "    ");
        }
      }
      if (f.missing) {
        printf("%zu of %zu files wouldn't read\n", f.missing, f.files);
      }
      daw_folder_free(&f);
    }
  }
  if (!ok) {
    fprintf(stderr, "ctui-daw: %s\n", err);
  }
  daw_project_free(p);
  return ok ? 0 : 1;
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

static int cmd_render(int argc, char **argv) {
  if (argc < 2) {
    usage();
    return 2;
  }
  uint32_t tail_ms = 1000;
  DAW_WAV_FORMAT fmt = DAW_WAV_PCM16;
  int threads = -1;
  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--tail-ms") == 0 && i + 1 < argc) {
      tail_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
      threads = atoi(argv[++i]);
    } else if (strcmp(argv[i], "--float") == 0) {
      fmt = DAW_WAV_FLOAT;
    } else {
      usage();
      return 2;
    }
  }
  DAW_PROJECT *p = load(argv[0]);
  if (!p) {
    return 1;
  }
  char err[512];
  DAW_RENDER r;
  DAW_HOST host = {.pool = render_pool(threads)};
  daw_plugins_bridge(&host, 1);
  if (!daw_render_open_host(&r, p, tail_ms, &host, err, sizeof(err))) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_pool_free(host.pool);
    daw_project_free(p);
    return 1;
  }
  plugin_failed();
  DAW_WAV_WRITER *w = daw_wav_create(argv[1], p->rate, fmt, err, sizeof(err));
  if (!w) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_render_close(&r);
    daw_pool_free(host.pool);
    daw_project_free(p);
    return 1;
  }
  static float buf[4096 * 2];
  size_t n, total = 0;
  while ((n = daw_render_next(&r, buf, 4096)) > 0) {
    daw_wav_write(w, buf, n);
    total += n;
  }
  int ok = daw_wav_close(w);
  daw_render_close(&r);
  daw_pool_free(host.pool);
  if (!ok) {
    fprintf(stderr, "ctui-daw: %s: write failed\n", argv[1]);
  } else {
    printf("%s: %zu frames, %.3f s\n", argv[1], total, (double)total / p->rate);
  }
  daw_project_free(p);
  return ok ? 0 : 1;
}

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

static int64_t bar_tick(const DAW_PROJECT *p, int64_t bar) {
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

static float db(float a) { return udsp_analyze_dbfs(a); }

/* a line rewritten in place on a terminal, else a line a second */
static void status(const DAW_PROJECT *p, const DAW_ENGINE_STATE *st,
                   const DAW_DRIVER_INFO *di, DAW_METER m, int tty) {
  int64_t tick = daw_tempo_map_tick(&p->tempo, st->frame);
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&p->tempo, tick, &bar, &beat, &rest);
  double s = (double)st->frame / p->rate;
  fprintf(stderr,
          "%s%s %3lld.%lld.%03lld  %2d:%06.3f  %s%s q %u x%u  load %3.0f%%  "
          "xruns %u  L %5.1f R %5.1f dB%s",
          tty ? "\r" : "", st->playing ? ">" : "#", (long long)bar,
          (long long)beat, (long long)rest, (int)(s / 60), fmod(s, 60.0),
          st->looping ? "loop " : "", st->metronome ? "click " : "",
          di->quantum, st->threads, (double)st->load * 100.0, st->xruns,
          (double)db(m.peak[0]), (double)db(m.peak[1]), tty ? " \x1b[K" : "\n");
}

static int cmd_play(int argc, char **argv) {
  const char *driver = "pipewire";
  uint32_t quantum = 256;
  int loop_from = 0, loop_to = 0, metronome = 0, threads = -1, want_stats = 0;
  double seconds = 0;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
      threads = atoi(argv[++i]);
    } else if (strcmp(argv[i], "--stats") == 0) {
      want_stats = 1;
    } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      quantum = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--loop") == 0 && i + 1 < argc &&
               sscanf(argv[i + 1], "%d-%d", &loop_from, &loop_to) == 2) {
      i++;
    } else if (strcmp(argv[i], "--metronome") == 0) {
      metronome = 1;
    } else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc) {
      seconds = strtod(argv[++i], NULL);
    } else {
      usage();
      return 2;
    }
  }
  if (quantum < 16 || quantum > 8192) {
    fprintf(stderr, "ctui-daw: a quantum of 16 to 8192 frames\n");
    return 2;
  }
  DAW_PROJECT *p = load(argv[0]);
  if (!p) {
    return 1;
  }
  char err[256];
  DAW_ENGINE *e = daw_engine_new(p->rate);
  static DAW_HOST host;
  daw_plugins_bridge(&host, 0);
  if (e) {
    daw_engine_set_host(e, &host);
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
  /* the ops on threads (ctui-wm's notes/daw-threads.md p3): --threads
   * N all along, else up to config.json's "threads" (0 a physical core
   * each) as the song needs them, from the count it last ran on (the
   * hint, a project folder's by the folder); the song built again to run
   * on them */
  unsigned rt = 0;
  const int set =
      threads >= 0 ? threads : (int)daw_screen_config_number("threads", 0.0);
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
      fprintf(stderr, "ctui-daw: %s\n", err);
    }
    fprintf(stderr, "%u threads%s, %u workers realtime\n",
            daw_pool_threads(pool), threads >= 0 ? "" : " at most", rt);
  }

  const double cpu0 = cpu_s();
  int looping = loop_to > loop_from && loop_from >= 1;
  int64_t loop[2] = {0, p->length};
  if (looping) {
    loop[0] = bar_tick(p, loop_from);
    loop[1] = bar_tick(p, loop_to + 1);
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
      daw_engine_locate(e, bar_tick(p, bar < 1 ? 1 : bar));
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

static int cmd_screen(int argc, char **argv) {
  const char *driver = "pipewire", *song = NULL;
  uint32_t quantum = 256;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      quantum = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (argv[i][0] != '-' && !song) {
      song = argv[i];
    } else {
      usage();
      return 2;
    }
  }
  if (quantum < 16 || quantum > 8192) {
    fprintf(stderr, "ctui-daw: a quantum of 16 to 8192 frames\n");
    return 2;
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
  DAW_PROJECT *p = song ? load_head(song, DAW_SAMPLE_HEAD) : starter();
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
                        project ? dir : NULL, driver, quantum, !song);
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

static int cmd_latency(int argc, char **argv) {
  const char *driver = "pipewire", *input = NULL;
  uint32_t quantum = 256;
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    } else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      quantum = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (strcmp(argv[i], "--input") == 0 && i + 1 < argc) {
      input = argv[++i];
    } else {
      usage();
      return 2;
    }
  }
  if (quantum < 16 || quantum > 8192) {
    fprintf(stderr, "ctui-daw: a quantum of 16 to 8192 frames\n");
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
    const char *colon = strrchr(input, ':');
    snprintf(patch.name, sizeof patch.name, "%.*s",
             (int)(colon ? (size_t)(colon - input) : strlen(input)), input);
    patch.channel = colon ? (uint32_t)strtoul(colon + 1, NULL, 10) - 1 : 0;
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
  printf("offset:     %+lld frames (%+.2f ms): in ~/.config/ctui-daw/"
         "config.json, \"record_offset_ms\": %.2f\n",
         (long long)off, (double)off * ms, (double)off * ms);
  return 0;
}

/* export (d5d): the file's kind from its extension, the rest as asked */
static int cmd_export(int argc, char **argv) {
  DAW_EXPORT_SET set;
  daw_export_defaults(&set, argv[1]);
  const char *dot = strrchr(argv[1], '.');
  set.file =
      dot && !strcasecmp(dot, ".flac") ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
  int from_bar = 0, to_bar = 0, threads = -1;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--range") && i + 1 < argc &&
        sscanf(argv[i + 1], "%d-%d", &from_bar, &to_bar) == 2) {
      i++;
    } else if (!strcmp(argv[i], "--bits") && i + 1 < argc) {
      set.bits = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--rate") && i + 1 < argc) {
      set.rate = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--no-dither")) {
      set.dither = 0;
    } else if (!strcmp(argv[i], "--peak") && i + 1 < argc) {
      set.norm = DAW_NORM_PEAK;
      set.target = strtof(argv[++i], NULL);
    } else if (!strcmp(argv[i], "--lufs") && i + 1 < argc) {
      set.norm = DAW_NORM_LUFS;
      set.target = strtof(argv[++i], NULL);
    } else if (!strcmp(argv[i], "--stems")) {
      set.stems = 1;
    } else if (!strcmp(argv[i], "--tail-ms") && i + 1 < argc) {
      set.tail_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
      threads = atoi(argv[++i]);
    } else {
      usage();
      return 2;
    }
  }
  DAW_PROJECT *p = load(argv[0]);
  if (!p) {
    return 1;
  }
  if (to_bar > from_bar && from_bar >= 1) {
    set.from = bar_tick(p, from_bar);
    set.to = bar_tick(p, to_bar);
  }
  char err[512];
  DAW_HOST host = {.pool = render_pool(threads)};
  daw_plugins_bridge(&host, 1);
  DAW_EXPORT *x = daw_export_open(p, &set, &host, err, sizeof err);
  int r = x ? 1 : -1;
  while (r > 0) {
    r = daw_export_step(x, 4096, err, sizeof err);
  }
  plugin_failed();
  if (r < 0) {
    fprintf(stderr, "ctui-daw: %s\n", err);
  } else {
    for (size_t k = 0; k < daw_export_count(x); k++) {
      int capped;
      const float g = daw_export_gain(x, k, &capped);
      if (set.norm != DAW_NORM_OFF) {
        printf("%s (%+.2f dB%s)\n", daw_export_file(x, k), g,
               capped ? ", held under 0 dBFS" : "");
      } else {
        printf("%s\n", daw_export_file(x, k));
      }
    }
  }
  daw_export_close(x);
  daw_pool_free(host.pool);
  daw_project_free(p);
  return r < 0 ? 1 : 0;
}

static double secs(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + t.tv_nsec / 1e9;
}

/* a class through the bridge, offline: 2 s of 1024-frame blocks -- an
 * instrument a C4 for the first second, an effect a sweep at -12 dBFS
 * -- and what came out */
static int try_plugin(const DAW_VST3_BUNDLE *b, const DAW_VST3_CLASS *c,
                      const char *helper) {
  DAW_DEVICE_TYPE *t = daw_vst3_type_new(b, c);
  if (!t) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name,
            c->error ? c->error : "out of memory");
    return 1;
  }
  DAW_VST3_HOST vh = {.offline = 1};
  snprintf(vh.helper, sizeof vh.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &vh};
  const uint32_t rate = 48000, block = 1024, blocks = 2 * rate / block;
  DAW_SETUP su = {rate, DAW_MAX_BLOCK, &host, t, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  double t0 = secs();
  t->init(st, &su, NULL);
  double load = secs() - t0;
  DAW_BRIDGE *br = daw_bridge_of(st);
  if (!br) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name, vh.error);
    free(st);
    daw_vst3_type_free(t);
    return 1;
  }
  /* its own patch as it loads (ParameterInfo's defaults aren't it),
   * read back and sent again, every parameter: as a project's device
   * will be */
  float *plain = calloc(t->n_params ? t->n_params : 1, sizeof(float));
  int back = plain && daw_vst3_bridge_get_params(br, t, plain);
  for (uint32_t i = 0; back && i < t->n_params; i++) {
    t->set_param(st, i, plain[i]);
  }
  free(plain);
  printf("%s: loaded in %.0f ms; %u in / %u out buses (", c->name, load * 1e3,
         br->shm->n_in, br->shm->n_out);
  for (uint32_t k = 0; k < br->shm->n_in; k++) {
    printf("%s%u", k ? " " : "in ", br->shm->in_ch[k]);
  }
  for (uint32_t k = 0; k < br->shm->n_out; k++) {
    printf("%s%u", k ? " " : (br->shm->n_in ? ", out " : "out "),
           br->shm->out_ch[k]);
  }
  printf(" channels), latency %u, tail %u; %u parameters %s\n", t->latency(st),
         t->tail(st), t->n_params,
         back ? "read back and sent" : "not read back");
  static float io[DAW_MAX_BLOCK * 2];
  double worst = 0, sum = 0, peak = 0, sq = 0;
  DAW_TRANSPORT tr = {rate, 1, 0, 0.0, 120.0, 4, 0, 0,
                      0,    0, 4, 0.0, NULL,  0, 0};
  double phase = 0;
  for (uint32_t k = 0; k < blocks; k++) {
    DAW_NOTE_AT n[1] = {{0, {k == 0 ? 1 : 0, 60, 0.8f}}};
    uint32_t nn =
        t->role == DAW_ROLE_INSTRUMENT && (k == 0 || k == rate / block);
    for (uint32_t i = 0; i < block; i++) {
      /* a sweep 100 Hz .. 10 kHz over the two seconds */
      double f = 100 * pow(100, (double)(k * block + i) / (blocks * block));
      phase += 2 * M_PI * f / rate;
      io[i * 2] = io[i * 2 + 1] =
          t->role == DAW_ROLE_INSTRUMENT ? 0 : 0.25f * (float)sin(phase);
    }
    tr.frame = (int64_t)k * block;
    tr.beat = tr.frame * 2.0 / rate;
    DAW_PROCESS p = {io, block, n, nn, NULL, 0, &tr, NULL, 0, NULL, 0, NULL};
    double b0 = secs();
    t->process(st, &p);
    double took = secs() - b0;
    sum += took;
    worst = took > worst ? took : worst;
    for (uint32_t i = 0; i < block * 2; i++) {
      double x = fabs(io[i]);
      peak = x > peak ? x : peak;
      sq += x * x;
    }
  }
  printf("  %u blocks of %u: %.3f ms each, %.3f at most (the block is %.1f "
         "ms); %u late%s\n",
         blocks, block, sum / blocks * 1e3, worst * 1e3, block * 1e3 / rate,
         br->late, br->dead ? ", its helper gone" : "");
  printf("  peak %.1f dBFS, RMS %.1f dBFS\n",
         peak > 0 ? 20 * log10(peak) : -INFINITY,
         sq > 0 ? 10 * log10(sq / (blocks * block * 2)) : -INFINITY);
  void *blob = NULL;
  size_t len = 0;
  double s0 = secs();
  if (daw_vst3_bridge_get_state(br, &blob, &len)) {
    printf("  its state: %zu bytes in %.2f ms\n", len, (secs() - s0) * 1e3);
  }
  free(blob);
  /* every parameter's text once (the panel's, the lanes'): one round
   * trip each */
  char text[64];
  s0 = secs();
  for (uint32_t i = 0; i < t->n_params; i++) {
    daw_vst3_bridge_text(br, t, i, 0.5f, text, sizeof text);
  }
  if (t->n_params) {
    printf("  its texts: %.3f ms each\n", (secs() - s0) * 1e3 / t->n_params);
  }
  t->fini(st);
  free(st);
  daw_vst3_type_free(t);
  return 0;
}

/* a class's own editor in its window (d6d) until it's closed or secs
 * have gone, its size and what its helper told */
static int editor_plugin(const DAW_VST3_BUNDLE *b, const DAW_VST3_CLASS *c,
                         const char *helper, double secs_max) {
  DAW_DEVICE_TYPE *t = daw_vst3_type_new(b, c);
  if (!t) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name,
            c->error ? c->error : "out of memory");
    return 1;
  }
  DAW_VST3_HOST vh = {.offline = 1};
  snprintf(vh.helper, sizeof vh.helper, "%s", helper);
  DAW_HOST host = {.bridge_open = daw_vst3_bridge_open,
                   .bridge_close = daw_vst3_bridge_close,
                   .bridge_user = &vh};
  DAW_SETUP su = {48000, DAW_MAX_BLOCK, &host, t, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  t->init(st, &su, NULL);
  DAW_BRIDGE *br = daw_bridge_of(st);
  char err[256];
  int w = 0, h = 0, r = 1;
  uint32_t win = 0;
  double t0 = secs();
  if (!br) {
    fprintf(stderr, "ctui-daw: %s: %s\n", c->name, vh.error);
  } else if (!daw_vst3_bridge_editor(br, 1, c->name, &w, &h, &win, err,
                                     sizeof err)) {
    fprintf(stderr, "ctui-daw: %s: no editor: %s\n", c->name, err);
  } else {
    printf("%s: its editor shown in %.0f ms, %d x %d (X window 0x%x)\n",
           c->name, (secs() - t0) * 1e3, w, h, win);
    fflush(stdout);
    r = 0;
    while (secs() - t0 < secs_max && daw_vst3_bridge_editor_shown(br)) {
      DAW_VST3_EVENT ev[16];
      int n = daw_vst3_bridge_events(br, ev, 16);
      for (int k = 0; k < n; k++) {
        printf("  told: %u (id %u, %g)\n", ev[k].kind, ev[k].id, ev[k].value);
      }
      if (br->dead || daw_vst3_bridge_pid(br) <= 0) {
        break;
      }
      nanosleep(&(struct timespec){0, 50000000}, NULL);
    }
    printf("  %s after %.1f s\n",
           daw_vst3_bridge_editor_shown(br) ? "closed" : "closed by its window",
           secs() - t0);
  }
  t->fini(st);
  free(st);
  daw_vst3_type_free(t);
  return r;
}

/* the VST3 plugins found, each bundle scanned by the helper unless the
 * cache has it as it is (--rescan: none from the cache); --try one,
 * --editor one's editor */
static int cmd_plugins(int argc, char **argv) {
  int rescan = argc == 1 && strcmp(argv[0], "--rescan") == 0;
  const char *try = argc == 2 && strcmp(argv[0], "--try") == 0 ? argv[1] : NULL;
  const char *edit =
      (argc == 2 || argc == 3) && strcmp(argv[0], "--editor") == 0 ? argv[1]
                                                                   : NULL;
  const double edit_secs = argc == 3 && edit ? atof(argv[2]) : 600;
  if (edit) {
    try = edit;
  }
  if ((argc == 1 && !rescan) || (argc == 2 && !try) || (argc == 3 && !edit) ||
      argc > 3) {
    usage();
    return 2;
  }
  char helper[4096], cache[4096];
  if (!daw_vst3_helper_path(helper, sizeof helper)) {
    fprintf(stderr, "ctui-daw: no ctui-daw-vst3 beside ctui-daw "
                    "($CTUI_DAW_VST3 names another)\n");
    return 1;
  }
  DAW_VST3_SCAN_OPTS o = {.helper = helper};
  if (daw_vst3_cache_path(cache, sizeof cache)) {
    o.cache = cache;
    if (rescan) {
      unlink(cache);
    }
  }
  char **dirs = daw_vst3_search_paths();
  char **bundles = daw_vst3_find((const char *const *)dirs);
  DAW_VST3_PLUGINS p;
  uint32_t scanned = 0;
  int ok =
      daw_vst3_scan_bundles(&p, (const char *const *)bundles, &o, &scanned);
  if (try) {
    int r = 1, found = 0;
    for (uint32_t i = 0; ok && i < p.n && !found; i++) {
      for (uint32_t k = 0; k < p.bundles[i].n_classes && !found; k++) {
        const DAW_VST3_CLASS *c = &p.bundles[i].classes[k];
        if (strcmp(c->cid, try) == 0 || strcasecmp(c->name, try) == 0) {
          found = 1;
          r = edit ? editor_plugin(&p.bundles[i], c, helper, edit_secs)
                   : try_plugin(&p.bundles[i], c, helper);
        }
      }
    }
    if (!found) {
      fprintf(stderr, "ctui-daw: no plugin %s\n", try);
    }
    daw_vst3_plugins_free(&p);
    daw_vst3_list_free(bundles);
    daw_vst3_list_free(dirs);
    return r;
  }
  for (uint32_t i = 0; ok && i < p.n; i++) {
    const DAW_VST3_BUNDLE *b = &p.bundles[i];
    printf("%s%s%s\n", b->path, b->error ? ": " : "", b->error ? b->error : "");
    for (uint32_t k = 0; k < b->n_classes; k++) {
      const DAW_VST3_CLASS *c = &b->classes[k];
      if (c->error) {
        printf("  %s: %s\n", c->name, c->error);
        continue;
      }
      /* a class without a vendor of its own has the factory's (Serum 2) */
      printf("  %s (%s, %s) -- %s, %u parameters, %u in / %u out", c->name,
             c->instrument ? "instrument" : "effect",
             c->vendor && *c->vendor ? c->vendor
             : b->vendor             ? b->vendor
                                     : "",
             c->sub, c->n_params, c->n_inputs, c->n_outputs);
      /* its IMidiMapping (channel 1's): the controllers it takes */
      uint32_t ccs = 0;
      int wheel = 0, bend = 0, pressure = 0;
      for (uint32_t m = 0; m < c->n_midi; m++) {
        if (c->midi[m].channel == 0) {
          ccs += c->midi[m].controller < 128;
          wheel |= c->midi[m].controller == 1;
          bend |= c->midi[m].controller == DAW_CTL_BEND;
          pressure |= c->midi[m].controller == DAW_CTL_PRESSURE;
        }
      }
      if (c->n_midi) {
        printf("; MIDI: %u CCs%s%s%s", ccs, wheel ? ", the wheel" : "",
               bend ? ", bend" : "", pressure ? ", pressure" : "");
      }
      printf("\n");
    }
  }
  fprintf(stderr, "%u bundles, %u scanned now%s%s\n", ok ? p.n : 0, scanned,
          o.cache ? ", the rest from " : "", o.cache ? o.cache : "");
  daw_vst3_plugins_free(&p);
  daw_vst3_list_free(bundles);
  daw_vst3_list_free(dirs);
  return ok ? 0 : 1;
}

static int run(int argc, char **argv) {
  if (argc >= 2 &&
      (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
    usage();
    return 0;
  }
  if (argc >= 3 && strcmp(argv[1], "render") == 0) {
    return cmd_render(argc - 2, argv + 2);
  }
  if (argc >= 4 && strcmp(argv[1], "export") == 0) {
    return cmd_export(argc - 2, argv + 2);
  }
  if (argc == 2 && strcmp(argv[1], "impulses") == 0) {
    char dir[4096], err[512];
    if (!daw_impulses_dir(dir, sizeof dir)) {
      fprintf(stderr, "ctui-daw: no home to put them in\n");
      return 1;
    }
    int n = daw_impulses_make(dir, err, sizeof err);
    if (n < 0) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return 1;
    }
    printf("%s: %d written, %zu in the factory set\n", dir, n,
           daw_irgen_count());
    return 0;
  }
  if (argc >= 2 && strcmp(argv[1], "latency") == 0) {
    return cmd_latency(argc - 2, argv + 2);
  }
  if (argc >= 3 && strcmp(argv[1], "play") == 0) {
    return cmd_play(argc - 2, argv + 2);
  }
  if (argc == 3 && strcmp(argv[1], "tree") == 0) {
    return cmd_tree(argv[2]);
  }
  if (argc == 3 && strcmp(argv[1], "map") == 0) {
    return cmd_map(argv[2]);
  }
  if ((argc == 3 || argc == 4) && strcmp(argv[1], "pack") == 0) {
    return cmd_pack(argv[2], argc == 4 ? argv[3] : NULL);
  }
  if (argc == 4 && strcmp(argv[1], "unpack") == 0) {
    return cmd_unpack(argv[2], argv[3]);
  }
  if (argc == 6 && strcmp(argv[1], "import") == 0 &&
      strcmp(argv[2], "--map") == 0 && daw_flp_is(argv[4])) {
    import_map = argv[3];
    return cmd_save(argv[4], argv[5]);
  }
  if (argc == 5 && strcmp(argv[1], "import") == 0 &&
      strcmp(argv[2], "--keep-plugins") == 0 && daw_flp_is(argv[3])) {
    import_flags = DAW_FLP_KEEP_PLUGINS;
    return cmd_save(argv[3], argv[4]);
  }
  if (argc == 4 && (strcmp(argv[1], "save") == 0 ||
                    (strcmp(argv[1], "import") == 0 &&
                     (daw_dawproject_is(argv[2]) || daw_flp_is(argv[2]))))) {
    return cmd_save(argv[2], argv[3]);
  }
  if (argc >= 2 &&
      (strcmp(argv[1], "render") == 0 || strcmp(argv[1], "play") == 0 ||
       strcmp(argv[1], "tree") == 0 || strcmp(argv[1], "map") == 0 ||
       strcmp(argv[1], "save") == 0 || strcmp(argv[1], "import") == 0 ||
       strcmp(argv[1], "pack") == 0 || strcmp(argv[1], "unpack") == 0)) {
    usage();
    return 2;
  }
  return cmd_screen(argc - 1, argv + 1);
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "plugins") == 0) {
    return cmd_plugins(argc - 2, argv + 2);
  }
  /* the cache's plugins known before a project naming them loads (the
   * screen scans the rest behind) */
  daw_plugins_init();
  int r = run(argc, argv);
  daw_plugins_fini();
  return r;
}
