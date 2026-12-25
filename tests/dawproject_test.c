/* .dawproject import (import/dawproject/dawproject.h, zip.h; d3e): project.xml
 * into the model -- the tempo and its changes, groups, the master, the mixer,
 * the devices and the placeholders, clips nested, looped, cut to their
 * windows, in beats and in seconds, audio placed by its playStart and its
 * warps, DawVert's faults survived and everything left counted in the
 * report -- the zip read (stored, deflated, zip64, a bad CRC, names that
 * would climb out), and a whole file imported, its audio converted. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/deflate.h"
#include "daw_test.h"
#include "engine/automation.h"
#include "engine/clips.h"
#include "engine/model.h"
#include "import/dawproject/dawproject.h"
#include "import/project.h"
#include "import/zip.h"
#include "wav_fixture.h"
#include "zip_write.h"

#define RATE 48000

static char dir[] = "/tmp/daw-dawproject-XXXXXX";

/* --- the parser alone, its files faked --------------------------------- */

/* every audio file a mono second at the project's rate, named by path */
static DAW_SAMPLE *fake_sample(void *user, DAW_PROJECT *project,
                               const char *path, int external, char *err,
                               size_t errlen) {
  (void)user;
  (void)external;

  if (strstr(path, "missing")) {
    snprintf(err, errlen, "not in the file");
    return NULL;
  }

  for (size_t i = 0; i < project->n_samples; i++) {
    if (!strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  float *x = calloc(RATE, sizeof(float));
  DAW_SAMPLE *sample = daw_sample_add(project, path, x, RATE, RATE, 1);

  if (sample) {
    sample->total = RATE;
  }

  return sample;
}

static char *fake_state(void *user, const char *path, int external) {
  (void)user;
  (void)external;
  char *buf = malloc(strlen(path) + 7);

  sprintf(buf, "STATE:%s", path);
  return buf;
}

static const DAW_DP_FILES FAKE = {fake_sample, fake_state, NULL};

static const char *FULL =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Project version=\"1.0\">\n"
    " <Application name=\"Test\" version=\"1\"/>\n"
    " <Transport>\n"
    "  <Tempo unit=\"bpm\" value=\"150\"/>\n"
    "  <TimeSignature numerator=\"3\" denominator=\"4\"/>\n"
    " </Transport>\n"
    " <Structure>\n"
    "  <Track id=\"g\" name=\"Drums &amp; Bass\" contentType=\"tracks\">\n"
    "   <Channel id=\"gc\" role=\"master\" destination=\"mc\">\n"
    "    <Volume unit=\"decibel\" value=\"-6.0206\"/>\n"
    "   </Channel>\n"
    "   <Track id=\"k\" name=\"Kick\" contentType=\"notes\" "
    "color=\"#D9B84A\">\n"
    "    <Channel id=\"kc\" role=\"regular\" destination=\"gc\">\n"
    "     <Volume unit=\"linear\" value=\"0.5\"/>\n"
    "     <Pan unit=\"normalized\" value=\"0.25\"/>\n"
    "     <Mute value=\"true\"/>\n"
    "     <Devices>\n"
    "      <Vst3Plugin deviceName=\"Serum 2\" deviceID=\"ABCDEF\" "
    "deviceVendor=\"Xfer\" deviceRole=\"instrument\">\n"
    "       <State path=\"plugins/serum.vstpreset\"/>\n"
    "      </Vst3Plugin>\n"
    "      <Equalizer>\n"
    "       <Band type=\"highPass\" order=\"4\"><Freq unit=\"hertz\" "
    "value=\"40\"/><Q value=\"0.7\"/></Band>\n"
    "       <Band type=\"bell\"><Freq unit=\"hertz\" value=\"1000\"/>"
    "<Gain unit=\"decibel\" value=\"-3\"/><Q value=\"2\"/>"
    "<Enabled value=\"false\"/></Band>\n"
    "      </Equalizer>\n"
    "      <Compressor><Threshold unit=\"decibel\" value=\"-20\"/>"
    "<Ratio unit=\"percent\" value=\"75\"/><Attack unit=\"seconds\" "
    "value=\"0.01\"/><Release unit=\"seconds\" value=\"0.2\"/>"
    "<Enabled value=\"false\"/></Compressor>\n"
    "     </Devices>\n"
    "    </Channel>\n"
    "   </Track>\n"
    "  </Track>\n"
    "  <Track id=\"a\" name=\"Vox\" contentType=\"audio\">\n"
    "   <Channel id=\"ac\"><Limiter><Threshold unit=\"decibel\" "
    "value=\"-1\"/></Limiter><Sends><Send destination=\"x\"/></Sends>"
    "</Channel>\n"
    "  </Track>\n"
    "  <Track id=\"m\" name=\"Master\" contentType=\"audio notes\">\n"
    "   <Channel id=\"mc\" role=\"master\"><Volume unit=\"linear\" "
    "value=\"0.8\"/><NoiseGate><Threshold unit=\"decibel\" value=\"-50\"/>"
    "<Range unit=\"decibel\" value=\"-40\"/></NoiseGate></Channel>\n"
    "  </Track>\n"
    " </Structure>\n"
    " <Arrangement id=\"arr\">\n"
    "  <TempoAutomation unit=\"bpm\"><RealPoint time=\"8\" value=\"100\" "
    "interpolation=\"hold\"/></TempoAutomation>\n"
    "  <Markers><Marker time=\"4\" name=\"Drop\"/><Marker time=\"0\" "
    "name=\"Intro\"/></Markers>\n"
    "  <Lanes timeUnit=\"beats\">\n"
    "   <Lanes track=\"k\">\n"
    "    <Clips>\n"
    "     <Clip time=\"4\" duration=\"4\" playStart=\"1\">\n"
    "      <Notes>\n"
    "       <Note time=\"0\" duration=\"1\" key=\"36\" vel=\"1\"/>\n"
    "       <Note time=\"1\" duration=\"0.5\" key=\"38\" vel=\"0.5\"/>\n"
    "       <Note time=\"4.5\" duration=\"2\" key=\"40\" vel=\"0.25\">"
    "<Points><Target expression=\"pitchBend\"/><RealPoint time=\"0\" "
    "value=\"1\"/></Points></Note>\n"
    "       <Note time=\"6\" duration=\"1\" key=\"41\" vel=\"1\"/>\n"
    "      </Notes>\n"
    "     </Clip>\n"
    "     <Clip time=\"12\" duration=\"5\" loopStart=\"0\" loopEnd=\"2\">\n"
    "      <Notes><Note time=\"0\" duration=\"1\" key=\"60\" vel=\"1\"/>"
    "<Note time=\"1.5\" duration=\"1\" key=\"62\" vel=\"1\"/></Notes>\n"
    "     </Clip>\n"
    "     <Clip time=\"20\" duration=\"4\">\n"
    "      <Clips><Clip time=\"1\" duration=\"2\">\n"
    "       <Notes><Note time=\"0\" duration=\"1\" key=\"50\" vel=\"1\"/>"
    "<Note time=\"2\" duration=\"1\" key=\"51\" vel=\"1\"/></Notes>\n"
    "      </Clip></Clips>\n"
    "     </Clip>\n"
    "    </Clips>\n"
    "    <Points><Target parameter=\"kc-vol\"/><RealPoint time=\"0\" "
    "value=\"0.5\"/></Points>\n"
    "   </Lanes>\n"
    "   <Lanes track=\"a\">\n"
    "    <Clips>\n"
    "     <Clip time=\"2\" duration=\"2\" playStart=\"0.5\" "
    "contentTimeUnit=\"seconds\" fadeTimeUnit=\"seconds\" "
    "fadeInTime=\"0.1\">\n"
    "      <Lanes>\n"
    "       <Audio channels=\"1\" sampleRate=\"48000\" duration=\"1\">"
    "<File path=\"audio/vox.wav\"/></Audio>\n"
    "       <Points unit=\"linear\"><Target expression=\"gain\"/>"
    "<RealPoint time=\"0\" value=\"0.5\"/></Points>\n"
    "      </Lanes>\n"
    "     </Clip>\n"
    "     <Clip time=\"6\" duration=\"1\"><Audio><File "
    "path=\"audio/missing.wav\"/></Audio></Clip>\n"
    "    </Clips>\n"
    "   </Lanes>\n"
    "   <Lanes track=\"m\"><Clips/></Lanes>\n"
    "  </Lanes>\n"
    " </Arrangement>\n"
    " <Scenes><Scene id=\"s1\"/></Scenes>\n"
    "</Project>\n";

static int near(double a, double b, double eps) { return fabs(a - b) <= eps; }

static float get(const DAW_DEVICE *device, const char *name) {
  for (uint32_t i = 0; i < device->type->n_params; i++) {
    if (!strcmp(device->type->params[i].name, name)) {
      return device->params[i];
    }
  }

  return NAN;
}

static int note_is(const DAW_CLIP *clip, size_t i, int64_t start, int64_t len,
                   int pitch) {
  return i < clip->n_notes && clip->notes[i].start == start &&
         clip->notes[i].length == len && clip->notes[i].pitch == pitch;
}

static void test_full(void) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(FULL, strlen(FULL), RATE, &FAKE,
                                              &report, err, sizeof err);

  DAW_TEST_ASSERT(project && report, "a project parsed (%s)",
                  project ? "" : err);
  if (!project) {
    return;
  }

  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  DAW_TEST_ASSERT(tempo_map->n == 2 && tempo_map->segs[0].beats_per_bar == 3 &&
                      daw_tempo_map_frame(tempo_map, DAW_PPQN) ==
                          RATE * 60 / 150 &&
                      tempo_map->segs[1].tick == 8 * DAW_PPQN &&
                      tempo_map->segs[1].beats_per_bar == 3 &&
                      daw_tempo_map_frame(tempo_map, 9 * DAW_PPQN) -
                              daw_tempo_map_frame(tempo_map, 8 * DAW_PPQN) ==
                          RATE * 60 / 100,
                  "150 BPM in 3/4, 100 from beat 8 on (its bar kept)");
  DAW_TEST_ASSERT(project->n_markers == 2 && project->markers[0].tick == 0 &&
                      !strcmp(project->markers[0].name, "Intro") &&
                      project->markers[1].tick == 4 * DAW_PPQN &&
                      !strcmp(project->markers[1].name, "Drop"),
                  "markers in order");

  DAW_TEST_ASSERT(project->n_tracks == 3,
                  "three tracks, the master apart (%zu)", project->n_tracks);
  if (project->n_tracks != 3) {
    daw_project_free(project);
    free(report);
    return;
  }

  const DAW_TRACK *group = project->tracks[0];
  const DAW_TRACK *track = project->tracks[1];
  const DAW_TRACK *other_track = project->tracks[2];

  DAW_TEST_ASSERT(track->color == (0xd9b84au | DAW_COLOR_SET) && !group->color,
                  "a track's colour (#rrggbb), none where none's said");
  DAW_TEST_ASSERT(
      group->kind == DAW_TRACK_GROUP && !strcmp(group->name, "Drums & Bass") &&
          near(group->chain.mixer.volume, 0.5, 1e-4) &&
          track->kind == DAW_TRACK_MIDI && track->parent == 0 &&
          other_track->kind == DAW_TRACK_AUDIO && other_track->parent == -1,
      "a group (its name's entity decoded, -6 dB) holding a "
      "MIDI track; an audio track at the top");
  DAW_TEST_ASSERT(near(track->chain.mixer.volume, 0.5, 1e-6) &&
                      near(track->chain.mixer.pan, -0.5, 1e-6) &&
                      track->chain.mixer.mute,
                  "linear volume, normalized pan, mute");
  DAW_TEST_ASSERT(
      near(project->master.mixer.volume, 0.8, 1e-6) &&
          project->master.n_devices == 1 &&
          !strcmp(project->master.devices[0]->type->id, "daw.gate") &&
          near(get(project->master.devices[0], "threshold"), -50, 1e-4) &&
          near(get(project->master.devices[0], "floor"), -40, 1e-4),
      "the master: its volume, a NoiseGate as daw.gate");

  DAW_TEST_ASSERT(track->chain.n_devices == 3, "the kick's three devices");
  if (track->chain.n_devices == 3) {
    const DAW_DEVICE *pl = track->chain.devices[0];
    const DAW_DEVICE *eq = track->chain.devices[1];
    const DAW_DEVICE *co = track->chain.devices[2];
    const DAW_PLUGIN *info = pl->data;

    DAW_TEST_ASSERT(!strcmp(pl->type->id, "daw.missing_instrument") && info &&
                        !strcmp(info->format, "vst3") &&
                        !strcmp(info->name, "Serum 2") &&
                        !strcmp(info->vendor, "Xfer") &&
                        !strcmp(info->id, "ABCDEF") && info->state &&
                        !strcmp(info->state, "STATE:plugins/serum.vstpreset"),
                    "a VST3 instrument as a placeholder, its state kept");
    DAW_TEST_ASSERT(
        !strcmp(eq->type->id, "daw.eq8") && get(eq, "band1 on") == 1 &&
            get(eq, "band1 shape") == 0 &&
            near(get(eq, "band1 freq"), 40, 1e-3) && get(eq, "band2 on") == 0 &&
            get(eq, "band2 shape") == 3 &&
            near(get(eq, "band2 gain"), -3, 1e-4) &&
            near(get(eq, "band2 q"), 2, 1e-4) && get(eq, "band3 on") == 0,
        "an Equalizer as Parametric EQ: a 24 dB/oct high pass as a "
        "48 cut, a bell switched off, the rest off");
    DAW_TEST_ASSERT(!strcmp(co->type->id, "daw.compressor") && co->bypass &&
                        near(get(co, "threshold"), -20, 1e-4) &&
                        near(get(co, "ratio"), 4, 1e-4) &&
                        near(get(co, "attack"), 10, 1e-3) &&
                        near(get(co, "release"), 200, 1e-3),
                    "a Compressor: 75 %% as 4:1, seconds as ms, disabled "
                    "as bypassed");
  }

  DAW_TEST_ASSERT(
      other_track->chain.n_devices == 1 &&
          !strcmp(other_track->chain.devices[0]->type->id, "daw.limiter") &&
          near(get(other_track->chain.devices[0], "ceiling"), -1, 1e-4),
      "a Limiter's threshold as its ceiling");

  DAW_TEST_ASSERT(track->n_clips == 3, "the kick's three clips (%zu)",
                  track->n_clips);
  if (track->n_clips == 3) {
    const DAW_CLIP *c0 = track->clips[0];
    const DAW_CLIP *c1 = track->clips[1];
    const DAW_CLIP *c2 = track->clips[2];

    DAW_TEST_ASSERT(c0->start == 4 * DAW_PPQN && c0->length == 4 * DAW_PPQN &&
                        c0->n_notes == 2 && note_is(c0, 0, 0, 480, 38) &&
                        near(c0->notes[0].velocity, 0.5, 1e-6) &&
                        note_is(c0, 1, 3360, 480, 40),
                    "playStart 1: the note before it gone, the next at the "
                    "clip's start, one cut at its end, one past it gone");
    DAW_TEST_ASSERT(
        c1->start == 12 * DAW_PPQN && c1->n_notes == 5 &&
            note_is(c1, 0, 0, 960, 60) && note_is(c1, 1, 1440, 480, 62) &&
            note_is(c1, 2, 1920, 960, 60) && note_is(c1, 3, 3360, 480, 62) &&
            note_is(c1, 4, 3840, 960, 60),
        "a 2-beat loop unrolled over 5 beats, notes cut at the "
        "loop's end and the clip's");
    DAW_TEST_ASSERT(c2->start == 20 * DAW_PPQN && c2->length == 4 * DAW_PPQN &&
                        c2->n_notes == 1 && note_is(c2, 0, 960, 960, 50),
                    "a clip inside a clip: its notes in the outer one, "
                    "only those in its own window");
  }

  DAW_TEST_ASSERT(other_track->n_clips == 1,
                  "one audio clip (the missing one isn't)");
  if (other_track->n_clips == 1) {
    const DAW_CLIP *clip = other_track->clips[0];
    /* 150 BPM: 20 frames a tick; playStart 0.5 s = 24000 frames */
    DAW_TEST_ASSERT(clip->sample && clip->start == 2 * DAW_PPQN &&
                        clip->length == 3120 - 1920 && clip->offset == 24000 &&
                        near(clip->gain, -6.0206, 1e-3) &&
                        clip->fade_in == 4800,
                    "audio in seconds: from its playStart, cut at its "
                    "file's end, its gain and fade");
  }

  DAW_TEST_ASSERT(project->length == 24 * DAW_PPQN,
                  "the song to its last clip");
  const char *want[] = {"sends to something other than a return track",
                        "Kick: automation (kc-vol): not imported",
                        "per-note expressions (pitchBend): not imported",
                        "audio/missing.wav: not in the file",
                        "scenes (the session view): not imported",
                        "vst3 plugins: played if installed here"};

  for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
    DAW_TEST_ASSERT(strstr(report, want[i]), "reported: %s", want[i]);
  }

  DAW_TEST_ASSERT(!strstr(report, "master"),
                  "the master's empty lanes aren't reported");
  daw_project_free(project);
  free(report);
}

/* DawVert's (flp2bitwig's) output: a signature over 0, a clip playing
 * from before its content, a stretched clip, one millions of beats long,
 * an unnamed track */
static const char *DAWVERT =
    "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
    "<TimeSignature denominator=\"0\" numerator=\"4\"/></Transport>"
    "<Structure><Track contentType=\"audio\" id=\"t\"><Channel "
    "role=\"regular\" destination=\"masterchannel\" id=\"tc\"/></Track>"
    "</Structure><Arrangement><Lanes timeUnit=\"beats\"><Lanes track=\"t\">"
    "<Clips><Clip time=\"8\" duration=\"2\" playStart=\"-9831.25\">"
    "<Clips><Clip time=\"0\" duration=\"5898752.0\" contentTimeUnit=\"beats\">"
    "<Lanes><Warps contentTimeUnit=\"seconds\" timeUnit=\"beats\">"
    "<Audio><File path=\"audio/cowbell.wav\"/></Audio>"
    "<Warp time=\"0\" contentTime=\"0\"/><Warp time=\"5898752.0\" "
    "contentTime=\"0.6\"/></Warps></Lanes></Clip></Clips></Clip></Clips>"
    "</Lanes></Lanes></Arrangement></Project>";

static void test_meter(void) {
  static const char *DOC =
      "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
      "<TimeSignature numerator=\"6\" denominator=\"8\"/></Transport>"
      "<Structure/><Arrangement><Lanes timeUnit=\"beats\"/>"
      "<TimeSignatureAutomation><TimeSignaturePoint time=\"6\" "
      "numerator=\"7\" denominator=\"3\"/></TimeSignatureAutomation>"
      "</Arrangement></Project>";
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(DOC, strlen(DOC), RATE, &FAKE,
                                              &report, err, sizeof err);

  DAW_TEST_ASSERT(project && project->tempo.n == 2 &&
                      project->tempo.segs[0].beats_per_bar == 6 &&
                      project->tempo.segs[0].beat_unit == 8 &&
                      project->tempo.segs[1].beat_unit == 4,
                  "6/8 kept; 7/3 isn't a meter: a bar of its quarters");
  free(report);
  daw_project_free(project);
  /* the fuzzer's: a numerator past any unsigned (UB under SAN=1 once) */
  static const char *HUGE_TS =
      "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
      "<TimeSignature numerator=\"6.66667e62\" denominator=\"1e40\"/>"
      "</Transport><Structure/></Project>";

  report = NULL;
  project = daw_dawproject_parse(HUGE_TS, strlen(HUGE_TS), RATE, &FAKE, &report,
                                 err, sizeof err);
  DAW_TEST_ASSERT(project && project->tempo.segs[0].beats_per_bar == 4 &&
                      project->tempo.segs[0].beat_unit == 4,
                  "a signature out of every range: 4/4");
  free(report);
  daw_project_free(project);
  /* a linear tempo point ramps to the next; a meter change inside the
   * ramp is a point of it, at the line's tempo there */
  static const char *RAMP =
      "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
      "</Transport><Structure/><Arrangement><Lanes timeUnit=\"beats\"/>"
      "<TempoAutomation unit=\"bpm\"><RealPoint time=\"0\" value=\"120\" "
      "interpolation=\"linear\"/><RealPoint time=\"16\" value=\"60\" "
      "interpolation=\"hold\"/></TempoAutomation>"
      "<TimeSignatureAutomation><TimeSignaturePoint time=\"8\" "
      "numerator=\"3\" denominator=\"4\"/></TimeSignatureAutomation>"
      "</Arrangement></Project>";

  report = NULL;
  project = daw_dawproject_parse(RAMP, strlen(RAMP), RATE, &FAKE, &report, err,
                                 sizeof err);
  const DAW_TEMPO_SEG *a = project ? project->tempo.segs : NULL;
  const DAW_TEMPO_SEG *b = a ? daw_tempo_map_next(&project->tempo, a) : NULL;
  const DAW_TEMPO_SEG *c = b ? daw_tempo_map_next(&project->tempo, b) : NULL;

  DAW_TEST_ASSERT(c && a->ramp && b->ramp && !c->ramp &&
                      b->tick == 8 * DAW_PPQN && b->beats_per_bar == 3 &&
                      daw_tempo_bpm_milli(b->rate, RATE) == 90000 &&
                      daw_tempo_bpm_milli(c->rate, RATE) == 60000 &&
                      !daw_tempo_map_next(&project->tempo, c) &&
                      project->tempo.n == 3 + 16 * DAW_PPQN / DAW_TEMPO_STEP &&
                      (!report || !strstr(report, "ramp")),
                  "120 -> 60 linear: ramps; the 3/4 inside one at 90");
  free(report);
  daw_project_free(project);
}

static void test_dawvert(void) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(DAWVERT, strlen(DAWVERT), RATE,
                                              &FAKE, &report, err, sizeof err);

  DAW_TEST_ASSERT(project && project->n_tracks == 1 &&
                      project->tempo.segs[0].beats_per_bar == 4,
                  "DawVert's output read; /0 as /4");
  if (!project) {
    return;
  }

  const DAW_TRACK *track = project->tracks[0];
  DAW_TEST_ASSERT(!strcmp(track->name, "Audio 1"), "an unnamed track numbered");
  /* 120 BPM: 25 frames a tick; the file is a second = 1920 ticks, but the
   * outer window is 2 beats */
  DAW_TEST_ASSERT(track->n_clips == 1 &&
                      track->clips[0]->start == 8 * DAW_PPQN &&
                      track->clips[0]->length == 2 * DAW_PPQN &&
                      track->clips[0]->offset == 0,
                  "a negative playStart from the content's start; the "
                  "stretch played at the file's own speed in the window");
  DAW_TEST_ASSERT(strstr(report, "over 0: taken as /4") &&
                      strstr(report, "from before their content") &&
                      strstr(report, "too far from their file's speed"),
                  "all three reported");
  daw_project_free(project);
  free(report);
}

/* d7c: warps as warped clips -- two a BPM (an odd one after them
 * dropped), three markers too, two within the tolerance of the tempo
 * its BPM; the source's algorithm reported when it kept pitch */
static const char *WARPS =
    "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
    "</Transport><Structure>"
    "<Track contentType=\"audio\" name=\"A\" id=\"a\"/>"
    "<Track contentType=\"audio\" name=\"B\" id=\"b\"/>"
    "<Track contentType=\"audio\" name=\"C\" id=\"c\"/></Structure>"
    "<Arrangement><Lanes timeUnit=\"beats\">"
    "<Lanes track=\"a\"><Clips><Clip time=\"4\" duration=\"8\">"
    "<Warps contentTimeUnit=\"seconds\"><Audio><File path=\"a.wav\"/>"
    "</Audio><Warp time=\"0\" contentTime=\"0\"/><Warp time=\"2\" "
    "contentTime=\"0.5\"/><Warp time=\"2.5\" contentTime=\"0.1\"/>"
    "</Warps></Clip></Clips></Lanes>"
    "<Lanes track=\"b\"><Clips><Clip time=\"4\" duration=\"4\">"
    "<Warps contentTimeUnit=\"seconds\"><Audio algorithm=\"stretch\">"
    "<File path=\"b.wav\"/></Audio><Warp time=\"0\" contentTime=\"0\"/>"
    "<Warp time=\"1\" contentTime=\"0.5\"/><Warp time=\"3\" "
    "contentTime=\"0.75\"/></Warps></Clip></Clips></Lanes>"
    "<Lanes track=\"c\"><Clips><Clip time=\"0\" duration=\"2\">"
    "<Warps contentTimeUnit=\"seconds\"><Audio algorithm=\"repitch\">"
    "<File path=\"c.wav\"/></Audio><Warp time=\"-1\" contentTime=\"0\"/>"
    "<Warp time=\"1\" contentTime=\"1.002\"/></Warps></Clip></Clips>"
    "</Lanes></Lanes></Arrangement></Project>";

static void test_warps(void) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(WARPS, strlen(WARPS), RATE, &FAKE,
                                              &report, err, sizeof err);

  DAW_TEST_ASSERT(project && project->n_tracks == 3, "read (%s)",
                  project ? "" : err);
  if (!project) {
    return;
  }

  const DAW_CLIP *clip_a =
      project->tracks[0]->n_clips ? project->tracks[0]->clips[0] : NULL;
  const DAW_CLIP *clip_b =
      project->tracks[1]->n_clips ? project->tracks[1]->clips[0] : NULL;
  const DAW_CLIP *clip_c =
      project->tracks[2]->n_clips ? project->tracks[2]->clips[0] : NULL;

  /* half a second over two beats (a second at 120): 240 BPM; the second
   * of the file runs out four beats in */
  DAW_TEST_ASSERT(clip_a && clip_a->warp && clip_a->bpm_milli == 240000 &&
                      !clip_a->n_markers && clip_a->start == 4 * DAW_PPQN &&
                      clip_a->length == 4 * DAW_PPQN && clip_a->offset == 0,
                  "two warps: its BPM, no markers, cut at the file's end");
  /* a beat at 1x, two at a quarter: 240 BPM overall, the markers from
   * the clip's start */
  DAW_TEST_ASSERT(clip_b && clip_b->warp && clip_b->bpm_milli == 240000 &&
                      clip_b->n_markers == 3 && clip_b->markers[0].tick == 0 &&
                      clip_b->markers[0].frame == 0 &&
                      clip_b->markers[1].tick == DAW_PPQN &&
                      clip_b->markers[1].frame == RATE / 2 &&
                      clip_b->markers[2].tick == 3 * DAW_PPQN &&
                      clip_b->markers[2].frame == RATE * 3 / 4,
                  "three warps: markers, the BPM first to last");
  DAW_TEST_ASSERT(clip_b && clip_b->length == 4 * DAW_PPQN &&
                      daw_clip_offset_at(clip_b, &project->tempo,
                                         clip_b->start + 2 * DAW_PPQN) ==
                          RATE * 5 / 8,
                  "between markers their speed; past the last its BPM's "
                  "beat to the file's end");
  /* 1.002 s over two beats: 0.2% off 120, so 120; from a beat before
   * the clip, half a second in at its start */
  DAW_TEST_ASSERT(clip_c && clip_c->warp && clip_c->bpm_milli == 120000 &&
                      !clip_c->n_markers && clip_c->start == 0 &&
                      clip_c->offset == RATE / 2 && clip_c->length == DAW_PPQN,
                  "two warps 1:1 within the tolerance: the tempo's BPM, the "
                  "offset from the first, cut at the file's end");
  DAW_TEST_ASSERT(strstr(report, "warps out of order: dropped") &&
                      strstr(report, "names no algorithm") &&
                      strstr(report, "the source's stretch kept pitch") &&
                      !strstr(report, "repitch"),
                  "the odd warp, A's and B's algorithms reported, C's not");
  daw_project_free(project);
  free(report);
}

/* d5b: Bitwig's effect tracks as returns, the sends into them -- a
 * return before a track in the file, a send in dB, a pre one, one into
 * an earlier return */
static const char *RETURNS =
    "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
    "</Transport><Structure>"
    "<Track contentType=\"audio\" name=\"Verb\" id=\"rv\"><Channel "
    "role=\"effect\" id=\"rvc\"><Sends><Send destination=\"dlc\" "
    "type=\"post\"><Volume value=\"0.5\" unit=\"linear\"/></Send>"
    "</Sends></Channel></Track>"
    "<Track contentType=\"notes\" name=\"Keys\" id=\"k\"><Channel "
    "role=\"regular\" id=\"kc\"><Volume id=\"kv\" unit=\"decibel\" "
    "value=\"0\"/><Pan id=\"kp\" unit=\"normalized\" value=\"0.5\"/>"
    "<Sends><Send destination=\"rvc\" "
    "type=\"post\"><Volume id=\"ks\" value=\"-6.0206\" "
    "unit=\"decibel\"/></Send>"
    "<Send destination=\"dlc\" type=\"pre\"><Volume value=\"0.25\" "
    "unit=\"linear\"/></Send></Sends></Channel></Track>"
    "<Track contentType=\"audio\" name=\"Delay\" id=\"dl\"><Channel "
    "role=\"effect\" id=\"dlc\"><Sends><Send destination=\"rvc\">"
    "<Volume value=\"1\" unit=\"linear\"/></Send></Sends></Channel>"
    "</Track></Structure>"
    /* d5c4: Keys' volume (dB: a ramp, a hold, a step), its pan, its send
     * into Verb; something else's */
    "<Arrangement><Lanes timeUnit=\"beats\"><Lanes track=\"k\">"
    "<Points unit=\"decibel\"><Target parameter=\"kv\"/>"
    "<RealPoint time=\"0\" value=\"0\" interpolation=\"linear\"/>"
    "<RealPoint time=\"4\" value=\"-12\" interpolation=\"hold\"/>"
    "<RealPoint time=\"8\" value=\"-6\"/></Points>"
    "<Points><Target parameter=\"kp\"/><RealPoint time=\"2\" "
    "value=\"1\"/></Points>"
    "<Points><Target parameter=\"ks\"/><RealPoint time=\"0\" "
    "value=\"-12\"/></Points>"
    "<Points><Target parameter=\"nope\"/><RealPoint time=\"0\" "
    "value=\"1\"/></Points>"
    "</Lanes></Lanes></Arrangement></Project>";

/* an effect track inside a group (Bitwig's group FX track): a return
 * into the group; a send from outside dropped */
static const char GROUP_FX[] =
    "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/>"
    "</Transport><Structure>"
    "<Track contentType=\"tracks\" name=\"Pre\" id=\"g\"><Channel "
    "role=\"submix\" id=\"gc\"/>"
    "<Track contentType=\"notes\" name=\"Keys\" id=\"k\"><Channel "
    "role=\"regular\" id=\"kc\"><Sends><Send destination=\"fxc\">"
    "<Volume value=\"0.5\" unit=\"linear\"/></Send></Sends></Channel>"
    "</Track>"
    "<Track contentType=\"audio\" name=\"FX\" id=\"fx\"><Channel "
    "role=\"effect\" id=\"fxc\"/></Track></Track>"
    "<Track contentType=\"notes\" name=\"Out\" id=\"o\"><Channel "
    "role=\"regular\" id=\"oc\"><Sends><Send destination=\"fxc\">"
    "<Volume value=\"1\" unit=\"linear\"/></Send></Sends></Channel>"
    "</Track></Structure></Project>";

static void test_group_fx(void) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(GROUP_FX, strlen(GROUP_FX), RATE,
                                              NULL, &report, err, sizeof err);

  DAW_TEST_ASSERT(project && project->n_tracks == 4, "read (%s)",
                  project ? "" : err);
  if (!project) {
    free(report);
    return;
  }

  const DAW_TRACK *group = project->tracks[0];
  const DAW_TRACK *track = project->tracks[1];
  const DAW_TRACK *other_track = project->tracks[2];
  const DAW_TRACK *fx_track = project->tracks[3];

  DAW_TEST_ASSERT(fx_track->kind == DAW_TRACK_RETURN &&
                      fx_track->parent == -1 && fx_track->into == group->id &&
                      track->parent == 0 &&
                      near(track->chain.mixer.send[0], 0.5, 1e-6) &&
                      other_track->chain.mixer.send[0] == 0.0f && report &&
                      strstr(report, "from outside the group"),
                  "FX a return into Pre, Keys' send kept, Out's dropped");
  free(report);
  daw_project_free(project);
}

static void test_returns(void) {
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(RETURNS, strlen(RETURNS), RATE,
                                              NULL, &report, err, sizeof err);

  DAW_TEST_ASSERT(project && project->n_tracks == 3, "read (%s)",
                  project ? "" : err);
  if (!project) {
    return;
  }

  const DAW_TRACK *track = project->tracks[0];
  const DAW_TRACK *rv = project->tracks[1];
  const DAW_TRACK *dl = project->tracks[2];

  DAW_TEST_ASSERT(!strcmp(track->name, "Keys") &&
                      rv->kind == DAW_TRACK_RETURN &&
                      !strcmp(rv->name, "Verb") && dl->kind == DAW_TRACK_RETURN,
                  "the effect tracks returns, after Keys though the file "
                  "has Verb first");
  DAW_TEST_ASSERT(near(track->chain.mixer.send[0], 0.5, 1e-4) &&
                      near(track->chain.mixer.send[1], 0.25, 1e-6) &&
                      near(rv->chain.mixer.send[1], 0.5, 1e-6) &&
                      dl->chain.mixer.send[0] == 0.0f,
                  "Keys -6 dB into Verb, 0.25 into Delay; Verb into Delay; "
                  "Delay's back into Verb dropped");
  DAW_TEST_ASSERT(!rv->chain.pre && !dl->chain.pre &&
                      strstr(report, "pre and post sends into one return") &&
                      strstr(report, "to itself or one before it"),
                  "Delay post (its first send, Verb's), the mix and the "
                  "loop reported");
  const DAW_PARAM_INFO *vol = daw_mixer_param(DAW_MIXER_VOLUME);
  const DAW_ENVELOPE *env =
      daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  const DAW_ENVELOPE *envelope =
      daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);
  const DAW_ENVELOPE *es =
      daw_env_find(track, DAW_AUTO_MIXER, 0, DAW_MIXER_SEND + 0);

  DAW_TEST_ASSERT(
      env && env->n_points == 4 && env->points[1].tick == 4 * DAW_PPQN &&
          near(daw_param_from_norm(vol, env->points[1].value), -12, 1e-3) &&
          env->points[2].tick == 8 * DAW_PPQN - 1 &&
          env->points[2].value == env->points[1].value &&
          near(daw_param_from_norm(vol, env->points[3].value), -6, 1e-3),
      "Keys' volume: 0 dB down to -12 at beat 4, held to beat 8, -6");
  DAW_TEST_ASSERT(envelope && envelope->n_points == 1 &&
                      envelope->points[0].value == 1.0f && es &&
                      es->n_points == 1 &&
                      near(daw_param_from_norm(daw_mixer_param(DAW_MIXER_SEND),
                                               es->points[0].value),
                           -12, 1e-3) &&
                      strstr(report, "automation (nope): not imported"),
                  "its pan hard right, its send at -12 dB; the other "
                  "reported");
  daw_project_free(project);
  free(report);
}

/* metadata.xml: its fields (entities, CDATA, a comment's lines), the
 * ones without a place left, an empty one unset, a root that isn't
 * MetaData changing nothing, a long one cut at a character */
static void test_metadata(void) {
  static const char xml[] =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MetaData>\n"
      "  <Title>Night &amp; Day</Title>\n  <Artist> neuro.SYS </Artist>\n"
      "  <Album/>\n  <Composer>x</Composer>\n"
      "  <Genre><![CDATA[UK <garage>]]></Genre>\n  <Year>2026</Year>\n"
      "  <Comment>two\nlines</Comment>\n  <Copyright>(c)</Copyright>\n"
      "  <Website>https://example.org</Website>\n</MetaData>\n";
  DAW_PROJECT *project = daw_project_new(RATE);

  daw_project_set_info(project, DAW_INFO_ALBUM, "was");
  DAW_TEST_ASSERT(
      daw_dawproject_metadata(project, xml, sizeof xml - 1) &&
          !strcmp(project->info[DAW_INFO_TITLE], "Night & Day") &&
          !strcmp(project->info[DAW_INFO_ARTIST], "neuro.SYS") &&
          !strcmp(project->info[DAW_INFO_GENRE], "UK <garage>") &&
          !strcmp(project->info[DAW_INFO_YEAR], "2026") &&
          !strcmp(project->info[DAW_INFO_COMMENT], "two\nlines") &&
          !strcmp(project->info[DAW_INFO_COPYRIGHT], "(c)") &&
          !strcmp(project->info[DAW_INFO_URL], "https://example.org") &&
          !project->info[DAW_INFO_ALBUM] && !project->info[DAW_INFO_TRACK],
      "every field with a place, entities and CDATA decoded, an "
      "empty one unset");
  static const char other[] = "<Project><Title>no</Title></Project>";
  DAW_TEST_ASSERT(daw_dawproject_metadata(project, other, sizeof other - 1) &&
                      !strcmp(project->info[DAW_INFO_TITLE], "Night & Day"),
                  "another root: nothing changed");
  const size_t len = 5000 * 2 + 64;
  char *big = malloc(len);
  size_t at = (size_t)sprintf(big, "<MetaData><Comment>a");

  for (int i = 0; i < 5000; i++) {
    at += (size_t)sprintf(big + at, "\xc3\xa9");
  }

  at += (size_t)sprintf(big + at, "</Comment></MetaData>");
  DAW_TEST_ASSERT(daw_dawproject_metadata(project, big, at) &&
                      strlen(project->info[DAW_INFO_COMMENT]) == 4095,
                  "a comment past 4096 bytes cut at a character (%zu)",
                  strlen(project->info[DAW_INFO_COMMENT]));
  free(big);
  daw_project_free(project);
}

static void test_odd(void) {
  char err[256];
  char *report = NULL;

  DAW_TEST_ASSERT(
      !daw_dawproject_parse("", 0, RATE, NULL, &report, err, sizeof err) &&
          !report,
      "nothing: refused (%s)", err);
  DAW_TEST_ASSERT(!daw_dawproject_parse("<foo/>", 6, RATE, NULL, &report, err,
                                        sizeof err) &&
                      strstr(err, "not a DAWproject"),
                  "another root: refused");
  /* deeper than the tree keeps, unclosed, garbage between */
  size_t len = 4000 * 7 + 64;
  char *deep = malloc(len);
  size_t at = (size_t)sprintf(deep, "<Project><Structure>");

  for (int i = 0; i < 4000; i++) {
    at += (size_t)sprintf(deep + at, "<Track");
    at += (size_t)sprintf(deep + at, ">");
  }

  DAW_PROJECT *project =
      daw_dawproject_parse(deep, at, RATE, NULL, &report, err, sizeof err);
  DAW_TEST_ASSERT(project != NULL, "4000 nested tracks, unclosed: read as deep "
                                   "as the tree goes");
  daw_project_free(project);
  free(report);
  free(deep);

  /* the fuzzer's: numbers past what an int or a frame count holds */
  const char *huge =
      "<Project><Structure><Track id=\"t\" contentType=\"audio\"><Channel>"
      "<Equalizer><Band type=\"highPass\" order=\"4.8e60\"/></Equalizer>"
      "</Channel></Track></Structure><Arrangement><Lanes><Lanes track=\"t\">"
      "<Clips><Clip time=\"1e300\" duration=\"1e300\" playStart=\"1e300\" "
      "contentTimeUnit=\"seconds\" fadeTimeUnit=\"seconds\" "
      "fadeInTime=\"1e300\" loopStart=\"0\" loopEnd=\"1e300\"><Warps "
      "contentTimeUnit=\"seconds\"><Warp time=\"-1e300\" "
      "contentTime=\"1e300\"/><Audio><File path=\"a.wav\"/></Audio></Warps>"
      "</Clip></Clips></Lanes></Lanes></Arrangement></Project>";
  project = daw_dawproject_parse(huge, strlen(huge), RATE, &FAKE, &report, err,
                                 sizeof err);
  DAW_TEST_ASSERT(project && project->n_tracks == 1 &&
                      project->tracks[0]->chain.n_devices == 1,
                  "numbers past an int's or a frame count's: clamped, read");
  daw_project_free(project);
  free(report);

  /* the fuzzer's: looped clips inside looped clips, the inner one
   * starting long before each outer pass and so repeated ~4000 times in
   * each (16 million passes unbudgeted: seconds) */
  const char *nested =
      "<Project><Structure><Track id=\"t\" contentType=\"notes\" "
      "name=\"M\"/></Structure><Arrangement><Lanes timeUnit=\"beats\">"
      "<Lanes track=\"t\"><Clips><Clip time=\"0\" duration=\"1000\" "
      "loopStart=\"0\" loopEnd=\"0.25\"><Clips><Clip time=\"-999\" "
      "duration=\"2000\" loopStart=\"0\" loopEnd=\"0.25\"><Notes><Note "
      "time=\"0\" duration=\"0.1\" key=\"60\"/></Notes></Clip></Clips>"
      "</Clip></Clips></Lanes></Lanes></Arrangement></Project>";
  project = daw_dawproject_parse(nested, strlen(nested), RATE, NULL, &report,
                                 err, sizeof err);
  DAW_TEST_ASSERT(project && project->n_tracks == 1 &&
                      project->tracks[0]->n_clips == 1 &&
                      project->tracks[0]->clips[0]->n_notes > 0 && report &&
                      strstr(report, "in all: cut there"),
                  "loops nested in looped clips: the import's passes "
                  "budgeted, cut there and said");
  daw_project_free(project);
  free(report);

  const char *sec =
      "<Project><Transport><Tempo value=\"60\"/></Transport><Structure>"
      "<Track id=\"t\" contentType=\"notes\" name=\"M\"/></Structure>"
      "<Arrangement><Lanes timeUnit=\"seconds\"><Lanes track=\"t\">"
      "<Clips><Clip time=\"2\" duration=\"1\"><Notes><Note time=\"0.5\" "
      "duration=\"0.25\" key=\"60\" vel=\"0.7\"/></Notes></Clip></Clips>"
      "<Notes><Note time=\"10\" duration=\"1\" key=\"61\"/></Notes>"
      "</Lanes></Lanes></Arrangement></Project>";
  project = daw_dawproject_parse(sec, strlen(sec), RATE, NULL, &report, err,
                                 sizeof err);
  DAW_TEST_ASSERT(project && project->n_tracks == 1 &&
                      project->tracks[0]->n_clips == 2 &&
                      project->tracks[0]->clips[0]->start == 2 * DAW_PPQN &&
                      project->tracks[0]->clips[0]->length == DAW_PPQN &&
                      note_is(project->tracks[0]->clips[0], 0, 480, 240, 60) &&
                      project->tracks[0]->clips[1]->start == 10 * DAW_PPQN &&
                      note_is(project->tracks[0]->clips[1], 0, 0, 960, 61),
                  "seconds at 60 BPM (a beat a second); notes bare on a "
                  "lane as a clip of their own");
  daw_project_free(project);
  free(report);
}

/* --- the zip ------------------------------------------------------------ */

static char *file_bytes(const char *path, size_t *count) {
  *count = 0;
  FILE *file = fopen(path, "rb");

  if (!file) {
    return NULL;
  }

  fseek(file, 0, SEEK_END);
  long len = ftell(file);
  fseek(file, 0, SEEK_SET);
  char *buf = len < 0 ? NULL : malloc((size_t)len + 1);

  if (!buf) {
    fclose(file);
    return NULL;
  }

  *count = fread(buf, 1, (size_t)len, file);
  fclose(file);
  return buf;
}

static void test_zip(void) {
  unsigned char text[5000];
  for (size_t i = 0; i < sizeof text; i++) {
    text[i] = (unsigned char)("<Note key=\"60\"/>\n"[i % 17]);
  }

  const unsigned char raw[] = "stored bytes";
  MEMBER members[] = {{"a/stored.txt", raw, sizeof raw - 1, 0},
                      {"deflated.xml", text, sizeof text, 1}};

  for (int z64 = 0; z64 < 2; z64++) {
    char path[512];
    char err[256];

    snprintf(path, sizeof path, "%s/t%d.zip", dir, z64);
    zip_write(path, members, 2, z64, z64 ? "" : "a comment");
    DAW_ZIP zip;
    int ok = daw_zip_open(&zip, path, err, sizeof err);

    DAW_TEST_ASSERT(ok && zip.n == 2 && !strcmp(zip.e[0].name, "a/stored.txt"),
                    "%s: its directory (%s)", z64 ? "zip64" : "a zip",
                    ok ? "" : err);
    if (!ok) {
      continue;
    }

    size_t len;
    char *str = daw_zip_read(&zip, daw_zip_find(&zip, "a/stored.txt"), 100,
                             &len, err, sizeof err);
    char *d = daw_zip_read(&zip, daw_zip_find(&zip, "deflated.xml"), 1 << 20,
                           &len, err, sizeof err);

    DAW_TEST_ASSERT(str && !strcmp(str, "stored bytes") && d &&
                        len == sizeof text && !memcmp(d, text, len),
                    "a stored member and a deflated one read");
    free(str);
    free(d);
    DAW_TEST_ASSERT(!daw_zip_read(&zip, daw_zip_find(&zip, "deflated.xml"), 100,
                                  &len, err, sizeof err) &&
                        strstr(err, "too big"),
                    "past the most asked for: refused");
    char out[600];
    snprintf(out, sizeof out, "%s/out.xml", dir);
    size_t got;
    char *back = NULL;

    DAW_TEST_ASSERT(daw_zip_extract(&zip, daw_zip_find(&zip, "deflated.xml"),
                                    out, err, sizeof err) &&
                        (back = file_bytes(out, &got)) && got == sizeof text &&
                        !memcmp(back, text, got),
                    "extracted to a file");
    free(back);
    daw_zip_close(&zip);
  }

  /* a byte of a stored member changed: its CRC fails */
  char path[512];
  char err[256];
  snprintf(path, sizeof path, "%s/t0.zip", dir);
  size_t len;
  char *bytes = file_bytes(path, &len);
  char *hit = bytes ? daw_os_memmem(bytes, len, "stored bytes", 12) : NULL;

  DAW_TEST_ASSERT(hit != NULL, "the stored member's bytes are in the zip");
  if (!hit) {
    free(bytes);
    return;
  }

  hit[0] = 'S';
  FILE *file = fopen(path, "wb");

  fwrite(bytes, 1, len, file);
  fclose(file);
  DAW_ZIP zip;
  size_t count;
  DAW_TEST_ASSERT(
      daw_zip_open(&zip, path, err, sizeof err) &&
          !daw_zip_read(&zip, &zip.e[0], 100, &count, err, sizeof err) &&
          strstr(err, "CRC"),
      "a changed byte: its CRC doesn't match");
  daw_zip_close(&zip);
  /* cut short: no end record */
  file = fopen(path, "wb");
  fwrite(bytes, 1, len - 30, file);
  fclose(file);
  DAW_TEST_ASSERT(!daw_zip_open(&zip, path, err, sizeof err) &&
                      strstr(err, "not a zip"),
                  "a zip cut short: refused");
  free(bytes);
}

/* --- a whole file ------------------------------------------------------- */

static const char *SMALL =
    "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/></Transport>"
    "<Structure><Track id=\"a\" name=\"Vox\" contentType=\"audio\"><Channel>"
    "<ClapPlugin deviceName=\"Verb\" deviceID=\"com.x.verb\"><State "
    "path=\"plugins/verb.clap-preset\"/></ClapPlugin></Channel></Track>"
    "</Structure><Arrangement><Lanes><Lanes track=\"a\"><Clips>"
    "<Clip time=\"0\" duration=\"4\" contentTimeUnit=\"seconds\">"
    "<Audio><File path=\"audio/tone.wav\"/></Audio></Clip>"
    "<Clip time=\"4\" duration=\"1\"><Audio><File path=\"../escape.wav\"/>"
    "</Audio></Clip></Clips></Lanes></Lanes></Arrangement></Project>";

static void test_import(void) {
  char wav_path[512];
  char zip[512];
  char work[512];
  char cache[512];
  char err[256];
  char *report = NULL;

  snprintf(wav_path, sizeof wav_path, "%s/tone.wav", dir);
  fx_wav(wav_path, 44100, 44100, 440, 0.5, -1);
  size_t wlen;
  char *w = file_bytes(wav_path, &wlen);
  const unsigned char state[] = "a plugin's state";
  static const char meta[] = "<MetaData><Artist>neuro.SYS</Artist></MetaData>";
  MEMBER members[] = {
      {"project.xml", (const unsigned char *)SMALL, strlen(SMALL), 1},
      {"metadata.xml", (const unsigned char *)meta, sizeof meta - 1, 1},
      {"audio/tone.wav", (const unsigned char *)w, wlen, 0},
      {"plugins/verb.clap-preset", state, sizeof state - 1, 0},
      {"../escape.wav", (const unsigned char *)w, wlen, 0},
  };

  snprintf(zip, sizeof zip, "%s/song.dawproject", dir);
  zip_write(zip, members, 5, 0, "");
  free(w);
  snprintf(work, sizeof work, "%s/work", dir);
  snprintf(cache, sizeof cache, "%s/cache", dir);
  DAW_TEST_ASSERT(daw_dawproject_is(zip) && !daw_dawproject_is(wav_path),
                  "known by its extension");

  for (int pass = 0; pass < 2; pass++) {
    DAW_PROJECT *project = daw_dawproject_import(zip, RATE, work, cache, 0,
                                                 &report, err, sizeof err);
    DAW_TEST_ASSERT(project && project->n_tracks == 1 &&
                        project->tracks[0]->n_clips == 1,
                    "%s: imported (%s)", pass ? "again" : "a .dawproject",
                    project ? "" : err);

    if (!project) {
      continue;
    }

    DAW_TEST_ASSERT(project->info[DAW_INFO_ARTIST] &&
                        !strcmp(project->info[DAW_INFO_ARTIST], "neuro.SYS"),
                    "metadata.xml's artist");
    const DAW_CLIP *clip = project->tracks[0]->clips[0];
    /* a second at 44.1 kHz, at 48 kHz: 48000 frames, 1920 ticks */
    DAW_TEST_ASSERT(clip->sample && clip->sample->total == RATE &&
                        clip->sample->rate == RATE && clip->length == 1920 &&
                        strstr(clip->sample->path, cache) == clip->sample->path,
                    "its audio converted into the cache, the clip cut at "
                    "the file's end");
    const DAW_PLUGIN *plugin = project->tracks[0]->chain.n_devices
                                   ? project->tracks[0]->chain.devices[0]->data
                                   : NULL;
    size_t len;
    char *st = plugin && plugin->state ? file_bytes(plugin->state, &len) : NULL;

    DAW_TEST_ASSERT(plugin && !strcmp(plugin->format, "clap") && st &&
                        len == 16 && !memcmp(st, state, len),
                    "a CLAP plugin's state extracted");
    free(st);
    DAW_TEST_ASSERT(strstr(report, "../escape.wav: an odd name") != NULL,
                    "a member climbing out of the folder isn't extracted");
    char proj[600];
    char again_err[256];
    char warn[512] = "";

    snprintf(proj, sizeof proj, "%s/proj%d", dir, pass);
    DAW_TEST_ASSERT(daw_project_save(project, proj, err, sizeof err),
                    "saved as a project folder");
    DAW_PROJECT *reloaded = daw_project_load(
        proj, 0, again_err, sizeof again_err, warn, sizeof warn);
    const DAW_PLUGIN *data =
        reloaded && reloaded->n_tracks && reloaded->tracks[0]->chain.n_devices
            ? reloaded->tracks[0]->chain.devices[0]->data
            : NULL;

    DAW_TEST_ASSERT(data && !strcmp(data->name, "Verb") &&
                        !strcmp(data->id, "com.x.verb") && data->state &&
                        strstr(data->state, "/plugins/verb.clap-preset") &&
                        reloaded->tracks[0]->n_clips == 1,
                    "loaded back: the placeholder's plugin and its state "
                    "in the folder's plugins/");
    daw_project_free(reloaded);
    daw_project_free(project);
    free(report);
  }
}

/* m7 e5b: a note's expressions -- transpose, pressure, timbre -- its
 * curves, timed from its start (in seconds too), hold a step, a percent's
 * / 100; another said */
static void test_expressions(void) {
  static const char *DOC =
      "<Project version=\"1.0\"><Transport><Tempo value=\"120\"/></Transport>"
      "<Structure><Track contentType=\"notes\" id=\"t\" name=\"Lead\">"
      "<Channel id=\"tc\"/></Track></Structure><Arrangement>"
      "<Lanes timeUnit=\"beats\"><Lanes track=\"t\"><Clips>"
      "<Clip time=\"4\" duration=\"4\"><Notes>"
      "<Note time=\"1\" duration=\"2\" key=\"60\" vel=\"1\">"
      "<Points unit=\"semitones\"><Target expression=\"transpose\"/>"
      "<RealPoint time=\"0\" value=\"0\" interpolation=\"linear\"/>"
      "<RealPoint time=\"1\" value=\"12\" interpolation=\"hold\"/>"
      "<RealPoint time=\"1.5\" value=\"7\" interpolation=\"hold\"/></Points>"
      "<Points unit=\"percent\"><Target expression=\"timbre\"/>"
      "<RealPoint time=\"0\" value=\"50\"/></Points>"
      "<Points timeUnit=\"seconds\"><Target expression=\"pressure\"/>"
      "<RealPoint time=\"0.5\" value=\"0.75\"/></Points></Note>"
      "<Note time=\"0\" duration=\"1\" key=\"64\" vel=\"1\">"
      "<Points><Target expression=\"gain\"/><RealPoint time=\"0\" "
      "value=\"0.5\"/></Points></Note>"
      "</Notes></Clip></Clips></Lanes></Lanes></Arrangement></Project>";
  char err[256];
  char *report = NULL;
  DAW_PROJECT *project = daw_dawproject_parse(DOC, strlen(DOC), RATE, &FAKE,
                                              &report, err, sizeof err);
  const DAW_CLIP *clip =
      project && project->n_tracks >= 1 && project->tracks[0]->n_clips == 1
          ? project->tracks[0]->clips[0]
          : NULL;
  const DAW_NOTE *a = NULL;
  const DAW_NOTE *b = NULL;

  for (size_t i = 0; clip && i < clip->n_notes; i++) {
    a = clip->notes[i].pitch == 60 ? &clip->notes[i] : a;
    b = clip->notes[i].pitch == 64 ? &clip->notes[i] : b;
  }

  DAW_TEST_ASSERT(a && b, "the clip and its two notes (%s)",
                  project ? "" : err);
  if (a && b) {
    const double q = DAW_PPQN;
    DAW_TEST_ASSERT(
        daw_note_ex_value(clip, a, DAW_EXPR_PITCH, 0) == 0.0 &&
            daw_note_ex_value(clip, a, DAW_EXPR_PITCH, q / 2) == 6.0 &&
            daw_note_ex_value(clip, a, DAW_EXPR_PITCH, q) == 12.0 &&
            daw_note_ex_value(clip, a, DAW_EXPR_PITCH, 1.25 * q) == 12.0 &&
            daw_note_ex_value(clip, a, DAW_EXPR_PITCH, 1.5 * q) == 7.0,
        "transpose: 0 to 12 over a beat from the note's start, "
        "held, then 7");
    size_t first;
    const size_t point_count =
        daw_note_ex_lane(clip, a->ex, DAW_EXPR_PRESSURE, &first);

    DAW_TEST_ASSERT(
        near(daw_note_ex_value(clip, a, DAW_EXPR_TIMBRE, 0), 0.5, 1e-6) &&
            point_count == 1 && clip->ex[first].tick == DAW_PPQN &&
            near(clip->ex[first].value, 0.75, 1e-6),
        "timbre 50%% a half; pressure half a second (a beat) in");
    DAW_TEST_ASSERT(
        !daw_note_ex_has(clip, b) && report &&
            strstr(report, "per-note expressions (gain): not imported"),
        "a note's gain: said, not taken");
  }

  free(report);
  daw_project_free(project);
}

int main(void) {
  test_expressions();
  test_returns();
  test_group_fx();

  if (!mkdtemp(dir)) {
    return 1;
  }

  test_full();
  test_dawvert();
  test_meter();
  test_warps();
  test_odd();
  test_metadata();
  test_zip();
  test_import();

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
