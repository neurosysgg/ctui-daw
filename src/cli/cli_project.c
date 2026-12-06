#define _GNU_SOURCE

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "engine/plan/plan.h"
#include "import/audio_clip.h"
#include "import/dawproject/dawproject.h"
#include "import/files.h"
#include "import/flp/flp.h"
#include "import/folder.h"
#include "import/library.h"
#include "import/pack.h"
#include "import/preset.h"
#include "import/project.h"
#include "import/sfz/sfz.h"
#include "import/smf/smf.h"
#include "import/utrk.h"
#include "io/plugins/plugins.h"
#include "io/tonal_src.h"
#include "ui/projects.h"
#include "ui/screen/screen.h"

/* the project's commands: save, import, tree, pack, unpack, map, and the
 * loading they and the others share */

/* the last import's report (save writes it as import.txt) */
static char *import_report;
/* an FL project's import flags (DAW_FLP_KEEP_PLUGINS, DAW_FLP_LIVE) */
unsigned daw_cli_import_flags;
/* import --map FILE: where an FL project's map goes (flp.h) */
const char *daw_cli_import_map;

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
      flp ? daw_flp_import_map(path, 48000, work, cache, head,
                               daw_cli_import_flags, &report,
                               daw_cli_import_map ? &map : NULL, err, errlen)
          : daw_dawproject_import(path, 48000, work, cache, head, &report, err,
                                  errlen);
  if (report && report[0]) {
    fprintf(stderr, "%s: what didn't come across:\n%s", path, report);
  }
  if (map) {
    char why[512];
    if (!daw_file_put(daw_cli_import_map, map, why, sizeof why)) {
      fprintf(stderr, "ctui-daw: %s\n", why);
    }
    free(map);
  }
  free(import_report);
  import_report = report;
  return p;
}

/* a project's folder, a .dawproject, an FL project, a MIDI file or a .utrk;
 * samples' heads of head frames (0: whole) */
static char load_warn[8192];

const char *daw_cli_load_warnings(void) { return load_warn; }

DAW_PROJECT *daw_cli_load_head(const char *path, uint64_t head) {
  char err[512], dir[4096];
  char *warn = load_warn;
  const size_t warnlen = sizeof load_warn;
  warn[0] = '\0';
  if (daw_pack_is(path)) { /* unpacked into the cache, read from there */
    if (!daw_pack_unpacked(path, dir, sizeof dir, err, sizeof err)) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return NULL;
    }
    path = dir;
  }
  DAW_PROJECT *p =
      daw_project_is(path, dir, sizeof dir)
          ? daw_project_load(path, head, err, sizeof err, warn, warnlen)
      : daw_dawproject_is(path) ? imported(path, 0, head, err, sizeof err)
      : daw_flp_is(path)        ? imported(path, 1, head, err, sizeof err)
      : daw_smf_is(path)
          ? daw_smf_import(path, 48000, err, sizeof err, warn, warnlen)
          : daw_utrk_import(path, err, sizeof(err), warn, warnlen);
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

DAW_PROJECT *daw_cli_load(const char *path) {
  return daw_cli_load_head(path, 0);
}

DAW_PROJECT *daw_cli_load_played(const char *path) {
  DAW_PROJECT *p = daw_cli_load(path);
  char err[512];
  if (p && !daw_tonal_make_all(p, err, sizeof err)) {
    fprintf(stderr, "warning: %s (it plays Re-Pitch)\n", err);
  }
  return p;
}

int daw_cli_cmd_save(const char *song, const char *dir) {
  DAW_PROJECT *p = daw_cli_load(song);
  char err[512];
  if (!p) {
    return 1;
  }
  int ok = daw_project_save(p, dir, err, sizeof err);
  /* a MIDI file's warnings are its report (m6) */
  const char *report = import_report && import_report[0]  ? import_report
                       : daw_smf_is(song) && load_warn[0] ? load_warn
                                                          : NULL;
  if (ok && report) {
    char file[4200];
    snprintf(file, sizeof file, "%s/import.txt", dir);
    ok = daw_file_put(file, report, err, sizeof err);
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

int daw_cli_cmd_tree(const char *path) {
  DAW_PROJECT *p = daw_cli_load(path);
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
int daw_cli_cmd_pack(const char *folder, const char *out) {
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

/* FROM's tracks (argv[2..], by index or name) into FOLDER's project
 * (argv[0]), saved: the library's l1 from the command line */
int daw_cli_cmd_take(int argc, char **argv) {
  char from[4096], err[512], warn[4096];
  if (!daw_project_is(argv[1], from, sizeof from)) {
    fprintf(stderr, "ctui-daw: %s: not a project's folder\n", argv[1]);
    return 1;
  }
  DAW_OUTLINE_ITEM *it;
  size_t n_it;
  if (!daw_project_outline(from, "", &it, &n_it, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }
  size_t which[256], n = 0;
  int ok = 1;
  for (int i = 2; ok && i < argc && n < 256; i++) {
    char *end;
    const long v = strtol(argv[i], &end, 10);
    size_t k = 0;
    while (k < n_it && (it[k].index < 0 || strcmp(it[k].name, argv[i]))) {
      k++;
    }
    if (k < n_it) {
      which[n++] = (size_t)it[k].index;
    } else if (!*end && end != argv[i] && v >= 0) {
      which[n++] = (size_t)v;
    } else {
      fprintf(stderr, "ctui-daw: no track %s in %s\n", argv[i], from);
      ok = 0;
    }
  }
  daw_project_outline_free(it, n_it);
  DAW_PROJECT *p = ok ? daw_cli_load(argv[0]) : NULL;
  if (!p) {
    return 1;
  }
  DAW_TRACK **added;
  const int got = daw_project_import(p, from, which, n, 0, &added, err,
                                     sizeof err, warn, sizeof warn);
  ok = got > 0 && daw_project_save(p, argv[0], err, sizeof err);
  if (ok) {
    for (int i = 0; i < got; i++) {
      printf("%s\n", added[i]->name);
    }
    printf("%d tracks into %s\n%s", got, argv[0], warn);
  } else {
    fprintf(stderr, "ctui-daw: %s\n", got ? err : "nothing to take");
  }
  free(added);
  daw_project_free(p);
  return ok ? 0 : 1;
}

int daw_cli_cmd_unpack(const char *pkg, const char *folder) {
  char err[512];
  DAW_PACK_STATS st;
  if (!daw_pack_read(pkg, folder, &st, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }
  printf("%s: %zu files, %.1f MB\n", folder, st.files, (double)st.bytes / 1e6);
  if (st.skipped) {
    fprintf(stderr, "ctui-daw: %zu links or devices in it left out\n",
            st.skipped);
  }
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

int daw_cli_cmd_map(const char *path) {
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

/* `library scan|list [--kind tracks|racks|devices|runs] [ROOT]`, `library save
 * N NAME [ROOT]`: the projects' recurring chains (import/library.h) */
int daw_cli_cmd_library(int argc, char **argv) {
  const char *cmd = argv[0], *root_arg = NULL, *name = NULL;
  int kind = -1, pick = -1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--kind") && i + 1 < argc) {
      const char *k = argv[++i];
      kind = !strcmp(k, "tracks")    ? DAW_LIB_TRACK
             : !strcmp(k, "racks")   ? DAW_LIB_RACK
             : !strcmp(k, "devices") ? DAW_LIB_DEVICE
             : !strcmp(k, "runs")    ? DAW_LIB_RUN
                                     : -1;
    } else if (!strcmp(cmd, "save") && pick < 0) {
      pick = atoi(argv[i]);
    } else if (!strcmp(cmd, "save") && !name) {
      name = argv[i];
    } else {
      root_arg = argv[i];
    }
  }
  char root[4096], cache[4096], err[512];
  if (root_arg) {
    daw_projects_root(root_arg, root, sizeof root);
  } else {
    daw_screen_projects_root(root, sizeof root);
  }
  const int cached = daw_library_cache(cache, sizeof cache);
  DAW_LIBRARY *l =
      daw_library_scan(root, cached ? cache : NULL, err, sizeof err);
  if (!l) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }
  int code = 0;
  if (!strcmp(cmd, "scan")) {
    printf("%zu projects (%zu read), %zu candidates\n", l->projects, l->read,
           l->n);
  } else if (!strcmp(cmd, "list")) {
    static const char *const KIND[] = {"track", "rack", "device", "run"};
    size_t rank = 0;
    for (size_t i = 0; i < l->n; i++) {
      const DAW_LIB_CANDIDATE *c = &l->c[i];
      if (kind < 0 || (int)c->kind == kind) {
        printf("%4zu  %-6s %3zu projects %3zu variants %3d devices  %s%s%s\n",
               ++rank, KIND[c->kind], c->n_projects, c->n_variants, c->devices,
               c->name, c->type ? " · " : "", c->type ? c->type : "");
      }
    }
  } else {
    /* save: the N-th of `list` (of its --kind) */
    const DAW_LIB_CANDIDATE *c = NULL;
    int rank = 0;
    for (size_t i = 0; i < l->n && !c; i++) {
      c = (kind < 0 || (int)l->c[i].kind == kind) && ++rank == pick ? &l->c[i]
                                                                    : NULL;
    }
    char dir[2048], path[4096], warn[2048];
    DAW_LIB_VARY v;
    if (!c || !name) {
      fprintf(stderr, "ctui-daw: no candidate %d\n", pick);
      code = 1;
    } else if (!daw_preset_dir(dir, sizeof dir)) {
      fprintf(stderr, "ctui-daw: no home to save presets in\n");
      code = 1;
    } else if (!daw_library_vary(c, &v, err, sizeof err)) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      code = 1;
    } else {
      for (size_t i = 0; i < v.n; i++) {
        printf("macro %zu  %s: %zu parameter%s%s, %zu of its uses off the "
               "common value\n",
               i + 1, v.m[i].name, v.m[i].n_targets,
               v.m[i].n_targets == 1 ? "" : "s", v.m[i].pitch ? ", notes" : "",
               v.m[i].spread);
      }
      if (daw_library_save(c, &v, dir, name, path, sizeof path, err, sizeof err,
                           warn, sizeof warn)) {
        printf("%s%s\n", warn, path);
      } else {
        fprintf(stderr, "ctui-daw: %s\n", err);
        code = 1;
      }
      daw_library_vary_free(&v);
    }
  }
  daw_library_free(l);
  return code;
}

/* KEY=VALUE's field (daw_info_key's), -1 not one; *value after the '=' */
int daw_cli_info_pair(const char *arg, const char **value) {
  const char *eq = strchr(arg, '=');
  for (int i = 0; eq && i < DAW_INFO_FIELDS; i++) {
    const char *key = daw_info_key((DAW_INFO)i);
    if (strlen(key) == (size_t)(eq - arg) && !strncmp(arg, key, strlen(key))) {
      *value = eq + 1;
      return i;
    }
  }
  return -1;
}

/* the song's info printed, a line a field set; with KEY=VALUEs (an empty
 * value unsets) those set and the project (a folder) saved in place */
int daw_cli_cmd_info(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    const char *v;
    if (daw_cli_info_pair(argv[i], &v) < 0) {
      fprintf(stderr, "ctui-daw: not KEY=VALUE with KEY one of");
      for (int k = 0; k < DAW_INFO_FIELDS; k++) {
        fprintf(stderr, " %s", daw_info_key((DAW_INFO)k));
      }
      fprintf(stderr, ": %s\n", argv[i]);
      return 2;
    }
  }
  char file[4200];
  snprintf(file, sizeof file, "%s/project.json", argv[0]);
  struct stat st;
  if (argc > 1 && stat(file, &st)) {
    fprintf(stderr, "ctui-daw: %s: not a project's folder (import it first)\n",
            argv[0]);
    return 1;
  }
  DAW_PROJECT *p = daw_cli_load(argv[0]);
  if (!p) {
    return 1;
  }
  int ok = 1;
  for (int i = 1; ok && i < argc; i++) {
    const char *v = NULL;
    const int f = daw_cli_info_pair(argv[i], &v);
    ok = f < 0 || daw_project_set_info(p, (DAW_INFO)f, v);
  }
  char err[512] = "out of memory";
  if (ok && argc > 1) {
    ok = daw_project_save(p, argv[0], err, sizeof err);
  }
  if (!ok) {
    fprintf(stderr, "ctui-daw: %s\n", err);
  }
  for (int i = 0; ok && i < DAW_INFO_FIELDS; i++) {
    if (p->info[i]) {
      printf("%s: %s\n", daw_info_key((DAW_INFO)i), p->info[i]);
    }
  }
  daw_project_free(p);
  return ok ? 0 : 1;
}
