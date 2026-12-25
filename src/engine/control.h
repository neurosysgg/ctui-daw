#ifndef DAW_CONTROL_H
#define DAW_CONTROL_H

#include <stddef.h>
#include <stdint.h>

#include "midi.h"
#include "model.h"

/* Macros, modulators' routes (d13) and MIDI learn (d2g): what moves
 * which parameter, as pure
 * functions both sides share. The plan (plan.c) compiles a project's
 * mappings into tables the realtime side runs; the UI side moves the
 * model with the same functions, from the same events, so the values it
 * shows and builds the next song from are the ones playing. */

/* --- the arithmetic (realtime-safe) ------------------------------------ */

/* a mapping's target value at travel t (0..1) of its source: between min
 * and max along the target's own travel */
float daw_map_value(const DAW_PARAM_INFO *info, float min, float max, double t);

/* a learned controller's answer to `event`: 1 with its target's new value in
 * *out (current: the target's value now, which a note's toggle flips
 * from), 0 when `event` isn't its controller; a 14-bit pair's MSB kept in
 * learn->msb. A note's off is its controller too (1) but moves nothing:
 * *out is current. */
int daw_learn_take(DAW_LEARN *learn, const DAW_MIDI_EVENT *event,
                   const DAW_PARAM_INFO *info, float current, float *out);

/* --- the model (the UI side's) ----------------------------------------- */

/* every parameter a change moves, each told to fn once it's set in the
 * model: the device's own, then -- for a rack's macro -- its mappings',
 * through nested racks' macros */
typedef void (*DAW_MOVED)(void *user, DAW_DEVICE *device, uint32_t index,
                          float value);

/* d's parameter index set to `value` (clamped) and what it moves after it */
void daw_control_move(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t index,
                      float value, DAW_MOVED fn, void *user);

/* the macro mapping of the device with id's parameter, and the rack it's
 * in (unless NULL); NULL if it has none */
DAW_MACRO_MAP *daw_macro_of(DAW_PROJECT *project, uint32_t id, uint32_t param,
                            DAW_DEVICE **rack);

/* rack's macro onto target's parameter, over its whole range: replaces
 * any mapping the parameter had (from any macro), and drops a learned
 * controller on it (the macro is what's learned). NULL when the target
 * isn't inside rack, the parameter can't be automated, or out of
 * memory. */
DAW_MACRO_MAP *daw_macro_map(DAW_PROJECT *project, DAW_DEVICE *rack,
                             uint32_t macro, const DAW_DEVICE *target,
                             uint32_t param);
/* a placeholder's mapping as a file has it (DAW_MACRO_MAP's by_id: id is
 * the plugin's parameter id, inert until daw_control_rebind); NULL when
 * target isn't a placeholder inside rack, or out of memory */
DAW_MACRO_MAP *daw_macro_map_by_id(DAW_DEVICE *rack, uint32_t macro,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float min, float max);
/* the parameter's macro mapping gone; 0 if it had none */
int daw_macro_unmap(DAW_PROJECT *project, uint32_t id, uint32_t param);

/* A rack's modulators' routes (d13). Modulator mod of rack onto target's
 * parameter at depth (-1..1, clamped): target inside rack, or rack
 * itself for one of its own parameters (daw_rack_own); a route already
 * there takes the new depth. NULL when the parameter can't be automated
 * (or makes a new instance: DAW_PARAM_REBUILD), isn't reached, or out of
 * memory. */
DAW_MOD_ROUTE *daw_mod_route(DAW_DEVICE *rack, uint32_t mod,
                             const DAW_DEVICE *target, uint32_t param,
                             float depth);
/* a placeholder's route as a file has it (daw_macro_map_by_id's) */
DAW_MOD_ROUTE *daw_mod_route_by_id(DAW_DEVICE *rack, uint32_t mod,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float depth);
/* modulator mod's route onto the device with id's parameter; NULL none */
DAW_MOD_ROUTE *daw_mod_route_of(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                                uint32_t param);
/* that route gone; 0 if there was none */
int daw_mod_unroute(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                    uint32_t param);
/* every route onto the device with id's parameter, from any rack around
 * it (its own's too), each told to fn with its rack; how many */
typedef void (*DAW_ROUTE_FN)(void *user, DAW_DEVICE *rack,
                             const DAW_MOD_ROUTE *route);
size_t daw_mod_routes_on(DAW_PROJECT *project, uint32_t id, uint32_t param,
                         DAW_ROUTE_FN fn, void *user);

/* the learned controller on the device with id's parameter; NULL none */
DAW_LEARN *daw_learn_of(DAW_PROJECT *project, uint32_t id, uint32_t param);
/* the parameter learned from `event` (a CC or a note on), over its whole
 * range, replacing what it had. A CC n + 32 just after CC n made the
 * same parameter's mapping turns it into a 14-bit pair (*pair set, if
 * not NULL). NULL when `event` can't be learned (a channel mode message, a
 * note off, ...), the parameter is a macro's or can't be automated, or
 * out of memory. */
DAW_LEARN *daw_learn_set(DAW_PROJECT *project, const DAW_DEVICE *device,
                         uint32_t param, const DAW_MIDI_EVENT *event,
                         int *pair);
/* the parameter's learned controller gone; 0 if it had none */
int daw_learn_remove(DAW_PROJECT *project, uint32_t id, uint32_t param);

/* `event` through the project's learned controllers, the model moved (fn as
 * daw_control_move's): 1 if one of them took it (the instruments don't
 * get it), 0 if it's left to them */
int daw_learn_apply(DAW_PROJECT *project, const DAW_MIDI_EVENT *event,
                    DAW_MOVED fn, void *user);

/* "CC 74", "CC 1/33" (a pair), "Note C3", with the channel when it isn't
 * the first ("CC 74 ch 2") */
void daw_learn_name(const DAW_LEARN *learn, char *buf, size_t len);

/* placeholder old's plugin is `device` now: the mappings, routes and
 * learned controllers on old moved onto `device`, those kept by the plugin's
 * parameter id (by_id) bound to its index -- dropped when `device` has no such
 * parameter, or it can't take them (a file's would be, read with `device`) */
void daw_control_rebind(DAW_PROJECT *project, uint32_t old,
                        const DAW_DEVICE *device);

#endif
