#define _POSIX_C_SOURCE 200809L

/* Recording on the screen (d4b): the transport's record button (F9, its
 * count-in and punch), a take begun from the armed tracks -- its files,
 * the latency the driver reports plus the manual offset -- and put on
 * the timeline once the recorder has it all on disk (ui/record.c). */

#include "screen_internal.h"

#include "import/files.h"

static const char *const COUNT[] = {"", "1 bar", "2 bars"};

/* where takes go: the project's samples/recorded once it's saved, else
 * $XDG_DATA_HOME/ctui-daw/recorded (a save collects them) */
static int take_dir(const SCREEN *s, char *buf, size_t cap) {
  const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
  int n = s->dir[0]       ? snprintf(buf, cap, "%s/samples/recorded", s->dir)
          : xdg && xdg[0] ? snprintf(buf, cap, "%s/ctui-daw/recorded", xdg)
          : home && home[0]
              ? snprintf(buf, cap, "%s/.local/share/ctui-daw/recorded", home)
              : -1;
  return n > 0 && (size_t)n < cap;
}

static DAW_TRACK *track_by_id(SCREEN *s, uint32_t id) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (s->p->tracks[i]->id == id) {
      return s->p->tracks[i];
    }
  }
  return NULL;
}

/* a take from the armed tracks handed to the engine: 0 (why in msg) if
 * there's none */
static int begin_take(SCREEN *s) {
  if (!s->recorder) {
    snprintf(s->msg, sizeof s->msg, "No recorder (its thread didn't start).");
    return 0;
  }
  DAW_DRIVER_INFO info;
  daw_driver_info(s->d, &info);
  const int64_t off = llround(s->rec_offset_ms * s->p->rate / 1000.0);
  /* what's played reaches the speakers the plan's latency late too (d9b) */
  const int64_t out = (int64_t)info.out_latency + s->st.latency;
  int64_t lat[DAW_CAPTURE_LANES], most = 0;
  for (int k = 0; k < DAW_CAPTURE_LANES; k++) {
    lat[k] = out + info.in_latency[k] + off;
    most = lat[k] > most ? lat[k] : most;
  }
  uint32_t armed;
  uint32_t midi_ids[DAW_CAPTURE_MIDI];
  const size_t midi =
      daw_ui_midi_rec(s->p, s->sel_id, midi_ids, DAW_CAPTURE_MIDI);
  DAW_CAPTURE *c = daw_ui_capture(s->p, lat, (uint32_t)most + info.quantum,
                                  midi_ids, midi, out, &armed);
  if (!c && !armed && !midi && s->auto_arm) {
    /* nothing to take: the automation alone recorded (d5c3) */
    snprintf(s->msg, sizeof s->msg, "Recording automation (no track armed).");
    return 1;
  }
  if (!c) {
    snprintf(s->msg, sizeof s->msg, "%s",
             armed || midi ? "Out of memory."
                           : "No track armed with an input, nor a MIDI track "
                             "(ctrl+alt+R arms the selected one).");
    return 0;
  }
  char dir[4096], err[512];
  if (!take_dir(s, dir, sizeof dir) || !daw_file_mkdirs(dir)) {
    snprintf(s->msg, sizeof s->msg, "No folder for the takes (%.500s).", dir);
    daw_capture_free(c);
    return 0;
  }
  char paths[DAW_CAPTURE_LANES][4200];
  const char *pp[DAW_CAPTURE_LANES];
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    const DAW_TRACK *t = track_by_id(s, c->lane[k].track_id);
    pp[k] = paths[k];
    if (!daw_ui_take_path(dir, t->name, paths[k], sizeof paths[k])) {
      snprintf(s->msg, sizeof s->msg, "A take's name doesn't fit.");
      daw_capture_free(c);
      return 0;
    }
  }
  DAW_TAKE *t =
      daw_recorder_add(s->recorder, c, pp, s->p->rate, err, sizeof err);
  if (!t) {
    daw_screen_fail(s, "Not recording: %.500s", err);
    daw_capture_free(c);
    return 0;
  }
  if (!daw_engine_record(s->e, c)) {
    atomic_store(&c->done, 1); /* never handed over: an empty take */
    snprintf(s->msg, sizeof s->msg, "The engine is busy.");
    return 0;
  }
  s->take = t;
  if (armed > c->n_lanes) {
    snprintf(s->msg, sizeof s->msg, "Recording the first %u armed tracks.",
             c->n_lanes);
  }
  return 1;
}

/* F9: the record button -- on while stopped: the next play records; on
 * while playing: from now; off: the take ends there (its tail on) */
void daw_screen_record(SCREEN *s) {
  if (s->rec) {
    s->rec = 0;
    if (s->take) {
      daw_engine_record(s->e, NULL);
      s->take = NULL; /* finishing: the recorder hands it back */
    }
    return;
  }
  s->rec = 1;
  if (s->st.playing && !begin_take(s)) {
    s->rec = 0;
  }
}

/* the transport about to play: a take begun first if the button's on;
 * the count-in it asks for (0 none) */
uint32_t daw_screen_record_play(SCREEN *s) {
  if (!s->rec || s->take) {
    return 0;
  }
  if (!begin_take(s)) {
    s->rec = 0;
    return 0;
  }
  return (uint32_t)s->count_in;
}

/* the transport stopped: the button off (Ableton's), the take ending
 * (its tail, or at once if it never ran: the engine's stop) */
void daw_screen_record_stop(SCREEN *s) {
  s->rec = 0;
  s->take = NULL;
}

void daw_screen_count_next(SCREEN *s) {
  s->count_in = (s->count_in + 1) % 3;
  snprintf(s->msg, sizeof s->msg, "Count-in: %s",
           s->count_in ? COUNT[s->count_in] : "off");
}

void daw_screen_punch(SCREEN *s) {
  s->punch = !s->punch;
  snprintf(s->msg, sizeof s->msg, "%s",
           !s->punch ? "Punch off: takes as long as they're recorded."
           : s->p->loop[1] > s->p->loop[0]
               ? "Punch on: only what's inside the loop brace is kept."
               : "Punch on: set the loop brace (ctrl+L) for its range.");
}

/* the finished takes on the timeline: a clip a segment, one command */
static void place(SCREEN *s, DAW_TAKE *t) {
  static DAW_CAPTURE_SEGMENT seg[DAW_CAPTURE_MARKS];
  const DAW_CAPTURE *c = t->capture;
  char cache[4096], err[512];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }
  const int64_t *punch =
      s->punch && s->p->loop[1] > s->p->loop[0] ? s->p->loop : NULL;
  int clips = 0, tracks = 0, failed = 0;
  uint64_t lost = 0;
  int64_t span[2] = {INT64_MAX, INT64_MIN};
  const char *name = "";
  int notes = 0, takes = 0;
  daw_screen_edit(s, c->n_lanes + c->n_midi > 1 ? "Record tracks" : "Record");
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    DAW_TRACK *tr = track_by_id(s, c->lane[k].track_id);
    lost += atomic_load(&c->lane[k].lost);
    const size_t n =
        daw_capture_segments(c, k, t->frames[k], seg, DAW_CAPTURE_MARKS);
    if (!tr || n == 0 || t->failed) {
      if (n == 0 && !t->failed) {
        remove(t->path[k]); /* nothing in it */
      }
      continue;
    }
    DAW_SAMPLE *smp = daw_clip_sample(s->p, t->path[k], cache, DAW_SAMPLE_HEAD,
                                      err, sizeof err);
    /* the passes on take lanes first, then the track's own lane */
    const int lanes =
        smp ? daw_ui_take_lanes(s->h, s->p, tr, smp, seg, n, punch) : -1;
    takes += lanes > 0 ? lanes : 0;
    int made = lanes >= 0
                   ? daw_ui_take_place(s->h, s->p, tr, smp, seg, n, punch, span)
                   : -1;
    if (made < 0) {
      failed = 1;
      continue;
    }
    clips += made;
    tracks += made > 0;
    name = tr->name;
  }
  for (uint32_t k = 0; k < c->n_midi && !t->failed; k++) {
    DAW_TRACK *mt = track_by_id(s, c->midi_track[k]);
    if (!mt) {
      continue;
    }
    const int lanes = daw_ui_take_note_lanes(s->h, s->p, mt, c, punch);
    takes += lanes > 0 ? lanes : 0;
    const int got =
        lanes >= 0 ? daw_ui_take_notes(s->h, s->p, mt, c, punch, span) : -1;
    if (got < 0) {
      failed = 1;
      snprintf(err, sizeof err, "out of memory");
      break;
    }
    if (got > 0) {
      notes += got;
      clips++;
      tracks++;
      name = mt->name;
    }
  }
  daw_screen_done(s);
  if (clips) {
    daw_screen_clips_changed(s);
  }
  if (t->failed) {
    daw_screen_fail(s, "Not recorded: %.500s", t->err);
  } else if (failed) {
    daw_screen_fail(s, "A take couldn't be loaded: %.500s", err);
  } else if (!clips) {
    snprintf(s->msg, sizeof s->msg, "%s",
             punch ? "Nothing recorded inside the punch brace."
                   : "Nothing recorded.");
  } else {
    char where[300];
    if (tracks > 1) {
      snprintf(where, sizeof where, "%d tracks", tracks);
    } else {
      snprintf(where, sizeof where, "%.250s", name);
    }
    const int64_t f0 = daw_tempo_map_frame(&s->p->tempo, span[0]);
    const int64_t f1 = daw_tempo_map_frame(&s->p->tempo, span[1]);
    char what[64];
    if (notes > 0 && tracks == 1) {
      snprintf(what, sizeof what, "%d note%s", notes, notes > 1 ? "s" : "");
    } else {
      snprintf(what, sizeof what, "%.1f s", (double)(f1 - f0) / s->p->rate);
    }
    int len = snprintf(s->msg, sizeof s->msg, "Recorded %s on %s", what, where);
    if (takes && len > 0 && (size_t)len < sizeof s->msg) {
      len += snprintf(s->msg + len, sizeof s->msg - (size_t)len,
                      ", %d take%s on lanes (ctrl+alt+U)", takes,
                      takes > 1 ? "s" : "");
    }
    const uint32_t nlost = atomic_load(&c->notes_lost);
    if (nlost && len > 0 && (size_t)len < sizeof s->msg) {
      len += snprintf(s->msg + len, sizeof s->msg - (size_t)len,
                      " -- %u notes past the take's room lost", nlost);
    }
    if (lost && len > 0 && (size_t)len < sizeof s->msg) {
      snprintf(s->msg + len, sizeof s->msg - (size_t)len,
               " -- %.0f ms lost: the disk fell behind",
               lost * 1000.0 / s->p->rate);
    }
  }
}

void daw_screen_takes(SCREEN *s) {
  DAW_TAKE *t;
  while (s->recorder && (t = daw_recorder_collect(s->recorder))) {
    if (t == s->take) {
      s->take = NULL; /* the engine let it go: the marks' limit */
      s->rec = 0;
    }
    place(s, t);
    daw_take_free(t);
  }
}

/* whether track id is in the take being recorded */
int daw_screen_recording(const SCREEN *s, uint32_t id) {
  if (!s->take || !s->st.recording) {
    return 0;
  }
  const DAW_CAPTURE *c = s->take->capture;
  if (daw_capture_midi_lane(c, id) >= 0) {
    return 1;
  }
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    if (c->lane[k].track_id == id) {
      return 1;
    }
  }
  return 0;
}

/* the transport bar's part: ● (the button), the count-in, punch */
int daw_screen_record_bar(SCREEN *s, CTUI_COMPOSITOR *c, int col) {
  const DAW_ENGINE_STATE *st = &s->st;
  char buf[64];
  int start = col;
  if (st->counting) {
    snprintf(buf, sizeof buf, "count-in %u", st->counting);
    daw_screen_put(s, c, 0, col, buf, &s->warn);
    col += ctui_utf8_width(buf) + 2;
  } else if (s->count_in) {
    snprintf(buf, sizeof buf, "count-in %s", COUNT[s->count_in]);
    daw_screen_put(s, c, 0, col, buf, &s->dim);
    col += ctui_utf8_width(buf) + 2;
  }
  if (s->punch) {
    daw_screen_put(s, c, 0, col, "punch", &s->accent);
    col += 7;
  }
  return col - start;
}
