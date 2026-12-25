#ifndef DAW_SYX_H
#define DAW_SYX_H

#include <stddef.h>
#include <stdint.h>

/* A .syx file (m5b): SysEx messages one after another, as a librarian
 * keeps a synth's dump -- what ctui-daw sends to a port and saves a dump
 * into. Read, each message is F0, its 7-bit data, F7, at most
 * engine/midi.h's DAW_MIDI_SYSEX_MAX; bytes outside one are skipped, one
 * cut short (a status byte before its F7, the file's end) or past the most
 * is dropped -- both counted. */

#define DAW_SYX_MAX (64u << 20) /* a file's bytes at most */

typedef struct {
  uint8_t *bytes; /* the messages, one after another */
  size_t n_bytes;
  size_t *at, *len; /* each message's start in bytes and its length */
  size_t n;
  size_t skipped; /* bytes outside a message */
  size_t dropped; /* messages cut short or too long */
} DAW_SYX;

/* `byte_len` bytes' messages into out (freed with daw_syx_free); 0 out of
 * memory */
int daw_syx_parse(const uint8_t *bytes, size_t byte_len, DAW_SYX *out);
/* a file's; 0 with the reason in err (none in it is a reason too) */
int daw_syx_read(const char *path, DAW_SYX *out, char *err, size_t errlen);
void daw_syx_free(DAW_SYX *syx);

/* `len` bytes (messages one after another) written whole to path; 0 with the
 * reason in err */
int daw_syx_write(const char *path, const uint8_t *bytes, size_t len, char *err,
                  size_t errlen);

/* a message's maker as the MIDI spec numbers it: "41" (Roland), "00 20
 * 32" (a three-byte ID: Behringer), "7E" / "7F" (universal non-realtime
 * / realtime) -- uppercase hex, ""  for one too short */
void daw_syx_maker(const uint8_t *msg, size_t len, char *buf, size_t cap);

#endif
