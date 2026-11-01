#define _GNU_SOURCE

#include "editor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb.h>

#include "runloop.h"

#define DEFAULT_W 400 /* a view that won't say its size */
#define DEFAULT_H 300

struct DAW_VST3_EDITOR {
  struct Steinberg_IPlugFrame frame; /* first: the frame is the editor */
  DAW_VST3_LOOP *loop; /* the process's, what's registered through it ours */
  struct Steinberg_IPlugView *view;
  xcb_connection_t *x;
  xcb_window_t win;
  xcb_atom_t protocols, delete_window, hints_type;
  int w, h, resizable, closed;
};

#define SELF(type, member, p)                                                  \
  ((type *)(void *)((char *)(p) - offsetof(type, member)))

/* --- the frame and its run loop ------------------------------------------ */

/* the run loop is asked of the frame (its loop answers as the frame for
 * the rest) */
static Steinberg_tresult f_qi(void *s, const Steinberg_TUID iid, void **obj) {
  DAW_VST3_EDITOR *e = SELF(DAW_VST3_EDITOR, frame, s);
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_IPlugFrame_iid)) {
    *obj = &e->frame;
  } else if (daw_vst3_tuid_eq(iid, Steinberg_Linux_IRunLoop_iid)) {
    *obj = daw_vst3_loop_iface(e->loop);
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  return Steinberg_kResultOk;
}

/* the editor owns it; its count isn't what frees it */
static Steinberg_uint32 one(void *self) {
  (void)self;
  return 1;
}

/* the size hints: fixed at the plugin's size, even for a view that
 * resizes (it does so itself: Surge's zoom) -- a window manager floats
 * a fixed window at its own size (ctui-wm's river WM, sway) where it
 * would tile another */
static void hints(DAW_VST3_EDITOR *e) {
  uint32_t h[18] = {0};
  h[0] = 16 | 32; /* PMinSize, PMaxSize */
  h[5] = h[7] = (uint32_t)e->w;
  h[6] = h[8] = (uint32_t)e->h;
  xcb_change_property(e->x, XCB_PROP_MODE_REPLACE, e->win,
                      XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32, 18,
                      h);
}

static Steinberg_tresult f_resize(void *s, struct Steinberg_IPlugView *view,
                                  struct Steinberg_ViewRect *r) {
  DAW_VST3_EDITOR *e = SELF(DAW_VST3_EDITOR, frame, s);
  int w = r ? r->right - r->left : 0, h = r ? r->bottom - r->top : 0;
  if (!r || w <= 0 || h <= 0 || w > 16384 || h > 16384) {
    return Steinberg_kInvalidArgument;
  }
  e->w = w;
  e->h = h;
  hints(e);
  const uint32_t size[2] = {(uint32_t)w, (uint32_t)h};
  xcb_configure_window(
      e->x, e->win, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
  xcb_flush(e->x);
  if (view) {
    view->lpVtbl->onSize(view, r);
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugFrameVtbl frame_vt = {f_qi, one, one, f_resize};

/* --- the window ----------------------------------------------------------- */

static xcb_atom_t atom(xcb_connection_t *x, const char *name) {
  xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(
      x, xcb_intern_atom(x, 0, (uint16_t)strlen(name), name), NULL);
  xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
  free(r);
  return a;
}

static void text_prop(DAW_VST3_EDITOR *e, xcb_atom_t prop, xcb_atom_t type,
                      const char *s, size_t len) {
  xcb_change_property(e->x, XCB_PROP_MODE_REPLACE, e->win, prop, type, 8,
                      (uint32_t)len, s);
}

static int window(DAW_VST3_EDITOR *e, const char *title, char *err,
                  size_t cap) {
  int screen_no;
  e->x = xcb_connect(NULL, &screen_no);
  if (xcb_connection_has_error(e->x)) {
    snprintf(err, cap, "no X display to open it on (%s)",
             getenv("DISPLAY") ? getenv("DISPLAY") : "DISPLAY unset");
    return 0;
  }
  xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(e->x));
  for (int i = 0; i < screen_no && it.rem; i++) {
    xcb_screen_next(&it);
  }
  xcb_screen_t *scr = it.data;
  e->win = xcb_generate_id(e->x);
  const uint32_t values[2] = {scr->black_pixel,
                              XCB_EVENT_MASK_STRUCTURE_NOTIFY};
  xcb_create_window(e->x, XCB_COPY_FROM_PARENT, e->win, scr->root, 0, 0,
                    (uint16_t)e->w, (uint16_t)e->h, 0,
                    XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual,
                    XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
  text_prop(e, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, title, strlen(title));
  text_prop(e, atom(e->x, "_NET_WM_NAME"), atom(e->x, "UTF8_STRING"), title,
            strlen(title));
  static const char klass[] = "ctui-daw-vst3\0ctui-daw";
  text_prop(e, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, klass, sizeof klass);
  e->protocols = atom(e->x, "WM_PROTOCOLS");
  e->delete_window = atom(e->x, "WM_DELETE_WINDOW");
  xcb_change_property(e->x, XCB_PROP_MODE_REPLACE, e->win, e->protocols,
                      XCB_ATOM_ATOM, 32, 1, &e->delete_window);
  /* a dialog: window managers float it (river's, sway's) */
  xcb_atom_t dialog = atom(e->x, "_NET_WM_WINDOW_TYPE_DIALOG");
  xcb_change_property(e->x, XCB_PROP_MODE_REPLACE, e->win,
                      atom(e->x, "_NET_WM_WINDOW_TYPE"), XCB_ATOM_ATOM, 32, 1,
                      &dialog);
  hints(e);
  return 1; /* mapped once the view's attached: its size settled */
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
          view, Steinberg_kPlatformTypeX11EmbedWindowID) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor doesn't draw on X11");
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
  e->loop = daw_vst3_loop_new((struct Steinberg_FUnknown *)&e->frame);
  if (!e->loop) {
    snprintf(err, cap, "out of memory");
    view->lpVtbl->release(view);
    free(e);
    return NULL;
  }
  e->view = view;
  struct Steinberg_ViewRect r = {0, 0, 0, 0};
  view->lpVtbl->getSize(view, &r);
  e->w = r.right - r.left > 0 ? r.right - r.left : DEFAULT_W;
  e->h = r.bottom - r.top > 0 ? r.bottom - r.top : DEFAULT_H;
  e->resizable = view->lpVtbl->canResize(view) == Steinberg_kResultOk;
  if (!window(e, title, err, cap)) {
    xcb_disconnect(e->x);
    view->lpVtbl->release(view);
    daw_vst3_loop_free(e->loop);
    free(e);
    return NULL;
  }
  view->lpVtbl->setFrame(view, &e->frame);
  if (view->lpVtbl->attached(view, (void *)(uintptr_t)e->win,
                             Steinberg_kPlatformTypeX11EmbedWindowID) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor wouldn't attach to the window");
    view->lpVtbl->setFrame(view, NULL);
    e->view = NULL;
    view->lpVtbl->release(view);
    daw_vst3_editor_close(e);
    return NULL;
  }
  /* shown now: a plugin resizes as it's attached, and a window not yet
   * mapped takes its size from the server alone -- once it's mapped, a
   * window manager may keep the first (sway does) */
  xcb_map_window(e->x, e->win);
  xcb_flush(e->x);
  return e;
}

void daw_vst3_editor_close(DAW_VST3_EDITOR *e) {
  if (!e) {
    return;
  }
  if (e->view) {
    e->view->lpVtbl->removed(e->view);
    e->view->lpVtbl->setFrame(e->view, NULL);
    e->view->lpVtbl->release(e->view);
  }
  /* what the plugin didn't unregister itself through the frame */
  daw_vst3_loop_free(e->loop);
  if (e->x) {
    if (e->win) {
      xcb_destroy_window(e->x, e->win);
      xcb_flush(e->x);
    }
    xcb_disconnect(e->x);
  }
  free(e);
}

uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *e) { return e->win; }

void daw_vst3_editor_raise(DAW_VST3_EDITOR *e) {
  const uint32_t above = XCB_STACK_MODE_ABOVE;
  xcb_map_window(e->x, e->win);
  xcb_configure_window(e->x, e->win, XCB_CONFIG_WINDOW_STACK_MODE, &above);
  xcb_flush(e->x);
}

void daw_vst3_editor_size(const DAW_VST3_EDITOR *e, int *w, int *h) {
  *w = e->w;
  *h = e->h;
}

int daw_vst3_editor_fd(const DAW_VST3_EDITOR *e) {
  return xcb_get_file_descriptor(e->x);
}

/* the window's events: its close button, a resize the user made */
static void x_events(DAW_VST3_EDITOR *e) {
  xcb_generic_event_t *ev;
  while ((ev = xcb_poll_for_event(e->x))) {
    const uint8_t type = ev->response_type & 0x7f;
    if (type == XCB_CLIENT_MESSAGE) {
      const xcb_client_message_event_t *m = (void *)ev;
      if (m->type == e->protocols && m->data.data32[0] == e->delete_window) {
        e->closed = 1;
      }
    } else if (type == XCB_DESTROY_NOTIFY) {
      /* gone from outside (a window manager, xkill's kin): not ours to
       * destroy again, and the DAW's told it's closed like any other */
      const xcb_destroy_notify_event_t *d = (void *)ev;
      if (d->window == e->win) {
        e->win = 0;
        e->closed = 1;
      }
    } else if (type == XCB_CONFIGURE_NOTIFY) {
      const xcb_configure_notify_event_t *c = (void *)ev;
      if (c->window == e->win && e->resizable && e->view &&
          (c->width != e->w || c->height != e->h)) {
        struct Steinberg_ViewRect r = {0, 0, c->width, c->height};
        e->view->lpVtbl->checkSizeConstraint(e->view, &r);
        e->w = r.right - r.left;
        e->h = r.bottom - r.top;
        e->view->lpVtbl->onSize(e->view, &r);
      }
    }
    free(ev);
  }
  if (xcb_connection_has_error(e->x)) {
    e->closed = 1; /* the display went */
  }
}

int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *e) {
  x_events(e);
  xcb_flush(e->x);
  return !e->closed;
}
