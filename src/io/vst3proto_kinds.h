#ifndef DAW_VST3PROTO_KINDS_H
#define DAW_VST3PROTO_KINDS_H

/* The bridge's control channel: a stream between the DAW and a plugin's
 * helper (a socket; a pipe each way under wine) beside the shared block
 * (bridge.h), for what isn't a block -- the plugin's state, both ways, and its
 * parameters' values. A message is a kind and a length, then that many bytes;
 * each request gets one reply.
 *
 * Messages of DAW_VST3_EV_CLOSED and past it are the helper's unasked
 * (its editor's doings): they may come before a reply, and are read
 * between requests too.
 *
 * A state is VST3's two: the component's and the controller's, as
 * "u32 length, bytes" twice (the controller's may be empty). */

#include <stdint.h>

enum {
  DAW_VST3_GET_STATE = 1, /* reply: the state */
  DAW_VST3_SET_STATE = 2, /* the state; reply: u32 1 taken, 0 not */
  /* reply: the controller's parameters as they stand, (u32 id, f64
   * normalized) each */
  DAW_VST3_GET_PARAMS = 3,
  /* u32 id, f64 normalized; reply: its text (UTF-8, empty: none) */
  DAW_VST3_TEXT = 4,
  /* u32 id, the text; reply: f64 normalized (empty: not one) */
  DAW_VST3_PARSE = 5,
  /* the plugin's editor (d6d): u32 1 shown (then the window's title,
   * UTF-8) or 0 closed; reply: u32 1 done, i32 width, i32 height, u32
   * the X window (1 or 0, then why, when it isn't) */
  DAW_VST3_SHOW_EDITOR = 6,
  DAW_VST3_REPLY = 100,
  /* the helper's own, between replies (a request's wait queues them) */
  DAW_VST3_EV_CLOSED = 200, /* the editor's window closed by the user */
  /* the controller's edits (IComponentHandler: its editor, a preset it
   * loaded): u32 id begun / f64 normalized set / ended -- a gesture */
  DAW_VST3_EV_BEGIN = 201,
  DAW_VST3_EV_PERFORM = 202, /* u32 id, f64 normalized */
  DAW_VST3_EV_END = 203,
  DAW_VST3_EV_RESTART = 204, /* u32 VST3's restart flags */
};

#define DAW_VST3_MSG_MAX (256u << 20) /* a state past 256 MB isn't one */

#endif
