/* A Kilohearts plugin in an FL project (notes/vst-replace.md
 * v2, v3): its VST3 component state read (khs.c) and made one of our
 * devices where we have one (khs_build.c) -- remembered as made ours, so
 * its automation (by Kilohearts' VST3 indices, unknown) is reported, not
 * laid on the wrong parameter -- a Multipass or Snap Heap a rack of ours
 * (v4a), what's inside we've no device for placeholders in it --; else
 * the module reported, and it stays a placeholder, its state kept. */

#include "flp_internal.h"

#include "import/khs/khs.h"
#include "import/khs/khs_build.h"

#include <stdio.h>
#include <string.h>

static void to_report(void *user, const char *line) {
  daw_flp_report(user, "%s", line);
}

/* the import's hooks behind the builder's (files: DAW_FLP_FILES) */
static DAW_SAMPLE *impulse(void *files, DAW_PROJECT *project, const char *path,
                           int factory, char *err, size_t errlen) {
  const DAW_FLP_FILES *other_files = files;
  return other_files->impulse(other_files->user, project, path, factory, err,
                              errlen);
}

static char *keep(void *files, const char *name, const void *data, size_t len) {
  const DAW_FLP_FILES *other_files = files;
  return other_files->state(other_files->user, name, data, len);
}

int daw_flp_khs(FLP_BUILD *build, DAW_CHAIN *chain, const char *name,
                const uint8_t *bytes, size_t len) {
  DAW_KHS khs;
  char err[256];

  if (!daw_khs_read(&khs, bytes, len, err, sizeof err)) {
    daw_flp_report(build->doc, "%s (Kilohearts): its state unreadable (%s)",
                   name, err);
    return 0;
  }

  const DAW_KHS_MODULE *module = daw_khs_module(khs.type);
  const DAW_FLP_FILES *other_files = build->files;
  const int files = other_files && other_files->impulse && other_files->state;
  DAW_KHS_BUILD builder = {.name = name,
                           .report = to_report,
                           .user = build->doc,
                           .p = build->p,
                           .bpm = daw_flp_start_bpm(build),
                           .state = &khs,
                           .impulse = files ? impulse : NULL,
                           .keep = files ? keep : NULL,
                           .files = (void *)other_files};
  DAW_DEVICE *device = module && module->kind != DAW_KHS_INSTRUMENT
                           ? daw_khs_build(&builder, chain, khs.model)
                           : NULL;

  if (builder.failed) {
    daw_flp_failed(build);
  }

  if (device) {
    daw_flp_native(build, device, FLP_NATIVE_KHS);
    daw_flp_report(build->doc, "%s (Kilohearts' %s): %s", name, module->name,
                   builder.made ? builder.made : device->type->name);
  }

  else if (!module) {
    daw_flp_report(build->doc, "%s (Kilohearts): an unknown module (%s)", name,
                   khs.type[0] ? khs.type : "no type");
  }

  else if (daw_khs_buildable(khs.type)) {
    daw_flp_report(build->doc, "%s (Kilohearts' %s): a placeholder", name,
                   module->name);
  }

  else {
    daw_flp_report(build->doc,
                   "%s (Kilohearts' %s): none of our devices for it yet: a "
                   "placeholder",
                   name, module->name);
  }

  daw_khs_free(&khs);
  return device != NULL;
}
