#ifndef DAW_UI_PALETTE_H
#define DAW_UI_PALETTE_H

#include <stddef.h>

/* The DAW's own colours (notes/settings.md st2), beside the look's (ctui's
 * roles: face, accent, text...): the pictures' background and lines, the
 * device panels' colour sets, the meters' zones, the track colours, the
 * keys, the frozen tint. A role each for the colours used all over; a
 * colour of one place only (a tint) follows the role nearest it by
 * default -- moved by as much as that role moved -- so a theme that changes
 * a role takes its tints along, and the default palette gives the bits
 * there were before it.
 *
 * The current palette is the UI thread's (every picture is painted
 * there). */

enum {
  DAW_PAL_BG,     /* the pictures' background */
  DAW_PAL_GRID,   /* their grid */
  DAW_PAL_MID,    /* zero / unity lines, tracks, the dry curve */
  DAW_PAL_LINE,   /* light lines */
  DAW_PAL_WHITE,  /* focus, the lit, text on colour */
  DAW_PAL_DARK,   /* edges, halos, text on light colour */
  DAW_PAL_PANEL,  /* a clip's waveform background */
  DAW_PAL_GREY,   /* the muted */
  DAW_PAL_OFF,    /* a part switched off or taken */
  DAW_PAL_COLD,   /* lift, handles, the pictures' accent */
  DAW_PAL_DEEP,   /* a darker blue line */
  DAW_PAL_HOT,    /* cut, squash */
  DAW_PAL_AMBER,  /* handles, response lines */
  DAW_PAL_ORANGE, /* the EQ's curve */
  DAW_PAL_GREEN,  /* the meters' safe zone, notes */
  DAW_PAL_YELLOW, /* ... the warm zone, a gate */
  DAW_PAL_RED,    /* ... the hot zone */
  DAW_PAL_LIMIT,  /* a limiter's ceiling */
  DAW_PAL_FROZEN, /* a frozen track's tint */
  DAW_PAL_ROLES
};

#define DAW_PAL_TRACKS 8

typedef struct {
  unsigned char role[DAW_PAL_ROLES][3];
  unsigned char track[DAW_PAL_TRACKS][3]; /* tracks without a colour */
} DAW_UI_PALETTE;

extern const DAW_UI_PALETTE daw_ui_palette_default;
/* the current one: daw_ui_palette_set's */
extern DAW_UI_PALETTE daw_ui_palette;
/* the roles' names as a theme file has them ("bg", "grid", ...) */
extern const char *const daw_ui_palette_names[DAW_PAL_ROLES];

/* `palette` the current palette, every device panel's colour set made from it
 * */
void daw_ui_palette_set(const DAW_UI_PALETTE *palette);

/* the role a default colour follows: its own when it is one, else the
 * nearest */
int daw_ui_pal_role(const unsigned char def[3]);
/* def (a colour of the default palette) as the current one has it */
void daw_ui_pal(const unsigned char def[3], unsigned char out[3]);
/* ... into one of a ring of buffers (good for a few at a time) */
const unsigned char *daw_ui_pal_c(const unsigned char def[3]);
/* role `idx` now */
const unsigned char *daw_ui_pal_get(int idx);

/* "#rrggbb" (or "rrggbb") into out: 1, 0 when it isn't one */
int daw_ui_pal_hex(const char *text, unsigned char out[3]);

#endif
