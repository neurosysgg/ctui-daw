/* vst2host: a Windows VST2 plugin measured under wine (ctui-wm's
 * notes/vst-replace.md v5-v6, step 2: Xfer's OTT and LFOTool, iZotope's
 * Ozone Imager 2, Ozone 8's Imager -- each measured through it).
 *
 *   vst2host DLL params CHUNK          every parameter: name, label,
 *                                      value, display
 *   vst2host DLL sweep CHUNK K [N]     K's display over N + 1 steps of 0..1
 *                                      (K -1: every parameter, each put back)
 *   vst2host DLL getchunk CHUNK OUT [k=v...]  the chunk after the changes
 *   vst2host DLL proc CHUNK IN OUT [k=v...]   IN (raw float32 stereo)
 *                                      through it into OUT
 *   vst2host DLL render CHUNK OUT SECS BPM [k=v...] [@beat...]
 *       DC 1.0 in, both channels, the transport playing from beat 0 at
 *       BPM; each @beat a note 60 there (a 16th long) -- OUT raw float32
 *       stereo: a gain against time (LFOTool's)
 *
 * CHUNK the plugin's chunk (effSetChunk, a bank; FL's VST2 record 53 past
 * its 21 bytes) or "-": its defaults. 48 kHz (RATE=... another), blocks
 * of 256. tools/winhost/run.sh runs it in a scratch prefix. */
#include <windows.h>

#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct AEffect AEffect;
typedef intptr_t (*Disp)(AEffect *, int32_t, int32_t, intptr_t, void *, float);
typedef void (*Proc)(AEffect *, float **, float **, int32_t);
typedef void (*SetP)(AEffect *, int32_t, float);
typedef float (*GetP)(AEffect *, int32_t);
struct AEffect {
  int32_t magic;
  Disp dispatcher;
  Proc process;
  SetP setParameter;
  GetP getParameter;
  int32_t numPrograms, numParams, numInputs, numOutputs, flags;
  intptr_t r1, r2;
  int32_t initialDelay, rq, oq;
  float ioRatio;
  void *object, *user;
  int32_t uniqueID, version;
  Proc processReplacing;
  void *pd;
  char future[56];
};
typedef struct {
  double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos,
      cycleStartPos, cycleEndPos;
  int32_t num, den, smpte, smpteRate, toClock, flags;
} TIME;
typedef struct {
  int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
  char data[4];
  char detune, offVel, r1, r2;
} MIDIEV;
typedef struct {
  int32_t n;
  intptr_t reserved;
  void *ev[64];
} EVENTS;

static double RATE = 48000.0;
#define BLOCK 256
static TIME tm;

static intptr_t host(AEffect *e, int32_t op, int32_t i, intptr_t v, void *p,
                     float o) {
  (void)e;
  (void)i;
  (void)v;
  (void)o;
  if (op == 1)
    return 2400; /* audioMasterVersion */
  if (op == 7)
    return (intptr_t)&tm; /* audioMasterGetTime */
  if (op == 16)
    return (intptr_t)RATE; /* audioMasterGetSampleRate */
  if (op == 17)
    return BLOCK; /* audioMasterGetBlockSize */
  if (op == 32) {
    strcpy(p, "probe");
    return 1;
  }
  if (op == 33) {
    strcpy(p, "probe");
    return 1;
  }
  if (op == 34)
    return 1;
  return 0;
}

static void *slurp(const char *path, long *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "can't open %s\n", path);
    exit(1);
  }
  fseek(f, 0, SEEK_END);
  *n = ftell(f);
  fseek(f, 0, SEEK_SET);
  void *b = malloc(*n);
  if (fread(b, 1, *n, f) != (size_t)*n)
    exit(1);
  fclose(f);
  return b;
}

static void display(AEffect *e, int k, char *d) {
  d[0] = 0;
  e->dispatcher(e, 7, k, 0, d, 0);
}

int main(int argc, char **argv) {
  if (argc < 4)
    return 2;
  _setmode(_fileno(stdout), _O_BINARY);
  if (getenv("RATE"))
    RATE = atof(getenv("RATE"));
  HMODULE m = LoadLibraryExA(argv[1], NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!m) {
    fprintf(stderr, "load failed %lu\n", GetLastError());
    return 1;
  }
  AEffect *(*entry)(void *) = (void *)GetProcAddress(m, "VSTPluginMain");
  if (!entry)
    entry = (void *)GetProcAddress(m, "main");
  AEffect *e = entry(host);
  e->dispatcher(e, 0, 0, 0, 0, 0);
  e->dispatcher(e, 10, 0, 0, 0, (float)RATE);
  e->dispatcher(e, 11, 0, BLOCK, 0, 0);
  long cn;
  if (strcmp(argv[3], "-")) { /* "-": the plugin's own defaults */
    void *chunk = slurp(argv[3], &cn);
    e->dispatcher(e, 24, 0, cn, chunk, 0); /* effSetChunk, a bank */
  }
  fprintf(stderr, "params %d in %d out %d flags %x id %x\n", e->numParams,
          e->numInputs, e->numOutputs, e->flags, e->uniqueID);
  char n[256], l[256], d[256];
  if (!strcmp(argv[2], "params")) {
    for (int k = 0; k < e->numParams; k++) {
      n[0] = l[0] = 0;
      e->dispatcher(e, 8, k, 0, n, 0);
      e->dispatcher(e, 6, k, 0, l, 0);
      display(e, k, d);
      printf("%d\t%s\t%s\t%.6f\t%s\n", k, n, l, e->getParameter(e, k), d);
    }
    return 0;
  }
  if (!strcmp(argv[2], "getchunk")) { /* host DLL getchunk CHUNK OUT [preset] */
    for (int a = 5; a < argc; a++) {
      int k;
      float v;
      if (sscanf(argv[a], "%d=%f", &k, &v) == 2)
        e->setParameter(e, k, v);
    }
    void *out = NULL;
    intptr_t len = e->dispatcher(e, 23, 0, 0, &out, 0);
    FILE *f = fopen(argv[4], "wb");
    fwrite(out, 1, len, f);
    fclose(f);
    fprintf(stderr, "chunk %ld bytes\n", (long)len);
    return 0;
  }
  if (!strcmp(argv[2], "sweep")) {
    /* K -1: every parameter, each put back after */
    int k0 = atoi(argv[4]), steps = argc > 5 ? atoi(argv[5]) : 200;
    for (int k = k0 < 0 ? 0 : k0; k < (k0 < 0 ? e->numParams : k0 + 1); k++) {
      float old = e->getParameter(e, k);
      for (int s = 0; s <= steps; s++) {
        e->setParameter(e, k, (float)s / steps);
        display(e, k, d);
        printf("%d\t%.5f\t%.6f\t%s\n", k, (double)s / steps,
               e->getParameter(e, k), d);
      }
      e->setParameter(e, k, old);
    }
    return 0;
  }
  if (!strcmp(argv[2], "proc")) { /* host DLL proc CHUNK IN OUT [k=v...]: raw
                                     float32 stereo through */
    for (int a = 6; a < argc; a++) {
      int k;
      float v;
      if (sscanf(argv[a], "%d=%f", &k, &v) == 2)
        e->setParameter(e, k, v);
    }
    long nb;
    float *x = slurp(argv[4], &nb);
    long frames = nb / 8;
    float *y = calloc(frames, 8);
    e->dispatcher(e, 12, 0, 1, 0, 0);
    e->dispatcher(e, 71, 0, 0, 0, 0);
    float li[BLOCK], ri[BLOCK], lo[BLOCK], ro[BLOCK];
    for (long at = 0; at < frames; at += BLOCK) {
      long cnt = frames - at < BLOCK ? frames - at : BLOCK;
      memset(&tm, 0, sizeof tm);
      tm.samplePos = (double)at;
      tm.sampleRate = RATE;
      tm.tempo = 120;
      tm.num = 4;
      tm.den = 4;
      tm.flags = 2 | 512 | 1024;
      for (long i = 0; i < cnt; i++) {
        li[i] = x[2 * (at + i)];
        ri[i] = x[2 * (at + i) + 1];
      }
      float *in[2] = {li, ri}, *out[2] = {lo, ro};
      e->processReplacing(e, in, out, (int32_t)cnt);
      for (long i = 0; i < cnt; i++) {
        y[2 * (at + i)] = lo[i];
        y[2 * (at + i) + 1] = ro[i];
      }
    }
    FILE *f = fopen(argv[5], "wb");
    fwrite(y, 8, frames, f);
    fclose(f);
    fprintf(stderr, "latency %d, %ld frames\n", e->initialDelay, frames);
    return 0;
  }
  if (strcmp(argv[2], "render") || argc < 7)
    return 2;
  double secs = atof(argv[5]), bpm = atof(argv[6]);
  double notes[64];
  int nn = 0;
  for (int a = 7; a < argc; a++) {
    int k;
    float v;
    if (argv[a][0] == '@' && nn < 64)
      notes[nn++] = atof(argv[a] + 1);
    else if (sscanf(argv[a], "%d=%f", &k, &v) == 2)
      e->setParameter(e, k, v);
  }
  long frames = (long)(secs * RATE);
  float *y = calloc(frames, 8);
  e->dispatcher(e, 12, 0, 1, 0, 0); /* resume */
  e->dispatcher(e, 71, 0, 0, 0, 0); /* start process */
  float li[BLOCK], ri[BLOCK], lo[BLOCK], ro[BLOCK];
  double spb = RATE * 60.0 / bpm; /* samples a beat */
  long len16 = (long)(spb / 4);
  static MIDIEV evs[64];
  for (long at = 0; at < frames; at += BLOCK) {
    long cnt = frames - at < BLOCK ? frames - at : BLOCK;
    memset(&tm, 0, sizeof tm);
    tm.samplePos = (double)at;
    tm.sampleRate = RATE;
    tm.ppqPos = at / spb;
    tm.tempo = bpm;
    tm.barStartPos = 4.0 * (long)(tm.ppqPos / 4.0);
    tm.num = 4;
    tm.den = 4;
    tm.flags = 2 | 512 | 1024 | 2048 | 8192;
    EVENTS ev = {0, 0, {0}};
    for (int k = 0; k < nn; k++) {
      long on = (long)(notes[k] * spb), off = on + len16;
      for (int w = 0; w < 2; w++) {
        long t = w ? off : on;
        if (t < at || t >= at + cnt || ev.n >= 64)
          continue;
        MIDIEV *me = &evs[ev.n];
        memset(me, 0, sizeof *me);
        me->type = 1;
        me->byteSize = sizeof *me;
        me->deltaFrames = (int32_t)(t - at);
        me->data[0] = (char)(w ? 0x80 : 0x90);
        me->data[1] = 60;
        me->data[2] = w ? 0 : 100;
        ev.ev[ev.n++] = me;
      }
    }
    if (ev.n)
      e->dispatcher(e, 25, 0, 0, &ev, 0); /* effProcessEvents */
    for (long i = 0; i < cnt; i++)
      li[i] = ri[i] = 1.0f;
    float *in[2] = {li, ri}, *out[2] = {lo, ro};
    e->processReplacing(e, in, out, (int32_t)cnt);
    for (long i = 0; i < cnt; i++) {
      y[2 * (at + i)] = lo[i];
      y[2 * (at + i) + 1] = ro[i];
    }
  }
  FILE *f = fopen(argv[4], "wb");
  fwrite(y, 8, frames, f);
  fclose(f);
  fprintf(stderr, "rendered %ld frames\n", frames);
  return 0;
}
