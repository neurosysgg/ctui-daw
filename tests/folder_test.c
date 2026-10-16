/* src/import/folder.c: names read into tokens, General MIDI's drum
 * notes, an instrument's roots (YIN on synthetic notes, the smpl chunk,
 * a writer's default distrusted), key and velocity ranges, round robins,
 * a kit's pads */

#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "import/folder.h"
#include "wav_fixture.h"

static void test_names(void) {
  DAW_FOLDER_NAME n;
  daw_folder_name("Close Grand 10.wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "Close Grand") && n.index == 10 &&
                      n.layer < 0 && n.rr < 0 && n.note < 0,
                  "\"Close Grand 10\": the sound and an index");
  daw_folder_name("Kick 1 HQ Funk #3.wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "Kick 1 HQ Funk") && n.layer == 3 &&
                      n.index < 0,
                  "\"Kick 1 HQ Funk #3\": layer 3, the number inside the name");
  daw_folder_name("crash 1 v2 rr3.wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "crash") && n.index == 1 && n.layer == 2 &&
                      n.rr == 3,
                  "\"crash 1 v2 rr3\": index 1, layer 2, turn 3");
  daw_folder_name("OSTR C1.wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "OSTR") && n.note == 24,
                  "\"OSTR C1\": the note C1 (24, SFZ's spelling)");
  daw_folder_name("Acoustic Bass (3).wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "Acoustic Bass") && n.index == 3,
                  "\"Acoustic Bass (3)\": index 3");
  daw_folder_name("hatclosed 10 soft.wav", &n);
  DAW_TEST_ASSERT(
      !strcmp(n.sound, "hatclosed") && n.layer == 10 && n.index < 0,
      "\"hatclosed 10 soft\": the number before the dynamic a layer");
  daw_folder_name("crash1 03 soft.wav", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "crash1") && n.layer == 3,
                  "\"crash1 03 soft\": layer 3");
  daw_folder_name("Pad_F#2_vel4.flac", &n);
  DAW_TEST_ASSERT(!strcmp(n.sound, "Pad") && n.note == 42 && n.layer == 4,
                  "\"Pad_F#2_vel4\": F#2 (42), layer 4");
  daw_folder_name("Bb-1 sub.wav", &n);
  DAW_TEST_ASSERT(n.note == 10 && !strcmp(n.sound, "sub"),
                  "\"Bb-1 sub\": a negative octave");
}

static void test_gm(void) {
  unsigned char used[128] = {0};
  int k1 = daw_folder_gm_note("Kick 1", used);
  int k2 = daw_folder_gm_note("Kick 2", used);
  int sn = daw_folder_gm_note("Snare Hit", used);
  int rim = daw_folder_gm_note("Snare Rim", used);
  int side = daw_folder_gm_note("Snare Side", used);
  int ch = daw_folder_gm_note("HH Closed", used);
  int oh = daw_folder_gm_note("HH Open", used);
  int ped = daw_folder_gm_note("hatpedal", used);
  int cr = daw_folder_gm_note("crash", used);
  int ride = daw_folder_gm_note("Ride", used);
  int what = daw_folder_gm_note("Laser zap", used);
  DAW_TEST_ASSERT(k1 == 36 && k2 == 35 && sn == 38 && rim == 40 && side == 37 &&
                      ch == 42 && oh == 46 && ped == 44 && cr == 49 &&
                      ride == 51,
                  "General MIDI: kicks 36 35, snare 38, rim 40, side 37, hats "
                  "42 46 44, crash 49, ride 51");
  DAW_TEST_ASSERT(what == 39, "a sound of no kind: the first free from 36 (%d)",
                  what);
}

static char dir[] = "/tmp/daw-folder-XXXXXX";

static void wav(const char *sub, const char *name, double hz, int root,
                double level) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s", dir, sub);
  mkdir(path, 0755);
  snprintf(path, sizeof path, "%s/%s/%s", dir, sub, name);
  fx_wav(path, 44100, 44100 / 2, hz, level, root);
}

/* the region whose keys hold note */
static const DAW_REGION *at(const DAW_KEYMAP *k, int note, int vel) {
  for (size_t i = 0; i < k->n_regions; i++) {
    const DAW_REGION *r = &k->regions[i];
    if (note >= r->lokey && note <= r->hikey && vel >= r->lovel &&
        vel <= r->hivel) {
      return r;
    }
  }
  return NULL;
}

static void test_instrument(void) {
  /* a bass in uneven steps, numbered: the numbers are the order, YIN
   * the pitch */
  static const int NOTES[] = {28, 33, 35, 40, 47};
  for (int i = 0; i < 5; i++) {
    char name[64];
    snprintf(name, sizeof name, "Bass (%d).wav", i + 1);
    wav("bass", name, fx_hz(NOTES[i]), -1, 0.5);
  }
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_FOLDER f;
  char err[256], path[512];
  snprintf(path, sizeof path, "%s/bass", dir);
  int ok = daw_folder_load(p, path, 0, &f, err, sizeof err);
  DAW_TEST_ASSERT(ok && f.kind == DAW_FOLDER_INSTRUMENT &&
                      f.roots_from == 'y' && f.map->n_regions == 5,
                  "one sound: an instrument, its roots by YIN");
  int roots = ok;
  for (int i = 0; ok && i < 5; i++) {
    const DAW_REGION *r = at(f.map, NOTES[i], 100);
    roots &= r && r->root == NOTES[i];
  }
  DAW_TEST_ASSERT(roots, "each file on its own note: 28 33 35 40 47");
  const DAW_REGION *lo = ok ? at(f.map, 0, 64) : NULL,
                   *hi = ok ? at(f.map, 127, 64) : NULL;
  const DAW_REGION *m = ok ? at(f.map, 31, 64) : NULL,
                   *m2 = ok ? at(f.map, 30, 64) : NULL;
  DAW_TEST_ASSERT(lo && lo->root == 28 && hi && hi->root == 47 && m &&
                      m->root == 33 && m2 && m2->root == 28,
                  "every key covered, each root halfway to the next (30 to "
                  "28, 31 to 33)");
  daw_folder_free(&f);

  /* velocity layers and turns on one note */
  wav("pad", "Pad v1 rr1.wav", fx_hz(57), -1, 0.2);
  wav("pad", "Pad v1 rr2.wav", fx_hz(57), -1, 0.2);
  wav("pad", "Pad v2 rr1.wav", fx_hz(57), -1, 0.6);
  wav("pad", "Pad v2 rr2.wav", fx_hz(57), -1, 0.6);
  snprintf(path, sizeof path, "%s/pad", dir);
  ok = daw_folder_load(p, path, 0, &f, err, sizeof err);
  DAW_TEST_ASSERT(ok && f.map->n_regions == 4, "four regions");
  int lay = ok;
  for (size_t i = 0; ok && i < 4; i++) {
    const DAW_REGION *r = &f.map->regions[i];
    const char *b = strrchr(r->sample->path, '/') + 1;
    int v2 = strstr(b, "v2") != NULL, t2 = strstr(b, "rr2") != NULL;
    lay &= r->root == 57 && r->lovel == (v2 ? 64 : 1) &&
           r->hivel == (v2 ? 127 : 63) && r->seq_length == 2 &&
           (int)r->seq_position == (t2 ? 2 : 1);
  }
  DAW_TEST_ASSERT(lay, "two layers (1-63, 64-127), two turns each, on A2");
  daw_folder_free(&f);

  /* smpl roots: used when they differ, distrusted when all alike */
  wav("smpl", "Organ (1).wav", fx_hz(40), 45, 0.5);
  wav("smpl", "Organ (2).wav", fx_hz(52), 50, 0.5);
  snprintf(path, sizeof path, "%s/smpl", dir);
  ok = daw_folder_load(p, path, 0, &f, err, sizeof err);
  DAW_TEST_ASSERT(ok && f.roots_from == 's' && at(f.map, 45, 64)->root == 45 &&
                      at(f.map, 50, 64)->root == 50,
                  "smpl chunks saying 45 and 50: theirs, over the pitch");
  daw_folder_free(&f);
  wav("same", "x (1).wav", fx_hz(40), 60, 0.5);
  wav("same", "x (2).wav", fx_hz(52), 60, 0.5);
  snprintf(path, sizeof path, "%s/same", dir);
  ok = daw_folder_load(p, path, 0, &f, err, sizeof err);
  DAW_TEST_ASSERT(
      ok && f.roots_from == 'y' && at(f.map, 40, 64)->root == 40 &&
          at(f.map, 52, 64)->root == 52,
      "both saying 60: a writer's default, YIN's 40 and 52 instead");
  daw_folder_free(&f);
  daw_project_free(p);
}

static void test_kit(void) {
  wav("kit", "Kick v1.wav", 0.0, -1, 0.3);
  wav("kit", "Kick v2.wav", 0.0, -1, 0.6);
  wav("kit", "Snare.wav", 0.0, -1, 0.5);
  wav("kit", "HH Open.wav", 0.0, -1, 0.5);
  wav("kit", "HH Closed.wav", 0.0, -1, 0.5);
  wav("kit", "notes.txt", 0.0, -1, 0.5); /* not audio by its name */
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_FOLDER f;
  char err[256], path[512];
  snprintf(path, sizeof path, "%s/kit", dir);
  int ok = daw_folder_load(p, path, 0, &f, err, sizeof err);
  DAW_TEST_ASSERT(ok && f.kind == DAW_FOLDER_KIT && f.n_pads == 4 &&
                      f.files == 5,
                  "several sounds: a kit of 4 pads from 5 audio files");
  int notes[128] = {0}, kick_layers = 0, oneshots = 1;
  for (size_t i = 0; ok && i < f.n_pads; i++) {
    notes[f.pads[i].note] = 1;
    if (!strcmp(f.pads[i].map->name, "Kick")) {
      kick_layers = (int)f.pads[i].map->n_regions;
    }
    for (size_t r = 0; r < f.pads[i].map->n_regions; r++) {
      oneshots &= f.pads[i].map->regions[r].loop_mode == DAW_LOOP_ONE_SHOT &&
                  f.pads[i].map->regions[r].root == 60;
    }
  }
  DAW_TEST_ASSERT(notes[36] && notes[38] && notes[42] && notes[46],
                  "on 36, 38, 42 and 46");
  DAW_TEST_ASSERT(kick_layers == 2 && oneshots,
                  "the kick's two layers; one-shots at C3 throughout");
  daw_folder_free(&f);
  snprintf(path, sizeof path, "%s/nothing-here", dir);
  DAW_TEST_ASSERT(!daw_folder_load(p, path, 0, &f, err, sizeof err),
                  "a missing folder: refused (%s)", err);
  daw_project_free(p);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  test_names();
  test_gm();
  test_instrument();
  test_kit();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    printf("left %s\n", dir);
  }
  return daw_test_summary();
}
