/* An FL project's devices: a plugin -- a channel's instrument or a mixer
 * slot's effect -- as a placeholder, a VST3's FL state kept as a
 * .vstpreset (played when it's installed here), a VST2's and FL's own
 * kept as they were -- a Kilohearts one's state read first (flp_khs.c);
 * a sampler channel's sample on our sampler (fl1, fl2;
 * notes/flp.md). */

#include "flp_internal.h"

#include "import/folder.h"
#include "io/plugins/vstpreset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* a wrapper's records (event 213 of "Fruity Wrapper"): after a u32,
 * each a u32 id, a u64 length and its bytes */
typedef struct {
  const uint8_t *rec[64];
  size_t len[64];
} RECORDS;

static void records(const uint8_t *bytes, size_t byte_len, RECORDS *records) {
  memset(records, 0, sizeof *records);
  for (size_t at = 4; at + 12 <= byte_len;) {
    uint32_t id = (uint32_t)bytes[at] | (uint32_t)bytes[at + 1] << 8 |
                  (uint32_t)bytes[at + 2] << 16 | (uint32_t)bytes[at + 3] << 24;
    uint64_t len = 0;

    for (int k = 0; k < 8; k++) {
      len |= (uint64_t)bytes[at + 4 + k] << (8 * k);
    }

    at += 12;
    if (len > byte_len - at) {
      return;
    }

    if (id < 64) {
      records->rec[id] = bytes + at;
      records->len[id] = (size_t)len;
    }

    at += (size_t)len;
  }
}

static void rec_text(const RECORDS *records, int id, char *out, size_t cap) {
  size_t len = records->rec[id] ? records->len[id] : 0;
  len = len < cap ? len : cap - 1;
  memcpy(out, records->rec[id] ? (const char *)records->rec[id] : "", len);
  out[len] = '\0';
  out[strcspn(out, "\n\r")] = '\0';
}

/* "PREFIX NAME.EXT" made safe as a file's (no '/', no control
 * characters) */
static void file_name(char *out, size_t cap, const char *prefix,
                      const char *name, const char *ext) {
  int written = snprintf(out, cap, "%s ", prefix);
  for (const char *c = name; *c && written + 1 < (int)cap; c++) {
    out[written++] = *c == '/' || (unsigned char)*c < 0x20 ? '_' : *c;
  }

  out[written] = '\0';
  snprintf(out + strlen(out), cap - strlen(out), "%s", ext);
}

/* state kept as a file through the hook: its path, NULL none */
static char *keep(FLP_BUILD *build, const char *prefix, const char *name,
                  const char *ext, const void *data, size_t len) {
  if (!build->files || !build->files->state || !data || !len) {
    return NULL;
  }

  char file[300];
  file_name(file, sizeof file, prefix, name, ext);
  return build->files->state(build->files->user, file, data, len);
}

/* a placeholder standing for format's name: an instrument (silent), else
 * an effect (passing audio) */
static void placeholder(FLP_BUILD *build, DAW_CHAIN *chain, int instrument,
                        const char *format, const char *name,
                        const char *vendor, const char *id, char *state) {
  DAW_PLUGIN *plugin = daw_plugin_add(build->p, format, name, vendor, id);
  DAW_DEVICE *missing_instrument =
      plugin ? daw_chain_add(chain, instrument ? "daw.missing_instrument"
                                               : "daw.missing")
             : NULL;

  if (!missing_instrument) {
    free(state);
    daw_flp_failed(build);
    return;
  }

  plugin->state = state;
  missing_instrument->data = plugin;
}

/* a VST3's state (`records`: the wrapper's record 53 read as records, 3 the
 * component's, 2 the controller's) as a .vstpreset kept beside */
static char *vst3_state(FLP_BUILD *build, const char *prefix, const char *name,
                        const char *cid, const RECORDS *records) {
  if (!records->rec[3]) {
    return NULL;
  }

  const size_t comp = records->len[3];
  const size_t cont = records->rec[2] ? records->len[2] : 0;

  if (comp > UINT32_MAX || cont > UINT32_MAX) {
    return NULL;
  }

  uint8_t *blob = malloc(8 + comp + cont);
  if (!blob) {
    daw_flp_failed(build);
    return NULL;
  }

  for (int k = 0; k < 4; k++) {
    blob[k] = (uint8_t)(comp >> (8 * k));
    blob[4 + comp + (size_t)k] = (uint8_t)(cont >> (8 * k));
  }

  memcpy(blob + 4, records->rec[3], comp);
  if (cont) {
    memcpy(blob + 8 + comp, records->rec[2], cont);
  }

  size_t plen;
  void *preset = daw_vstpreset_make(cid, blob, 8 + comp + cont, &plen);

  free(blob);
  if (!preset) {
    daw_flp_failed(build);
    return NULL;
  }

  char *path = keep(build, prefix, name, ".vstpreset", preset, plen);
  free(preset);
  return path;
}

void daw_flp_plugin(FLP_BUILD *build, DAW_CHAIN *chain, const char *internal,
                    const uint8_t *state, size_t len, const char *display,
                    const char *prefix, int instrument) {
  internal = internal ? internal : "";
  if (strcasecmp(internal, "Fruity Wrapper") != 0) {
    /* FL's own: one of ours where there's one (an effect), else its
     * state kept for a later look, nothing playing it */
    const char *name = internal[0] ? internal : display;
    if (!instrument && !strcasecmp(name, "Patcher") &&
        daw_flp_patcher(build, chain, state, len, prefix)) {
      return;
    }

    if (!instrument && daw_flp_fx(build, chain, name, state, len)) {
      return;
    }

    placeholder(build, chain, instrument, "builtin", name, "Image-Line", name,
                keep(build, prefix, name, ".flstate", state, len));
    daw_flp_report(build->doc, "%s (FL's own): a placeholder", name);
    return;
  }

  RECORDS w;
  records(state, len, &w);

  if (!w.rec[51] && !w.rec[52] && !w.rec[53] && !w.rec[54]) {
    /* an empty wrapper (records 1 and 2 only: a slot whose plugin never
     * loaded, FL 20 mostly): nothing in it to play or keep */
    daw_flp_report(build->doc, "%s: an empty plugin wrapper: left out",
                   display);
    return;
  }

  char name[256];
  char vendor[256];

  rec_text(&w, 54, name, sizeof name);
  rec_text(&w, 56, vendor, sizeof vendor);

  if (!name[0]) {
    snprintf(name, sizeof name, "%s", display);
  }

  int vst3 = 0;
  for (size_t k = 0; w.rec[52] && w.len[52] == 16 && k < 16; k++) {
    vst3 |= w.rec[52][k] != 0;
  }

  /* its MIDI input port: record 1's first int (-1 none) */
  const int port =
      w.rec[1] && w.len[1] >= 4
          ? (int)((uint32_t)w.rec[1][0] | (uint32_t)w.rec[1][1] << 8 |
                  (uint32_t)w.rec[1][2] << 16 | (uint32_t)w.rec[1][3] << 24)
          : -1;
  char id[16] = "";

  if (w.rec[51] && w.len[51] >= 4) {
    snprintf(id, sizeof id, "%.4s", (const char *)w.rec[51]);
  }

  if (vst3) {
    /* a VST3 wrapping a VST2: Steinberg's class id "VST" + its id + its
     * name, the GUID's fields little-endian ("XTSV" "fT" "TO" for OTT's
     * "XfTT") -- its id as record 51 would hold it where FL keeps none.
     * FL keeps the VST2's parameters (OTT) or the VST3's records
     * (Ozone Imager 2): each reader knows its own */
    if (!id[0] && !memcmp(w.rec[52] + 1, "TSV", 3)) {
      snprintf(id, sizeof id, "%c%c%c%c", w.rec[52][7], w.rec[52][4],
               w.rec[52][5], w.rec[52][0]);
    }

    /* kept as themselves: the ones ours stand in for whose own VST3s
     * there are (Kilohearts', iZotope's) -- OTT's and the like are VST2s
     * in a VST3's clothes */
    const int keep = build->files && build->files->keep_plugins &&
                     (strcasecmp(vendor, "Kilohearts") == 0 ||
                      strcasecmp(vendor, "iZotope") == 0);
    if (!keep && !instrument && !memcmp(w.rec[52] + 1, "TSV", 3) &&
        daw_flp_vst2(build, chain, id, w.rec[53], w.len[53], port)) {
      return;
    }

    char cid[33];
    daw_flp_cid(w.rec[52], cid);
    RECORDS the_records;
    records(w.rec[53] ? w.rec[53] : (const uint8_t *)"",
            w.rec[53] ? w.len[53] : 0, &the_records);

    if (!keep && the_records.rec[3] && strcasecmp(vendor, "Kilohearts") == 0 &&
        daw_flp_khs(build, chain, name, the_records.rec[3],
                    the_records.len[3])) {
      return;
    }

    char *st =
        w.rec[53] ? vst3_state(build, prefix, name, cid, &the_records) : NULL;
    if (w.rec[53] && !st && build->files && build->files->state) {
      daw_flp_report(build->doc,
                     "%s: its state wouldn't keep (it starts from "
                     "its own patch)",
                     name);
    }

    placeholder(build, chain, instrument, "vst3", name, vendor, cid, st);
    daw_flp_report(build->doc, "%s",
                   "vst3 plugins: played if installed here, else kept as "
                   "placeholders");
    return;
  }

  if (!instrument &&
      daw_flp_vst2(build, chain, id, w.rec[53], w.len[53], port)) {
    return;
  }

  placeholder(build, chain, instrument, "vst2", name, vendor, id,
              w.rec[53]
                  ? keep(build, prefix, name, ".fst", w.rec[53], w.len[53])
                  : NULL);
  daw_flp_report(build->doc, "%s (VST2): a placeholder (only VST3s are hosted)",
                 name);
}

/* a sampler channel's sample on our sampler: one shot (FL plays it to
 * its end whatever the note's length) unless it loops or its volume
 * envelope is on */
void daw_flp_sampler(FLP_BUILD *build, DAW_TRACK *track,
                     const FLP_CHANNEL *channel) {
  if (!channel->sample || !channel->sample[0]) {
    daw_flp_report(build->doc, "%s: a sampler channel with no sample",
                   track->name);
    return;
  }

  if (!build->files || !build->files->keymap) {
    return;
  }

  const int loop = (channel->sample_flags & FLP_SAMPLE_LOOP) != 0;
  char err[512] = "";
  DAW_KEYMAP *keymap =
      build->files->keymap(build->files->user, build->p, channel->sample,
                           !loop && !channel->vol_env, err, sizeof err);

  if (!keymap || !keymap->n_regions) {
    daw_flp_report(build->doc, "a sample missing: %s (%s)",
                   daw_flp_base(channel->sample), err);
    return;
  }

  DAW_REGION *region = &keymap->regions[0];
  region->root = (uint8_t)channel->root;

  if (loop && region->loop_mode != DAW_LOOP_CONTINUOUS && region->sample &&
      region->sample->total) {
    region->loop_mode = DAW_LOOP_CONTINUOUS;
    region->loop_start = 0;
    region->loop_end = region->sample->total;
  }

  if (channel->fx_flags & FLP_FX_REVERSE) {
    daw_flp_report(build->doc, "%s: a reversed sample: plays forwards",
                   track->name);
  }

  if (channel->vol_env) {
    daw_flp_report(build->doc, "%s: its volume envelope: our sampler's own",
                   track->name);
  }

  if (!daw_sampler_add(&track->chain, keymap)) {
    daw_flp_failed(build);
  }
}
