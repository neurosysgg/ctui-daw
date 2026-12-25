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

void daw_screen_autosave_drop(SCREEN *screen) {
  if (screen->auto_file[0]) {
    remove(screen->auto_file);
    screen->auto_file[0] = '\0';
  }
}

void daw_screen_autosave_tick(SCREEN *screen, long long now) {
  if (!screen->auto_ms) {
    return;
  }

  if (!daw_history_dirty(screen->h)) {
    daw_screen_autosave_drop(screen); /* undone back to what's saved */
    return;
  }

  const uint64_t serial = daw_history_serial(screen->h);
  if ((serial == screen->auto_serial && screen->auto_file[0]) ||
      now - screen->auto_last < screen->auto_ms || screen->drag ||
      daw_history_busy(screen->h)) {
    return;
  }

  char path[4096];
  char err[512];

  screen->auto_last = now;
  if (!daw_autosave_path(screen->dir, path, sizeof path)) {
    return;
  }

  if (!daw_autosave_write(screen->p, path, err, sizeof err)) {
    daw_screen_fail(screen, "Not autosaved: %.400s", err);
    return;
  }

  screen->auto_serial = serial;
  snprintf(screen->auto_file, sizeof screen->auto_file, "%s", path);
}

/* 1 when one's offered: the menu up, the line saying why */
int daw_screen_autosave_offer(SCREEN *screen) {
  time_t when;
  if (!daw_autosave_pending(screen->dir, screen->auto_old,
                            sizeof screen->auto_old, &when)) {
    return 0;
  }

  struct tm date;
  char at[32];

  localtime_r(&when, &date);
  strftime(at, sizeof at, "%b %d %H:%M", &date);
  screen->n_menu_text = 0;
  screen->menu_items[0] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_menu_text(screen, "&Restore the changes from %s", at),
      .act = DAW_SCREEN_ACT_RECOVER,
      .arg = 1};
  screen->menu_items[1] = (CTUI_POPMENU_ITEM){
      .label = screen->dir[0] ? "&Keep what's saved" : "&Start empty",
      .act = DAW_SCREEN_ACT_RECOVER};
  snprintf(screen->msg, sizeof screen->msg,
           "Changes left by a session that ended early.");
  daw_screen_menu_show(screen, 2, DAW_SCREEN_BAR_H + screen->w.h / 3,
                       screen->w.w / 3);

  return 1;
}
