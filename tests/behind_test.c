/* Read behind (ctui-wm's notes/daw-threads.md u1c): a sampler on a
 * keymap still loading and a convolver on a response still loading get
 * nothing -- silent, dry -- and once it's filled in place (daw_keymap_take,
 * daw_sample_ir_fill) the song renders the bits it does loaded at once;
 * an engine's kept instance is made again when its data fills; a sample
 * the project already has whole is taken over by the regions. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/engine.h"
#include "engine/model.h"
#include "engine/render.h"
#include "import/folder.h"
#include "import/sample_load.h"
#include "io/audio.h"
#include "wav_fixture.h"

#define RATE 48000
#define FRAMES (2 * RATE)

static char dir[] = "/tmp/daw-behind-XXXXXX";
static char wav[300], ir[300];

/* a MIDI track playing a bar of C3s on a sampler of k; the sampler */
static DAW_DEVICE *song(DAW_PROJECT *p, DAW_KEYMAP *k) {
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_sampler_add(&t->chain, k);
  DAW_CLIP *c = daw_clip_add(t, 0, 4 * DAW_PPQN);
  for (int i = 0; i < 4; i++) {
    daw_clip_note(c, i * DAW_PPQN, DAW_PPQN / 2, 60, 0.8f);
  }
  p->length = 4 * DAW_PPQN;
  return d;
}

/* p rendered whole into out (FRAMES stereo frames) */
static void render(const DAW_PROJECT *p, float *out) {
  char err[256];
  DAW_RENDER r;
  memset(out, 0, FRAMES * 2 * sizeof(float));
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }
  size_t done = 0, got;
  while (done < FRAMES &&
         (got = daw_render_next(&r, out + done * 2, FRAMES - done)) > 0) {
    done += got;
  }
  daw_render_close(&r);
}

static float peak(const float *x, size_t n) {
  float m = 0.0f;
  for (size_t i = 0; i < n; i++) {
    m = fabsf(x[i]) > m ? fabsf(x[i]) : m;
  }
  return m;
}

static float a[FRAMES * 2], b[FRAMES * 2];

static void test_keymap(void) {
  char err[256];
  DAW_PROJECT *now = daw_project_new(RATE);
  song(now, daw_folder_single(now, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err));
  render(now, a);
  /* the placeholder: what the screen puts in at once */
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_KEYMAP *k = daw_keymap_add(p, "tone");
  k->loading = 1;
  song(p, k);
  render(p, b);
  DAW_TEST_ASSERT(peak(a, FRAMES * 2) > 0.1f && peak(b, FRAMES * 2) == 0.0f,
                  "loading: the sampler gets no keymap -- silent (%.3f "
                  "loaded at once)",
                  (double)peak(a, FRAMES * 2));
  /* read on another project (the loader's thread's), taken in */
  DAW_PROJECT *q = daw_project_new(RATE);
  DAW_KEYMAP *got =
      daw_folder_single(q, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  const size_t before = p->n_samples;
  DAW_TEST_ASSERT(got && daw_keymap_take(p, k, q, got) && !k->loading &&
                      k->n_regions == 1 && p->n_samples == before + 1 &&
                      q->n_samples == 0 && k->regions[0].sample &&
                      !strcmp(k->regions[0].sample->path, wav),
                  "taken in: its region, its sample now the project's");
  daw_project_free(q);
  render(p, b);
  DAW_TEST_ASSERT(!memcmp(a, b, sizeof a),
                  "then the same bits as loaded at once");
  /* a sample p has whole already: the regions take p's */
  q = daw_project_new(RATE);
  got = daw_folder_single(q, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  DAW_KEYMAP *k2 = daw_keymap_add(p, "again");
  k2->loading = 1;
  const DAW_SAMPLE *own = k->regions[0].sample;
  DAW_TEST_ASSERT(got && daw_keymap_take(p, k2, q, got) &&
                      k2->regions[0].sample == own &&
                      p->n_samples == before + 1 && q->n_samples == 1,
                  "the same file again: the project's own sample, the "
                  "loader's copy left to be freed");
  daw_project_free(q);
  daw_project_free(p);
  daw_project_free(now);
}

static void test_engine_renews(void) {
  char err[256];
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_KEYMAP *k = daw_keymap_add(p, "tone");
  k->loading = 1;
  song(p, k);
  DAW_ENGINE *e = daw_engine_new(RATE);
  int ok = daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  static float buf[512 * 2];
  float before = 0.0f, after = 0.0f;
  for (int i = 0; ok && i < 20; i++) {
    daw_engine_process(e, buf, 512);
    before = fmaxf(before, peak(buf, 1024));
  }
  DAW_PROJECT *q = daw_project_new(RATE);
  DAW_KEYMAP *got =
      daw_folder_single(q, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  ok = ok && got && daw_keymap_take(p, k, q, got);
  daw_project_free(q);
  /* the song again, from the plan playing: the sampler's instance made
   * anew, not kept with no keymap */
  ok = ok && daw_engine_install(e, p, err, sizeof err);
  daw_engine_locate(e, 0);
  for (int i = 0; ok && i < 60; i++) {
    daw_engine_process(e, buf, 512);
    after = fmaxf(after, peak(buf, 1024));
  }
  daw_engine_free(e);
  DAW_TEST_ASSERT(ok && before == 0.0f && after > 0.1f,
                  "live: silent while loading (%.3f), heard once the keymap's "
                  "filled and the song installed again (%.3f)",
                  (double)before, (double)after);
  daw_project_free(p);
}

/* a voice through a convolver of the response r */
static DAW_DEVICE *wet(DAW_PROJECT *p, DAW_SAMPLE *r) {
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  DAW_DEVICE *c = daw_chain_add(&t->chain, "daw.convolver");
  c->data = r;
  DAW_CLIP *cl = daw_clip_add(t, 0, 4 * DAW_PPQN);
  daw_clip_note(cl, 0, DAW_PPQN / 4, 60, 0.8f);
  p->length = 4 * DAW_PPQN;
  return c;
}

static void test_impulse(void) {
  char err[256];
  DAW_PROJECT *now = daw_project_new(RATE);
  wet(now, daw_sample_load_ir(now, ir, err, sizeof err));
  render(now, a);
  DAW_PROJECT *p = daw_project_new(RATE);
  int fresh;
  DAW_SAMPLE *r = daw_sample_ir_placeholder(p, ir, &fresh, err, sizeof err);
  DAW_TEST_ASSERT(r && fresh && r->loading && !r->frames && r->channels == 1 &&
                      r->total == RATE / 2,
                  "a response's placeholder: the header's rate, channels "
                  "and length, no frames");
  wet(p, r);
  render(p, b);
  DAW_PROJECT *dry = daw_project_new(RATE);
  wet(dry, NULL);
  static float c[FRAMES * 2];
  render(dry, c);
  DAW_TEST_ASSERT(!memcmp(b, c, sizeof b) && memcmp(a, b, sizeof a),
                  "loading: the convolver as with no response at all");
  float *frames;
  uint64_t n;
  DAW_AUDIO_INFO in;
  if (r && daw_audio_load_all(ir, &frames, &n, &in, err, sizeof err)) {
    daw_sample_ir_fill(r, frames, n, in.rate, in.channels);
  }
  render(p, b);
  DAW_TEST_ASSERT(r && !r->loading && !memcmp(a, b, sizeof a),
                  "filled: the bits it renders loaded at once");
  daw_project_free(dry);
  daw_project_free(p);
  daw_project_free(now);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  snprintf(wav, sizeof wav, "%s/tone.wav", dir);
  fx_wav(wav, RATE, RATE / 4, fx_hz(60), 0.5, 60);
  snprintf(ir, sizeof ir, "%s/ir.wav", dir);
  fx_wav(ir, RATE, RATE / 2, 0.0, 0.0, -1);
  {
    /* a decaying click for the response */
    FILE *f = fopen(ir, "r+b");
    if (f) {
      fseek(f, 44, SEEK_SET);
      for (int i = 0; i < RATE / 2; i++) {
        const long v =
            lround(0.5 * exp(-i / 2000.0) * (i % 7 ? 1 : -1) * 32767);
        unsigned char x[2] = {(unsigned char)(v & 0xff),
                              (unsigned char)((v >> 8) & 0xff)};
        fwrite(x, 1, 2, f);
      }
      fclose(f);
    }
  }
  test_keymap();
  test_engine_renews();
  test_impulse();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
