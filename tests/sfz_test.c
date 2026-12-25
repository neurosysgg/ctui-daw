/* src/import/sfz/sfz.c: the parser (headers and inheritance, #define,
 * #include, comments, note names, paths, the opcodes' units) and the
 * load (samples read once and shared, a sample's own loop, a missing
 * one counted) */

#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "import/sfz/sfz.h"
#include "wav_fixture.h"

static int parse(DAW_SFZ *sfz, const char *text) {
  char err[256];
  return daw_sfz_parse(sfz, text, strlen(text), NULL, NULL, err, sizeof err);
}

static void test_notes(void) {
  DAW_TEST_ASSERT(daw_sfz_note("c4") == 60 && daw_sfz_note("C4") == 60 &&
                      daw_sfz_note("c#4") == 61 && daw_sfz_note("db4") == 61 &&
                      daw_sfz_note("a4") == 69 && daw_sfz_note("c-1") == 0 &&
                      daw_sfz_note("g9") == 127 && daw_sfz_note("60") == 60,
                  "note names: c4 60, c#4 / db4 61, a4 69, c-1 0, g9 127");
  DAW_TEST_ASSERT(daw_sfz_note("h4") == -1 && daw_sfz_note("c") == -1 &&
                      daw_sfz_note("a9") == -1 && daw_sfz_note("200") == -1,
                  "not notes: h4, c, a9 (past 127), 200");
}

static void test_inherit(void) {
  DAW_SFZ sfz;
  int ok = parse(&sfz, "<control> default_path=Samples\\Piano\\\n"
                       "<global> volume=-6 ampeg_release=0.8 amp_veltrack=50\n"
                       "<group> lokey=c3 hikey=b3 pitch_keycenter=f#3\n"
                       "<region> sample=soft one.wav hivel=63\n"
                       "<region> sample=loud.wav lovel=64 pan=-50 tune=-12\n"
                       "<group> key=c5 trigger=release loop_mode=one_shot\n"
                       "<region> sample=rel.wav\n"
                       "<region> cutoff=500\n");

  DAW_TEST_ASSERT(ok && sfz.n_regions == 3, "three regions with a sample (%zu)",
                  sfz.n_regions);
  if (!ok || sfz.n_regions != 3) {
    return;
  }

  const DAW_REGION *a = &sfz.regions[0].r;
  const DAW_REGION *b = &sfz.regions[1].r;
  const DAW_REGION *c = &sfz.regions[2].r;

  DAW_TEST_ASSERT(
      !strcmp(sfz.regions[0].sample, "Samples/Piano/soft one.wav") &&
          !strcmp(sfz.regions[2].sample, "Samples/Piano/rel.wav"),
      "default_path before the sample, a path with a space, "
      "backslashes made slashes");
  DAW_TEST_ASSERT(a->lokey == 48 && a->hikey == 59 && a->root == 54 &&
                      a->hivel == 63 && a->lovel == 1 && a->volume == -6.0f &&
                      a->amp_veltrack == 0.5f,
                  "the group's keys and root, the global's volume and "
                  "veltrack, its own velocity");
  DAW_TEST_ASSERT(b->lovel == 64 && b->pan == -0.5f && b->tune == -12.0f &&
                      b->lokey == 48,
                  "the second: its own opcodes over the same group");
  DAW_TEST_ASSERT(c->lokey == 72 && c->hikey == 72 && c->root == 72 &&
                      c->trigger == DAW_TRIGGER_RELEASE &&
                      c->loop_mode == DAW_LOOP_ONE_SHOT && c->volume == -6.0f &&
                      sfz.regions[2].has_loop_mode,
                  "a new group: key=c5 sets the range and root, release "
                  "trigger, one-shot; the global still under it");
  DAW_TEST_ASSERT(sfz.release == 0.8f && sfz.attack < 0.0f && sfz.skipped == 2,
                  "ampeg_release from the first region; cutoff and the "
                  "sampleless region skipped (%zu)",
                  sfz.skipped);
  daw_sfz_free(&sfz);
}

static void test_text(void) {
  DAW_SFZ sfz;
  int ok =
      parse(&sfz, "// a comment\n"
                  "#define $ROOT 57\n"
                  "#define $ROOTB 59\n"
                  "/* a block\n"
                  "   over lines <region> sample=no.wav */\n"
                  "<region> sample=a.wav pitch_keycenter=$ROOTB // its root\n"
                  "loop_mode=loop_continuous loop_start=100 loop_end=199\n"
                  "offset=10 end=999 seq_length=3 seq_position=2\n"
                  "group=1 off_by=2 lorand=0.25 hirand=0.5 transpose=-3\n"
                  "<region>sample=b.wav key=$ROOT\r\n");

  DAW_TEST_ASSERT(ok && sfz.n_regions == 2,
                  "two regions, the commented one out");
  if (!ok || sfz.n_regions != 2) {
    return;
  }

  const DAW_REGION *a = &sfz.regions[0].r;
  const DAW_REGION *b = &sfz.regions[1].r;

  DAW_TEST_ASSERT(a->root == 59 && b->root == 57 && b->lokey == 57,
                  "$ROOTB isn't $ROOT then B: the longest define wins");
  DAW_TEST_ASSERT(a->loop_mode == DAW_LOOP_CONTINUOUS && a->loop_start == 100 &&
                      a->loop_end == 200 && a->offset == 10 && a->end == 1000,
                  "loops and ends inclusive in SFZ: [100, 200), up to 1000");
  DAW_TEST_ASSERT(a->seq_length == 3 && a->seq_position == 2 && a->group == 1 &&
                      a->off_by == 2 && a->lorand == 0.25f &&
                      a->hirand == 0.5f && a->transpose == -3,
                  "opcodes over several lines: round robin, chokes, random, "
                  "transpose");
  DAW_TEST_ASSERT(!strcmp(sfz.regions[1].sample, "b.wav"),
                  "a CR before the newline isn't the path's");
  daw_sfz_free(&sfz);

  char err[256];
  DAW_TEST_ASSERT(!daw_sfz_parse(&sfz, "<group> volume=3", 16, NULL, NULL, err,
                                 sizeof err) &&
                      strstr(err, "no regions"),
                  "no region: refused (%s)", err);
  DAW_TEST_ASSERT(!parse(&sfz, "") && !parse(&sfz, "<region>") &&
                      !parse(&sfz, "garbage = = <<< >"),
                  "empty, a region without a sample, garbage: refused");
  /* the fuzzer's hang: a vertical tab inside a value moved nothing */
  int vt = parse(&sfz, "<region> sample=a\vb.wav\f key=60\r\n");

  DAW_TEST_ASSERT(vt && sfz.n_regions == 1 && sfz.regions[0].r.root == 60,
                  "\\v and \\f in a line: read past, not a hang");
  if (vt) {
    daw_sfz_free(&sfz);
  }
}

static char *fake_include(void *user, const char *path) {
  (void)user;
  if (!strcmp(path, "map.sfz")) {
    return strdup("<region> sample=inc.wav key=62\n#include \"map.sfz\"\n");
  }

  return NULL;
}

static void test_include(void) {
  DAW_SFZ sfz;
  char err[256];
  const char *text =
      "<global> volume=-1\n#include \"map.sfz\"\n<region> sample=z.wav";
  int ok = daw_sfz_parse(&sfz, text, strlen(text), fake_include, NULL, err,
                         sizeof err);

  /* the include includes itself: nested to the limit, not forever */
  DAW_TEST_ASSERT(
      ok && sfz.n_regions == 9 && !strcmp(sfz.regions[0].sample, "inc.wav") &&
          sfz.regions[0].r.lokey == 62 && sfz.regions[0].r.volume == -1.0f &&
          !strcmp(sfz.regions[8].sample, "z.wav"),
      "#include in place (a file including itself stops at 8 "
      "deep): %zu regions",
      ok ? sfz.n_regions : 0);
  if (ok) {
    daw_sfz_free(&sfz);
  }
}

static char *twice(void *user, const char *path) {
  (void)user;
  (void)path;
  return strdup("<region> sample=x.wav\n#include \"a\"\n#include \"a\"\n"
                "#include \"a\"\n");
}

static void test_include_bomb(void) {
  DAW_SFZ sfz;
  char err[256];
  const char *text = "#include \"a\"\n";
  int ok =
      daw_sfz_parse(&sfz, text, strlen(text), twice, NULL, err, sizeof err);

  DAW_TEST_ASSERT(ok && sfz.n_regions == 256,
                  "a file including itself three times a line: 256 includes "
                  "in all, not 3^8 (%zu regions)",
                  ok ? sfz.n_regions : 0);
  if (ok) {
    daw_sfz_free(&sfz);
  }
}

static void test_load(void) {
  char dir[] = "/tmp/daw-sfz-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char path[512];
  char sub[512];

  snprintf(sub, sizeof sub, "%s/samples", dir);
  daw_os_mkdir(sub, 0755);
  snprintf(path, sizeof path, "%s/samples/a.wav", dir);
  fx_wav(path, 44100, 4410, 440.0, 0.5, -1);
  snprintf(path, sizeof path, "%s/inst.sfz", dir);
  FILE *file = fopen(path, "w");

  if (!file) {
    return;
  }

  fputs("<global> ampeg_attack=0.01 ampeg_sustain=50\n"
        "<region> sample=samples\\a.wav lokey=0 hikey=63 pitch_keycenter=a4\n"
        "<region> sample=samples/a.wav lokey=64 hikey=127\n"
        "<region> sample=samples/missing.wav\n",
        file);
  fclose(file);
  DAW_PROJECT *project = daw_project_new(48000);
  size_t missing = 0;
  char err[256];
  DAW_KEYMAP *keymap =
      daw_sfz_load(project, path, 0, &missing, err, sizeof err);

  DAW_TEST_ASSERT(keymap && keymap->n_regions == 2 && missing == 1 &&
                      project->n_samples == 1 &&
                      keymap->regions[0].sample == keymap->regions[1].sample,
                  "loaded: two regions on one sample read once, the missing "
                  "one counted");
  DAW_TEST_ASSERT(keymap && !strcmp(keymap->name, "inst") &&
                      keymap->regions[0].sample->frame_count == 4410 &&
                      keymap->regions[0].sample->rate == 44100 &&
                      keymap->attack == 0.01f && keymap->sustain == 0.5f &&
                      keymap->release < 0.0f,
                  "named after the file; the sample whole; the envelope asked "
                  "for");
  daw_project_free(project);
  project = daw_project_new(48000);
  snprintf(path, sizeof path, "%s/none.sfz", dir);
  DAW_TEST_ASSERT(!daw_sfz_load(project, path, 0, NULL, err, sizeof err),
                  "a missing file: refused (%s)", err);
  daw_project_free(project);
  snprintf(path, sizeof path, "%s/samples/a.wav", dir);
  unlink(path);
  snprintf(path, sizeof path, "%s/inst.sfz", dir);
  unlink(path);
  rmdir(sub);
  rmdir(dir);
}

int main(void) {
  test_notes();
  test_inherit();
  test_text();
  test_include();
  test_include_bomb();
  test_load();

  return daw_test_summary();
}
