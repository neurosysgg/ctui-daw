/* vst3host: a Windows VST3 plugin measured under wine
 * (notes/vst-replace.md: Kilohearts', iZotope's -- VST3s with no Linux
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
 *       (notes/daw-compare.md)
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

static void *slurp(const char *path, size_t *count) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    fprintf(stderr, "vst3host: can't open %s\n", path);
    exit(1);
  }

  fseek(file, 0, SEEK_END);
  const long len = ftell(file);
  fseek(file, 0, SEEK_SET);
  void *ptr = malloc(len > 0 ? (size_t)len : 1);

  if (!ptr || fread(ptr, 1, (size_t)len, file) != (size_t)len) {
    die("read failed");
  }

  fclose(file);
  *count = (size_t)len;
  return ptr;
}

/* the bundle's DLL: BUNDLE/Contents/x86_64-win/NAME.vst3 when BUNDLE is
 * a directory, else BUNDLE itself */
static HMODULE load(const char *bundle) {
  char path[4096];
  const DWORD a = GetFileAttributesA(bundle);

  if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
    const char *base = strrchr(bundle, '\\');
    const char *slash = strrchr(bundle, '/');

    base = slash > base ? slash : base;
    base = base ? base + 1 : bundle;
    snprintf(path, sizeof path, "%s/Contents/x86_64-win/%s", bundle, base);
  }

  else {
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
  struct Steinberg_IPluginFactory *factory = get ? get() : NULL;

  if (!factory) {
    die("no plugin factory");
  }

  struct Steinberg_IPluginFactory3 *f3 =
      daw_vst3_query(factory, Steinberg_IPluginFactory3_iid);
  if (f3) {
    f3->lpVtbl->setHostContext(f3, daw_vst3_host_app());
    daw_vst3_release(f3);
  }

  return factory;
}

static void classes(struct Steinberg_IPluginFactory *factory) {
  const int count = factory->lpVtbl->countClasses(factory);
  for (int i = 0; i < count; i++) {
    struct Steinberg_PClassInfo info;
    if (factory->lpVtbl->getClassInfo(factory, i, &info) ==
        Steinberg_kResultOk) {
      char hex[33];
      daw_vst3_tuid_com(info.cid); /* printed as a .vstpreset names it */
      daw_vst3_tuid_hex(info.cid, hex);
      printf("%s\t%.32s\t%.64s\n", hex, info.category, info.name);
    }
  }
}

/* the class: the preset's, else the first audio class (whose name holds
 * VST3HOST_CLASS, if set) */
static int pick(struct Steinberg_IPluginFactory *factory, const char *hex,
                Steinberg_TUID cid) {
  if (hex) {
    if (!daw_vst3_tuid_parse(hex, cid)) {
      return 0;
    }

    daw_vst3_tuid_com(cid);
    return 1;
  }

  const char *want = getenv("VST3HOST_CLASS");
  const int count = factory->lpVtbl->countClasses(factory);

  for (int i = 0; i < count; i++) {
    struct Steinberg_PClassInfo info;
    if (factory->lpVtbl->getClassInfo(factory, i, &info) ==
            Steinberg_kResultOk &&
        !strcmp(info.category, "Audio Module Class") &&
        (!want || strstr(info.name, want))) {
      memcpy(cid, info.cid, sizeof(Steinberg_TUID));
      return 1;
    }
  }

  return 0;
}

/* the state blob (vst3proto.h's: component, controller) into the
 * instance, VST3's order */
static void set_state(DAW_VST3_INSTANCE *instance, const uint8_t *data,
                      size_t len) {
  uint32_t cluster;
  uint32_t tl;

  if (len < 8 || (memcpy(&cluster, data, 4), cluster > len - 8) ||
      (memcpy(&tl, data + 4 + cluster, 4), tl != len - 8 - cluster)) {
    die("a state blob that isn't one");
  }

  DAW_VST3_STREAM comp;
  daw_vst3_stream_init(&comp, data + 4, cluster);

  if (instance->comp->lpVtbl->setState(
          instance->comp, daw_vst3_stream(&comp)) != Steinberg_kResultOk) {
    fprintf(stderr, "vst3host: its component refused the state\n");
  }

  if (instance->ctl) {
    comp.pos = 0;
    instance->ctl->lpVtbl->setComponentState(instance->ctl,
                                             daw_vst3_stream(&comp));

    if (instance->ctl_own && tl) {
      DAW_VST3_STREAM ctl;
      daw_vst3_stream_init(&ctl, data + 8 + cluster, tl);
      instance->ctl->lpVtbl->setState(instance->ctl, daw_vst3_stream(&ctl));
      daw_vst3_stream_free(&ctl);
    }
  }

  daw_vst3_stream_free(&comp);
}

/* this thread's messages served a while (VST3HOST_WAIT_MS, 50 ms): what
 * a plugin posts itself runs (Kilohearts load a state's sample so, once
 * active: a Convolver was measured without its response before) */
static void settle(void) {
  const char *env_value = getenv("VST3HOST_WAIT_MS");
  const DWORD ms = env_value ? (DWORD)strtoul(env_value, NULL, 10) : 50;
  const DWORD first_track = GetTickCount();

  for (;;) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
    }

    const DWORD gone = GetTickCount() - first_track;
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
static void start(DAW_VST3_INSTANCE *instance, RUN *run) {
  struct Steinberg_Vst_IComponent *component = instance->comp;
  struct Steinberg_Vst_IAudioProcessor *processor = instance->proc;

  run->n_in =
      component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kAudio,
                                     Steinberg_Vst_BusDirections_kInput);
  run->n_out =
      component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kAudio,
                                     Steinberg_Vst_BusDirections_kOutput);

  if (run->n_in < 0 || run->n_in > 8 || run->n_out < 1 || run->n_out > 8) {
    die("its buses: past 8, or no output");
  }

  Steinberg_Vst_SpeakerArrangement arrangement[2][8];
  for (int dir = 0; dir < 2; dir++) {
    for (int32_t i = 0; i < (dir ? run->n_out : run->n_in); i++) {
      struct Steinberg_Vst_BusInfo bus_info;
      memset(&bus_info, 0, sizeof bus_info);
      component->lpVtbl->getBusInfo(component, Steinberg_Vst_MediaTypes_kAudio,
                                    dir, i, &bus_info);
      arrangement[dir][i] = bus_info.channelCount == 1
                                ? Steinberg_Vst_SpeakerArr_kMono
                                : Steinberg_Vst_SpeakerArr_kStereo;
    }
  }

  processor->lpVtbl->setBusArrangements(processor, arrangement[0], run->n_in,
                                        arrangement[1], run->n_out);
  for (int dir = 0; dir < 2; dir++) {
    for (int32_t i = 0; i < (dir ? run->n_out : run->n_in); i++) {
      Steinberg_Vst_SpeakerArrangement sa = 0;
      int ch = 2;

      if (processor->lpVtbl->getBusArrangement(processor, dir, i, &sa) ==
          Steinberg_kResultOk) {
        ch = __builtin_popcountll(sa);
      }

      ch = ch < 1 ? 1 : ch > 8 ? 8 : ch;
      struct Steinberg_Vst_AudioBusBuffers *buffers =
          dir ? &run->outs[i] : &run->ins[i];
      float **ptr = dir ? run->out_ptr[i] : run->in_ptr[i];

      for (int k = 0; k < ch; k++) {
        ptr[k] = run->buf[dir][i][k];
      }

      buffers->numChannels = ch;
      buffers->Steinberg_Vst_AudioBusBuffers_channelBuffers32 = ptr;
      component->lpVtbl->activateBus(component, Steinberg_Vst_MediaTypes_kAudio,
                                     dir, i, 1);
    }
  }

  if (component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kEvent,
                                     Steinberg_Vst_BusDirections_kInput) > 0) {
    component->lpVtbl->activateBus(component, Steinberg_Vst_MediaTypes_kEvent,
                                   Steinberg_Vst_BusDirections_kInput, 0, 1);
  }

  struct Steinberg_Vst_ProcessSetup su = {
      g_mode, Steinberg_Vst_SymbolicSampleSizes_kSample32, g_max_block, RATE};
  if (processor->lpVtbl->setupProcessing(processor, &su) !=
      Steinberg_kResultOk) {
    die("its setupProcessing refused the rate or block");
  }

  if (component->lpVtbl->setActive(component, 1) != Steinberg_kResultOk) {
    die("it wouldn't activate");
  }

  processor->lpVtbl->setProcessing(processor, 1);
  if (!daw_vst3_events_init(&run->events, 16) ||
      !daw_vst3_events_init(&run->out_events, 16) ||
      !daw_vst3_changes_init(&run->changes, 256, 4) ||
      !daw_vst3_changes_init(&run->out_changes, 1024, 16)) {
    die("out of memory");
  }

  settle(); /* what its state names loaded, at this rate */
}

/* id=`value` arguments into the next block's changes, and the controller */
static void changes(DAW_VST3_INSTANCE *instance, RUN *run, int argc,
                    char **argv) {
  for (int at = 0; at < argc; at++) {
    unsigned id;
    double value;

    if (sscanf(argv[at], "%u=%lf", &id, &value) != 2) {
      continue;
    }

    struct Steinberg_Vst_IParameterChanges *pc =
        (struct Steinberg_Vst_IParameterChanges *)&run->changes;
    Steinberg_int32 qi = 0;
    Steinberg_int32 param_at = 0;
    Steinberg_Vst_ParamID pid = id;
    struct Steinberg_Vst_IParamValueQueue *q =
        pc->lpVtbl->addParameterData(pc, &pid, &qi);

    if (q) {
      q->lpVtbl->addPoint(q, 0, value, &param_at);
    }

    if (instance->ctl) {
      instance->ctl->lpVtbl->setParamNormalized(instance->ctl, id, value);
    }
  }
}

/* one block of frames (at most BLOCK) through, the inputs already in
 * run->buf[0]; the changes taken and cleared */
static void block(DAW_VST3_INSTANCE *instance, RUN *run, int frames) {
  struct Steinberg_Vst_ProcessContext *x = &run->ctx;
  memset(x, 0, sizeof(*x));
  x->sampleRate = RATE;
  x->projectTimeSamples = (Steinberg_int64)run->frame;
  x->continousTimeSamples = (Steinberg_int64)run->frame;
  x->tempo = 120.0;
  x->projectTimeMusic = run->frame / RATE * 2.0;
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

  for (int32_t i = 0; i < run->n_out; i++) {
    run->outs[i].silenceFlags = 0;
  }

  run->out_events.n = 0;
  daw_vst3_changes_clear(&run->out_changes);
  struct Steinberg_Vst_ProcessData data = {
      g_mode,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      frames,
      run->n_in,
      run->n_out,
      run->ins,
      run->outs,
      (struct Steinberg_Vst_IParameterChanges *)&run->changes,
      (struct Steinberg_Vst_IParameterChanges *)&run->out_changes,
      (struct Steinberg_Vst_IEventList *)&run->events,
      (struct Steinberg_Vst_IEventList *)&run->out_events,
      x};

  instance->proc->lpVtbl->process(instance->proc, &data);
  daw_vst3_changes_clear(&run->changes);
  run->frame += frames;
}

/* processing stopped, the instance closed (some plugins' teardown wants
 * the order) */
static void stop(DAW_VST3_INSTANCE *instance, RUN *run) {
  if (run) {
    instance->proc->lpVtbl->setProcessing(instance->proc, 0);
    instance->comp->lpVtbl->setActive(instance->comp, 0);
    daw_vst3_events_free(&run->events);
    daw_vst3_events_free(&run->out_events);
    daw_vst3_changes_free(&run->changes);
    daw_vst3_changes_free(&run->out_changes);
    free(run);
  }

  daw_vst3_instance_close(instance);
}

static void text(const char *what, const Steinberg_char16 *char16, size_t max) {
  char utf8[512];
  daw_vst3_utf8(char16, max, utf8, sizeof utf8);
  printf("%s%s", what, utf8);
}

static void params(DAW_VST3_INSTANCE *instance) {
  struct Steinberg_Vst_IEditController *controller = instance->ctl;
  if (!controller) {
    die("no controller");
  }

  const int32_t count = controller->lpVtbl->getParameterCount(controller);
  for (int32_t i = 0; i < count; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);

    if (controller->lpVtbl->getParameterInfo(controller, i, &pi) !=
        Steinberg_kResultOk) {
      continue;
    }

    const double value =
        controller->lpVtbl->getParamNormalized(controller, pi.id);
    Steinberg_Vst_String128 disp;

    memset(disp, 0, sizeof disp);
    controller->lpVtbl->getParamStringByValue(controller, pi.id, value, disp);
    printf("%u", (unsigned)pi.id);
    text("\t", pi.title, 128);
    text("\t", pi.units, 128);
    printf("\t%.6f\t%d steps\tflags %d", value, (int)pi.stepCount,
           (int)pi.flags);
    text("\t", disp, 128);
    printf("\n");
  }
}

static void sweep(DAW_VST3_INSTANCE *instance, unsigned id, int count) {
  struct Steinberg_Vst_IEditController *controller = instance->ctl;
  if (!controller) {
    die("no controller");
  }

  for (int k = 0; k <= count; k++) {
    const double value = (double)k / count;
    Steinberg_Vst_String128 disp;

    memset(disp, 0, sizeof disp);
    controller->lpVtbl->getParamStringByValue(controller, id, value, disp);
    printf("%u\t%.5f", id, value);
    text("\t", disp, 128);
    printf("\n");
  }
}

static double env_num(const char *name, double fallback) {
  const char *env_value = getenv(name);
  return env_value ? atof(env_value) : fallback;
}

static double now_us(void) {
  LARGE_INTEGER counter;
  LARGE_INTEGER other_counter;

  QueryPerformanceCounter(&counter);
  QueryPerformanceFrequency(&other_counter);
  return (double)counter.QuadPart / (double)other_counter.QuadPart * 1e6;
}

/* the process' user + kernel time so far, us */
static double process_us(void) {
  FILETIME a;
  FILETIME b;
  FILETIME file_time;
  FILETIME other_file_time;
  GetProcessTimes(GetCurrentProcess(), &a, &b, &file_time, &other_file_time);

  ULARGE_INTEGER kk = {.LowPart = file_time.dwLowDateTime,
                       .HighPart = file_time.dwHighDateTime};
  ULARGE_INTEGER uu = {.LowPart = other_file_time.dwLowDateTime,
                       .HighPart = other_file_time.dwHighDateTime};
  return (double)(kk.QuadPart + uu.QuadPart) / 10.0;
}

/* one instance's first bus takes frames of x from `at`, looped */
static void feed(RUN *run, const float *x, size_t len, size_t at, int count) {
  for (int32_t b = 0; b < run->n_in; b++) {
    for (int k = 0; k < run->ins[b].numChannels; k++) {
      for (int i = 0; i < count; i++) {
        run->buf[0][b][k][i] =
            b ? 0.0f : x[2 * ((at + (size_t)i) % len) + (k & 1)];
      }
    }
  }
}

static void bench(DAW_VST3_INSTANCE *instance, RUN **runs, int n_inst,
                  const float *x, size_t len, char **sizes, int n_sizes,
                  double load_ms) {
  const int passes = (int)env_num("BENCH_PASSES", 5);
  const size_t frames = (size_t)(env_num("BENCH_SECONDS", 5) * RATE);
  double in_e = 0;
  double out_e = 0;
  double diff_e = 0;
  const int cpu = (int)env_num("BENCH_CPU", -1);

  if (cpu >= 0) {
    SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu);
  }

  printf(
      "{\"inst\":%d,\"load_ms\":%.1f,\"frames\":%zu,\"latency\":%u,"
      "\"sizes\":[",
      n_inst, load_ms, frames,
      (unsigned)instance[0].proc->lpVtbl->getLatencySamples(instance[0].proc));
  for (int s = 0; s < n_sizes; s++) {
    const int size = atoi(sizes[s]);
    if (size < 1 || size > MAX_BLOCK) {
      die("a block past 4096");
    }

    size_t at = 0;
    printf("%s{\"block\":%d,\"pass_us\":[", s ? "," : "", size);
    double worst = 0;
    double cpu_us = 0;
    double wall_us = 0;

    for (int p = -1; p < passes; p++) {
      double total = 0;
      const double c0 = process_us();
      const double w0 = now_us();

      for (size_t done = 0; done < frames; done += (size_t)size) {
        for (int k = 0; k < n_inst; k++) {
          feed(runs[k], x, len, at, size);
        }

        const double t0 = now_us();
        for (int k = 0; k < n_inst; k++) {
          block(&instance[k], runs[k], size);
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
            const double a = x[2 * w];
            const double b = runs[0]->buf[1][0][0][i];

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

  PROCESS_MEMORY_COUNTERS mem_use;
  memset(&mem_use, 0, sizeof mem_use);
  GetProcessMemoryInfo(GetCurrentProcess(), &mem_use, sizeof mem_use);
  printf("],\"in_rms\":%.3g,\"out_rms\":%.3g,\"diff_rms\":%.3g,\"rss_mb\":%.1f}"
         "\n",
         sqrt(in_e / (double)frames), sqrt(out_e / (double)frames),
         sqrt(diff_e / (double)frames),
         (double)mem_use.PeakWorkingSetSize / 1e6);
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr,
            "usage: vst3host BUNDLE classes|params|sweep|state|proc|bench "
            "...\n");
    return 2;
  }

  _setmode(_fileno(stdout), _O_BINARY); /* "\n", not Windows' "\r\n" */
  if (getenv("RATE")) {
    RATE = atof(getenv("RATE"));
  }

  struct Steinberg_IPluginFactory *factory = factory_of(load(argv[1]));
  if (!strcmp(argv[2], "classes")) {
    classes(factory);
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
  }

  else if (strcmp(argv[3], "-")) {
    size_t len;
    void *file = slurp(argv[3], &len);

    if (!daw_vstpreset_read(file, len, hex, &blob, &blen)) {
      die("not a .vstpreset with a component state");
    }

    free(file);
  }

  Steinberg_TUID cid;
  if (!pick(factory, blob ? hex : NULL, cid)) {
    die("no such class");
  }

  char err[256];
  if (!strcmp(argv[2], "bench") && argc >= 6) {
    const int n_inst = (int)env_num("BENCH_INST", 1);
    DAW_VST3_INSTANCE *instance = calloc((size_t)n_inst, sizeof *instance);
    RUN **rs = calloc((size_t)n_inst, sizeof *rs);

    if (!instance || !rs) {
      die("out of memory");
    }

    g_max_block = MAX_BLOCK;
    g_mode = Steinberg_Vst_ProcessModes_kRealtime;
    const double t0 = now_us();

    for (int k = 0; k < n_inst; k++) {
      if (!daw_vst3_instance_open(&instance[k], factory, cid, NULL, err,
                                  sizeof err)) {
        die(err);
      }

      if (blob) {
        set_state(&instance[k], blob, blen);
      }

      rs[k] = calloc(1, sizeof **rs);
      if (!rs[k]) {
        die("out of memory");
      }

      start(&instance[k], rs[k]);
    }

    const double load_ms = (now_us() - t0) / 1e3;
    size_t bytes;
    float *x = slurp(argv[4], &bytes);

    bench(instance, rs, n_inst, x, bytes / 8, argv + 5, argc - 5, load_ms);
    fflush(stdout);
    /* no teardown: a bench's numbers are out, some plugins take seconds */
    ExitProcess(0);
  }

  DAW_VST3_INSTANCE instance;
  if (!daw_vst3_instance_open(&instance, factory, cid, NULL, err, sizeof err)) {
    die(err);
  }

  if (blob) {
    set_state(&instance, blob, blen);
  }

  RUN *run = NULL;
  if (!strcmp(argv[2], "params")) {
    params(&instance);
  }

  else if (!strcmp(argv[2], "sweep") && argc >= 6) {
    sweep(&instance, (unsigned)strtoul(argv[4], NULL, 10), atoi(argv[5]));
  }

  else if (!strcmp(argv[2], "state") && argc >= 5) {
    run = calloc(1, sizeof *run);
    if (!run) {
      die("out of memory");
    }

    start(&instance, run);
    changes(&instance, run, argc - 5, argv + 5);
    block(&instance, run, BLOCK); /* the changes reach the processor */
    DAW_VST3_STREAM stream;
    daw_vst3_stream_init(&stream, NULL, 0);

    if (instance.comp->lpVtbl->getState(
            instance.comp, daw_vst3_stream(&stream)) != Steinberg_kResultOk) {
      die("no state");
    }

    FILE *file = fopen(argv[4], "wb");
    if (!file || fwrite(stream.data, 1, (size_t)stream.len, file) !=
                     (size_t)stream.len) {
      die("can't write the state");
    }

    fclose(file);
    daw_vst3_stream_free(&stream);
  }

  else if (!strcmp(argv[2], "proc") && argc >= 6) {
    run = calloc(1, sizeof *run);
    if (!run) {
      die("out of memory");
    }

    start(&instance, run);
    changes(&instance, run, argc - 6, argv + 6);
    size_t bytes;
    float *x = slurp(argv[4], &bytes);
    const size_t frames = bytes / 8;
    float *y = calloc(frames ? frames : 1, 8);

    for (size_t at = 0; at < frames; at += BLOCK) {
      const int frame_count = frames - at < BLOCK ? (int)(frames - at) : BLOCK;
      for (int32_t bus = 0; bus < run->n_in; bus++) {
        for (int k = 0; k < run->ins[bus].numChannels; k++) {
          for (int i = 0; i < frame_count; i++) {
            /* the main bus the input, a sidechain silent */
            run->buf[0][bus][k][i] =
                bus ? 0.0f : x[2 * (at + (size_t)i) + (k & 1)];
          }
        }
      }

      block(&instance, run, frame_count);
      for (int i = 0; i < frame_count; i++) {
        y[2 * (at + (size_t)i)] = run->buf[1][0][0][i];
        y[2 * (at + (size_t)i) + 1] =
            run->buf[1][0][run->outs[0].numChannels > 1][i];
      }
    }

    FILE *file = fopen(argv[5], "wb");
    if (!file || fwrite(y, 8, frames, file) != frames) {
      die("can't write the output");
    }

    fclose(file);
    fprintf(stderr, "latency %u, %zu frames\n",
            (unsigned)instance.proc->lpVtbl->getLatencySamples(instance.proc),
            frames);
    free(x);
    free(y);
  }

  else {
    return 2;
  }

  stop(&instance, run);
  free(blob);
  return 0;
}
