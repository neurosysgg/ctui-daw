#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/model.h"
#include "engine/plan.h"
#include "engine/render.h"
#include "import/utrk.h"
#include "io/wav.h"

/* ctui-daw's command line (d0: no screen yet). */

static void usage(void) {
  fputs("usage: ctui-daw render SONG.utrk OUT.wav [--tail-ms N] [--float]\n"
        "       ctui-daw tree SONG.utrk\n",
        stderr);
}

static DAW_PROJECT *load(const char *path) {
  char err[512], warn[2048];
  DAW_PROJECT *p = daw_utrk_import(path, err, sizeof(err), warn, sizeof(warn));
  if (!p) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return NULL;
  }
  if (warn[0]) {
    fprintf(stderr, "%s", warn);
  }
  return p;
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
         (long long)daw_tempo_frame(p->tempo, p->length));
  print_tracks(p, -1, 0);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, err, sizeof(err));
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

static int cmd_render(int argc, char **argv) {
  if (argc < 2) {
    usage();
    return 2;
  }
  uint32_t tail_ms = 1000;
  DAW_WAV_FORMAT fmt = DAW_WAV_PCM16;
  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--tail-ms") == 0 && i + 1 < argc) {
      tail_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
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
  if (!daw_render_open(&r, p, tail_ms, err, sizeof(err))) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_project_free(p);
    return 1;
  }
  DAW_WAV_WRITER *w = daw_wav_create(argv[1], p->rate, fmt, err, sizeof(err));
  if (!w) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    daw_render_close(&r);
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
  if (!ok) {
    fprintf(stderr, "ctui-daw: %s: write failed\n", argv[1]);
  } else {
    printf("%s: %zu frames, %.3f s\n", argv[1], total, (double)total / p->rate);
  }
  daw_project_free(p);
  return ok ? 0 : 1;
}

int main(int argc, char **argv) {
  if (argc >= 3 && strcmp(argv[1], "render") == 0) {
    return cmd_render(argc - 2, argv + 2);
  }
  if (argc == 3 && strcmp(argv[1], "tree") == 0) {
    return cmd_tree(argv[2]);
  }
  usage();
  return 2;
}
