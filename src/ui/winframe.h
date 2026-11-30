#ifndef DAW_UI_WINFRAME_H
#define DAW_UI_WINFRAME_H

/* The window's own frame (g4c): the menu bar's row as its header bar,
 * when ctui-daw draws in a window of its own. The app's name and the
 * menus at the left as always, the project's name centred on the window
 * (pushed right of the menus, cut before the buttons, none when under
 * DAW_UI_FRAME_MIN_TITLE cells fit), minimize / maximize / close at the
 * right. The rest of the row is the title bar: a drag there moves the
 * window. The screen's logic, no ctui (the suites test it headless): the
 * caller measures the title in cells. */

enum {
  DAW_UI_FRAME_NONE,    /* a menu's title, or off the row */
  DAW_UI_FRAME_CAPTION, /* the title bar: the window's to move */
  DAW_UI_FRAME_MIN,
  DAW_UI_FRAME_MAX,
  DAW_UI_FRAME_CLOSE,
};

/* a button's cells (" ─ "), three of them */
#define DAW_UI_FRAME_BUTTON 3
#define DAW_UI_FRAME_MIN_TITLE 4

typedef struct {
  int cols;
  int menus_from, menus_to; /* the menus' titles' cells, [from, to) */
  int title_col, title_w;   /* the title's cells (w 0: none fits) */
  int buttons;              /* the first button's column */
} DAW_UI_FRAME;

/* the row cols wide, the menus' titles at [menus_from, menus_to), a title
 * title_w cells wide */
void daw_ui_frame_layout(DAW_UI_FRAME *f, int cols, int menus_from,
                         int menus_to, int title_w);
/* what's at col on the row: DAW_UI_FRAME_* */
int daw_ui_frame_hit(const DAW_UI_FRAME *f, int col);
/* a button's first column (part MIN, MAX or CLOSE) */
int daw_ui_frame_button_col(const DAW_UI_FRAME *f, int part);

#endif
