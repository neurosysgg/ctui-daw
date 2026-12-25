#define _POSIX_C_SOURCE 200809L

/* Freezing a track (d9e, Ableton's; notes/daw.md "d9d: the
 * look"): its menu's Freeze Track renders it offline (io/freeze.h) in a
 * box with its progress, Esc cancelling; done, the file is its sample
 * and the track is frozen -- an undo step -- its clips and devices out
 * of the plan and locked (daw_screen_frozen), its mixer and sends still
 * live. Unfreeze Track thaws it (the file stays, for an undo). Flatten
 * (d9f) makes a frozen track's file its clips (ui/arrange/arrange.h's
 * daw_arr_flatten); Bounce to New Track renders a track or a group the
 * same way, in the same box, onto a new audio track under it. */

#include <sys/stat.h>

#include "import/audio_clip.h"
#include "import/files.h"
#include "io/plugins/plugins.h"
#include "os/os.h"
#include "screen_internal.h"

/* where frozen (bounced) files go: the project's samples/frozen
 * (/bounced) once it's saved, else $XDG_DATA_HOME/ctui-daw/frozen (a save
 * collects them), as takes */
static int freeze_dir(const SCREEN *screen, const char *sub, char *buf,
                      size_t cap) {
  char data[4000];
  int written = screen->dir[0]
                    ? snprintf(buf, cap, "%s/samples/%s", screen->dir, sub)
                : daw_os_folder(DAW_OS_DATA, data, sizeof data)
                    ? snprintf(buf, cap, "%s/ctui-daw/%s", data, sub)
                    : -1;
  return written > 0 && (size_t)written < cap;
}

/* "WHAT NAME-N.wav" in dir, the first N not there ("/" and control
 * characters as "-") */
static int freeze_path(const char *dir, const char *what, const char *name,
                       char *buf, size_t cap) {
  char clean[128];
  snprintf(clean, sizeof clean, "%s", name);

  for (char *c = clean; *c; c++) {
    if (*c == '/' || (unsigned char)*c < 0x20) {
      *c = '-';
    }
  }

  for (int count = 1; count < 10000; count++) {
    struct stat file_info;
    int len = snprintf(buf, cap, "%s/%s %s-%d.wav", dir, what, clean, count);

    if (len <= 0 || (size_t)len >= cap) {
      return 0;
    }

    if (stat(buf, &file_info) != 0) {
      return 1;
    }
  }

  return 0;
}

int daw_screen_new_file(const SCREEN *screen, const char *sub, const char *what,
                        const char *name, char *buf, size_t cap) {
  char dir[4096];
  return freeze_dir(screen, sub, dir, sizeof dir) && daw_file_mkdirs(dir) &&
         freeze_path(dir, what, name, buf, cap);
}

static DAW_TRACK *track_by_id(SCREEN *screen, uint32_t id) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if (screen->p->tracks[i]->id == id) {
      return screen->p->tracks[i];
    }
  }

  return NULL;
}

static void stop(SCREEN *screen) {
  daw_freeze_close(screen->fz.f); /* unfinished: its file removed */
  screen->fz.f = NULL;
  daw_streamer_free(screen->fz.streamer);
  daw_streams_free(screen->fz.streams);
  screen->fz.streamer = NULL;
  screen->fz.streams = NULL;
}

static void unfreeze(SCREEN *screen, DAW_TRACK *track) {
  char label[96];
  snprintf(label, sizeof label, "Unfreeze %.60s", track->name);
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &track->frozen, sizeof track->frozen);
  daw_edit_touch(screen->h, &track->frozen_frames, sizeof track->frozen_frames);
  track->frozen = NULL;
  track->frozen_frames = 0;
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%.200s unfrozen: its devices play again.", track->name);
}

/* screen->fz.track_id's render started, its loads done */
static void go(SCREEN *screen) {
  const int bounce = screen->fz.bounce;
  size_t i = 0;

  while (i < screen->p->n_tracks &&
         screen->p->tracks[i]->id != screen->fz.track_id) {
    i++;
  }

  if (i == screen->p->n_tracks) {
    snprintf(screen->msg, sizeof screen->msg, "%s: its track's gone.",
             bounce ? "Bounce" : "Freeze");
    return;
  }

  screen->fz.streams = daw_streams_new();
  screen->fz.streamer =
      screen->fz.streams ? daw_streamer_new(screen->fz.streams) : NULL;
  screen->fz.host =
      (DAW_HOST){.streams = screen->fz.streams,
                 .pump = screen->fz.streamer ? daw_streamer_pump_cb : NULL,
                 .pump_user = screen->fz.streamer,
                 .pool = screen->pool};
  daw_plugins_bridge(&screen->fz.host, 1); /* plugins offline: every block */
  /* their instances start from the states the live ones have now */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e), 1);
  char err[512];

  screen->fz.f = daw_freeze_open(screen->p, i, screen->fz.path,
                                 &screen->fz.host, err, sizeof err);
  if (!screen->fz.f) {
    stop(screen);
    snprintf(screen->msg, sizeof screen->msg, "%s: %.600s",
             bounce ? "Bounce" : "Freeze", err);
  }
}

/* track i's render started, for a freeze or a bounce: once what's read
 * behind (samples, clips' renders) is whole, the tick starting it */
static void render(SCREEN *screen, int i, int bounce) {
  DAW_TRACK *track = screen->p->tracks[i];
  if (!daw_screen_new_file(screen, bounce ? "bounced" : "frozen",
                           bounce ? "Bounce" : "Freeze", track->name,
                           screen->fz.path, sizeof screen->fz.path)) {
    snprintf(screen->msg, sizeof screen->msg, "%s: no folder for its file.",
             bounce ? "Bounce" : "Freeze");
    return;
  }

  screen->fz.bounce = bounce;
  screen->fz.track_id = track->id;
  const size_t left = daw_screen_loads_left(screen);

  screen->fz.waiting = left > 0;
  if (left) {
    snprintf(screen->msg, sizeof screen->msg,
             "%s: waiting for %zu load%s (Esc stops it).",
             bounce ? "Bounce" : "Freeze", left, left > 1 ? "s" : "");
    return;
  }

  go(screen);
}

void daw_screen_freeze_toggle(SCREEN *screen, int i) {
  DAW_TRACK *track =
      i >= 0 && (size_t)i < screen->p->n_tracks ? screen->p->tracks[i] : NULL;
  if (!track || screen->fz.f || screen->fz.waiting) {
    return;
  }

  if (track->frozen) {
    unfreeze(screen, track);
    return;
  }

  if (track->kind != DAW_TRACK_MIDI && track->kind != DAW_TRACK_AUDIO) {
    snprintf(screen->msg, sizeof screen->msg,
             "Only a MIDI or audio track freezes.");
    return;
  }

  if (daw_export_track_hardware(screen->p, (size_t)i)) {
    /* frozen, its devices would be out of the plan: the hardware silent
     * for good, and the file silence */
    snprintf(screen->msg, sizeof screen->msg,
             "%.200s sends to hardware (MIDI Out, External Instrument): it "
             "doesn't freeze. Record what the hardware plays instead.",
             track->name);
    return;
  }

  render(screen, i, 0);
}

void daw_screen_bounce(SCREEN *screen, int i) {
  DAW_TRACK *track =
      i >= 0 && (size_t)i < screen->p->n_tracks ? screen->p->tracks[i] : NULL;
  if (!track || screen->fz.f || screen->fz.waiting) {
    return;
  }

  if (track->kind == DAW_TRACK_RETURN) {
    snprintf(screen->msg, sizeof screen->msg, "A return track doesn't bounce.");
    return;
  }

  render(screen, i, 1);
}

void daw_screen_flatten(SCREEN *screen, int i) {
  DAW_TRACK *track =
      i >= 0 && (size_t)i < screen->p->n_tracks ? screen->p->tracks[i] : NULL;
  if (!track || !track->frozen) {
    snprintf(screen->msg, sizeof screen->msg,
             "Freeze it first: flatten makes a "
             "frozen track's file its clips.");
    return;
  }

  char label[96];
  snprintf(label, sizeof label, "Flatten %.60s", track->name);
  daw_screen_edit(screen, label);

  if (!daw_arr_flatten(screen->h, screen->p, i)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Flatten: out of memory.");
    return;
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%.200s flattened: an audio track of %zu clip%s, its devices "
           "gone (ctrl+Z brings them back).",
           track->name, track->n_clips, track->n_clips == 1 ? "" : "s");
}

/* the file the track's: an undo step, the song again */
static void frozen(SCREEN *screen, DAW_TRACK *track, int64_t frames,
                   int64_t tail) {
  char cache[4096];
  char err[512];
  char label[96];

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }

  DAW_SAMPLE *sample = daw_clip_sample(screen->p, screen->fz.path, cache,
                                       DAW_SAMPLE_HEAD, err, sizeof err);
  if (!sample) {
    remove(screen->fz.path);
    daw_screen_fail(screen, "Freeze: %.600s", err);
    return;
  }

  snprintf(label, sizeof label, "Freeze %.60s", track->name);
  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, &track->frozen, sizeof track->frozen);
  daw_edit_touch(screen->h, &track->frozen_frames, sizeof track->frozen_frames);
  track->frozen = sample;
  track->frozen_frames = frames;
  daw_screen_done(screen);
  track->arm = 0; /* a frozen track takes no input (not an undo step) */
  daw_screen_route(screen);
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%.200s frozen (its tail %.1f s): its clips and devices locked, "
           "its menu unfreezes it.",
           track->name, (double)tail / screen->p->rate);
}

/* d9f: the file on a new track under `track`, an undo step */
static void bounced(SCREEN *screen, DAW_TRACK *track, int64_t frames) {
  char cache[4096];
  char err[512];
  char label[96];

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }

  DAW_SAMPLE *sample = daw_clip_sample(screen->p, screen->fz.path, cache,
                                       DAW_SAMPLE_HEAD, err, sizeof err);
  if (!sample) {
    remove(screen->fz.path);
    daw_screen_fail(screen, "Bounce: %.600s", err);
    return;
  }

  snprintf(label, sizeof label, "Bounce %.60s", track->name);
  daw_screen_edit(screen, label);
  const int at = daw_arr_bounce(
      screen->h, screen->p, daw_track_index(screen->p, track), sample, frames);

  if (at < 0) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Bounce: out of memory.");
    return;
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
  daw_screen_reinstall(screen);
  daw_screen_select_track(screen, at);
  screen->reveal = 1;

  if (daw_export_track_hardware(screen->p,
                                (size_t)daw_track_index(screen->p, track))) {
    snprintf(screen->msg, sizeof screen->msg,
             "%.150s bounced to %.200s -- without the hardware it sends to "
             "(record it first).",
             track->name, screen->p->tracks[at]->name);
    return;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "%.150s bounced to %.200s (its volume and pan, no sends; the "
           "original left as it was).",
           track->name, screen->p->tracks[at]->name);
}

void daw_screen_freeze_tick(SCREEN *screen) {
  if (screen->fz.waiting && !daw_screen_loads_left(screen)) {
    screen->fz.waiting = 0;
    go(screen);
  }

  if (!screen->fz.f) {
    return;
  }

  /* a slice a frame: the screen keeps answering */
  const long long until = daw_screen_now_ms() + 25;
  char err[512];
  int rc = 1;

  while (rc > 0 && daw_screen_now_ms() < until) {
    rc = daw_freeze_step(screen->fz.f, 4096, err, sizeof err);
  }

  if (rc > 0) {
    return;
  }

  const int64_t frames = daw_freeze_frames(screen->fz.f);
  const int64_t tail = daw_freeze_tail(screen->fz.f);
  stop(screen); /* done: its file kept */
  DAW_TRACK *track = track_by_id(screen, screen->fz.track_id);

  if (rc < 0 || !track) {
    remove(screen->fz.path);
    daw_screen_fail(screen, "%s failed: %.600s",
                    screen->fz.bounce ? "Bounce" : "Freeze",
                    rc < 0 ? err : "its track's gone");
    return;
  }

  if (screen->fz.bounce) {
    bounced(screen, track, frames);
  }

  else {
    frozen(screen, track, frames, tail);
  }
}

void daw_screen_freeze_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->fz.waiting) {
    if (keypress->type == CTUI_KEY_ESC) {
      screen->fz.waiting = 0;
      snprintf(screen->msg, sizeof screen->msg, "%s not started.",
               screen->fz.bounce ? "Bounce" : "Freeze");
    }

    return;
  }

  if (keypress->type == CTUI_KEY_ESC) {
    const int bounce = screen->fz.bounce;
    stop(screen);
    snprintf(screen->msg, sizeof screen->msg, "%s cancelled: nothing changed.",
             bounce ? "Bounce" : "Freeze");
  }
}

void daw_screen_freeze_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols) {
  if (!screen->fz.f) {
    return;
  }

  const int w = cols - 8 < 56 ? cols - 8 : 56;
  const int h = 6;
  const int x0 = (cols - w) / 2;
  const int y0 = (rows - h) / 2;
  const int y1 = y0 + h - 1;

  if (w < 30 || h > rows) {
    return;
  }

  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(screen, comp, y, x0, w, " ", &screen->text);
  }

  daw_screen_fill(screen, comp, y0, x0 + 1, w - 2, "─", &screen->accent);
  daw_screen_fill(screen, comp, y1, x0 + 1, w - 2, "─", &screen->accent);

  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(screen, comp, y, x0, "│", &screen->accent);
    daw_screen_put(screen, comp, y, x0 + w - 1, "│", &screen->accent);
  }

  daw_screen_put(screen, comp, y0, x0, "┌", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + w - 1, "┐", &screen->accent);
  daw_screen_put(screen, comp, y1, x0, "└", &screen->accent);
  daw_screen_put(screen, comp, y1, x0 + w - 1, "┘", &screen->accent);
  daw_screen_put(screen, comp, y0, x0 + 2,
                 screen->fz.bounce ? " BOUNCE " : " FREEZE ", &screen->accent);
  const DAW_TRACK *track = track_by_id(screen, screen->fz.track_id);
  char line[256];

  snprintf(line, sizeof line, "%s%s", screen->fz.bounce ? "" : "❄ ",
           track ? track->name : "");
  daw_screen_put_cut(screen, comp, y0 + 1, x0 + 2, line, w - 4, &screen->text);
  const double at = daw_freeze_progress(screen->fz.f);
  char bar[512];
  char pct[16];

  daw_ui_bar(bar, sizeof bar, at, w - 12);
  daw_screen_put(screen, comp, y0 + 2, x0 + 2, bar, &screen->accent);
  snprintf(pct, sizeof pct, "%3d %%", (int)lround(at * 100.0));
  daw_screen_put(screen, comp, y0 + 2, x0 + w - 8, pct, &screen->text);
  const int64_t tail = daw_freeze_tail(screen->fz.f);

  if (tail > 0) {
    snprintf(line, sizeof line, "the tail: %.1f s%s",
             (double)tail / screen->p->rate,
             screen->p->freeze_tail_ms ? "" : " (until it's quiet)");
  }

  else {
    snprintf(line, sizeof line, "the song, then its tail: %s",
             screen->p->freeze_tail_ms ? "fixed" : "until it's quiet");
  }

  daw_screen_put_cut(screen, comp, y0 + 3, x0 + 2, line, w - 4, &screen->dim);
  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->fz.bounce ? "Bouncing…  Esc cancels"
                                       : "Freezing…  Esc cancels",
                     w - 4, &screen->dim);
}

/* --- the lock --------------------------------------------------------------
 */

int daw_screen_frozen(SCREEN *screen, const DAW_TRACK *track) {
  if (!track || !track->frozen) {
    return 0;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "%.200s is frozen: unfreeze it first (its menu).", track->name);
  return 1;
}

/* the focused knob is the track's own mixer's (live while frozen) */
static int mixer_focused(const SCREEN *screen, const DAW_TRACK *track) {
  if (screen->focus < 0 || screen->focus >= screen->lo.n_slots) {
    return 0;
  }

  const int panel = screen->lo.slot[screen->focus].panel;
  return panel >= 0 && panel < screen->lo.n_panels &&
         !screen->lo.panel[panel].dev &&
         screen->lo.panel[panel].mixer == &track->chain.mixer;
}

int daw_screen_frozen_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || !track->frozen) {
    return 0;
  }

  switch (keypress->type) {
  case CTUI_KEY_TAB:
  case CTUI_KEY_BACKTAB:
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
  case CTUI_KEY_ESC:
  case CTUI_KEY_F6:
  case CTUI_KEY_F9:
    return 0; /* moving, leaving, recording elsewhere */
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
  case CTUI_KEY_DELETE:
  case CTUI_KEY_ENTER:
    return mixer_focused(screen, track) ? 0 : daw_screen_frozen(screen, track);
  case CTUI_KEY_CHAR:
    /* playing, the help, the keyboard's switch; letters the keyboard
     * plays (they sound nothing: no instrument) */
    if (keypress->ch == ' ' || keypress->ch == '?' || keypress->ch == 'M' ||
        (screen->keys_on &&
         !(keypress->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT)))) {
      return 0;
    }

    if (keypress->ch < 0x20 && (keypress->mods & CTUI_MOD_CTRL) &&
        !(keypress->mods & CTUI_MOD_ALT)) {
      return 0; /* ctrl+S, ctrl+Z, ... the project's, not the devices' */
    }

    return daw_screen_frozen(screen, track);
  default:
    return daw_screen_frozen(screen, track);
  }
}

/* --- the tail's setting ----------------------------------------------------
 */

int daw_screen_freeze_tail_items(SCREEN *screen, CTUI_POPMENU_ITEM *sub) {
  static const struct {
    const char *label;
    int ms;
  } TAILS[] = {{"&Auto (until it's quiet)", 0},
               {"&1 s", 1000},
               {"&2 s", 2000},
               {"&4 s", 4000},
               {"&8 s", 8000},
               {"1&6 s", 16000}};
  int count = 0;

  for (size_t i = 0; i < sizeof TAILS / sizeof *TAILS; i++) {
    sub[count++] = (CTUI_POPMENU_ITEM){
        .label = TAILS[i].label,
        .act = DAW_SCREEN_ACT_FREEZE_TAIL,
        .arg = TAILS[i].ms,
        .flags =
            CTUI_POPMENU_RADIO | ((int)screen->p->freeze_tail_ms == TAILS[i].ms
                                      ? CTUI_POPMENU_CHECKED
                                      : 0)};
  }

  return count;
}
