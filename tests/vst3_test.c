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
  const char *s = "e\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80";
  Steinberg_char16 w[16];
  daw_vst3_utf16(s, w, 16);
  DAW_TEST_ASSERT((uint16_t)w[1] == 0xe9 && (uint16_t)w[2] == 0x20ac &&
                      (uint16_t)w[3] == 0xd83d && (uint16_t)w[4] == 0xde00 &&
                      w[5] == 0,
                  "UTF-8 to UTF-16: a pair for a character past the BMP");
  char back[32];
  daw_vst3_utf8(w, 16, back, sizeof back);
  DAW_TEST_ASSERT(strcmp(back, s) == 0, "and back the same bytes");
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

  Steinberg_TUID id, back_id;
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
  DAW_VST3_STREAM s;
  daw_vst3_stream_init(&s, NULL, 0);
  struct Steinberg_IBStream *b = daw_vst3_stream(&s);
  int32_t n = 0;
  char hello[] = "hello";
  b->lpVtbl->write(b, hello, 5, &n);
  int64_t at = 0;
  b->lpVtbl->seek(b, 8, Steinberg_IBStream_IStreamSeekMode_kIBSeekSet, &at);
  b->lpVtbl->write(b, hello, 2, &n);
  DAW_TEST_ASSERT(s.len == 10 && s.data[5] == 0 && s.data[7] == 0 &&
                      memcmp(s.data + 8, "he", 2) == 0,
                  "a write past the end: zeroes between");
  b->lpVtbl->seek(b, -10, Steinberg_IBStream_IStreamSeekMode_kIBSeekEnd, &at);
  char got[16] = {0};
  b->lpVtbl->read(b, got, 16, &n);
  DAW_TEST_ASSERT(at == 0 && n == 10 && memcmp(got, "hello", 5) == 0,
                  "read back from the start, as much as there is (%d)", n);
  DAW_TEST_ASSERT(b->lpVtbl->seek(b, -1,
                                  Steinberg_IBStream_IStreamSeekMode_kIBSeekSet,
                                  &at) != Steinberg_kResultOk,
                  "no seeking before the start");
  void *q = daw_vst3_query(&s, Steinberg_IBStream_iid);
  DAW_TEST_ASSERT(q == &s && s.refs == 2, "the stream is an IBStream");
  daw_vst3_release(q);
  daw_vst3_stream_free(&s);

  /* a message as a plugin asks the host for one */
  struct Steinberg_Vst_IHostApplication *app =
      daw_vst3_query(daw_vst3_host_app(), Steinberg_Vst_IHostApplication_iid);
  Steinberg_TUID cid, iid;
  memcpy(cid, Steinberg_Vst_IMessage_iid, 16);
  memcpy(iid, Steinberg_Vst_IMessage_iid, 16);
  struct Steinberg_Vst_IMessage *m = NULL;
  DAW_TEST_ASSERT(app &&
                      app->lpVtbl->createInstance(app, cid, iid, (void **)&m) ==
                          Steinberg_kResultOk &&
                      m,
                  "the host makes a message");
  if (!m) {
    return;
  }
  m->lpVtbl->setMessageID(m, "id");
  struct Steinberg_Vst_IAttributeList *a = m->lpVtbl->getAttributes(m);
  a->lpVtbl->setInt(a, "i", -7);
  a->lpVtbl->setFloat(a, "f", 0.25);
  Steinberg_char16 w[8], wb[8];
  daw_vst3_utf16("abc", w, 8);
  a->lpVtbl->setString(a, "s", w);
  a->lpVtbl->setBinary(a, "b", "xyz", 3);
  a->lpVtbl->setInt(a, "i", 9); /* replaced */
  Steinberg_int64 i = 0;
  double f = 0;
  const void *bin = NULL;
  uint32_t size = 0;
  DAW_TEST_ASSERT(
      strcmp(m->lpVtbl->getMessageID(m), "id") == 0 &&
          a->lpVtbl->getInt(a, "i", &i) == Steinberg_kResultOk && i == 9 &&
          a->lpVtbl->getFloat(a, "f", &f) == Steinberg_kResultOk && f == 0.25 &&
          a->lpVtbl->getString(a, "s", wb, sizeof wb) == Steinberg_kResultOk &&
          wb[0] == 'a' && wb[3] == 0 &&
          a->lpVtbl->getBinary(a, "b", &bin, &size) == Steinberg_kResultOk &&
          size == 3 && memcmp(bin, "xyz", 3) == 0,
      "its attributes: int, float, string, binary, as set");
  DAW_TEST_ASSERT(a->lpVtbl->getFloat(a, "i", &f) != Steinberg_kResultOk &&
                      a->lpVtbl->getInt(a, "none", &i) != Steinberg_kResultOk,
                  "another type or no such attribute: false");
  daw_vst3_utf16("abcdef", w, 8);
  a->lpVtbl->setString(a, "s", w);
  DAW_TEST_ASSERT(a->lpVtbl->getString(a, "s", wb, 3 * sizeof(*wb)) ==
                          Steinberg_kResultOk &&
                      wb[0] == 'a' && wb[1] == 'b' && wb[2] == 0,
                  "a string read into less room: cut, 0-terminated");
  m->lpVtbl->release(m);
  daw_vst3_release(app);
}

static const DAW_VST3_PARAM *param(const DAW_VST3_CLASS *c, const char *t) {
  for (uint32_t i = 0; c && i < c->n_params; i++) {
    if (strcmp(c->params[i].title, t) == 0) {
      return &c->params[i];
    }
  }
  return NULL;
}

/* the test plugin's three classes, as a scan gives them */
static void check_test_bundle(const DAW_VST3_BUNDLE *b, const char *how) {
  DAW_TEST_ASSERT(!b->error && b->n_classes == 3 &&
                      strcmp(b->vendor, "ctui-daw tests") == 0,
                  "%s: its three audio classes (not the controller)", how);
  if (b->n_classes != 3) {
    return;
  }
  const DAW_VST3_CLASS *f = &b->classes[2];
  DAW_TEST_ASSERT(
      strcmp(f->name, "ctui-daw Test Fifth") == 0 && !f->instrument &&
          f->events == 1 && f->events_out == 1 && f->n_inputs == 0 &&
          f->n_outputs == 0 && daw_vst3_class_note_fx(f) &&
          !daw_vst3_class_note_fx(&b->classes[1]) &&
          !daw_vst3_class_note_fx(&b->classes[0]),
      "%s: the fifth, a note effect: MIDI in and out, no audio", how);
  const DAW_VST3_CLASS *g = &b->classes[0], *s = &b->classes[1];
  DAW_TEST_ASSERT(strcmp(g->name, "ctui-daw Test Gain") == 0 &&
                      strcmp(g->cid, "C7D1A0E16A2B4C3D9E8F706152433A01") == 0 &&
                      strcmp(g->version, "1.0.0") == 0 && !g->instrument,
                  "%s: the gain, an effect, its id (%s)", how, g->cid);
  DAW_TEST_ASSERT(g->n_inputs == 2 && !g->inputs[0].aux &&
                      g->inputs[0].active && g->inputs[0].channels == 2 &&
                      strcmp(g->inputs[1].name, "Sidechain") == 0 &&
                      g->inputs[1].aux && !g->inputs[1].active &&
                      g->n_outputs == 1 && g->events == 0,
                  "%s: its buses -- main in, a sidechain off, main out", how);
  const DAW_VST3_PARAM *gain = param(g, "Gain"), *by = param(g, "Bypass"),
                       *linked = param(g, "Linked");
  DAW_TEST_ASSERT(g->n_params == 5 && gain && gain->id == 0 &&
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
  DAW_TEST_ASSERT(strcmp(s->name, "ctui-daw Test Sine") == 0 && s->instrument &&
                      s->events == 1 && s->events_out == 0 &&
                      s->n_inputs == 0 && s->n_outputs == 1 &&
                      s->n_params == 6 && s->params[0].id == 10 &&
                      strcmp(s->params[0].title, "Level") == 0,
                  "%s: the sine, an instrument and its own controller", how);
  DAW_TEST_ASSERT(s->n_midi == 32 && s->midi[0].channel == 0 &&
                      s->midi[0].controller == 7 && s->midi[0].id == 12 &&
                      s->midi[1].controller == 129 && s->midi[1].id == 12 &&
                      s->midi[31].channel == 15 && g->n_midi == 0,
                  "%s: its IMidiMapping's CC 7 and bend on each channel (%u)",
                  how, s->n_midi);
}

/* a timer handler counting its ticks and its references */
#ifndef _WIN32 /* the Linux run loop */
typedef struct {
  struct Steinberg_Linux_ITimerHandler h;
  int ticks, refs;
  struct Steinberg_Linux_IRunLoop *loop; /* set: unregisters itself */
} TICKER;

static Steinberg_tresult tk_qi(void *s, const Steinberg_TUID iid, void **o) {
  (void)s;
  (void)iid;
  *o = NULL;
  return Steinberg_kNoInterface;
}
static Steinberg_uint32 tk_ref(void *s) {
  return (uint32_t)++((TICKER *)s)->refs;
}
static Steinberg_uint32 tk_rel(void *s) {
  return (uint32_t)--((TICKER *)s)->refs;
}
static void tk_tick(void *s) {
  TICKER *t = s;
  t->ticks++;
  if (t->loop) {
    t->loop->lpVtbl->unregisterTimer(t->loop, &t->h);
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
  struct Steinberg_Linux_IRunLoop *l = daw_vst3_loop();
  TICKER a = {{&ticker_vt}, 0, 0, NULL}, b = {{&ticker_vt}, 0, 0, NULL};
  l->lpVtbl->registerTimer(l, &a.h, 0);
  b.loop = l; /* unregisters itself as it ticks */
  l->lpVtbl->registerTimer(l, &b.h, 0);
  int timeout = -1;
  struct pollfd p[4];
  int n = daw_vst3_loop_poll(p, 4, &timeout);
  DAW_TEST_ASSERT(n == 0 && timeout >= 0 && timeout <= 1 && a.refs == 1 &&
                      daw_vst3_loop_timers() == 2,
                  "two timers held, the wait lowered to theirs (%d)", timeout);
  nanosleep(&(struct timespec){0, 2000000}, NULL);
  daw_vst3_loop_dispatch(p, n);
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
                      l->lpVtbl->unregisterTimer(l, &a.h) ==
                          Steinberg_kInvalidArgument,
                  "reset: everything let go (before a module's unloaded)");
}

#endif

static void test_scan_here(void) {
  CTUI_BUF b = {0};
  int ok = daw_vst3_scan(TEST_BUNDLE, &b, NULL, NULL);
  DAW_VST3_BUNDLE bundle;
  char err[256] = "";
  DAW_TEST_ASSERT(
      ok && b.s && daw_vst3_parse_scan(b.s, &bundle, err, sizeof err),
      "the test bundle scanned in this process, read back (%s)", err);
  if (ok) {
    check_test_bundle(&bundle, "in process");
    daw_vst3_bundle_free(&bundle);
  }
  free(b.s);
  b = (CTUI_BUF){0};
  ok = daw_vst3_scan(VST3_TEST "/none.vst3", &b, NULL, NULL);
  DAW_TEST_ASSERT(!ok && b.s &&
                      daw_vst3_parse_scan(b.s, &bundle, err, sizeof err) &&
                      bundle.error && !bundle.n_classes,
                  "no bundle there: a scan saying why (%s)",
                  bundle.error ? bundle.error : "");
  daw_vst3_bundle_free(&bundle);
  free(b.s);
  DAW_TEST_ASSERT(!daw_vst3_parse_scan("{\"ctui-daw-vst3\": \"x\"}", &bundle,
                                       err, sizeof err) &&
                      !daw_vst3_parse_scan("[", &bundle, err, sizeof err),
                  "not a scan: refused");
}

static void test_find(void) {
  char so[4096];
  DAW_TEST_ASSERT(daw_vst3_bundle_so(TEST_BUNDLE, so, sizeof so) &&
                      strcmp(so, TEST_BUNDLE ARCH_SO("ctui-daw-test")) == 0,
                  "a bundle's module for this machine (%s)", so);
  DAW_TEST_ASSERT(daw_vst3_bundle_so(TEST_BUNDLE "/", so, sizeof so),
                  "a trailing slash too");
  DAW_TEST_ASSERT(!daw_vst3_bundle_so(VST3_TEST "/none.vst3", so, sizeof so),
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
  int n = 0;
  while (found && found[n]) {
    n++;
  }
  DAW_TEST_ASSERT(n == 3, "found in the folders under one (%d)", n);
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

static const DAW_VST3_BUNDLE *bundle_at(const DAW_VST3_PLUGINS *p,
                                        const char *path) {
  for (uint32_t i = 0; i < p->n; i++) {
    if (strcmp(p->bundles[i].path, path) == 0) {
      return &p->bundles[i];
    }
  }
  return NULL;
}

static void test_scan_child(void) {
  char cache[512];
  snprintf(cache, sizeof cache, "%s/cache/ctui-daw/vst3.json", dir);
  const char *bundles[] = {TEST_BUNDLE, CRASH_BUNDLE, HANG_BUNDLE,
                           VST3_TEST "/none.vst3", NULL};
  DAW_VST3_SCAN_OPTS o = {VST3_HELPER, cache, SCAN_MS, 0};
  DAW_VST3_PLUGINS p;
  uint32_t scanned = 0;
  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&p, bundles, &o, &scanned) &&
                      p.n == 4 && scanned == 3,
                  "four bundles, three scanned by the helper (%u)", scanned);
  const DAW_VST3_BUNDLE *t = bundle_at(&p, TEST_BUNDLE),
                        *c = bundle_at(&p, CRASH_BUNDLE),
                        *h = bundle_at(&p, HANG_BUNDLE),
                        *none = bundle_at(&p, VST3_TEST "/none.vst3");
  if (t) {
    check_test_bundle(t, "the helper's");
  }
  DAW_TEST_ASSERT(c && c->error && strstr(c->error, "crashed") && !c->n_classes,
                  "a plugin aborting as it's made: its scan says it crashed "
                  "(%s)",
                  c && c->error ? c->error : "");
  DAW_TEST_ASSERT(h && h->error && strstr(h->error, "timed out"),
                  "one hanging: timed out, killed (%s)",
                  h && h->error ? h->error : "");
  DAW_TEST_ASSERT(none && none->error, "none there: an error (%s)",
                  none && none->error ? none->error : "");
  const DAW_VST3_BUNDLE *at = NULL;
  const DAW_VST3_CLASS *sine =
      daw_vst3_class(&p, "C7D1A0E16A2B4C3D9E8F706152433A03", &at);
  DAW_TEST_ASSERT(sine && at == t && sine->instrument,
                  "a class found by its id, with its bundle");
  daw_vst3_plugins_free(&p);
  struct stat st;
  DAW_TEST_ASSERT(stat(cache, &st) == 0 && st.st_size > 0,
                  "the cache written, its folders made");

  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&p, bundles, &o, &scanned) &&
                      p.n == 4 && scanned == 1,
                  "again: from the cache, a crash too; the one that timed out "
                  "tried again (%u scanned)",
                  scanned);
  t = bundle_at(&p, TEST_BUNDLE);
  c = bundle_at(&p, CRASH_BUNDLE);
  if (t) {
    check_test_bundle(t, "the cache's");
  }
  DAW_TEST_ASSERT(c && c->error && strstr(c->error, "crashed"),
                  "the crash remembered");
  daw_vst3_plugins_free(&p);

  /* a module changed: scanned again, the rest as they were */
  const char *so = TEST_BUNDLE ARCH_SO("ctui-daw-test");
  struct timespec before = {0, 0};
  daw_os_mtime(so, &before);
  daw_os_set_mtime(so, 12345);
  DAW_TEST_ASSERT(
      daw_vst3_scan_bundles(&p, bundles, &o, &scanned) && scanned == 2 &&
          bundle_at(&p, TEST_BUNDLE) && !bundle_at(&p, TEST_BUNDLE)->error,
      "a module changed: it and the timed out one scanned (%u)", scanned);
  daw_vst3_plugins_free(&p);
  daw_os_set_mtime(so, before.tv_sec);

  DAW_VST3_SCAN_OPTS bad = {VST3_TEST "/no-helper", NULL, SCAN_MS, 0};
  DAW_TEST_ASSERT(daw_vst3_scan_bundles(&p, bundles, &bad, &scanned) &&
                      bundle_at(&p, TEST_BUNDLE) &&
                      strstr(bundle_at(&p, TEST_BUNDLE)->error, "couldn't"),
                  "no helper: each bundle says so, nothing cached (%s)",
                  bundle_at(&p, TEST_BUNDLE) ? bundle_at(&p, TEST_BUNDLE)->error
                                             : "");
  daw_vst3_plugins_free(&p);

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
  DAW_BRIDGE_SHM *s = calloc(1, sizeof *s);
  DAW_VST3_EVENTS e;
  if (!s || !daw_vst3_events_init(&e, 64)) {
    DAW_TEST_ASSERT(0, "made");
    free(s);
    return;
  }
  DAW_VST3_NX x;
  memset(&x, 0, sizeof x);
  x.on = 1;
  x.type[DAW_EXPR_PITCH] = Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID;
  x.type[DAW_EXPR_PRESSURE] = x.type[DAW_EXPR_TIMBRE] = -1;
  s->n_notes = 3;
  s->notes[0] = (DAW_NOTE_AT){0, {1, 60, 1.0f, 3}};
  s->notes[1] = (DAW_NOTE_AT){0, {1, 64, 1.0f, 3}};
  s->notes[2] = (DAW_NOTE_AT){20, {0, 64, 0.0f, 3}};
  s->n_events = 3;
  s->events[0] =
      (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_PRESSURE, 0.5f};
  s->events[1] = (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_PITCH, 12.0f};
  s->events[2] = (DAW_BRIDGE_EVENT){10, DAW_EV_EXPR, 3, DAW_EXPR_TIMBRE, 0.5f};
  daw_vst3_events_from(&e, s, &x, NULL);
  const struct Steinberg_Vst_Event *v = e.ev;
  const int ons = e.n == 7 &&
                  v[0].type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent &&
                  v[0].Steinberg_Vst_Event_noteOn.noteId == 0 &&
                  v[1].Steinberg_Vst_Event_noteOn.noteId == 1;
  const int press =
      ons && v[2].type == Steinberg_Vst_Event_EventTypes_kPolyPressureEvent &&
      v[2].sampleOffset == 10 &&
      v[2].Steinberg_Vst_Event_polyPressure.pitch == 60 &&
      v[2].Steinberg_Vst_Event_polyPressure.noteId == 0 &&
      v[3].Steinberg_Vst_Event_polyPressure.pitch == 64 &&
      v[3].Steinberg_Vst_Event_polyPressure.pressure == 0.5f;
  const int tune =
      ons &&
      v[4].type == Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent &&
      v[4].Steinberg_Vst_Event_noteExpressionValue.value == 0.5 + 12.0 / 240 &&
      v[5].Steinberg_Vst_Event_noteExpressionValue.noteId == 1;
  const int off =
      ons && v[6].type == Steinberg_Vst_Event_EventTypes_kNoteOffEvent &&
      v[6].sampleOffset == 20 && v[6].Steinberg_Vst_Event_noteOff.noteId == 1 &&
      x.n == 1 && x.note[0].pitch == 60;
  DAW_TEST_ASSERT(ons && press && tune && off,
                  "a chord of one id: two noteIds, both pressed (poly "
                  "pressure) and tuned, the timbre dropped, 64's off its "
                  "own (%d events)",
                  (int)e.n);
  DAW_TEST_ASSERT(
      daw_vst3_nx_value(Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID,
                        DAW_EXPR_PITCH, 200.0f) == 1.0 &&
          daw_vst3_nx_value(100000, DAW_EXPR_PITCH, -24.0f) == 0.25 &&
          daw_vst3_nx_value(100000, DAW_EXPR_TIMBRE, 0.3f) == (double)0.3f,
      "values: tuning clamped, another type's pitch over +-48, "
      "a timbre as it is");
  x.on = 0;
  x.n = 0;
  daw_vst3_events_from(&e, s, &x, NULL);
  DAW_TEST_ASSERT(e.n == 3 && e.ev[0].Steinberg_Vst_Event_noteOn.noteId == -1 &&
                      e.ev[2].Steinberg_Vst_Event_noteOff.noteId == -1,
                  "none taken: the notes alone, no ids");
  daw_vst3_events_free(&e);
  free(s);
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
