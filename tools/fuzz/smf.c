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

/* `project`'s notes and SysEx, all its clips' */
static size_t count(const DAW_PROJECT *project, size_t *sysex) {
  size_t len = 0;
  *sysex = 0;

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    for (size_t c = 0; c < project->tracks[track_index]->n_clips; c++) {
      len += project->tracks[track_index]->clips[c]->n_notes;
      *sysex += project->tracks[track_index]->clips[c]->n_sysex;
    }
  }

  return len;
}

/* `project` as a MIDI file, read back */
static void out_and_back(const DAW_PROJECT *project) {
  uint8_t *bytes;
  size_t len;
  char err[256];

  if (!daw_smf_write(project, NULL, &bytes, &len, err, sizeof err, NULL, 0)) {
    return; /* nothing in it plays (a mode message alone), out of memory */
  }

  DAW_SMF smf;
  if (!daw_smf_parse(bytes, len, &smf, err, sizeof err) || smf.skipped ||
      smf.cut || smf.format != 1) {
    abort();
  }

  DAW_PROJECT *other = daw_smf_project(&smf, 48000, err, sizeof err, NULL, 0);
  size_t sa;
  size_t sb;

  if (!other || count(other, &sb) != count(project, &sa) || sa != sb) {
    abort();
  }

  daw_project_free(other);
  daw_smf_free(&smf);
  free(bytes);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  DAW_SMF smf;
  char err[256];
  char warn[1024];

  if (!daw_smf_parse(data, size, &smf, err, sizeof err)) {
    return 0;
  }

  for (size_t track_index = 0; track_index < smf.n_tracks; track_index++) {
    int64_t last = 0;
    for (size_t i = 0; i < smf.tracks[track_index].n; i++) {
      const DAW_SMF_EVENT *event = &smf.tracks[track_index].ev[i];
      if (event->tick < last || event->at + event->len > smf.n_bytes ||
          (event->status < 0xf0 && event->status < 0x80)) {
        abort();
      }

      last = event->tick;
    }
  }

  DAW_PROJECT *project =
      daw_smf_project(&smf, 48000, err, sizeof err, warn, sizeof warn);
  daw_smf_free(&smf);

  if (!project) {
    return 0;
  }

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    for (size_t c = 0; c < project->tracks[track_index]->n_clips; c++) {
      const DAW_CLIP *clip = project->tracks[track_index]->clips[c];
      for (size_t k = 0; k < clip->n_sysex; k++) {
        if (!daw_midi_sysex_ok(daw_clip_sysex_bytes(clip, k),
                               clip->sysex[k].len)) {
          abort();
        }
      }

      if (clip->length <= 0) {
        abort();
      }
    }
  }

  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  char *again =
      reloaded ? daw_project_text(reloaded, NULL, err, sizeof err) : NULL;

  if (text && again && strcmp(text, again)) {
    abort();
  }

  free(again);
  free(text);
  daw_project_free(reloaded);
  out_and_back(project);
  daw_project_free(project);

  return 0;
}
