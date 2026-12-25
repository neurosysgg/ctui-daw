#ifndef DAW_VST3_HOST_H
#define DAW_VST3_HOST_H

/* The helper's side of VST3 (ctui-daw-vst3, src/vst3/): what a host
 * hands a plugin, in C over Steinberg's generated C API
 * (vendor/vst3_c_api, decided, session 24). Only the helper
 * and the test plugin include it: the DAW itself never loads a plugin
 * (notes/daw.md "d6+: the calls": isolated, a process per
 * instance).
 *
 * COM in C: an object is a struct whose first member is its interface
 * (a vtable pointer); one implementing several holds one such member
 * per interface and finds itself from any of them by offsetof. */

#include <stddef.h>
#include <stdint.h>

#include "vst3_c_api.h"

/* --- strings and ids ------------------------------------------------------ */

/* UTF-16 (at most max units, or up to a 0) as UTF-8 into out (cap bytes,
 * NUL-terminated, cut at a whole character); a lone surrogate as U+FFFD.
 * The bytes written */
size_t daw_vst3_utf8(const Steinberg_char16 *char16, size_t max, char *out,
                     size_t cap);
/* UTF-8 as UTF-16 into out (cap units, 0-terminated); invalid bytes as
 * U+FFFD */
void daw_vst3_utf16(const char *text, Steinberg_char16 *out, size_t cap);

/* a class id as 32 hex digits (its 16 bytes in order) and back; 0 if hex
 * isn't one */
void daw_vst3_tuid_hex(const Steinberg_TUID id, char out[33]);
int daw_vst3_tuid_parse(const char *hex, Steinberg_TUID id);
/* an id between Steinberg's text order (the scan's, a .vstpreset's,
 * FUID's string) and Windows' memory layout (COM's GUID: its first
 * three fields little-endian), the same swap both ways: a Windows
 * plugin's ids are the latter */
void daw_vst3_tuid_com(Steinberg_TUID id);
int daw_vst3_tuid_eq(const Steinberg_TUID a, const Steinberg_TUID b);

/* --- the host's objects --------------------------------------------------- */

/* the host application (IHostApplication): the context every
 * initialize() gets; its createInstance makes messages and attribute
 * lists (IMessage, IAttributeList: what a component and its controller
 * talk through). One for the process, never freed */
struct Steinberg_FUnknown *daw_vst3_host_app(void);

/* a stream over memory (IBStream): a plugin's state written into it or
 * read back from it. On the stack or in a struct; the data is the
 * stream's (free with daw_vst3_stream_free) */
typedef struct {
  struct Steinberg_IBStreamVtbl *lpVtbl;
  uint32_t refs;
  uint8_t *data;
  int64_t len, cap, pos;
} DAW_VST3_STREAM;

/* empty, or a copy of len bytes at data to read, at its start */
void daw_vst3_stream_init(DAW_VST3_STREAM *stream, const void *data,
                          size_t len);
void daw_vst3_stream_free(DAW_VST3_STREAM *stream);
static inline struct Steinberg_IBStream *
daw_vst3_stream(DAW_VST3_STREAM *stream) {
  return (struct Steinberg_IBStream *)stream;
}

/* a message (IMessage) with its attribute list, refcounted (1 here) */
struct Steinberg_Vst_IMessage *daw_vst3_message_new(void);

/* the interface iid of obj (any FUnknown) as a typed pointer, addRef'd,
 * or NULL */
void *daw_vst3_query(void *obj, const Steinberg_TUID iid);
/* release() on obj (any FUnknown) if it isn't NULL */
void daw_vst3_release(void *obj);

#endif
