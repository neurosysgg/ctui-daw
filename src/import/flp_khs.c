/* A Kilohearts plugin in an FL project (ctui-wm's notes/vst-replace.md
 * v2, v3): its VST3 component state read (khs.c) and made one of our
 * devices where we have one (khs_build.c) -- remembered as made ours, so
 * its automation (by Kilohearts' VST3 indices, unknown) is reported, not
 * laid on the wrong parameter; else what it holds reported (the module,
 * a Multipass' / Snap Heap's unknown snap-ins, nested ones through) and
 * it stays a placeholder, its state kept. */

#include "flp_internal.h"

#include "khs.h"
#include "khs_build.h"

#include <stdio.h>
#include <string.h>

/* a container's snap-ins we don't know, reported under name */
static void unknown_inside(FLP_BUILD *b, const char *name,
                           const CTUI_JSON *model) {
  for (size_t l = 0; l < daw_khs_lanes(model); l++) {
    const CTUI_JSON *lane = daw_khs_lane(model, l);
    for (size_t i = 0; i < daw_khs_snapins(lane); i++) {
      const CTUI_JSON *proxy, *m = daw_khs_snapin(lane, i, &proxy);
      const char *type = m ? daw_khs_str(m, "$type", "") : "";
      const DAW_KHS_MODULE *mod = daw_khs_module(type);
      if (!mod) {
        daw_flp_report(b->doc, "%s (Kilohearts): an unknown snap-in (%s)", name,
                       type[0] ? type : "unreadable");
      } else if (mod->kind == DAW_KHS_CONTAINER) {
        unknown_inside(b, name, m);
      }
    }
  }
}

static void to_report(void *user, const char *line) {
  daw_flp_report(user, "%s", line);
}

/* the import's hooks behind the builder's (files: DAW_FLP_FILES) */
static DAW_SAMPLE *impulse(void *files, DAW_PROJECT *p, const char *path,
                           int factory, char *err, size_t errlen) {
  const DAW_FLP_FILES *f = files;
  return f->impulse(f->user, p, path, factory, err, errlen);
}

static char *keep(void *files, const char *name, const void *data, size_t len) {
  const DAW_FLP_FILES *f = files;
  return f->state(f->user, name, data, len);
}

int daw_flp_khs(FLP_BUILD *b, DAW_CHAIN *ch, const char *name, const uint8_t *p,
                size_t n) {
  DAW_KHS k;
  char err[256];
  if (!daw_khs_read(&k, p, n, err, sizeof err)) {
    daw_flp_report(b->doc, "%s (Kilohearts): its state unreadable (%s)", name,
                   err);
    return 0;
  }
  const DAW_KHS_MODULE *mod = daw_khs_module(k.type);
  const DAW_FLP_FILES *f = b->files;
  const int files = f && f->impulse && f->state;
  DAW_KHS_BUILD kb = {name,
                      to_report,
                      b->doc,
                      0,
                      NULL,
                      b->p,
                      &k,
                      files ? impulse : NULL,
                      files ? keep : NULL,
                      (void *)f};
  DAW_DEVICE *d = mod && mod->kind == DAW_KHS_EFFECT
                      ? daw_khs_build(&kb, ch, k.model)
                      : NULL;
  if (kb.failed) {
    daw_flp_failed(b);
  }
  if (d) {
    daw_flp_native(b, d, FLP_NATIVE_KHS);
    daw_flp_report(b->doc, "%s (Kilohearts' %s): %s", name, mod->name,
                   kb.made ? kb.made : d->type->name);
  } else if (!mod) {
    daw_flp_report(b->doc, "%s (Kilohearts): an unknown module (%s)", name,
                   k.type[0] ? k.type : "no type");
  } else if (daw_khs_buildable(k.type)) {
    daw_flp_report(b->doc, "%s (Kilohearts' %s): a placeholder", name,
                   mod->name);
  } else {
    if (mod->kind == DAW_KHS_CONTAINER) {
      unknown_inside(b, name, k.model);
    }
    daw_flp_report(b->doc,
                   "%s (Kilohearts' %s): none of our devices for it yet: a "
                   "placeholder",
                   name, mod->name);
  }
  daw_khs_free(&k);
  return d != NULL;
}
