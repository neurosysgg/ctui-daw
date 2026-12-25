/* vst2host: a Windows VST2 plugin measured under wine (notes/vst-replace.md
 * v5-v6, step 2: Xfer's OTT and LFOTool, iZotope's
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
static TIME host_time;

static intptr_t host(AEffect *aeffect, int32_t op, int32_t i, intptr_t intptr,
                     void *ptr, float out) {
  (void)aeffect;
  (void)i;
  (void)intptr;
  (void)out;

  if (op == 1) {
    return 2400; /* audioMasterVersion */
  }

  if (op == 7) {
    return (intptr_t)&host_time; /* audioMasterGetTime */
  }

  if (op == 16) {
    return (intptr_t)RATE; /* audioMasterGetSampleRate */
  }

  if (op == 17) {
    return BLOCK; /* audioMasterGetBlockSize */
  }

  if (op == 32) {
    strcpy(ptr, "probe");
    return 1;
  }

  if (op == 33) {
    strcpy(ptr, "probe");
    return 1;
  }

  if (op == 34) {
    return 1;
  }

  return 0;
}

static void *slurp(const char *path, long *count) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    fprintf(stderr, "can't open %s\n", path);
    exit(1);
  }

  fseek(file, 0, SEEK_END);
  *count = ftell(file);
  fseek(file, 0, SEEK_SET);
  void *b = malloc(*count);

  if (fread(b, 1, *count, file) != (size_t)*count) {
    exit(1);
  }

  fclose(file);
  return b;
}

static void display(AEffect *aeffect, int idx, char *dir) {
  dir[0] = 0;
  aeffect->dispatcher(aeffect, 7, idx, 0, dir, 0);
}

int main(int argc, char **argv) {
  if (argc < 4) {
    return 2;
  }

  _setmode(_fileno(stdout), _O_BINARY);
  if (getenv("RATE")) {
    RATE = atof(getenv("RATE"));
  }

  HMODULE hmodule =
      LoadLibraryExA(argv[1], NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!hmodule) {
    fprintf(stderr, "load failed %lu\n", GetLastError());
    return 1;
  }

  AEffect *(*entry)(void *) = (void *)GetProcAddress(hmodule, "VSTPluginMain");
  if (!entry) {
    entry = (void *)GetProcAddress(hmodule, "main");
  }

  AEffect *aeffect = entry(host);
  aeffect->dispatcher(aeffect, 0, 0, 0, 0, 0);
  aeffect->dispatcher(aeffect, 10, 0, 0, 0, (float)RATE);
  aeffect->dispatcher(aeffect, 11, 0, BLOCK, 0, 0);
  long cn;

  if (strcmp(argv[3], "-")) {
    /* "-": the plugin's own defaults */
    void *chunk = slurp(argv[3], &cn);
    aeffect->dispatcher(aeffect, 24, 0, cn, chunk, 0); /* effSetChunk, a bank */
  }

  fprintf(stderr, "params %d in %d out %d flags %x id %x\n", aeffect->numParams,
          aeffect->numInputs, aeffect->numOutputs, aeffect->flags,
          aeffect->uniqueID);
  char name[256];
  char line[256];
  char dir[256];

  if (!strcmp(argv[2], "params")) {
    for (int k = 0; k < aeffect->numParams; k++) {
      name[0] = line[0] = 0;
      aeffect->dispatcher(aeffect, 8, k, 0, name, 0);
      aeffect->dispatcher(aeffect, 6, k, 0, line, 0);
      display(aeffect, k, dir);
      printf("%d\t%s\t%s\t%.6f\t%s\n", k, name, line,
             aeffect->getParameter(aeffect, k), dir);
    }

    return 0;
  }

  if (!strcmp(argv[2], "getchunk")) {
    /* host DLL getchunk CHUNK OUT [preset] */
    for (int at = 5; at < argc; at++) {
      int idx;
      float value;

      if (sscanf(argv[at], "%d=%f", &idx, &value) == 2) {
        aeffect->setParameter(aeffect, idx, value);
      }
    }

    void *out = NULL;
    intptr_t len = aeffect->dispatcher(aeffect, 23, 0, 0, &out, 0);
    FILE *file = fopen(argv[4], "wb");

    fwrite(out, 1, len, file);
    fclose(file);
    fprintf(stderr, "chunk %ld bytes\n", (long)len);

    return 0;
  }

  if (!strcmp(argv[2], "sweep")) {
    /* K -1: every parameter, each put back after */
    int value = atoi(argv[4]);
    int steps = argc > 5 ? atoi(argv[5]) : 200;

    for (int k = value < 0 ? 0 : value;
         k < (value < 0 ? aeffect->numParams : value + 1); k++) {
      float old = aeffect->getParameter(aeffect, k);
      for (int s = 0; s <= steps; s++) {
        aeffect->setParameter(aeffect, k, (float)s / steps);
        display(aeffect, k, dir);
        printf("%d\t%.5f\t%.6f\t%s\n", k, (double)s / steps,
               aeffect->getParameter(aeffect, k), dir);
      }

      aeffect->setParameter(aeffect, k, old);
    }

    return 0;
  }

  if (!strcmp(argv[2], "proc")) {
    /* host DLL proc CHUNK IN OUT [idx=value...]: raw
     float32 stereo through */
    for (int at = 6; at < argc; at++) {
      int idx;
      float value;

      if (sscanf(argv[at], "%d=%f", &idx, &value) == 2) {
        aeffect->setParameter(aeffect, idx, value);
      }
    }

    long bytes;
    float *x = slurp(argv[4], &bytes);
    long frames = bytes / 8;
    float *y = calloc(frames, 8);

    aeffect->dispatcher(aeffect, 12, 0, 1, 0, 0);
    aeffect->dispatcher(aeffect, 71, 0, 0, 0, 0);
    float left_in[BLOCK];
    float right_in[BLOCK];
    float lo[BLOCK];
    float right_out[BLOCK];

    for (long at = 0; at < frames; at += BLOCK) {
      long cnt = frames - at < BLOCK ? frames - at : BLOCK;
      memset(&host_time, 0, sizeof host_time);
      host_time.samplePos = (double)at;
      host_time.sampleRate = RATE;
      host_time.tempo = 120;
      host_time.num = 4;
      host_time.den = 4;
      host_time.flags = 2 | 512 | 1024;

      for (long i = 0; i < cnt; i++) {
        left_in[i] = x[2 * (at + i)];
        right_in[i] = x[2 * (at + i) + 1];
      }

      float *in[2] = {left_in, right_in};
      float *out[2] = {lo, right_out};

      aeffect->processReplacing(aeffect, in, out, (int32_t)cnt);
      for (long i = 0; i < cnt; i++) {
        y[2 * (at + i)] = lo[i];
        y[2 * (at + i) + 1] = right_out[i];
      }
    }

    FILE *file = fopen(argv[5], "wb");
    fwrite(y, 8, frames, file);
    fclose(file);
    fprintf(stderr, "latency %d, %ld frames\n", aeffect->initialDelay, frames);

    return 0;
  }

  if (strcmp(argv[2], "render") || argc < 7) {
    return 2;
  }

  double secs = atof(argv[5]);
  double bpm = atof(argv[6]);
  double notes[64];
  int number = 0;

  for (int at = 7; at < argc; at++) {
    int idx;
    float value;

    if (argv[at][0] == '@' && number < 64) {
      notes[number++] = atof(argv[at] + 1);
    }

    else if (sscanf(argv[at], "%d=%f", &idx, &value) == 2) {
      aeffect->setParameter(aeffect, idx, value);
    }
  }

  long frames = (long)(secs * RATE);
  float *y = calloc(frames, 8);

  aeffect->dispatcher(aeffect, 12, 0, 1, 0, 0); /* resume */
  aeffect->dispatcher(aeffect, 71, 0, 0, 0, 0); /* start process */
  float left_in[BLOCK];
  float right_in[BLOCK];
  float lo[BLOCK];
  float right_out[BLOCK];
  double spb = RATE * 60.0 / bpm; /* samples a beat */
  long len16 = (long)(spb / 4);
  static MIDIEV evs[64];

  for (long at = 0; at < frames; at += BLOCK) {
    long cnt = frames - at < BLOCK ? frames - at : BLOCK;
    memset(&host_time, 0, sizeof host_time);
    host_time.samplePos = (double)at;
    host_time.sampleRate = RATE;
    host_time.ppqPos = at / spb;
    host_time.tempo = bpm;
    host_time.barStartPos = 4.0 * (long)(host_time.ppqPos / 4.0);
    host_time.num = 4;
    host_time.den = 4;
    host_time.flags = 2 | 512 | 1024 | 2048 | 8192;
    EVENTS events = {0, 0, {0}};

    for (int k = 0; k < number; k++) {
      long on = (long)(notes[k] * spb);
      long off = on + len16;

      for (int w = 0; w < 2; w++) {
        long frame = w ? off : on;
        if (frame < at || frame >= at + cnt || events.n >= 64) {
          continue;
        }

        MIDIEV *event = &evs[events.n];
        memset(event, 0, sizeof *event);
        event->type = 1;
        event->byteSize = sizeof *event;
        event->deltaFrames = (int32_t)(frame - at);
        event->data[0] = (char)(w ? 0x80 : 0x90);
        event->data[1] = 60;
        event->data[2] = w ? 0 : 100;
        events.ev[events.n++] = event;
      }
    }

    if (events.n) {
      aeffect->dispatcher(aeffect, 25, 0, 0, &events, 0); /* effProcessEvents */
    }

    for (long i = 0; i < cnt; i++) {
      left_in[i] = right_in[i] = 1.0f;
    }

    float *in[2] = {left_in, right_in};
    float *out[2] = {lo, right_out};

    aeffect->processReplacing(aeffect, in, out, (int32_t)cnt);
    for (long i = 0; i < cnt; i++) {
      y[2 * (at + i)] = lo[i];
      y[2 * (at + i) + 1] = right_out[i];
    }
  }

  FILE *file = fopen(argv[4], "wb");
  fwrite(y, 8, frames, file);
  fclose(file);
  fprintf(stderr, "rendered %ld frames\n", frames);

  return 0;
}
