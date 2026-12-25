#define _POSIX_C_SOURCE 200809L

/* Recording on the screen (d4b): the transport's record button (F9, its
 * count-in and punch), a take begun from the armed tracks -- its files,
 * the latency the driver reports plus the manual offset -- and put on
 * the timeline once the recorder has it all on disk (ui/record.c). */

#include "screen_internal.h"

#include "import/files.h"
#include "os/os.h"

static const char *const COUNT[] = {"", "1 bar", "2 bars"};

/* where takes go: the project's samples/recorded once it's saved, else
 * $XDG_DATA_HOME/ctui-daw/recorded (a save collects them) */
static int take_dir(const SCREEN *screen, char *buf, size_t cap) {
  char data[4000];
  int written = screen->dir[0]
                    ? snprintf(buf, cap, "%s/samples/recorded", screen->dir)
                : daw_os_folder(DAW_OS_DATA, data, sizeof data)
                    ? snprintf(buf, cap, "%s/ctui-daw/recorded", data)
                    : -1;
  return written > 0 && (size_t)written < cap;
}

static DAW_TRACK *track_by_id(SCREEN *screen, uint32_t id) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if (screen->p->tracks[i]->id == id) {
      return screen->p->tracks[i];
    }
  }

  return NULL;
}

/* a take from the armed tracks handed to the engine: 0 (why in msg) if
 * there's none */
static int begin_take(SCREEN *screen) {
  if (!screen->recorder) {
    snprintf(screen->msg, sizeof screen->msg,
             "No recorder (its thread didn't start).");
    return 0;
  }

  DAW_DRIVER_INFO info;
  daw_driver_info(screen->d, &info);

  const int64_t off = llround(screen->rec_offset_ms * screen->p->rate / 1000.0);
  /* what's played reaches the speakers the plan's latency late too (d9b) */
  const int64_t out = (int64_t)info.out_latency + screen->st.latency;
  int64_t lat[DAW_CAPTURE_LANES];
  int64_t most = 0;

  for (int k = 0; k < DAW_CAPTURE_LANES; k++) {
    lat[k] = out + info.in_latency[k] + off;
    most = lat[k] > most ? lat[k] : most;
  }

  uint32_t armed;
  uint32_t midi_ids[DAW_CAPTURE_MIDI];
  const size_t midi =
      daw_ui_midi_rec(screen->p, screen->sel_id, midi_ids, DAW_CAPTURE_MIDI);
  DAW_CAPTURE *capture =
      daw_ui_capture(screen->p, lat, (uint32_t)most + info.quantum, midi_ids,
                     midi, out, &armed);

  if (!capture && !armed && !midi && screen->auto_arm) {
    /* nothing to take: the automation alone recorded (d5c3) */
    snprintf(screen->msg, sizeof screen->msg,
             "Recording automation (no track armed).");
    return 1;
  }

  if (!capture) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             armed || midi ? "Out of memory."
                           : "No track armed with an input, nor a MIDI track "
                             "(ctrl+alt+R arms the selected one).");
    return 0;
  }

  char dir[4096];
  char err[512];

  if (!take_dir(screen, dir, sizeof dir) || !daw_file_mkdirs(dir)) {
    snprintf(screen->msg, sizeof screen->msg,
             "No folder for the takes (%.500s).", dir);
    daw_capture_free(capture);
    return 0;
  }

  char paths[DAW_CAPTURE_LANES][4200];
  const char *pp[DAW_CAPTURE_LANES];

  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    const DAW_TRACK *track = track_by_id(screen, capture->lane[k].track_id);
    pp[k] = paths[k];

    if (!daw_ui_take_path(dir, track->name, paths[k], sizeof paths[k])) {
      snprintf(screen->msg, sizeof screen->msg, "A take's name doesn't fit.");
      daw_capture_free(capture);
      return 0;
    }
  }

  DAW_TAKE *take = daw_recorder_add(screen->recorder, capture, pp,
                                    screen->p->rate, err, sizeof err);
  if (!take) {
    daw_screen_fail(screen, "Not recording: %.500s", err);
    daw_capture_free(capture);
    return 0;
  }

  if (!daw_engine_record(screen->e, capture)) {
    atomic_store(&capture->done, 1); /* never handed over: an empty take */
    snprintf(screen->msg, sizeof screen->msg, "The engine is busy: try again.");
    return 0;
  }

  screen->take = take;
  if (armed > capture->n_lanes) {
    snprintf(screen->msg, sizeof screen->msg,
             "Recording the first %u armed tracks.", capture->n_lanes);
  }

  return 1;
}

/* F9: the record button -- on while stopped: the next play records; on
 * while playing: from now; off: the take ends there (its tail on) */
void daw_screen_record(SCREEN *screen) {
  if (screen->rec) {
    screen->rec = 0;
    if (screen->take) {
      daw_engine_record(screen->e, NULL);
      screen->take = NULL; /* finishing: the recorder hands it back */
    }

    return;
  }

  screen->rec = 1;
  if (screen->st.playing && !begin_take(screen)) {
    screen->rec = 0;
  }
}

/* the transport about to play: a take begun first if the button's on;
 * the count-in it asks for (0 none) */
uint32_t daw_screen_record_play(SCREEN *screen) {
  if (!screen->rec || screen->take) {
    return 0;
  }

  if (!begin_take(screen)) {
    screen->rec = 0;
    return 0;
  }

  return (uint32_t)screen->count_in;
}

/* the transport stopped: the button off (Ableton's), the take ending
 * (its tail, or at once if it never ran: the engine's stop) */
void daw_screen_record_stop(SCREEN *screen) {
  screen->rec = 0;
  screen->take = NULL;
}

void daw_screen_count_next(SCREEN *screen) {
  screen->count_in = (screen->count_in + 1) % 3;
  snprintf(screen->msg, sizeof screen->msg, "Count-in: %s",
           screen->count_in ? COUNT[screen->count_in] : "off");
}

void daw_screen_punch(SCREEN *screen) {
  screen->punch = !screen->punch;
  snprintf(screen->msg, sizeof screen->msg, "%s",
           !screen->punch ? "Punch off: takes as long as they're recorded."
           : screen->p->loop[1] > screen->p->loop[0]
               ? "Punch on: only what's inside the loop brace is kept."
               : "Punch on: set the loop brace (ctrl+L) for its range.");
}

/* the finished takes on the timeline: a clip a segment, one command */
static void place(SCREEN *screen, DAW_TAKE *take) {
  static DAW_CAPTURE_SEGMENT segs[DAW_CAPTURE_MARKS];
  const DAW_CAPTURE *capture = take->capture;
  char cache[4096];
  char err[512];

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }

  const int64_t *punch =
      screen->punch && screen->p->loop[1] > screen->p->loop[0] ? screen->p->loop
                                                               : NULL;
  int clips = 0;
  int tracks = 0;
  int failed = 0;
  uint64_t lost = 0;
  int64_t span[2] = {INT64_MAX, INT64_MIN};
  const char *name = "";
  int notes = 0;
  int takes = 0;

  daw_screen_edit(screen, capture->n_lanes + capture->n_midi > 1
                              ? "Record tracks"
                              : "Record");
  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    DAW_TRACK *track = track_by_id(screen, capture->lane[k].track_id);
    lost += atomic_load(&capture->lane[k].lost);
    const size_t frame_count = daw_capture_segments(capture, k, take->frames[k],
                                                    segs, DAW_CAPTURE_MARKS);

    if (!track || frame_count == 0 || take->failed) {
      if (frame_count == 0 && !take->failed) {
        remove(take->path[k]); /* nothing in it */
      }

      continue;
    }

    DAW_SAMPLE *sample = daw_clip_sample(screen->p, take->path[k], cache,
                                         DAW_SAMPLE_HEAD, err, sizeof err);
    /* the passes on take lanes first, then the track's own lane */
    const int lanes = sample
                          ? daw_ui_take_lanes(screen->h, screen->p, track,
                                              sample, segs, frame_count, punch)
                          : -1;
    takes += lanes > 0 ? lanes : 0;
    int made = lanes >= 0
                   ? daw_ui_take_place(screen->h, screen->p, track, sample,
                                       segs, frame_count, punch, span)
                   : -1;

    if (made < 0) {
      failed = 1;
      continue;
    }

    clips += made;
    tracks += made > 0;
    name = track->name;
  }

  for (uint32_t k = 0; k < capture->n_midi && !take->failed; k++) {
    DAW_TRACK *mt = track_by_id(screen, capture->midi_track[k]);
    if (!mt) {
      continue;
    }

    const int lanes =
        daw_ui_take_note_lanes(screen->h, screen->p, mt, capture, punch);
    takes += lanes > 0 ? lanes : 0;
    const int got = lanes >= 0 ? daw_ui_take_notes(screen->h, screen->p, mt,
                                                   capture, punch, span)
                               : -1;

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

  daw_screen_done(screen);
  if (clips) {
    daw_screen_clips_changed(screen);
  }

  if (take->failed) {
    daw_screen_fail(screen, "Not recorded: %.500s", take->err);
  }

  else if (failed) {
    daw_screen_fail(screen, "A take couldn't be loaded: %.500s", err);
  }

  else if (!clips) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             punch ? "Nothing recorded inside the punch brace."
                   : "Nothing recorded.");
  }

  else {
    char where[300];
    if (tracks > 1) {
      snprintf(where, sizeof where, "%d tracks", tracks);
    }

    else {
      snprintf(where, sizeof where, "%.250s", name);
    }

    const int64_t f0 = daw_tempo_map_frame(&screen->p->tempo, span[0]);
    const int64_t frame = daw_tempo_map_frame(&screen->p->tempo, span[1]);
    char what[64];

    if (notes > 0 && tracks == 1) {
      snprintf(what, sizeof what, "%d note%s", notes, notes > 1 ? "s" : "");
    }

    else {
      snprintf(what, sizeof what, "%.1f s",
               (double)(frame - f0) / screen->p->rate);
    }

    int len = snprintf(screen->msg, sizeof screen->msg, "Recorded %s on %s",
                       what, where);
    if (takes && len > 0 && (size_t)len < sizeof screen->msg) {
      len += snprintf(screen->msg + len, sizeof screen->msg - (size_t)len,
                      ", %d take%s on lanes (ctrl+alt+U)", takes,
                      takes > 1 ? "s" : "");
    }

    const uint32_t nlost = atomic_load(&capture->notes_lost);
    if (nlost && len > 0 && (size_t)len < sizeof screen->msg) {
      len += snprintf(screen->msg + len, sizeof screen->msg - (size_t)len,
                      " -- %u notes past the take's room lost", nlost);
    }

    if (lost && len > 0 && (size_t)len < sizeof screen->msg) {
      snprintf(screen->msg + len, sizeof screen->msg - (size_t)len,
               " -- %.0f ms lost: the disk fell behind",
               lost * 1000.0 / screen->p->rate);
    }
  }
}

void daw_screen_takes(SCREEN *screen) {
  DAW_TAKE *take;
  while (screen->recorder && (take = daw_recorder_collect(screen->recorder))) {
    if (take == screen->take) {
      screen->take = NULL; /* the engine let it go: the marks' limit */
      screen->rec = 0;
    }

    place(screen, take);
    daw_take_free(take);
  }
}

/* whether track id is in the take being recorded */
int daw_screen_recording(const SCREEN *screen, uint32_t id) {
  if (!screen->take || !screen->st.recording) {
    return 0;
  }

  const DAW_CAPTURE *capture = screen->take->capture;
  if (daw_capture_midi_lane(capture, id) >= 0) {
    return 1;
  }

  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    if (capture->lane[k].track_id == id) {
      return 1;
    }
  }

  return 0;
}

/* the transport bar's part: ● (the button), the count-in, punch */
int daw_screen_record_bar(SCREEN *screen, CTUI_COMPOSITOR *comp, int col) {
  const DAW_ENGINE_STATE *state = &screen->st;
  char buf[64];
  int start = col;

  if (state->counting) {
    snprintf(buf, sizeof buf, "count-in %u", state->counting);
    daw_screen_put(screen, comp, 0, col, buf, &screen->warn);
    col += ctui_utf8_width(buf) + 2;
  }

  else if (screen->count_in) {
    snprintf(buf, sizeof buf, "count-in %s", COUNT[screen->count_in]);
    daw_screen_put(screen, comp, 0, col, buf, &screen->dim);
    col += ctui_utf8_width(buf) + 2;
  }

  if (screen->punch) {
    daw_screen_put(screen, comp, 0, col, "punch", &screen->accent);
    col += 7;
  }

  return col - start;
}
