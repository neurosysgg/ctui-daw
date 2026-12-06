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

static const DAW_DRIVER_PORT *lines(const SCREEN *s, size_t *n) {
  *n = s->sx.send ? s->n_ports : s->n_msrcs;
  return s->sx.send ? s->ports : s->msrcs;
}

/* the port under the cursor named the box's, the patch sent again */
static void pick(SCREEN *s) {
  size_t n;
  const DAW_DRIVER_PORT *l = lines(s, &n);
  s->sx.sel = n ? (s->sx.sel + (int)n) % (int)n : 0;
  snprintf(s->sx.port, sizeof s->sx.port, "%s", n ? l[s->sx.sel].name : "");
  daw_screen_patch(s);
}

/* the cursor on the port named before, if it's there */
static void find_port(SCREEN *s) {
  size_t n;
  const DAW_DRIVER_PORT *l = lines(s, &n);
  s->sx.sel = 0;
  for (size_t i = 0; i < n; i++) {
    if (!strcmp(l[i].name, s->sx.port)) {
      s->sx.sel = (int)i;
    }
  }
  pick(s);
}

static void drain(SCREEN *s) {
  static uint8_t buf[DAW_MIDI_SYSEX_MAX];
  uint8_t slot;
  size_t k;
  while ((k = daw_engine_sysex_seen(s->e, buf, sizeof buf, &slot)) > 0) {
    if (s->sx.on && !s->sx.send && !s->sx.naming && slot == s->sx.slot &&
        !daw_ui_dump_add(&s->sx.dump, buf, k)) {
      daw_screen_fail(s, "Out of memory.");
    }
  }
}

void daw_screen_sysex_open(SCREEN *s) {
  if (s->sx.sending) {
    snprintf(s->msg, sizeof s->msg, "A SysEx is still being sent.");
    return;
  }
  daw_screen_sources(s);
  drain(s); /* what came before: not this dump's */
  daw_ui_dump_clear(&s->sx.dump);
  s->sx.on = 1;
  s->sx.send = s->sx.naming = 0;
  find_port(s);
}

void daw_screen_sysex_send_open(SCREEN *s, const char *path) {
  if (s->sx.sending) {
    snprintf(s->msg, sizeof s->msg, "A SysEx is still being sent.");
    return;
  }
  char err[512];
  DAW_SYX x;
  if (!daw_syx_read(path, &x, err, sizeof err)) {
    daw_screen_fail(s, "%.500s", err);
    return;
  }
  daw_syx_free(&s->sx.syx);
  s->sx.syx = x;
  snprintf(s->sx.file, sizeof s->sx.file, "%s", path);
  if (s->sx.gap_ms <= 0) {
    s->sx.gap_ms = daw_screen_config_number("sysex_gap_ms", GAP_MS);
  }
  daw_screen_sources(s);
  s->sx.on = s->sx.send = 1;
  s->sx.naming = 0;
  find_port(s);
}

/* the box shut: a dump dropped, a send stopped (its messages kept until
 * the engine's done with them: daw_screen_sysex_tick) */
static void close_box(SCREEN *s) {
  if (s->sx.sending) {
    atomic_store(&s->sx.job.cancel, 1);
  }
  s->sx.on = 0;
  daw_ui_dump_clear(&s->sx.dump);
  daw_screen_patch(s);
}

static void save(SCREEN *s) {
  char dir[4096], path[4400], err[512];
  if (!daw_ui_sysex_dir(dir, sizeof dir) || !daw_file_mkdirs(dir) ||
      !daw_ui_sysex_path(dir, s->sx.name, path, sizeof path)) {
    daw_screen_fail(s, "No folder for SysEx (%.500s).", dir);
    return;
  }
  if (!daw_syx_write(path, s->sx.dump.bytes, s->sx.dump.n, err, sizeof err)) {
    daw_screen_fail(s, "Not saved: %.500s", err);
    return;
  }
  snprintf(s->msg, sizeof s->msg, "%zu messages (%zu bytes) saved in %.300s",
           s->sx.dump.msgs, s->sx.dump.n, path);
  close_box(s);
}

static void send_go(SCREEN *s) {
  if (!s->sx.port[0] || s->sx.slot == 0xff) {
    snprintf(s->msg, sizeof s->msg, "No MIDI output to send to.");
    return;
  }
  const DAW_SYX *x = &s->sx.syx;
  s->sx.job = (DAW_ENGINE_SYSEX){
      x->bytes,   x->at,
      x->len,     x->n,
      s->sx.slot, (uint32_t)lround(s->sx.gap_ms * s->p->rate / 1000.0),
      0,          0,
      0};
  if (!daw_engine_sysex_send(s->e, &s->sx.job)) {
    snprintf(s->msg, sizeof s->msg, "The engine is busy: try again.");
    return;
  }
  s->sx.sending = 1;
  daw_driver_active(s->d, 1);
}

void daw_screen_sysex_tick(SCREEN *s) {
  if (s->e) {
    drain(s);
  }
  if (s->sx.sending && atomic_load(&s->sx.job.done)) {
    const uint32_t sent = atomic_load(&s->sx.job.sent);
    snprintf(s->msg, sizeof s->msg, "%u of %zu SysEx messages sent%s.", sent,
             s->sx.syx.n, sent < s->sx.syx.n ? " (stopped)" : "");
    s->sx.sending = 0;
    if (!s->sx.on) {
      daw_syx_free(&s->sx.syx);
    }
  }
}

void daw_screen_sysex_free(SCREEN *s) {
  /* after the engine's freed (its done set) */
  daw_ui_dump_clear(&s->sx.dump);
  daw_syx_free(&s->sx.syx);
}

void daw_screen_sysex_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (s->sx.naming) {
    const size_t n = strlen(s->sx.name);
    if (k->type == CTUI_KEY_ESC) {
      s->sx.naming = 0;
    } else if (k->type == CTUI_KEY_ENTER) {
      s->sx.naming = 0;
      save(s);
    } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
      if (n) {
        s->sx.name[n - 1] = '\0';
      }
    } else if (k->type == CTUI_KEY_CHAR && k->ch >= 0x20 && k->ch < 0x7f &&
               n + 1 < sizeof s->sx.name) {
      s->sx.name[n] = (char)k->ch;
      s->sx.name[n + 1] = '\0';
    }
    return;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    if (s->sx.sending) {
      atomic_store(&s->sx.job.cancel, 1);
    } else {
      close_box(s);
    }
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (!s->sx.sending) {
      s->sx.sel += k->type == CTUI_KEY_UP ? -1 : 1;
      pick(s);
      daw_ui_dump_clear(&s->sx.dump); /* another port's, from now */
    }
    return;
  case CTUI_KEY_ENTER:
    if (s->sx.send && !s->sx.sending) {
      send_go(s);
    } else if (!s->sx.send && s->sx.dump.msgs) {
      s->sx.naming = 1;
      snprintf(s->sx.name, sizeof s->sx.name, "Dump");
    }
    return;
  case CTUI_KEY_CHAR:
    if (s->sx.send && !s->sx.sending &&
        (k->ch == '+' || k->ch == '=' || k->ch == '-')) {
      const double g = s->sx.gap_ms + (k->ch == '-' ? -5.0 : 5.0);
      s->sx.gap_ms = g < 0 ? 0 : g > 1000 ? 1000 : g;
    } else if (s->sx.send && !s->sx.sending && k->ch == 'c' &&
               daw_screen_roll_sysex_put(s, &s->sx.syx, s->sx.gap_ms)) {
      close_box(s); /* m5c: into the open clip at the roll's cursor */
    }
    return;
  default:
    return;
  }
}

void daw_screen_sysex_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  size_t n;
  const DAW_DRIVER_PORT *l = lines(s, &n);
  const int shown = (int)(n ? n : 1) < 10 ? (int)(n ? n : 1) : 10;
  int w = 56, h = shown + 7;
  w = w > cols ? cols : w;
  h = h > rows ? rows : h;
  const int y0 = (rows - h) / 2, x0 = (cols - w) / 2, y1 = y0 + h - 1;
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
  char t[160];
  if (s->sx.send) {
    const char *b = strrchr(s->sx.file, '/');
    snprintf(t, sizeof t, " SYSEX: SEND %.100s ", b ? b + 1 : s->sx.file);
  } else {
    snprintf(t, sizeof t, " SYSEX: RECEIVE ");
  }
  daw_screen_put_cut(s, c, y0, x0 + 2, t, w - 4, &s->accent);
  daw_screen_put_cut(s, c, y0 + 1, x0 + 2,
                     s->sx.send ? "To:" : "From (listening):", w - 4, &s->dim);
  const int top = s->sx.sel - shown / 2 < 0 ? 0
                  : s->sx.sel - shown / 2 > (int)n - shown
                      ? ((int)n - shown > 0 ? (int)n - shown : 0)
                      : s->sx.sel - shown / 2;
  for (int k = 0; k < shown; k++) {
    const int i = top + k;
    const int y = y0 + 2 + k;
    if (!n) {
      daw_screen_put_cut(s, c, y, x0 + 2,
                         s->sx.send ? "No MIDI outputs: plug a synth in."
                                    : "No MIDI inputs: plug a synth in.",
                         w - 4, &s->dim);
      break;
    }
    if (i >= (int)n) {
      break;
    }
    const CTUI_CELL *st = i == s->sx.sel ? &s->sel : &s->text;
    daw_screen_fill(s, c, y, x0 + 1, w - 2, " ", st);
    daw_screen_put_cut(s, c, y, x0 + 2, l[i].desc, w - 4, st);
  }
  char line[256];
  const int ys = y0 + 3 + shown;
  if (s->sx.send) {
    const uint32_t sent = atomic_load(&s->sx.job.sent);
    if (s->sx.sending) {
      snprintf(line, sizeof line, "Sending: %u of %zu messages", sent,
               s->sx.syx.n);
    } else {
      snprintf(line, sizeof line, "%zu messages, %zu bytes; %.0f ms between",
               s->sx.syx.n, s->sx.syx.n_bytes, s->sx.gap_ms);
    }
  } else if (s->sx.naming) {
    snprintf(line, sizeof line, "Save as: %s▏", s->sx.name);
  } else {
    snprintf(line, sizeof line, "%zu messages, %zu bytes", s->sx.dump.msgs,
             s->sx.dump.n);
  }
  daw_screen_put_cut(s, c, ys, x0 + 2, line, w - 4,
                     s->sx.naming || s->sx.sending ? &s->accent : &s->text);
  daw_screen_put_cut(
      s, c, y1 - 1, x0 + 2,
      s->sx.naming      ? "Enter save  Esc back"
      : s->sx.sending   ? "Esc stop"
      : s->sx.send      ? "↑↓ port  + - gap  Enter send  c clip  Esc close"
      : s->sx.dump.msgs ? "↑↓ port  Enter save  Esc drop"
                        : "↑↓ port  start the dump on the synth  Esc close",
      w - 4, &s->dim);
}
