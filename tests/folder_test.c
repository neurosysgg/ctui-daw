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
  DAW_FOLDER_NAME folder_name;
  daw_folder_name("Close Grand 10.wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "Close Grand") &&
                      folder_name.index == 10 && folder_name.layer < 0 &&
                      folder_name.rr < 0 && folder_name.note < 0,
                  "\"Close Grand 10\": the sound and an index");
  daw_folder_name("Kick 1 HQ Funk #3.wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "Kick 1 HQ Funk") &&
                      folder_name.layer == 3 && folder_name.index < 0,
                  "\"Kick 1 HQ Funk #3\": layer 3, the number inside the name");
  daw_folder_name("crash 1 v2 rr3.wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "crash") &&
                      folder_name.index == 1 && folder_name.layer == 2 &&
                      folder_name.rr == 3,
                  "\"crash 1 v2 rr3\": index 1, layer 2, turn 3");
  daw_folder_name("OSTR C1.wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "OSTR") && folder_name.note == 24,
                  "\"OSTR C1\": the note C1 (24, SFZ's spelling)");
  daw_folder_name("Acoustic Bass (3).wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "Acoustic Bass") &&
                      folder_name.index == 3,
                  "\"Acoustic Bass (3)\": index 3");
  daw_folder_name("hatclosed 10 soft.wav", &folder_name);
  DAW_TEST_ASSERT(
      !strcmp(folder_name.sound, "hatclosed") && folder_name.layer == 10 &&
          folder_name.index < 0,
      "\"hatclosed 10 soft\": the number before the dynamic a layer");
  daw_folder_name("crash1 03 soft.wav", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "crash1") &&
                      folder_name.layer == 3,
                  "\"crash1 03 soft\": layer 3");
  daw_folder_name("Pad_F#2_vel4.flac", &folder_name);
  DAW_TEST_ASSERT(!strcmp(folder_name.sound, "Pad") && folder_name.note == 42 &&
                      folder_name.layer == 4,
                  "\"Pad_F#2_vel4\": F#2 (42), layer 4");
  daw_folder_name("Bb-1 sub.wav", &folder_name);
  DAW_TEST_ASSERT(folder_name.note == 10 && !strcmp(folder_name.sound, "sub"),
                  "\"Bb-1 sub\": a negative octave");
}

static void test_gm(void) {
  unsigned char used[128] = {0};
  int note = daw_folder_gm_note("Kick 1", used);
  int note_at = daw_folder_gm_note("Kick 2", used);
  int sn = daw_folder_gm_note("Snare Hit", used);
  int rim = daw_folder_gm_note("Snare Rim", used);
  int side = daw_folder_gm_note("Snare Side", used);
  int ch = daw_folder_gm_note("HH Closed", used);
  int old_h = daw_folder_gm_note("HH Open", used);
  int ped = daw_folder_gm_note("hatpedal", used);
  int cr = daw_folder_gm_note("crash", used);
  int ride = daw_folder_gm_note("Ride", used);
  int what = daw_folder_gm_note("Laser zap", used);

  DAW_TEST_ASSERT(note == 36 && note_at == 35 && sn == 38 && rim == 40 &&
                      side == 37 && ch == 42 && old_h == 46 && ped == 44 &&
                      cr == 49 && ride == 51,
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
  daw_os_mkdir(path, 0755);
  snprintf(path, sizeof path, "%s/%s/%s", dir, sub, name);
  fx_wav(path, 44100, 44100 / 2, hz, level, root);
}

/* the region whose keys hold note */
static const DAW_REGION *at(const DAW_KEYMAP *keymap, int note, int velocity) {
  for (size_t i = 0; i < keymap->n_regions; i++) {
    const DAW_REGION *region = &keymap->regions[i];
    if (note >= region->lokey && note <= region->hikey &&
        velocity >= region->lovel && velocity <= region->hivel) {
      return region;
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

  DAW_PROJECT *project = daw_project_new(48000);
  DAW_FOLDER folder;
  char err[256];
  char path[512];
  snprintf(path, sizeof path, "%s/bass", dir);
  int ok = daw_folder_load(project, path, 0, &folder, err, sizeof err);
  DAW_TEST_ASSERT(ok && folder.kind == DAW_FOLDER_INSTRUMENT &&
                      folder.roots_from == 'y' && folder.map->n_regions == 5,
                  "one sound: an instrument, its roots by YIN");
  int roots = ok;

  for (int i = 0; ok && i < 5; i++) {
    const DAW_REGION *region = at(folder.map, NOTES[i], 100);
    roots &= region && region->root == NOTES[i];
  }

  DAW_TEST_ASSERT(roots, "each file on its own note: 28 33 35 40 47");
  const DAW_REGION *lo = ok ? at(folder.map, 0, 64) : NULL;
  const DAW_REGION *hi = ok ? at(folder.map, 127, 64) : NULL;
  const DAW_REGION *region = ok ? at(folder.map, 31, 64) : NULL;
  const DAW_REGION *m2 = ok ? at(folder.map, 30, 64) : NULL;

  DAW_TEST_ASSERT(lo && lo->root == 28 && hi && hi->root == 47 && region &&
                      region->root == 33 && m2 && m2->root == 28,
                  "every key covered, each root halfway to the next (30 to "
                  "28, 31 to 33)");
  daw_folder_free(&folder);

  /* velocity layers and turns on one note */
  wav("pad", "Pad v1 rr1.wav", fx_hz(57), -1, 0.2);
  wav("pad", "Pad v1 rr2.wav", fx_hz(57), -1, 0.2);
  wav("pad", "Pad v2 rr1.wav", fx_hz(57), -1, 0.6);
  wav("pad", "Pad v2 rr2.wav", fx_hz(57), -1, 0.6);
  snprintf(path, sizeof path, "%s/pad", dir);
  ok = daw_folder_load(project, path, 0, &folder, err, sizeof err);
  DAW_TEST_ASSERT(ok && folder.map->n_regions == 4, "four regions");
  int lay = ok;

  for (size_t i = 0; ok && i < 4; i++) {
    const DAW_REGION *this_region = &folder.map->regions[i];
    const char *text = strrchr(this_region->sample->path, '/') + 1;
    int v2 = strstr(text, "v2") != NULL;
    int t2 = strstr(text, "rr2") != NULL;

    lay &= this_region->root == 57 && this_region->lovel == (v2 ? 64 : 1) &&
           this_region->hivel == (v2 ? 127 : 63) &&
           this_region->seq_length == 2 &&
           (int)this_region->seq_position == (t2 ? 2 : 1);
  }

  DAW_TEST_ASSERT(lay, "two layers (1-63, 64-127), two turns each, on A2");
  daw_folder_free(&folder);

  /* smpl roots: used when they differ, distrusted when all alike */
  wav("smpl", "Organ (1).wav", fx_hz(40), 45, 0.5);
  wav("smpl", "Organ (2).wav", fx_hz(52), 50, 0.5);
  snprintf(path, sizeof path, "%s/smpl", dir);
  ok = daw_folder_load(project, path, 0, &folder, err, sizeof err);
  DAW_TEST_ASSERT(ok && folder.roots_from == 's' &&
                      at(folder.map, 45, 64)->root == 45 &&
                      at(folder.map, 50, 64)->root == 50,
                  "smpl chunks saying 45 and 50: theirs, over the pitch");
  daw_folder_free(&folder);
  wav("same", "x (1).wav", fx_hz(40), 60, 0.5);
  wav("same", "x (2).wav", fx_hz(52), 60, 0.5);
  snprintf(path, sizeof path, "%s/same", dir);
  ok = daw_folder_load(project, path, 0, &folder, err, sizeof err);
  DAW_TEST_ASSERT(
      ok && folder.roots_from == 'y' && at(folder.map, 40, 64)->root == 40 &&
          at(folder.map, 52, 64)->root == 52,
      "both saying 60: a writer's default, YIN's 40 and 52 instead");
  daw_folder_free(&folder);
  daw_project_free(project);
}

static void test_kit(void) {
  wav("kit", "Kick v1.wav", 0.0, -1, 0.3);
  wav("kit", "Kick v2.wav", 0.0, -1, 0.6);
  wav("kit", "Snare.wav", 0.0, -1, 0.5);
  wav("kit", "HH Open.wav", 0.0, -1, 0.5);
  wav("kit", "HH Closed.wav", 0.0, -1, 0.5);
  wav("kit", "notes.txt", 0.0, -1, 0.5); /* not audio by its name */
  DAW_PROJECT *project = daw_project_new(48000);
  DAW_FOLDER folder;
  char err[256];
  char path[512];
  snprintf(path, sizeof path, "%s/kit", dir);
  int ok = daw_folder_load(project, path, 0, &folder, err, sizeof err);
  DAW_TEST_ASSERT(ok && folder.kind == DAW_FOLDER_KIT && folder.n_pads == 4 &&
                      folder.files == 5,
                  "several sounds: a kit of 4 pads from 5 audio files");
  int notes[128] = {0};
  int kick_layers = 0;
  int oneshots = 1;

  for (size_t i = 0; ok && i < folder.n_pads; i++) {
    notes[folder.pads[i].note] = 1;
    if (!strcmp(folder.pads[i].map->name, "Kick")) {
      kick_layers = (int)folder.pads[i].map->n_regions;
    }

    for (size_t r = 0; r < folder.pads[i].map->n_regions; r++) {
      oneshots &=
          folder.pads[i].map->regions[r].loop_mode == DAW_LOOP_ONE_SHOT &&
          folder.pads[i].map->regions[r].root == 60;
    }
  }

  DAW_TEST_ASSERT(notes[36] && notes[38] && notes[42] && notes[46],
                  "on 36, 38, 42 and 46");
  DAW_TEST_ASSERT(kick_layers == 2 && oneshots,
                  "the kick's two layers; one-shots at C3 throughout");
  daw_folder_free(&folder);
  snprintf(path, sizeof path, "%s/nothing-here", dir);
  DAW_TEST_ASSERT(!daw_folder_load(project, path, 0, &folder, err, sizeof err),
                  "a missing folder: refused (%s)", err);
  daw_project_free(project);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }

  test_names();
  test_gm();
  test_instrument();
  test_kit();

  if (daw_test_rm_rf(dir) != 0) {
    printf("left %s\n", dir);
  }

  return daw_test_summary();
}
