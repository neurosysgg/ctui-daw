/* Read behind (notes/daw-threads.md u1c): a sampler on a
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

/* a MIDI track playing a bar of C3s on a sampler of `keymap`; the sampler */
static DAW_DEVICE *song(DAW_PROJECT *project, DAW_KEYMAP *keymap) {
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *device = daw_sampler_add(&track->chain, keymap);
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);

  for (int i = 0; i < 4; i++) {
    daw_clip_note(clip, i * DAW_PPQN, DAW_PPQN / 2, 60, 0.8f);
  }

  project->length = 4 * DAW_PPQN;
  return device;
}

/* `project` rendered whole into out (FRAMES stereo frames) */
static void render(const DAW_PROJECT *project, float *out) {
  char err[256];
  DAW_RENDER render;

  memset(out, 0, FRAMES * 2 * sizeof(float));
  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }

  size_t done = 0;
  size_t got;

  while (done < FRAMES &&
         (got = daw_render_next(&render, out + done * 2, FRAMES - done)) > 0) {
    done += got;
  }

  daw_render_close(&render);
}

static float peak(const float *x, size_t count) {
  float top = 0.0f;
  for (size_t i = 0; i < count; i++) {
    top = fabsf(x[i]) > top ? fabsf(x[i]) : top;
  }

  return top;
}

static float a[FRAMES * 2], b[FRAMES * 2];

static void test_keymap(void) {
  char err[256];
  DAW_PROJECT *now = daw_project_new(RATE);

  song(now, daw_folder_single(now, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err));
  render(now, a);
  /* the placeholder: what the screen puts in at once */
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_KEYMAP *keymap = daw_keymap_add(project, "tone");

  keymap->loading = 1;
  song(project, keymap);
  render(project, b);
  DAW_TEST_ASSERT(peak(a, FRAMES * 2) > 0.1f && peak(b, FRAMES * 2) == 0.0f,
                  "loading: the sampler gets no keymap -- silent (%.3f "
                  "loaded at once)",
                  (double)peak(a, FRAMES * 2));
  /* read on another project (the loader's thread's), taken in */
  DAW_PROJECT *other = daw_project_new(RATE);
  DAW_KEYMAP *got =
      daw_folder_single(other, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  const size_t before = project->n_samples;

  DAW_TEST_ASSERT(got && daw_keymap_take(project, keymap, other, got) &&
                      !keymap->loading && keymap->n_regions == 1 &&
                      project->n_samples == before + 1 &&
                      other->n_samples == 0 && keymap->regions[0].sample &&
                      !strcmp(keymap->regions[0].sample->path, wav),
                  "taken in: its region, its sample now the project's");
  daw_project_free(other);
  render(project, b);
  DAW_TEST_ASSERT(!memcmp(a, b, sizeof a),
                  "then the same bits as loaded at once");
  /* a sample `project` has whole already: the regions take `project`'s */
  other = daw_project_new(RATE);
  got = daw_folder_single(other, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);
  DAW_KEYMAP *k2 = daw_keymap_add(project, "again");
  k2->loading = 1;
  const DAW_SAMPLE *own = keymap->regions[0].sample;

  DAW_TEST_ASSERT(got && daw_keymap_take(project, k2, other, got) &&
                      k2->regions[0].sample == own &&
                      project->n_samples == before + 1 && other->n_samples == 1,
                  "the same file again: the project's own sample, the "
                  "loader's copy left to be freed");
  daw_project_free(other);
  daw_project_free(project);
  daw_project_free(now);
}

static void test_engine_renews(void) {
  char err[256];
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_KEYMAP *keymap = daw_keymap_add(project, "tone");

  keymap->loading = 1;
  song(project, keymap);
  DAW_ENGINE *engine = daw_engine_new(RATE);
  int ok = daw_engine_install(engine, project, err, sizeof err);
  daw_engine_play(engine);
  static float buf[512 * 2];
  float before = 0.0f;
  float after = 0.0f;

  for (int i = 0; ok && i < 20; i++) {
    daw_engine_process(engine, buf, 512);
    before = fmaxf(before, peak(buf, 1024));
  }

  DAW_PROJECT *other = daw_project_new(RATE);
  DAW_KEYMAP *got =
      daw_folder_single(other, wav, DAW_SAMPLE_HEAD, 0, err, sizeof err);

  ok = ok && got && daw_keymap_take(project, keymap, other, got);
  daw_project_free(other);
  /* the song again, from the plan playing: the sampler's instance made
   * anew, not kept with no keymap */
  ok = ok && daw_engine_install(engine, project, err, sizeof err);
  daw_engine_locate(engine, 0);

  for (int i = 0; ok && i < 60; i++) {
    daw_engine_process(engine, buf, 512);
    after = fmaxf(after, peak(buf, 1024));
  }

  daw_engine_free(engine);
  DAW_TEST_ASSERT(ok && before == 0.0f && after > 0.1f,
                  "live: silent while loading (%.3f), heard once the keymap's "
                  "filled and the song installed again (%.3f)",
                  (double)before, (double)after);
  daw_project_free(project);
}

/* a voice through a convolver of the response `sample` */
static DAW_DEVICE *wet(DAW_PROJECT *project, DAW_SAMPLE *sample) {
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track->chain, "utrk.voice");
  DAW_DEVICE *convolver = daw_chain_add(&track->chain, "daw.convolver");
  convolver->data = sample;
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);

  daw_clip_note(clip, 0, DAW_PPQN / 4, 60, 0.8f);
  project->length = 4 * DAW_PPQN;
  return convolver;
}

static void test_impulse(void) {
  char err[256];
  DAW_PROJECT *now = daw_project_new(RATE);

  wet(now, daw_sample_load_ir(now, ir, err, sizeof err));
  render(now, a);
  DAW_PROJECT *project = daw_project_new(RATE);
  int fresh;
  DAW_SAMPLE *sample =
      daw_sample_ir_placeholder(project, ir, &fresh, err, sizeof err);

  DAW_TEST_ASSERT(sample && fresh && sample->loading && !sample->frames &&
                      sample->channels == 1 && sample->total == RATE / 2,
                  "a response's placeholder: the header's rate, channels "
                  "and length, no frames");
  wet(project, sample);
  render(project, b);
  DAW_PROJECT *dry = daw_project_new(RATE);
  wet(dry, NULL);
  static float out_c[FRAMES * 2];

  render(dry, out_c);
  DAW_TEST_ASSERT(!memcmp(b, out_c, sizeof b) && memcmp(a, b, sizeof a),
                  "loading: the convolver as with no response at all");
  float *frames;
  uint64_t count;
  DAW_AUDIO_INFO info;

  if (sample &&
      daw_audio_load_all(ir, &frames, &count, &info, err, sizeof err)) {
    daw_sample_ir_fill(sample, frames, count, info.rate, info.channels);
  }

  render(project, b);
  DAW_TEST_ASSERT(sample && !sample->loading && !memcmp(a, b, sizeof a),
                  "filled: the bits it renders loaded at once");
  daw_project_free(dry);
  daw_project_free(project);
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
    FILE *file = fopen(ir, "r+b");
    if (file) {
      fseek(file, 44, SEEK_SET);
      for (int i = 0; i < RATE / 2; i++) {
        const long value =
            lround(0.5 * exp(-i / 2000.0) * (i % 7 ? 1 : -1) * 32767);
        unsigned char x[2] = {(unsigned char)(value & 0xff),
                              (unsigned char)((value >> 8) & 0xff)};

        fwrite(x, 1, 2, file);
      }

      fclose(file);
    }
  }

  test_keymap();
  test_engine_renews();
  test_impulse();

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
