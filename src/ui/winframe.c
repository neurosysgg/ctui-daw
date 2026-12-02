#include "ui/winframe.h"

void daw_ui_frame_layout(DAW_UI_FRAME *f, int cols, int menus_from,
                         int menus_to, int title_w, int meter_w) {
  f->cols = cols;
  f->menus_from = menus_from;
  f->menus_to = menus_to;
  /* the title: a cell's gap either side of it */
  const int lo = menus_to + 1;
  f->meter_col = cols - 1 - meter_w;
  f->meter_w = meter_w;
  if (meter_w <= 0 || f->meter_col - 1 - lo < DAW_UI_FRAME_MIN_TITLE) {
    f->meter_col = cols;
    f->meter_w = 0;
  }
  const int hi = f->meter_col - 1;
  /* centred; moved left off what's at the right, then cut */
  int col = (cols - title_w) / 2;
  if (col + title_w > hi) {
    col = hi - title_w;
  }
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
  if (col < DAW_UI_FRAME_BUTTONS_W) {
    const int k = col / DAW_UI_FRAME_BUTTON;
    return k == 0   ? DAW_UI_FRAME_CLOSE
           : k == 1 ? DAW_UI_FRAME_MIN
                    : DAW_UI_FRAME_MAX;
  }
  if (col >= f->menus_from && col < f->menus_to) {
    return DAW_UI_FRAME_NONE;
  }
  return DAW_UI_FRAME_CAPTION;
}

int daw_ui_frame_button_col(const DAW_UI_FRAME *f, int part) {
  (void)f;
  return part == DAW_UI_FRAME_CLOSE ? 0
         : part == DAW_UI_FRAME_MIN ? DAW_UI_FRAME_BUTTON
                                    : 2 * DAW_UI_FRAME_BUTTON;
}
