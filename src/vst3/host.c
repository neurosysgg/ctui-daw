#define _POSIX_C_SOURCE 200809L

#include "host.h"

#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32) /* the Linux run loop: tools/winhost builds this too */
#include "runloop.h"
#endif

/* --- strings and ids ------------------------------------------------------ */

static size_t put8(uint32_t c, char *out, size_t at, size_t cap) {
  char utf8[4];
  size_t len;

  if (c < 0x80) {
    utf8[0] = (char)c;
    len = 1;
  }

  else if (c < 0x800) {
    utf8[0] = (char)(0xc0 | c >> 6);
    utf8[1] = (char)(0x80 | (c & 0x3f));
    len = 2;
  }

  else if (c < 0x10000) {
    utf8[0] = (char)(0xe0 | c >> 12);
    utf8[1] = (char)(0x80 | (c >> 6 & 0x3f));
    utf8[2] = (char)(0x80 | (c & 0x3f));
    len = 3;
  }

  else {
    utf8[0] = (char)(0xf0 | c >> 18);
    utf8[1] = (char)(0x80 | (c >> 12 & 0x3f));
    utf8[2] = (char)(0x80 | (c >> 6 & 0x3f));
    utf8[3] = (char)(0x80 | (c & 0x3f));
    len = 4;
  }

  if (at + len >= cap) {
    return 0;
  }

  memcpy(out + at, utf8, len);
  return len;
}

size_t daw_vst3_utf8(const Steinberg_char16 *char16, size_t max, char *out,
                     size_t cap) {
  size_t at = 0;
  if (!cap) {
    return 0;
  }

  for (size_t i = 0; i < max && char16[i]; i++) {
    uint32_t c = (uint16_t)char16[i];
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < max &&
        (uint16_t)char16[i + 1] >= 0xdc00 && (uint16_t)char16[i + 1] < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + ((uint16_t)char16[i + 1] - 0xdc00);
      i++;
    }

    else if (c >= 0xd800 && c < 0xe000) {
      c = 0xfffd;
    }

    size_t len = put8(c, out, at, cap);
    if (!len) {
      break;
    }

    at += len;
  }

  out[at] = 0;
  return at;
}

/* the next character of `bytes` at *i (advanced), U+FFFD for a bad byte */
static uint32_t get8(const unsigned char *bytes, size_t *i) {
  uint32_t c = bytes[*i];
  size_t count = c < 0x80   ? 0
                 : c < 0xc0 ? 9
                 : c < 0xe0 ? 1
                 : c < 0xf0 ? 2
                 : c < 0xf8 ? 3
                            : 9;

  (*i)++;
  if (count == 9) {
    return 0xfffd;
  }

  c &= count ? 0x3f >> count : 0x7f;
  for (size_t k = 0; k < count; k++) {
    if ((bytes[*i] & 0xc0) != 0x80) {
      return 0xfffd;
    }

    c = c << 6 | (bytes[(*i)++] & 0x3f);
  }

  return c > 0x10ffff || (c >= 0xd800 && c < 0xe000) ? 0xfffd : c;
}

void daw_vst3_utf16(const char *text, Steinberg_char16 *out, size_t cap) {
  size_t at = 0;
  size_t i = 0;

  if (!cap) {
    return;
  }

  const unsigned char *bytes = (const unsigned char *)text;
  while (bytes[i]) {
    uint32_t c = get8(bytes, &i);
    if (c >= 0x10000) {
      if (at + 2 >= cap) {
        break;
      }

      c -= 0x10000;
      out[at++] = (Steinberg_char16)(0xd800 + (c >> 10));
      out[at++] = (Steinberg_char16)(0xdc00 + (c & 0x3ff));
    }

    else {
      if (at + 1 >= cap) {
        break;
      }

      out[at++] = (Steinberg_char16)c;
    }
  }

  out[at] = 0;
}

void daw_vst3_tuid_hex(const Steinberg_TUID id, char out[33]) {
  static const char hex[] = "0123456789ABCDEF";
  for (int i = 0; i < 16; i++) {
    out[i * 2] = hex[(unsigned char)id[i] >> 4];
    out[i * 2 + 1] = hex[(unsigned char)id[i] & 15];
  }

  out[32] = 0;
}

static int nibble(char letter) {
  return letter >= '0' && letter <= '9'   ? letter - '0'
         : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
         : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10
                                          : -1;
}

int daw_vst3_tuid_parse(const char *hex, Steinberg_TUID id) {
  for (int i = 0; i < 16; i++) {
    int hi = nibble(hex[i * 2]);
    int lo = hi < 0 ? -1 : nibble(hex[i * 2 + 1]);

    if (lo < 0) {
      return 0;
    }

    id[i] = (char)(hi << 4 | lo);
  }

  return hex[32] == 0;
}

void daw_vst3_tuid_com(Steinberg_TUID id) {
  static const int SWAP[][2] = {{0, 3}, {1, 2}, {4, 5}, {6, 7}};
  for (size_t i = 0; i < sizeof SWAP / sizeof *SWAP; i++) {
    const char t = id[SWAP[i][0]];
    id[SWAP[i][0]] = id[SWAP[i][1]];
    id[SWAP[i][1]] = t;
  }
}

int daw_vst3_tuid_eq(const Steinberg_TUID a, const Steinberg_TUID b) {
  return memcmp(a, b, sizeof(Steinberg_TUID)) == 0;
}

void *daw_vst3_query(void *obj, const Steinberg_TUID iid) {
  void *out = NULL;
  if (obj) {
    Steinberg_FUnknown *funknown = obj;
    if (funknown->lpVtbl->queryInterface(funknown, iid, &out) !=
        Steinberg_kResultOk) {
      out = NULL;
    }
  }

  return out;
}

void daw_vst3_release(void *obj) {
  if (obj) {
    Steinberg_FUnknown *funknown = obj;
    funknown->lpVtbl->release(funknown);
  }
}

/* --- the memory stream ---------------------------------------------------- */

static Steinberg_tresult stream_query(void *self, const Steinberg_TUID iid,
                                      void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_IBStream_iid)) {
    ((DAW_VST3_STREAM *)self)->refs++;
    *obj = self;
    return Steinberg_kResultOk;
  }

  *obj = NULL;
  return Steinberg_kNoInterface;
}

/* a stream lives where its owner put it: the counts are kept, but the
 * last release frees nothing */
static Steinberg_uint32 stream_add_ref(void *self) {
  return ++((DAW_VST3_STREAM *)self)->refs;
}

static Steinberg_uint32 stream_release(void *self) {
  DAW_VST3_STREAM *stream = self;
  return stream->refs ? --stream->refs : 0;
}

static Steinberg_tresult stream_read(void *self, void *buffer,
                                     Steinberg_int32 len,
                                     Steinberg_int32 *got) {
  DAW_VST3_STREAM *stream = self;
  int64_t left = stream->len - stream->pos;
  int64_t take = len < 0 ? 0 : len < left ? len : left;

  if (take > 0) {
    memcpy(buffer, stream->data + stream->pos, (size_t)take);
    stream->pos += take;
  }

  if (got) {
    *got = (Steinberg_int32)take;
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult stream_write(void *self, void *buffer,
                                      Steinberg_int32 len,
                                      Steinberg_int32 *wrote) {
  DAW_VST3_STREAM *stream = self;
  if (wrote) {
    *wrote = 0;
  }

  if (len < 0 || !buffer) {
    return Steinberg_kInvalidArgument;
  }

  if (stream->pos + len > stream->cap) {
    int64_t cap = stream->cap ? stream->cap : 4096;
    while (cap < stream->pos + len) {
      cap *= 2;
    }

    uint8_t *data = realloc(stream->data, (size_t)cap);
    if (!data) {
      return Steinberg_kOutOfMemory;
    }

    stream->data = data;
    stream->cap = cap;
  }

  if (stream->pos > stream->len) {
    /* sought past the end: the gap is zeroes */
    memset(stream->data + stream->len, 0, (size_t)(stream->pos - stream->len));
  }

  memcpy(stream->data + stream->pos, buffer, (size_t)len);
  stream->pos += len;

  if (stream->pos > stream->len) {
    stream->len = stream->pos;
  }

  if (wrote) {
    *wrote = len;
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult stream_seek(void *self, Steinberg_int64 pos,
                                     Steinberg_int32 mode,
                                     Steinberg_int64 *result) {
  DAW_VST3_STREAM *stream = self;
  int64_t at = mode == Steinberg_IBStream_IStreamSeekMode_kIBSeekSet ? pos
               : mode == Steinberg_IBStream_IStreamSeekMode_kIBSeekCur
                   ? stream->pos + pos
                   : stream->len + pos;

  if (at < 0 || mode < 0 || mode > 2) {
    return Steinberg_kInvalidArgument;
  }

  stream->pos = at;
  if (result) {
    *result = at;
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult stream_tell(void *self, Steinberg_int64 *pos) {
  if (!pos) {
    return Steinberg_kInvalidArgument;
  }

  *pos = ((DAW_VST3_STREAM *)self)->pos;
  return Steinberg_kResultOk;
}

static struct Steinberg_IBStreamVtbl stream_vt = {
    stream_query, stream_add_ref, stream_release, stream_read,
    stream_write, stream_seek,    stream_tell,
};

void daw_vst3_stream_init(DAW_VST3_STREAM *stream, const void *data,
                          size_t len) {
  memset(stream, 0, sizeof(*stream));
  stream->lpVtbl = &stream_vt;
  stream->refs = 1;

  if (data && len) {
    stream->data = malloc(len);
    if (stream->data) {
      memcpy(stream->data, data, len);
      stream->len = stream->cap = (int64_t)len;
    }
  }
}

void daw_vst3_stream_free(DAW_VST3_STREAM *stream) {
  free(stream->data);
  stream->data = NULL;
  stream->len = stream->cap = stream->pos = 0;
}

/* --- attribute lists and messages ----------------------------------------- */

typedef enum { ATTR_INT, ATTR_FLOAT, ATTR_STRING, ATTR_BINARY } ATTR_TYPE;

typedef struct {
  char *id;
  ATTR_TYPE type;
  int64_t i;
  double f;
  void *data; /* a string (UTF-16, 0-terminated) or the binary's bytes */
  uint32_t size;
} ATTR;

typedef struct {
  struct Steinberg_Vst_IAttributeListVtbl *lpVtbl;
  uint32_t refs;
  ATTR *a;
  uint32_t n;
} ATTRS;

static Steinberg_tresult attrs_query(void *self, const Steinberg_TUID iid,
                                     void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IAttributeList_iid)) {
    ((ATTRS *)self)->refs++;
    *obj = self;
    return Steinberg_kResultOk;
  }

  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_uint32 attrs_add_ref(void *self) {
  return ++((ATTRS *)self)->refs;
}

static Steinberg_uint32 attrs_release(void *self) {
  ATTRS *attrs = self;
  if (--attrs->refs) {
    return attrs->refs;
  }

  for (uint32_t i = 0; i < attrs->n; i++) {
    free(attrs->a[i].id);
    free(attrs->a[i].data);
  }

  free(attrs->a);
  free(attrs);
  return 0;
}

/* the attribute named id, made (emptied of what it held) if make */
static ATTR *attr(ATTRS *attrs, const char *id, int make) {
  if (!id) {
    return NULL;
  }

  for (uint32_t i = 0; i < attrs->n; i++) {
    if (strcmp(attrs->a[i].id, id) == 0) {
      if (make) {
        free(attrs->a[i].data);
        attrs->a[i].data = NULL;
        attrs->a[i].size = 0;
      }

      return &attrs->a[i];
    }
  }

  if (!make) {
    return NULL;
  }

  ATTR *grown = realloc(attrs->a, (attrs->n + 1) * sizeof(*grown));
  if (!grown) {
    return NULL;
  }

  attrs->a = grown;
  ATTR *at = &grown[attrs->n];

  memset(at, 0, sizeof(*at));
  at->id = strdup(id);

  if (!at->id) {
    return NULL;
  }

  attrs->n++;
  return at;
}

static Steinberg_tresult attrs_set_int(void *self, const char *id,
                                       Steinberg_int64 value) {
  ATTR *the_attr = attr(self, id, 1);
  if (!the_attr) {
    return Steinberg_kOutOfMemory;
  }

  the_attr->type = ATTR_INT;
  the_attr->i = value;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_int(void *self, const char *id,
                                       Steinberg_int64 *values) {
  ATTR *the_attr = attr(self, id, 0);
  if (!the_attr || the_attr->type != ATTR_INT || !values) {
    return Steinberg_kResultFalse;
  }

  *values = the_attr->i;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_float(void *self, const char *id,
                                         double value) {
  ATTR *the_attr = attr(self, id, 1);
  if (!the_attr) {
    return Steinberg_kOutOfMemory;
  }

  the_attr->type = ATTR_FLOAT;
  the_attr->f = value;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_float(void *self, const char *id,
                                         double *values) {
  ATTR *the_attr = attr(self, id, 0);
  if (!the_attr || the_attr->type != ATTR_FLOAT || !values) {
    return Steinberg_kResultFalse;
  }

  *values = the_attr->f;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_binary(void *self, const char *id,
                                          const void *data,
                                          Steinberg_uint32 size) {
  if (size && !data) {
    return Steinberg_kInvalidArgument; /* a plugin's bad call */
  }

  ATTR *the_attr = attr(self, id, 1);
  if (!the_attr) {
    return Steinberg_kOutOfMemory;
  }

  the_attr->type = ATTR_BINARY;
  the_attr->data = malloc(size ? size : 1);

  if (!the_attr->data) {
    return Steinberg_kOutOfMemory;
  }

  if (size) {
    memcpy(the_attr->data, data, size);
  }

  the_attr->size = size;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_binary(void *self, const char *id,
                                          const void **data,
                                          Steinberg_uint32 *size) {
  ATTR *the_attr = attr(self, id, 0);
  if (!the_attr || the_attr->type != ATTR_BINARY || !data || !size) {
    return Steinberg_kResultFalse;
  }

  *data = the_attr->data;
  *size = the_attr->size;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_string(void *self, const char *id,
                                          const Steinberg_Vst_TChar *tchar) {
  size_t count = 0;
  while (tchar && tchar[count]) {
    count++;
  }

  Steinberg_tresult rc = attrs_set_binary(
      self, id, tchar, (Steinberg_uint32)((count + 1) * sizeof(*tchar)));
  if (rc == Steinberg_kResultOk) {
    attr(self, id, 0)->type = ATTR_STRING;
  }

  return rc;
}

static Steinberg_tresult attrs_get_string(void *self, const char *id,
                                          Steinberg_Vst_TChar *tchar,
                                          Steinberg_uint32 bytes) {
  ATTR *the_attr = attr(self, id, 0);
  size_t cap = bytes / sizeof(*tchar);

  if (!the_attr || the_attr->type != ATTR_STRING || !tchar || !cap) {
    return Steinberg_kResultFalse;
  }

  size_t len = the_attr->size / sizeof(*tchar);
  len = len < cap ? len : cap;
  memcpy(tchar, the_attr->data, len * sizeof(*tchar));
  tchar[len - 1] = 0;

  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IAttributeListVtbl attrs_vt = {
    attrs_query,      attrs_add_ref,    attrs_release,    attrs_set_int,
    attrs_get_int,    attrs_set_float,  attrs_get_float,  attrs_set_string,
    attrs_get_string, attrs_set_binary, attrs_get_binary,
};

static ATTRS *attrs_new(void) {
  ATTRS *attrs = calloc(1, sizeof(*attrs));
  if (attrs) {
    attrs->lpVtbl = &attrs_vt;
    attrs->refs = 1;
  }

  return attrs;
}

typedef struct {
  struct Steinberg_Vst_IMessageVtbl *lpVtbl;
  uint32_t refs;
  char *id;
  ATTRS *attrs;
} MESSAGE;

static Steinberg_tresult msg_query(void *self, const Steinberg_TUID iid,
                                   void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IMessage_iid)) {
    ((MESSAGE *)self)->refs++;
    *obj = self;
    return Steinberg_kResultOk;
  }

  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_uint32 msg_add_ref(void *self) {
  return ++((MESSAGE *)self)->refs;
}

static Steinberg_uint32 msg_release(void *self) {
  MESSAGE *msg = self;
  if (--msg->refs) {
    return msg->refs;
  }

  free(msg->id);
  attrs_release(msg->attrs);
  free(msg);

  return 0;
}

static Steinberg_FIDString msg_get_id(void *self) {
  return ((MESSAGE *)self)->id;
}

static void msg_set_id(void *self, Steinberg_FIDString id) {
  MESSAGE *msg = self;
  free(msg->id);
  msg->id = id ? strdup(id) : NULL;
}

static struct Steinberg_Vst_IAttributeList *msg_attrs(void *self) {
  return (struct Steinberg_Vst_IAttributeList *)((MESSAGE *)self)->attrs;
}

static struct Steinberg_Vst_IMessageVtbl msg_vt = {
    msg_query, msg_add_ref, msg_release, msg_get_id, msg_set_id, msg_attrs,
};

struct Steinberg_Vst_IMessage *daw_vst3_message_new(void) {
  MESSAGE *msg = calloc(1, sizeof(*msg));
  if (!msg) {
    return NULL;
  }

  msg->attrs = attrs_new();
  if (!msg->attrs) {
    free(msg);
    return NULL;
  }

  msg->lpVtbl = &msg_vt;
  msg->refs = 1;
  return (struct Steinberg_Vst_IMessage *)msg;
}

/* --- the host application ------------------------------------------------- */

/* the run loop too: the host context's (setHostContext), what a plugin
 * runs on outside an editor (Serum 2 won't run without it) */
static Steinberg_tresult app_query(void *self, const Steinberg_TUID iid,
                                   void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IHostApplication_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }
#if !defined(_WIN32)
  if (daw_vst3_tuid_eq(iid, Steinberg_Linux_IRunLoop_iid)) {
    *obj = daw_vst3_loop();
    return Steinberg_kResultOk;
  }
#endif
  *obj = NULL;
  return Steinberg_kNoInterface;
}

/* the one host object lives as long as the process */
static Steinberg_uint32 app_ref(void *self) {
  (void)self;
  return 1;
}

static Steinberg_tresult app_name(void *self, Steinberg_Vst_String128 name) {
  (void)self;
  daw_vst3_utf16("ctui-daw", name, 128);
  return Steinberg_kResultOk;
}

/* what a plugin asks the host to make: a message or an attribute list
 * (the SDK's host checks the class id and the interface id alike) */
static Steinberg_tresult app_create(void *self, Steinberg_TUID cid,
                                    Steinberg_TUID iid, void **obj) {
  (void)self;
  *obj = NULL;

  if (daw_vst3_tuid_eq(cid, Steinberg_Vst_IMessage_iid) &&
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IMessage_iid)) {
    *obj = daw_vst3_message_new();
  }

  else if (daw_vst3_tuid_eq(cid, Steinberg_Vst_IAttributeList_iid) &&
           daw_vst3_tuid_eq(iid, Steinberg_Vst_IAttributeList_iid)) {
    *obj = attrs_new();
  }

  else {
    return Steinberg_kNoInterface;
  }

  return *obj ? Steinberg_kResultOk : Steinberg_kOutOfMemory;
}

static struct Steinberg_Vst_IHostApplicationVtbl app_vt = {
    app_query, app_ref, app_ref, app_name, app_create,
};

static struct Steinberg_Vst_IHostApplication app = {&app_vt};

struct Steinberg_FUnknown *daw_vst3_host_app(void) {
  return (struct Steinberg_FUnknown *)&app;
}
