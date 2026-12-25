#ifndef DAW_KHS_H
#define DAW_KHS_H

/* Kilohearts' plugin states (notes/vst-replace.md v2): every
 * kHs module, Disperser, Faturator, Multipass, Snap Heap and Phase Plant
 * keep their VST3 component state as a u32 1, a u32 length and a zip
 * holding `state.json` -- {meta, version, preset, model}. The model is
 * the module: its `$type` names it (the same inside a container, so one
 * table serves both), its values plain units (Hz, seconds, linear gains,
 * semitones, words) written as strings. A container (multipass,
 * micropass = Snap Heap) holds lanes, each a list of snap-ins, each a
 * whole state again -- or, a container nested, its state as `main` with
 * a `proxy` (its mix, gain, macros) beside. */

#include "json/json.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
  CTUI_JSON *root;        /* state.json */
  const CTUI_JSON *model; /* root's model (an object) */
  const char *type;       /* its $type ("" none) */
  /* the state's zip, in the bytes daw_khs_read was given (NULL from
   * daw_khs_parse): its other members, a sample a Convolver carries */
  const uint8_t *zip;
  size_t zip_len;
} DAW_KHS;

/* a component state's `byte_len` bytes at `bytes` read into `khs`; 0 with the
 * reason in err (`khs` empty) */
int daw_khs_read(DAW_KHS *khs, const uint8_t *bytes, size_t byte_len, char *err,
                 size_t errlen);
/* state.json's text into `khs`: what daw_khs_read does once it's out of
 * its zip; 0 with err */
int daw_khs_parse(DAW_KHS *khs, const char *text, char *err, size_t errlen);
void daw_khs_free(DAW_KHS *khs);
/* the state's zip's member name (malloc'd, *len bytes) if at most max;
 * NULL with err (none there, or no zip: a state parsed from its text) */
char *daw_khs_member(const DAW_KHS *khs, const char *name, uint64_t max,
                     size_t *len, char *err, size_t errlen);

/* a member of `object` as a number / switch / word: Kilohearts writes
 * them as strings ("0.5", "true"), a JSON number or bool taken too;
 * fallback when missing or not one (a number must be finite) */
double daw_khs_num(const CTUI_JSON *object, const char *key, double fallback);
int daw_khs_bool(const CTUI_JSON *object, const char *key, int fallback);
const char *daw_khs_str(const CTUI_JSON *object, const char *key,
                        const char *fallback);
/* a model's on switch (its defaults' enabled; on when not said) */
int daw_khs_enabled(const CTUI_JSON *model);

/* what a module is */
enum {
  DAW_KHS_EFFECT,
  DAW_KHS_CONTAINER, /* lanes of snap-ins: Multipass, Snap Heap */
  DAW_KHS_INSTRUMENT,
};

typedef struct {
  const char *type; /* the model's $type */
  const char *name; /* the product's */
  int kind;
} DAW_KHS_MODULE;

/* the module whose model's $type is type, NULL one we don't know */
const DAW_KHS_MODULE *daw_khs_module(const char *type);

/* a container model's lanes: how many, the i-th (NULL past them) */
size_t daw_khs_lanes(const CTUI_JSON *model);
const CTUI_JSON *daw_khs_lane(const CTUI_JSON *model, size_t i);
/* a lane's snap-ins: how many, the i-th's model (NULL past them or none
 * readable) and, a container nested, its proxy's model (*proxy, NULL
 * none) */
size_t daw_khs_snapins(const CTUI_JSON *lane);
const CTUI_JSON *daw_khs_snapin(const CTUI_JSON *lane, size_t i,
                                const CTUI_JSON **proxy);
/* the i-th snap-in itself ({type_id, instance_id, state}), NULL past
 * them */
const CTUI_JSON *daw_khs_snapin_entry(const CTUI_JSON *lane, size_t i);

#endif
