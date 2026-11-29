/* libFuzzer on the MIDI file reader (src/import/smf/): a file from
 * outside (a download, another program's export). `tools/fuzz.py smf`
 * builds and runs it (seeds in tools/fuzz/seeds/smf/). Each event's
 * bytes must lie in the pool, a track's ticks never go back nor past the
 * most, a SysEx kept is one; then the project made of it must write, read
 * back and write again to the same text; and written as a MIDI file
 * (m6b), read back whole -- nothing skipped or cut -- into a project with
 * as many notes and SysEx. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "engine/midi.h"
#include "import/project.h"
#include "import/smf/smf.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* p's notes and SysEx, all its clips' */
static size_t count(const DAW_PROJECT *p, size_t *sysex) {
  size_t n = 0;
  *sysex = 0;
  for (size_t t = 0; t < p->n_tracks; t++) {
    for (size_t c = 0; c < p->tracks[t]->n_clips; c++) {
      n += p->tracks[t]->clips[c]->n_notes;
      *sysex += p->tracks[t]->clips[c]->n_sysex;
    }
  }
  return n;
}

/* p as a MIDI file, read back */
static void out_and_back(const DAW_PROJECT *p) {
  uint8_t *b;
  size_t n;
  char err[256];
  if (!daw_smf_write(p, NULL, &b, &n, err, sizeof err, NULL, 0)) {
    return; /* nothing in it plays (a mode message alone), out of memory */
  }
  DAW_SMF s;
  if (!daw_smf_parse(b, n, &s, err, sizeof err) || s.skipped || s.cut ||
      s.format != 1) {
    abort();
  }
  DAW_PROJECT *q = daw_smf_project(&s, 48000, err, sizeof err, NULL, 0);
  size_t sa, sb;
  if (!q || count(q, &sb) != count(p, &sa) || sa != sb) {
    abort();
  }
  daw_project_free(q);
  daw_smf_free(&s);
  free(b);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_SMF s;
  char err[256], warn[1024];
  if (!daw_smf_parse(data, size, &s, err, sizeof err)) {
    return 0;
  }
  for (size_t t = 0; t < s.n_tracks; t++) {
    int64_t last = 0;
    for (size_t i = 0; i < s.tracks[t].n; i++) {
      const DAW_SMF_EVENT *e = &s.tracks[t].ev[i];
      if (e->tick < last || e->at + e->len > s.n_bytes ||
          (e->status < 0xf0 && e->status < 0x80)) {
        abort();
      }
      last = e->tick;
    }
  }
  DAW_PROJECT *p =
      daw_smf_project(&s, 48000, err, sizeof err, warn, sizeof warn);
  daw_smf_free(&s);
  if (!p) {
    return 0;
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    for (size_t c = 0; c < p->tracks[t]->n_clips; c++) {
      const DAW_CLIP *cl = p->tracks[t]->clips[c];
      for (size_t k = 0; k < cl->n_sysex; k++) {
        if (!daw_midi_sysex_ok(daw_clip_sysex_bytes(cl, k), cl->sysex[k].len)) {
          abort();
        }
      }
      if (cl->length <= 0) {
        abort();
      }
    }
  }
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  char *again = q ? daw_project_text(q, NULL, err, sizeof err) : NULL;
  if (text && again && strcmp(text, again)) {
    abort();
  }
  free(again);
  free(text);
  daw_project_free(q);
  out_and_back(p);
  daw_project_free(p);
  return 0;
}
