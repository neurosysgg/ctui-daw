/* MIDI going out (m4a): the events into MIDI 1.0's bytes, the MIDI Out
 * device (its order at a frame, its channel, what it holds), and the
 * engine's way out -- a clip's notes and controllers at their frames held
 * back by the latency, a stop's offs, a MIDI Out taken out while its note
 * sounds, a track with one never played ahead; the engine's part under
 * rt_guard. */

#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "engine/midi.h"
#include "engine/midifx/midifx.h"
#include "engine/plan/plan.h"
#include "import/project.h"
#include "io/export.h"
#include "rt_guard.h"
#include "ui/inputs.h"

#define RATE 48000
#define BEAT DAW_PPQN
#define CYCLE 512

static int is(const DAW_MIDI_MSG *m, uint8_t len, uint8_t a, uint8_t b,
              uint8_t c) {
  return m->len == len && m->b[0] == a && (len < 2 || m->b[1] == b) &&
         (len < 3 || m->b[2] == c);
}

static void test_bytes(void) {
  DAW_MIDI_MSG m[DAW_MIDI_MSGS];
  DAW_NOTE_EVENT on = {1, 60, 100 / 127.0f, 7};
  DAW_TEST_ASSERT(daw_midi_note_bytes(&on, 1, m) == 1 &&
                      is(m, 3, 0x91, 60, 100),
                  "a note on: 91 3c 64");
  on.velocity = 0.0f;
  DAW_TEST_ASSERT(daw_midi_note_bytes(&on, 0, m) == 1 && is(m, 3, 0x90, 60, 1),
                  "an on at velocity 0 goes at 1 (0 would be an off)");
  const DAW_NOTE_EVENT off = {0, 61, 0.0f, 0};
  DAW_TEST_ASSERT(daw_midi_note_bytes(&off, 15, m) == 1 &&
                      is(m, 3, 0x8f, 61, 64),
                  "an off with no velocity: 8f 3d 40 (the spec's 64)");
  const DAW_NOTE_EVENT choke = {DAW_NOTE_CHOKE, 0, 0.0f, 0};
  DAW_TEST_ASSERT(daw_midi_note_bytes(&choke, 0, m) == 0, "a choke: nothing");

  DAW_CTL_EVENT c = {
      .kind = DAW_EV_CC, .channel = 9, .number = 74, .value = 0.5f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 2, m) == 1 && is(m, 3, 0xb2, 74, 64),
                  "a CC on the channel given (its own ignored): b2 4a 40");
  c = (DAW_CTL_EVENT){
      .kind = DAW_EV_CC14, .number = 1, .value = 1000 / 16383.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 2 &&
                      is(&m[0], 3, 0xb0, 1, 1000 >> 7) &&
                      is(&m[1], 3, 0xb0, 33, 1000 & 0x7f),
                  "a 14-bit CC: its MSB, then its LSB on number + 32");
  c = (DAW_CTL_EVENT){
      .kind = DAW_EV_NRPN, .number = 300, .value = 5000 / 16383.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 4 &&
                      is(&m[0], 3, 0xb0, 99, 300 >> 7) &&
                      is(&m[1], 3, 0xb0, 98, 300 & 0x7f) &&
                      is(&m[2], 3, 0xb0, 6, 5000 >> 7) &&
                      is(&m[3], 3, 0xb0, 38, 5000 & 0x7f),
                  "an NRPN: 99, 98, then the data entry 6, 38");
  c.kind = DAW_EV_RPN;
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 4 &&
                      is(&m[0], 3, 0xb0, 101, 300 >> 7) &&
                      is(&m[1], 3, 0xb0, 100, 300 & 0x7f),
                  "an RPN: 101, 100 first");
  const float bends[] = {-1.0f, 0.0f, 1.0f, 0.5f};
  const int raw[] = {0, 8192, 16383, 12288};
  for (int i = 0; i < 4; i++) {
    c = (DAW_CTL_EVENT){.kind = DAW_EV_BEND, .value = bends[i]};
    DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 3, m) == 1 &&
                        is(m, 3, 0xe3, raw[i] & 0x7f, raw[i] >> 7),
                    "a bend of %.1f: %d", (double)bends[i], raw[i]);
  }
  /* the decoder reads it back */
  uint8_t st = 0;
  DAW_MIDI_EVENT back;
  c = (DAW_CTL_EVENT){.kind = DAW_EV_BEND, .value = -0.25f};
  daw_midi_ctl_bytes(&c, 0, m);
  DAW_TEST_ASSERT(daw_midi_from_bytes(m->b, m->len, 0, &st, &back, 1) == 1 &&
                      back.kind == DAW_MIDI_BEND && back.value == -0.25f,
                  "a bend decodes to what it was (%f)", (double)back.value);
  c = (DAW_CTL_EVENT){.kind = DAW_EV_PRESSURE, .value = 1.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 4, m) == 1 && is(m, 2, 0xd4, 127, 0),
                  "channel pressure: two bytes");
  c = (DAW_CTL_EVENT){
      .kind = DAW_EV_POLY_PRESSURE, .number = 64, .value = 0.0f};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 1 && is(m, 3, 0xa0, 64, 0),
                  "poly pressure: its key");
  c = (DAW_CTL_EVENT){
      .kind = DAW_EV_PROGRAM, .number = 5, .id = DAW_EV_NO_BANK};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 1 && is(m, 2, 0xc0, 5, 0),
                  "a program with no bank: the change alone");
  c.id = 2 << 7 | 3;
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 3 &&
                      is(&m[0], 3, 0xb0, 0, 2) && is(&m[1], 3, 0xb0, 32, 3) &&
                      is(&m[2], 2, 0xc0, 5, 0),
                  "a program with a bank: CC 0, CC 32, then the change");
  c = (DAW_CTL_EVENT){.kind = DAW_EV_SYSEX};
  DAW_TEST_ASSERT(daw_midi_ctl_bytes(&c, 0, m) == 0, "a SysEx: not yet (m5)");
}

/* --- the device ---------------------------------------------------------- */

typedef struct {
  _Alignas(16) unsigned char st[4096];
  DAW_MIDI_OUT_AT at[64];
  DAW_MIDI_OUT out;
  DAW_NOTE_AT passed[64];
  DAW_NOTES notes;
} RIG;

static void rig_init(RIG *r, float channel) {
  memset(r, 0, sizeof *r);
  const DAW_DEVICE_TYPE *t = &daw_midi_out_type;
  const DAW_SETUP s = {RATE, DAW_MAX_BLOCK, NULL, t, NULL, NULL};
  DAW_TEST_ASSERT(t->size(&s) <= sizeof r->st, "its state fits the rig");
  t->init(r->st, &s, NULL);
  t->set_param(r->st, 0, channel);
  t->set_param(r->st, 1, 0.0f);
}

static void rig_run(RIG *r, const DAW_NOTE_AT *n, uint32_t nn,
                    const DAW_CTL_AT *c, uint32_t nc, const DAW_PARAM_AT *pa,
                    uint32_t np) {
  r->out = (DAW_MIDI_OUT){r->at, 0, 64, 0};
  r->notes = (DAW_NOTES){r->passed, 0, 64};
  const DAW_PROCESS p = {.frames = 256,
                         .notes = n,
                         .n_notes = nn,
                         .params = pa,
                         .n_params = np,
                         .notes_out = &r->notes,
                         .ctls = c,
                         .n_ctls = nc,
                         .midi_out = &r->out};
  daw_midi_out_type.process(r->st, &p);
}

static int sent(const RIG *r, uint32_t i, uint32_t offset, uint8_t a, uint8_t b,
                uint8_t c) {
  return i < r->out.n && r->at[i].offset == offset && r->at[i].b[0] == a &&
         r->at[i].b[1] == b && r->at[i].b[2] == c;
}

static void test_device(void) {
  RIG r;
  rig_init(&r, 2.0f);
  /* touching: 60's off and 62's on at 100 -- the on first as given;
   * overlapping: 64's on at 150 before 62's off at 200 (a slide) */
  const DAW_NOTE_AT n[] = {{0, {1, 60, 1.0f, 1}},
                           {100, {1, 62, 1.0f, 2}},
                           {100, {0, 60, 0.0f, 1}},
                           {150, {1, 64, 1.0f, 3}},
                           {200, {0, 62, 0.0f, 2}}};
  const DAW_CTL_AT c[] = {
      {100, {.kind = DAW_EV_CC, .channel = 5, .number = 7, .value = 1.0f}}};
  rig_run(&r, n, 5, c, 1, NULL, 0);
  DAW_TEST_ASSERT(
      r.out.n == 6 && sent(&r, 0, 0, 0x91, 60, 127) &&
          sent(&r, 1, 100, 0xb1, 7, 127) && sent(&r, 2, 100, 0x81, 60, 64) &&
          sent(&r, 3, 100, 0x91, 62, 127) && sent(&r, 4, 150, 0x91, 64, 127) &&
          sent(&r, 5, 200, 0x81, 62, 64),
      "at a frame: the controller, the off, then the on; an "
      "overlap kept as it came (%u sent)",
      r.out.n);
  DAW_TEST_ASSERT(r.notes.n == 5 && r.passed[1].ev.pitch == 62 &&
                      r.passed[2].ev.pitch == 60,
                  "its notes passed on as they came");
  /* channel 2 -> 5 with 64 held: 64 ended on channel 2 first */
  const DAW_PARAM_AT pa[] = {{10, 0, 5.0f}};
  const DAW_NOTE_AT n2[] = {{20, {0, 64, 0.0f, 3}}, {30, {0, 50, 0.0f, 9}}};
  rig_run(&r, n2, 2, NULL, 0, pa, 1);
  DAW_TEST_ASSERT(r.out.n == 1 && sent(&r, 0, 10, 0x81, 64, 64),
                  "a channel moved ends what it held on the old one; an off "
                  "it never sent the on of stays (%u sent)",
                  r.out.n);
  const DAW_NOTE_AT n3[] = {{0, {1, 40, 0.5f, 4}},
                            {0, {1, 41, 0.5f, 5}},
                            {9, {DAW_NOTE_CHOKE, 0, 0.0f, 0}}};
  rig_run(&r, n3, 3, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(r.out.n == 4 && sent(&r, 0, 0, 0x94, 40, 64) &&
                      sent(&r, 2, 9, 0x84, 40, 64) &&
                      sent(&r, 3, 9, 0x84, 41, 64),
                  "a choke ends every note it holds, on its channel now");
  /* full: counted, not overrun */
  DAW_NOTE_AT many[80];
  for (int i = 0; i < 80; i++) {
    many[i] = (DAW_NOTE_AT){(uint32_t)i, {1, (uint8_t)i, 1.0f, 0}};
  }
  rig_run(&r, many, 80, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(r.out.n == 64 && r.out.dropped == 16,
                  "past its room: dropped and counted");
}

/* --- the engine ------------------------------------------------------------
 */

typedef struct {
  uint64_t frame;
  DAW_ENGINE_MIDI_OUT m;
} GOT;

static GOT got[256];
static size_t n_got;
static uint64_t clock_at;

static void cycles(DAW_ENGINE *e, uint32_t n) {
  static float out[CYCLE * 2];
  for (uint32_t i = 0; i < n; i++) {
    DAW_ENGINE_MIDI_OUT m[64];
    daw_rt_guarded = 1;
    daw_engine_process(e, out, CYCLE);
    const size_t k = daw_engine_midi_out(e, m, 64);
    daw_rt_guarded = 0;
    for (size_t j = 0; j < k && n_got < 256; j++) {
      got[n_got++] = (GOT){clock_at + m[j].offset, m[j]};
    }
    clock_at += CYCLE;
  }
}

static const GOT *find(uint8_t status, uint8_t d1) {
  for (size_t i = 0; i < n_got; i++) {
    if (got[i].m.b[0] == status && got[i].m.b[1] == d1) {
      return &got[i];
    }
  }
  return NULL;
}

/* a MIDI track: a MIDI Out (channel 3, slot 2) ahead of a voice, a clip
 * at beat 1 with a note a beat long and CC 74 at half */
static DAW_PROJECT *project(DAW_DEVICE **mo) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 16 * BEAT;
  DAW_TRACK *t = daw_track_add(p, "hw", DAW_TRACK_MIDI, -1);
  *mo = daw_chain_add(&t->chain, "daw.midi_out");
  daw_device_set(*mo, "channel", 3.0f);
  (*mo)->out_slot = 2;
  daw_chain_add(&t->chain, "utrk.voice");
  DAW_CLIP *c = daw_clip_add(t, BEAT, 4 * BEAT);
  daw_clip_note(c, 0, BEAT, 60, 100 / 127.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 74, 0, 0.5f);
  return p;
}

static void test_engine(void) {
  DAW_DEVICE *mo;
  DAW_PROJECT *p = project(&mo);
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  DAW_TEST_ASSERT(daw_engine_install(e, p, err, sizeof err), "installed (%s)",
                  err);
  daw_engine_midi_delay(e, 100);
  daw_engine_play(e);
  const int before = daw_rt_violations;
  n_got = 0;
  clock_at = 0;
  cycles(e, 120);                 /* past beat 2 (48000 frames) */
  const uint64_t beat = RATE / 2; /* 120 BPM */
  const GOT *cc = find(0xb2, 74), *on = find(0x92, 60), *off = find(0x82, 60);
  DAW_TEST_ASSERT(cc && cc->frame == beat + 100 && cc->m.slot == 1 &&
                      cc->m.b[2] == 64,
                  "the clip's CC 74 at its start, 100 frames late, on slot 2 "
                  "(at %llu)",
                  cc ? (unsigned long long)cc->frame : 0ull);
  DAW_TEST_ASSERT(on && on->frame == beat + 100 && on > cc && on->m.b[2] == 100,
                  "its note on there too, after the controller (at %llu)",
                  on ? (unsigned long long)on->frame : 0ull);
  DAW_TEST_ASSERT(off && off->frame == 2 * beat + 100,
                  "its off a beat later (at %llu)",
                  off ? (unsigned long long)off->frame : 0ull);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way out");

  /* stopped with the note sounding: its off goes out */
  daw_engine_locate(e, 0);
  n_got = 0;
  cycles(e, 50 + 10); /* into the note (beat 1 = 24000 / 512 ~ 47) */
  DAW_TEST_ASSERT(find(0x92, 60) && !find(0x82, 60), "sounding again");
  daw_engine_stop(e);
  cycles(e, 4);
  DAW_TEST_ASSERT(find(0x82, 60) != NULL, "a stop ends it on the hardware");

  /* the MIDI Out taken out while its note sounds: ended at the switch */
  daw_engine_locate(e, 0);
  daw_engine_play(e);
  n_got = 0;
  cycles(e, 60);
  DAW_TEST_ASSERT(find(0x92, 60) && !find(0x82, 60), "sounding once more");
  daw_device_free(daw_chain_detach(&p->tracks[0]->chain, 0));
  daw_engine_install(e, p, err, sizeof err);
  cycles(e, 4);
  daw_engine_collect(e);
  DAW_TEST_ASSERT(find(0x82, 60) != NULL,
                  "its device gone from the song: the note it held ended");
  daw_engine_stop(e);
  cycles(e, 2);
  daw_engine_collect(e);
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_ahead(void) {
  DAW_DEVICE *mo;
  DAW_PROJECT *p = project(&mo);
  daw_track_add(p, "soft", DAW_TRACK_MIDI, -1);
  uint8_t ahead[2];
  daw_plan_ahead_tracks(p, 0, ahead);
  DAW_TEST_ASSERT(!ahead[0] && ahead[1],
                  "a track with a MIDI Out plays live, never ahead");
  daw_project_free(p);
}

/* the UI's side: the slots from the devices' ports, a port's label, the
 * file, the export's list */
static void test_patch_and_file(void) {
  DAW_DEVICE *mo;
  DAW_PROJECT *p = project(&mo);
  daw_device_set_port(mo, "TD-3:TD-3 MIDI 1");
  DAW_TRACK *b = daw_track_add(p, "volcas", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *bass = daw_chain_add(&b->chain, "daw.midi_out");
  daw_device_set_port(bass, "USB MIDI:USB MIDI 1");
  /* the same TD-3 again, inside a MIDI rack; one with no port */
  DAW_DEVICE *rack = daw_chain_add(&b->chain, DAW_MIDI_RACK);
  DAW_CHAIN *rc = daw_rack_add_chain(rack, "c");
  DAW_DEVICE *inner = daw_chain_add(rc, "daw.midi_out");
  daw_device_set_port(inner, "TD-3:TD-3 MIDI 1");
  DAW_DEVICE *none = daw_chain_add(&b->chain, "daw.midi_out");
  none->out_slot = 5;
  const char *names[DAW_UI_MIDI_SLOTS];
  const size_t n = daw_ui_midi_patch(p, names, DAW_UI_MIDI_SLOTS);
  DAW_TEST_ASSERT(n == 2 && !strcmp(names[0], "TD-3:TD-3 MIDI 1") &&
                      !strcmp(names[1], "USB MIDI:USB MIDI 1") &&
                      mo->out_slot == 1 && bass->out_slot == 2 &&
                      inner->out_slot == 1 && none->out_slot == 0,
                  "a slot a port, shared by the devices naming it, a rack's "
                  "too; no port, no slot (%zu)",
                  n);
  const DAW_UI_PORT ports[] = {{"TD-3:TD-3 MIDI 1", "TD-3 MIDI 1"}};
  char label[128];
  daw_ui_port_label(mo, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "TD-3 MIDI 1"), "a port there: \"%s\"", label);
  daw_ui_port_label(bass, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "USB MIDI 1 (not here)"),
                  "one unplugged: \"%s\"", label);
  daw_ui_port_label(none, ports, 1, label, sizeof label);
  DAW_TEST_ASSERT(!strcmp(label, "No port"), "none: \"%s\"", label);

  char hw[128];
  DAW_TEST_ASSERT(daw_export_hardware(p, hw, sizeof hw) == 2 &&
                      !strcmp(hw, "hw, volcas"),
                  "the export names the tracks sending to hardware: %s", hw);

  char err[256], warn[256];
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  const DAW_DEVICE *qa = q ? q->tracks[0]->chain.devices[0] : NULL;
  const DAW_DEVICE *qb = q ? q->tracks[1]->chain.devices[0] : NULL;
  const DAW_DEVICE *qn = q ? q->tracks[1]->chain.devices[2] : NULL;
  DAW_TEST_ASSERT(qa && qa->port && !strcmp(qa->port, "TD-3:TD-3 MIDI 1") &&
                      qb && qb->port &&
                      !strcmp(qb->port, "USB MIDI:USB MIDI 1") && qn &&
                      !qn->port && qa->out_slot == 0 && qa->params[0] == 3.0f,
                  "saved and read back: the ports, their channel (the slots "
                  "the screen's, not saved)");
  free(text);
  daw_project_free(q);
  daw_project_free(p);
}

int main(void) {
  test_bytes();
  test_device();
  test_engine();
  test_ahead();
  test_patch_and_file();
  return daw_test_summary();
}
