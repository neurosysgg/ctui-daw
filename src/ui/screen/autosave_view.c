#define _POSIX_C_SOURCE 200809L
#include "import/autosave.h"
#include "screen.h"
#include "screen_internal.h"
#include <stdio.h>
#include <time.h>

/* The autosave's screen side (import/autosave.h): written from the tick
 * while there are unsaved changes, dropped by a save or a quit, offered
 * when a project opens with one left over. On the UI's thread: the text
 * can't be read beside edits, and a project's is a few ms. */

void daw_screen_autosave_drop(SCREEN *s) {
  if (s->auto_file[0]) {
    remove(s->auto_file);
    s->auto_file[0] = '\0';
  }
}

void daw_screen_autosave_tick(SCREEN *s, long long now) {
  if (!s->auto_ms) {
    return;
  }
  if (!daw_history_dirty(s->h)) {
    daw_screen_autosave_drop(s); /* undone back to what's saved */
    return;
  }
  const uint64_t serial = daw_history_serial(s->h);
  if ((serial == s->auto_serial && s->auto_file[0]) ||
      now - s->auto_last < s->auto_ms || s->drag || daw_history_busy(s->h)) {
    return;
  }
  char path[4096], err[512];
  s->auto_last = now;
  if (!daw_autosave_path(s->dir, path, sizeof path)) {
    return;
  }
  if (!daw_autosave_write(s->p, path, err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "Not autosaved: %.400s", err);
    return;
  }
  s->auto_serial = serial;
  snprintf(s->auto_file, sizeof s->auto_file, "%s", path);
}

/* 1 when one's offered: the menu up, the line saying why */
int daw_screen_autosave_offer(SCREEN *s) {
  time_t when;
  if (!daw_autosave_pending(s->dir, s->auto_old, sizeof s->auto_old, &when)) {
    return 0;
  }
  struct tm tm;
  char at[32];
  localtime_r(&when, &tm);
  strftime(at, sizeof at, "%b %d %H:%M", &tm);
  s->n_menu_text = 0;
  s->menu_items[0] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(s, "&Restore the changes from %s", at),
      .act = DAW_SCREEN_ACT_RECOVER,
      .arg = 1};
  s->menu_items[1] = (CTUI_POPMENU_ITEM){
      .label = s->dir[0] ? "&Keep what's saved" : "&Start empty",
      .act = DAW_SCREEN_ACT_RECOVER};
  snprintf(s->msg, sizeof s->msg,
           "Changes left by a session that ended early.");
  daw_screen_menu_show(s, 2, DAW_SCREEN_BAR_H + s->w.h / 3, s->w.w / 3);
  return 1;
}
