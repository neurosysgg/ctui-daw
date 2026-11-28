#include "midifile.h"

#include "ui/arrange/arrange.h"

/* a Synth at the end of t's chain, recorded; 0 out of memory */
static int synth_on(DAW_HISTORY *h, DAW_TRACK *t) {
  return daw_chain_add(&t->chain, "daw.synth") &&
         daw_edit_inserted(h, &t->chain, t->chain.n_devices - 1);
}

int daw_ui_midi_into(DAW_HISTORY *h, DAW_PROJECT *p, const DAW_PROJECT *from,
                     DAW_TRACK *onto, int64_t at, DAW_TRACK **first) {
  *first = NULL;
  const int one = from->n_tracks == 1;
  int put = 0;
  for (size_t i = 0; i < from->n_tracks; i++) {
    const DAW_TRACK *src = from->tracks[i];
    DAW_TRACK *t = one && onto && onto->kind == DAW_TRACK_MIDI ? onto : NULL;
    if (t) {
      if (!t->chain.n_devices && !synth_on(h, t)) {
        return -1;
      }
    } else {
      t = daw_track_add(p, src->name, DAW_TRACK_MIDI, -1);
      if (!t || !daw_edit_track_added(h, p->n_tracks - 1) ||
          !daw_chain_add(&t->chain, "daw.synth")) {
        return -1; /* (the Synth goes with the track it was built on) */
      }
    }
    for (size_t c = 0; c < src->n_clips; c++) {
      const DAW_CLIP *cl = src->clips[c];
      if (!daw_arr_paste(h, p, t, cl, at + cl->start)) {
        return -1;
      }
      put++;
    }
    *first = *first ? *first : t;
  }
  return put;
}
