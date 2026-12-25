/* d6a: VST3 bundles found, scanned in a process of their own and cached
 * -- against the suites' own plugin (tests/vst3/plugin.c) and its
 * crashing / hanging variants; the helper's host objects (strings, ids,
 * the memory stream, messages) on their own. */

#define _GNU_SOURCE

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "io/plugins/vst3_bundle.h"
#include "io/plugins/vst3scan.h"
#include "vst3/host.h"
#include "vst3/lists.h"
#ifndef _WIN32
#include "vst3/runloop.h"
#endif
#include "vst3/scan.h"
#include "json/json.h"

#ifdef _WIN32
#define ARCH_SO(name) "/Contents/x86_64-win/" name ".vst3"
#else
#define ARCH_SO(name) "/Contents/x86_64-linux/" name ".so"
#endif
/* a helper's silence that's a hang: past what it takes to start (wine's, on a
 * busy machine, over half a second) */
#ifdef _WIN32
#define SCAN_MS 1500
#else
#define SCAN_MS 500
#endif
#define TEST_BUNDLE VST3_TEST "/ctui-daw-test.vst3"
#define CRASH_BUNDLE VST3_TEST "/ctui-daw-crash.vst3"
#define HANG_BUNDLE VST3_TEST "/ctui-daw-hang.vst3"

static char dir[] = "/tmp/ctui-daw-vst3-XXXXXX";

static void test_strings(void) {
  /* "é€😀" and back, through UTF-16's surrogates */
  const char *text = "e\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
  Steinberg_char16 w[16];

  daw_vst3_utf16(text, w, 16);
  DAW_TEST_ASSERT((uint16_t)w[1] == 0xe9 && (uint16_t)w[2] == 0x20ac &&
                      (uint16_t)w[3] == 0xd83d && (uint16_t)w[4] == 0xde00 &&
                      w[5] == 0,
                  "UTF-8 to UTF-16: a pair for a character past the BMP");
  char back[32];

  daw_vst3_utf8(w, 16, back, sizeof back);
  DAW_TEST_ASSERT(strcmp(back, text) == 0, "and back the same bytes");
  Steinberg_char16 lone[] = {'a', (Steinberg_char16)0xd800, 'b', 0};

  daw_vst3_utf8(lone, 4, back, sizeof back);
  DAW_TEST_ASSERT(strcmp(back, "a\xef\xbf\xbd"
                               "b") == 0,
                  "a lone surrogate: U+FFFD");
  daw_vst3_utf8(w, 16, back, 3);
  DAW_TEST_ASSERT(strcmp(back, "e") == 0,
                  "cut at a whole character (no half of é)");
  Steinberg_char16 small[3];

  daw_vst3_utf16("abcdef", small, 3);
  DAW_TEST_ASSERT(small[0] == 'a' && small[1] == 'b' && small[2] == 0,
                  "UTF-16 cut to its room, 0-terminated");
  daw_vst3_utf16("\xff", small, 3);
  DAW_TEST_ASSERT((uint16_t)small[0] == 0xfffd && small[1] == 0,
                  "a bad byte: U+FFFD");

  Steinberg_TUID id;
  Steinberg_TUID back_id;

  for (int i = 0; i < 16; i++) {
    id[i] = (char)(i * 17);
  }

  char hex[33];
  daw_vst3_tuid_hex(id, hex);
  DAW_TEST_ASSERT(strcmp(hex, "00112233445566778899AABBCCDDEEFF") == 0,
                  "a class id as hex: its bytes in order (%s)", hex);
  DAW_TEST_ASSERT(daw_vst3_tuid_parse(hex, back_id) &&
                      daw_vst3_tuid_eq(id, back_id),
                  "and back");
  DAW_TEST_ASSERT(
      !daw_vst3_tuid_parse("0011", back_id) &&
          !daw_vst3_tuid_parse("0G112233445566778899AABBCCDDEEFF", back_id),
      "short or not hex: no id");
}

static void test_stream(void) {
  DAW_VST3_STREAM stream;
  daw_vst3_stream_init(&stream, NULL, 0);

  struct Steinberg_IBStream *bstream = daw_vst3_stream(&stream);
  int32_t count = 0;
  char hello[] = "hello";
  bstream->lpVtbl->write(bstream, hello, 5, &count);
  int64_t at = 0;

  bstream->lpVtbl->seek(bstream, 8,
                        Steinberg_IBStream_IStreamSeekMode_kIBSeekSet, &at);
  bstream->lpVtbl->write(bstream, hello, 2, &count);
  DAW_TEST_ASSERT(stream.len == 10 && stream.data[5] == 0 &&
                      stream.data[7] == 0 &&
                      memcmp(stream.data + 8, "he", 2) == 0,
                  "a write past the end: zeroes between");
  bstream->lpVtbl->seek(bstream, -10,
                        Steinberg_IBStream_IStreamSeekMode_kIBSeekEnd, &at);
  char got[16] = {0};

  bstream->lpVtbl->read(bstream, got, 16, &count);
  DAW_TEST_ASSERT(at == 0 && count == 10 && memcmp(got, "hello", 5) == 0,
                  "read back from the start, as much as there is (%d)", count);
  DAW_TEST_ASSERT(
      bstream->lpVtbl->seek(bstream, -1,
                            Steinberg_IBStream_IStreamSeekMode_kIBSeekSet,
                            &at) != Steinberg_kResultOk,
      "no seeking before the start");
  void *q = daw_vst3_query(&stream, Steinberg_IBStream_iid);

  DAW_TEST_ASSERT(q == &stream && stream.refs == 2,
                  "the stream is an IBStream");
  daw_vst3_release(q);
  daw_vst3_stream_free(&stream);

  /* a message as a plugin asks the host for one */
  struct Steinberg_Vst_IHostApplication *app =
      daw_vst3_query(daw_vst3_host_app(), Steinberg_Vst_IHostApplication_iid);
  Steinberg_TUID cid;
  Steinberg_TUID iid;

  memcpy(cid, Steinberg_Vst_IMessage_iid, 16);
  memcpy(iid, Steinberg_Vst_IMessage_iid, 16);
  struct Steinberg_Vst_IMessage *message = NULL;

  DAW_TEST_ASSERT(
      app &&
          app->lpVtbl->createInstance(app, cid, iid, (void **)&message) ==
              Steinberg_kResultOk &&
          message,
      "the host makes a message");
  if (!message) {
    return;
  }

  message->lpVtbl->setMessageID(message, "id");
  struct Steinberg_Vst_IAttributeList *list =
      message->lpVtbl->getAttributes(message);

  list->lpVtbl->setInt(list, "i", -7);
  list->lpVtbl->setFloat(list, "f", 0.25);
  Steinberg_char16 w[8];
  Steinberg_char16 wb[8];

  daw_vst3_utf16("abc", w, 8);
  list->lpVtbl->setString(list, "s", w);
  list->lpVtbl->setBinary(list, "b", "xyz", 3);
  list->lpVtbl->setInt(list, "i", 9); /* replaced */
  Steinberg_int64 i = 0;
  double f = 0;
  const void *bin = NULL;
  uint32_t size = 0;

  DAW_TEST_ASSERT(
      strcmp(message->lpVtbl->getMessageID(message), "id") == 0 &&
          list->lpVtbl->getInt(list, "i", &i) == Steinberg_kResultOk &&
          i == 9 &&
          list->lpVtbl->getFloat(list, "f", &f) == Steinberg_kResultOk &&
          f == 0.25 &&
          list->lpVtbl->getString(list, "s", wb, sizeof wb) ==
              Steinberg_kResultOk &&
          wb[0] == 'a' && wb[3] == 0 &&
          list->lpVtbl->getBinary(list, "b", &bin, &size) ==
              Steinberg_kResultOk &&
          size == 3 && memcmp(bin, "xyz", 3) == 0,
      "its attributes: int, float, string, binary, as set");
  DAW_TEST_ASSERT(
      list->lpVtbl->getFloat(list, "i", &f) != Steinberg_kResultOk &&
          list->lpVtbl->getInt(list, "none", &i) != Steinberg_kResultOk,
      "another type or no such attribute: false");
  daw_vst3_utf16("abcdef", w, 8);
  list->lpVtbl->setString(list, "s", w);
  DAW_TEST_ASSERT(list->lpVtbl->getString(list, "s", wb, 3 * sizeof(*wb)) ==
                          Steinberg_kResultOk &&
                      wb[0] == 'a' && wb[1] == 'b' && wb[2] == 0,
                  "a string read into less room: cut, 0-terminated");
  message->lpVtbl->release(message);
  daw_vst3_release(app);
}

static const DAW_VST3_PARAM *param(const DAW_VST3_CLASS *class_info,
                                   const char *text) {
  for (uint32_t i = 0; class_info && i < class_info->n_params; i++) {
    if (strcmp(class_info->params[i].title, text) == 0) {
      return &class_info->params[i];
    }
  }

  return NULL;
}

/* the test plugin's three classes, as a scan gives them */
static void check_test_bundle(const DAW_VST3_BUNDLE *bundle, const char *how) {
  DAW_TEST_ASSERT(!bundle->error && bundle->n_classes == 3 &&
                      strcmp(bundle->vendor, "ctui-daw tests") == 0,
                  "%s: its three audio classes (not the controller)", how);
  if (bundle->n_classes != 3) {
    return;
  }

  const DAW_VST3_CLASS *class_info = &bundle->classes[2];
  DAW_TEST_ASSERT(
      strcmp(class_info->name, "ctui-daw Test Fifth") == 0 &&
          !class_info->instrument && class_info->events == 1 &&
          class_info->events_out == 1 && class_info->n_inputs == 0 &&
          class_info->n_outputs == 0 && daw_vst3_class_note_fx(class_info) &&
          !daw_vst3_class_note_fx(&bundle->classes[1]) &&
          !daw_vst3_class_note_fx(&bundle->classes[0]),
      "%s: the fifth, a note effect: MIDI in and out, no audio", how);
  const DAW_VST3_CLASS *class_name = &bundle->classes[0];
  const DAW_VST3_CLASS *other_class_info = &bundle->classes[1];

  DAW_TEST_ASSERT(
      strcmp(class_name->name, "ctui-daw Test Gain") == 0 &&
          strcmp(class_name->cid, "C7D1A0E16A2B4C3D9E8F706152433A01") == 0 &&
          strcmp(class_name->version, "1.0.0") == 0 && !class_name->instrument,
      "%s: the gain, an effect, its id (%s)", how, class_name->cid);
  DAW_TEST_ASSERT(
      class_name->n_inputs == 2 && !class_name->inputs[0].aux &&
          class_name->inputs[0].active && class_name->inputs[0].channels == 2 &&
          strcmp(class_name->inputs[1].name, "Sidechain") == 0 &&
          class_name->inputs[1].aux && !class_name->inputs[1].active &&
          class_name->n_outputs == 1 && class_name->events == 0,
      "%s: its buses -- main in, a sidechain off, main out", how);
  const DAW_VST3_PARAM *gain = param(class_name, "Gain");
  const DAW_VST3_PARAM *by = param(class_name, "Bypass");
  const DAW_VST3_PARAM *linked = param(class_name, "Linked");

  DAW_TEST_ASSERT(class_name->n_params == 5 && gain && gain->id == 0 &&
                      strcmp(gain->units, "dB") == 0 &&
                      strcmp(gain->short_title, "Gn") == 0 &&
                      gain->def == 0.5 && gain->steps == 0 &&
                      (gain->flags & DAW_VST3_CAN_AUTOMATE),
                  "%s: Gain from its own controller", how);
  DAW_TEST_ASSERT(by && by->steps == 1 && (by->flags & DAW_VST3_BYPASS),
                  "%s: Bypass, a switch, flagged", how);
  DAW_TEST_ASSERT(linked && linked->def == 1.0 &&
                      (linked->flags & DAW_VST3_HIDDEN),
                  "%s: the controller got the component's state and its "
                  "message (the host made it; Linked %g)",
                  how, linked ? linked->def : -1);
  DAW_TEST_ASSERT(
      strcmp(other_class_info->name, "ctui-daw Test Sine") == 0 &&
          other_class_info->instrument && other_class_info->events == 1 &&
          other_class_info->events_out == 0 &&
          other_class_info->n_inputs == 0 && other_class_info->n_outputs == 1 &&
          other_class_info->n_params == 6 &&
          other_class_info->params[0].id == 10 &&
          strcmp(other_class_info->params[0].title, "Level") == 0,
      "%s: the sine, an instrument and its own controller", how);
  DAW_TEST_ASSERT(other_class_info->n_midi == 32 &&
                      other_class_info->midi[0].channel == 0 &&
                      other_class_info->midi[0].controller == 7 &&
                      other_class_info->midi[0].id == 12 &&
                      other_class_info->midi[1].controller == 129 &&
                      other_class_info->midi[1].id == 12 &&
                      other_class_info->midi[31].channel == 15 &&
                      class_name->n_midi == 0,
                  "%s: its IMidiMapping's CC 7 and bend on each channel (%u)",
                  how, other_class_info->n_midi);
}

/* a timer handler counting its ticks and its references */
#ifndef _WIN32 /* the Linux run loop */
typedef struct {
  struct Steinberg_Linux_ITimerHandler h;
  int ticks, refs;
  struct Steinberg_Linux_IRunLoop *loop; /* set: unregisters itself */
} TICKER;

static Steinberg_tresult tk_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  (void)self;
  (void)iid;
  *object = NULL;

  return Steinberg_kNoInterface;
}
static Steinberg_uint32 tk_ref(void *self) {
  return (uint32_t)++((TICKER *)self)->refs;
}
static Steinberg_uint32 tk_rel(void *self) {
  return (uint32_t)--((TICKER *)self)->refs;
}
static void tk_tick(void *self) {
  TICKER *ticker = self;
  ticker->ticks++;

  if (ticker->loop) {
    ticker->loop->lpVtbl->unregisterTimer(ticker->loop, &ticker->h);
  }
}
static struct Steinberg_Linux_ITimerHandlerVtbl ticker_vt = {tk_qi, tk_ref,
                                                             tk_rel, tk_tick};

/* the run loop: the host context's (setHostContext's IRunLoop), an
 * editor's over the same tables, served by poll and dispatch */
static void test_run_loop(void) {
  struct Steinberg_FUnknown *app = daw_vst3_host_app();
  void *got = NULL;
  DAW_TEST_ASSERT(app->lpVtbl->queryInterface(app, Steinberg_Linux_IRunLoop_iid,
                                              &got) == Steinberg_kResultOk &&
                      got == daw_vst3_loop(),
                  "the host's context has the run loop");
  struct Steinberg_Linux_IRunLoop *loop = daw_vst3_loop();
  TICKER a = {{&ticker_vt}, 0, 0, NULL};
  TICKER b = {{&ticker_vt}, 0, 0, NULL};

  loop->lpVtbl->registerTimer(loop, &a.h, 0);
  b.loop = loop; /* unregisters itself as it ticks */
  loop->lpVtbl->registerTimer(loop, &b.h, 0);
  int timeout = -1;
  struct pollfd poll_fds[4];
  int count = daw_vst3_loop_poll(poll_fds, 4, &timeout);

  DAW_TEST_ASSERT(count == 0 && timeout >= 0 && timeout <= 1 && a.refs == 1 &&
                      daw_vst3_loop_timers() == 2,
                  "two timers held, the wait lowered to theirs (%d)", timeout);
  nanosleep(&(struct timespec){0, 2000000}, NULL);
  daw_vst3_loop_dispatch(poll_fds, count);
  DAW_TEST_ASSERT(a.ticks == 1 && b.ticks == 1 && b.refs == 0 &&
                      daw_vst3_loop_timers() == 1,
                  "both told; one unregistered itself in its tick, let go");
  /* an editor's: asked for anything else it answers as its frame;
   * what's left through it goes with it, the context's stays */
  DAW_VST3_LOOP *ed = daw_vst3_loop_new(app);
  struct Steinberg_Linux_IRunLoop *el = ed ? daw_vst3_loop_iface(ed) : NULL;
  TICKER c = {{&ticker_vt}, 0, 0, NULL};

  got = NULL;
  DAW_TEST_ASSERT(
      el &&
          el->lpVtbl->queryInterface(el, Steinberg_Vst_IHostApplication_iid,
                                     &got) == Steinberg_kResultOk &&
          got == app,
      "an editor's loop answers as its frame for the rest");

  if (el) {
    el->lpVtbl->registerTimer(el, &c.h, 5);
  }

  daw_vst3_loop_free(ed);
  DAW_TEST_ASSERT(c.refs == 0 && a.refs == 1 && daw_vst3_loop_timers() == 1,
                  "the editor's gone: its leftover let go, the context's kept");
  daw_vst3_loop_reset();
  DAW_TEST_ASSERT(a.refs == 0 && !daw_vst3_loop_timers() &&
                      loop->lpVtbl->unregisterTimer(loop, &a.h) ==
                          Steinberg_kInvalidArgument,
                  "reset: everything let go (before a module's unloaded)");
}

#endif

static void test_scan_here(void) {
  CTUI_BUF buf = {0};
  int ok = daw_vst3_scan(TEST_BUNDLE, &buf, NULL, NULL);
  DAW_VST3_BUNDLE bundle;
  char err[256] = "";

  DAW_TEST_ASSERT(
      ok && buf.s && daw_vst3_parse_scan(buf.s, &bundle, err, sizeof err),
      "the test bundle scanned in this process, read back (%s)", err);
  if (ok) {
    check_test_bundle(&bundle, "in process");
    daw_vst3_bundle_free(&bundle);
  }

  free(buf.s);
  buf = (CTUI_BUF){0};
  ok = daw_vst3_scan(VST3_TEST "/none.vst3", &buf, NULL, NULL);
  DAW_TEST_ASSERT(!ok && buf.s &&
                      daw_vst3_parse_scan(buf.s, &bundle, err, sizeof err) &&
                      bundle.error && !bundle.n_classes,
                  "no bundle there: a scan saying why (%s)",
                  bundle.error ? bundle.error : "");
  daw_vst3_bundle_free(&bundle);
  free(buf.s);
  DAW_TEST_ASSERT(!daw_vst3_parse_scan("{\"ctui-daw-vst3\": \"x\"}", &bundle,
                                       err, sizeof err) &&
                      !daw_vst3_parse_scan("[", &bundle, err, sizeof err),
                  "not a scan: refused");
}

static void test_find(void) {
  char so_path[4096];
  DAW_TEST_ASSERT(daw_vst3_bundle_so(TEST_BUNDLE, so_path, sizeof so_path) &&
                      strcmp(so_path, TEST_BUNDLE ARCH_SO("ctui-daw-test")) ==
                          0,
                  "a bundle's module for this machine (%s)", so_path);
  DAW_TEST_ASSERT(daw_vst3_bundle_so(TEST_BUNDLE "/", so_path, sizeof so_path),
                  "a trailing slash too");
  DAW_TEST_ASSERT(
      !daw_vst3_bundle_so(VST3_TEST "/none.vst3", so_path, sizeof so_path),
      "none there: 0");
  const char *dirs[] = {VST3_TEST, NULL};
  char **found = daw_vst3_find(dirs);

  DAW_TEST_ASSERT(found && found[0] && found[1] && found[2] && !found[3] &&
                      strcmp(found[0], CRASH_BUNDLE) == 0 &&
                      strcmp(found[2], TEST_BUNDLE) == 0,
                  "the bundles in a folder, sorted");
  daw_vst3_list_free(found);
  const char *top[] = {VST3_TEST "/..", NULL};
  found = daw_vst3_find(top);
  int count = 0;

  while (found && found[count]) {
    count++;
  }

  DAW_TEST_ASSERT(count == 3, "found in the folders under one (%d)", count);
  daw_vst3_list_free(found);

#ifdef _WIN32
  setenv("VST3_PATH", "/a;/b", 1);
#else
  setenv("VST3_PATH", "/a:/b", 1);
#endif
  char **paths = daw_vst3_search_paths();

  DAW_TEST_ASSERT(paths && strcmp(paths[0], "/a") == 0 &&
                      strcmp(paths[1], "/b") == 0 && !paths[2],
                  "$VST3_PATH's folders");
  daw_vst3_list_free(paths);
  unsetenv("VST3_PATH");
#ifdef _WIN32
  setenv("LOCALAPPDATA", "C:\\u\\Local", 1);
  setenv("COMMONPROGRAMFILES", "C:\\Common Files", 1);
  paths = daw_vst3_search_paths();
  DAW_TEST_ASSERT(
      paths && strcmp(paths[0], "C:/u/Local/Programs/Common/VST3") == 0 &&
          strcmp(paths[1], "C:/Common Files/VST3") == 0 && !paths[2],
      "else the SDK's two");
#else
  setenv("HOME", "/home/x", 1);
  paths = daw_vst3_search_paths();
  DAW_TEST_ASSERT(paths && strcmp(paths[0], "/home/x/.vst3") == 0 &&
                      strcmp(paths[1], "/usr/lib/vst3") == 0 &&
                      strcmp(paths[2], "/usr/local/lib/vst3") == 0,
                  "else the SDK's three");
#endif
  daw_vst3_list_free(paths);
}

static const DAW_VST3_BUNDLE *bundle_at(const DAW_VST3_PLUGINS *plugins,
                                        const char *path) {
  for (uint32_t i = 0; i < plugins->n; i++) {
    if (strcmp(plugins->bundles[i].path, path) == 0) {
      return &plugins->bundles[i];
    }
  }

  return NULL;
}

static void test_scan_child(void) {
  char cache[512];
  snprintf(cache, sizeof cache, "%s/cache/ctui-daw/vst3.json", dir);
  const char *bundles[] = {TEST_BUNDLE, CRASH_BUNDLE, HANG_BUNDLE,
                           VST3_TEST "/none.vst3", NULL};
  DAW_VST3_SCAN_OPTS opts = {VST3_HELPER, cache, SCAN_MS, 0};
  DAW_VST3_PLUGINS plugins;
  uint32_t scanned = 0;
  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&plugins, bundles, &opts, &scanned) &&
                      plugins.n == 4 && scanned == 3,
                  "four bundles, three scanned by the helper (%u)", scanned);
  const DAW_VST3_BUNDLE *bundle = bundle_at(&plugins, TEST_BUNDLE);
  const DAW_VST3_BUNDLE *other_bundle = bundle_at(&plugins, CRASH_BUNDLE);
  const DAW_VST3_BUNDLE *this_bundle = bundle_at(&plugins, HANG_BUNDLE);
  const DAW_VST3_BUNDLE *none = bundle_at(&plugins, VST3_TEST "/none.vst3");

  if (bundle) {
    check_test_bundle(bundle, "the helper's");
  }

  DAW_TEST_ASSERT(
      other_bundle && other_bundle->error &&
          strstr(other_bundle->error, "crashed") && !other_bundle->n_classes,
      "a plugin aborting as it's made: its scan says it crashed "
      "(%s)",
      other_bundle && other_bundle->error ? other_bundle->error : "");
  DAW_TEST_ASSERT(this_bundle && this_bundle->error &&
                      strstr(this_bundle->error, "timed out"),
                  "one hanging: timed out, killed (%s)",
                  this_bundle && this_bundle->error ? this_bundle->error : "");
  DAW_TEST_ASSERT(none && none->error, "none there: an error (%s)",
                  none && none->error ? none->error : "");
  const DAW_VST3_BUNDLE *at = NULL;
  const DAW_VST3_CLASS *sine =
      daw_vst3_class(&plugins, "C7D1A0E16A2B4C3D9E8F706152433A03", &at);

  DAW_TEST_ASSERT(sine && at == bundle && sine->instrument,
                  "a class found by its id, with its bundle");
  daw_vst3_plugins_free(&plugins);
  struct stat file_info;
  DAW_TEST_ASSERT(stat(cache, &file_info) == 0 && file_info.st_size > 0,
                  "the cache written, its folders made");

  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&plugins, bundles, &opts, &scanned) &&
                      plugins.n == 4 && scanned == 1,
                  "again: from the cache, a crash too; the one that timed out "
                  "tried again (%u scanned)",
                  scanned);
  bundle = bundle_at(&plugins, TEST_BUNDLE);
  other_bundle = bundle_at(&plugins, CRASH_BUNDLE);

  if (bundle) {
    check_test_bundle(bundle, "the cache's");
  }

  DAW_TEST_ASSERT(other_bundle && other_bundle->error &&
                      strstr(other_bundle->error, "crashed"),
                  "the crash remembered");
  daw_vst3_plugins_free(&plugins);

  /* a module changed: scanned again, the rest as they were */
  const char *so = TEST_BUNDLE ARCH_SO("ctui-daw-test");
  struct timespec before = {0, 0};

  daw_os_mtime(so, &before);
  daw_os_set_mtime(so, 12345);
  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&plugins, bundles, &opts, &scanned) &&
                      scanned == 2 && bundle_at(&plugins, TEST_BUNDLE) &&
                      !bundle_at(&plugins, TEST_BUNDLE)->error,
                  "a module changed: it and the timed out one scanned (%u)",
                  scanned);
  daw_vst3_plugins_free(&plugins);
  daw_os_set_mtime(so, before.tv_sec);

  DAW_VST3_SCAN_OPTS bad = {VST3_TEST "/no-helper", NULL, SCAN_MS, 0};
  DAW_TEST_ASSERT(
      daw_vst3_scan_bundles(&plugins, bundles, &bad, &scanned) &&
          bundle_at(&plugins, TEST_BUNDLE) &&
          strstr(bundle_at(&plugins, TEST_BUNDLE)->error, "couldn't"),
      "no helper: each bundle says so, nothing cached (%s)",
      bundle_at(&plugins, TEST_BUNDLE) ? bundle_at(&plugins, TEST_BUNDLE)->error
                                       : "");
  daw_vst3_plugins_free(&plugins);

  setenv("CTUI_DAW_VST3", "/x/helper", 1);
  char path[512];

  DAW_TEST_ASSERT(daw_vst3_helper_path(path, sizeof path) &&
                      strcmp(path, "/x/helper") == 0,
                  "$CTUI_DAW_VST3 names the helper");
  unsetenv("CTUI_DAW_VST3");
  setenv("XDG_CACHE_HOME", "/c", 1);
  DAW_TEST_ASSERT(daw_vst3_cache_path(path, sizeof path) &&
                      strcmp(path, "/c/ctui-daw/vst3.json") == 0,
                  "the cache under $XDG_CACHE_HOME");
}

/* m7 e5c: the block's notes and expressions as the plugin's events --
 * ids given where it takes expressions, a chord's copies of one id each
 * its own, an off by id and pitch; pitch as tuning, pressure (no type
 * for it) as poly pressure, timbre (none) dropped; a plugin with none
 * plain notes */
static void test_lists(void) {
  DAW_BRIDGE_SHM *shm = calloc(1, sizeof *shm);
  DAW_VST3_EVENTS events;

  if (!shm || !daw_vst3_events_init(&events, 64)) {
    DAW_TEST_ASSERT(0, "made");
    free(shm);
    return;
  }

  DAW_VST3_NX next;
  memset(&next, 0, sizeof next);
  next.on = 1;
  next.type[DAW_EXPR_PITCH] = Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID;
  next.type[DAW_EXPR_PRESSURE] = next.type[DAW_EXPR_TIMBRE] = -1;
  shm->n_notes = 3;
  shm->notes[0] = (DAW_NOTE_AT){0, {1, 60, 1.0f, 3}};
  shm->notes[1] = (DAW_NOTE_AT){0, {1, 64, 1.0f, 3}};
  shm->notes[2] = (DAW_NOTE_AT){20, {0, 64, 0.0f, 3}};
  shm->n_events = 3;
  shm->events[0] =
      (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_PRESSURE, 0.5f};
  shm->events[1] =
      (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_PITCH, 12.0f};
  shm->events[2] =
      (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_TIMBRE, 0.5f};
  daw_vst3_events_from(&events, shm, &next, NULL);
  const struct Steinberg_Vst_Event *event = events.ev;
  const int onset =
      events.n == 7 &&
      event[0].type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent &&
      event[0].Steinberg_Vst_Event_noteOn.noteId == 0 &&
      event[1].Steinberg_Vst_Event_noteOn.noteId == 1;
  const int press =
      onset &&
      event[2].type == Steinberg_Vst_Event_EventTypes_kPolyPressureEvent &&
      event[2].sampleOffset == 10 &&
      event[2].Steinberg_Vst_Event_polyPressure.pitch == 60 &&
      event[2].Steinberg_Vst_Event_polyPressure.noteId == 0 &&
      event[3].Steinberg_Vst_Event_polyPressure.pitch == 64 &&
      event[3].Steinberg_Vst_Event_polyPressure.pressure == 0.5f;
  const int tune =
      onset &&
      event[4].type ==
          Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent &&
      event[4].Steinberg_Vst_Event_noteExpressionValue.value ==
          0.5 + 12.0 / 240 &&
      event[5].Steinberg_Vst_Event_noteExpressionValue.noteId == 1;
  const int off =
      onset && event[6].type == Steinberg_Vst_Event_EventTypes_kNoteOffEvent &&
      event[6].sampleOffset == 20 &&
      event[6].Steinberg_Vst_Event_noteOff.noteId == 1 && next.n == 1 &&
      next.note[0].pitch == 60;

  DAW_TEST_ASSERT(onset && press && tune && off,
                  "a chord of one id: two noteIds, both pressed (poly "
                  "pressure) and tuned, the timbre dropped, 64's off its "
                  "own (%d events)",
                  (int)events.n);
  DAW_TEST_ASSERT(
      daw_vst3_nx_value(Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID,
                        DAW_EXPR_PITCH, 200.0f) == 1.0 &&
          daw_vst3_nx_value(100000, DAW_EXPR_PITCH, -24.0f) == 0.25 &&
          daw_vst3_nx_value(100000, DAW_EXPR_TIMBRE, 0.3f) == (double)0.3f,
      "values: tuning clamped, another type's pitch over +-48, "
      "a timbre as it is");
  next.on = 0;
  next.n = 0;
  daw_vst3_events_from(&events, shm, &next, NULL);
  DAW_TEST_ASSERT(events.n == 3 &&
                      events.ev[0].Steinberg_Vst_Event_noteOn.noteId == -1 &&
                      events.ev[2].Steinberg_Vst_Event_noteOff.noteId == -1,
                  "none taken: the notes alone, no ids");
  daw_vst3_events_free(&events);
  free(shm);
}

int main(void) {
  test_lists();
  if (!mkdtemp(dir)) {
    return 1;
  }

  test_strings();
  test_stream();
#ifndef _WIN32
  test_run_loop();
#endif
  test_scan_here();
  test_find();
  test_scan_child();

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
