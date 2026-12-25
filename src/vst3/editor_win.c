/* editor.h on Windows: the plugin's view attached to a window of the
 * helper's (HWND). A window of its own, not one owned by the DAW's: an
 * owner in another process ties the two's input together, and a plugin
 * that hangs would hold the DAW up with it. Its messages come through the
 * helper's loop (hosting_win.c) or any a plugin runs meanwhile. */

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "editor.h"

#define DEFAULT_W 400 /* a view that won't say its size */
#define DEFAULT_H 300

struct DAW_VST3_EDITOR {
  struct Steinberg_IPlugFrame frame; /* first: the frame is the editor */
  struct Steinberg_IPlugView *view;
  HWND win;
  int w, h, resizable, closed;
};

/* --- the frame ------------------------------------------------------------ */

static Steinberg_tresult SMTG_STDMETHODCALLTYPE f_qi(void *self,
                                                     const Steinberg_TUID iid,
                                                     void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_IPlugFrame_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }

  *obj = NULL;
  return Steinberg_kNoInterface;
}

/* the editor owns it; its count isn't what frees it */
static Steinberg_uint32 SMTG_STDMETHODCALLTYPE one(void *self) {
  (void)self;
  return 1;
}

/* the window's whole size for w x h inside it */
static void outer(HWND win, int w, int h, int *ow, int *oh) {
  RECT rect = {0, 0, w, h};
  AdjustWindowRectExForDpi(&rect, (DWORD)GetWindowLongPtrW(win, GWL_STYLE),
                           FALSE, (DWORD)GetWindowLongPtrW(win, GWL_EXSTYLE),
                           GetDpiForWindow(win));
  *ow = (int)(rect.right - rect.left);
  *oh = (int)(rect.bottom - rect.top);
}

static Steinberg_tresult SMTG_STDMETHODCALLTYPE
f_resize(void *self, struct Steinberg_IPlugView *view,
         struct Steinberg_ViewRect *rect) {
  DAW_VST3_EDITOR *editor = self;
  const int w = rect ? rect->right - rect->left : 0;
  const int h = rect ? rect->bottom - rect->top : 0;

  if (!rect || w <= 0 || h <= 0 || w > 16384 || h > 16384 || !editor->win) {
    return Steinberg_kInvalidArgument;
  }

  editor->w = w; /* before the window's: its WM_SIZE then says nothing new */
  editor->h = h;
  int old_w;
  int old_h;
  outer(editor->win, w, h, &old_w, &old_h);
  SetWindowPos(editor->win, NULL, 0, 0, old_w, old_h,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

  if (view) {
    view->lpVtbl->onSize(view, rect);
  }

  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugFrameVtbl frame_vt = {f_qi, one, one, f_resize};

/* --- the window ----------------------------------------------------------- */

/* the display's scale told to a view that takes it (100 %: 1) */
static void scale(DAW_VST3_EDITOR *editor, UINT dpi) {
  struct Steinberg_IPlugViewContentScaleSupport *support =
      daw_vst3_query(editor->view, Steinberg_IPlugViewContentScaleSupport_iid);
  if (support) {
    support->lpVtbl->setContentScaleFactor(support, (float)dpi / 96.0f);
    support->lpVtbl->release(support);
  }
}

/* the edge at sizing dragged to `rect`: what's inside made a size the view
 * takes, the side that isn't dragged staying */
static void constrain(DAW_VST3_EDITOR *editor, WPARAM edge, RECT *rect) {
  int fw;
  int fh;
  outer(editor->win, 0, 0, &fw, &fh);

  struct Steinberg_ViewRect view_rect = {0, 0,
                                         (int)(rect->right - rect->left) - fw,
                                         (int)(rect->bottom - rect->top) - fh};
  if (editor->view->lpVtbl->checkSizeConstraint(editor->view, &view_rect) !=
      Steinberg_kResultOk) {
    return;
  }

  const int w = view_rect.right - view_rect.left + fw;
  const int h = view_rect.bottom - view_rect.top + fh;

  if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) {
    rect->left = rect->right - w;
  }

  else {
    rect->right = rect->left + w;
  }

  if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) {
    rect->top = rect->bottom - h;
  }

  else {
    rect->bottom = rect->top + h;
  }
}

static LRESULT CALLBACK proc(HWND win, UINT msg, WPARAM wparam, LPARAM lp) {
  DAW_VST3_EDITOR *editor =
      (DAW_VST3_EDITOR *)GetWindowLongPtrW(win, GWLP_USERDATA);
  if (!editor) {
    return DefWindowProcW(win, msg, wparam, lp);
  }

  switch (msg) {
  case WM_CLOSE:
    editor->closed = 1; /* the helper's loop closes it (dispatch) */
    return 0;
  case WM_DESTROY: /* ours, or from outside: told as closed */
    editor->win = NULL;
    editor->closed = 1;
    return 0;
  case WM_SIZE:
    if (wparam != SIZE_MINIMIZED && editor->view && editor->resizable &&
        (LOWORD(lp) != editor->w || HIWORD(lp) != editor->h)) {
      struct Steinberg_ViewRect rect = {0, 0, LOWORD(lp), HIWORD(lp)};
      editor->w = rect.right;
      editor->h = rect.bottom;
      editor->view->lpVtbl->onSize(editor->view, &rect);
    }

    return 0;
  case WM_SIZING:
    if (editor->view && editor->resizable) {
      constrain(editor, wparam, (RECT *)lp);
      return TRUE;
    }

    break;
  case WM_DPICHANGED: { /* another display's: Windows says where to */
    const RECT *rect = (const RECT *)lp;
    if (editor->view) {
      scale(editor, HIWORD(wparam));
    }

    SetWindowPos(win, NULL, rect->left, rect->top, rect->right - rect->left,
                 rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
    return 0;
  }

  case WM_SETFOCUS: /* the keys are the plugin's */
    if (GetWindow(win, GW_CHILD)) {
      SetFocus(GetWindow(win, GW_CHILD));
    }

    return 0;
  default:
    break;
  }

  return DefWindowProcW(win, msg, wparam, lp);
}

static int window(DAW_VST3_EDITOR *editor, const char *title) {
  static const wchar_t NAME[] = L"ctui-daw-vst3";
  const HINSTANCE self = GetModuleHandleW(NULL);
  WNDCLASSEXW window_class;
  memset(&window_class, 0, sizeof window_class);
  window_class.cbSize = sizeof window_class;
  window_class.style = CS_DBLCLKS;
  window_class.lpfnWndProc = proc;
  window_class.hInstance = self;
  window_class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  window_class.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
  window_class.lpszClassName = NAME;
  RegisterClassExW(&window_class); /* again: refused, the first stands */
  wchar_t text[256];

  if (!MultiByteToWideChar(CP_UTF8, 0, title, -1, text, 256)) {
    wcscpy(text, L"ctui-daw");
  }

  DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
  if (!editor->resizable) {
    style &= ~(DWORD)(WS_THICKFRAME | WS_MAXIMIZEBOX);
  }

  editor->win =
      CreateWindowExW(0, NAME, text, style, CW_USEDEFAULT, CW_USEDEFAULT,
                      editor->w, editor->h, NULL, NULL, self, NULL);
  if (!editor->win) {
    return 0;
  }

  SetWindowLongPtrW(editor->win, GWLP_USERDATA, (LONG_PTR)editor);
  return 1; /* shown once the view's attached: its size settled */
}

DAW_VST3_EDITOR *
daw_vst3_editor_open(struct Steinberg_Vst_IEditController *controller,
                     const char *title, char *err, size_t cap) {
  struct Steinberg_IPlugView *view =
      controller ? controller->lpVtbl->createView(controller, "editor") : NULL;
  if (!view) {
    snprintf(err, cap, "it has no editor of its own");
    return NULL;
  }

  if (view->lpVtbl->isPlatformTypeSupported(
          view, Steinberg_kPlatformTypeHWND) != Steinberg_kResultOk) {
    snprintf(err, cap, "its editor doesn't draw in a window of Windows'");
    view->lpVtbl->release(view);
    return NULL;
  }

  DAW_VST3_EDITOR *editor = calloc(1, sizeof(*editor));
  if (!editor) {
    snprintf(err, cap, "out of memory");
    view->lpVtbl->release(view);
    return NULL;
  }

  editor->frame.lpVtbl = &frame_vt;
  editor->view = view;
  editor->w = DEFAULT_W;
  editor->h = DEFAULT_H;
  editor->resizable = view->lpVtbl->canResize(view) == Steinberg_kResultOk;

  if (!window(editor, title)) {
    snprintf(err, cap, "no window to open it in (%lu)", GetLastError());
    view->lpVtbl->release(view);
    free(editor);

    return NULL;
  }

  view->lpVtbl->setFrame(view, &editor->frame);
  scale(editor,
        GetDpiForWindow(editor->win)); /* before its size: that's in pixels */
  struct Steinberg_ViewRect rect = {0, 0, 0, 0};

  view->lpVtbl->getSize(view, &rect);
  if (rect.right - rect.left > 0 && rect.bottom - rect.top > 0) {
    editor->w = rect.right - rect.left;
    editor->h = rect.bottom - rect.top;
  }

  int old_w;
  int old_h;
  outer(editor->win, editor->w, editor->h, &old_w, &old_h);
  SetWindowPos(editor->win, NULL, 0, 0, old_w, old_h,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

  if (view->lpVtbl->attached(view, editor->win, Steinberg_kPlatformTypeHWND) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor wouldn't attach to the window");
    view->lpVtbl->setFrame(view, NULL);
    editor->view = NULL;
    view->lpVtbl->release(view);
    daw_vst3_editor_close(editor);

    return NULL;
  }

  daw_vst3_editor_raise(editor);
  return editor;
}

void daw_vst3_editor_close(DAW_VST3_EDITOR *editor) {
  if (!editor) {
    return;
  }

  if (editor->view) {
    struct Steinberg_IPlugView *view = editor->view;
    editor->view = NULL; /* nothing more of the window's to it */
    view->lpVtbl->removed(view);
    view->lpVtbl->setFrame(view, NULL);
    view->lpVtbl->release(view);
  }

  if (editor->win) {
    HWND win = editor->win;
    SetWindowLongPtrW(win, GWLP_USERDATA, 0);
    DestroyWindow(win);
  }

  free(editor);
}

uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *editor) {
  return (uint32_t)(uintptr_t)editor->win; /* a handle's 32 bits say it all */
}

void daw_vst3_editor_raise(DAW_VST3_EDITOR *editor) {
  ShowWindow(editor->win, IsIconic(editor->win) ? SW_RESTORE : SW_SHOWNORMAL);
  SetForegroundWindow(editor->win); /* the DAW let us (vst3link.h's front) */
}

void daw_vst3_editor_size(const DAW_VST3_EDITOR *editor, int *w, int *h) {
  *w = editor->w;
  *h = editor->h;
}

int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *editor) {
  return !editor->closed;
}
