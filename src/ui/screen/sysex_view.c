/* The librarian's box (m5b): Edit > SysEx... receives a synth's dump --
 * the MIDI sources listed, the one under the cursor listened to, the
 * messages and bytes counted as they come, Enter names a .syx to save
 * them in (~/Documents/ctui-daw/SysEx), Esc drops them; a .syx from the
 * browser sends -- the MIDI outputs listed, + and - its gap, Enter sends
 * it a message at a time, Esc stops it, or closes. The port picked gets
 * a slot in the patch while the box is open (input_view.c's). */

#include "import/files.h"
#include "screen.h"
#include "screen_internal.h"

#define GAP_MS 20.0 /* config.json's sysex_gap_ms when it says none */

static const DAW_DRIVER_PORT *lines(const SCREEN *screen, size_t *count) {
  *count = screen->sx.send ? screen->n_ports : screen->n_msrcs;
  return screen->sx.send ? screen->ports : screen->msrcs;
}

/* the port under the cursor named the box's, the patch sent again */
static void pick(SCREEN *screen) {
  size_t len;
  const DAW_DRIVER_PORT *port = lines(screen, &len);

  screen->sx.sel = len ? (screen->sx.sel + (int)len) % (int)len : 0;
  snprintf(screen->sx.port, sizeof screen->sx.port, "%s",
           len ? port[screen->sx.sel].name : "");
  daw_screen_patch(screen);
}

/* the cursor on the port named before, if it's there */
static void find_port(SCREEN *screen) {
  size_t len;
  const DAW_DRIVER_PORT *port = lines(screen, &len);

  screen->sx.sel = 0;
  for (size_t i = 0; i < len; i++) {
    if (!strcmp(port[i].name, screen->sx.port)) {
      screen->sx.sel = (int)i;
    }
  }

  pick(screen);
}

static void drain(SCREEN *screen) {
  static uint8_t buf[DAW_MIDI_SYSEX_MAX];
  uint8_t slot;
  size_t idx;

  while ((idx = daw_engine_sysex_seen(screen->e, buf, sizeof buf, &slot)) > 0) {
    if (screen->sx.on && !screen->sx.send && !screen->sx.naming &&
        slot == screen->sx.slot &&
        !daw_ui_dump_add(&screen->sx.dump, buf, idx)) {
      daw_screen_fail(screen, "Out of memory.");
    }
  }
}

void daw_screen_sysex_open(SCREEN *screen) {
  if (screen->sx.sending) {
    snprintf(screen->msg, sizeof screen->msg, "A SysEx is still being sent.");
    return;
  }

  daw_screen_sources(screen);
  drain(screen); /* what came before: not this dump's */
  daw_ui_dump_clear(&screen->sx.dump);
  screen->sx.on = 1;
  screen->sx.send = screen->sx.naming = 0;
  find_port(screen);
}

void daw_screen_sysex_send_open(SCREEN *screen, const char *path) {
  if (screen->sx.sending) {
    snprintf(screen->msg, sizeof screen->msg, "A SysEx is still being sent.");
    return;
  }

  char err[512];
  DAW_SYX syx;

  if (!daw_syx_read(path, &syx, err, sizeof err)) {
    daw_screen_fail(screen, "%.500s", err);
    return;
  }

  daw_syx_free(&screen->sx.syx);
  screen->sx.syx = syx;
  snprintf(screen->sx.file, sizeof screen->sx.file, "%s", path);

  if (screen->sx.gap_ms <= 0) {
    screen->sx.gap_ms = daw_screen_config_number("sysex_gap_ms", GAP_MS);
  }

  daw_screen_sources(screen);
  screen->sx.on = screen->sx.send = 1;
  screen->sx.naming = 0;
  find_port(screen);
}

/* the box shut: a dump dropped, a send stopped (its messages kept until
 * the engine's done with them: daw_screen_sysex_tick) */
static void close_box(SCREEN *screen) {
  if (screen->sx.sending) {
    atomic_store(&screen->sx.job.cancel, 1);
  }

  screen->sx.on = 0;
  daw_ui_dump_clear(&screen->sx.dump);
  daw_screen_patch(screen);
}

static void save(SCREEN *screen) {
  char dir[4096];
  char path[4400];
  char err[512];

  if (!daw_ui_sysex_dir(dir, sizeof dir) || !daw_file_mkdirs(dir) ||
      !daw_ui_sysex_path(dir, screen->sx.name, path, sizeof path)) {
    daw_screen_fail(screen, "No folder for SysEx (%.500s).", dir);
    return;
  }

  if (!daw_syx_write(path, screen->sx.dump.bytes, screen->sx.dump.n, err,
                     sizeof err)) {
    daw_screen_fail(screen, "Not saved: %.500s", err);
    return;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "%zu messages (%zu bytes) saved in %.300s", screen->sx.dump.msgs,
           screen->sx.dump.n, path);
  close_box(screen);
}

static void send_go(SCREEN *screen) {
  if (!screen->sx.port[0] || screen->sx.slot == 0xff) {
    snprintf(screen->msg, sizeof screen->msg, "No MIDI output to send to.");
    return;
  }

  const DAW_SYX *syx = &screen->sx.syx;
  screen->sx.job = (DAW_ENGINE_SYSEX){
      syx->bytes,
      syx->at,
      syx->len,
      syx->n,
      screen->sx.slot,
      (uint32_t)lround(screen->sx.gap_ms * screen->p->rate / 1000.0),
      0,
      0,
      0};

  if (!daw_engine_sysex_send(screen->e, &screen->sx.job)) {
    snprintf(screen->msg, sizeof screen->msg, "The engine is busy: try again.");
    return;
  }

  screen->sx.sending = 1;
  daw_driver_active(screen->d, 1);
}

void daw_screen_sysex_tick(SCREEN *screen) {
  if (screen->e) {
    drain(screen);
  }

  if (screen->sx.sending && atomic_load(&screen->sx.job.done)) {
    const uint32_t sent = atomic_load(&screen->sx.job.sent);
    snprintf(screen->msg, sizeof screen->msg,
             "%u of %zu SysEx messages sent%s.", sent, screen->sx.syx.n,
             sent < screen->sx.syx.n ? " (stopped)" : "");
    screen->sx.sending = 0;

    if (!screen->sx.on) {
      daw_syx_free(&screen->sx.syx);
    }
  }
}

void daw_screen_sysex_free(SCREEN *screen) {
  /* after the engine's freed (its done set) */
  daw_ui_dump_clear(&screen->sx.dump);
  daw_syx_free(&screen->sx.syx);
}

void daw_screen_sysex_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (screen->sx.naming) {
    const size_t len = strlen(screen->sx.name);
    if (keypress->type == CTUI_KEY_ESC) {
      screen->sx.naming = 0;
    }

    else if (keypress->type == CTUI_KEY_ENTER) {
      screen->sx.naming = 0;
      save(screen);
    }

    else if (keypress->type == CTUI_KEY_CHAR &&
             (keypress->ch == 0x7f || keypress->ch == 8)) {
      if (len) {
        screen->sx.name[len - 1] = '\0';
      }
    }

    else if (keypress->type == CTUI_KEY_CHAR && keypress->ch >= 0x20 &&
             keypress->ch < 0x7f && len + 1 < sizeof screen->sx.name) {
      screen->sx.name[len] = (char)keypress->ch;
      screen->sx.name[len + 1] = '\0';
    }

    return;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    if (screen->sx.sending) {
      atomic_store(&screen->sx.job.cancel, 1);
    }

    else {
      close_box(screen);
    }

    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (!screen->sx.sending) {
      screen->sx.sel += keypress->type == CTUI_KEY_UP ? -1 : 1;
      pick(screen);
      daw_ui_dump_clear(&screen->sx.dump); /* another port's, from now */
    }

    return;
  case CTUI_KEY_ENTER:
    if (screen->sx.send && !screen->sx.sending) {
      send_go(screen);
    }

    else if (!screen->sx.send && screen->sx.dump.msgs) {
      screen->sx.naming = 1;
      snprintf(screen->sx.name, sizeof screen->sx.name, "Dump");
    }

    return;
  case CTUI_KEY_CHAR:
    if (screen->sx.send && !screen->sx.sending &&
        (keypress->ch == '+' || keypress->ch == '=' || keypress->ch == '-')) {
      const double gap_ms =
          screen->sx.gap_ms + (keypress->ch == '-' ? -5.0 : 5.0);
      screen->sx.gap_ms = gap_ms < 0 ? 0 : gap_ms > 1000 ? 1000 : gap_ms;
    }

    else if (screen->sx.send && !screen->sx.sending && keypress->ch == 'c' &&
             daw_screen_roll_sysex_put(screen, &screen->sx.syx,
                                       screen->sx.gap_ms)) {
      close_box(screen); /* m5c: into the open clip at the roll's cursor */
    }

    return;
  default:
    return;
  }
}

void daw_screen_sysex_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                           int cols) {
  size_t len;
  const DAW_DRIVER_PORT *port = lines(screen, &len);
  const int shown = (int)(len ? len : 1) < 10 ? (int)(len ? len : 1) : 10;
  int w = 56;
  int h = shown + 7;

  w = w > cols ? cols : w;
  h = h > rows ? rows : h;
  const int y0 = (rows - h) / 2;
  const int x0 = (cols - w) / 2;
  const int y1 = y0 + h - 1;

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
  char text[160];

  if (screen->sx.send) {
    const char *slash = strrchr(screen->sx.file, '/');
    snprintf(text, sizeof text, " SYSEX: SEND %.100s ",
             slash ? slash + 1 : screen->sx.file);
  }

  else {
    snprintf(text, sizeof text, " SYSEX: RECEIVE ");
  }

  daw_screen_put_cut(screen, comp, y0, x0 + 2, text, w - 4, &screen->accent);
  daw_screen_put_cut(screen, comp, y0 + 1, x0 + 2,
                     screen->sx.send ? "To:" : "From (listening):", w - 4,
                     &screen->dim);
  const int top = screen->sx.sel - shown / 2 < 0 ? 0
                  : screen->sx.sel - shown / 2 > (int)len - shown
                      ? ((int)len - shown > 0 ? (int)len - shown : 0)
                      : screen->sx.sel - shown / 2;

  for (int k = 0; k < shown; k++) {
    const int i = top + k;
    const int y = y0 + 2 + k;

    if (!len) {
      daw_screen_put_cut(screen, comp, y, x0 + 2,
                         screen->sx.send ? "No MIDI outputs: plug a synth in."
                                         : "No MIDI inputs: plug a synth in.",
                         w - 4, &screen->dim);
      break;
    }

    if (i >= (int)len) {
      break;
    }

    const CTUI_CELL *style = i == screen->sx.sel ? &screen->sel : &screen->text;
    daw_screen_fill(screen, comp, y, x0 + 1, w - 2, " ", style);
    daw_screen_put_cut(screen, comp, y, x0 + 2, port[i].desc, w - 4, style);
  }

  char line[256];
  const int ys = y0 + 3 + shown;

  if (screen->sx.send) {
    const uint32_t sent = atomic_load(&screen->sx.job.sent);
    if (screen->sx.sending) {
      snprintf(line, sizeof line, "Sending: %u of %zu messages", sent,
               screen->sx.syx.n);
    }

    else {
      snprintf(line, sizeof line, "%zu messages, %zu bytes; %.0f ms between",
               screen->sx.syx.n, screen->sx.syx.n_bytes, screen->sx.gap_ms);
    }
  }

  else if (screen->sx.naming) {
    snprintf(line, sizeof line, "Save as: %s▏", screen->sx.name);
  }

  else {
    snprintf(line, sizeof line, "%zu messages, %zu bytes", screen->sx.dump.msgs,
             screen->sx.dump.n);
  }

  daw_screen_put_cut(screen, comp, ys, x0 + 2, line, w - 4,
                     screen->sx.naming || screen->sx.sending ? &screen->accent
                                                             : &screen->text);
  daw_screen_put_cut(screen, comp, y1 - 1, x0 + 2,
                     screen->sx.naming    ? "Enter save  Esc back"
                     : screen->sx.sending ? "Esc stop"
                     : screen->sx.send
                         ? "↑↓ port  + - gap  Enter send  c clip  Esc close"
                     : screen->sx.dump.msgs
                         ? "↑↓ port  Enter save  Esc drop"
                         : "↑↓ port  start the dump on the synth  Esc close",
                     w - 4, &screen->dim);
}
