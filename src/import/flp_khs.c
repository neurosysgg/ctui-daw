/* A Kilohearts plugin in an FL project (ctui-wm's notes/vst-replace.md
 * v2): its VST3 component state read (khs.c) and what it holds reported
 * -- the module, and inside a Multipass / Snap Heap every snap-in, nested
 * containers through. Nothing is made of it yet (v3 maps the modules
 * onto our devices): the plugin stays a placeholder, its state kept. */

#include "flp_internal.h"

#include "khs.h"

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

int daw_flp_khs(FLP_BUILD *b, DAW_CHAIN *ch, const char *name, const uint8_t *p,
                size_t n) {
  (void)ch;
  DAW_KHS k;
  char err[256];
  if (!daw_khs_read(&k, p, n, err, sizeof err)) {
    daw_flp_report(b->doc, "%s (Kilohearts): its state unreadable (%s)", name,
                   err);
    return 0;
  }
  const DAW_KHS_MODULE *mod = daw_khs_module(k.type);
  if (!mod) {
    daw_flp_report(b->doc, "%s (Kilohearts): an unknown module (%s)", name,
                   k.type[0] ? k.type : "no type");
  } else {
    if (mod->kind == DAW_KHS_CONTAINER) {
      unknown_inside(b, name, k.model);
    }
    daw_flp_report(b->doc,
                   "%s (Kilohearts' %s): its state read, none of our devices "
                   "for it yet",
                   name, mod->name);
  }
  daw_khs_free(&k);
  return 0;
}
