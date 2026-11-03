/* vst3host: a Windows VST3 plugin measured under wine (ctui-wm's
 * notes/vst-replace.md: Kilohearts', iZotope's -- VST3s with no Linux
 * build). The helper's own C over Steinberg's C API (src/vst3/host.c,
 * lists.c, instance.c), the plugin's DLL loaded, no editor, no display.
 *
 *   vst3host BUNDLE classes
 *   vst3host BUNDLE params PRESET              every parameter: id, title,
 *                                              units, normalized, display
 *   vst3host BUNDLE sweep PRESET ID N          ID's display at N + 1 steps
 *   vst3host BUNDLE state PRESET OUT [id=v..]  the component's state after
 *                                              the changes, raw, into OUT
 *   vst3host BUNDLE proc PRESET IN OUT [id=v..]
 *       IN (raw float32 stereo, interleaved) through the plugin into OUT;
 *       the changes at the first frame; stderr: its latency
 *   vst3host BUNDLE bench PRESET IN BLOCK...
 *       IN looped through BENCH_INST instances (1) a block at a time, each
 *       size for BENCH_SECONDS (5) of audio, BENCH_PASSES times (5) after a
 *       pass not counted: realtime processing, the time inside process()
 *       only, one thread (BENCH_CPU pins it). One line of JSON on stdout:
 *       the load, each size's passes, the process' whole CPU over them (a
 *       plugin's own threads show there), the output against the input
 *       (ctui-wm's notes/daw-compare.md)
 *
 * BUNDLE a .vst3 bundle (Contents/x86_64-win/NAME.vst3 in it) or its
 * DLL; PRESET a .vstpreset (ctui-daw's import keeps a VST3's FL state as
 * one) -- its class and state -- or "-": the first audio class at its
 * defaults (VST3HOST_CLASS=substring picks another by name). id=v a
 * parameter's normalized value. 48 kHz (RATE=hz another), blocks of 256,
 * 120 BPM playing.
 * tools/winhost/run.sh runs it in a scratch prefix. */

#include <windows.h>

#include <psapi.h>

#include <fcntl.h>
#include <io.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/plugins/vstpreset.h"
#include "vst3/instance.h"
#include "vst3/lists.h"

static double RATE = 48000.0;
#define BLOCK 256
#define MAX_BLOCK 4096 /* bench's largest */

static void die(const char *why) {
  fprintf(stderr, "vst3host: %s\n", why);
  exit(1);
}

static void *slurp(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "vst3host: can't open %s\n", path);
    exit(1);
  }
  fseek(f, 0, SEEK_END);
  const long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  void *p = malloc(len > 0 ? (size_t)len : 1);
  if (!p || fread(p, 1, (size_t)len, f) != (size_t)len) {
    die("read failed");
  }
  fclose(f);
  *n = (size_t)len;
  return p;
}

/* the bundle's DLL: BUNDLE/Contents/x86_64-win/NAME.vst3 when BUNDLE is
 * a directory, else BUNDLE itself */
static HMODULE load(const char *bundle) {
  char path[4096];
  const DWORD a = GetFileAttributesA(bundle);
  if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
    const char *base = strrchr(bundle, '\\');
    const char *b2 = strrchr(bundle, '/');
    base = b2 > base ? b2 : base;
    base = base ? base + 1 : bundle;
    snprintf(path, sizeof path, "%s/Contents/x86_64-win/%s", bundle, base);
  } else {
    snprintf(path, sizeof path, "%s", bundle);
  }
  HMODULE h = LoadLibraryA(path);
  if (!h) {
    fprintf(stderr, "vst3host: LoadLibrary %s: error %lu\n", path,
            GetLastError());
    exit(1);
  }
  typedef BOOL (*INIT)(void);
  INIT init = (INIT)(void (*)(void))GetProcAddress(h, "InitDll");
  if (init && !init()) {
    die("its InitDll failed");
  }
  return h;
}

static struct Steinberg_IPluginFactory *factory_of(HMODULE h) {
  typedef struct Steinberg_IPluginFactory *(*GET)(void);
  GET get = (GET)(void (*)(void))GetProcAddress(h, "GetPluginFactory");
  struct Steinberg_IPluginFactory *f = get ? get() : NULL;
  if (!f) {
    die("no plugin factory");
  }
  struct Steinberg_IPluginFactory3 *f3 =
      daw_vst3_query(f, Steinberg_IPluginFactory3_iid);
  if (f3) {
    f3->lpVtbl->setHostContext(f3, daw_vst3_host_app());
    daw_vst3_release(f3);
  }
  return f;
}

static void classes(struct Steinberg_IPluginFactory *f) {
  const int n = f->lpVtbl->countClasses(f);
  for (int i = 0; i < n; i++) {
    struct Steinberg_PClassInfo c;
    if (f->lpVtbl->getClassInfo(f, i, &c) == Steinberg_kResultOk) {
      char hex[33];
      daw_vst3_tuid_com(c.cid); /* printed as a .vstpreset names it */
      daw_vst3_tuid_hex(c.cid, hex);
      printf("%s\t%.32s\t%.64s\n", hex, c.category, c.name);
    }
  }
}

/* the class: the preset's, else the first audio class (whose name holds
 * VST3HOST_CLASS, if set) */
static int pick(struct Steinberg_IPluginFactory *f, const char *hex,
                Steinberg_TUID cid) {
  if (hex) {
    if (!daw_vst3_tuid_parse(hex, cid)) {
      return 0;
    }
    daw_vst3_tuid_com(cid);
    return 1;
  }
  const char *want = getenv("VST3HOST_CLASS");
  const int n = f->lpVtbl->countClasses(f);
  for (int i = 0; i < n; i++) {
    struct Steinberg_PClassInfo c;
    if (f->lpVtbl->getClassInfo(f, i, &c) == Steinberg_kResultOk &&
        !strcmp(c.category, "Audio Module Class") &&
        (!want || strstr(c.name, want))) {
      memcpy(cid, c.cid, sizeof(Steinberg_TUID));
      return 1;
    }
  }
  return 0;
}

/* the state blob (vst3proto.h's: component, controller) into the
 * instance, VST3's order */
static void set_state(DAW_VST3_INSTANCE *in, const uint8_t *d, size_t len) {
  uint32_t cl, tl;
  if (len < 8 || (memcpy(&cl, d, 4), cl > len - 8) ||
      (memcpy(&tl, d + 4 + cl, 4), tl != len - 8 - cl)) {
    die("a state blob that isn't one");
  }
  DAW_VST3_STREAM comp;
  daw_vst3_stream_init(&comp, d + 4, cl);
  if (in->comp->lpVtbl->setState(in->comp, daw_vst3_stream(&comp)) !=
      Steinberg_kResultOk) {
    fprintf(stderr, "vst3host: its component refused the state\n");
  }
  if (in->ctl) {
    comp.pos = 0;
    in->ctl->lpVtbl->setComponentState(in->ctl, daw_vst3_stream(&comp));
    if (in->ctl_own && tl) {
      DAW_VST3_STREAM ctl;
      daw_vst3_stream_init(&ctl, d + 8 + cl, tl);
      in->ctl->lpVtbl->setState(in->ctl, daw_vst3_stream(&ctl));
      daw_vst3_stream_free(&ctl);
    }
  }
  daw_vst3_stream_free(&comp);
}

/* this thread's messages served a while (VST3HOST_WAIT_MS, 50 ms): what
 * a plugin posts itself runs (Kilohearts load a state's sample so, once
 * active: a Convolver was measured without its response before) */
static void settle(void) {
  const char *e = getenv("VST3HOST_WAIT_MS");
  const DWORD ms = e ? (DWORD)strtoul(e, NULL, 10) : 50, t0 = GetTickCount();
  for (;;) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }
    const DWORD gone = GetTickCount() - t0;
    if (gone >= ms) {
      return;
    }
    MsgWaitForMultipleObjects(0, NULL, FALSE, ms - gone, QS_ALLINPUT);
  }
}

typedef struct {
  struct Steinberg_Vst_AudioBusBuffers ins[8], outs[8];
  float *in_ptr[8][8], *out_ptr[8][8];
  float buf[2][8][8][MAX_BLOCK]; /* [in/out][bus][channel][frame] */
  int32_t n_in, n_out;
  DAW_VST3_EVENTS events, out_events;
  DAW_VST3_CHANGES changes, out_changes;
  struct Steinberg_Vst_ProcessContext ctx;
  double frame;
} RUN;

static int g_max_block = BLOCK;
static int32_t g_mode = Steinberg_Vst_ProcessModes_kOffline;

/* the buses stereo (or the plugin's own), all activated; processing set
 * up and started */
static void start(DAW_VST3_INSTANCE *in, RUN *r) {
  struct Steinberg_Vst_IComponent *c = in->comp;
  struct Steinberg_Vst_IAudioProcessor *p = in->proc;
  r->n_in = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                   Steinberg_Vst_BusDirections_kInput);
  r->n_out = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                    Steinberg_Vst_BusDirections_kOutput);
  if (r->n_in < 0 || r->n_in > 8 || r->n_out < 1 || r->n_out > 8) {
    die("its buses: past 8, or no output");
  }
  Steinberg_Vst_SpeakerArrangement a[2][8];
  for (int dir = 0; dir < 2; dir++) {
    for (int32_t i = 0; i < (dir ? r->n_out : r->n_in); i++) {
      struct Steinberg_Vst_BusInfo bi;
      memset(&bi, 0, sizeof bi);
      c->lpVtbl->getBusInfo(c, Steinberg_Vst_MediaTypes_kAudio, dir, i, &bi);
      a[dir][i] = bi.channelCount == 1 ? Steinberg_Vst_SpeakerArr_kMono
                                       : Steinberg_Vst_SpeakerArr_kStereo;
    }
  }
  p->lpVtbl->setBusArrangements(p, a[0], r->n_in, a[1], r->n_out);
  for (int dir = 0; dir < 2; dir++) {
    for (int32_t i = 0; i < (dir ? r->n_out : r->n_in); i++) {
      Steinberg_Vst_SpeakerArrangement sa = 0;
      int ch = 2;
      if (p->lpVtbl->getBusArrangement(p, dir, i, &sa) == Steinberg_kResultOk) {
        ch = __builtin_popcountll(sa);
      }
      ch = ch < 1 ? 1 : ch > 8 ? 8 : ch;
      struct Steinberg_Vst_AudioBusBuffers *b = dir ? &r->outs[i] : &r->ins[i];
      float **ptr = dir ? r->out_ptr[i] : r->in_ptr[i];
      for (int k = 0; k < ch; k++) {
        ptr[k] = r->buf[dir][i][k];
      }
      b->numChannels = ch;
      b->Steinberg_Vst_AudioBusBuffers_channelBuffers32 = ptr;
      c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kAudio, dir, i, 1);
    }
  }
  if (c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kEvent,
                             Steinberg_Vst_BusDirections_kInput) > 0) {
    c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kEvent,
                           Steinberg_Vst_BusDirections_kInput, 0, 1);
  }
  struct Steinberg_Vst_ProcessSetup su = {
      g_mode, Steinberg_Vst_SymbolicSampleSizes_kSample32, g_max_block, RATE};
  if (p->lpVtbl->setupProcessing(p, &su) != Steinberg_kResultOk) {
    die("its setupProcessing refused the rate or block");
  }
  if (c->lpVtbl->setActive(c, 1) != Steinberg_kResultOk) {
    die("it wouldn't activate");
  }
  p->lpVtbl->setProcessing(p, 1);
  if (!daw_vst3_events_init(&r->events, 16) ||
      !daw_vst3_events_init(&r->out_events, 16) ||
      !daw_vst3_changes_init(&r->changes, 256, 4) ||
      !daw_vst3_changes_init(&r->out_changes, 1024, 16)) {
    die("out of memory");
  }
  settle(); /* what its state names loaded, at this rate */
}

/* id=v arguments into the next block's changes, and the controller */
static void changes(DAW_VST3_INSTANCE *in, RUN *r, int argc, char **argv) {
  for (int a = 0; a < argc; a++) {
    unsigned id;
    double v;
    if (sscanf(argv[a], "%u=%lf", &id, &v) != 2) {
      continue;
    }
    struct Steinberg_Vst_IParameterChanges *pc =
        (struct Steinberg_Vst_IParameterChanges *)&r->changes;
    Steinberg_int32 qi = 0, pi = 0;
    Steinberg_Vst_ParamID pid = id;
    struct Steinberg_Vst_IParamValueQueue *q =
        pc->lpVtbl->addParameterData(pc, &pid, &qi);
    if (q) {
      q->lpVtbl->addPoint(q, 0, v, &pi);
    }
    if (in->ctl) {
      in->ctl->lpVtbl->setParamNormalized(in->ctl, id, v);
    }
  }
}

/* one block of frames (at most BLOCK) through, the inputs already in
 * r->buf[0]; the changes taken and cleared */
static void block(DAW_VST3_INSTANCE *in, RUN *r, int frames) {
  struct Steinberg_Vst_ProcessContext *x = &r->ctx;
  memset(x, 0, sizeof(*x));
  x->sampleRate = RATE;
  x->projectTimeSamples = (Steinberg_int64)r->frame;
  x->continousTimeSamples = (Steinberg_int64)r->frame;
  x->tempo = 120.0;
  x->projectTimeMusic = r->frame / RATE * 2.0;
  x->timeSigNumerator = 4;
  x->timeSigDenominator = 4;
  x->barPositionMusic = 4.0 * (double)(long)(x->projectTimeMusic / 4.0);
  x->state =
      Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying |
      Steinberg_Vst_ProcessContext_StatesAndFlags_kContTimeValid |
      Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid |
      Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid |
      Steinberg_Vst_ProcessContext_StatesAndFlags_kTimeSigValid |
      Steinberg_Vst_ProcessContext_StatesAndFlags_kBarPositionValid;
  for (int32_t i = 0; i < r->n_out; i++) {
    r->outs[i].silenceFlags = 0;
  }
  r->out_events.n = 0;
  daw_vst3_changes_clear(&r->out_changes);
  struct Steinberg_Vst_ProcessData d = {
      g_mode,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      frames,
      r->n_in,
      r->n_out,
      r->ins,
      r->outs,
      (struct Steinberg_Vst_IParameterChanges *)&r->changes,
      (struct Steinberg_Vst_IParameterChanges *)&r->out_changes,
      (struct Steinberg_Vst_IEventList *)&r->events,
      (struct Steinberg_Vst_IEventList *)&r->out_events,
      x};
  in->proc->lpVtbl->process(in->proc, &d);
  daw_vst3_changes_clear(&r->changes);
  r->frame += frames;
}

/* processing stopped, the instance closed (some plugins' teardown wants
 * the order) */
static void stop(DAW_VST3_INSTANCE *in, RUN *r) {
  if (r) {
    in->proc->lpVtbl->setProcessing(in->proc, 0);
    in->comp->lpVtbl->setActive(in->comp, 0);
    daw_vst3_events_free(&r->events);
    daw_vst3_events_free(&r->out_events);
    daw_vst3_changes_free(&r->changes);
    daw_vst3_changes_free(&r->out_changes);
    free(r);
  }
  daw_vst3_instance_close(in);
}

static void text(const char *what, const Steinberg_char16 *s, size_t max) {
  char u[512];
  daw_vst3_utf8(s, max, u, sizeof u);
  printf("%s%s", what, u);
}

static void params(DAW_VST3_INSTANCE *in) {
  struct Steinberg_Vst_IEditController *c = in->ctl;
  if (!c) {
    die("no controller");
  }
  const int32_t n = c->lpVtbl->getParameterCount(c);
  for (int32_t i = 0; i < n; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);
    if (c->lpVtbl->getParameterInfo(c, i, &pi) != Steinberg_kResultOk) {
      continue;
    }
    const double v = c->lpVtbl->getParamNormalized(c, pi.id);
    Steinberg_Vst_String128 disp;
    memset(disp, 0, sizeof disp);
    c->lpVtbl->getParamStringByValue(c, pi.id, v, disp);
    printf("%u", (unsigned)pi.id);
    text("\t", pi.title, 128);
    text("\t", pi.units, 128);
    printf("\t%.6f\t%d steps\tflags %d", v, (int)pi.stepCount, (int)pi.flags);
    text("\t", disp, 128);
    printf("\n");
  }
}

static void sweep(DAW_VST3_INSTANCE *in, unsigned id, int n) {
  struct Steinberg_Vst_IEditController *c = in->ctl;
  if (!c) {
    die("no controller");
  }
  for (int k = 0; k <= n; k++) {
    const double v = (double)k / n;
    Steinberg_Vst_String128 disp;
    memset(disp, 0, sizeof disp);
    c->lpVtbl->getParamStringByValue(c, id, v, disp);
    printf("%u\t%.5f", id, v);
    text("\t", disp, 128);
    printf("\n");
  }
}

static double env_num(const char *name, double fallback) {
  const char *e = getenv(name);
  return e ? atof(e) : fallback;
}

static double now_us(void) {
  LARGE_INTEGER c, f;
  QueryPerformanceCounter(&c);
  QueryPerformanceFrequency(&f);
  return (double)c.QuadPart / (double)f.QuadPart * 1e6;
}

/* the process' user + kernel time so far, us */
static double process_us(void) {
  FILETIME a, b, k, u;
  GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
  ULARGE_INTEGER kk = {.LowPart = k.dwLowDateTime, .HighPart = k.dwHighDateTime};
  ULARGE_INTEGER uu = {.LowPart = u.dwLowDateTime, .HighPart = u.dwHighDateTime};
  return (double)(kk.QuadPart + uu.QuadPart) / 10.0;
}

/* one instance's first bus takes frames of x from `at`, looped */
static void feed(RUN *r, const float *x, size_t len, size_t at, int n) {
  for (int32_t b = 0; b < r->n_in; b++) {
    for (int k = 0; k < r->ins[b].numChannels; k++) {
      for (int i = 0; i < n; i++) {
        r->buf[0][b][k][i] =
            b ? 0.0f : x[2 * ((at + (size_t)i) % len) + (k & 1)];
      }
    }
  }
}

static void bench(DAW_VST3_INSTANCE *in, RUN **r, int n_inst, const float *x,
                  size_t len, char **sizes, int n_sizes, double load_ms) {
  const int passes = (int)env_num("BENCH_PASSES", 5);
  const size_t frames = (size_t)(env_num("BENCH_SECONDS", 5) * RATE);
  double in_e = 0, out_e = 0, diff_e = 0;
  const int cpu = (int)env_num("BENCH_CPU", -1);
  if (cpu >= 0) {
    SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
  }
  printf("{\"inst\":%d,\"load_ms\":%.1f,\"frames\":%zu,\"latency\":%u,"
         "\"sizes\":[",
         n_inst, load_ms, frames,
         (unsigned)in[0].proc->lpVtbl->getLatencySamples(in[0].proc));
  for (int s = 0; s < n_sizes; s++) {
    const int size = atoi(sizes[s]);
    if (size < 1 || size > MAX_BLOCK) {
      die("a block past 4096");
    }
    size_t at = 0;
    printf("%s{\"block\":%d,\"pass_us\":[", s ? "," : "", size);
    double worst = 0, cpu_us = 0, wall_us = 0;
    for (int p = -1; p < passes; p++) {
      double total = 0;
      const double c0 = process_us(), w0 = now_us();
      for (size_t done = 0; done < frames; done += (size_t)size) {
        for (int k = 0; k < n_inst; k++) {
          feed(r[k], x, len, at, size);
        }
        const double t0 = now_us();
        for (int k = 0; k < n_inst; k++) {
          block(&in[k], r[k], size);
        }
        const double t = now_us() - t0;
        total += t;
        if (p >= 0 && t > worst) {
          worst = t;
        }
        at = (at + (size_t)size) % len;
        if (p == passes - 1 && s == n_sizes - 1) {
          for (int i = 0; i < size; i++) {
            const size_t w = (at + len - (size_t)size + (size_t)i) % len;
            const double a = x[2 * w], b = r[0]->buf[1][0][0][i];
            in_e += a * a;
            out_e += b * b;
            diff_e += (b - a) * (b - a);
          }
        }
      }
      if (p >= 0) {
        cpu_us += process_us() - c0;
        wall_us += now_us() - w0;
        printf("%s%.1f", p ? "," : "", total);
      }
    }
    printf("],\"worst_us\":%.1f,\"cpu_us\":%.1f,\"wall_us\":%.1f}", worst,
           cpu_us, wall_us);
  }
  PROCESS_MEMORY_COUNTERS pm;
  memset(&pm, 0, sizeof pm);
  GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof pm);
  printf("],\"in_rms\":%.3g,\"out_rms\":%.3g,\"diff_rms\":%.3g,\"rss_mb\":%.1f}"
         "\n",
         sqrt(in_e / (double)frames), sqrt(out_e / (double)frames),
         sqrt(diff_e / (double)frames), (double)pm.PeakWorkingSetSize / 1e6);
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: vst3host BUNDLE classes|params|sweep|state|proc|bench "
                    "...\n");
    return 2;
  }
  _setmode(_fileno(stdout), _O_BINARY); /* "\n", not Windows' "\r\n" */
  if (getenv("RATE")) {
    RATE = atof(getenv("RATE"));
  }
  struct Steinberg_IPluginFactory *f = factory_of(load(argv[1]));
  if (!strcmp(argv[2], "classes")) {
    classes(f);
    return 0;
  }
  if (argc < 4) {
    return 2;
  }
  char hex[33];
  void *blob = NULL;
  size_t blen = 0;
  if (strlen(argv[3]) > 33 && argv[3][32] == ':') {
    memcpy(hex, argv[3], 32);
    hex[32] = '\0';
    blob = slurp(argv[3] + 33, &blen);
  } else if (strcmp(argv[3], "-")) {
    size_t n;
    void *file = slurp(argv[3], &n);
    if (!daw_vstpreset_read(file, n, hex, &blob, &blen)) {
      die("not a .vstpreset with a component state");
    }
    free(file);
  }
  Steinberg_TUID cid;
  if (!pick(f, blob ? hex : NULL, cid)) {
    die("no such class");
  }
  char err[256];
  if (!strcmp(argv[2], "bench") && argc >= 6) {
    const int n_inst = (int)env_num("BENCH_INST", 1);
    DAW_VST3_INSTANCE *ins = calloc((size_t)n_inst, sizeof *ins);
    RUN **rs = calloc((size_t)n_inst, sizeof *rs);
    if (!ins || !rs) {
      die("out of memory");
    }
    g_max_block = MAX_BLOCK;
    g_mode = Steinberg_Vst_ProcessModes_kRealtime;
    const double t0 = now_us();
    for (int k = 0; k < n_inst; k++) {
      if (!daw_vst3_instance_open(&ins[k], f, cid, NULL, err, sizeof err)) {
        die(err);
      }
      if (blob) {
        set_state(&ins[k], blob, blen);
      }
      rs[k] = calloc(1, sizeof **rs);
      if (!rs[k]) {
        die("out of memory");
      }
      start(&ins[k], rs[k]);
    }
    const double load_ms = (now_us() - t0) / 1e3;
    size_t nb;
    float *x = slurp(argv[4], &nb);
    bench(ins, rs, n_inst, x, nb / 8, argv + 5, argc - 5, load_ms);
    fflush(stdout);
    /* no teardown: a bench's numbers are out, some plugins take seconds */
    ExitProcess(0);
  }
  DAW_VST3_INSTANCE in;
  if (!daw_vst3_instance_open(&in, f, cid, NULL, err, sizeof err)) {
    die(err);
  }
  if (blob) {
    set_state(&in, blob, blen);
  }
  RUN *r = NULL;
  if (!strcmp(argv[2], "params")) {
    params(&in);
  } else if (!strcmp(argv[2], "sweep") && argc >= 6) {
    sweep(&in, (unsigned)strtoul(argv[4], NULL, 10), atoi(argv[5]));
  } else if (!strcmp(argv[2], "state") && argc >= 5) {
    r = calloc(1, sizeof *r);
    if (!r) {
      die("out of memory");
    }
    start(&in, r);
    changes(&in, r, argc - 5, argv + 5);
    block(&in, r, BLOCK); /* the changes reach the processor */
    DAW_VST3_STREAM s;
    daw_vst3_stream_init(&s, NULL, 0);
    if (in.comp->lpVtbl->getState(in.comp, daw_vst3_stream(&s)) !=
        Steinberg_kResultOk) {
      die("no state");
    }
    FILE *o = fopen(argv[4], "wb");
    if (!o || fwrite(s.data, 1, (size_t)s.len, o) != (size_t)s.len) {
      die("can't write the state");
    }
    fclose(o);
    daw_vst3_stream_free(&s);
  } else if (!strcmp(argv[2], "proc") && argc >= 6) {
    r = calloc(1, sizeof *r);
    if (!r) {
      die("out of memory");
    }
    start(&in, r);
    changes(&in, r, argc - 6, argv + 6);
    size_t nb;
    float *x = slurp(argv[4], &nb);
    const size_t frames = nb / 8;
    float *y = calloc(frames ? frames : 1, 8);
    for (size_t at = 0; at < frames; at += BLOCK) {
      const int n = frames - at < BLOCK ? (int)(frames - at) : BLOCK;
      for (int32_t b = 0; b < r->n_in; b++) {
        for (int k = 0; k < r->ins[b].numChannels; k++) {
          for (int i = 0; i < n; i++) {
            /* the main bus the input, a sidechain silent */
            r->buf[0][b][k][i] = b ? 0.0f : x[2 * (at + (size_t)i) + (k & 1)];
          }
        }
      }
      block(&in, r, n);
      for (int i = 0; i < n; i++) {
        y[2 * (at + (size_t)i)] = r->buf[1][0][0][i];
        y[2 * (at + (size_t)i) + 1] =
            r->buf[1][0][r->outs[0].numChannels > 1][i];
      }
    }
    FILE *o = fopen(argv[5], "wb");
    if (!o || fwrite(y, 8, frames, o) != frames) {
      die("can't write the output");
    }
    fclose(o);
    fprintf(stderr, "latency %u, %zu frames\n",
            (unsigned)in.proc->lpVtbl->getLatencySamples(in.proc), frames);
    free(x);
    free(y);
  } else {
    return 2;
  }
  stop(&in, r);
  free(blob);
  return 0;
}
