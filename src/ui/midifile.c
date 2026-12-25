#include "midifile.h"

#include "ui/arrange/arrange.h"

/* a Synth at the end of `track`'s chain, recorded; 0 out of memory */
static int synth_on(DAW_HISTORY *history, DAW_TRACK *track) {
  return daw_chain_add(&track->chain, "daw.synth") &&
         daw_edit_inserted(history, &track->chain, track->chain.n_devices - 1);
}

int daw_ui_midi_into(DAW_HISTORY *history, DAW_PROJECT *project,
                     const DAW_PROJECT *from, DAW_TRACK *onto, int64_t at,
                     DAW_TRACK **first) {
  *first = NULL;
  const int one = from->n_tracks == 1;
  int put = 0;

  for (size_t i = 0; i < from->n_tracks; i++) {
    const DAW_TRACK *src = from->tracks[i];
    DAW_TRACK *track =
        one && onto && onto->kind == DAW_TRACK_MIDI ? onto : NULL;

    if (track) {
      if (!track->chain.n_devices && !synth_on(history, track)) {
        return -1;
      }
    }

    else {
      track = daw_track_add(project, src->name, DAW_TRACK_MIDI, -1);
      if (!track || !daw_edit_track_added(history, project->n_tracks - 1) ||
          !daw_chain_add(&track->chain, "daw.synth")) {
        return -1; /* (the Synth goes with the track it was built on) */
      }
    }

    for (size_t c = 0; c < src->n_clips; c++) {
      const DAW_CLIP *clip = src->clips[c];
      if (!daw_arr_paste(history, project, track, clip, at + clip->start)) {
        return -1;
      }

      put++;
    }

    *first = *first ? *first : track;
  }

  return put;
}
