#define _POSIX_C_SOURCE 200809L

#include "host.h"

#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32) /* the Linux run loop: tools/winhost builds this too */
#include "runloop.h"
#endif

/* --- strings and ids ------------------------------------------------------ */

static size_t put8(uint32_t c, char *out, size_t at, size_t cap) {
  char b[4];
  size_t n;
  if (c < 0x80) {
    b[0] = (char)c;
    n = 1;
  } else if (c < 0x800) {
    b[0] = (char)(0xc0 | c >> 6);
    b[1] = (char)(0x80 | (c & 0x3f));
    n = 2;
  } else if (c < 0x10000) {
    b[0] = (char)(0xe0 | c >> 12);
    b[1] = (char)(0x80 | (c >> 6 & 0x3f));
    b[2] = (char)(0x80 | (c & 0x3f));
    n = 3;
  } else {
    b[0] = (char)(0xf0 | c >> 18);
    b[1] = (char)(0x80 | (c >> 12 & 0x3f));
    b[2] = (char)(0x80 | (c >> 6 & 0x3f));
    b[3] = (char)(0x80 | (c & 0x3f));
    n = 4;
  }
  if (at + n >= cap) {
    return 0;
  }
  memcpy(out + at, b, n);
  return n;
}

size_t daw_vst3_utf8(const Steinberg_char16 *s, size_t max, char *out,
                     size_t cap) {
  size_t at = 0;
  if (!cap) {
    return 0;
  }
  for (size_t i = 0; i < max && s[i]; i++) {
    uint32_t c = (uint16_t)s[i];
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < max &&
        (uint16_t)s[i + 1] >= 0xdc00 && (uint16_t)s[i + 1] < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + ((uint16_t)s[i + 1] - 0xdc00);
      i++;
    } else if (c >= 0xd800 && c < 0xe000) {
      c = 0xfffd;
    }
    size_t n = put8(c, out, at, cap);
    if (!n) {
      break;
    }
    at += n;
  }
  out[at] = 0;
  return at;
}

/* the next character of s at *i (advanced), U+FFFD for a bad byte */
static uint32_t get8(const unsigned char *s, size_t *i) {
  uint32_t c = s[*i];
  size_t n = c < 0x80   ? 0
             : c < 0xc0 ? 9
             : c < 0xe0 ? 1
             : c < 0xf0 ? 2
             : c < 0xf8 ? 3
                        : 9;
  (*i)++;
  if (n == 9) {
    return 0xfffd;
  }
  c &= n ? 0x3f >> n : 0x7f;
  for (size_t k = 0; k < n; k++) {
    if ((s[*i] & 0xc0) != 0x80) {
      return 0xfffd;
    }
    c = c << 6 | (s[(*i)++] & 0x3f);
  }
  return c > 0x10ffff || (c >= 0xd800 && c < 0xe000) ? 0xfffd : c;
}

void daw_vst3_utf16(const char *s, Steinberg_char16 *out, size_t cap) {
  size_t at = 0, i = 0;
  if (!cap) {
    return;
  }
  const unsigned char *u = (const unsigned char *)s;
  while (u[i]) {
    uint32_t c = get8(u, &i);
    if (c >= 0x10000) {
      if (at + 2 >= cap) {
        break;
      }
      c -= 0x10000;
      out[at++] = (Steinberg_char16)(0xd800 + (c >> 10));
      out[at++] = (Steinberg_char16)(0xdc00 + (c & 0x3ff));
    } else {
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

static int nibble(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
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
    Steinberg_FUnknown *u = obj;
    if (u->lpVtbl->queryInterface(u, iid, &out) != Steinberg_kResultOk) {
      out = NULL;
    }
  }
  return out;
}

void daw_vst3_release(void *obj) {
  if (obj) {
    Steinberg_FUnknown *u = obj;
    u->lpVtbl->release(u);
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
  DAW_VST3_STREAM *s = self;
  return s->refs ? --s->refs : 0;
}

static Steinberg_tresult stream_read(void *self, void *buffer,
                                     Steinberg_int32 n, Steinberg_int32 *got) {
  DAW_VST3_STREAM *s = self;
  int64_t left = s->len - s->pos;
  int64_t take = n < 0 ? 0 : n < left ? n : left;
  if (take > 0) {
    memcpy(buffer, s->data + s->pos, (size_t)take);
    s->pos += take;
  }
  if (got) {
    *got = (Steinberg_int32)take;
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult stream_write(void *self, void *buffer,
                                      Steinberg_int32 n,
                                      Steinberg_int32 *wrote) {
  DAW_VST3_STREAM *s = self;
  if (wrote) {
    *wrote = 0;
  }
  if (n < 0 || !buffer) {
    return Steinberg_kInvalidArgument;
  }
  if (s->pos + n > s->cap) {
    int64_t cap = s->cap ? s->cap : 4096;
    while (cap < s->pos + n) {
      cap *= 2;
    }
    uint8_t *d = realloc(s->data, (size_t)cap);
    if (!d) {
      return Steinberg_kOutOfMemory;
    }
    s->data = d;
    s->cap = cap;
  }
  if (s->pos > s->len) { /* sought past the end: the gap is zeroes */
    memset(s->data + s->len, 0, (size_t)(s->pos - s->len));
  }
  memcpy(s->data + s->pos, buffer, (size_t)n);
  s->pos += n;
  if (s->pos > s->len) {
    s->len = s->pos;
  }
  if (wrote) {
    *wrote = n;
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult stream_seek(void *self, Steinberg_int64 pos,
                                     Steinberg_int32 mode,
                                     Steinberg_int64 *result) {
  DAW_VST3_STREAM *s = self;
  int64_t at = mode == Steinberg_IBStream_IStreamSeekMode_kIBSeekSet ? pos
               : mode == Steinberg_IBStream_IStreamSeekMode_kIBSeekCur
                   ? s->pos + pos
                   : s->len + pos;
  if (at < 0 || mode < 0 || mode > 2) {
    return Steinberg_kInvalidArgument;
  }
  s->pos = at;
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

void daw_vst3_stream_init(DAW_VST3_STREAM *s, const void *data, size_t len) {
  memset(s, 0, sizeof(*s));
  s->lpVtbl = &stream_vt;
  s->refs = 1;
  if (data && len) {
    s->data = malloc(len);
    if (s->data) {
      memcpy(s->data, data, len);
      s->len = s->cap = (int64_t)len;
    }
  }
}

void daw_vst3_stream_free(DAW_VST3_STREAM *s) {
  free(s->data);
  s->data = NULL;
  s->len = s->cap = s->pos = 0;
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
  ATTRS *l = self;
  if (--l->refs) {
    return l->refs;
  }
  for (uint32_t i = 0; i < l->n; i++) {
    free(l->a[i].id);
    free(l->a[i].data);
  }
  free(l->a);
  free(l);
  return 0;
}

/* the attribute named id, made (emptied of what it held) if make */
static ATTR *attr(ATTRS *l, const char *id, int make) {
  if (!id) {
    return NULL;
  }
  for (uint32_t i = 0; i < l->n; i++) {
    if (strcmp(l->a[i].id, id) == 0) {
      if (make) {
        free(l->a[i].data);
        l->a[i].data = NULL;
        l->a[i].size = 0;
      }
      return &l->a[i];
    }
  }
  if (!make) {
    return NULL;
  }
  ATTR *a = realloc(l->a, (l->n + 1) * sizeof(*a));
  if (!a) {
    return NULL;
  }
  l->a = a;
  ATTR *at = &a[l->n];
  memset(at, 0, sizeof(*at));
  at->id = strdup(id);
  if (!at->id) {
    return NULL;
  }
  l->n++;
  return at;
}

static Steinberg_tresult attrs_set_int(void *self, const char *id,
                                       Steinberg_int64 v) {
  ATTR *a = attr(self, id, 1);
  if (!a) {
    return Steinberg_kOutOfMemory;
  }
  a->type = ATTR_INT;
  a->i = v;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_int(void *self, const char *id,
                                       Steinberg_int64 *v) {
  ATTR *a = attr(self, id, 0);
  if (!a || a->type != ATTR_INT || !v) {
    return Steinberg_kResultFalse;
  }
  *v = a->i;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_float(void *self, const char *id, double v) {
  ATTR *a = attr(self, id, 1);
  if (!a) {
    return Steinberg_kOutOfMemory;
  }
  a->type = ATTR_FLOAT;
  a->f = v;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_float(void *self, const char *id,
                                         double *v) {
  ATTR *a = attr(self, id, 0);
  if (!a || a->type != ATTR_FLOAT || !v) {
    return Steinberg_kResultFalse;
  }
  *v = a->f;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_binary(void *self, const char *id,
                                          const void *data,
                                          Steinberg_uint32 size) {
  if (size && !data) {
    return Steinberg_kInvalidArgument; /* a plugin's bad call */
  }
  ATTR *a = attr(self, id, 1);
  if (!a) {
    return Steinberg_kOutOfMemory;
  }
  a->type = ATTR_BINARY;
  a->data = malloc(size ? size : 1);
  if (!a->data) {
    return Steinberg_kOutOfMemory;
  }
  if (size) {
    memcpy(a->data, data, size);
  }
  a->size = size;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_get_binary(void *self, const char *id,
                                          const void **data,
                                          Steinberg_uint32 *size) {
  ATTR *a = attr(self, id, 0);
  if (!a || a->type != ATTR_BINARY || !data || !size) {
    return Steinberg_kResultFalse;
  }
  *data = a->data;
  *size = a->size;
  return Steinberg_kResultOk;
}

static Steinberg_tresult attrs_set_string(void *self, const char *id,
                                          const Steinberg_Vst_TChar *s) {
  size_t n = 0;
  while (s && s[n]) {
    n++;
  }
  Steinberg_tresult r =
      attrs_set_binary(self, id, s, (Steinberg_uint32)((n + 1) * sizeof(*s)));
  if (r == Steinberg_kResultOk) {
    attr(self, id, 0)->type = ATTR_STRING;
  }
  return r;
}

static Steinberg_tresult attrs_get_string(void *self, const char *id,
                                          Steinberg_Vst_TChar *s,
                                          Steinberg_uint32 bytes) {
  ATTR *a = attr(self, id, 0);
  size_t cap = bytes / sizeof(*s);
  if (!a || a->type != ATTR_STRING || !s || !cap) {
    return Steinberg_kResultFalse;
  }
  size_t n = a->size / sizeof(*s);
  n = n < cap ? n : cap;
  memcpy(s, a->data, n * sizeof(*s));
  s[n - 1] = 0;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IAttributeListVtbl attrs_vt = {
    attrs_query,      attrs_add_ref,    attrs_release,    attrs_set_int,
    attrs_get_int,    attrs_set_float,  attrs_get_float,  attrs_set_string,
    attrs_get_string, attrs_set_binary, attrs_get_binary,
};

static ATTRS *attrs_new(void) {
  ATTRS *l = calloc(1, sizeof(*l));
  if (l) {
    l->lpVtbl = &attrs_vt;
    l->refs = 1;
  }
  return l;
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
  MESSAGE *m = self;
  if (--m->refs) {
    return m->refs;
  }
  free(m->id);
  attrs_release(m->attrs);
  free(m);
  return 0;
}

static Steinberg_FIDString msg_get_id(void *self) {
  return ((MESSAGE *)self)->id;
}

static void msg_set_id(void *self, Steinberg_FIDString id) {
  MESSAGE *m = self;
  free(m->id);
  m->id = id ? strdup(id) : NULL;
}

static struct Steinberg_Vst_IAttributeList *msg_attrs(void *self) {
  return (struct Steinberg_Vst_IAttributeList *)((MESSAGE *)self)->attrs;
}

static struct Steinberg_Vst_IMessageVtbl msg_vt = {
    msg_query, msg_add_ref, msg_release, msg_get_id, msg_set_id, msg_attrs,
};

struct Steinberg_Vst_IMessage *daw_vst3_message_new(void) {
  MESSAGE *m = calloc(1, sizeof(*m));
  if (!m) {
    return NULL;
  }
  m->attrs = attrs_new();
  if (!m->attrs) {
    free(m);
    return NULL;
  }
  m->lpVtbl = &msg_vt;
  m->refs = 1;
  return (struct Steinberg_Vst_IMessage *)m;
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
  } else if (daw_vst3_tuid_eq(cid, Steinberg_Vst_IAttributeList_iid) &&
             daw_vst3_tuid_eq(iid, Steinberg_Vst_IAttributeList_iid)) {
    *obj = attrs_new();
  } else {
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
