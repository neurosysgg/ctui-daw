#ifndef UTRACKER_FX_H
#define UTRACKER_FX_H

#include <stdint.h>

/* docs/history/utracker-v1.md §3.6: the effect chain, and the plugin
 * interface it is built on.
 *
 * The interface is a plain C vtable and v1 registers plugins
 * STATICALLY -- a table of built-ins, compiled in. Anything else would
 * be a lie about the boundary, because there is no dynamic loader in
 * this tree (§4.5c). The reason to define the vtable anyway is that
 * only the vtable crosses: a later loader, or an out-of-process host
 * writing into a submix channel (§4.3), implements this same struct
 * without a single change to lane code.
 *
 * Parameters are INTEGERS in natural units -- hertz, milliseconds,
 * thousandths -- not floats. The project file is a text file a human
 * edits, `cutoff=800` is what someone means by an 800 Hz cutoff, and
 * the format has no float parser precisely because nothing has needed
 * one. Each plugin converts to whatever it works in.
 *
 * Host-portable on user/utone/osc.h's terms: <stdint.h> only, caller
 * owns every buffer, and NO transcendentals -- the filter's coefficient
 * uses a polynomial rather than sin(), which keeps this file linkable
 * against nothing at all and testable natively. */

#define UTRK_MAX_FX 4        /* slots per lane */
#define UTRK_MAX_FX_PARAMS 6 /* parameters per plugin */
#define UTRK_FX_NAME_MAX 12

typedef struct {
    const char *name;
    int32_t min;
    int32_t max;
    int32_t def;
} UTRK_PARAM_INFO;

/* The interface. `inst` is whatever create() returned; every call is
 * on one lane's own instance, so nothing here is shared or needs a
 * lock.
 *
 * process() is IN PLACE on interleaved stereo, `frames` frames. In
 * place because a lane's buffer is already the right size and an effect
 * chain is a fold over it -- a separate output buffer per slot would be
 * four more block-sized buffers per lane for nothing. */
typedef struct {
    const char *name;
    uint32_t param_count;
    const UTRK_PARAM_INFO *params;

    void *(*create)(uint32_t sample_rate);
    void (*destroy)(void *inst);
    void (*reset)(void *inst);
    void (*process)(void *inst, float *inout, uint32_t frames);
    void (*param_set)(void *inst, uint32_t id, int32_t value);
    int32_t (*param_get)(const void *inst, uint32_t id);
} UTRK_PLUGIN;

/* The static registry. NULL for a name nothing provides -- a project
 * naming an effect this build does not have loses that slot and keeps
 * the rest, which is the right failure for a text file that outlives a
 * binary. */
const UTRK_PLUGIN *utrk_fx_find(const char *name);
const UTRK_PLUGIN *utrk_fx_at(uint32_t index);
uint32_t utrk_fx_count(void);

/* Parameter index by name within one plugin, or -1. */
int utrk_fx_param_index(const UTRK_PLUGIN *p, const char *name, uint32_t name_len);

/* Sets one parameter, clamped to its own UTRK_PARAM_INFO range. Goes
 * through here rather than through p->param_set() directly so a plugin
 * cannot forget to bound its own input: a cutoff of 900000 Hz makes the
 * filter oscillate rather than fail, and a project file is exactly
 * where such a number comes from. */
void utrk_fx_set_param(const UTRK_PLUGIN *p, void *inst, uint32_t id, int32_t value);

/* Longest delay a `delay` instance can hold, in milliseconds. A bound
 * on memory, not a musical decision: 500 ms of interleaved stereo
 * float32 is 192 KB per instance, and eight lanes of four slots is the
 * worst case somebody could ask for. */
#define UTRK_DELAY_MAX_MS 500

#endif /* UTRACKER_FX_H */
