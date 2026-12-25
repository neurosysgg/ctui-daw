#include "ui/winframe.h"

void daw_ui_frame_layout(DAW_UI_FRAME *frame, int cols, int menus_from,
                         int menus_to, int title_w, int meter_w) {
  frame->cols = cols;
  frame->menus_from = menus_from;
  frame->menus_to = menus_to;
  /* the title: a cell's gap either side of it */
  const int lo = menus_to + 1;

  frame->meter_col = cols - 1 - meter_w;
  frame->meter_w = meter_w;

  if (meter_w <= 0 || frame->meter_col - 1 - lo < DAW_UI_FRAME_MIN_TITLE) {
    frame->meter_col = cols;
    frame->meter_w = 0;
  }

  const int hi = frame->meter_col - 1;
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

  frame->title_col = col;
  frame->title_w = w >= DAW_UI_FRAME_MIN_TITLE ? w : 0;
}

int daw_ui_frame_hit(const DAW_UI_FRAME *frame, int col) {
  if (col < 0 || col >= frame->cols) {
    return DAW_UI_FRAME_NONE;
  }

  if (col < DAW_UI_FRAME_BUTTONS_W) {
    const int idx = col / DAW_UI_FRAME_BUTTON;
    return idx == 0   ? DAW_UI_FRAME_CLOSE
           : idx == 1 ? DAW_UI_FRAME_MIN
                      : DAW_UI_FRAME_MAX;
  }

  if (col >= frame->menus_from && col < frame->menus_to) {
    return DAW_UI_FRAME_NONE;
  }

  return DAW_UI_FRAME_CAPTION;
}

int daw_ui_frame_button_col(const DAW_UI_FRAME *frame, int part) {
  (void)frame;
  return part == DAW_UI_FRAME_CLOSE ? 0
         : part == DAW_UI_FRAME_MIN ? DAW_UI_FRAME_BUTTON
                                    : 2 * DAW_UI_FRAME_BUTTON;
}
