/* src/io/audio.c over ctui-mus's decoders: frames as libsndfile gave
 * them (the .utrk goldens load through it too), WAV's "smpl" chunk, Ogg
 * Vorbis inside a RIFF WAVE (FL Studio's packs), a head read short of
 * the whole, seeking, AIFF */

#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "io/audio.h"

static char dir[] = "/tmp/daw-audio-XXXXXX";

static void u16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)v;
  p[1] = (unsigned char)(v >> 8);
}

static void u32(unsigned char *p, unsigned long v) {
  u16(p, (unsigned)(v & 0xffff));
  u16(p + 2, (unsigned)(v >> 16));
}

/* a growing byte buffer for a file's chunks */
typedef struct {
  unsigned char *b;
  size_t n;
} BUF;

static void put(BUF *b, const void *p, size_t n) {
  b->b = realloc(b->b, b->n + n);
  memcpy(b->b + b->n, p, n);
  b->n += n;
}

static void chunk(BUF *b, const char *id, const void *body, size_t n) {
  unsigned char h[8];
  memcpy(h, id, 4);
  u32(h + 4, n);
  put(b, h, 8);
  put(b, body, n);
  if (n & 1) {
    put(b, "", 1);
  }
}

static void fmt_chunk(BUF *b, unsigned tag, unsigned ch, unsigned long rate,
                      unsigned bits) {
  unsigned char f[16];
  u16(f, tag);
  u16(f + 2, ch);
  u32(f + 4, rate);
  u32(f + 8, rate * ch * bits / 8);
  u16(f + 12, ch * bits / 8);
  u16(f + 14, bits);
  chunk(b, "fmt ", f, 16);
}

/* unity note, its fraction, one loop [start, end] (inclusive) */
static void smpl_chunk(BUF *b, unsigned note, unsigned long frac,
                       unsigned long start, unsigned long end) {
  unsigned char s[60] = {0};
  u32(s + 12, note);
  u32(s + 16, frac);
  u32(s + 28, 1);
  u32(s + 44, start);
  u32(s + 48, end);
  chunk(b, "smpl", s, sizeof s);
}

static char *write_riff(const char *name, BUF *body) {
  static char path[256];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *f = fopen(path, "wb");
  unsigned char h[12];
  memcpy(h, "RIFF", 4);
  u32(h + 4, body->n + 4);
  memcpy(h + 8, "WAVE", 4);
  if (f) {
    fwrite(h, 1, 12, f);
    fwrite(body->b, 1, body->n, f);
    fclose(f);
  }
  free(body->b);
  body->b = NULL;
  body->n = 0;
  return path;
}

static void test_pcm(void) {
  enum { N = 5000 };
  BUF b = {0};
  fmt_chunk(&b, 1, 2, 22050, 16);
  smpl_chunk(&b, 57, 0x80000000ul, 100, 199);
  unsigned char *pcm = malloc(N * 4);
  if (!pcm) {
    free(b.b);
    return;
  }
  for (int i = 0; i < N; i++) {
    u16(pcm + i * 4, (unsigned)(int16_t)(i * 13 - 32768) & 0xffff);
    u16(pcm + i * 4 + 2, (unsigned)(int16_t)(32767 - i * 7) & 0xffff);
  }
  chunk(&b, "data", pcm, N * 4);
  free(pcm);
  char *path = strdup(write_riff("pcm16.wav", &b));

  float *fr;
  uint64_t n;
  int complete;
  DAW_AUDIO_INFO in;
  char err[256];
  int ok = daw_audio_load(path, 0, &fr, &n, &complete, &in, err, sizeof err);
  DAW_TEST_ASSERT(ok && n == N && complete && in.rate == 22050 &&
                      in.channels == 2,
                  "16-bit stereo: every frame, its rate and channels");
  int same = ok;
  for (int i = 0; ok && i < N; i++) {
    same &= fr[i * 2] == (float)(int16_t)(i * 13 - 32768) / 32768.0f &&
            fr[i * 2 + 1] == (float)(int16_t)(32767 - i * 7) / 32768.0f;
  }
  DAW_TEST_ASSERT(same, "... each sample over 32768, as libsndfile gives it");
  DAW_TEST_ASSERT(ok && in.has_root && in.root_note == 57 &&
                      in.fine_cents == 50 && in.has_loop &&
                      in.loop_start == 100 && in.loop_end == 200,
                  "smpl: root A2 (57) +50 cents, the loop [100, 200)");

  float *head;
  uint64_t hn;
  ok = daw_audio_load(path, 1000, &head, &hn, &complete, NULL, err, sizeof err);
  DAW_TEST_ASSERT(ok && hn == 1000 && !complete &&
                      !memcmp(head, fr, 1000 * 2 * sizeof(float)),
                  "a head of 1000: those frames, not complete");
  free(head);
  ok = daw_audio_load(path, N, &head, &hn, &complete, NULL, err, sizeof err);
  DAW_TEST_ASSERT(ok && hn == N && complete,
                  "a head of exactly its length: complete");
  free(head);

  DAW_AUDIO_FILE *f = daw_audio_open(path, NULL, err, sizeof err);
  float part[200];
  int seeked = f && daw_audio_seek(f, 3210);
  size_t got = seeked ? daw_audio_read(f, part, 100) : 0;
  DAW_TEST_ASSERT(got == 100 && !memcmp(part, fr + 3210 * 2, sizeof part),
                  "seek to 3210 and read: the same frames");
  seeked = f && daw_audio_seek(f, N - 10);
  got = seeked ? daw_audio_read(f, part, 100) : 0;
  DAW_TEST_ASSERT(got == 10, "near the end: only what's left");
  daw_audio_close(f);
  free(fr);
  unlink(path);
  free(path);
}

static void test_channels(void) {
  /* four channels of 24 bits: the first two kept */
  enum { N = 300 };
  BUF b = {0};
  fmt_chunk(&b, 1, 4, 48000, 24);
  unsigned char *pcm = malloc(N * 12);
  if (!pcm) {
    free(b.b);
    return;
  }
  for (int i = 0; i < N; i++) {
    for (int c = 0; c < 4; c++) {
      long v = (i * 1000 + c * 250000) - 4000000;
      unsigned char *p = pcm + i * 12 + c * 3;
      p[0] = (unsigned char)v;
      p[1] = (unsigned char)((unsigned long)v >> 8);
      p[2] = (unsigned char)((unsigned long)v >> 16);
    }
  }
  chunk(&b, "data", pcm, N * 12);
  free(pcm);
  char *path = strdup(write_riff("quad24.wav", &b));
  float *fr;
  uint64_t n;
  DAW_AUDIO_INFO in;
  char err[256];
  int ok = daw_audio_load(path, 0, &fr, &n, NULL, &in, err, sizeof err);
  int same = ok && n == N && in.channels == 2 && in.channels_in == 4;
  for (int i = 0; same && i < N; i++) {
    same = fr[i * 2] == (float)(i * 1000 - 4000000) / 8388608.0f &&
           fr[i * 2 + 1] == (float)(i * 1000 + 250000 - 4000000) / 8388608.0f;
  }
  DAW_TEST_ASSERT(same, "24-bit, four channels: the first two");
  DAW_TEST_ASSERT(ok && !in.has_root && !in.has_loop,
                  "no smpl chunk: no root, no loop");
  free(fr);
  unlink(path);
  free(path);
}

static void test_vorbis_in_wav(void) {
  FILE *f = fopen("data/vorbis.ogg", "rb");
  unsigned char ogg[1 << 16] = {0};
  size_t len = f ? fread(ogg, 1, sizeof ogg, f) : 0;
  if (f) {
    fclose(f);
  }
  DAW_TEST_ASSERT(len > 1000, "the Ogg fixture is there");

  float *want = NULL;
  uint64_t wn;
  DAW_AUDIO_INFO win;
  char err[256];
  int ok = daw_audio_load("data/vorbis.ogg", 0, &want, &wn, NULL, &win, err,
                          sizeof err);
  DAW_TEST_ASSERT(ok && wn > 20000 && win.rate == 44100 && win.channels == 1,
                  "the plain .ogg: half a second at 44.1 kHz, mono");

  /* FL Studio's layout: the ACM codec's mode 2 tag, the Ogg stream as the
   * data chunk, a smpl chunk after it */
  BUF b = {0};
  fmt_chunk(&b, 0x6751, 1, 44100, 16);
  chunk(&b, "data", ogg, len);
  smpl_chunk(&b, 64, 0, 10, 1009);
  char *path = strdup(write_riff("vorbis.wav", &b));
  float *fr;
  uint64_t n;
  DAW_AUDIO_INFO in;
  ok = daw_audio_load(path, 0, &fr, &n, NULL, &in, err, sizeof err);
  DAW_TEST_ASSERT(ok && n == wn && !memcmp(fr, want, n * sizeof(float)) &&
                      !strcmp(in.codec, "Vorbis"),
                  "Vorbis in a WAVE: the .ogg's frames exactly (%s)",
                  ok ? in.codec : err);
  DAW_TEST_ASSERT(ok && in.has_root && in.root_note == 64 && in.has_loop &&
                      in.loop_start == 10 && in.loop_end == 1010,
                  "... and the WAVE's smpl chunk: root E3, the loop");
  DAW_AUDIO_FILE *af = daw_audio_open(path, NULL, err, sizeof err);
  float part[64];
  int seeked = af && daw_audio_seek(af, 12345);
  size_t got = seeked ? daw_audio_read(af, part, 64) : 0;
  DAW_TEST_ASSERT(got == 64 && !memcmp(part, want + 12345, sizeof part),
                  "seeking inside it: the same frames");
  daw_audio_close(af);
  if (ok) {
    free(fr);
  }
  unlink(path);
  free(path);

  /* the stream cut short (a truncated download): refused or short, never
   * past the end */
  fmt_chunk(&b, 0x674f, 1, 44100, 16);
  chunk(&b, "data", ogg, 200);
  path = strdup(write_riff("cut.wav", &b));
  ok = daw_audio_load(path, 0, &fr, &n, NULL, &in, err, sizeof err);
  DAW_TEST_ASSERT(!ok || n < wn, "a cut stream: refused or shorter");
  if (ok) {
    free(fr);
  }
  unlink(path);
  free(path);
  free(want);
}

static void test_refused(void) {
  char err[256] = "";
  float *fr;
  uint64_t n;
  BUF b = {0};
  fmt_chunk(&b, 2, 1, 44100, 4); /* MS ADPCM */
  unsigned char d[64] = {0};
  chunk(&b, "data", d, sizeof d);
  char *path = strdup(write_riff("adpcm.wav", &b));
  DAW_TEST_ASSERT(
      !daw_audio_load(path, 0, &fr, &n, NULL, NULL, err, sizeof err) &&
          strstr(err, "adpcm.wav"),
      "ADPCM: refused, the file named (%s)", err);
  unlink(path);
  free(path);
  DAW_TEST_ASSERT(
      !daw_audio_open("data/nothing-here.wav", NULL, err, sizeof err),
      "a missing file: refused");
  /* the data chunk the file's last bytes, claiming 4 GB: nothing, at once */
  BUF e = {0};
  fmt_chunk(&e, 1, 1, 44100, 8);
  chunk(&e, "data", "", 0);
  path = strdup(write_riff("nothing.wav", &e));
  FILE *f = fopen(path, "r+b");
  if (f) {
    fseek(f, -4, SEEK_END);
    fwrite("\xff\xff\xff\xff", 1, 4, f);
    fclose(f);
  }
  DAW_TEST_ASSERT(!daw_audio_open(path, NULL, err, sizeof err) &&
                      !strstr(err, "memory"),
                  "a data chunk that claims 4 GB and holds nothing: refused "
                  "as no audio (%s)",
                  err);
  unlink(path);
  free(path);
}

/* AIFF: big-endian 16-bit, the rate as an 80-bit float */
static void be16(unsigned char *p, unsigned v) {
  p[0] = (unsigned char)(v >> 8);
  p[1] = (unsigned char)v;
}

static void be32(unsigned char *p, unsigned long v) {
  be16(p, (unsigned)(v >> 16));
  be16(p + 2, (unsigned)(v & 0xffff));
}

static void test_aiff(void) {
  enum { N = 3000, CH = 2 };
  unsigned char comm[18] = {0};
  be16(comm, CH);
  be32(comm + 2, N);
  be16(comm + 6, 16);
  /* 48000 = 1.46484375 * 2^15: exponent 16383 + 15, mantissa's top bits */
  be16(comm + 8, 16383 + 15);
  be32(comm + 10, 48000ul << 16);
  const size_t pcm = (size_t)N * CH * 2;
  const size_t body = 4 + (8 + sizeof comm) + (8 + 8 + pcm);
  unsigned char *f = calloc(1, 8 + body);
  if (!f) {
    return;
  }
  size_t at = 0;
  memcpy(f, "FORM", 4);
  be32(f + 4, body);
  memcpy(f + 8, "AIFF", 4);
  memcpy(f + 12, "COMM", 4);
  be32(f + 16, sizeof comm);
  memcpy(f + 20, comm, sizeof comm);
  at = 20 + sizeof comm;
  memcpy(f + at, "SSND", 4);
  be32(f + at + 4, 8 + pcm);
  at += 16; /* offset, block size: 0 */
  for (int i = 0; i < N; i++) {
    be16(f + at + i * 4, (unsigned)(int16_t)(i * 11 - 16000) & 0xffff);
    be16(f + at + i * 4 + 2, (unsigned)(int16_t)(9000 - i * 5) & 0xffff);
  }
  char path[256];
  snprintf(path, sizeof path, "%s/be16.aiff", dir);
  FILE *out = fopen(path, "wb");
  if (out) {
    fwrite(f, 1, 8 + body, out);
    fclose(out);
  }
  free(f);
  float *fr;
  uint64_t n;
  DAW_AUDIO_INFO in;
  char err[256];
  int ok = daw_audio_load(path, 0, &fr, &n, NULL, &in, err, sizeof err);
  DAW_TEST_ASSERT(ok && n == N && in.rate == 48000 && in.channels == CH,
                  "AIFF, 16-bit stereo at 48 kHz: every frame (%s)",
                  ok ? "" : err);
  int same = ok;
  for (int i = 0; ok && i < N; i++) {
    same &= fr[i * 2] == (float)(int16_t)(i * 11 - 16000) / 32768.0f &&
            fr[i * 2 + 1] == (float)(int16_t)(9000 - i * 5) / 32768.0f;
  }
  DAW_TEST_ASSERT(same, "... big-endian samples, each over 32768");
  if (ok) {
    free(fr);
  }
  unlink(path);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  test_pcm();
  test_channels();
  test_vorbis_in_wav();
  test_refused();
  test_aiff();
  rmdir(dir);
  return daw_test_summary();
}
