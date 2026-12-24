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

static Steinberg_tresult SMTG_STDMETHODCALLTYPE f_qi(void *s,
                                                     const Steinberg_TUID iid,
                                                     void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_IPlugFrame_iid)) {
    *obj = s;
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
  RECT r = {0, 0, w, h};
  AdjustWindowRectExForDpi(&r, (DWORD)GetWindowLongPtrW(win, GWL_STYLE), FALSE,
                           (DWORD)GetWindowLongPtrW(win, GWL_EXSTYLE),
                           GetDpiForWindow(win));
  *ow = (int)(r.right - r.left);
  *oh = (int)(r.bottom - r.top);
}

static Steinberg_tresult SMTG_STDMETHODCALLTYPE f_resize(
    void *s, struct Steinberg_IPlugView *view, struct Steinberg_ViewRect *r) {
  DAW_VST3_EDITOR *e = s;
  const int w = r ? r->right - r->left : 0, h = r ? r->bottom - r->top : 0;
  if (!r || w <= 0 || h <= 0 || w > 16384 || h > 16384 || !e->win) {
    return Steinberg_kInvalidArgument;
  }
  e->w = w; /* before the window's: its WM_SIZE then says nothing new */
  e->h = h;
  int ow, oh;
  outer(e->win, w, h, &ow, &oh);
  SetWindowPos(e->win, NULL, 0, 0, ow, oh,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  if (view) {
    view->lpVtbl->onSize(view, r);
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugFrameVtbl frame_vt = {f_qi, one, one, f_resize};

/* --- the window ----------------------------------------------------------- */

/* the display's scale told to a view that takes it (100 %: 1) */
static void scale(DAW_VST3_EDITOR *e, UINT dpi) {
  struct Steinberg_IPlugViewContentScaleSupport *c =
      daw_vst3_query(e->view, Steinberg_IPlugViewContentScaleSupport_iid);
  if (c) {
    c->lpVtbl->setContentScaleFactor(c, (float)dpi / 96.0f);
    c->lpVtbl->release(c);
  }
}

/* the edge at sizing dragged to r: what's inside made a size the view
 * takes, the side that isn't dragged staying */
static void constrain(DAW_VST3_EDITOR *e, WPARAM edge, RECT *r) {
  int fw, fh;
  outer(e->win, 0, 0, &fw, &fh);
  struct Steinberg_ViewRect v = {0, 0, (int)(r->right - r->left) - fw,
                                 (int)(r->bottom - r->top) - fh};
  if (e->view->lpVtbl->checkSizeConstraint(e->view, &v) !=
      Steinberg_kResultOk) {
    return;
  }
  const int w = v.right - v.left + fw, h = v.bottom - v.top + fh;
  if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) {
    r->left = r->right - w;
  } else {
    r->right = r->left + w;
  }
  if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) {
    r->top = r->bottom - h;
  } else {
    r->bottom = r->top + h;
  }
}

static LRESULT CALLBACK proc(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
  DAW_VST3_EDITOR *e = (DAW_VST3_EDITOR *)GetWindowLongPtrW(win, GWLP_USERDATA);
  if (!e) {
    return DefWindowProcW(win, msg, wp, lp);
  }
  switch (msg) {
  case WM_CLOSE:
    e->closed = 1; /* the helper's loop closes it (dispatch) */
    return 0;
  case WM_DESTROY: /* ours, or from outside: told as closed */
    e->win = NULL;
    e->closed = 1;
    return 0;
  case WM_SIZE:
    if (wp != SIZE_MINIMIZED && e->view && e->resizable &&
        (LOWORD(lp) != e->w || HIWORD(lp) != e->h)) {
      struct Steinberg_ViewRect r = {0, 0, LOWORD(lp), HIWORD(lp)};
      e->w = r.right;
      e->h = r.bottom;
      e->view->lpVtbl->onSize(e->view, &r);
    }
    return 0;
  case WM_SIZING:
    if (e->view && e->resizable) {
      constrain(e, wp, (RECT *)lp);
      return TRUE;
    }
    break;
  case WM_DPICHANGED: { /* another display's: Windows says where to */
    const RECT *r = (const RECT *)lp;
    if (e->view) {
      scale(e, HIWORD(wp));
    }
    SetWindowPos(win, NULL, r->left, r->top, r->right - r->left,
                 r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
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
  return DefWindowProcW(win, msg, wp, lp);
}

static int window(DAW_VST3_EDITOR *e, const char *title) {
  static const wchar_t NAME[] = L"ctui-daw-vst3";
  const HINSTANCE self = GetModuleHandleW(NULL);
  WNDCLASSEXW c;
  memset(&c, 0, sizeof c);
  c.cbSize = sizeof c;
  c.style = CS_DBLCLKS;
  c.lpfnWndProc = proc;
  c.hInstance = self;
  c.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
  c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
  c.lpszClassName = NAME;
  RegisterClassExW(&c); /* again: refused, the first stands */
  wchar_t t[256];
  if (!MultiByteToWideChar(CP_UTF8, 0, title, -1, t, 256)) {
    wcscpy(t, L"ctui-daw");
  }
  DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
  if (!e->resizable) {
    style &= ~(DWORD)(WS_THICKFRAME | WS_MAXIMIZEBOX);
  }
  e->win = CreateWindowExW(0, NAME, t, style, CW_USEDEFAULT, CW_USEDEFAULT,
                           e->w, e->h, NULL, NULL, self, NULL);
  if (!e->win) {
    return 0;
  }
  SetWindowLongPtrW(e->win, GWLP_USERDATA, (LONG_PTR)e);
  return 1; /* shown once the view's attached: its size settled */
}

DAW_VST3_EDITOR *daw_vst3_editor_open(struct Steinberg_Vst_IEditController *ctl,
                                      const char *title, char *err,
                                      size_t cap) {
  struct Steinberg_IPlugView *view =
      ctl ? ctl->lpVtbl->createView(ctl, "editor") : NULL;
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
  DAW_VST3_EDITOR *e = calloc(1, sizeof(*e));
  if (!e) {
    snprintf(err, cap, "out of memory");
    view->lpVtbl->release(view);
    return NULL;
  }
  e->frame.lpVtbl = &frame_vt;
  e->view = view;
  e->w = DEFAULT_W;
  e->h = DEFAULT_H;
  e->resizable = view->lpVtbl->canResize(view) == Steinberg_kResultOk;
  if (!window(e, title)) {
    snprintf(err, cap, "no window to open it in (%lu)", GetLastError());
    view->lpVtbl->release(view);
    free(e);
    return NULL;
  }
  view->lpVtbl->setFrame(view, &e->frame);
  scale(e, GetDpiForWindow(e->win)); /* before its size: that's in pixels */
  struct Steinberg_ViewRect r = {0, 0, 0, 0};
  view->lpVtbl->getSize(view, &r);
  if (r.right - r.left > 0 && r.bottom - r.top > 0) {
    e->w = r.right - r.left;
    e->h = r.bottom - r.top;
  }
  int ow, oh;
  outer(e->win, e->w, e->h, &ow, &oh);
  SetWindowPos(e->win, NULL, 0, 0, ow, oh,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  if (view->lpVtbl->attached(view, e->win, Steinberg_kPlatformTypeHWND) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor wouldn't attach to the window");
    view->lpVtbl->setFrame(view, NULL);
    e->view = NULL;
    view->lpVtbl->release(view);
    daw_vst3_editor_close(e);
    return NULL;
  }
  daw_vst3_editor_raise(e);
  return e;
}

void daw_vst3_editor_close(DAW_VST3_EDITOR *e) {
  if (!e) {
    return;
  }
  if (e->view) {
    struct Steinberg_IPlugView *view = e->view;
    e->view = NULL; /* nothing more of the window's to it */
    view->lpVtbl->removed(view);
    view->lpVtbl->setFrame(view, NULL);
    view->lpVtbl->release(view);
  }
  if (e->win) {
    HWND win = e->win;
    SetWindowLongPtrW(win, GWLP_USERDATA, 0);
    DestroyWindow(win);
  }
  free(e);
}

uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *e) {
  return (uint32_t)(uintptr_t)e->win; /* a handle's 32 bits say it all */
}

void daw_vst3_editor_raise(DAW_VST3_EDITOR *e) {
  ShowWindow(e->win, IsIconic(e->win) ? SW_RESTORE : SW_SHOWNORMAL);
  SetForegroundWindow(e->win); /* the DAW let us (vst3link.h's front) */
}

void daw_vst3_editor_size(const DAW_VST3_EDITOR *e, int *w, int *h) {
  *w = e->w;
  *h = e->h;
}

int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *e) { return !e->closed; }
