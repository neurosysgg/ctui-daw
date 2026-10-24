/* FL Studio project import (import/flp.h; fl1): .flp files written here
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

#include "daw_test.h"
#include "engine/device.h"
#include "engine/model.h"
#include "import/flp.h"
#include "import/project.h"
#include "io/vstpreset.h"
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
  unsigned char d[12] = {0};
  d[4] = 0x0c;
  ev_data(e, 236, d, sizeof d);
  ev_wide(e, 201, "Fruity Limiter");
  ev_wide(e, 203, "Not a channel");
  ev_data(e, 213, "lim", 3);
  ev(e, 98, 0);
  static const int to_master[] = {0}, to_drums[] = {1}, from_bass[] = {0, 1, 4};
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
  item(&it, rs, 0, 20481, 384, 0, 0xffffffffu, 0, 1);
  item(&it, rs, 384, 20481, 96, 0, 96, 0, 1); /* its window from 96 */
  item(&it, rs, 768, 20481, 384, 0x1000, 0xffffffffu, 0, 1); /* muted */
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

static const DAW_FLP_FILES FAKE = {fake_clip, fake_keymap, fake_state, NULL};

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
      verb->kind == DAW_TRACK_RETURN && verb->chain.n_devices == 1 &&
          bass->chain.mixer.send[0] > 0.1f &&
          bass->chain.mixer.send[0] < 0.5f && kick->chain.mixer.send[0] == 0,
      "a bus fed only by sends: a return, the send's level");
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
  DAW_TEST_ASSERT(kick->n_clips == 1 && bass->n_clips == 2 && osc->n_clips == 0,
                  "a clip per item and channel with notes in its window");
  if (kick->n_clips == 1 && bass->n_clips == 2) {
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
      "1 muted playlist clip: left out",
      "1 other arrangement (1 clips): only the first imported",
      "1 automation clip (1 placed): not imported yet",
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

/* an older file: text as bytes, the tempo in two events, 32-byte items */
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
      daw_flp_import(zip, RATE, work, cache, 0, &report, err, sizeof err);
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
    DAW_TEST_ASSERT(q && q->n_tracks == 6 && ql && ql->state &&
                        strstr(ql->state, ".vstpreset") &&
                        track_named(q, "Kick")->n_clips == 1,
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
  p = daw_flp_import(flp, RATE, work, cache, 0, &report, err, sizeof err);
  DAW_TRACK *loop = p ? track_named(p, "Loop") : NULL;
  DAW_TEST_ASSERT(loop && loop->n_clips == 1 && report &&
                      strstr(report, "a sample missing: kick.wav (not beside "
                                     "the .flp)"),
                  "a loose .flp: a sample beside it found, one not reported");
  daw_project_free(p);
  free(report);
  free(w);
  free(f);
}

/* the fuzzer's seeds (tools/fuzz/seeds/flp/): FLP_SEEDS=DIR writes them */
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
  test_vstpreset();
  test_older();
  test_odd();
  test_import();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
