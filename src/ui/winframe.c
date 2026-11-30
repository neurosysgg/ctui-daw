#include "ui/winframe.h"

void daw_ui_frame_layout(DAW_UI_FRAME *f, int cols, int menus_from,
                         int menus_to, int title_w) {
  f->cols = cols;
  f->menus_from = menus_from;
  f->menus_to = menus_to;
  f->buttons = cols - 3 * DAW_UI_FRAME_BUTTON;
  if (f->buttons < menus_to) {
    f->buttons = menus_to;
  }
  /* a cell's gap either side of it */
  const int lo = menus_to + 1, hi = f->buttons - 1;
  int col = (cols - title_w) / 2;
  if (col < lo) {
    col = lo;
  }
  int w = title_w;
  if (col + w > hi) {
    w = hi - col;
  }
  f->title_col = col;
  f->title_w = w >= DAW_UI_FRAME_MIN_TITLE ? w : 0;
}

int daw_ui_frame_hit(const DAW_UI_FRAME *f, int col) {
  if (col < 0 || col >= f->cols) {
    return DAW_UI_FRAME_NONE;
  }
  if (col >= f->menus_from && col < f->menus_to) {
    return DAW_UI_FRAME_NONE;
  }
  if (col < f->buttons) {
    return DAW_UI_FRAME_CAPTION;
  }
  const int k = (col - f->buttons) / DAW_UI_FRAME_BUTTON;
  return k == 0   ? DAW_UI_FRAME_MIN
         : k == 1 ? DAW_UI_FRAME_MAX
         : k == 2 ? DAW_UI_FRAME_CLOSE
                  : DAW_UI_FRAME_NONE;
}

int daw_ui_frame_button_col(const DAW_UI_FRAME *f, int part) {
  return f->buttons + (part - DAW_UI_FRAME_MIN) * DAW_UI_FRAME_BUTTON;
}
