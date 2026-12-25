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

#define SELF(type, member, ptr)                                                \
  ((type *)(void *)((char *)(ptr) - offsetof(type, member)))

/* --- the frame and its run loop ------------------------------------------ */

/* the run loop is asked of the frame (its loop answers as the frame for
 * the rest) */
static Steinberg_tresult f_qi(void *self, const Steinberg_TUID iid,
                              void **obj) {
  DAW_VST3_EDITOR *editor = SELF(DAW_VST3_EDITOR, frame, self);
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_IPlugFrame_iid)) {
    *obj = &editor->frame;
  }

  else if (daw_vst3_tuid_eq(iid, Steinberg_Linux_IRunLoop_iid)) {
    *obj = daw_vst3_loop_iface(editor->loop);
  }

  else {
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
 * a fixed window at its own size (a river WM, sway) where it
 * would tile another */
static void hints(DAW_VST3_EDITOR *editor) {
  uint32_t h[18] = {0};
  h[0] = 16 | 32; /* PMinSize, PMaxSize */
  h[5] = h[7] = (uint32_t)editor->w;
  h[6] = h[8] = (uint32_t)editor->h;
  xcb_change_property(editor->x, XCB_PROP_MODE_REPLACE, editor->win,
                      XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 32, 18,
                      h);
}

static Steinberg_tresult f_resize(void *self, struct Steinberg_IPlugView *view,
                                  struct Steinberg_ViewRect *rect) {
  DAW_VST3_EDITOR *editor = SELF(DAW_VST3_EDITOR, frame, self);
  int w = rect ? rect->right - rect->left : 0;
  int h = rect ? rect->bottom - rect->top : 0;

  if (!rect || w <= 0 || h <= 0 || w > 16384 || h > 16384) {
    return Steinberg_kInvalidArgument;
  }

  editor->w = w;
  editor->h = h;
  hints(editor);
  const uint32_t size[2] = {(uint32_t)w, (uint32_t)h};

  xcb_configure_window(editor->x, editor->win,
                       XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                       size);
  xcb_flush(editor->x);

  if (view) {
    view->lpVtbl->onSize(view, rect);
  }

  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugFrameVtbl frame_vt = {f_qi, one, one, f_resize};

/* --- the window ----------------------------------------------------------- */

static xcb_atom_t atom(xcb_connection_t *x, const char *name) {
  xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(
      x, xcb_intern_atom(x, 0, (uint16_t)strlen(name), name), NULL);
  xcb_atom_t atom = reply ? reply->atom : XCB_ATOM_NONE;

  free(reply);
  return atom;
}

static void text_prop(DAW_VST3_EDITOR *editor, xcb_atom_t prop, xcb_atom_t type,
                      const char *text, size_t len) {
  xcb_change_property(editor->x, XCB_PROP_MODE_REPLACE, editor->win, prop, type,
                      8, (uint32_t)len, text);
}

static int window(DAW_VST3_EDITOR *editor, const char *title, char *err,
                  size_t cap) {
  int screen_no;
  editor->x = xcb_connect(NULL, &screen_no);

  if (xcb_connection_has_error(editor->x)) {
    snprintf(err, cap, "no X display to open it on (%s)",
             getenv("DISPLAY") ? getenv("DISPLAY") : "DISPLAY unset");
    return 0;
  }

  xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(editor->x));
  for (int i = 0; i < screen_no && it.rem; i++) {
    xcb_screen_next(&it);
  }

  xcb_screen_t *scr = it.data;
  editor->win = xcb_generate_id(editor->x);
  const uint32_t values[2] = {scr->black_pixel,
                              XCB_EVENT_MASK_STRUCTURE_NOTIFY};

  xcb_create_window(editor->x, XCB_COPY_FROM_PARENT, editor->win, scr->root, 0,
                    0, (uint16_t)editor->w, (uint16_t)editor->h, 0,
                    XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual,
                    XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, values);
  text_prop(editor, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, title, strlen(title));
  text_prop(editor, atom(editor->x, "_NET_WM_NAME"),
            atom(editor->x, "UTF8_STRING"), title, strlen(title));
  static const char klass[] = "ctui-daw-vst3\0ctui-daw";

  text_prop(editor, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, klass, sizeof klass);
  editor->protocols = atom(editor->x, "WM_PROTOCOLS");
  editor->delete_window = atom(editor->x, "WM_DELETE_WINDOW");
  xcb_change_property(editor->x, XCB_PROP_MODE_REPLACE, editor->win,
                      editor->protocols, XCB_ATOM_ATOM, 32, 1,
                      &editor->delete_window);
  /* a dialog: window managers float it (river's, sway's) */
  xcb_atom_t dialog = atom(editor->x, "_NET_WM_WINDOW_TYPE_DIALOG");

  xcb_change_property(editor->x, XCB_PROP_MODE_REPLACE, editor->win,
                      atom(editor->x, "_NET_WM_WINDOW_TYPE"), XCB_ATOM_ATOM, 32,
                      1, &dialog);
  hints(editor);
  return 1; /* mapped once the view's attached: its size settled */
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
          view, Steinberg_kPlatformTypeX11EmbedWindowID) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor doesn't draw on X11");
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
  editor->loop = daw_vst3_loop_new((struct Steinberg_FUnknown *)&editor->frame);

  if (!editor->loop) {
    snprintf(err, cap, "out of memory");
    view->lpVtbl->release(view);
    free(editor);

    return NULL;
  }

  editor->view = view;
  struct Steinberg_ViewRect rect = {0, 0, 0, 0};

  view->lpVtbl->getSize(view, &rect);
  editor->w = rect.right - rect.left > 0 ? rect.right - rect.left : DEFAULT_W;
  editor->h = rect.bottom - rect.top > 0 ? rect.bottom - rect.top : DEFAULT_H;
  editor->resizable = view->lpVtbl->canResize(view) == Steinberg_kResultOk;

  if (!window(editor, title, err, cap)) {
    xcb_disconnect(editor->x);
    view->lpVtbl->release(view);
    daw_vst3_loop_free(editor->loop);
    free(editor);

    return NULL;
  }

  view->lpVtbl->setFrame(view, &editor->frame);
  if (view->lpVtbl->attached(view, (void *)(uintptr_t)editor->win,
                             Steinberg_kPlatformTypeX11EmbedWindowID) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its editor wouldn't attach to the window");
    view->lpVtbl->setFrame(view, NULL);
    editor->view = NULL;
    view->lpVtbl->release(view);
    daw_vst3_editor_close(editor);

    return NULL;
  }

  /* shown now: a plugin resizes as it's attached, and a window not yet
   * mapped takes its size from the server alone -- once it's mapped, a
   * window manager may keep the first (sway does) */
  xcb_map_window(editor->x, editor->win);
  xcb_flush(editor->x);
  return editor;
}

void daw_vst3_editor_close(DAW_VST3_EDITOR *editor) {
  if (!editor) {
    return;
  }

  if (editor->view) {
    editor->view->lpVtbl->removed(editor->view);
    editor->view->lpVtbl->setFrame(editor->view, NULL);
    editor->view->lpVtbl->release(editor->view);
  }

  /* what the plugin didn't unregister itself through the frame */
  daw_vst3_loop_free(editor->loop);
  if (editor->x) {
    if (editor->win) {
      xcb_destroy_window(editor->x, editor->win);
      xcb_flush(editor->x);
    }

    xcb_disconnect(editor->x);
  }

  free(editor);
}

uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *editor) {
  return editor->win;
}

void daw_vst3_editor_raise(DAW_VST3_EDITOR *editor) {
  const uint32_t above = XCB_STACK_MODE_ABOVE;
  xcb_map_window(editor->x, editor->win);
  xcb_configure_window(editor->x, editor->win, XCB_CONFIG_WINDOW_STACK_MODE,
                       &above);
  xcb_flush(editor->x);
}

void daw_vst3_editor_size(const DAW_VST3_EDITOR *editor, int *w, int *h) {
  *w = editor->w;
  *h = editor->h;
}

int daw_vst3_editor_fd(const DAW_VST3_EDITOR *editor) {
  return xcb_get_file_descriptor(editor->x);
}

/* the window's events: its close button, a resize the user made */
static void x_events(DAW_VST3_EDITOR *editor) {
  xcb_generic_event_t *ev;
  while ((ev = xcb_poll_for_event(editor->x))) {
    const uint8_t type = ev->response_type & 0x7f;
    if (type == XCB_CLIENT_MESSAGE) {
      const xcb_client_message_event_t *event = (void *)ev;
      if (event->type == editor->protocols &&
          event->data.data32[0] == editor->delete_window) {
        editor->closed = 1;
      }
    }

    else if (type == XCB_DESTROY_NOTIFY) {
      /* gone from outside (a window manager, xkill's kin): not ours to
       * destroy again, and the DAW's told it's closed like any other */
      const xcb_destroy_notify_event_t *event = (void *)ev;
      if (event->window == editor->win) {
        editor->win = 0;
        editor->closed = 1;
      }
    }

    else if (type == XCB_CONFIGURE_NOTIFY) {
      const xcb_configure_notify_event_t *event = (void *)ev;
      if (event->window == editor->win && editor->resizable && editor->view &&
          (event->width != editor->w || event->height != editor->h)) {
        struct Steinberg_ViewRect rect = {0, 0, event->width, event->height};
        editor->view->lpVtbl->checkSizeConstraint(editor->view, &rect);
        editor->w = rect.right - rect.left;
        editor->h = rect.bottom - rect.top;
        editor->view->lpVtbl->onSize(editor->view, &rect);
      }
    }

    free(ev);
  }

  if (xcb_connection_has_error(editor->x)) {
    editor->closed = 1; /* the display went */
  }
}

int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *editor) {
  x_events(editor);
  xcb_flush(editor->x);
  return !editor->closed;
}
