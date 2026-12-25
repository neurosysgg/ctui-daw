#ifndef DAW_UI_WINFRAME_H
#define DAW_UI_WINFRAME_H

/* The window's own frame (g4c): the menu bar's row as its header bar,
 * when ctui-daw draws in a window of its own. Close / minimize / maximize
 * at the left (macOS's order, ctui-wm's frames'), then the app's name and
 * the menus, the title (the transport's state, the position, the
 * project's name) centred on the window (pushed right of the menus, left
 * of the meter, cut before it, none when under DAW_UI_FRAME_MIN_TITLE
 * cells fit), the load meter at the right. The rest of the row, the
 * meter's cells too, is the title bar: a drag there moves the window. The
 * screen's logic, no ctui (the suites test it headless): the caller
 * measures the title in cells and puts the menus after the buttons. */

enum {
  DAW_UI_FRAME_NONE,    /* a menu's title, or off the row */
  DAW_UI_FRAME_CAPTION, /* the title bar: the window's to move */
  DAW_UI_FRAME_MIN,
  DAW_UI_FRAME_MAX,
  DAW_UI_FRAME_CLOSE,
};

/* a button's cells (" ─ "), three of them, then a cell's gap before
 * what follows on the row */
#define DAW_UI_FRAME_BUTTON 3
#define DAW_UI_FRAME_BUTTONS_W (3 * DAW_UI_FRAME_BUTTON)
#define DAW_UI_FRAME_LEFT (DAW_UI_FRAME_BUTTONS_W + 1)
#define DAW_UI_FRAME_MIN_TITLE 4

typedef struct {
  int cols;
  int menus_from, menus_to; /* the menus' titles' cells, [from, to) */
  int title_col, title_w;   /* the title's cells (w 0: none fits) */
  int meter_col, meter_w;   /* the load meter's cells (w 0: no room) */
} DAW_UI_FRAME;

/* the row cols wide, the menus' titles at [menus_from, menus_to) (from
 * DAW_UI_FRAME_LEFT on), a title title_w cells wide, the meter meter_w (a
 * cell's gap before the row's end; left out unless DAW_UI_FRAME_MIN_TITLE
 * cells are left for a title) */
void daw_ui_frame_layout(DAW_UI_FRAME *frame, int cols, int menus_from,
                         int menus_to, int title_w, int meter_w);
/* what's at col on the row: DAW_UI_FRAME_* */
int daw_ui_frame_hit(const DAW_UI_FRAME *frame, int col);
/* a button's first column (part MIN, MAX or CLOSE) */
int daw_ui_frame_button_col(const DAW_UI_FRAME *frame, int part);

#endif
