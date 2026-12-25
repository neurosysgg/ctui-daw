/* src/io/audio.c over the lifted decoders: frames as libsndfile gave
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

static void u16(unsigned char *bytes, unsigned value) {
  bytes[0] = (unsigned char)value;
  bytes[1] = (unsigned char)(value >> 8);
}

static void u32(unsigned char *bytes, unsigned long value) {
  u16(bytes, (unsigned)(value & 0xffff));
  u16(bytes + 2, (unsigned)(value >> 16));
}

/* a growing byte buffer for a file's chunks */
typedef struct {
  unsigned char *b;
  size_t n;
} BUF;

static void put(BUF *bytes, const void *ptr, size_t len) {
  bytes->b = realloc(bytes->b, bytes->n + len);
  memcpy(bytes->b + bytes->n, ptr, len);
  bytes->n += len;
}

static void chunk(BUF *bytes, const char *id, const void *body, size_t len) {
  unsigned char h[8];
  memcpy(h, id, 4);
  u32(h + 4, len);
  put(bytes, h, 8);
  put(bytes, body, len);

  if (len & 1) {
    put(bytes, "", 1);
  }
}

static void fmt_chunk(BUF *bytes, unsigned tag, unsigned ch, unsigned long rate,
                      unsigned bits) {
  unsigned char file[16];
  u16(file, tag);
  u16(file + 2, ch);
  u32(file + 4, rate);
  u32(file + 8, rate * ch * bits / 8);
  u16(file + 12, ch * bits / 8);
  u16(file + 14, bits);
  chunk(bytes, "fmt ", file, 16);
}

/* unity note, its fraction, one loop [start, end] (inclusive) */
static void smpl_chunk(BUF *bytes, unsigned note, unsigned long frac,
                       unsigned long start, unsigned long end) {
  unsigned char src[60] = {0};
  u32(src + 12, note);
  u32(src + 16, frac);
  u32(src + 28, 1);
  u32(src + 44, start);
  u32(src + 48, end);
  chunk(bytes, "smpl", src, sizeof src);
}

static char *write_riff(const char *name, BUF *body) {
  static char path[256];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  FILE *file = fopen(path, "wb");
  unsigned char h[12];

  memcpy(h, "RIFF", 4);
  u32(h + 4, body->n + 4);
  memcpy(h + 8, "WAVE", 4);

  if (file) {
    fwrite(h, 1, 12, file);
    fwrite(body->b, 1, body->n, file);
    fclose(file);
  }

  free(body->b);
  body->b = NULL;
  body->n = 0;

  return path;
}

static void test_pcm(void) {
  enum { N = 5000 };
  BUF file_bytes = {0};

  fmt_chunk(&file_bytes, 1, 2, 22050, 16);
  smpl_chunk(&file_bytes, 57, 0x80000000ul, 100, 199);
  unsigned char *pcm = malloc(N * 4);

  if (!pcm) {
    free(file_bytes.b);
    return;
  }

  for (int i = 0; i < N; i++) {
    u16(pcm + i * 4, (unsigned)(int16_t)(i * 13 - 32768) & 0xffff);
    u16(pcm + i * 4 + 2, (unsigned)(int16_t)(32767 - i * 7) & 0xffff);
  }

  chunk(&file_bytes, "data", pcm, N * 4);
  free(pcm);
  char *path = strdup(write_riff("pcm16.wav", &file_bytes));

  float *frame;
  uint64_t count;
  int complete;
  DAW_AUDIO_INFO info;
  char err[256];
  int ok = daw_audio_load(path, 0, &frame, &count, &complete, &info, err,
                          sizeof err);
  DAW_TEST_ASSERT(ok && count == N && complete && info.rate == 22050 &&
                      info.channels == 2,
                  "16-bit stereo: every frame, its rate and channels");
  int same = ok;

  for (int i = 0; ok && i < N; i++) {
    same &= frame[i * 2] == (float)(int16_t)(i * 13 - 32768) / 32768.0f &&
            frame[i * 2 + 1] == (float)(int16_t)(32767 - i * 7) / 32768.0f;
  }

  DAW_TEST_ASSERT(same, "... each sample over 32768, as libsndfile gives it");
  DAW_TEST_ASSERT(ok && info.has_root && info.root_note == 57 &&
                      info.fine_cents == 50 && info.has_loop &&
                      info.loop_start == 100 && info.loop_end == 200,
                  "smpl: root A2 (57) +50 cents, the loop [100, 200)");

  float *head;
  uint64_t hn;
  ok = daw_audio_load(path, 1000, &head, &hn, &complete, NULL, err, sizeof err);
  DAW_TEST_ASSERT(ok && hn == 1000 && !complete &&
                      !memcmp(head, frame, 1000 * 2 * sizeof(float)),
                  "a head of 1000: those frames, not complete");
  free(head);
  ok = daw_audio_load(path, N, &head, &hn, &complete, NULL, err, sizeof err);
  DAW_TEST_ASSERT(ok && hn == N && complete,
                  "a head of exactly its length: complete");
  free(head);

  DAW_AUDIO_FILE *audio = daw_audio_open(path, NULL, err, sizeof err);
  float part[200];
  int seeked = audio && daw_audio_seek(audio, 3210);
  size_t got = seeked ? daw_audio_read(audio, part, 100) : 0;

  DAW_TEST_ASSERT(got == 100 && !memcmp(part, frame + 3210 * 2, sizeof part),
                  "seek to 3210 and read: the same frames");
  seeked = audio && daw_audio_seek(audio, N - 10);
  got = seeked ? daw_audio_read(audio, part, 100) : 0;
  DAW_TEST_ASSERT(got == 10, "near the end: only what's left");
  daw_audio_close(audio);
  free(frame);
  unlink(path);
  free(path);
}

static void test_channels(void) {
  /* four channels of 24 bits: the first two kept */
  enum { N = 300 };
  BUF file_bytes = {0};
  fmt_chunk(&file_bytes, 1, 4, 48000, 24);
  unsigned char *pcm = malloc(N * 12);

  if (!pcm) {
    free(file_bytes.b);
    return;
  }

  for (int i = 0; i < N; i++) {
    for (int c = 0; c < 4; c++) {
      long value = (i * 1000 + c * 250000) - 4000000;
      unsigned char *bytes = pcm + i * 12 + c * 3;

      bytes[0] = (unsigned char)value;
      bytes[1] = (unsigned char)((unsigned long)value >> 8);
      bytes[2] = (unsigned char)((unsigned long)value >> 16);
    }
  }

  chunk(&file_bytes, "data", pcm, N * 12);
  free(pcm);
  char *path = strdup(write_riff("quad24.wav", &file_bytes));
  float *frame;
  uint64_t count;
  DAW_AUDIO_INFO info;
  char err[256];
  int ok =
      daw_audio_load(path, 0, &frame, &count, NULL, &info, err, sizeof err);
  int same = ok && count == N && info.channels == 2 && info.channels_in == 4;

  for (int i = 0; same && i < N; i++) {
    same =
        frame[i * 2] == (float)(i * 1000 - 4000000) / 8388608.0f &&
        frame[i * 2 + 1] == (float)(i * 1000 + 250000 - 4000000) / 8388608.0f;
  }

  DAW_TEST_ASSERT(same, "24-bit, four channels: the first two");
  DAW_TEST_ASSERT(ok && !info.has_root && !info.has_loop,
                  "no smpl chunk: no root, no loop");
  free(frame);
  unlink(path);
  free(path);
}

static void test_vorbis_in_wav(void) {
  FILE *file = fopen("data/vorbis.ogg", "rb");
  unsigned char ogg[1 << 16] = {0};
  size_t len = file ? fread(ogg, 1, sizeof ogg, file) : 0;

  if (file) {
    fclose(file);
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
  BUF file_bytes = {0};
  fmt_chunk(&file_bytes, 0x6751, 1, 44100, 16);
  chunk(&file_bytes, "data", ogg, len);
  smpl_chunk(&file_bytes, 64, 0, 10, 1009);
  char *path = strdup(write_riff("vorbis.wav", &file_bytes));
  float *frame;
  uint64_t count;
  DAW_AUDIO_INFO info;
  ok = daw_audio_load(path, 0, &frame, &count, NULL, &info, err, sizeof err);
  DAW_TEST_ASSERT(ok && count == wn &&
                      !memcmp(frame, want, count * sizeof(float)) &&
                      !strcmp(info.codec, "Vorbis"),
                  "Vorbis in a WAVE: the .ogg's frames exactly (%s)",
                  ok ? info.codec : err);
  DAW_TEST_ASSERT(ok && info.has_root && info.root_note == 64 &&
                      info.has_loop && info.loop_start == 10 &&
                      info.loop_end == 1010,
                  "... and the WAVE's smpl chunk: root E3, the loop");
  DAW_AUDIO_FILE *audio = daw_audio_open(path, NULL, err, sizeof err);
  float part[64];
  int seeked = audio && daw_audio_seek(audio, 12345);
  size_t got = seeked ? daw_audio_read(audio, part, 64) : 0;

  DAW_TEST_ASSERT(got == 64 && !memcmp(part, want + 12345, sizeof part),
                  "seeking inside it: the same frames");
  daw_audio_close(audio);

  if (ok) {
    free(frame);
  }

  unlink(path);
  free(path);

  /* the stream cut short (a truncated download): refused or short, never
   * past the end */
  fmt_chunk(&file_bytes, 0x674f, 1, 44100, 16);
  chunk(&file_bytes, "data", ogg, 200);
  path = strdup(write_riff("cut.wav", &file_bytes));
  ok = daw_audio_load(path, 0, &frame, &count, NULL, &info, err, sizeof err);
  DAW_TEST_ASSERT(!ok || count < wn, "a cut stream: refused or shorter");

  if (ok) {
    free(frame);
  }

  unlink(path);
  free(path);
  free(want);
}

static void test_refused(void) {
  char err[256] = "";
  float *frame;
  uint64_t count;
  BUF file_bytes = {0};
  fmt_chunk(&file_bytes, 2, 1, 44100, 4); /* MS ADPCM */
  unsigned char data[64] = {0};
  chunk(&file_bytes, "data", data, sizeof data);
  char *path = strdup(write_riff("adpcm.wav", &file_bytes));

  DAW_TEST_ASSERT(
      !daw_audio_load(path, 0, &frame, &count, NULL, NULL, err, sizeof err) &&
          strstr(err, "adpcm.wav"),
      "ADPCM: refused, the file named (%s)", err);
  unlink(path);
  free(path);
  DAW_TEST_ASSERT(
      !daw_audio_open("data/nothing-here.wav", NULL, err, sizeof err),
      "a missing file: refused");
  /* the data chunk the file's last bytes, claiming 4 GB: nothing, at once */
  BUF bytes = {0};

  fmt_chunk(&bytes, 1, 1, 44100, 8);
  chunk(&bytes, "data", "", 0);
  path = strdup(write_riff("nothing.wav", &bytes));
  FILE *file = fopen(path, "r+b");

  if (file) {
    fseek(file, -4, SEEK_END);
    fwrite("\xff\xff\xff\xff", 1, 4, file);
    fclose(file);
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
static void be16(unsigned char *bytes, unsigned value) {
  bytes[0] = (unsigned char)(value >> 8);
  bytes[1] = (unsigned char)value;
}

static void be32(unsigned char *bytes, unsigned long value) {
  be16(bytes, (unsigned)(value >> 16));
  be16(bytes + 2, (unsigned)(value & 0xffff));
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
  unsigned char *file = calloc(1, 8 + body);

  if (!file) {
    return;
  }

  size_t at = 0;
  memcpy(file, "FORM", 4);
  be32(file + 4, body);
  memcpy(file + 8, "AIFF", 4);
  memcpy(file + 12, "COMM", 4);
  be32(file + 16, sizeof comm);
  memcpy(file + 20, comm, sizeof comm);
  at = 20 + sizeof comm;
  memcpy(file + at, "SSND", 4);
  be32(file + at + 4, 8 + pcm);
  at += 16; /* offset, block size: 0 */

  for (int i = 0; i < N; i++) {
    be16(file + at + i * 4, (unsigned)(int16_t)(i * 11 - 16000) & 0xffff);
    be16(file + at + i * 4 + 2, (unsigned)(int16_t)(9000 - i * 5) & 0xffff);
  }

  char path[256];
  snprintf(path, sizeof path, "%s/be16.aiff", dir);
  FILE *out = fopen(path, "wb");

  if (out) {
    fwrite(file, 1, 8 + body, out);
    fclose(out);
  }

  free(file);
  float *frame;
  uint64_t count;
  DAW_AUDIO_INFO info;
  char err[256];
  int ok =
      daw_audio_load(path, 0, &frame, &count, NULL, &info, err, sizeof err);
  DAW_TEST_ASSERT(ok && count == N && info.rate == 48000 && info.channels == CH,
                  "AIFF, 16-bit stereo at 48 kHz: every frame (%s)",
                  ok ? "" : err);
  int same = ok;

  for (int i = 0; ok && i < N; i++) {
    same &= frame[i * 2] == (float)(int16_t)(i * 11 - 16000) / 32768.0f &&
            frame[i * 2 + 1] == (float)(int16_t)(9000 - i * 5) / 32768.0f;
  }

  DAW_TEST_ASSERT(same, "... big-endian samples, each over 32768");
  if (ok) {
    free(frame);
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
