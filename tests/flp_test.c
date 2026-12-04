/* FL Studio project import (import/flp/flp.h; fl1): .flp files written here
 * event by event -- the header, FL 25.2's 3-byte event 172, UTF-16 and
 * older byte text, channels of every kind, a layer, patterns placed
 * whole and windowed, muted items, 60-, 80- and 88-byte playlist items,
 * markers and a signature change, a second arrangement, the mixer's
 * events after the channels', a VST3's state as a .vstpreset, stretched
 * audio as a warped clip -- then a zipped package imported with its
 * samples, saved and loaded back, and every truncation of a file read
 * without a fault. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/deflate.h"
#include "core/util.h"
#include "daw_test.h"
#include "engine/automation.h"
#include "engine/device.h"
#include "engine/effects/duck.h"
#include "engine/effects/multiband.h"
#include "engine/effects/multifx.h"
#include "engine/effects/utility.h"
#include "engine/effects/vintagecomp.h"
#include "engine/effects/vocoder.h"
#include "engine/instruments/synth.h"
#include "engine/model.h"
#include "engine/modulator.h"
#include "fx/eq.h"
#include "fx/shape.h"
#include "import/files.h"
#include "import/flp/flp.h"
#include "import/project.h"
#include "io/plugins/vstpreset.h"
#include "wav_fixture.h"
#include "zip_write.h"

#define RATE 48000
#define PPQ 96
#define FLP_TEST_SLOTS 10

static char dir[] = "/tmp/daw-flp-XXXXXX";

/* --- an .flp written --------------------------------------------------- */

typedef struct {
  unsigned char *b;
  size_t n, cap;
} BUF;

static void put(BUF *o, const void *p, size_t n) {
  if (o->n + n > o->cap) {
    o->cap = (o->n + n) * 2 + 256;
    o->b = realloc(o->b, o->cap);
  }
  memcpy(o->b + o->n, p, n);
  o->n += n;
}

static void put_u(BUF *o, uint64_t v, int bytes) {
  for (int k = 0; k < bytes; k++) {
    unsigned char c = (unsigned char)(v >> (8 * k));
    put(o, &c, 1);
  }
}

static void put_f(BUF *o, float f) {
  uint32_t v;
  memcpy(&v, &f, sizeof v);
  put_u(o, v, 4);
}

/* an event: its value by the id's range (172: three bytes, as FL 25.2
 * writes it) */
static void ev(BUF *o, int id, uint32_t v) {
  put_u(o, (uint64_t)id, 1);
  put_u(o, v, id < 64 ? 1 : id < 128 ? 2 : id == 172 ? 3 : 4);
}

static void ev_data(BUF *o, int id, const void *p, size_t n) {
  put_u(o, (uint64_t)id, 1);
  size_t len = n;
  do {
    unsigned char c = (unsigned char)(len & 0x7f);
    len >>= 7;
    c |= len ? 0x80 : 0;
    put(o, &c, 1);
  } while (len);
  put(o, p, n);
}

/* text as UTF-16LE (FL 11 on), its NUL after */
static void ev_wide(BUF *o, int id, const char *s) {
  BUF t = {0};
  for (const char *c = s; *c; c++) {
    put_u(&t, (unsigned char)*c, 2);
  }
  put_u(&t, 0, 2);
  ev_data(o, id, t.b, t.n);
  free(t.b);
}

static unsigned char *flp_of(const BUF *events, size_t *n) {
  BUF f = {0};
  put(&f, "FLhd", 4);
  put_u(&f, 6, 4);
  put_u(&f, 0, 2);
  put_u(&f, 8, 2);
  put_u(&f, PPQ, 2);
  put(&f, "FLdt", 4);
  put_u(&f, events->n, 4);
  put(&f, events->b, events->n);
  *n = f.n;
  return f.b;
}

static void note(BUF *o, uint32_t pos, uint16_t flags, uint16_t chan,
                 uint32_t len, uint16_t key, uint8_t fine, uint8_t vel) {
  put_u(o, pos, 4);
  put_u(o, flags, 2);
  put_u(o, chan, 2);
  put_u(o, len, 4);
  put_u(o, key, 2);
  put_u(o, 0, 2); /* group */
  put_u(o, fine, 1);
  put_u(o, 0, 1);
  put_u(o, 64, 1); /* release */
  put_u(o, 0, 1);  /* MIDI channel */
  put_u(o, 64, 1); /* pan */
  put_u(o, vel, 1);
  put_u(o, 128, 1); /* mod X */
  put_u(o, 128, 1); /* mod Y */
}

/* a playlist item of rs bytes (32, 60, 80, 88) */
static void item(BUF *o, size_t rs, uint32_t pos, uint16_t it, uint32_t len,
                 uint16_t flags, uint32_t start, float fade_in, float vol) {
  size_t at = o->n;
  put_u(o, pos, 4);
  put_u(o, 20480, 2);
  put_u(o, it, 2);
  put_u(o, len, 4);
  put_u(o, 499, 4);
  put_u(o, 120, 2);
  put_u(o, flags, 2);
  put_u(o, 0, 4);
  put_u(o, start, 4);
  put_u(o, 0xffffffffu, 4);
  if (rs >= 60) {
    put_u(o, 1, 4);
    put_f(o, fade_in);
    put_f(o, 0);
    put_f(o, 0);
    put_f(o, 0);
    put_f(o, vol);
    put_u(o, 0, 4);
  }
  while (o->n < at + rs) {
    put_u(o, 0, 1);
  }
}

/* a wrapper's (or a VST3 state's) record */
static void rec(BUF *o, uint32_t id, const void *p, size_t n) {
  put_u(o, id, 4);
  put_u(o, n, 8);
  put(o, p, n);
}

static float ms_of(float ms) { return ms; }

/* an insert: its name before it (as FL writes it), its flags, its slots'
 * plugins (NULL none) and its routing */
static void insert(BUF *e, const char *name, uint32_t flags,
                   const char *const *slots, const int *to, int n_to) {
  if (name) {
    ev_wide(e, 204, name);
  }
  unsigned char d[12] = {0};
  d[4] = (unsigned char)flags;
  d[5] = (unsigned char)(flags >> 8);
  ev_data(e, 236, d, sizeof d);
  for (int k = 0; k < FLP_TEST_SLOTS; k++) {
    if (slots && slots[k]) {
      ev_wide(e, 201, slots[k]);
      ev_data(e, 212, "window", 6);
      ev_data(e, 213, "fx", 2);
    }
    ev(e, 98, (uint32_t)k);
  }
  unsigned char route[8] = {0};
  int len = 0;
  for (int k = 0; k < n_to; k++) {
    route[to[k]] = 1;
    len = to[k] + 1 > len ? to[k] + 1 : len;
  }
  ev_data(e, 235, route, (size_t)len);
}

/* an initial value of FL 2025's: insert ins, slot, what */
static void init(BUF *o, int ins, int slot, uint32_t what, int32_t v) {
  put_u(o, 0, 4);
  put_u(o, ((uint64_t)(0x7000 + ins * 64 + slot) << 16) | what, 4);
  put_u(o, (uint32_t)v, 4);
}

/* the mixer: the master (a limiter named like a channel), DRUMS (3x Osc
 * and KICK in it: a rack at 50 % then a delay that's off), KICK (the
 * kick alone: flattened), BASS (to the master at a lower level, a send
 * to VERB, a sidechain into DRUMS), VERB (sends only: a return), an
 * insert nothing feeds */
static void mixer(BUF *e) {
  static const char *const drums[FLP_TEST_SLOTS] = {"Fruity Limiter",
                                                    "Fruity Delay 2"};
  static const char *const kick[FLP_TEST_SLOTS] = {"Fruity Parametric EQ 2"};
  static const char *const verb[FLP_TEST_SLOTS] = {"Fruity Reeverb 2"};
  /* the master fader automated: it starts at 0 dB (216), was saved at
   * half (225, below) */
  BUF st = {0};
  init(&st, 0, 0, 0x1fc0, 12800);
  ev_data(e, 216, st.b, st.n);
  free(st.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(e, 236, d, sizeof d);
  ev_wide(e, 201, "Fruity Limiter");
  ev_wide(e, 203, "Not a channel");
  ev_data(e, 213, "lim", 3);
  ev(e, 98, 0);
  static const int to_master[] = {0}, to_drums[] = {1}, from_bass[] = {0, 1, 4};
  ev(e, 149, 0x204080); /* DRUMS coloured: R, G, B (its name's way) */
  insert(e, "DRUMS", 0x0c, drums, to_master, 1);
  insert(e, "KICK", 0x0c, kick, to_drums, 1);
  insert(e, "BASS", 0x0c, NULL, from_bass, 3);
  insert(e, "VERB", 0x0c, verb, to_master, 1);
  insert(e, "UNUSED", 0x0c, NULL, to_master, 1);
  BUF v = {0};
  init(&v, 1, 0, 0x1fc0, 16000);    /* DRUMS at the top */
  init(&v, 1, 0, 0x1fc1, 3200);     /* half right */
  init(&v, 1, 0, 0x1fc2, -24);      /* narrower */
  init(&v, 1, 0, 0x1f01, 6400);     /* its limiter at 50 % */
  init(&v, 1, 1, 0x1f00, 0);        /* its delay off */
  init(&v, 3, 0, 0x2000 + 0, 9032); /* BASS into the master, lower */
  init(&v, 3, 0, 0x2000 + 1, 0);    /* into DRUMS: a sidechain */
  init(&v, 3, 0, 0x2000 + 4, 6400); /* its send to VERB */
  init(&v, 0, 0, 0x1fc0, 6400);     /* the master where it was saved */
  init(&v, 4, 0, 0x1fd2, -1800);    /* VERB's own EQ: its highs -18 dB */
  init(&v, 4, 0, 0x1fda, 42199);    /* ... from 3.7 kHz */
  ev_data(e, 225, v.b, v.n);
  free(v.b);
}

/* the project the tests read: version, channels of every kind, two
 * patterns, the first arrangement's items of rs bytes, a second
 * arrangement, the mixer */
static unsigned char *song(size_t rs, size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 159, 5319);
  ev(&e, 28, 1);
  ev(&e, 172, 0x010101); /* FL 25.2's three bytes */
  ev_wide(&e, 192, "FL Studio 25.2.5.5319");
  ev(&e, 0, 1); /* FL 25.2's enabled before any channel */
  ev(&e, 156, 150000);
  ev(&e, 17, 3);
  ev(&e, 18, 4);
  /* patterns: 1 notes for the sampler, the plugin, the layer; a slide,
   * a fine pitch; 2 empty */
  BUF ns = {0};
  note(&ns, 0, 0, 0, 24, 36, 120, 100);
  note(&ns, 96, 0, 1, 48, 60, 120, 128);
  note(&ns, 192, 0, 3, 0, 64, 130, 64);        /* the layer's: length 0 */
  note(&ns, 200, 0x0008, 1, 24, 62, 120, 100); /* a slide */
  note(&ns, 300, 0, 99, 24, 40, 120, 100);     /* a channel not there */
  ev(&e, 65, 1);
  ev_data(&e, 224, ns.b, ns.n);
  ev_wide(&e, 193, "Verse");
  ev(&e, 65, 2);
  free(ns.b);
  /* channels */
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev(&e, 128, 0x112233); /* coloured; the rest FL's default (none here) */
  ev_wide(&e, 203, "Kick");
  ev_wide(&e, 196, "C:\\Users\\x\\Packs\\kick.wav");
  ev(&e, 135, 48);
  ev(&e, 104, 2); /* into insert 2 */
  unsigned char basic[24] = {0};
  basic[0] = 9600 & 0xff, basic[1] = 9600 >> 8; /* pan: half right */
  basic[4] = 6400 & 0xff, basic[5] = 6400 >> 8; /* volume: 50 % */
  ev_data(&e, 219, basic, sizeof basic);
  ev(&e, 64, 1);
  ev(&e, 21, 2);
  ev(&e, 104, 3);
  ev_wide(&e, 201, "Fruity Wrapper");
  BUF st = {0}, w = {0};
  put_u(&st, 1, 4);
  static const unsigned char comp[] = "COMPONENT", cont[] = "CTRL";
  rec(&st, 1, "header..", 8);
  rec(&st, 3, comp, sizeof comp - 1);
  rec(&st, 2, cont, sizeof cont - 1);
  rec(&st, 4, "fl", 2);
  put_u(&w, 10, 4);
  static const unsigned char guid[16] = {0x58, 0x45, 0x53, 0x56, 0x73, 0x66,
                                         0x73, 0x50, 0x65, 0x72, 0x75, 0x6d,
                                         0x20, 0x32, 0x00, 0x00};
  rec(&w, 54, "Serum 2", 7);
  rec(&w, 56, "Xfer Records", 12);
  rec(&w, 52, guid, 16);
  rec(&w, 53, st.b, st.n);
  ev_wide(&e, 203, "Bass");
  ev_data(&e, 213, w.b, w.n);
  free(st.b);
  free(w.b);
  ev(&e, 64, 2);
  ev(&e, 21, 2);
  ev_wide(&e, 201, "3x Osc");
  ev_data(&e, 213, "osc", 3);
  ev(&e, 0, 0); /* disabled */
  ev(&e, 104, 1);
  ev(&e, 64, 3);
  ev(&e, 21, 3);
  ev_wide(&e, 203, "Layer");
  ev(&e, 94, 0);
  ev(&e, 94, 1);
  ev(&e, 64, 4);
  ev(&e, 21, 4);
  ev_wide(&e, 203, "Loop");
  ev_wide(&e, 196, "C:\\tmp\\loop.wav");
  ev(&e, 104, 0);
  unsigned char params[120] = {0};
  float t = 192 * 4; /* the sample spans 4 beats */
  memcpy(params + 96, &t, 4);
  params[108] = 0xfe, params[109] = params[110] = params[111] = 0xff;
  ev_data(&e, 215, params, sizeof params);
  ev(&e, 70, 2); /* reversed */
  ev(&e, 64, 5);
  ev(&e, 21, 5); /* automation */
  ev(&e, 64, 6);
  ev(&e, 21, 4); /* an audio clip never placed */
  ev_wide(&e, 196, "C:\\tmp\\unused.wav");
  /* the first arrangement */
  ev(&e, 99, 0);
  ev_wide(&e, 241, "Arrangement");
  BUF it = {0};
  /* 0x1000 not muted (FL 26's, on clips that play) */
  item(&it, rs, 0, 20481, 384, 0x1000, 0xffffffffu, 0, 1);
  item(&it, rs, 384, 20481, 96, 0, 96, 0, 1); /* its window from 96 */
  item(&it, rs, 768, 20481, 384, 0x2000, 0xffffffffu, 0, 1); /* muted */
  float off = ms_of(500);
  uint32_t offb;
  memcpy(&offb, &off, 4);
  item(&it, rs, 0, 4, 768, 0, offb, 10, 0.5f);
  item(&it, rs, 0, 5, 384, 0, 0xffffffffu, 0, 1); /* automation */
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  ev(&e, 148, 192);
  ev_wide(&e, 205, "Drop");
  ev(&e, 148, (8u << 24) | 384);
  ev(&e, 33, 6);
  ev(&e, 34, 8);
  /* a second arrangement, its item and marker not imported */
  ev(&e, 99, 1);
  BUF it2 = {0};
  item(&it2, rs, 0, 20481, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it2.b, it2.n);
  free(it2.b);
  ev(&e, 148, 96);
  ev_wide(&e, 205, "Other");
  mixer(&e);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* --- the parser alone, its files faked ----------------------------------- */

static DAW_SAMPLE *fake_clip(void *user, DAW_PROJECT *p, const char *path,
                             char *err, size_t errlen) {
  (void)user;
  (void)err;
  (void)errlen;
  float *x = calloc(RATE, sizeof(float)); /* a second */
  DAW_SAMPLE *s = daw_sample_add(p, path, x, RATE, RATE, 1);
  if (s) {
    s->total = RATE;
  }
  return s;
}

static DAW_KEYMAP *fake_keymap(void *user, DAW_PROJECT *p, const char *path,
                               int one_shot, char *err, size_t errlen) {
  (void)user;
  (void)err;
  (void)errlen;
  float *x = calloc(RATE / 10, sizeof(float));
  DAW_SAMPLE *s = daw_sample_add(p, path, x, RATE / 10, RATE, 1);
  DAW_KEYMAP *k = s ? daw_keymap_add(p, "kick") : NULL;
  DAW_REGION *r = k ? daw_keymap_region(k, s) : NULL;
  if (r) {
    r->loop_mode = one_shot ? DAW_LOOP_ONE_SHOT : DAW_LOOP_NONE;
  }
  return r ? k : NULL;
}

/* states into memory: the last one kept for a look */
static unsigned char kept[4096];
static size_t kept_len;

/* 3x Osc's, apart */
static unsigned char kept_osc[16];
static size_t kept_osc_len;

static char *fake_state(void *user, const char *name, const void *data,
                        size_t len) {
  (void)user;
  if (strstr(name, "3x Osc") && len <= sizeof kept_osc) {
    memcpy(kept_osc, data, len);
    kept_osc_len = len;
  }
  if (len <= sizeof kept) {
    memcpy(kept, data, len);
    kept_len = len;
  }
  char *s = malloc(strlen(name) + 7);
  sprintf(s, "STATE:%s", name);
  return s;
}

/* an impulse: the clip's fake under the asked path (factory ones only) */
static DAW_SAMPLE *fake_impulse(void *user, DAW_PROJECT *p, const char *path,
                                int factory, char *err, size_t errlen) {
  if (!factory) {
    snprintf(err, errlen, "not a factory one");
    return NULL;
  }
  return fake_clip(user, p, path, err, errlen);
}

static const DAW_FLP_FILES FAKE = {fake_clip,    fake_keymap, fake_state, NULL,
                                   fake_impulse, 0,           NULL,       0};

static DAW_TRACK *track_named(const DAW_PROJECT *p, const char *name) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (!strcmp(p->tracks[i]->name, name)) {
      return p->tracks[i];
    }
  }
  return NULL;
}

static const DAW_NOTE *note_at(const DAW_CLIP *c, int64_t start) {
  for (size_t i = 0; c && i < c->n_notes; i++) {
    if (c->notes[i].start == start) {
      return &c->notes[i];
    }
  }
  return NULL;
}

/* the mixer as groups, a flattened insert, a return, a sidechain */
static void test_mixer(const DAW_PROJECT *p) {
  DAW_TRACK *drums = track_named(p, "DRUMS"), *kick = track_named(p, "Kick"),
            *bass = track_named(p, "Bass"), *osc = track_named(p, "3x Osc"),
            *verb = track_named(p, "VERB"), *loop = track_named(p, "Loop");
  if (!drums || !kick || !bass || !osc || !verb || !loop) {
    DAW_TEST_ASSERT(0, "the mixer's tracks there");
    return;
  }
  DAW_TEST_ASSERT(drums->color == (0x804020u | DAW_COLOR_SET) &&
                      kick->color == (0x332211u | DAW_COLOR_SET) &&
                      !bass->color && !verb->color && !osc->color,
                  "colours: an insert's (a group's), a channel's not FL's "
                  "default, none else");
  DAW_TEST_ASSERT(daw_track_color(p, (size_t)daw_track_index(p, osc)) ==
                      drums->color,
                  "a track without one shows its group's");
  const int gi = daw_track_index(p, drums);
  const double top = pow(10, 5.6 / 20);
  DAW_TEST_ASSERT(drums->kind == DAW_TRACK_GROUP && drums->parent == -1 &&
                      osc->parent == gi && kick->parent == gi &&
                      loop->parent == -1 && bass->parent == -1,
                  "an insert a group: its channel and the insert routed "
                  "into it inside");
  DAW_TEST_ASSERT(fabs(drums->chain.mixer.volume - top) < 1e-3 &&
                      fabsf(drums->chain.mixer.pan - 0.5f) < 1e-6f,
                  "its fader at the top: +5.6 dB; its pan");
  DAW_TEST_ASSERT(fabsf(p->master.mixer.volume - 1.0f) < 1e-6f,
                  "the master at its start value (216: 0 dB), not where it "
                  "was saved (225: half, %g)",
                  (double)p->master.mixer.volume);
  const DAW_DEVICE *rack =
      drums->chain.n_devices == 2 ? drums->chain.devices[0] : NULL;
  DAW_CHAIN *wet =
      rack && daw_rack_inner_n(rack) == 2 ? daw_rack_inner(rack, 0) : NULL;
  DAW_CHAIN *dry = wet ? daw_rack_inner(rack, 1) : NULL;
  DAW_TEST_ASSERT(
      rack && !strcmp(rack->type->id, DAW_EFFECT_RACK) && wet &&
          wet->n_devices == 1 && fabsf(wet->mixer.volume - 0.5f) < 1e-6f &&
          dry->n_devices == 0 && fabsf(dry->mixer.volume - 0.5f) < 1e-6f &&
          drums->chain.devices[1]->bypass && !rack->bypass,
      "a slot at 50 %%: a rack, wet and dry; a slot off "
      "bypassed");
  DAW_TEST_ASSERT(kick->chain.n_devices == 2 &&
                      fabsf(kick->chain.mixer.volume - 0.25f) < 1e-6f &&
                      fabsf(kick->chain.mixer.pan - 0.5f) < 1e-6f,
                  "a one-channel insert flattened: its effect after the "
                  "sampler, the channel's volume (50 %% squared) and pan");
  DAW_TEST_ASSERT(fabs(bass->chain.mixer.volume -
                       pow(9032 / 12800.0, 5.6 / 20 / log10(16000 / 12800.0))) <
                      1e-4,
                  "a route's level folded into the fader");
  DAW_TEST_ASSERT(
      verb->kind == DAW_TRACK_RETURN && verb->chain.n_devices == 2 &&
          bass->chain.mixer.send[0] > 0.1f &&
          bass->chain.mixer.send[0] < 0.5f && kick->chain.mixer.send[0] == 0,
      "a bus fed only by sends: a return, the send's level");
  const DAW_DEVICE *eq =
      verb->chain.n_devices == 2 ? verb->chain.devices[1] : NULL;
  const float *q = eq ? eq->params : NULL;
  const int on1 = eq ? daw_param_index(eq->type, "band1 on") : -1,
            on3 = eq ? daw_param_index(eq->type, "band3 on") : -1;
  DAW_TEST_ASSERT(
      eq && !strcmp(eq->type->id, "daw.eq8") && on1 >= 0 && on3 >= 0 &&
          q[on1] == 0 && q[on3] == 1 && q[on3 + 1] == UDSP_EQ_HIGH_SHELF &&
          fabs(q[on3 + 2] - 10 * pow(1600, sqrt(42199 / 65536.0))) < 1 &&
          q[on3 + 3] == -18,
      "an insert's own EQ: an Parametric EQ after its effects, the band set "
      "(a high shelf, -18 dB at %g Hz) the only one on",
      q && on3 >= 0 ? (double)q[on3 + 2] : 0.0);
  const DAW_DEVICE *keyed = wet ? wet->devices[0] : NULL;
  DAW_TEST_ASSERT(keyed && keyed->input[1].track == bass->id &&
                      keyed->input[1].tap == DAW_TAP_POST_MIXER,
                  "a sidechain-only route: into the target's first effect");
}

static void test_full(size_t rs) {
  printf("-- %zu-byte playlist items\n", rs);
  size_t n;
  unsigned char *f = song(rs, &n);
  char err[256] = "", *report = NULL;
  kept_len = 0;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  free(f);
  DAW_TEST_ASSERT(p && report, "parsed (%s)", err);
  if (!p) {
    return;
  }
  const DAW_TEMPO_MAP *tm = &p->tempo;
  DAW_TEST_ASSERT(
      tm->n >= 2 && daw_tempo_bpm_milli(tm->segs[0].rate, RATE) == 150000 &&
          tm->segs[0].beats_per_bar == 3 && tm->segs[0].beat_unit == 4,
      "150 BPM in 3/4: the tempo past FL 25.2's short event");
  DAW_TEST_ASSERT(tm->segs[tm->n - 1].tick == 384 * 10 &&
                      tm->segs[tm->n - 1].beats_per_bar == 6 &&
                      tm->segs[tm->n - 1].beat_unit == 8,
                  "6/8 from the signature marker at beat 4");
  DAW_TEST_ASSERT(p->n_markers == 1 && p->markers[0].tick == 1920 &&
                      !strcmp(p->markers[0].name, "Drop"),
                  "the first arrangement's marker, the second's not");
  static const char *order[] = {"Loop", "DRUMS", "3x Osc",
                                "Kick", "Bass",  "VERB"};
  int in_order = p->n_tracks == 6;
  for (size_t i = 0; in_order && i < 6; i++) {
    in_order = !strcmp(p->tracks[i]->name, order[i]);
  }
  DAW_TEST_ASSERT(in_order,
                  "the tracks: the master's channels, then its inserts' "
                  "groups with theirs inside, the returns last; no layer, "
                  "automation, audio clip never placed or insert nothing "
                  "feeds (%zu)",
                  p->n_tracks);
  DAW_TRACK *kick = track_named(p, "Kick"), *bass = track_named(p, "Bass"),
            *osc = track_named(p, "3x Osc"), *loop = track_named(p, "Loop");
  if (!kick || !bass || !osc || !loop) {
    daw_project_free(p);
    free(report);
    return;
  }
  /* the sampler */
  const DAW_DEVICE *sd = kick->chain.n_devices ? kick->chain.devices[0] : NULL;
  DAW_TEST_ASSERT(sd && !strcmp(sd->type->id, "daw.sampler") &&
                      p->n_keymaps == 1 &&
                      p->keymaps[0]->regions[0].root == 48 &&
                      p->keymaps[0]->regions[0].loop_mode == DAW_LOOP_ONE_SHOT,
                  "a sampler channel: our sampler, one shot, its root key");
  /* the VST3 */
  const DAW_DEVICE *bd = bass->chain.n_devices ? bass->chain.devices[0] : NULL;
  const DAW_PLUGIN *bp = bd ? bd->data : NULL;
  DAW_TEST_ASSERT(
      bd && daw_device_missing(bd) && bp && !strcmp(bp->format, "vst3") &&
          !strcmp(bp->name, "Serum 2") && !strcmp(bp->vendor, "Xfer Records") &&
          !strcmp(bp->id, "56534558667350736572756D20320000") && bp->state &&
          !strcmp(bp->state, "STATE:002 Serum 2.vstpreset"),
      "a VST3: a placeholder by its class id (COM order "
      "swapped), its state a .vstpreset");
  DAW_TEST_ASSERT(
      osc->chain.mixer.mute && !kick->chain.mixer.mute &&
          osc->chain.n_devices == 1 &&
          !strcmp(((DAW_PLUGIN *)osc->chain.devices[0]->data)->format,
                  "builtin"),
      "FL's own plugin: a placeholder; a disabled channel muted");
  /* the notes */
  DAW_TEST_ASSERT(kick->n_clips == 2 && bass->n_clips == 3 && osc->n_clips == 0,
                  "a clip per item and channel with notes in its window");
  DAW_TEST_ASSERT(kick->n_clips == 2 && !kick->clips[0]->muted &&
                      kick->clips[1]->muted && kick->clips[1]->start == 7680 &&
                      kick->clips[1]->n_notes == 2 && bass->n_clips == 3 &&
                      bass->clips[2]->muted && !bass->clips[1]->muted &&
                      p->length == 7680, /* the audio clip's end */
                  "a muted item: muted clips with its notes, the song's end "
                  "left to what plays");
  if (kick->n_clips == 2 && bass->n_clips == 3) {
    const DAW_CLIP *k0 = kick->clips[0], *b0 = bass->clips[0],
                   *b1 = bass->clips[1];
    DAW_TEST_ASSERT(k0->start == 0 && k0->length == 3840 && b1->start == 3840 &&
                        b1->length == 960,
                    "clips where the items are, as long (ticks x10)");
    const DAW_NOTE *kn = note_at(k0, 0), *kl = note_at(k0, 1920);
    DAW_TEST_ASSERT(kn && kn->pitch == 36 && kn->length == 240 &&
                        fabsf(kn->velocity - 100 / 128.0f) < 1e-6f,
                    "a note: its key, length and velocity");
    DAW_TEST_ASSERT(kl && kl->pitch == 64 && kl->length == 240 &&
                        note_at(b0, 1920) != NULL,
                    "the layer's note on both its channels, a step long");
    DAW_TEST_ASSERT(k0->n_notes == 2 && b0->n_notes == 2 && note_at(b0, 960) &&
                        note_at(b0, 960)->velocity == 1,
                    "the slide and the channel not there left out");
    DAW_TEST_ASSERT(b1->n_notes == 1 && note_at(b1, 0) &&
                        note_at(b1, 0)->pitch == 60,
                    "a windowed item: its notes from its start offset on");
  }
  /* the audio */
  const DAW_CLIP *ac = loop->n_clips == 1 ? loop->clips[0] : NULL;
  DAW_TEST_ASSERT(ac && ac->sample && ac->start == 0 && ac->length == 7680 &&
                      ac->offset == RATE / 2 &&
                      fabsf(ac->gain + 6.0206f) < 0.01f &&
                      ac->fade_in == RATE / 100,
                  "an audio clip: from 500 ms in, its fade and gain");
  DAW_TEST_ASSERT(ac && ac->warp && ac->bpm_milli == 240000,
                  "stretched: a warped clip, 4 beats over its second = 240 "
                  "BPM");
  const char *want[] = {
      "1 muted playlist clip: kept, muted",
      "1 other arrangement (1 clips): only the first imported",
      "1 automation clip (1 on the playlist): 0 lanes",
      "1 slide notes: left out",
      "1 notes or clips of a channel not in the rack: left out",
      "1 notes' fine pitch: left out",
      "1 audio clip channel not on the playlist: left out",
      "Layer: a layer -- its notes on its 2 channels",
      "Loop: a reversed audio clip: plays forwards",
      "3x Osc (FL's own): a placeholder",
      "the mixer's faders and the channels' volume: FL's curves guessed",
      "DRUMS: its stereo separation: left out",
      "audio clips stretched in FL's mode -2",
  };
  for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
    DAW_TEST_ASSERT(strstr(report, want[i]) != NULL, "reported: %s", want[i]);
  }
  DAW_TEST_ASSERT(!track_named(p, "Not a channel") &&
                      p->master.n_devices == 1 &&
                      daw_device_missing(p->master.devices[0]),
                  "the mixer's events not taken for a channel's: the "
                  "master's slot on the master");
  test_mixer(p);
  daw_project_free(p);
  free(report);
}

/* --- automation (fl3) ------------------------------------------------- */

/* an automation clip's points (234): FL's header, then each its beats
 * from the one before, value, tension and shape */
typedef struct {
  double beats, value;
  float tension;
  uint16_t type;
} APT;

static void auto_clip(BUF *e, int chan, const APT *p, size_t n) {
  ev(e, 64, (uint32_t)chan);
  ev(e, 21, 5);
  BUF b = {0};
  put_u(&b, 1, 4);
  put_u(&b, 64, 4);
  put_u(&b, 1024, 4);
  put_u(&b, 0, 1);
  put_u(&b, 3, 4);
  put_u(&b, n, 4);
  for (size_t k = 0; k < n; k++) {
    uint64_t v;
    memcpy(&v, &p[k].beats, 8);
    put_u(&b, v, 8);
    memcpy(&v, &p[k].value, 8);
    put_u(&b, v, 8);
    put_f(&b, p[k].tension);
    put_u(&b, p[k].type, 2);
    put_u(&b, 0, 2);
  }
  put_u(&b, 0, 8); /* a footer */
  put_u(&b, 0, 8);
  ev_data(e, 234, b.b, b.n);
  free(b.b);
}

/* a remote control (227): clip channel chan moves target */
static void remote(BUF *e, int chan, uint32_t target) {
  BUF b = {0};
  put_u(&b, 0, 2);
  put_u(&b, (uint32_t)chan, 4);
  put_u(&b, 0, 2);
  put_u(&b, target, 4);
  put_u(&b, 8, 4);
  put_u(&b, 469, 4);
  ev_data(e, 227, b.b, b.n);
  free(b.b);
}

static uint32_t f32_bits(float f) {
  uint32_t v;
  memcpy(&v, &f, 4);
  return v;
}

/* Kick (a sampler at 50 %) alone in insert 1 (flattened), Bass (a VST3)
 * on the master; clips: a ramp moving Bass's parameter 7 and its volume,
 * placed whole and windowed; a hold on insert 1's fader; the tempo 150
 * -> 180; the main volume and the master's fader; a curved ramp on Bass's
 * parameter 3; a pattern recording Bass's volume */
static unsigned char *auto_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 150000);
  BUF pa = {0};
  put_u(&pa, 0, 4);
  put_u(&pa, 0x00010000, 4); /* channel 1's volume */
  put_u(&pa, 12800, 4);
  put_u(&pa, 96, 4);
  put_u(&pa, 0x00010000, 4);
  put_u(&pa, 6400, 4);
  ev(&e, 65, 1);
  ev_data(&e, 223, pa.b, pa.n);
  free(pa.b);
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Kick");
  ev_wide(&e, 196, "C:\\kick.wav");
  ev(&e, 104, 1);
  unsigned char basic[24] = {0};
  basic[4] = 6400 & 0xff, basic[5] = 6400 >> 8; /* volume 50 % */
  ev_data(&e, 219, basic, sizeof basic);
  ev(&e, 64, 1);
  ev(&e, 21, 2);
  ev(&e, 104, 0);
  ev_wide(&e, 201, "Fruity Wrapper");
  BUF w = {0};
  put_u(&w, 10, 4);
  static const unsigned char guid[16] = {1, 2,  3,  4,  5,  6,  7,  8,
                                         9, 10, 11, 12, 13, 14, 15, 16};
  rec(&w, 54, "Synth", 5);
  rec(&w, 52, guid, 16);
  ev_wide(&e, 203, "Bass");
  ev_data(&e, 213, w.b, w.n);
  free(w.b);
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  static const APT hold[] = {{0, 0.25, 0, 0}, {2, 0.75, 0, 2}};
  static const APT tempo[] = {{0, 0.75, 0, 0}, {4, 1, 0, 0}};
  static const APT one[] = {{0, 0.5, 0, 0}};
  static const APT bend[] = {{0, 0, 0, 0}, {4, 1, -0.5f, 0}};
  auto_clip(&e, 2, ramp, 2);
  auto_clip(&e, 3, hold, 2);
  auto_clip(&e, 4, tempo, 2);
  auto_clip(&e, 5, one, 1);
  auto_clip(&e, 6, bend, 2);
  remote(&e, 2, 0x00018007); /* Bass's plugin, parameter 7 */
  remote(&e, 2, 0x00010000); /* Bass's volume */
  remote(&e, 3, ((uint32_t)(0x7000 + 64) << 16) | 0x1fc0); /* insert 1 */
  remote(&e, 4, 0x40000005);                               /* the tempo */
  remote(&e, 5, 0x40000000);                               /* the main volume */
  remote(&e, 5, (uint32_t)0x7000 << 16 | 0x1fc0);          /* the master's */
  remote(&e, 6, 0x00018003);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 1536, 2, 192, 0, f32_bits(2), 0, 1); /* beats 2..4 */
  item(&it, 88, 0, 3, 384, 0, 0xbf800000u, 0, 1);
  item(&it, 88, 384, 4, 384, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 0, 5, 96, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 0, 6, 384, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 768, 20481, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  static const int to_master[] = {0};
  insert(&e, "KICK", 0x0c, NULL, to_master, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static double vol_norm(double db) {
  return daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME],
                           (float)(db < -60 ? -60 : db));
}

/* FL's fader at x (0..1 of 16000) in dB, as the import's guess */
static double fader_db(double x) {
  return 20 * (5.6 / 20 / log10(16000 / 12800.0)) * log10(x * 16000 / 12800);
}

static void test_automation(void) {
  printf("-- automation\n");
  size_t n;
  unsigned char *f = auto_song(&n);
  char err[256] = "", *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  free(f);
  DAW_TEST_ASSERT(p && report, "parsed (%s)", err);
  if (!p) {
    return;
  }
  DAW_TRACK *bass = track_named(p, "Bass"), *kick = track_named(p, "Kick");
  const DAW_DEVICE *inst =
      bass && bass->chain.n_devices ? bass->chain.devices[0] : NULL;
  if (!bass || !kick || !inst) {
    DAW_TEST_ASSERT(0, "the tracks there");
    daw_project_free(p);
    free(report);
    return;
  }
  const DAW_ENVELOPE *e7 = daw_env_find(bass, DAW_AUTO_DEVICE, inst->id, 7);
  DAW_TEST_ASSERT(e7 && e7->n_points >= 2 && e7->points[0].tick == 0 &&
                      e7->points[0].value == 0 &&
                      fabs(daw_env_at(e7, 1920) - 0.5) < 1e-6 &&
                      fabs(daw_env_at(e7, 3840) - 1) < 1e-6,
                  "a plugin's parameter: a lane on its placeholder by FL's "
                  "index, the ramp straight");
  DAW_TEST_ASSERT(e7 && fabs(daw_env_at(e7, 15360) - 0.5) < 1e-6 &&
                      fabs(daw_env_at(e7, 15360 + 960) - 0.75) < 1e-6 &&
                      fabs(daw_env_at(e7, 15359) - 1) < 1e-6 &&
                      fabs(daw_env_at(e7, 40000) - 1) < 1e-6,
                  "placed again windowed (beats 2..4): held before it, a "
                  "jump into its window");
  const DAW_ENVELOPE *bv =
      daw_env_find(bass, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  DAW_TEST_ASSERT(bv && daw_env_at(bv, 0) < 1e-6 &&
                      fabs(daw_env_at(bv, 1920) - vol_norm(20 * log10(0.25))) <
                          0.003 &&
                      fabs(daw_env_at(bv, 3840) - vol_norm(0)) < 1e-4,
                  "the same clip's second target: the channel's volume (50 "
                  "%% squared at its middle), sampled within the "
                  "tolerance");
  DAW_TEST_ASSERT(bv && bv->n_points < 40, "the samples thinned (%zu points)",
                  bv ? bv->n_points : 0);
  DAW_TEST_ASSERT(
      bv && fabs(daw_env_at(bv, 7680) - vol_norm(0)) < 1e-4 &&
          fabs(daw_env_at(bv, 7680 + 900) - vol_norm(0)) < 1e-4 &&
          fabs(daw_env_at(bv, 7680 + 960) - vol_norm(20 * log10(0.25))) < 1e-4,
      "a pattern's recorded volume: steps where it's placed");
  const DAW_ENVELOPE *kv =
      daw_env_find(kick, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  const double chan_db = 20 * log10(0.25);
  DAW_TEST_ASSERT(kv &&
                      fabs(daw_env_at(kv, 1000) -
                           vol_norm(fader_db(0.25) + chan_db)) < 1e-4 &&
                      fabs(daw_env_at(kv, 1919) -
                           vol_norm(fader_db(0.25) + chan_db)) < 1e-4 &&
                      fabs(daw_env_at(kv, 1920) -
                           vol_norm(fader_db(0.75) + chan_db)) < 1e-4,
                  "a flattened insert's fader: the track's volume, its "
                  "channel's level added; a hold a jump");
  const DAW_ENVELOPE *e3 = daw_env_find(bass, DAW_AUTO_DEVICE, inst->id, 3);
  DAW_TEST_ASSERT(e3 && e3->n_points == 2 &&
                      fabsf(e3->points[0].curve - 0.5f) < 1e-6f &&
                      e3->points[1].tick == 3840,
                  "a single curve: one of our bends");
  const DAW_TEMPO_SEG *t0 = daw_tempo_map_point(&p->tempo, 3840),
                      *t1 = daw_tempo_map_point(&p->tempo, 7680);
  DAW_TEST_ASSERT(daw_tempo_bpm_milli(p->tempo.segs[0].rate, RATE) == 150000 &&
                      t0 && t0->tick == 3840 && t0->ramp &&
                      daw_tempo_bpm_milli(t0->rate, RATE) == 150000 && t1 &&
                      t1->tick == 7680 && !t1->ramp &&
                      daw_tempo_bpm_milli(t1->rate, RATE) == 180000,
                  "the tempo's clip: 60 + 120 x its value, a ramp");
  const char *want[] = {
      "automation of the main volume (no lanes on the master): left out",
      "automation of the master (no lanes on the master): left out",
      "5 automation clips (5 on the playlist): 5 lanes",
      "automation curves: FL's tension guessed",
  };
  for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
    DAW_TEST_ASSERT(report && strstr(report, want[i]) != NULL, "reported: %s",
                    want[i]);
  }
  /* saved and loaded back: the placeholder's lanes by their index */
  char proj[512];
  snprintf(proj, sizeof proj, "%s/auto", dir);
  DAW_TEST_ASSERT(daw_project_save(p, proj, err, sizeof err), "saved (%s)",
                  err);
  char warn[512] = "";
  DAW_PROJECT *q =
      daw_project_load(proj, 0, err, sizeof err, warn, sizeof warn);
  DAW_TRACK *qb = q ? track_named(q, "Bass") : NULL;
  const DAW_DEVICE *qi =
      qb && qb->chain.n_devices ? qb->chain.devices[0] : NULL;
  const DAW_ENVELOPE *q7 =
      qi ? daw_env_find(qb, DAW_AUTO_DEVICE, qi->id, 7) : NULL;
  DAW_TEST_ASSERT(q7 && e7 && q7->n_points == e7->n_points &&
                      fabs(daw_env_at(q7, 15360 + 960) - 0.75) < 1e-6,
                  "loaded back: a placeholder's lane by its index (%s)", err);
  daw_project_free(q);
  daw_project_free(p);
  free(report);
}

/* --- FL's own effects (fl4) ---------------------------------------------- */

/* a state of n ints (then bytes zeroed up to len) */
static void ints(BUF *o, const int32_t *v, size_t n, size_t len) {
  for (size_t k = 0; k < n; k++) {
    put_u(o, (uint32_t)v[k], 4);
  }
  while (o->n < len) {
    put_u(o, 0, 1);
  }
}

/* insert 1 "FX" fed by channel 0 (a sampler) and a second channel, so a
 * group: its slots Parametric EQ 2, Limiter (both modes), Reeverb 2,
 * Delay 2, Compressor, Soft Clipper, Balance, a second Soft Clipper
 * switched off; automation on the EQ's band 1 gain, the reverb's decay,
 * the balance's level, the compressor's slot's mix, the soft clipper's
 * slot's on switch and the switched-off one's mix */
static unsigned char *fx_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Snare" : "Kick");
    ev_wide(&e, 196, "C:\\kick.wav");
    ev(&e, 104, 1);
  }
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  auto_clip(&e, 2, ramp, 2);
  const uint32_t ins1 = (uint32_t)(0x7000 + 64) << 16;
  remote(&e, 2, ins1 | 0x8000); /* slot 0 (the EQ): band 1 gain */
  remote(&e, 2, (ins1 + (3u << 16)) | 0x8005); /* slot 3 (Reeverb 2): decay */
  remote(&e, 2, (ins1 + (7u << 16)) | 0x8001); /* slot 7 (Balance): level */
  remote(&e, 2, (ins1 + (5u << 16)) | 0x1f01); /* slot 5's mix */
  remote(&e, 2, (ins1 + (6u << 16)) | 0x1f00); /* slot 6's on switch */
  remote(&e, 2, (ins1 + (8u << 16)) | 0x1f01); /* slot 8's mix (it's off) */
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  static const char *const names[] = {
      "Fruity Parametric EQ 2", "Fruity Limiter", "Fruity Limiter",
      "Fruity Reeverb 2",       "Fruity Delay 2", "Fruity Compressor",
      "Fruity Soft Clipper",    "Fruity Balance", "Fruity Soft Clipper"};
  for (int k = 0; k < 9; k++) {
    BUF st = {0};
    if (k == 0) {
      /* version; gains; freqs; widths; types; orders; level */
      const int32_t v[37] = {
          8, 600, 0,     1800,  0,     0,     0, 0, 32768, 32768, 0,   32768, 0,
          0, 0,   16384, 16384, 16384, 32768, 0, 0, 0,     6,     2,   5,     3,
          0, 0,   0,     0,     0,     0,     3, 0, 0,     0,     -300};
      ints(&st, v, 37, 309);
    } else if (k == 1 || k == 2) {
      int32_t v[37] = {6, 1122, 1000, 980, 1115, 3,    5000,
                       3, 2882, 500,  0,   0,    1000, 20000};
      ints(&st, v, 37, 168);
      st.b[152] = (unsigned char)(k == 2); /* the mode */
    } else if (k == 3) {
      const int32_t v[16] = {10001, 75,  40, 0,   50, 100, 15,  40,
                             100,   500, 0,  128, 64, 64,  684, 0};
      ints(&st, v, 16, 66);
    } else if (k == 4) {
      const int32_t v[8] = {0, 128, 128, 64, 144, 0, 2, 128};
      ints(&st, v, 8, 32);
    } else if (k == 5) {
      const int32_t v[7] = {2, -200, 40, 30, 100, 200, 1};
      ints(&st, v, 7, 28);
    } else if (k == 6 || k == 8) {
      const int32_t v[2] = {127, 128};
      ints(&st, v, 2, 8);
    } else {
      const int32_t v[2] = {-64, 128};
      ints(&st, v, 2, 8);
    }
    ev_wide(&e, 201, names[k]);
    ev_data(&e, 213, st.b, st.n);
    ev(&e, 98, (uint32_t)k);
    free(st.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  BUF v = {0};
  init(&v, 1, 8, 0x1f00, 0); /* slot 8 off */
  ev_data(&e, 225, v.b, v.n);
  free(v.b);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static float pv(const DAW_DEVICE *d, const char *name) {
  for (uint32_t i = 0; d && i < d->type->n_params; i++) {
    if (!strcmp(d->type->params[i].name, name)) {
      return d->params[i];
    }
  }
  return NAN;
}

static void test_fx(void) {
  printf("-- FL's own effects\n");
  size_t n;
  unsigned char *f = fx_song(&n);
  char err[256] = "", *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  free(f);
  DAW_TRACK *g = p ? track_named(p, "FX") : NULL;
  DAW_TEST_ASSERT(g && g->kind == DAW_TRACK_GROUP && g->chain.n_devices == 9,
                  "the insert a group, its nine slots ours (%s)", err);
  if (!g || g->chain.n_devices != 9) {
    daw_project_free(p);
    free(report);
    return;
  }
  DAW_DEVICE **dv = g->chain.devices;
  const DAW_DEVICE *eq = dv[0];
  DAW_TEST_ASSERT(!strcmp(eq->type->id, "daw.eq8") &&
                      pv(eq, "band1 shape") == UDSP_EQ_BELL &&
                      fabsf(pv(eq, "band1 gain") - 6) < 1e-4f &&
                      fabsf(pv(eq, "band1 freq") - 632.456f) < 0.01f &&
                      fabsf(pv(eq, "band1 q") - 1 / (0.26f * 3)) < 1e-3f,
                  "EQ 2's peak: a bell, its gain, 20 x 1000^0.5 Hz, its Q "
                  "from its width");
  DAW_TEST_ASSERT(pv(eq, "band2 shape") == UDSP_EQ_BAND_PASS &&
                      pv(eq, "band3 shape") == UDSP_EQ_LOW_SHELF &&
                      fabsf(pv(eq, "band3 gain") - 18) < 1e-4f &&
                      pv(eq, "band4 shape") == UDSP_EQ_LOW_CUT_48 &&
                      pv(eq, "band5 on") == 0 && pv(eq, "band8 on") == 0 &&
                      fabsf(pv(eq, "output") + 3) < 1e-4f,
                  "a band pass, a shelf at +18 dB, a steep high pass, the "
                  "bands off off, its level");
  DAW_TEST_ASSERT(!strcmp(dv[1]->type->id, "daw.limiter") &&
                      fabsf(pv(dv[1], "gain") - 20 * log10f(1.122f)) < 1e-3f &&
                      fabsf(pv(dv[1], "ceiling") - 20 * log10f(0.98f)) <
                          1e-3f &&
                      fabsf(pv(dv[1], "release") - 50) < 1e-4f,
                  "the limiter: its gain and ceiling linear (1000 = 0 dB)");
  DAW_TEST_ASSERT(
      !strcmp(dv[2]->type->id, "daw.compressor") &&
          fabsf(pv(dv[2], "threshold") - 20 * log10f(0.5f)) < 1e-3f &&
          fabsf(pv(dv[2], "makeup") - 20 * log10f(1.122f)) < 1e-3f &&
          fabsf(pv(dv[2], "release") - 200) < 1e-4f,
      "the limiter in its compressor mode: our compressor");
  const DAW_DEVICE *rv =
      daw_rack_inner_n(dv[3]) == 2 && daw_rack_inner(dv[3], 0)->n_devices
          ? daw_rack_inner(dv[3], 0)->devices[0]
          : NULL;
  DAW_TEST_ASSERT(
      rv && !strcmp(rv->type->id, "daw.reverb") &&
          fabsf(daw_rack_inner(dv[3], 0)->mixer.volume - 0.5f) < 1e-6f &&
          fabsf(daw_rack_inner(dv[3], 1)->mixer.volume - 1) < 1e-6f &&
          pv(rv, "dry/wet") == 100 && fabsf(pv(rv, "decay") - 1.5f) < 1e-5f &&
          fabsf(pv(rv, "damping") - 4000) < 1e-2f,
      "Reeverb 2: wholly wet in a rack at FL's wet (50 %%), dry "
      "beside; its decay, damping");
  const DAW_DEVICE *dl =
      daw_rack_inner_n(dv[4]) == 2 && daw_rack_inner(dv[4], 0)->n_devices
          ? daw_rack_inner(dv[4], 0)->devices[0]
          : NULL;
  DAW_TEST_ASSERT(dl && !strcmp(dl->type->id, "daw.delay") &&
                      pv(dl, "sync") == 1 && pv(dl, "div left") == 6 &&
                      fabsf(pv(dl, "feedback") - 50) < 1e-4f &&
                      pv(dl, "ping pong") == 1 && pv(dl, "filter") == 0,
                  "Delay 2: 144 a dotted eighth (synced), its feedback, ping "
                  "pong, no cut");
  /* the compressor's and the soft clipper's slots automated: racks, a
   * Utility after each in the wet chain, one alone in the dry */
  const DAW_DEVICE *cp = NULL, *sc = NULL, *uw[2] = {NULL}, *ud[2] = {NULL};
  for (int k = 0; k < 2; k++) {
    const DAW_DEVICE *r = dv[5 + k];
    const DAW_CHAIN *w = daw_rack_inner_n(r) == 2 ? daw_rack_inner(r, 0) : NULL;
    const DAW_CHAIN *dr = w ? daw_rack_inner(r, 1) : NULL;
    if (w && w->n_devices == 2 && dr->n_devices == 1 &&
        !strcmp(w->devices[1]->type->id, "daw.utility") &&
        !strcmp(dr->devices[0]->type->id, "daw.utility") && !r->bypass) {
      *(k ? &sc : &cp) = w->devices[0];
      uw[k] = w->devices[1];
      ud[k] = dr->devices[0];
    }
  }
  DAW_TEST_ASSERT(cp && !strcmp(cp->type->id, "daw.compressor") &&
                      fabsf(pv(cp, "threshold") + 20) < 1e-4f &&
                      fabsf(pv(cp, "ratio") - 4) < 1e-4f &&
                      fabsf(pv(cp, "attack") - 10) < 1e-4f &&
                      fabsf(pv(cp, "knee") - 6) < 1e-4f,
                  "the compressor (DawVert's scales), in its slot's rack");
  DAW_TEST_ASSERT(
      sc && !strcmp(sc->type->id, "daw.saturator") && pv(uw[0], "gain") == 0 &&
          pv(ud[0], "gain") == DAW_UTILITY_FLOOR_DB && pv(uw[1], "gain") == 0 &&
          pv(ud[1], "gain") == DAW_UTILITY_FLOOR_DB,
      "the soft clipper a saturator, in its rack; the slots' "
      "Utilities at their mix (100 %%): wet 0 dB, dry silent");
  DAW_TEST_ASSERT(!strcmp(dv[7]->type->id, "daw.utility") &&
                      pv(dv[7], "balance") == -0.5f &&
                      fabsf(pv(dv[7], "gain") - 20 * log10f(0.5f)) < 1e-4f,
                  "Balance a Gain Tool: its gain, its balance");
  /* automation by FL's index onto ours */
  const DAW_ENVELOPE *eg = daw_env_find(g, DAW_AUTO_DEVICE, eq->id, 3);
  DAW_TEST_ASSERT(
      eg &&
          fabs(daw_env_at(eg, 0) -
               daw_param_to_norm(&eq->type->params[3], -18)) < 1e-4 &&
          fabs(daw_env_at(eg, 1920) -
               daw_param_to_norm(&eq->type->params[3], 0)) < 1e-3,
      "EQ 2's band 1 gain automated: Parametric EQ's (-18 .. 18 dB)");
  const DAW_ENVELOPE *ed =
      rv ? daw_env_find(g, DAW_AUTO_DEVICE, rv->id, 2) : NULL;
  DAW_TEST_ASSERT(ed &&
                      fabs(daw_env_at(ed, 3840) -
                           daw_param_to_norm(&rv->type->params[2], 20)) < 1e-3,
                  "Reeverb 2's decay automated: our reverb's, inside its "
                  "rack");
  const DAW_PARAM_INFO *gi = &daw_utility_type.params[UT_GAIN];
  const DAW_ENVELOPE *bv = daw_env_find(g, DAW_AUTO_DEVICE, dv[7]->id, UT_GAIN);
  DAW_TEST_ASSERT(
      bv && !daw_env_find(g, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME) &&
          fabs(daw_env_at(bv, 0) - daw_param_to_norm(gi, -70)) < 1e-4 &&
          fabs(daw_env_at(bv, 3840) -
               daw_param_to_norm(gi, 20 * log10f(1.25f))) < 1e-3,
      "Balance's level automated: its Gain Tool's gain (320 / 256 at the "
      "top), the track's volume left alone");
#define AT(e, tick, db)                                                        \
  ((e) && fabs(daw_env_at((e), (tick)) - daw_param_to_norm(gi, (db))) < 2e-3)
  const DAW_ENVELOPE *mw =
      uw[0] ? daw_env_find(g, DAW_AUTO_DEVICE, uw[0]->id, UT_GAIN) : NULL;
  const DAW_ENVELOPE *md =
      ud[0] ? daw_env_find(g, DAW_AUTO_DEVICE, ud[0]->id, UT_GAIN) : NULL;
  const float half = 20 * log10f(0.5f);
  DAW_TEST_ASSERT(AT(mw, 0, -70) && AT(mw, 1920, half) && AT(mw, 3840, 0) &&
                      AT(md, 0, 0) && AT(md, 1920, half) && AT(md, 3840, -70),
                  "a slot's mix automated: its wet Gain Tool's gain rising, "
                  "its dry one's falling");
  const DAW_ENVELOPE *ow =
      uw[1] ? daw_env_find(g, DAW_AUTO_DEVICE, uw[1]->id, UT_GAIN) : NULL;
  const DAW_ENVELOPE *od =
      ud[1] ? daw_env_find(g, DAW_AUTO_DEVICE, ud[1]->id, UT_GAIN) : NULL;
  DAW_TEST_ASSERT(AT(ow, 0, -70) && AT(od, 0, 0) && AT(ow, 3840, 0) &&
                      AT(od, 3840, -70),
                  "a slot's on switch automated: off the dry alone, on the "
                  "wet at its mix");
  DAW_TEST_ASSERT(!strcmp(dv[8]->type->id, "daw.saturator") && dv[8]->bypass &&
                      !daw_env_find(g, DAW_AUTO_DEVICE, dv[8]->id, 0) &&
                      report &&
                      strstr(report, "a mixer slot's mix while it's switched "
                                     "off (FL plays it dry)"),
                  "a switched-off slot's mix automated: FL bypasses it -- "
                  "the device off, no rack, no lanes, reported");
#undef AT
  daw_project_free(p);
  free(report);
}

/* the .vstpreset made of the wrapper's state: its class id, the
 * component's and the controller's states */
static void test_vstpreset(void) {
  size_t n;
  unsigned char *f = song(88, &n);
  char err[256], *report = NULL;
  DAW_FLP_FILES files = FAKE;
  kept_osc_len = 0;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &files, &report, err, sizeof err);
  free(f);
  DAW_TRACK *osc = p ? track_named(p, "3x Osc") : NULL;
  const DAW_PLUGIN *op =
      osc && osc->chain.n_devices ? osc->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(op && op->state &&
                      !strcmp(op->state, "STATE:003 3x Osc.flstate") &&
                      kept_osc_len == 3 && !memcmp(kept_osc, "osc", 3),
                  "FL's own plugin's state kept as it was");
  daw_project_free(p);
  free(report);
  BUF e = {0}, st = {0}, w = {0};
  static const char ver[] = "24.1.0";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 64, 0);
  ev(&e, 21, 2);
  ev_wide(&e, 201, "Fruity Wrapper");
  put_u(&st, 1, 4);
  rec(&st, 3, "COMPONENT", 9);
  rec(&st, 2, "CTRL", 4);
  put_u(&w, 10, 4);
  static const unsigned char guid[16] = {1, 2,  3,  4,  5,  6,  7,  8,
                                         9, 10, 11, 12, 13, 14, 15, 16};
  rec(&w, 54, "Plug", 4);
  rec(&w, 52, guid, 16);
  rec(&w, 53, st.b, st.n);
  ev_data(&e, 213, w.b, w.n);
  f = flp_of(&e, &n);
  kept_len = 0;
  p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  char cid[33];
  void *blob = NULL;
  size_t blen = 0;
  int ok =
      p && kept_len && daw_vstpreset_read(kept, kept_len, cid, &blob, &blen);
  const unsigned char *bb = blob;
  DAW_TEST_ASSERT(ok && !strcmp(cid, "0403020106050807090A0B0C0D0E0F10") &&
                      blen == 4 + 9 + 4 + 4 && bb[0] == 9 &&
                      !memcmp(bb + 4, "COMPONENT", 9) && bb[13] == 4 &&
                      !memcmp(bb + 17, "CTRL", 4),
                  "the .vstpreset: the canonical class id, the component's "
                  "and the controller's states");
  free(blob);
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  free(st.b);
  free(w.b);
}

static char *file_bytes(const char *path, size_t *n);

/* a Kilohearts component state: 1, the zip's length, a zip holding
 * state.json (json); malloc'd, *len long */
static uint8_t *khs_state(const char *json, size_t *len) {
  char path[600];
  snprintf(path, sizeof path, "%s/khs.zip", dir);
  const MEMBER m = {"state.json", (const unsigned char *)json, strlen(json), 1};
  size_t z = 0;
  char *zip = zip_write(path, &m, 1, 0, "") ? file_bytes(path, &z) : NULL;
  uint8_t *out = zip ? malloc(z + 8) : NULL;
  if (out) {
    const uint32_t v[2] = {1, (uint32_t)z};
    for (int k = 0; k < 8; k++) {
      out[k] = (uint8_t)(v[k / 4] >> (8 * (k % 4)));
    }
    memcpy(out + 8, zip, z);
    *len = z + 8;
  }
  free(zip);
  return out;
}

/* a wrapped VST3 (event 213's bytes) named name by vendor, its component
 * state st */
static void wrapper(BUF *w, const char *name, const char *vendor,
                    const void *st, size_t n) {
  BUF s = {0};
  put_u(&s, 1, 4);
  rec(&s, 3, st, n);
  put_u(w, 10, 4);
  static const unsigned char guid[16] = {9, 8, 7, 6, 5, 4, 3, 2,
                                         1, 2, 3, 4, 5, 6, 7, 8};
  rec(w, 54, name, strlen(name));
  rec(w, 56, vendor, strlen(vendor));
  rec(w, 52, guid, 16);
  rec(w, 53, s.b, s.n);
  free(s.b);
}

/* channel num, a VST3 by vendor named name, its component state st */
static void khs_channel(BUF *e, int num, const char *name, const char *vendor,
                        const void *st, size_t n) {
  BUF w = {0};
  ev(e, 64, (uint32_t)num);
  ev(e, 21, 2);
  ev_wide(e, 201, "Fruity Wrapper");
  ev_wide(e, 203, name);
  wrapper(&w, name, vendor, st, n);
  ev_data(e, 213, w.b, w.n);
  free(w.b);
}

/* Kilohearts' plugins (v2): their states read and reported -- the module,
 * a Snap Heap's unknown snap-in, a broken state's reason -- still
 * placeholders with their .vstpreset kept; another vendor's the same
 * bytes left alone */
static void test_khs(void) {
  size_t dn = 0, hn = 0;
  uint8_t *dsp = khs_state(
      "{\"model\": {\"$type\": \"disperser\", \"order\": \"14\"}}", &dn);
  size_t cn = 0;
  uint8_t *conv =
      khs_state("{\"model\": {\"$type\": \"convolver\", \"feedback\": \"0.5\", "
                "\"sample\": {\"data\": {\"path\": [\"factory\", \"Impulse "
                "Responses\", \"Metallic.flac\"]}}}}",
                &cn);
  uint8_t *heap = khs_state(
      "{\"model\": {\"$type\": \"micropass\", \"lanes\": [{\"snapins\": "
      "{\"snapins\": [{\"state\": {\"model\": {\"$type\": \"nonesuch\"}}},"
      " {\"state\": {\"main\": {\"model\": {\"$type\": \"multipass\","
      " \"lanes\": [{\"snapins\": {\"snapins\": [{\"type_id\": "
      "\"kzzz\"}]}}]}}}}]}}]}}",
      &hn);
  if (!dsp || !heap) {
    DAW_TEST_ASSERT(0, "Kilohearts states made");
    free(dsp);
    free(heap);
    return;
  }
  BUF e = {0};
  static const char ver[] = "24.1.0";
  ev_data(&e, 199, ver, sizeof ver);
  khs_channel(&e, 0, "Disperser", "Kilohearts", dsp, dn);
  khs_channel(&e, 1, "Snap Heap", "Kilohearts", heap, hn);
  khs_channel(&e, 2, "kHs Limiter", "Kilohearts", "\1\0\0\0\4\0\0\0junk", 12);
  khs_channel(&e, 3, "Lookalike", "Someone", dsp, dn);
  khs_channel(&e, 4, "kHs Convolver", "Kilohearts", conv, cn);
  size_t n;
  unsigned char *f = flp_of(&e, &n);
  char err[256], *report = NULL;
  kept_len = 0;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  static const char *const want[] = {
      "Disperser (Kilohearts' Disperser): our disperser",
      "Snap Heap (Kilohearts' Snap Heap): our rack, its lanes: 0 snap-ins "
      "ours, 1 placeholder",
      "Snap Heap (Kilohearts): a nonesuch inside: none of our devices for it "
      "yet, a placeholder",
      "Snap Heap (Kilohearts): a snap-in unreadable: left out",
      "kHs Limiter (Kilohearts): its state unreadable (an older",
  };
  for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
    DAW_TEST_ASSERT(report && strstr(report, want[i]), "reported: %s", want[i]);
  }
  DAW_TEST_ASSERT(report && !strstr(report, "Lookalike (Kilohearts"),
                  "another vendor's plugin: not read as Kilohearts'");
  const DAW_TRACK *t = p ? track_named(p, "Lookalike") : NULL;
  const DAW_PLUGIN *pl =
      t && t->chain.n_devices ? t->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(pl && !strcmp(pl->format, "vst3") && pl->state &&
                      strstr(pl->state, ".vstpreset"),
                  "another vendor's: a placeholder, its .vstpreset kept");
  t = p ? track_named(p, "kHs Convolver") : NULL;
  const DAW_DEVICE *cv = t && t->chain.n_devices ? t->chain.devices[0] : NULL;
  const DAW_SAMPLE *ir = cv ? cv->data : NULL;
  DAW_TEST_ASSERT(cv && !strcmp(cv->type->id, "daw.convolver") && ir &&
                      !strcmp(ir->path, "Impulse Responses/Metallic.flac") &&
                      pv(cv, "feedback") == 50,
                  "a Kilohearts Convolver: ours, on the impulse the files' "
                  "hook read by its factory path");
  /* the Snap Heap a rack: its lane's nonesuch a placeholder holding its
   * model, the Multipass nested after it a rack too */
  t = p ? track_named(p, "Snap Heap") : NULL;
  const DAW_DEVICE *sh =
      t && t->chain.n_devices == 1 ? t->chain.devices[0] : NULL;
  const DAW_CHAIN *in = sh && sh->n_chains == 1 ? sh->chains[0] : NULL;
  pl = in && in->n_devices == 2 &&
               !strcmp(in->devices[0]->type->id, "daw.missing")
           ? in->devices[0]->data
           : NULL;
  DAW_TEST_ASSERT(sh && !strcmp(sh->type->id, DAW_EFFECT_RACK) && pl &&
                      !strcmp(pl->format, "kilohearts") &&
                      !strcmp(pl->id, "nonesuch") && pl->state &&
                      strstr(pl->state, "nonesuch.json") &&
                      !strcmp(in->devices[1]->type->id, DAW_EFFECT_RACK),
                  "a Snap Heap: our rack, a snap-in we've no device for a "
                  "placeholder inside, its model kept (%s)",
                  pl && pl->state ? pl->state : "none");
  daw_project_free(p);
  free(report);
  report = NULL;
  /* --keep-plugins: Kilohearts' kept as themselves, ours left out */
  DAW_FLP_FILES keep = FAKE;
  keep.keep_plugins = 1;
  p = daw_flp_parse(f, n, RATE, &keep, &report, err, sizeof err);
  t = p ? track_named(p, "Disperser") : NULL;
  const DAW_DEVICE *kd = t && t->chain.n_devices ? t->chain.devices[0] : NULL;
  pl = kd ? kd->data : NULL;
  DAW_TEST_ASSERT(kd && !strncmp(kd->type->id, "daw.missing", 11) && pl &&
                      !strcmp(pl->format, "vst3") && pl->state &&
                      strstr(pl->state, ".vstpreset") && report &&
                      !strstr(report, "our disperser"),
                  "kept: the Disperser a placeholder for the plugin itself, "
                  "its .vstpreset kept, not ours (%s)",
                  kd ? kd->type->id : "none");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  free(dsp);
  free(heap);
  free(conv);
}

/* Kilohearts' modules in an insert's slots (v3): a Distortion that's off
 * stays bypassed, a Limiter ours; automation on a made one reported */
static void test_khs_slots(void) {
  size_t dn = 0, ln = 0;
  uint8_t *dist = khs_state(
      "{\"model\": {\"$type\": \"distortion\", \"type\": \"overdrive\", "
      "\"drive\": \"2\", \"defaults\": {\"enabled\": \"false\"}}}",
      &dn);
  uint8_t *lim = khs_state("{\"model\": {\"$type\": \"limiter\", "
                           "\"pre_gain\": \"2\", \"release\": \"0.05\"}}",
                           &ln);
  if (!dist || !lim) {
    DAW_TEST_ASSERT(0, "Kilohearts states made");
    free(dist);
    free(lim);
    return;
  }
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Snare" : "Kick");
    ev_wide(&e, 196, "C:\\kick.wav");
    ev(&e, 104, 1);
  }
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  auto_clip(&e, 2, ramp, 2);
  const uint32_t ins1 = (uint32_t)(0x7000 + 64) << 16;
  remote(&e, 2, ins1 | 0x8000); /* slot 0 (the Distortion): its first */
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    wrapper(&w, k ? "kHs Limiter" : "kHs Distortion", "Kilohearts",
            k ? lim : dist, k ? ln : dn);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  size_t n;
  unsigned char *f = flp_of(&e, &n);
  char err[256], *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  const DAW_TRACK *fx = p ? track_named(p, "FX") : NULL;
  const DAW_DEVICE *sat = fx && fx->chain.n_devices == 2 ? fx->chain.devices[0]
                                                         : NULL,
                   *li = sat ? fx->chain.devices[1] : NULL;
  DAW_TEST_ASSERT(sat && !strcmp(sat->type->id, "daw.saturator") &&
                      sat->bypass && pv(sat, "curve") == UDSP_SHAPE_TANH &&
                      fabsf(pv(sat, "drive") - 20 * log10f(2)) < 1e-4f,
                  "a Kilohearts Distortion that's off: our saturator, "
                  "bypassed");
  DAW_TEST_ASSERT(li && !strcmp(li->type->id, "daw.limiter") && !li->bypass &&
                      fabsf(pv(li, "gain") - 20 * log10f(2)) < 1e-4f &&
                      fabsf(pv(li, "release") - 50) < 1e-3f,
                  "a kHs Limiter: ours, on");
  DAW_TEST_ASSERT(report && strstr(report, "a Kilohearts plugin made ours: "
                                           "its parameters' automation"),
                  "its automation (Kilohearts' indices unknown): reported, "
                  "not laid on our parameters");
  int lanes = 0;
  for (size_t k = 0; fx && k < fx->n_envs; k++) {
    lanes += fx->envs[k]->kind == DAW_AUTO_DEVICE;
  }
  DAW_TEST_ASSERT(fx && !lanes, "no lane on the made device");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  free(dist);
  free(lim);
}

/* mda Overdrive's wrapper (event 213's bytes): a VST2 by its id, its
 * parameters as FL keeps them (-9, a byte, -2, 12 zeros, their count,
 * the floats, a program) */
static void mda_wrapper(BUF *w, float drive, float muffle, float out) {
  BUF st = {0};
  put_u(&st, 0xfffffff7u, 4);
  put_u(&st, 5, 1);
  put_u(&st, 0xfffffffeu, 4);
  put_u(&st, 0, 8);
  put_u(&st, 0, 4);
  put_u(&st, 3, 4);
  put_f(&st, drive);
  put_f(&st, muffle);
  put_f(&st, out);
  put_u(&st, 1, 4);
  static const char prog[28] = "Soft Overdrive";
  put(&st, prog, sizeof prog);
  put_u(w, 10, 4);
  rec(w, 51, "Oadm", 4);
  rec(w, 54, "mda Overdrive", 13);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

static int param_named(const DAW_DEVICE *d, const char *name) {
  for (uint32_t i = 0; d && i < d->type->n_params; i++) {
    if (!strcmp(d->type->params[i].name, name)) {
      return (int)i;
    }
  }
  return -1;
}

/* bus FX's two slots an mda Overdrive each (output +20 dB; +4 dB with
 * some muffle), the first's output and the second's drive automated */
static unsigned char *mda_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) { /* two: insert 1 stays a bus */
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Snare" : "Kick");
    ev_wide(&e, 196, "C:\\kick.wav");
    ev(&e, 104, 1);
  }
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  const uint32_t ins1 = (uint32_t)(0x7000 + 64) << 16;
  auto_clip(&e, 2, ramp, 2);
  remote(&e, 2, ins1 | 0x8000 | 2); /* slot 0: its output */
  auto_clip(&e, 3, ramp, 2);
  remote(&e, 3, (ins1 + (1u << 16)) | 0x8000); /* slot 1: its drive */
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 0, 3, 384, 0, 0xffffffffu, 0, 2);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    mda_wrapper(&w, k ? 0.55f : 0.38f, k ? 0.1f : 0, k ? 0.6f : 1);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* mda Overdrive (a VST2) made ours: our saturator on the root curve,
 * mda's drive its dry/wet; an output past the saturator's +12 dB in a
 * Utility after it, the two in a rack; muffle reported; automation of
 * the output onto the Utility, of the drive onto the dry/wet */
static void test_mda(void) {
  size_t n = 0;
  unsigned char *f = mda_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "FX") : NULL;
  DAW_DEVICE *rack =
                 fx && fx->chain.n_devices == 2 ? fx->chain.devices[0] : NULL,
             *one = rack ? fx->chain.devices[1] : NULL;
  DAW_CHAIN *c =
      rack && daw_rack_inner_n(rack) == 1 ? daw_rack_inner(rack, 0) : NULL;
  DAW_DEVICE *sat = c && c->n_devices == 2 ? c->devices[0] : NULL,
             *u = sat ? c->devices[1] : NULL;
  DAW_TEST_ASSERT(rack && !strcmp(rack->type->id, DAW_EFFECT_RACK) && sat &&
                      !strcmp(sat->type->id, "daw.saturator") &&
                      pv(sat, "curve") == UDSP_SHAPE_ROOT &&
                      pv(sat, "drive") == 0 && pv(sat, "output") == 0 &&
                      fabsf(pv(sat, "dry/wet") - 38) < 1e-3f &&
                      !strcmp(u->type->id, "daw.utility") &&
                      fabsf(pv(u, "gain") - 20) < 1e-4f,
                  "output 1.0 (+20 dB): a rack of our saturator on the root "
                  "curve (mda's drive its dry/wet) and a Gain Tool at +20");
  DAW_TEST_ASSERT(one && !strcmp(one->type->id, "daw.saturator") &&
                      fabsf(pv(one, "output") - 4) < 1e-4f &&
                      fabsf(pv(one, "dry/wet") - 55) < 1e-3f,
                  "output 0.6 (+4 dB): the saturator alone, its own output");
  DAW_TEST_ASSERT(report &&
                      strstr(report, "mda Overdrive (VST2): our "
                                     "saturator, its output in a "
                                     "Gain Tool") &&
                      strstr(report, "its muffle (a low pass): left out"),
                  "reported: the Utility, the muffle");
  const int ug = param_named(u, "gain"), mix = param_named(one, "dry/wet");
  const DAW_ENVELOPE *eo =
      u && ug >= 0 ? daw_env_find(fx, DAW_AUTO_DEVICE, u->id, (uint32_t)ug)
                   : NULL;
  const DAW_ENVELOPE *ed =
      one && mix >= 0
          ? daw_env_find(fx, DAW_AUTO_DEVICE, one->id, (uint32_t)mix)
          : NULL;
  DAW_TEST_ASSERT(eo &&
                      fabs(daw_env_at(eo, 0) -
                           daw_param_to_norm(&u->type->params[ug], -20)) < 1e-4,
                  "the output's automation on the Gain Tool's gain (-20 dB at "
                  "0)");
  DAW_TEST_ASSERT(ed && fabs(daw_env_at(ed, 0)) < 1e-4,
                  "the drive's automation on the saturator's dry/wet");
  daw_project_free(p);
  free(report);
  free(f);
}

/* LFOTool's wrapper (its id "OffX") on MIDI port 1: its chunk (FL's
 * record 53 past -9, an int, a byte, the length and 8 bytes) as the
 * plugin keeps it -- graph 1 from the bottom at 0 straight to the top at
 * 1/2, held; synced 1/4, retriggered Env, the volume 100 % -- and by
 * mode: its filter on (LT_FILTER), its split at 632 Hz on (LT_SPLIT, the
 * low band ducked; inverted the high), or the pan alone at +50 % (the
 * volume off) */
enum { LT_PLAIN, LT_FILTER, LT_SPLIT, LT_SPLIT_INV, LT_PAN, LT_MODES };
#define LT_CHUNK 18824
static void lfotool_wrapper(BUF *w, int mode) {
  uint8_t *c = calloc(1, LT_CHUNK);
  const double cv[3] = {0.5, 0.5, 0.5}, xv[3] = {0, 32768, 65536},
               yv[3] = {1, 0, 0};
  for (int i = 0; i < 3; i++) {
    memcpy(c + 8 * i, &cv[i], 8);
    memcpy(c + 6144 + 8 * i, &xv[i], 8);
    memcpy(c + 12288 + 8 * i, &yv[i], 8);
  }
  c[18784] = 2; /* its points but the last */
  const struct {
    size_t at;
    float v;
  } fl[] = {{18536, 18.5f / 42},
            {18540, 0.5f},
            {18544, 0.5f},
            {18548, mode == LT_PAN ? 0.75f : 0.5f},
            {18556, mode == LT_PAN ? 0.5f : 1},
            {18572, 1},
            {18484, 7.0f / 15},
            {18748, 0.5f},
            {18760, mode == LT_FILTER ? 1.0f : 0.0f}};
  for (size_t i = 0; i < sizeof fl / sizeof *fl; i++) {
    memcpy(c + fl[i].at, &fl[i].v, 4);
  }
  c[18803] = mode == LT_SPLIT || mode == LT_SPLIT_INV;
  c[18804] = mode == LT_SPLIT_INV;
  c[18592] = c[18593] = 1; /* triplets, dotted: on */
  c[18809] = c[18815] = 1; /* retriggered, Env */
  BUF st = {0};
  put_u(&st, 0xfffffff7u, 4);
  put_u(&st, 0xfffffe0du, 4);
  put_u(&st, 0xff, 1);
  put_u(&st, LT_CHUNK, 4);
  put_u(&st, 0, 8);
  put(&st, c, LT_CHUNK);
  free(c);
  BUF m = {0};
  put_u(&m, 1, 4); /* MIDI in: port 1 */
  put_u(&m, 0xffffffffu, 4);
  put_u(&m, 12, 4);
  put_u(&m, 0, 8);
  put_u(w, 10, 4);
  rec(w, 1, m.b, m.n);
  rec(w, 51, "OffX", 4);
  rec(w, 54, "LFOTool", 7);
  rec(w, 56, "Xfer Records", 12);
  rec(w, 53, st.b, st.n);
  free(m.b);
  free(st.b);
}

/* a MIDI Out channel on port 1, a kick into insert FX, its slots an
 * LFOTool each in every mode */
static unsigned char *lfotool_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "24.1.1.4234";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  ev(&e, 64, 0);
  ev(&e, 21, 2);
  ev_wide(&e, 201, "MIDI Out");
  ev_wide(&e, 203, "Duck notes");
  unsigned char mo[383] = {7};
  mo[24] = 1; /* port 1 */
  ev_data(&e, 213, mo, sizeof mo);
  ev(&e, 64, 1);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Kick");
  ev_wide(&e, 196, "C:\\kick.wav");
  ev(&e, 104, 1);
  ev(&e, 99, 0);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < LT_MODES; k++) {
    BUF w = {0};
    lfotool_wrapper(&w, k);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* LFOTool made ours (notes/vst-replace.md v6): an effect rack,
 * a Utility at level 0 its LFO moves all the way; the LFO drawn, unipolar,
 * 1/4, retriggered once, hearing the MIDI Out channel on its port; the
 * graph its gain (0 at the start, 1/2 a quarter in, 1 from halfway); one
 * with its filter on kept a placeholder */
static void test_lfotool(void) {
  size_t n = 0;
  unsigned char *f = lfotool_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  /* the insert fed by the kick alone: its chain the kick's */
  const DAW_TRACK *fx = p ? track_named(p, "Kick") : NULL;
  const DAW_TRACK *mo = p ? track_named(p, "Duck notes") : NULL;
  size_t at = 0;
  while (fx && at < fx->chain.n_devices &&
         strcmp(fx->chain.devices[at]->type->id, DAW_EFFECT_RACK) != 0) {
    at++;
  }
  DAW_DEVICE *r =
      fx && at + 1 < fx->chain.n_devices ? fx->chain.devices[at] : NULL;
  const DAW_DEVICE *ut = r && r->n_chains == 1 && r->chains[0]->n_devices == 1
                             ? r->chains[0]->devices[0]
                             : NULL;
  DAW_TEST_ASSERT(
      r && !strcmp(r->type->id, DAW_EFFECT_RACK) && ut &&
          !strcmp(r->chains[0]->name, "LFOTool") &&
          !strcmp(ut->type->id, "daw.utility") && pv(ut, "level") == 0 &&
          r->n_routes == 1 && r->routes[0].mod == 0 &&
          r->routes[0].device == ut->id && r->routes[0].param == UT_LEVEL &&
          r->routes[0].depth == 1.0f,
      "a rack: a Gain Tool at level 0, its LFO moving it all the way");
  if (!ut) {
    daw_project_free(p);
    free(report);
    free(f);
    return;
  }
  const float *m = r->params + DAW_RACK_MOD(0, 0);
  DAW_TEST_ASSERT(
      m[DAW_MOD_KIND] == DAW_MOD_LFO && m[DAW_MOD_SHAPE] == DAW_MOD_DRAWN &&
          m[DAW_MOD_UNIPOLAR] == 1 && m[DAW_MOD_SYNC] == 1 &&
          m[DAW_MOD_DIV] == 3 && m[DAW_MOD_RETRIG] == DAW_RETRIG_ONCE && mo &&
          r->notes_from == mo->id,
      "drawn, unipolar, 1/4, retriggered once, hearing the MIDI "
      "Out channel");
  const float g0 = (daw_synth_points_at(m, DAW_MOD_POINTS, 0.001) + 1) / 2,
              g1 = (daw_synth_points_at(m, DAW_MOD_POINTS, 0.25) + 1) / 2,
              g2 = (daw_synth_points_at(m, DAW_MOD_POINTS, 0.75) + 1) / 2;
  DAW_TEST_ASSERT(g0 < 0.01f && fabsf(g1 - 0.5f) < 0.01f && g2 > 0.99f,
                  "the gain drawn: 0, 1/2 a quarter in, 1 held (%g %g %g)", g0,
                  g1, g2);
  DAW_TEST_ASSERT(!strcmp(fx->chain.devices[at + 1]->type->id, "daw.missing") &&
                      report &&
                      strstr(report, "LFOTool (VST2): our Gain Tool's level") &&
                      strstr(report, "LFOTool: its filter: a placeholder"),
                  "its filter on: a placeholder, reported");
  /* the splits: our rack split into bands at 12 dB at 20 * 1000^0.5 Hz,
   * the Utility in the low band's chain (the high's inverted) */
  for (int inv = 0; inv < 2 && at + 3 + (size_t)inv < fx->chain.n_devices;
       inv++) {
    const DAW_DEVICE *s = fx->chain.devices[at + 2 + (size_t)inv];
    const DAW_CHAIN *in = s->n_chains == 2 ? s->chains[inv] : NULL,
                    *out = s->n_chains == 2 ? s->chains[!inv] : NULL;
    const DAW_DEVICE *u = in && in->n_devices == 1 ? in->devices[0] : NULL;
    DAW_TEST_ASSERT(
        !strcmp(s->type->id, DAW_EFFECT_RACK) &&
            s->split == DAW_RACK_BANDS_12 &&
            fabsf(s->params[DAW_RACK_SPLIT(0)] - 632.456f) < 0.01f && u &&
            !strcmp(u->type->id, "daw.utility") && out->n_devices == 0 &&
            s->n_routes == 1 && s->routes[0].device == u->id &&
            s->routes[0].param == UT_LEVEL,
        "its split%s: our bands at 12 dB at 632 Hz, the Gain Tool's level "
        "moved in the %s band",
        inv ? " inverted" : "", inv ? "high" : "low");
  }
  DAW_TEST_ASSERT(report &&
                      strstr(report, "in the low band of a 12 dB split") &&
                      strstr(report, "in the high band of a 12 dB split"),
                  "the splits reported");
  /* the pan: its Utility's pan from -50 % at depth 0.5 (+-50 % about the
   * centre as the graph goes), the level left alone */
  const DAW_DEVICE *pr =
      at + 4 < fx->chain.n_devices ? fx->chain.devices[at + 4] : NULL;
  const DAW_DEVICE *pu = pr && pr->n_chains == 1 && pr->chains[0]->n_devices
                             ? pr->chains[0]->devices[0]
                             : NULL;
  DAW_TEST_ASSERT(
      pu && pr->split == DAW_RACK_WHOLE && fabsf(pv(pu, "pan") + 50) < 1e-4f &&
          pv(pu, "level") == 100 && pr->n_routes == 1 &&
          pr->routes[0].param == UT_PAN &&
          fabsf(pr->routes[0].depth - 0.5f) < 1e-6f && report &&
          strstr(report, "our Gain Tool's pan by a rack's drawn LFO"),
      "the pan alone: the Gain Tool's pan from -50 %% at depth 0.5");
  daw_project_free(p);
  free(report);
  free(f);
}

/* a kick and a bass on the playlist, the bass's insert's slots
 * LFOTools: plain, split, pan */
static unsigned char *duck_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "24.1.1.4234";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  static const char *const names[2] = {"Kick", "Bass"};
  for (uint32_t c = 0; c < 2; c++) {
    ev(&e, 64, c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, names[c]);
    ev_wide(&e, 196, c ? "C:\\bass.wav" : "C:\\kick.wav");
    ev(&e, 104, c + 1);
  }
  ev(&e, 65, 1);
  BUF ns = {0};
  for (uint32_t b = 0; b < 4; b++) {
    note(&ns, 96 * b, 0, 0, 24, 60, 120, 100);
    note(&ns, 96 * b + 48, 0, 1, 24, 48, 120, 100);
  }
  ev_data(&e, 224, ns.b, ns.n);
  free(ns.b);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 60, 0, 20481, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  static const unsigned char route[1] = {1};
  ev_data(&e, 236, d, sizeof d); /* the master */
  ev_wide(&e, 204, "KICK");
  ev_data(&e, 236, d, sizeof d);
  ev_data(&e, 235, route, 1);
  ev_wide(&e, 204, "BASS");
  ev_data(&e, 236, d, sizeof d);
  static const int modes[3] = {LT_PLAIN, LT_SPLIT, LT_PAN};
  for (int k = 0; k < 3; k++) {
    BUF w = {0};
    lfotool_wrapper(&w, modes[k]);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* the Duck (session 91): an LFOTool's duck with a kick on the playlist
 * our Duck keyed by the kick's track after its fader, its curve the
 * graph; in a split's ducked band too; the pan stays a rack */
static void test_duck(void) {
  size_t n = 0;
  unsigned char *f = duck_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *kick = p ? track_named(p, "Kick") : NULL,
                  *bass = p ? track_named(p, "Bass") : NULL;
  const DAW_DEVICE *dk = NULL, *split = NULL, *pan = NULL;
  for (size_t i = 0; bass && i < bass->chain.n_devices; i++) {
    const DAW_DEVICE *dv = bass->chain.devices[i];
    if (!strcmp(dv->type->id, "daw.duck")) {
      dk = dv;
    } else if (!strcmp(dv->type->id, DAW_EFFECT_RACK) && !split) {
      split = dv;
    } else if (!strcmp(dv->type->id, DAW_EFFECT_RACK)) {
      pan = dv;
    }
  }
  DAW_TEST_ASSERT(kick && dk && dk->input[1].track == kick->id &&
                      dk->input[1].tap == DAW_TAP_POST_MIXER,
                  "a duck: our Duck, keyed by the kick after its fader");
  if (dk) {
    const float g0 = (daw_synth_points_at(dk->params, DUCK_POINTS, 0.001) + 1) /
                     2,
                g1 = (daw_synth_points_at(dk->params, DUCK_POINTS, 0.25) + 1) /
                     2;
    DAW_TEST_ASSERT(
        dk->params[DUCK_SHAPE] == DUCK_SHAPE_DRAWN &&
            dk->params[DUCK_SYNC] == 1 && dk->params[DUCK_DIV] == 3 &&
            g0 < 0.01f && fabsf(g1 - 0.5f) < 0.01f,
        "its curve the graph, a 1/4 from each kick (%g %g)", g0, g1);
  }
  const DAW_CHAIN *lo = split && split->n_chains == 2 ? split->chains[0] : NULL;
  DAW_TEST_ASSERT(
      kick && split && split->split == DAW_RACK_BANDS_12 && lo &&
          lo->n_devices == 1 && !strcmp(lo->devices[0]->type->id, "daw.duck") &&
          lo->devices[0]->input[1].track == kick->id && split->n_routes == 0,
      "split: a Duck in the low band, keyed the same");
  DAW_TEST_ASSERT(pan && pan->n_routes == 1 && pan->routes[0].param == UT_PAN,
                  "the pan alone: still a rack's LFO");
  DAW_TEST_ASSERT(report && strstr(report, "keyed by Kick's audio"),
                  "reported, naming the kick");
  daw_project_free(p);
  free(report);
  free(f);
}

/* OTT's wrapper: the VST2 (its id "TTfX"), or a VST3 wrapping it
 * (Steinberg's class id "XTSV" + the id; FL keeps the VST2's
 * parameters); its 19 parameters, the rest at their middles */
static void ott_wrapper(BUF *w, int vst3, const float *set) {
  float v[19] = {1,    0.5f, 0.5f, 0.5f, 0, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f,
                 0.5f, 0,    0,    0,    0, 0,    0,    0.5f, 0.5f};
  for (int i = 0; set && set[i] >= 0; i += 2) {
    v[(int)set[i]] = set[i + 1];
  }
  BUF st = {0};
  put_u(&st, 0xfffffff7u, 4);
  put_u(&st, 5, 1);
  put_u(&st, 0xfffffffeu, 4);
  put_u(&st, 0, 8);
  put_u(&st, 0, 4);
  put_u(&st, 19, 4);
  for (int i = 0; i < 19; i++) {
    put_f(&st, v[i]);
  }
  put_u(&st, 1, 4);
  static const char prog[28] = "DefaultProgram  ";
  put(&st, prog, sizeof prog);
  put_u(w, 10, 4);
  rec(w, 51, "TTfX", 4);
  static const char cid[16] = "XTSVTfoTtt";
  if (vst3) {
    rec(w, 52, cid, sizeof cid);
  }
  rec(w, 54, "OTT", 3);
  rec(w, 56, "Xfer Records", 12);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* bus FX's two slots an OTT each: the VST2 as the corpus has it most
 * (depth 0.32, time 0.185, out 0.515, down 0.84; its depth automated),
 * a VST3 wrapping it with its upward strength at the top, the high
 * threshold at 0.75, the low gain at 0.25, Clean XOV on */
static unsigned char *ott_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "26.1.0.4000";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Snare" : "Kick");
    ev_wide(&e, 196, "C:\\kick.wav");
    ev(&e, 104, 1);
  }
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  const uint32_t ins1 = (uint32_t)(0x7000 + 64) << 16;
  auto_clip(&e, 2, ramp, 2);
  remote(&e, 2, ins1 | 0x8000); /* slot 0: its depth */
  auto_clip(&e, 3, ramp, 2);
  remote(&e, 3, (ins1 + (1u << 16)) | 0x8000); /* slot 1: its depth */
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  item(&it, 88, 0, 3, 384, 0, 0xffffffffu, 0, 2);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  static const float common[] = {0, 0.32f, 1, 0.185f, 3, 0.515f, 18, 0.84f, -1};
  static const float odd[] = {0, 0.3f, 17, 1, 7, 0.75f, 8, 0.25f, 4, 1, -1};
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    ott_wrapper(&w, k, k ? odd : common);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static int near(float a, double b) { return fabs(a - b) < 1e-3; }

/* OTT (a VST2, or a VST3 wrapping it) made ours: our Multiband Dynamics
 * at its measured curves -- 88 Hz / 2.5 kHz, a boost of at most 35 dB, no
 * floor --, its depth our amount (the makeup by log2(1 + depth)), the
 * time the releases, a threshold knob both thresholds, the strengths the
 * slopes; an upward strength past our infinity: the depth in the ratios,
 * its automation not followed; Clean XOV reported */
static void test_ott(void) {
  size_t n = 0;
  unsigned char *f = ott_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "FX") : NULL;
  DAW_DEVICE *a = fx && fx->chain.n_devices == 2 ? fx->chain.devices[0] : NULL,
             *b = a ? fx->chain.devices[1] : NULL;
  DAW_TEST_ASSERT(a && b && !strcmp(a->type->id, "daw.multiband") &&
                      !strcmp(b->type->id, "daw.multiband"),
                  "both our Multiband Compressor (the VST2, the VST3 wrapping "
                  "it)");
  if (!b) {
    daw_project_free(p);
    free(report);
    free(f);
    return;
  }
  DAW_TEST_ASSERT(
      near(pv(a, "amount"), 32) && near(pv(a, "low split"), 88) &&
          near(pv(a, "high split"), 2500) && near(pv(a, "up max"), 35) &&
          pv(a, "floor") == MB_FLOOR_NONE && near(pv(a, "detector"), 1),
      "the depth our amount; 88 Hz / 2.5 kHz, +35 dB at most, "
      "no floor, RMS");
  DAW_TEST_ASSERT(
      near(pv(a, "above low"), -42.48) && near(pv(a, "below high"), -48.18) &&
          near(pv(a, "below ratio low"), 4.2) &&
          near(pv(a, "above ratio low"), 24.53) &&
          near(pv(a, "out low"), 15.42 * log2(1.32)) &&
          near(pv(a, "release low"), 84 * 4 * 0.185 * 0.185) &&
          near(pv(a, "attack mid"), 1) &&
          near(pv(a, "output"), 20 * log10(1.24)) && near(pv(a, "in mid"), 0),
      "the bands at OTT's: the makeup by log2(1 + depth), time "
      "0.185 the releases by (2 v)^2, the out gain (%.3f)",
      pv(a, "output"));
  const double su = (1 - 1 / 4.2) * 2 * 0.3;
  DAW_TEST_ASSERT(
      near(pv(b, "amount"), 100) &&
          near(pv(b, "below ratio low"), 1 / (1 - su)) &&
          near(pv(b, "above ratio low"), 1 / (1 - (1 - 1 / 24.53) * 0.3)) &&
          near(pv(b, "above high"), -43.43 + 12) &&
          near(pv(b, "below high"), -48.18 + 12) &&
          near(pv(b, "out low"), 15.42 * log2(1.3) + 20 * log10(0.5)),
      "upward strength 1: the depth in the ratios (amount 100), "
      "the high threshold +12 dB, the low gain -6 dB");
  DAW_TEST_ASSERT(report && strstr(report, "OTT (VST2): our Multiband") &&
                      strstr(report, "its depth in the ratios") &&
                      strstr(report, "its Clean XOV: left out"),
                  "reported: the depth in the ratios, Clean XOV");
  const int am = param_named(a, "amount");
  const DAW_ENVELOPE *ea =
      am >= 0 ? daw_env_find(fx, DAW_AUTO_DEVICE, a->id, (uint32_t)am) : NULL;
  const DAW_ENVELOPE *eb =
      am >= 0 ? daw_env_find(fx, DAW_AUTO_DEVICE, b->id, (uint32_t)am) : NULL;
  DAW_TEST_ASSERT(ea && fabs(daw_env_at(ea, 0)) < 1e-4 && !eb,
                  "the depth's automation on the amount; none where it's in "
                  "the ratios");
  daw_project_free(p);
  free(report);
  free(f);
}

/* Ozone Imager 2's wrapper: the VST2 (its id "2IOZ"; FL's 21 bytes, then
 * the chunk) or the VST3 wrapping it (Steinberg's class id, no record 51;
 * its component's record 3); the chunk iZotope's -- its length, "de 8a 68
 * 00", a version, the compressed and plain lengths, zlib, the program's
 * name -- over JSON holding the band's width, the stereoizer and, when
 * mono, ChannelOps' Mono on */
static void imager_wrapper(BUF *w, int vst3, double width, int stz, int mode,
                           double ms, int mono) {
  char json[1024];
  const int jn = snprintf(
      json, sizeof json,
      "{\"DSP State\": {\"Type\": \"Dictionary\", \"Value\": {\"DSP "
      "Elements\": {\"Type\": \"Dictionary\", \"Value\": {\"ChannelOps\": "
      "{\"Type\": \"Dictionary\", \"Value\": {\"Mono\": {\"Type\": \"Bool\", "
      "\"Value\": %s}}}, \"Stereo Imager\": {\"Type\": \"Dictionary\", "
      "\"Value\": {\"Band 1 Width Percent\": {\"Type\": \"Float\", \"Value\": "
      "%g}, \"Enable Stereoizer\": {\"Type\": \"Bool\", \"Value\": %s}, "
      "\"Num Bands\": {\"Type\": \"UInt\", \"Value\": 1}, \"Stereoizer "
      "Delay\": {\"Type\": \"Float\", \"Value\": %g}, \"Stereoizer Mode\": "
      "{\"Type\": \"UInt\", \"Value\": %d}}}}}}}, \"Major Version\": 1}",
      mono ? "true" : "false", width, stz ? "true" : "false", ms, mode);
  size_t zn = 0;
  unsigned char *z =
      ctui_deflate_compress((const unsigned char *)json, (size_t)jn, &zn);
  BUF c = {0}; /* the chunk past its length */
  put(&c, "\xde\x8a\x68\x00", 4);
  put_u(&c, 2, 4);
  put_u(&c, zn, 4);
  put_u(&c, (uint64_t)jn, 4);
  put(&c, z, zn);
  free(z);
  BUF st = {0};
  if (vst3) {
    static const unsigned char one[12] = {1};
    rec(&st, 1, one, sizeof one);
    rec(&st, 3, c.b, c.n);
  } else {
    put_u(&st, 0xfffffff7u, 4);
    put_u(&st, 13, 1);
    put_u(&st, 0xfffffffeu, 4);
    put_u(&st, 4 + c.n + 11, 4);
    put_u(&st, 0, 8);
    put_u(&st, c.n - 4, 4);
    put(&st, c.b, c.n);
    put_u(&st, 7, 4);
    put(&st, "Default", 7);
  }
  free(c.b);
  put_u(w, 10, 4);
  if (vst3) {
    static const char cid[] = "ZTSVIOO2zone Ima"; /* 16, no NUL */
    rec(w, 52, cid, 16);
  } else {
    rec(w, 51, "2IOZ", 4);
  }
  rec(w, 54, "Ozone Imager 2", 14);
  rec(w, 56, "iZotope", 7);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* bus FX's three slots an Ozone Imager 2 each: the VST2 as the corpus has
 * it most (38.7 %, stereoize II at 6 ms; its width automated), the VST3
 * at -100 % with stereoize I at 12.15 ms, a VST2 with its mono on */
static unsigned char *imager_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.4.4960";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Lead" : "Pad");
    ev_wide(&e, 196, "C:\\pad.wav");
    ev(&e, 104, 1);
  }
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  const uint32_t ins1 = (uint32_t)(0x7000 + 64) << 16;
  auto_clip(&e, 2, ramp, 2);
  remote(&e, 2, ins1 | 0x8000 | 3); /* slot 0: its width */
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 3; k++) {
    BUF w = {0};
    imager_wrapper(&w, k == 1, k == 1 ? -100 : 38.7, 1, k != 1,
                   k == 1 ? 12.15 : 6, k == 2);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* Ozone Imager 2 (a VST2, or the VST3 wrapping it) made ours: a Utility,
 * its width 100 + the band's, its stereoizer ours (I the delay, II the
 * diffuser) at its time; the width's automation on ours; a state off
 * Ozone's defaults (its mono) kept a placeholder, reported */
static void test_imager(void) {
  size_t n = 0;
  unsigned char *f = imager_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "FX") : NULL;
  DAW_DEVICE *a = fx && fx->chain.n_devices == 3 ? fx->chain.devices[0] : NULL,
             *b = a ? fx->chain.devices[1] : NULL,
             *c = a ? fx->chain.devices[2] : NULL;
  DAW_TEST_ASSERT(a && !strcmp(a->type->id, "daw.utility") &&
                      !strcmp(b->type->id, "daw.utility") &&
                      strcmp(c->type->id, "daw.utility") != 0,
                  "two Utilities (the VST2, the VST3), the mono one kept a "
                  "placeholder");
  if (!a) {
    daw_project_free(p);
    free(report);
    free(f);
    return;
  }
  DAW_TEST_ASSERT(near(pv(a, "width"), 138.7) &&
                      pv(a, "stereoize") == UT_STZ_DIFFUSE &&
                      near(pv(a, "stz time"), 6),
                  "38.7 %%: our width 138.7 %%, stereoize II our diffuser "
                  "at 6 ms");
  DAW_TEST_ASSERT(pv(b, "width") == 0.0f &&
                      pv(b, "stereoize") == UT_STZ_DELAY &&
                      near(pv(b, "stz time"), 12.15),
                  "the VST3 at -100 %%: our width 0, stereoize I our delay "
                  "at 12.15 ms");
  DAW_TEST_ASSERT(report &&
                      strstr(report,
                             "Ozone Imager 2: our Gain Tool (its width, "
                             "stereoize II our diffuser)") &&
                      strstr(report, "Ozone Imager 2: its ChannelOps's Mono: a "
                                     "placeholder"),
                  "reported: ours, the mono one's placeholder");
  const int wi = param_named(a, "width");
  const DAW_ENVELOPE *ew =
      wi >= 0 ? daw_env_find(fx, DAW_AUTO_DEVICE, a->id, (uint32_t)wi) : NULL;
  DAW_TEST_ASSERT(ew && fabs(daw_env_at(ew, 0)) < 1e-3,
                  "its width's automation on ours (-100 %% our 0)");
  daw_project_free(p);
  free(report);
  free(f);
}

/* Ozone 11 Imager's wrapper: the VST3 wrapping the VST2 "ZIAZ", its
 * component's record 3 the chunk, the Stereo Imager in four bands (band
 * 2 off with drop), its stereoizer, Recover Sides; band 3 soloed with
 * solo */
static void imager11_wrapper(BUF *w, int drop, int solo) {
  char json[2048];
  const int jn = snprintf(
      json, sizeof json,
      "{\"DSP State\": {\"Type\": \"Dictionary\", \"Value\": {\"DSP "
      "Elements\": {\"Type\": \"Dictionary\", \"Value\": {\"Stereo Imager\": "
      "{\"Type\": \"Dictionary\", \"Value\": {\"Band 0 Active\": {\"Type\": "
      "\"Bool\", \"Value\": true}, \"Band 1 Active\": {\"Type\": \"Bool\", "
      "\"Value\": true}, \"Band 2 Active\": {\"Type\": \"Bool\", \"Value\": "
      "%s}, \"Band 3 Active\": {\"Type\": \"Bool\", \"Value\": true}, \"Band "
      "3 Solo\": {\"Type\": \"Bool\", \"Value\": %s}, \"Band 1 Width "
      "Percent\": {\"Type\": \"Float\", \"Value\": -71.0}, \"Band 2 Width "
      "Percent\": {\"Type\": \"Float\", \"Value\": -30.8}, \"Band 3 Width "
      "Percent\": {\"Type\": \"Float\", \"Value\": 24.9}, \"Band 4 Width "
      "Percent\": {\"Type\": \"Float\", \"Value\": 53.3}, \"Crossover Cutoff "
      "1\": {\"Type\": \"Float\", \"Value\": 216.8}, \"Crossover Cutoff 2\": "
      "{\"Type\": \"Float\", \"Value\": 740.8}, \"Crossover Cutoff 3\": "
      "{\"Type\": \"Float\", \"Value\": 3943.9}, \"Num Bands\": {\"Type\": "
      "\"UInt\", \"Value\": 4}, \"Enable Stereoizer\": {\"Type\": \"Bool\", "
      "\"Value\": true}, \"Stereoizer Mode\": {\"Type\": \"UInt\", \"Value\": "
      "0}, \"Stereoizer Delay\": {\"Type\": \"Float\", \"Value\": 6}, "
      "\"Recover Sides Enabled\": {\"Type\": \"Bool\", \"Value\": true}, "
      "\"Recover Sides Gain Offset (dB)\": {\"Type\": \"Float\", \"Value\": "
      "-27.9}}}}}}}}",
      drop ? "false" : "true", solo ? "true" : "false");
  size_t zn = 0;
  unsigned char *z =
      ctui_deflate_compress((const unsigned char *)json, (size_t)jn, &zn);
  BUF c = {0};
  put(&c, "\xde\x8a\x68\x00", 4);
  put_u(&c, 4, 4);
  put_u(&c, zn + 4, 4);
  put_u(&c, (uint64_t)jn, 4);
  put(&c, z, zn);
  free(z);
  BUF st = {0};
  static const unsigned char one[12] = {1};
  rec(&st, 1, one, sizeof one);
  rec(&st, 3, c.b, c.n);
  free(c.b);
  put_u(w, 10, 4);
  static const char cid[] = "ZTSVIAOZzone Pro"; /* 16, no NUL */
  rec(w, 52, cid, 16);
  rec(w, 54, "Ozone 11 Imager", 15);
  rec(w, 56, "iZotope", 7);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* a pad into insert FX (flattened onto it), three Ozone 11 Imagers in its
 * slots: the corpus' template, band 2 off, band 3 soloed */
static unsigned char *imager11_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.4.4960";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Pad");
  ev_wide(&e, 196, "C:\\pad.wav");
  ev(&e, 104, 1);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 0, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 3; k++) {
    BUF w = {0};
    imager11_wrapper(&w, k == 1, k == 2);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* Ozone 11 Imager made ours: our Imager -- its active bands' widths in
 * order, split at the first cutoffs, the stereoizer, recover and its
 * gain; a band soloed kept a placeholder, reported */
static void test_imager11(void) {
  size_t n = 0;
  unsigned char *f = imager11_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "Pad") : NULL; /* FX flattened */
  DAW_DEVICE *a = fx && fx->chain.n_devices == 4 ? fx->chain.devices[1] : NULL,
             *b = a ? fx->chain.devices[2] : NULL,
             *c = a ? fx->chain.devices[3] : NULL;
  DAW_TEST_ASSERT(a && !strcmp(a->type->id, "daw.imager") &&
                      !strcmp(b->type->id, "daw.imager") &&
                      strcmp(c->type->id, "daw.imager") != 0,
                  "two Imagers, the soloed one kept a placeholder");
  if (a) {
    DAW_TEST_ASSERT(
        pv(a, "bands") == 4 && near(pv(a, "width 1"), -71) &&
            near(pv(a, "width 4"), 53.3) && near(pv(a, "split 3"), 3943.9) &&
            pv(a, "stereoize") == UT_STZ_DELAY && near(pv(a, "stz time"), 6) &&
            pv(a, "recover") == 1 && near(pv(a, "recover gain"), -27.9),
        "the template: four bands, their widths and splits, stereoize I at "
        "6 ms, recover at -27.9 dB");
    DAW_TEST_ASSERT(pv(b, "bands") == 3 && near(pv(b, "width 2"), -30.8) &&
                        near(pv(b, "width 3"), 53.3) &&
                        near(pv(b, "split 2"), 740.8),
                    "band 2 off: three bands -- 1, 2 and 4's widths, the "
                    "first two splits");
    DAW_TEST_ASSERT(
        report &&
            strstr(report,
                   "Ozone 11 Imager: our Stereo Width (4 bands, stereoize I "
                   "our delay, recover sides)") &&
            strstr(report, "Ozone 11 Imager: its Stereo Imager's Band 3 Solo: "
                           "a placeholder"),
        "reported: ours, the soloed one's placeholder");
  }
  daw_project_free(p);
  free(report);
  free(f);
}

/* Ozone 11's wrapper: the VST3 wrapping the VST2 "ZOAZ", its component's
 * record 3 the chunk -- the template's chain (Equalizer, Dynamics,
 * Maximizer, Post Equalizer, Vintage Compressor) and a Clarity at 0;
 * the EQs, the Dynamics and the Vintage Compressor mid / side: the mid a bell
 * and the high shelf (shape 2), the side a high pass at Q 1.185 (6: the second
 * order), a low pass at Q 5 (5: the fourth) and a first-order shelf (12); the
 * Post EQ's mid a brickwall (7, not ours); the Dynamics mid / side, its side
 * bypassed; with bypass the Maximizer bypassed */
static void ozone_wrapper(BUF *w, int bypass) {
  static const char *const CHAIN[] = {"Equalizer",          "Dynamics",
                                      "Maximizer",          "Post Equalizer",
                                      "Vintage Compressor", "Clarity"};
  unsigned char raw[256];
  size_t rn = 0;
  raw[rn++] = 0;
  for (size_t k = 0; k < sizeof CHAIN / sizeof *CHAIN; k++) {
    const size_t len = strlen(CHAIN[k]);
    raw[rn++] = (unsigned char)len;
    for (int z = 0; z < 3; z++) {
      raw[rn++] = 0;
    }
    memcpy(raw + rn, CHAIN[k], len);
    rn += len;
    raw[rn++] = 0;
  }
  char b64[400];
  ctui_util_base64_encode(raw, rn - 1, b64, sizeof b64);
#define BAND(pre, n, on, shape, hz, g, q)                                      \
  "\"" pre "Band " #n " Enable\": {\"Type\": \"Bool\", \"Value\": " on "}, "   \
  "\"" pre "Band " #n " Shape\": {\"Type\": \"UInt\", \"Value\": " #shape      \
  "}, \"" pre "Band " #n " Frequency\": {\"Type\": \"Float\", \"Value\": " hz  \
  "}, \"" pre "Band " #n " Gain\": {\"Type\": \"Float\", \"Value\": " g        \
  "}, \"" pre "Band " #n " Q\": {\"Type\": \"Float\", \"Value\": " q "}"
  static char json[8192];
  int jn = 0;
#define ADD(...)                                                               \
  (jn += snprintf(json + jn, sizeof json - (size_t)jn, __VA_ARGS__))
#define KEY(name, type, value)                                                 \
  ADD("\"%s\": {\"Type\": \"%s\", \"Value\": %s}, ", name, type, value)
  ADD("{\"DSP State\": {\"Type\": \"Dictionary\", \"Value\": {\"DSP "
      "Elements\": {\"Type\": \"Dictionary\", \"Value\": {");
  ADD("\"ElementChain\": {\"Type\": \"Dictionary\", \"Value\": {\"Extra "
      "Bytes\": {\"Type\": \"Base64\", \"Value\": \"%s\"}}}, ",
      b64);
  ADD("\"Equalizer\": {\"Type\": \"Dictionary\", \"Value\": {");
  KEY("Processing Mode", "UInt", "1");
  KEY("Gain Scaling Amount", "Float", "100");
  ADD(BAND("", 1, "true", 0, "2023.8", "-1.8", "2.918") ", ");
  ADD(BAND("", 8, "true", 2, "9495", "0.649", "0.2") ", ");
  ADD(BAND("Aux: ", 2, "true", 5, "16000", "0", "5") ", ");
  ADD(BAND("Aux: ", 1, "true", 6, "59.7", "-3.6", "1.185") ", ");
  ADD(BAND("Aux: ", 5, "true", 12, "9047.1", "1.641", "0.707") "}}, ");
  ADD("\"Post Equalizer\": {\"Type\": \"Dictionary\", \"Value\": {");
  KEY("Processing Mode", "UInt", "0");
  ADD(BAND("", 2, "true", 7, "8000", "0", "0.7") "}}, ");
  /* the Dynamics mid / side, its side bypassed: band 1 at the template's
   * -7 dB, 1.35:1, its knee 20 (taken as 10), its Lim Ratio 50 (30 ours);
   * the fourth band bypassed; RMS */
  ADD("\"Dynamics\": {\"Type\": \"Dictionary\", \"Value\": {");
  KEY("Processing Mode", "UInt", "1");
  KEY("Bypass Aux", "Bool", "true");
  KEY("Num Bands", "UInt", "4");
  KEY("Mode", "UInt", "2");
  KEY("Detection Method", "UInt", "1");
  KEY("Crossover Cutoff 1", "Float", "199.74");
  KEY("Crossover Cutoff 2", "Float", "1973.9");
  KEY("Crossover Cutoff 3", "Float", "9965");
  KEY("Band 1 Comp Threshold", "Float", "-7");
  KEY("Band 1 Comp Ratio", "Float", "1.35");
  KEY("Band 1 Comp Soft Knee", "Float", "20");
  KEY("Band 1 Comp Attack", "Float", "55.2");
  KEY("Band 1 Lim Ratio", "Float", "50");
  KEY("Band 3 Bypass", "Bool", "true");
  KEY("Global Gain", "Float", "-1.5");
  ADD("\"Bypass\": {\"Type\": \"Bool\", \"Value\": false}}}, ");
  /* the Maximizer: the corpus' setup but its Character (approximated) */
  ADD("\"Maximizer\": {\"Type\": \"Dictionary\", \"Value\": {");
  KEY("Mode", "UInt", "3");
  KEY("Gain", "Float", "2.9698");
  KEY("Margin", "Float", "-0.1");
  KEY("Character", "Float", "1.2");
  ADD("\"Bypass\": {\"Type\": \"Bool\", \"Value\": %s}}}, ",
      bypass ? "true" : "false");
  /* the Vintage Compressor mid / side: the template's mid; a side in
   * smooth (approximated) at a release past Ozone's 150 ms */
  ADD("\"Vintage Compressor\": {\"Type\": \"Dictionary\", \"Value\": {");
  KEY("Processing Mode", "UInt", "1");
  KEY("Threshold", "Float", "-6.4776");
  KEY("Ratio", "Float", "1.9651");
  KEY("Attack", "Float", "24.237");
  KEY("Master Release", "Float", "80.097");
  KEY("Knee Mode", "UInt", "0");
  KEY("Sidechain Highpass Frequency", "Float", "61.816");
  KEY("Sidechain Bell Frequency", "Float", "3210.4");
  KEY("Sidechain Bell Gain", "Float", "4.8101");
  KEY("Sidechain Bell Q", "Float", "0.3");
  KEY("Sidechain High Shelf Frequency", "Float", "5948.4");
  KEY("Sidechain High Shelf Gain", "Float", "1.7722");
  KEY("Auto Gain Compensation", "Bool", "true");
  KEY("Aux: Threshold", "Float", "-12");
  KEY("Aux: Ratio", "Float", "1.5");
  KEY("Aux: Master Release", "Float", "400");
  KEY("Aux: Knee Mode", "UInt", "2");
  KEY("Aux: Auto Gain Compensation", "Bool", "false");
  KEY("Aux: Makeup Gain", "Float", "2");
  ADD("\"Bypass\": {\"Type\": \"Bool\", \"Value\": false}}}, ");
  ADD("\"Clarity\": {\"Type\": \"Dictionary\", \"Value\": {");
  ADD("\"Amount\": {\"Type\": \"Float\", \"Value\": 0}}}}}}}}");
#undef KEY
#undef ADD
#undef BAND
  size_t zn = 0;
  unsigned char *z =
      ctui_deflate_compress((const unsigned char *)json, (size_t)jn, &zn);
  BUF c = {0};
  put(&c, "\xde\x8a\x68\x00", 4);
  put_u(&c, 4, 4);
  put_u(&c, zn + 4, 4);
  put_u(&c, (uint64_t)jn, 4);
  put(&c, z, zn);
  free(z);
  BUF st = {0};
  static const unsigned char one[12] = {1};
  rec(&st, 1, one, sizeof one);
  rec(&st, 3, c.b, c.n);
  free(c.b);
  put_u(w, 10, 4);
  /* 16, no NUL; the second as Ozone 11's Equalizer alone ("UZAZ": its
   * state the same, the chain one module in the plugin's own) */
  rec(w, 52, bypass ? "ZTSVZAOUzone Pro" : "ZTSVOAOZzone Pro", 16);
  rec(w, 54, bypass ? "Ozone 11 Equalizer" : "Ozone 11", bypass ? 18 : 8);
  rec(w, 56, "iZotope", 7);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* a pad into insert FX (flattened onto it), two Ozone 11s in its slots:
 * the template's shape, the second's Maximizer bypassed (and the second
 * by the id of Ozone 11's Equalizer alone) */
static unsigned char *ozone_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.4.4960";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Pad");
  ev_wide(&e, 196, "C:\\pad.wav");
  ev(&e, 104, 1);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 0, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    ozone_wrapper(&w, k);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* an EQ Eight band's value */
static float eq_band(const DAW_DEVICE *eq, int b, const char *what) {
  char k[32];
  snprintf(k, sizeof k, "band%d %s", b, what);
  return pv(eq, k);
}

/* Ozone 11 made ours: a rack whose chain is its modules in order -- the
 * EQ a mid / side rack of two EQ Eights (the bell matched, the high
 * shelf twice its gain at its Q law, the side's cuts -- Butterworth,
 * their order by Q -- and first-order shelf at its centre), the Dynamics
 * a mid / side rack around our multiband (its knobs by Ozone's laws),
 * the Maximizer ours (its gain and ceiling; away from the setup measured,
 * reported), the Vintage Compressor a mid / side rack
 * of ours (its release held at Ozone's 150 ms), the Post EQ an EQ Eight
 * (stereo; its brickwall band left out), Clarity at 0 left out; a
 * bypassed module left out too */
static void test_ozone(void) {
  size_t n = 0;
  unsigned char *f = ozone_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "Pad") : NULL; /* FX flattened */
  DAW_DEVICE *a = fx && fx->chain.n_devices == 3 ? fx->chain.devices[1] : NULL,
             *b = a ? fx->chain.devices[2] : NULL;
  const DAW_CHAIN *ca = a && a->n_chains == 1 ? a->chains[0] : NULL,
                  *cb = b && b->n_chains == 1 ? b->chains[0] : NULL;
  DAW_TEST_ASSERT(a && !strcmp(a->type->id, DAW_EFFECT_RACK) && ca &&
                      ca->n_devices == 5 && cb && cb->n_devices == 4,
                  "two racks: five devices, four with the Maximizer bypassed");
  if (ca && ca->n_devices == 5) {
    const DAW_DEVICE *ms = ca->devices[0];
    const DAW_DEVICE *mid = ms->n_chains == 2 && ms->chains[0]->n_devices == 1
                                ? ms->chains[0]->devices[0]
                                : NULL,
                     *side = mid ? ms->chains[1]->devices[0] : NULL;
    DAW_TEST_ASSERT(ms->split == DAW_RACK_MID_SIDE && mid && side &&
                        !strcmp(mid->type->id, "daw.eq8"),
                    "the EQ: a mid / side rack of two Parametric EQs");
    if (mid && side) {
      const double q2 = sqrt(0.04242 + 0.03813 * 0.2);
      DAW_TEST_ASSERT(
          eq_band(mid, 1, "on") == 1 &&
              eq_band(mid, 1, "shape") == UDSP_EQ_BELL_MATCHED &&
              near(eq_band(mid, 1, "gain"), -1.8) &&
              near(eq_band(mid, 1, "q"), 2.918) &&
              eq_band(mid, 8, "shape") == UDSP_EQ_HIGH_SHELF_MATCHED &&
              near(eq_band(mid, 8, "gain"), 1.298) &&
              fabs(eq_band(mid, 8, "q") - q2) < 2e-3 &&
              eq_band(mid, 2, "on") == 0,
          "its mid: the bell matched, the high shelf at twice its gain, Q "
          "%.4f by its law",
          (double)eq_band(mid, 8, "q"));
      DAW_TEST_ASSERT(eq_band(side, 2, "shape") == UDSP_EQ_HIGH_CUT_12 &&
                          near(eq_band(side, 2, "q"), 0.5412) &&
                          eq_band(side, 3, "on") == 1 &&
                          eq_band(side, 3, "shape") == UDSP_EQ_HIGH_CUT_12 &&
                          near(eq_band(side, 3, "q"), 1.3066) &&
                          near(eq_band(side, 3, "freq"), 16000),
                      "a low pass at Q 5: the fourth order, its second "
                      "section in a free band");
      DAW_TEST_ASSERT(eq_band(side, 1, "shape") == UDSP_EQ_LOW_CUT_12 &&
                          near(eq_band(side, 1, "q"), 0.7071) &&
                          near(eq_band(side, 1, "freq"), 59.7) &&
                          eq_band(side, 5, "shape") == UDSP_EQ_HIGH_SHELF_6 &&
                          near(eq_band(side, 5, "gain"), 1.641) &&
                          fabs(eq_band(side, 5, "freq") -
                               9047.1 * (0.8544 + 0.641 * (0.8844 - 0.8544))) <
                              1,
                      "its side: the cut at Q 1.185 a 12 dB Butterworth, the "
                      "first-order shelf centred at %.0f Hz",
                      (double)eq_band(side, 5, "freq"));
    }
    const DAW_DEVICE *dyn = ca->devices[1];
    const DAW_DEVICE *dm = dyn->n_chains == 2 &&
                                   dyn->chains[0]->n_devices == 1 &&
                                   dyn->chains[1]->n_devices == 0
                               ? dyn->chains[0]->devices[0]
                               : NULL;
    DAW_TEST_ASSERT(dyn->split == DAW_RACK_MID_SIDE && dm &&
                        !strcmp(dm->type->id, "daw.mbdynamics"),
                    "the Dynamics: a mid / side rack, our multiband on the "
                    "mid, the side (bypassed) empty");
    if (dm) {
      DAW_TEST_ASSERT(
          pv(dm, "bands") == 4 && near(pv(dm, "split 1"), 199.74) &&
              near(pv(dm, "split 3"), 9965) &&
              near(pv(dm, "band1 threshold"), -7) &&
              near(pv(dm, "band1 ratio"), 1.35) &&
              near(pv(dm, "band1 knee"), 14.8) &&
              near(pv(dm, "band1 attack"), 55.2) &&
              pv(dm, "band1 lim on") == 1 &&
              near(pv(dm, "band1 lim ratio"), 30) && pv(dm, "band4 mix") == 0 &&
              pv(dm, "band3 mix") == 100 && pv(dm, "detector") == 1 &&
              near(pv(dm, "output"), -1.5),
          "its knobs: the splits, band 1's (knee 20 as 10, x 1.48; the lim "
          "ratio at 30), the fourth bypassed, RMS, the output");
    }
    const DAW_DEVICE *mx = ca->devices[2];
    DAW_TEST_ASSERT(!strcmp(mx->type->id, "daw.maximizer") &&
                        near(pv(mx, "gain"), 2.9698) &&
                        near(pv(mx, "ceiling"), -0.1) &&
                        !strcmp(ca->devices[3]->type->id, "daw.eq8") &&
                        eq_band(ca->devices[3], 2, "on") == 0,
                    "the Maximizer ours (its gain, its margin the ceiling), "
                    "the Post EQ ours (its brickwall left out)");
    const DAW_DEVICE *vr = ca->devices[4];
    const DAW_DEVICE *vm = vr->n_chains == 2 && vr->chains[0]->n_devices == 1 &&
                                   vr->chains[1]->n_devices == 1
                               ? vr->chains[0]->devices[0]
                               : NULL,
                     *vs = vm ? vr->chains[1]->devices[0] : NULL;
    DAW_TEST_ASSERT(vr->split == DAW_RACK_MID_SIDE && vm && vs &&
                        !strcmp(vm->type->id, "daw.vintagecomp") &&
                        !strcmp(vs->type->id, "daw.vintagecomp"),
                    "the Vintage Compressor: a mid / side rack of two of ours");
    if (vm && vs) {
      DAW_TEST_ASSERT(
          near(pv(vm, "threshold"), -6.4776) && near(pv(vm, "ratio"), 1.9651) &&
              near(pv(vm, "attack"), 24.237) &&
              near(pv(vm, "release"), 80.097) && pv(vm, "mode") == VC_SHARP &&
              near(pv(vm, "sc high pass"), 61.816) &&
              near(pv(vm, "sc bell freq"), 3210.4) &&
              near(pv(vm, "sc bell gain"), 4.8101) &&
              near(pv(vm, "sc bell q"), 0.3) &&
              near(pv(vm, "sc shelf freq"), 5948.4) &&
              near(pv(vm, "sc shelf gain"), 1.7722) &&
              pv(vm, "auto gain") == 1 && pv(vm, "output") == 0,
          "its mid: the template's knobs");
      DAW_TEST_ASSERT(near(pv(vs, "threshold"), -12) &&
                          near(pv(vs, "release"), 150) &&
                          pv(vs, "mode") == VC_SMOOTH &&
                          pv(vs, "auto gain") == 0 && near(pv(vs, "output"), 2),
                      "its side: the release held at 150 ms, smooth, the "
                      "makeup the output");
    }
  }
  DAW_TEST_ASSERT(
      report &&
          strstr(report, "Ozone 11: our rack (ours: Equalizer, Dynamics, "
                         "Maximizer, Post Equalizer, Vintage Compressor; left "
                         "out (off or neutral): Clarity)") &&
          strstr(report, "its Maximizer approximated") &&
          strstr(report, "its Vintage Compressor approximated (1 of its") &&
          strstr(report, "1 of a shape not ours left out"),
      "reported: ours, what's left out, the Maximizer's Character, smooth, "
      "the band");
  daw_project_free(p);
  free(report);
  free(f);
}

/* Ozone Imager 1's wrapper: the VST3 wrapping the VST2 "ZOIM" (as the
 * corpus has it), the chunk under its own magic, the Stereo Imager's
 * members flat in ElementChain, prefixed */
static void imager1_wrapper(BUF *w, double width, int stz, double ms,
                            int bypass) {
  char json[1024];
  const int jn = snprintf(
      json, sizeof json,
      "{\"DSP State\": {\"Type\": \"Dictionary\", \"Value\": {\"DSP "
      "Elements\": {\"Type\": \"Dictionary\", \"Value\": {\"ElementChain\": "
      "{\"Type\": \"Dictionary\", \"Value\": {\"Stereo ImagerBand 1 Width "
      "Percent\": {\"Type\": \"Float\", \"Value\": %g}, \"Stereo "
      "ImagerEnable Stereoizer\": {\"Type\": \"Bool\", \"Value\": %s}, "
      "\"Stereo ImagerNum Bands\": {\"Type\": \"UInt\", \"Value\": 1}, "
      "\"Stereo ImagerBypass\": {\"Type\": \"Bool\", \"Value\": %s}, "
      "\"Stereo ImagerStereoizer Delay\": {\"Type\": \"Float\", \"Value\": "
      "%g}}}}}}}}",
      width, stz ? "true" : "false", bypass ? "true" : "false", ms);
  size_t zn = 0;
  unsigned char *z =
      ctui_deflate_compress((const unsigned char *)json, (size_t)jn, &zn);
  BUF c = {0};
  put(&c, "\x52\xc1\x32\x00", 4);
  put_u(&c, 1, 4);
  put_u(&c, zn, 4);
  put_u(&c, (uint64_t)jn, 4);
  put(&c, z, zn);
  free(z);
  BUF st = {0};
  static const unsigned char one[12] = {1};
  rec(&st, 1, one, sizeof one);
  rec(&st, 3, c.b, c.n);
  free(c.b);
  put_u(w, 10, 4);
  static const char cid[] = "ZTSVIOOMzone Ima"; /* 16, no NUL */
  rec(w, 52, cid, 16);
  rec(w, 54, "Ozone Imager", 12);
  rec(w, 56, "iZotope, Inc.", 13);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* a pad into insert FX (flattened onto it), two Ozone Imager 1s in its
 * slots: at 27.36 % with its stereoizer at 5.66 ms, the second's module
 * bypassed */
static unsigned char *imager1_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "21.2.3.4004";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Pad");
  ev_wide(&e, 196, "C:\\pad.wav");
  ev(&e, 104, 1);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 0, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    imager1_wrapper(&w, 27.36, 1, 5.66, k);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* Ozone Imager 1 made ours as Imager 2 is, its one stereoizer Imager 2's
 * I (our delay); its module bypassed kept a placeholder, reported */
static void test_imager1(void) {
  size_t n = 0;
  unsigned char *f = imager1_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "Pad") : NULL; /* FX flattened */
  const DAW_DEVICE *a =
      fx && fx->chain.n_devices == 3 ? fx->chain.devices[1] : NULL;
  DAW_TEST_ASSERT(a && !strcmp(a->type->id, "daw.utility") &&
                      near(pv(a, "width"), 127.36) &&
                      pv(a, "stereoize") == UT_STZ_DELAY &&
                      near(pv(a, "stz time"), 5.66) &&
                      !strcmp(fx->chain.devices[2]->type->id, "daw.missing"),
                  "Imager 1: our Gain Tool at 127.36 %%, stereoize I at "
                  "5.66 ms; the bypassed one a placeholder");
  DAW_TEST_ASSERT(report &&
                      strstr(report, "Ozone Imager: our Gain Tool (its width, "
                                     "stereoize I our delay)") &&
                      strstr(report, "Ozone Imager: its Stereo Imager's "
                                     "Bypass: a placeholder"),
                  "reported as Imager 1's");
  daw_project_free(p);
  free(report);
  free(f);
}

/* an older file: text as bytes, the tempo in two events, 32-byte items */
/* the project info: 194 title, 207 author, 206 genre, 197 URL, as UTF-16
 * (FL 11 on); the comment from 198's RTF (the font table, \* and control
 * words left, \par a line, \'hh Windows-1252, \u its code point and the
 * stand-in skipped) over 195's plain one, which keeps its lines (CR) when
 * it's all there is */
/* an FL 20 project with its info: 1 a comment as RTF, 2 an empty RTF one,
 * besides a plain one (but at 1) */
static unsigned char *info_flp(int rtf, size_t *n) {
  BUF e = {0};
  static const char ver[] = "20.8.4";
  ev_data(&e, 199, ver, sizeof ver);
  ev_wide(&e, 194, "Night Bus");
  ev_wide(&e, 207, "neuro.SYS");
  ev_wide(&e, 206, " Future Bass ");
  ev_wide(&e, 197, "https://example.org");
  if (rtf != 1) {
    ev_wide(&e, 195, "plain\rtwo\r\nthree");
  }
  static const char doc[] =
      "{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl{\\f0\\fswiss Arial;}}"
      "{\\*\\generator Riched20;}\r\n\\viewkind4\\uc1\\pard\\f0\\fs16 "
      "Caf\\'e9 \\{x\\}\\par\r\n2\\'80 \\u8364?!\\par\r\n}\r\n";
  static const char empty[] =
      "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0\\fswiss Arial;}}\r\n"
      "\\viewkind4\\uc1\\pard\\f0\\fs16\\par\r\n}\r\n";
  if (rtf) {
    ev_data(&e, 198, rtf == 2 ? empty : doc,
            rtf == 2 ? sizeof empty : sizeof doc);
  }
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static unsigned char *info_song(size_t *n) { return info_flp(1, n); }

static void test_info(void) {
  for (int rtf = 0; rtf < 3; rtf++) {
    size_t n;
    unsigned char *f = info_flp(rtf, &n);
    char err[256], *report = NULL;
    DAW_PROJECT *p = daw_flp_parse(f, n, RATE, NULL, &report, err, sizeof err);
    const char *const *in = p ? (const char *const *)p->info : NULL;
    if (rtf == 0) {
      DAW_TEST_ASSERT(in && !strcmp(in[DAW_INFO_TITLE], "Night Bus") &&
                          !strcmp(in[DAW_INFO_ARTIST], "neuro.SYS") &&
                          !strcmp(in[DAW_INFO_GENRE], "Future Bass") &&
                          !strcmp(in[DAW_INFO_URL], "https://example.org") &&
                          !in[DAW_INFO_ALBUM],
                      "title, author as the artist, genre (trimmed), URL");
      DAW_TEST_ASSERT(in && !strcmp(in[DAW_INFO_COMMENT], "plain\ntwo\nthree"),
                      "a plain comment's lines: CR and CR LF each one (%s)",
                      in && in[DAW_INFO_COMMENT] ? in[DAW_INFO_COMMENT] : "");
    } else if (rtf == 1) {
      DAW_TEST_ASSERT(
          in && in[DAW_INFO_COMMENT] &&
              !strcmp(in[DAW_INFO_COMMENT],
                      "Caf\xc3\xa9 {x}\n2\xe2\x82\xac \xe2\x82\xac!"),
          "the RTF comment as text (%s)",
          in && in[DAW_INFO_COMMENT] ? in[DAW_INFO_COMMENT] : "");
    } else {
      DAW_TEST_ASSERT(in && !strcmp(in[DAW_INFO_COMMENT], "plain\ntwo\nthree"),
                      "an empty RTF comment: the plain one stays");
    }
    daw_project_free(p);
    free(report);
    free(f);
  }
}

static void test_older(void) {
  BUF e = {0};
  static const char ver[] = "10.0.9";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 66, 128);
  ev(&e, 93, 500);
  ev(&e, 64, 0);
  ev(&e, 21, 2);
  static const char osc[] = "3x Osc", name[] = "Caf\xc3\xa9 \xe9";
  ev_data(&e, 201, osc, sizeof osc);
  ev_data(&e, 203, name, sizeof name);
  BUF ns = {0};
  note(&ns, 0, 0, 0, 96, 60, 120, 100);
  ev(&e, 65, 1);
  ev_data(&e, 224, ns.b, ns.n);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 32, 96, 20481, 96, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  size_t n;
  unsigned char *f = flp_of(&e, &n);
  char err[256], *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, NULL, &report, err, sizeof err);
  DAW_TEST_ASSERT(p && daw_tempo_bpm_milli(p->tempo.segs[0].rate, RATE) ==
                           128500,
                  "the tempo from its coarse and fine events");
  DAW_TEST_ASSERT(p && p->n_tracks == 1 &&
                      !strcmp(p->tracks[0]->name, "Caf\xc3\xa9 \xc3\xa9"),
                  "text as bytes: UTF-8 kept, Latin-1 made UTF-8 (%s)",
                  p && p->n_tracks ? p->tracks[0]->name : "");
  DAW_TEST_ASSERT(p && p->tracks[0]->n_clips == 1 &&
                      p->tracks[0]->clips[0]->start == 960,
                  "32-byte playlist items");
  DAW_TEST_ASSERT(report && strstr(report, "FL 10: an older project"),
                  "an older FL reported");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  free(ns.b);
  free(it.b);
}

static void test_odd(void) {
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      daw_flp_parse("RIFF....", 8, RATE, NULL, &report, err, sizeof err);
  DAW_TEST_ASSERT(!p && strstr(err, "not an FL Studio project"),
                  "not one: refused (%s)", err);
  BUF e = {0};
  ev(&e, 156, 0);
  size_t n;
  unsigned char *f = flp_of(&e, &n);
  p = daw_flp_parse(f, n, RATE, NULL, &report, err, sizeof err);
  DAW_TEST_ASSERT(
      p && daw_tempo_bpm_milli(p->tempo.segs[0].rate, RATE) == 140000 &&
          strstr(report, "no tempo in it"),
      "no tempo: FL's 140, reported");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  /* every truncation of a whole file: read as far as it goes */
  f = song(80, &n);
  int ok = 1;
  for (size_t k = 0; k <= n; k++) {
    unsigned char *c = malloc(k ? k : 1);
    memcpy(c, f, k);
    report = NULL;
    p = daw_flp_parse(c, k, RATE, &FAKE, &report, err, sizeof err);
    ok &= p ? report != NULL : report == NULL;
    daw_project_free(p);
    free(report);
    free(c);
  }
  DAW_TEST_ASSERT(ok,
                  "every truncation of a %zu-byte file read without a "
                  "fault",
                  n);
  free(f);
}

/* --- a zipped package, imported ----------------------------------------- */

static char *file_bytes(const char *path, size_t *n) {
  *n = 0;
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *b = len < 0 ? NULL : malloc((size_t)len + 1);
  if (b) {
    *n = fread(b, 1, (size_t)len, f);
  }
  fclose(f);
  return b;
}

static void test_import(void) {
  char wav[512], zip[512], loose[512], work[512], cache[512], err[256],
      *report = NULL;
  snprintf(wav, sizeof wav, "%s/kick.wav", dir);
  fx_wav(wav, 44100, 4410, 60, 0.5, -1);
  size_t wlen, flen;
  char *w = file_bytes(wav, &wlen);
  unsigned char *f = song(88, &flen);
  MEMBER m[] = {
      {"song.flp", f, flen, 1},
      {"kick.wav", (const unsigned char *)w, wlen, 0},
      {"loop.wav", (const unsigned char *)w, wlen, 0},
  };
  snprintf(zip, sizeof zip, "%s/song.zip", dir);
  zip_write(zip, m, 3, 0, "");
  snprintf(loose, sizeof loose, "%s/other.zip", dir);
  zip_write(loose, m + 1, 1, 0, "");
  DAW_TEST_ASSERT(daw_flp_is(zip) && !daw_flp_is(loose) && !daw_flp_is(wav),
                  "a zip with an .flp in it is one, a zip without isn't");
  snprintf(work, sizeof work, "%s/work", dir);
  snprintf(cache, sizeof cache, "%s/cache", dir);
  DAW_PROJECT *p =
      daw_flp_import(zip, RATE, work, cache, 0, 0, &report, err, sizeof err);
  DAW_TEST_ASSERT(p, "a zipped package imported (%s)", p ? "" : err);
  if (p) {
    DAW_TRACK *kick = track_named(p, "Kick"), *loop = track_named(p, "Loop");
    DAW_TEST_ASSERT(kick && kick->chain.n_devices == 2 && p->n_keymaps == 1 &&
                        p->keymaps[0]->regions[0].sample &&
                        p->keymaps[0]->regions[0].root == 48,
                    "the sampler's sample found in the zip by its name");
    DAW_TEST_ASSERT(loop && loop->n_clips == 1 && loop->clips[0]->sample &&
                        loop->clips[0]->sample->rate == RATE,
                    "the audio clip's converted to the project's rate");
    const DAW_PLUGIN *bp = NULL;
    DAW_TRACK *bass = track_named(p, "Bass");
    bp = bass && bass->chain.n_devices ? bass->chain.devices[0]->data : NULL;
    size_t sn;
    char *st = bp && bp->state ? file_bytes(bp->state, &sn) : NULL;
    char cid[33];
    void *blob = NULL;
    size_t blen;
    DAW_TEST_ASSERT(st && daw_vstpreset_read(st, sn, cid, &blob, &blen),
                    "the VST3's state written as a .vstpreset");
    free(blob);
    free(st);
    char proj[600], warn[512] = "";
    snprintf(proj, sizeof proj, "%s/proj", dir);
    DAW_TEST_ASSERT(daw_project_save(p, proj, err, sizeof err),
                    "saved as a project folder");
    DAW_PROJECT *q =
        daw_project_load(proj, 0, err, sizeof err, warn, sizeof warn);
    DAW_TRACK *qb = q ? track_named(q, "Bass") : NULL;
    const DAW_PLUGIN *ql =
        qb && qb->chain.n_devices ? qb->chain.devices[0]->data : NULL;
    DAW_TRACK *qd = q ? track_named(q, "DRUMS") : NULL;
    const DAW_DEVICE *qr =
        qd && qd->chain.n_devices ? qd->chain.devices[0] : NULL;
    const DAW_DEVICE *qk =
        qr && daw_rack_inner_n(qr) && daw_rack_inner(qr, 0)->n_devices
            ? daw_rack_inner(qr, 0)->devices[0]
            : NULL;
    DAW_TEST_ASSERT(qk && qb && qk->input[1].track == qb->id,
                    "loaded back: a placeholder's sidechain kept");
    DAW_TEST_ASSERT(qd && qb && qd->color == (0x804020u | DAW_COLOR_SET) &&
                        !qb->color,
                    "loaded back: the colours");
    DAW_TEST_ASSERT(q && q->n_tracks == 6 && ql && ql->state &&
                        strstr(ql->state, ".vstpreset") &&
                        track_named(q, "Kick")->n_clips == 2 &&
                        track_named(q, "Kick")->clips[1]->muted,
                    "loaded back: tracks, clips, the plugin and its state");
    daw_project_free(q);
  }
  daw_project_free(p);
  free(report);
  /* a loose .flp: its samples beside it */
  unlink(wav);
  char flp[512];
  snprintf(flp, sizeof flp, "%s/song.flp", dir);
  FILE *o = fopen(flp, "wb");
  if (o) {
    fwrite(f, 1, flen, o);
    fclose(o);
  }
  snprintf(wav, sizeof wav, "%s/loop.wav", dir);
  fx_wav(wav, 48000, 4800, 60, 0.5, -1);
  snprintf(work, sizeof work, "%s/work2", dir);
  p = daw_flp_import(flp, RATE, work, cache, 0, 0, &report, err, sizeof err);
  DAW_TRACK *loop = p ? track_named(p, "Loop") : NULL;
  DAW_TEST_ASSERT(loop && loop->n_clips == 1 && report &&
                      strstr(report, "a sample missing: kick.wav (not beside "
                                     "the .flp, nor at its path)"),
                  "a loose .flp: a sample beside it found, one not reported");
  daw_project_free(p);
  free(report);
  /* FL's path re-rooted below the .flp's folders: C:\Users\x\Packs\
   * kick.wav as DIR/Users/x/Packs/kick.wav, then as DIR/Packs/kick.wav
   * (its leading folders dropped) -- never by its bare name alone */
  static const char *const AT[] = {"Users/x/Packs", "Packs"};
  for (int i = 0; i < 2; i++) {
    char sub[600], kick[700];
    snprintf(sub, sizeof sub, "%s/%s", dir, AT[i]);
    daw_file_mkdirs(sub);
    snprintf(kick, sizeof kick, "%s/kick.wav", sub);
    fx_wav(kick, 48000, 4800, 60, 0.5, -1);
    snprintf(work, sizeof work, "%s/work%d", dir, 3 + i);
    p = daw_flp_import(flp, RATE, work, cache, 0, 0, &report, err, sizeof err);
    DAW_TEST_ASSERT(
        p && p->n_keymaps == 1 && p->keymaps[0]->regions[0].sample &&
            !(report && strstr(report, "kick.wav")),
        "a loose .flp's sample found at its FL path, under %s", AT[i]);
    daw_project_free(p);
    free(report);
    unlink(kick);
  }
  free(w);
  free(f);
}

/* the fuzzer's seeds (tools/fuzz/seeds/flp/): FLP_SEEDS=DIR writes them */
static unsigned char *vocodex_song(size_t *n);

static unsigned char *patcher_song(size_t *n);
static unsigned char *live_song(size_t *n);
static unsigned char *serumfx_song(size_t *n);

static void seeds(const char *to) {
  static const size_t sizes[] = {60, 80, 88};
  for (int i = 0; i < 3; i++) {
    size_t n;
    unsigned char *f = song(sizes[i], &n);
    char path[600];
    snprintf(path, sizeof path, "%s/song-%zu.flp", to, sizes[i]);
    FILE *o = fopen(path, "wb");
    if (o) {
      fwrite(f, 1, n, o);
      fclose(o);
    }
    free(f);
  }
  size_t n;
  unsigned char *(*const extra[])(size_t *) = {
      auto_song,    fx_song,      mda_song,      lfotool_song, imager_song,
      imager1_song, vocodex_song, imager11_song, ozone_song,   patcher_song,
      live_song,    serumfx_song, ott_song,      info_song};
  static const char *const names[] = {
      "automation", "effects", "vst2",     "lfotool", "imager",
      "imager1",    "vocodex", "imager11", "ozone11", "patcher",
      "live",       "serumfx", "ott",      "info"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    n = 0;
    unsigned char *f = extra[i](&n);
    char path[600];
    snprintf(path, sizeof path, "%s/%s.flp", to, names[i]);
    FILE *o = fopen(path, "wb");
    if (o) {
      fwrite(f, 1, n, o);
      fclose(o);
    }
    free(f);
  }
}

/* states kept through the import's files (flp_file.c): two snap-ins of
 * one kind in a Snap Heap, two placeholders, each its own file */
static void test_khs_files(void) {
  size_t hn = 0;
  uint8_t *heap = khs_state(
      "{\"model\": {\"$type\": \"micropass\", \"lanes\": [{\"snapins\": "
      "{\"snapins\": [{\"state\": {\"model\": {\"$type\": \"resonator\", "
      "\"mix\": \"0.5\"}}}, {\"state\": {\"model\": {\"$type\": "
      "\"resonator\", \"mix\": \"0.25\"}}}]}}]}}",
      &hn);
  BUF e = {0};
  static const char ver[] = "24.1.0";
  ev_data(&e, 199, ver, sizeof ver);
  khs_channel(&e, 0, "Snap Heap", "Kilohearts", heap, hn);
  size_t n;
  unsigned char *f = heap ? flp_of(&e, &n) : NULL;
  char flp[512], work[512], cache[512], err[256], *report = NULL;
  snprintf(flp, sizeof flp, "%s/heap.flp", dir);
  snprintf(work, sizeof work, "%s/work-heap", dir);
  snprintf(cache, sizeof cache, "%s/cache-heap", dir);
  FILE *o = f ? fopen(flp, "wb") : NULL;
  if (o) {
    fwrite(f, 1, n, o);
    fclose(o);
  }
  DAW_PROJECT *p =
      o ? daw_flp_import(flp, RATE, work, cache, 0, 0, &report, err, sizeof err)
        : NULL;
  const DAW_TRACK *t = p ? track_named(p, "Snap Heap") : NULL;
  const DAW_DEVICE *sh = t && t->chain.n_devices ? t->chain.devices[0] : NULL;
  const DAW_CHAIN *in = sh && sh->n_chains ? sh->chains[0] : NULL;
  const DAW_PLUGIN *a = in && in->n_devices == 2 ? in->devices[0]->data : NULL,
                   *b = a ? in->devices[1]->data : NULL;
  DAW_TEST_ASSERT(a && b && a->state && b->state &&
                      strstr(a->state, "Kilohearts Resonator.json") &&
                      strstr(b->state, "Kilohearts Resonator 2.json"),
                  "two snap-ins of one kind: a state file each (%s, %s)",
                  a && a->state ? a->state : "none",
                  b && b->state ? b->state : "none");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
  free(heap);
}

/* an empty wrapper (FL 20's 73 bytes: records 1 and 2 only, no plugin):
 * left out, reported, no nameless placeholder; one with a plugin in it
 * still a placeholder */
static void test_empty_wrapper(void) {
  BUF e = {0};
  static const char ver[] = "20.8.4";
  ev_data(&e, 199, ver, sizeof ver);
  for (int k = 0; k < 2; k++) {
    BUF w = {0};
    put_u(&w, 10, 4);
    static const unsigned char r1[20] = {0xff, 0xff, 0xff, 0xff, 0xff,
                                         0xff, 0xff, 0xff, 12};
    static const unsigned char r2[25] = {0};
    rec(&w, 1, r1, sizeof r1);
    rec(&w, 2, r2, sizeof r2);
    if (k) {
      rec(&w, 54, "Synth", 5);
    }
    ev(&e, 64, (uint32_t)k);
    ev(&e, 21, 2);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_wide(&e, 203, k ? "Named" : "Empty");
    ev_data(&e, 213, w.b, w.n);
    free(w.b);
  }
  size_t n;
  unsigned char *f = flp_of(&e, &n);
  char err[256], *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  const DAW_TRACK *t = p ? track_named(p, "Empty") : NULL;
  DAW_TEST_ASSERT(
      t && t->chain.n_devices == 0 && report &&
          strstr(report, "Empty: an empty plugin wrapper: left out"),
      "an empty wrapper: no device, reported");
  t = p ? track_named(p, "Named") : NULL;
  const DAW_PLUGIN *pl =
      t && t->chain.n_devices == 1 ? t->chain.devices[0]->data : NULL;
  DAW_TEST_ASSERT(pl && !strcmp(pl->name, "Synth"),
                  "a wrapper with a plugin in it: still its placeholder");
  daw_project_free(p);
  free(report);
  free(f);
  free(e.b);
}

/* --- consolidated parts played live (DAW_FLP_LIVE) ---------------------- */

/* a playlist item's muted bit (FL 25-26: under a consolidated render) */
#define MUTED 0x2000

/* an 88-byte playlist item on row (FL's 500 - row) */
static void item_on(BUF *o, uint32_t pos, uint16_t it, uint32_t len, int row,
                    uint16_t flags) {
  const size_t at = o->n;
  item(o, 88, pos, it, len, flags, 0xffffffffu, 0, 1);
  for (int k = 0; k < 4; k++) {
    o->b[at + 12 + (size_t)k] =
        (unsigned char)((uint32_t)(500 - row) >> (8 * k));
  }
}

/* WOBBLE's MIDI (Bass) consolidated: its render "WOBBLE (consolidated)_2"
 * over it (a fade in of 500 ms, at half its level; and a copy later,
 * nothing under it), on RENDER BUS (a Balance on); its pattern and Bass's
 * volume automation muted, Bass's insert's effects off; Lead's pattern
 * muted on the playlist track named WOBBLE; Pad's muted pattern of
 * another name, the main volume's muted automation -- all at once */
static unsigned char *live_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 140000);
  static const char *const PAT[] = {"WOBBLE", "Other", "Lead bit"};
  for (int k = 0; k < 3; k++) {
    BUF ns = {0};
    const int chan[] = {0, 2, 1};
    note(&ns, 0, 0, (uint16_t)chan[k], 96, 60, 120, 100);
    ev(&e, 65, (uint32_t)k + 1);
    ev_wide(&e, 193, PAT[k]);
    ev_data(&e, 224, ns.b, ns.n);
    free(ns.b);
  }
  static const char *const CH[] = {"Bass", "Lead", "Pad"};
  for (int c = 0; c < 3; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, CH[c]);
    ev_wide(&e, 196, "C:\\bass.wav");
    ev(&e, 104, c == 0); /* Bass into insert 1 */
  }
  ev(&e, 64, 3);
  ev(&e, 21, 4);
  ev_wide(&e, 203, "[C] WOBBLE");
  ev_wide(&e, 196, "C:\\Rendered\\WOBBLE (consolidated)_2.wav");
  ev(&e, 104, 2); /* into RENDER BUS */
  static const APT ramp[] = {{0, 0, 0, 0}, {4, 1, 0, 0}};
  auto_clip(&e, 4, ramp, 2);
  auto_clip(&e, 5, ramp, 2);
  remote(&e, 4, 0x00000000); /* Bass's volume */
  remote(&e, 5, 0x40000000); /* the main volume */
  ev(&e, 99, 0);
  BUF it = {0};
  item_on(&it, 0, 20481, 384, 1, MUTED);
  item_on(&it, 0, 20482, 384, 2, MUTED);
  item_on(&it, 0, 20483, 384, 5, MUTED);
  const size_t at = it.n;
  item(&it, 88, 0, 3, 384, 0, 0xffffffffu, 500, 0.5f); /* faded, half */
  for (int k = 0; k < 4; k++) {
    it.b[at + 12 + (size_t)k] = (unsigned char)((uint32_t)(500 - 4) >> (8 * k));
  }
  item_on(&it, 1536, 3, 384, 4, 0);
  item_on(&it, 0, 4, 384, 6, MUTED);
  item_on(&it, 0, 5, 384, 7, MUTED);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char tr[12] = {5};
  ev_data(&e, 238, tr, sizeof tr);
  ev_wide(&e, 239, "WOBBLE");
  static const int to_master[] = {0};
  static const char *const fx[FLP_TEST_SLOTS] = {"Fruity Grinder"};
  static const char *const bus[FLP_TEST_SLOTS] = {"Fruity Balance"};
  insert(&e, NULL, 0x0c, NULL, NULL, 0);
  insert(&e, "WOBBLE FX", 0x08, fx, to_master, 1); /* its effects off */
  insert(&e, "RENDER BUS", 0x0c, bus, to_master, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* the clip at index k of track name's: muted (1), playing (0), none (-1) */
static int clip_muted(const DAW_PROJECT *p, const char *name, size_t k) {
  const DAW_TRACK *t = track_named(p, name);
  return t && k < t->n_clips ? t->clips[k]->muted != 0 : -1;
}

static void test_live(void) {
  printf("-- consolidated parts played live\n");
  size_t n;
  unsigned char *f = live_song(&n);
  char err[256] = "", *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  const DAW_TRACK *was = p ? track_named(p, "Bass") : NULL;
  const int had_volume =
      was && daw_env_find(was, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  /* the slot after Bass's sampler */
  const int was_off =
      was && was->chain.n_devices == 2 && was->chain.devices[1]->bypass;
  DAW_TEST_ASSERT(p && clip_muted(p, "Bass", 0) == 1 &&
                      clip_muted(p, "[C] WOBBLE", 0) == 0 &&
                      clip_muted(p, "[C] WOBBLE", 1) == 0,
                  "as FL has it: the render plays, the MIDI's muted (%s)", err);
  daw_project_free(p);
  free(report);
  DAW_FLP_FILES live = FAKE;
  live.live = 1;
  p = daw_flp_parse(f, n, RATE, &live, &report, err, sizeof err);
  free(f);
  DAW_TEST_ASSERT(p && clip_muted(p, "Bass", 0) == 0 &&
                      clip_muted(p, "Lead", 0) == 0 &&
                      clip_muted(p, "Pad", 0) == 1,
                  "live: the MIDI under the render plays -- its pattern's, "
                  "the one on its playlist track; another stays muted");
  DAW_TEST_ASSERT(p && clip_muted(p, "[C] WOBBLE", 0) == 1 &&
                      clip_muted(p, "[C] WOBBLE", 1) == 0,
                  "the render muted, its copy with nothing under it playing");
  const DAW_TRACK *bass = p ? track_named(p, "Bass") : NULL;
  DAW_TEST_ASSERT(bass &&
                      daw_env_find(bass, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME) &&
                      !had_volume,
                  "Bass's volume automation woken (the main volume's not: "
                  "one clip in the report)");
  DAW_TEST_ASSERT(was_off && bass && bass->chain.n_devices == 3 &&
                      !bass->chain.devices[1]->bypass,
                  "its insert's effects, off in FL, on again (the render's "
                  "level after them)");
  DAW_TEST_ASSERT(report &&
                      strstr(report, "consolidated: 1 renders muted, the MIDI "
                                     "under them playing (2 items, 1 "
                                     "automation clips)") &&
                      strstr(report, "consolidated: 1 renders with no muted") &&
                      strstr(report, "1 inserts' effects on again, off in FL "
                                     "once their part was rendered (WOBBLE "
                                     "FX)"),
                  "reported (%s)", report ? report : "");
  /* the render's way after it, and its level, are its parts' too */
  const DAW_TRACK *up =
      bass && bass->parent >= 0 ? p->tracks[bass->parent] : NULL;
  DAW_TEST_ASSERT(up && !strcmp(up->name, "RENDER BUS") && report &&
                      strstr(report, "consolidated: 1 routes into a "
                                     "render's insert"),
                  "Bass's insert (its effects baked into the render) routed "
                  "into the render's, RENDER BUS (%s)",
                  up ? up->name : "none");
  const DAW_DEVICE *u = bass && bass->chain.n_devices
                            ? bass->chain.devices[bass->chain.n_devices - 1]
                            : NULL;
  const DAW_ENVELOPE *lv =
      u && !strcmp(u->type->id, "daw.utility")
          ? daw_env_find(bass, DAW_AUTO_DEVICE, u->id, UT_GAIN)
          : NULL;
  const DAW_PARAM_INFO *gi = &daw_utility_type.params[UT_GAIN];
  const int64_t fade = daw_tempo_map_tick(&p->tempo, RATE / 2);
  DAW_TEST_ASSERT(
      lv &&
          fabs(daw_env_at(lv, 0) -
               daw_param_to_norm(gi, DAW_UTILITY_FLOOR_DB)) < 1e-4 &&
          fabs(daw_env_at(lv, fade / 2) -
               daw_param_to_norm(gi, (float)(20 * log10(0.25)))) < 2e-3 &&
          fabs(daw_env_at(lv, fade + 10) -
               daw_param_to_norm(gi, (float)(20 * log10(0.5)))) < 1e-4,
      "the render's fade and level a Gain Tool's gain lane at the end of "
      "Bass's (where its audio meets the render's way): silent, half way "
      "-12 dB, then -6 dB");
  daw_project_free(p);
  free(report);
}

/* --- Xfer's SerumFX (notes/vst-replace.md "SerumFX made ours") */

#define SFX_LAYOUT 172736

static void sfx_param(unsigned char *d, int i, float v) {
  const size_t at =
      i < 228 ? 13408 + 4 * (size_t)i : 19168 + 4 * (size_t)(i - 228);
  memcpy(d + at, &v, 4);
}

/* a SerumFX wrapper: its layout's knobs (index, value pairs, -1 ending),
 * its rack's order Serum's default, the compressor's off byte when
 * comp_off; zlib of it, a second stream, the first's length -- FL's
 * record 53 around it */
static void serumfx_wrapper(BUF *w, const float *knobs, int comp_off) {
  unsigned char *d = calloc(1, SFX_LAYOUT);
  sfx_param(d, 0, 0.7f);
  for (int i = 0; knobs[i] >= 0; i += 2) {
    sfx_param(d, (int)knobs[i], knobs[i + 1]);
  }
  for (int k = 0; k < 10; k++) {
    const int32_t v = k;
    memcpy(d + 15324 + 4 * (size_t)k, &v, 4);
  }
  d[15050] = (unsigned char)comp_off;
  size_t zn = 0;
  unsigned char *z = ctui_deflate_compress(d, SFX_LAYOUT, &zn);
  free(d);
  BUF c = {0};
  put(&c, z, zn);
  put(&c, "\x78\x01\x03\x00\x00\x00\x00\x01", 8); /* a second, empty stream */
  put_u(&c, zn, 4);
  free(z);
  BUF st = {0};
  put_u(&st, (uint32_t)-9, 4);
  put_u(&st, 0x0d, 1);
  put_u(&st, (uint32_t)-2, 4);
  put_u(&st, c.n, 4);
  put_u(&st, 0, 8);
  put(&st, c.b, c.n);
  free(c.b);
  put_u(w, 10, 4);
  rec(w, 51, "YsfX", 4);
  rec(w, 54, "SerumFX", 7);
  rec(w, 56, "Xfer Records", 12);
  rec(w, 53, st.b, st.n);
  free(st.b);
}

/* a pad into insert FX (flattened), three SerumFXs in its slots: the
 * bass chain's first (Downsample, shelves, Flg +), its second (the
 * compressor off by its byte, Formant-I at the corpus' setting), and one
 * with its Reverb on */
static unsigned char *serumfx_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.4.4960";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  ev(&e, 64, 0);
  ev(&e, 21, 0);
  ev_wide(&e, 203, "Pad");
  ev_wide(&e, 196, "C:\\pad.wav");
  ev(&e, 104, 1);
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 0, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  static const float growl[] = {154, 1,         161, 1,         162, 1,
                                96,  0.135965f, 97,  0.671053f, 99,  0.533333f,
                                88,  0.197035f, 89,  0.885965f, 92,  0.618421f,
                                93,  0.320175f, 141, 0.052632f, 142, 0.494737f,
                                143, 0.552632f, 268, 0.5f,      289, 0.5f,
                                297, 0.5f,      -1};
  static const float formant[] = {
      0,   0.710526f, 159, 1,         162, 1,         141, 0.096491f,
      142, 0.905263f, 143, 0.587719f, 144, 0.144737f, 145, 0.144737f,
      146, 0.289474f, 268, 0.5f,      297, 0.5f,      -1};
  static const float reverb[] = {160, 1, 295, 0.5f, -1};
  const float *const knobs[3] = {growl, formant, reverb};
  for (int k = 0; k < 3; k++) {
    BUF w = {0};
    serumfx_wrapper(&w, knobs[k], k == 1);
    ev_wide(&e, 201, "Fruity Wrapper");
    ev_data(&e, 213, w.b, w.n);
    ev(&e, 98, (uint32_t)k);
    free(w.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static void test_serumfx(void) {
  printf("-- SerumFX\n");
  size_t n = 0;
  unsigned char *f = serumfx_song(&n);
  char err[256] = "", *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  free(f);
  const DAW_TRACK *pad = p ? track_named(p, "Pad") : NULL;
  DAW_DEVICE *const *dv =
      pad && pad->chain.n_devices == 4 ? pad->chain.devices : NULL;
  DAW_TEST_ASSERT(dv && !strcmp(dv[1]->type->id, "daw.multifx") &&
                      !strcmp(dv[2]->type->id, "daw.multifx") &&
                      !strcmp(dv[3]->type->id, "daw.missing"),
                  "two ours, the one with a Reverb a placeholder (%s)", err);
  if (!dv) {
    daw_project_free(p);
    free(report);
    return;
  }
  const DAW_DEVICE *a = dv[1], *b = dv[2];
  DAW_TEST_ASSERT(
      pv(a, "dist on") == 1 && pv(a, "hold") == 44 &&
          near(pv(a, "dist mix"), 13.5965) && pv(a, "eq on") == 1 &&
          fabsf(pv(a, "low freq") - 82.93f) < 0.05f &&
          near(pv(a, "low gain"), 5.6842) && near(pv(a, "low q"), 0.4) &&
          fabsf(pv(a, "high freq") - 9186.5f) < 1 &&
          near(pv(a, "high gain"), -8.6316) && pv(a, "filter on") == 1 &&
          pv(a, "filter type") == SFX_COMB &&
          fabsf(pv(a, "comb freq") - 486.36f) < 0.05f &&
          near(pv(a, "filter mix"), 5.2632) && near(pv(a, "output"), 0),
      "a bass chain's: hold 1 + 96 drive^2, the shelves' frequencies "
      "on their log, +-24 dB, Q 0.4; Flg + at 486 Hz, 5 %%; 70 %% unity");
  DAW_TEST_ASSERT(pv(b, "dist on") == 0 && pv(b, "eq on") == 0 &&
                      pv(b, "filter type") == SFX_BANK &&
                      pv(b, "formant1 freq") == 328.0f &&
                      pv(b, "formant5 q") == 18.1f &&
                      fabsf(pv(b, "output") - 0.3889f) < 1e-3f,
                  "the second: Formant-I as the five band-passes, its "
                  "master +0.39 dB (71 %%)");
  DAW_TEST_ASSERT(
      report &&
          strstr(report, "SerumFX (VST2): our Multi FX (Distortion's "
                         "Downsample, EQ, Flg +)") &&
          strstr(report, "SerumFX: its compressor switched off in its "
                         "state: off here too") &&
          strstr(report, "SerumFX: its Reverb not ours yet: a placeholder"),
      "reported: what's ours, the compressor off, the Reverb");
  daw_project_free(p);
  free(report);
}

/* --- FL's Patcher (notes/flp.md "Patcher") ------------------- */

/* text as a Patcher keeps it: UTF-16LE, its NUL after */
static void wide(BUF *o, const char *s) {
  for (const char *c = s; *c; c++) {
    put_u(o, (unsigned char)*c, 2);
  }
  put_u(o, 0, 2);
}

/* a port: events (1) or audio, its id, its kind (3 in, 2 out) */
static void port(BUF *o, uint32_t events, uint32_t id, uint32_t kind) {
  BUF r = {0};
  put_u(&r, events, 4);
  put_u(&r, 0, 4);
  put_u(&r, id, 8);
  put_u(&r, kind, 4);
  put_u(&r, 0, 8);
  rec(o, 5009, r.b, r.n);
  free(r.b);
}

/* a node: a Fruity Balance at vol (256 = 0 dB), its audio in id + 1, out
 * id + 2, an events port id + 3 too; internal "Control Surface" the
 * knobs' node, no audio */
static void pnode(BUF *st, uint32_t id, const char *internal, int32_t vol) {
  BUF c = {0}, h = {0}, t = {0}, v = {0};
  put_u(&h, 2, 4);
  put_u(&h, id, 4);
  for (int k = 0; k < 4; k++) {
    put_u(&h, 0, 8);
  }
  rec(&c, 5000, h.b, h.n);
  wide(&t, internal);
  rec(&c, 5004, t.b, t.n);
  rec(&c, 5010, t.b, t.n);
  put_u(&v, 0, 4);
  put_u(&v, (uint32_t)vol, 4);
  rec(&c, 5005, v.b, v.n);
  if (strcmp(internal, "Control Surface") != 0) {
    port(&c, 0, id + 1, 3);
    port(&c, 0, id + 2, 2);
  }
  port(&c, 1, id + 3, 2);
  rec(&c, 5001, "", 0);
  rec(st, 0, c.b, c.n);
  free(c.b);
  free(h.b);
  free(t.b);
  free(v.b);
}

/* a cable from port from into port to at gain g; 1000 FL's audio in, 1001
 * the output */
static void cable(BUF *st, uint32_t to, uint32_t from, float g) {
  BUF c = {0}, r = {0};
  put_u(&r, to, 8);
  put_u(&r, from, 8);
  put_f(&r, g);
  put_u(&r, 2, 4);
  put_u(&r, 0, 8);
  rec(&c, 1300, r.b, r.n);
  rec(&c, 1301, "", 0);
  rec(st, 0, c.b, c.n);
  free(c.b);
  free(r.b);
}

static void patcher_start(BUF *st) {
  put_u(st, 4, 4);
  BUF c = {0}, r = {0}, t = {0};
  for (uint32_t k = 0; k < 2; k++) {
    r.n = t.n = 0;
    put_u(&r, 1000 + k, 8);
    put_u(&r, 0, 4);
    put_u(&r, k ? 6 : 7, 4);
    put_u(&r, 2, 8);
    put_u(&r, 0, 4);
    rec(&c, 1400, r.b, r.n);
    wide(&t, k ? "Audio output" : "Audio input");
    rec(&c, 1402, t.b, t.n);
    rec(&c, 1401, "", 0);
  }
  rec(st, 0, c.b, c.n);
  free(c.b);
  free(r.b);
  free(t.b);
}

/* insert 1 "FX" fed by two sampler channels, its slots Patchers: a chain
 * with plugins off the way (a branch muted at its end, one going
 * nowhere) and the knobs' node; three chains side by side (one FL's audio
 * straight through); a plugin feeding two; a state not a Patcher's */
static unsigned char *patcher_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.5.5319";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) { /* two channels: the insert a group */
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Snare" : "Kick");
    ev_wide(&e, 196, "C:\\kick.wav");
    ev(&e, 104, 1);
  }
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  BUF st[4] = {{0}};
  patcher_start(&st[0]);
  pnode(&st[0], 1, "Control Surface", 0);
  pnode(&st[0], 10, "Fruity Balance", 128);
  pnode(&st[0], 20, "Fruity Balance", 64);
  pnode(&st[0], 30, "Fruity Balance", 32);
  pnode(&st[0], 40, "Fruity Balance", 16);
  cable(&st[0], 11, 1000, 1);
  cable(&st[0], 21, 12, 1);
  cable(&st[0], 1001, 22, 1);
  cable(&st[0], 31, 1000, 1);
  cable(&st[0], 1001, 32, 0);
  cable(&st[0], 41, 12, 1);
  cable(&st[0], 1001, 3, 1); /* the knobs' events: not audio */
  patcher_start(&st[1]);
  pnode(&st[1], 10, "Fruity Balance", 128);
  pnode(&st[1], 20, "Fruity Balance", 64);
  cable(&st[1], 11, 1000, 1);
  cable(&st[1], 1001, 12, 1);
  cable(&st[1], 21, 1000, 1);
  cable(&st[1], 1001, 22, 0.5f);
  cable(&st[1], 1001, 1000, 0.25f);
  patcher_start(&st[2]);
  pnode(&st[2], 10, "Fruity Balance", 128);
  pnode(&st[2], 20, "Fruity Balance", 64);
  pnode(&st[2], 30, "Fruity Balance", 32);
  cable(&st[2], 11, 1000, 1);
  cable(&st[2], 21, 12, 1);
  cable(&st[2], 31, 12, 1);
  cable(&st[2], 1001, 22, 1);
  cable(&st[2], 1001, 32, 1);
  put(&st[3], "not a patcher", 13);
  for (int k = 0; k < 4; k++) {
    ev_wide(&e, 201, "Patcher");
    ev_data(&e, 213, st[k].b, st[k].n);
    ev(&e, 98, (uint32_t)k);
    free(st[k].b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

static void test_patcher(void) {
  printf("-- FL's Patcher\n");
  size_t n;
  unsigned char *f = patcher_song(&n);
  char err[256] = "", *report = NULL;
  DAW_PROJECT *p = daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err);
  free(f);
  const DAW_TRACK *g = p ? track_named(p, "FX") : NULL;
  DAW_DEVICE *const *dv =
      g && g->chain.n_devices == 4 ? g->chain.devices : NULL;
  DAW_TEST_ASSERT(dv, "four slots, four devices (%s)", err);
  if (!dv) {
    daw_project_free(p);
    free(report);
    return;
  }
  const DAW_CHAIN *c =
      daw_rack_inner_n(dv[0]) == 1 ? daw_rack_inner(dv[0], 0) : NULL;
  DAW_TEST_ASSERT(
      c && !strcmp(c->name, "Patcher") && c->n_devices == 2 &&
          !strcmp(c->devices[0]->type->id, "daw.utility") &&
          near(pv(c->devices[0], "gain"), 20 * log10(0.5)) &&
          near(pv(c->devices[1], "gain"), 20 * log10(0.25)) &&
          near(c->mixer.volume, 1),
      "a chain: a rack, one chain of its two plugins on the way, in "
      "order; the muted branch, the dead end and the knobs left out");
  const size_t k = daw_rack_inner_n(dv[1]);
  const DAW_CHAIN *a = k == 3 ? daw_rack_inner(dv[1], 0) : NULL,
                  *b = a ? daw_rack_inner(dv[1], 1) : NULL,
                  *s = a ? daw_rack_inner(dv[1], 2) : NULL;
  DAW_TEST_ASSERT(
      a && a->n_devices == 1 && near(a->mixer.volume, 1) &&
          near(pv(a->devices[0], "gain"), 20 * log10(0.5)) &&
          b->n_devices == 1 && near(b->mixer.volume, 0.5) &&
          near(pv(b->devices[0], "gain"), 20 * log10(0.25)) &&
          s->n_devices == 0 && near(s->mixer.volume, 0.25) &&
          !strcmp(a->name, "Patcher 1"),
      "side by side: a chain each, the cables' gains their volumes, FL's "
      "audio straight through an empty chain");
  for (int i = 2; i < 4; i++) {
    const DAW_PLUGIN *pl = dv[i]->data;
    DAW_TEST_ASSERT(!strcmp(dv[i]->type->id, "daw.missing") && pl &&
                        !strcmp(pl->name, "Patcher"),
                    "%s: a placeholder",
                    i == 2 ? "a plugin feeding two" : "not a Patcher's state");
  }
  DAW_TEST_ASSERT(
      report && strstr(report, "Patcher: a rack of ours") &&
          strstr(report, "Patcher: plugins on no way") &&
          strstr(report, "Patcher: a plugin feeding two or fed by two") &&
          strstr(report, "Patcher: its state unreadable"),
      "reported: the racks, what's left out, the placeholders");
  daw_project_free(p);
  free(report);
}

/* --- Vocodex (notes/vst-replace.md "The vocoder") ------------- */

/* a Vocodex state: its 13 maps at their defaults (two points each), the
 * 27 ints, no flags, no tone, a key */
static void vocodex_state(BUF *o, const int32_t *v) {
  static const double Y[13][2] = {
      {0.5, 0.5}, {0.5, 0.5}, {0.5, 0.5}, {0, 0},           {0, 0},
      {0.5, 0.5}, {0.5, 0.5}, {0.5, 0.5}, {0.1429, 0.9918}, {0.5, 0.5},
      {0.5, 0.5}, {0, 0},     {0, 1}};
  put_u(o, 0x00080003u, 4);
  for (int m = 0; m < 13; m++) {
    put_u(o, 3, 4);
    put_u(o, 3, 4);
    put_u(o, 2, 4);
    for (int k = 0; k < 2; k++) {
      uint64_t u;
      const double dx = k, y = Y[m][k];
      memcpy(&u, &dx, 8);
      put_u(o, u, 8);
      memcpy(&u, &y, 8);
      put_u(o, u, 8);
      put_f(o, 0);
      put_u(o, k ? 0x2000000u : 0, 4);
    }
    put_u(o, 0, 4);
    for (int k = 0; k < 16; k++) {
      put_u(o, 0xff, 1);
    }
  }
  for (int k = 0; k < 27; k++) {
    put_u(o, (uint32_t)v[k], 4);
  }
  for (int k = 0; k < 21; k++) {
    put_u(o, 0, 1);
  }
  put_u(o, 0, 1); /* the tone's name */
  put_u(o, 1, 4);
  put_u(o, 60, 4);
}

/* insert FX's slots: the corpus' template (the bus vocoding itself),
 * Vocodex's default (its modulator on sidechain 1), a state cut short */
static unsigned char *vocodex_song(size_t *n) {
  BUF e = {0};
  static const char ver[] = "25.2.4.4960";
  ev_data(&e, 199, ver, sizeof ver);
  ev(&e, 156, 120000);
  for (int c = 0; c < 2; c++) {
    ev(&e, 64, (uint32_t)c);
    ev(&e, 21, 0);
    ev_wide(&e, 203, c ? "Lead" : "Bass");
    ev_wide(&e, 196, "C:\\bass.wav");
    ev(&e, 104, 1);
  }
  ev(&e, 99, 0);
  BUF it = {0};
  item(&it, 88, 0, 2, 384, 0, 0xffffffffu, 0, 1);
  ev_data(&e, 233, it.b, it.n);
  free(it.b);
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(&e, 236, d, sizeof d);
  ev_wide(&e, 204, "FX");
  ev_data(&e, 236, d, sizeof d);
  static const int32_t def[27] = {
      1000, 150, 12800, 55000, 0,   28000, 0, 55000, 1666, 1115, 0, 3500, 0, 0,
      349,  100, 2000,  0,     250, 128,   0, 2,     0,    47,   0, 1,    0};
  for (int k = 0; k < 3; k++) {
    int32_t v[27];
    memcpy(v, def, sizeof v);
    if (k == 0) {
      v[0] = 2000; /* wet */
      v[1] = 571;  /* the Soundgoodizer */
      v[18] = 777; /* unison shift */
      v[19] = 171; /* unison pan */
      v[22] = 4;   /* unison order */
      v[23] = 100; /* bands */
      v[24] = 1;
      v[25] = 0; /* MOD: its own input */
    }
    BUF st = {0};
    vocodex_state(&st, v);
    ev_wide(&e, 201, "Vocodex");
    ev_data(&e, 213, st.b, k == 2 ? 600 : st.n);
    ev(&e, 98, (uint32_t)k);
    free(st.b);
  }
  static const unsigned char route[1] = {1};
  ev_data(&e, 235, route, 1);
  unsigned char *f = flp_of(&e, n);
  free(e.b);
  return f;
}

/* the template: our vocoder, the modulator its carrier, both sides, its
 * knobs by the guessed units, the Soundgoodizer a limiter after it; the
 * default (a sidechained modulator, its input carrying) ours with the
 * inputs swapped; the cut state a placeholder, reported */
static void test_vocodex(void) {
  size_t n = 0;
  unsigned char *f = vocodex_song(&n);
  char err[256], *report = NULL;
  DAW_PROJECT *p =
      f ? daw_flp_parse(f, n, RATE, &FAKE, &report, err, sizeof err) : NULL;
  const DAW_TRACK *fx = p ? track_named(p, "FX") : NULL;
  DAW_DEVICE *const *dv =
      fx && fx->chain.n_devices == 5 ? fx->chain.devices : NULL;
  DAW_TEST_ASSERT(dv && !strcmp(dv[0]->type->id, "daw.vocoder") &&
                      !strcmp(dv[1]->type->id, "daw.limiter") &&
                      !strcmp(dv[2]->type->id, "daw.vocoder") &&
                      !strcmp(dv[3]->type->id, "daw.limiter") &&
                      !strcmp(dv[4]->type->id, "daw.missing"),
                  "the template and the default our vocoders (a limiter "
                  "after each), the cut state a placeholder (%s)",
                  err);
  DAW_TEST_ASSERT(dv && pv(dv[2], "modulator") == DAW_VOCODER_FROM_SIDECHAIN &&
                      pv(dv[2], "carrier") == DAW_VOCODER_EXTERNAL &&
                      pv(dv[0], "modulator") == DAW_VOCODER_FROM_INPUT &&
                      dv[2]->bypass && !dv[0]->bypass && report &&
                      strstr(report, "its modulator's sidechain with "
                                     "nothing routed into it: our vocoder "
                                     "off, its input passing (1x)"),
                  "the default's modulator the sidechain, its input the "
                  "external carrier -- nothing routed there, so off (its "
                  "input passing, not silence); the template's its input");
  if (dv) {
    const DAW_DEVICE *v = dv[0];
    DAW_TEST_ASSERT(
        pv(v, "carrier") == DAW_VOCODER_MODULATOR &&
            pv(v, "channels") == DAW_VOCODER_LR && pv(v, "bands") == 100 &&
            pv(v, "order") == 2 && near(pv(v, "bw"), 100) &&
            near(pv(v, "level"), 6.0206) && pv(v, "voices") == 5 &&
            near(pv(v, "unison shift"), 0.777) &&
            near(pv(v, "unison pan"), 171 / 2.56) &&
            near(pv(v, "attack"), 11.15) && near(pv(v, "release"), 35) &&
            near(pv(v, "hold"), 16.66) &&
            pv(v, "mod pass") == DAW_VOCODER_OFF_DB &&
            pv(v, "car pass") == DAW_VOCODER_OFF_DB &&
            pv(v, "noise") == DAW_VOCODER_OFF_DB &&
            near(pv(v, "mod high pass"), 20 * pow(1000, 55000 / 65536.0)),
        "the bus vocoding itself on both sides: 100 bands, wet "
        "2000 +6 dB, five voices, its times, the passes off");
    DAW_TEST_ASSERT(near(pv(dv[1], "gain"), 6 * 0.571),
                    "the Soundgoodizer at 571: the limiter driven 3.4 dB");
  }
  DAW_TEST_ASSERT(report &&
                      strstr(report, "Vocodex: its modulator from a "
                                     "sidechain (heard") &&
                      strstr(report, "Vocodex: a state not read: a "
                                     "placeholder") &&
                      strstr(report, "Vocodex: its Soundgoodizer a limiter"),
                  "reported: the placeholders, the limiter");
  daw_project_free(p);
  free(report);
  free(f);
}

int main(void) {
  if (getenv("FLP_SEEDS")) {
    seeds(getenv("FLP_SEEDS"));
    return 0;
  }
  if (!mkdtemp(dir)) {
    return 1;
  }
  test_full(60);
  test_full(80);
  test_full(88);
  test_automation();
  test_fx();
  test_patcher();
  test_live();
  test_vocodex();
  test_vstpreset();
  test_khs();
  test_khs_slots();
  test_empty_wrapper();
  test_mda();
  test_ott();
  test_lfotool();
  test_duck();
  test_imager();
  test_imager1();
  test_imager11();
  test_ozone();
  test_serumfx();
  test_older();
  test_info();
  test_odd();
  test_import();
  test_khs_files();
  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }
  return daw_test_summary();
}
