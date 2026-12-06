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
static int freeze_dir(const SCREEN *s, const char *sub, char *buf, size_t cap) {
  char data[4000];
  int n = s->dir[0] ? snprintf(buf, cap, "%s/samples/%s", s->dir, sub)
          : daw_os_folder(DAW_OS_DATA, data, sizeof data)
              ? snprintf(buf, cap, "%s/ctui-daw/%s", data, sub)
              : -1;
  return n > 0 && (size_t)n < cap;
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
  for (int n = 1; n < 10000; n++) {
    struct stat st;
    int len = snprintf(buf, cap, "%s/%s %s-%d.wav", dir, what, clean, n);
    if (len <= 0 || (size_t)len >= cap) {
      return 0;
    }
    if (stat(buf, &st) != 0) {
      return 1;
    }
  }
  return 0;
}

int daw_screen_new_file(const SCREEN *s, const char *sub, const char *what,
                        const char *name, char *buf, size_t cap) {
  char dir[4096];
  return freeze_dir(s, sub, dir, sizeof dir) && daw_file_mkdirs(dir) &&
         freeze_path(dir, what, name, buf, cap);
}

static DAW_TRACK *track_by_id(SCREEN *s, uint32_t id) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (s->p->tracks[i]->id == id) {
      return s->p->tracks[i];
    }
  }
  return NULL;
}

static void stop(SCREEN *s) {
  daw_freeze_close(s->fz.f); /* unfinished: its file removed */
  s->fz.f = NULL;
  daw_streamer_free(s->fz.streamer);
  daw_streams_free(s->fz.streams);
  s->fz.streamer = NULL;
  s->fz.streams = NULL;
}

static void unfreeze(SCREEN *s, DAW_TRACK *t) {
  char label[96];
  snprintf(label, sizeof label, "Unfreeze %.60s", t->name);
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &t->frozen, sizeof t->frozen);
  daw_edit_touch(s->h, &t->frozen_frames, sizeof t->frozen_frames);
  t->frozen = NULL;
  t->frozen_frames = 0;
  daw_screen_done(s);
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg, "%.200s unfrozen: its devices play again.",
           t->name);
}

/* s->fz.track_id's render started, its loads done */
static void go(SCREEN *s) {
  const int bounce = s->fz.bounce;
  size_t i = 0;
  while (i < s->p->n_tracks && s->p->tracks[i]->id != s->fz.track_id) {
    i++;
  }
  if (i == s->p->n_tracks) {
    snprintf(s->msg, sizeof s->msg, "%s: its track's gone.",
             bounce ? "Bounce" : "Freeze");
    return;
  }
  s->fz.streams = daw_streams_new();
  s->fz.streamer = s->fz.streams ? daw_streamer_new(s->fz.streams) : NULL;
  s->fz.host = (DAW_HOST){.streams = s->fz.streams,
                          .pump = s->fz.streamer ? daw_streamer_pump_cb : NULL,
                          .pump_user = s->fz.streamer,
                          .pool = s->pool};
  daw_plugins_bridge(&s->fz.host, 1); /* plugins offline: every block */
  /* their instances start from the states the live ones have now */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1);
  char err[512];
  s->fz.f = daw_freeze_open(s->p, i, s->fz.path, &s->fz.host, err, sizeof err);
  if (!s->fz.f) {
    stop(s);
    snprintf(s->msg, sizeof s->msg, "%s: %.600s", bounce ? "Bounce" : "Freeze",
             err);
  }
}

/* track i's render started, for a freeze or a bounce: once what's read
 * behind (samples, clips' renders) is whole, the tick starting it */
static void render(SCREEN *s, int i, int bounce) {
  DAW_TRACK *t = s->p->tracks[i];
  if (!daw_screen_new_file(s, bounce ? "bounced" : "frozen",
                           bounce ? "Bounce" : "Freeze", t->name, s->fz.path,
                           sizeof s->fz.path)) {
    snprintf(s->msg, sizeof s->msg, "%s: no folder for its file.",
             bounce ? "Bounce" : "Freeze");
    return;
  }
  s->fz.bounce = bounce;
  s->fz.track_id = t->id;
  const size_t left = daw_screen_loads_left(s);
  s->fz.waiting = left > 0;
  if (left) {
    snprintf(s->msg, sizeof s->msg,
             "%s: waiting for %zu file%s and render%s to load (Esc stops).",
             bounce ? "Bounce" : "Freeze", left, left > 1 ? "s" : "",
             left > 1 ? "s" : "");
    return;
  }
  go(s);
}

void daw_screen_freeze_toggle(SCREEN *s, int i) {
  DAW_TRACK *t = i >= 0 && (size_t)i < s->p->n_tracks ? s->p->tracks[i] : NULL;
  if (!t || s->fz.f || s->fz.waiting) {
    return;
  }
  if (t->frozen) {
    unfreeze(s, t);
    return;
  }
  if (t->kind != DAW_TRACK_MIDI && t->kind != DAW_TRACK_AUDIO) {
    snprintf(s->msg, sizeof s->msg, "Only a MIDI or audio track freezes.");
    return;
  }
  if (daw_export_track_hardware(s->p, (size_t)i)) {
    /* frozen, its devices would be out of the plan: the hardware silent
     * for good, and the file silence */
    snprintf(s->msg, sizeof s->msg,
             "%.200s sends to hardware (MIDI Out, External Instrument): it "
             "doesn't freeze. Record what the hardware plays instead.",
             t->name);
    return;
  }
  render(s, i, 0);
}

void daw_screen_bounce(SCREEN *s, int i) {
  DAW_TRACK *t = i >= 0 && (size_t)i < s->p->n_tracks ? s->p->tracks[i] : NULL;
  if (!t || s->fz.f || s->fz.waiting) {
    return;
  }
  if (t->kind == DAW_TRACK_RETURN) {
    snprintf(s->msg, sizeof s->msg, "A return track doesn't bounce.");
    return;
  }
  render(s, i, 1);
}

void daw_screen_flatten(SCREEN *s, int i) {
  DAW_TRACK *t = i >= 0 && (size_t)i < s->p->n_tracks ? s->p->tracks[i] : NULL;
  if (!t || !t->frozen) {
    snprintf(s->msg, sizeof s->msg,
             "Freeze it first: flatten makes a "
             "frozen track's file its clips.");
    return;
  }
  char label[96];
  snprintf(label, sizeof label, "Flatten %.60s", t->name);
  daw_screen_edit(s, label);
  if (!daw_arr_flatten(s->h, s->p, i)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Flatten: out of memory.");
    return;
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%.200s flattened: an audio track of %zu clip%s, its devices "
           "gone (ctrl+Z brings them back).",
           t->name, t->n_clips, t->n_clips == 1 ? "" : "s");
}

/* the file the track's: an undo step, the song again */
static void frozen(SCREEN *s, DAW_TRACK *t, int64_t frames, int64_t tail) {
  char cache[4096], err[512], label[96];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }
  DAW_SAMPLE *smp = daw_clip_sample(s->p, s->fz.path, cache, DAW_SAMPLE_HEAD,
                                    err, sizeof err);
  if (!smp) {
    remove(s->fz.path);
    daw_screen_fail(s, "Freeze: %.600s", err);
    return;
  }
  snprintf(label, sizeof label, "Freeze %.60s", t->name);
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, &t->frozen, sizeof t->frozen);
  daw_edit_touch(s->h, &t->frozen_frames, sizeof t->frozen_frames);
  t->frozen = smp;
  t->frozen_frames = frames;
  daw_screen_done(s);
  t->arm = 0; /* a frozen track takes no input (not an undo step) */
  daw_screen_route(s);
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%.200s frozen (its tail %.1f s): its clips and devices locked, "
           "its menu unfreezes it.",
           t->name, (double)tail / s->p->rate);
}

/* d9f: the file on a new track under t, an undo step */
static void bounced(SCREEN *s, DAW_TRACK *t, int64_t frames) {
  char cache[4096], err[512], label[96];
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    cache[0] = '\0';
  }
  DAW_SAMPLE *smp = daw_clip_sample(s->p, s->fz.path, cache, DAW_SAMPLE_HEAD,
                                    err, sizeof err);
  if (!smp) {
    remove(s->fz.path);
    daw_screen_fail(s, "Bounce: %.600s", err);
    return;
  }
  snprintf(label, sizeof label, "Bounce %.60s", t->name);
  daw_screen_edit(s, label);
  const int at =
      daw_arr_bounce(s->h, s->p, daw_track_index(s->p, t), smp, frames);
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Bounce: out of memory.");
    return;
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
  daw_screen_reinstall(s);
  daw_screen_select_track(s, at);
  s->reveal = 1;
  if (daw_export_track_hardware(s->p, (size_t)daw_track_index(s->p, t))) {
    snprintf(s->msg, sizeof s->msg,
             "%.150s bounced to %.200s -- without the hardware it sends to "
             "(record it first).",
             t->name, s->p->tracks[at]->name);
    return;
  }
  snprintf(s->msg, sizeof s->msg,
           "%.150s bounced to %.200s (its volume and pan, no sends; the "
           "original left as it was).",
           t->name, s->p->tracks[at]->name);
}

void daw_screen_freeze_tick(SCREEN *s) {
  if (s->fz.waiting && !daw_screen_loads_left(s)) {
    s->fz.waiting = 0;
    go(s);
  }
  if (!s->fz.f) {
    return;
  }
  /* a slice a frame: the screen keeps answering */
  const long long until = daw_screen_now_ms() + 25;
  char err[512];
  int r = 1;
  while (r > 0 && daw_screen_now_ms() < until) {
    r = daw_freeze_step(s->fz.f, 4096, err, sizeof err);
  }
  if (r > 0) {
    return;
  }
  const int64_t frames = daw_freeze_frames(s->fz.f);
  const int64_t tail = daw_freeze_tail(s->fz.f);
  stop(s); /* done: its file kept */
  DAW_TRACK *t = track_by_id(s, s->fz.track_id);
  if (r < 0 || !t) {
    remove(s->fz.path);
    daw_screen_fail(s, "%s failed: %.600s", s->fz.bounce ? "Bounce" : "Freeze",
                    r < 0 ? err : "its track's gone");
    return;
  }
  if (s->fz.bounce) {
    bounced(s, t, frames);
  } else {
    frozen(s, t, frames, tail);
  }
}

void daw_screen_freeze_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->fz.waiting) {
    if (k->type == CTUI_KEY_ESC) {
      s->fz.waiting = 0;
      snprintf(s->msg, sizeof s->msg, "%s not started.",
               s->fz.bounce ? "Bounce" : "Freeze");
    }
    return;
  }
  if (k->type == CTUI_KEY_ESC) {
    const int bounce = s->fz.bounce;
    stop(s);
    snprintf(s->msg, sizeof s->msg, "%s cancelled: nothing changed.",
             bounce ? "Bounce" : "Freeze");
  }
}

void daw_screen_freeze_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  if (!s->fz.f) {
    return;
  }
  const int w = cols - 8 < 56 ? cols - 8 : 56, h = 6;
  const int x0 = (cols - w) / 2, y0 = (rows - h) / 2, y1 = y0 + h - 1;
  if (w < 30 || h > rows) {
    return;
  }
  for (int y = y0; y <= y1; y++) {
    daw_screen_fill(s, c, y, x0, w, " ", &s->text);
  }
  daw_screen_fill(s, c, y0, x0 + 1, w - 2, "─", &s->accent);
  daw_screen_fill(s, c, y1, x0 + 1, w - 2, "─", &s->accent);
  for (int y = y0 + 1; y < y1; y++) {
    daw_screen_put(s, c, y, x0, "│", &s->accent);
    daw_screen_put(s, c, y, x0 + w - 1, "│", &s->accent);
  }
  daw_screen_put(s, c, y0, x0, "┌", &s->accent);
  daw_screen_put(s, c, y0, x0 + w - 1, "┐", &s->accent);
  daw_screen_put(s, c, y1, x0, "└", &s->accent);
  daw_screen_put(s, c, y1, x0 + w - 1, "┘", &s->accent);
  daw_screen_put(s, c, y0, x0 + 2, s->fz.bounce ? " BOUNCE " : " FREEZE ",
                 &s->accent);
  const DAW_TRACK *t = track_by_id(s, s->fz.track_id);
  char line[256];
  snprintf(line, sizeof line, "%s%s", s->fz.bounce ? "" : "❄ ",
           t ? t->name : "");
  daw_screen_put_cut(s, c, y0 + 1, x0 + 2, line, w - 4, &s->text);
  const double at = daw_freeze_progress(s->fz.f);
  char bar[512], pct[16];
  daw_ui_bar(bar, sizeof bar, at, w - 12);
  daw_screen_put(s, c, y0 + 2, x0 + 2, bar, &s->accent);
  snprintf(pct, sizeof pct, "%3d %%", (int)lround(at * 100.0));
  daw_screen_put(s, c, y0 + 2, x0 + w - 8, pct, &s->text);
  const int64_t tail = daw_freeze_tail(s->fz.f);
  if (tail > 0) {
    snprintf(line, sizeof line, "the tail: %.1f s%s", (double)tail / s->p->rate,
             s->p->freeze_tail_ms ? "" : " (until it's quiet)");
  } else {
    snprintf(line, sizeof line, "the song, then its tail: %s",
             s->p->freeze_tail_ms ? "fixed" : "until it's quiet");
  }
  daw_screen_put_cut(s, c, y0 + 3, x0 + 2, line, w - 4, &s->dim);
  daw_screen_put_cut(s, c, y1 - 1, x0 + 2,
                     s->fz.bounce ? "Bouncing…  Esc cancels"
                                  : "Freezing…  Esc cancels",
                     w - 4, &s->dim);
}

/* --- the lock --------------------------------------------------------------
 */

int daw_screen_frozen(SCREEN *s, const DAW_TRACK *t) {
  if (!t || !t->frozen) {
    return 0;
  }
  snprintf(s->msg, sizeof s->msg,
           "%.200s is frozen: unfreeze it first (its menu).", t->name);
  return 1;
}

/* the focused knob is the track's own mixer's (live while frozen) */
static int mixer_focused(const SCREEN *s, const DAW_TRACK *t) {
  if (s->focus < 0 || s->focus >= s->lo.n_slots) {
    return 0;
  }
  const int pn = s->lo.slot[s->focus].panel;
  return pn >= 0 && pn < s->lo.n_panels && !s->lo.panel[pn].dev &&
         s->lo.panel[pn].mixer == &t->chain.mixer;
}

int daw_screen_frozen_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->frozen) {
    return 0;
  }
  switch (k->type) {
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
    return mixer_focused(s, t) ? 0 : daw_screen_frozen(s, t);
  case CTUI_KEY_CHAR:
    /* playing, the help, the keyboard's switch; letters the keyboard
     * plays (they sound nothing: no instrument) */
    if (k->ch == ' ' || k->ch == '?' || k->ch == 'M' ||
        (s->keys_on && !(k->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT)))) {
      return 0;
    }
    if (k->ch < 0x20 && (k->mods & CTUI_MOD_CTRL) &&
        !(k->mods & CTUI_MOD_ALT)) {
      return 0; /* ctrl+S, ctrl+Z, ... the project's, not the devices' */
    }
    return daw_screen_frozen(s, t);
  default:
    return daw_screen_frozen(s, t);
  }
}

/* --- the tail's setting ----------------------------------------------------
 */

int daw_screen_freeze_tail_items(SCREEN *s, CTUI_POPMENU_ITEM *sub) {
  static const struct {
    const char *label;
    int ms;
  } TAILS[] = {{"&Auto (until it's quiet)", 0},
               {"&1 s", 1000},
               {"&2 s", 2000},
               {"&4 s", 4000},
               {"&8 s", 8000},
               {"1&6 s", 16000}};
  int n = 0;
  for (size_t i = 0; i < sizeof TAILS / sizeof *TAILS; i++) {
    sub[n++] = (CTUI_POPMENU_ITEM){
        .label = TAILS[i].label,
        .act = DAW_SCREEN_ACT_FREEZE_TAIL,
        .arg = TAILS[i].ms,
        .flags = CTUI_POPMENU_RADIO | ((int)s->p->freeze_tail_ms == TAILS[i].ms
                                           ? CTUI_POPMENU_CHECKED
                                           : 0)};
  }
  return n;
}
