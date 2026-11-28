#ifndef DAW_UI_SYSEX_H
#define DAW_UI_SYSEX_H

#include <stddef.h>
#include <stdint.h>

/* The librarian on the screen (m5b): a dump received from a port, kept
 * as it came, and where SysEx files are kept -- the screen's logic, no
 * ctui and no driver (the suites test it headless). */

typedef struct {
  uint8_t *bytes; /* the messages, one after another */
  size_t n, cap;
  size_t msgs;
} DAW_UI_DUMP;

/* a message (n bytes) after the others; 0 out of memory */
int daw_ui_dump_add(DAW_UI_DUMP *d, const uint8_t *b, size_t n);
void daw_ui_dump_clear(DAW_UI_DUMP *d);

/* where SysEx files are kept: $CTUI_DAW_SYSEX (an absolute path), else
 * ~/Documents/ctui-daw/SysEx; 0 with no home or when it doesn't fit */
int daw_ui_sysex_dir(char *out, size_t cap);
/* name's file there: "DIR/NAME.syx" (a '/' in it as '-', ".syx" said
 * once, "Dump" for none); 0 when it doesn't fit */
int daw_ui_sysex_path(const char *dir, const char *name, char *buf, size_t cap);

#endif
