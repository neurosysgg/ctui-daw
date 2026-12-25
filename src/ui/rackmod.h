#ifndef DAW_UI_RACKMOD_H
#define DAW_UI_RACKMOD_H

/* A rack's modulators on the screen (d13b; engine/modulator.h has their
 * arithmetic, control.h their routes): which of a modulator's fields are
 * knobs, its name and its shape for its view, the racks whose modulators
 * can reach a knob, a modulated knob's sweep, a route made, its depth,
 * a modulator added and taken out. No drawing: screen/mod_view.c draws,
 * the suites check this. */

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* whether rack parameter i (a modulator's field) is a knob: its
 * modulator in use and the field its kind's -- shape and phase an LFO's,
 * smooth a random one's, the rate unsynced or the division synced, sync,
 * unipolar and retrigger both's; an envelope's attack, decay, sustain,
 * release and their slopes; never the kind (its view's menu) */
int daw_ui_rack_mod_knob(const DAW_DEVICE *rack, uint32_t i);
/* modulator k's kind (DAW_MOD_OFF: not in use) */
int daw_ui_rack_mod_kind(const DAW_DEVICE *rack, int idx);
/* the first modulator not in use, -1 all eight are */
int daw_ui_rack_mod_free(const DAW_DEVICE *rack);
/* "LFO 1", "Random 3", "Env 2" */
const char *daw_ui_rack_mod_name(const DAW_DEVICE *rack, int idx, char *buf,
                                 size_t len);
/* modulator k's shape over a turn into y[0 .. `count`) (-1..1; unipolar 0..1):
 * an LFO's as it plays (its phase), a random one's eight made-up steps
 * gliding as its smooth says, an envelope's segments (its times on a
 * log scale, the sustain held a fifth) */
void daw_ui_rack_mod_shape(const DAW_DEVICE *rack, int idx, float *y,
                           int count);

/* the tracks an effect rack's modulators can hear notes from (d13b):
 * the MIDI tracks, rack's own excepted, their ids into out; how many */
int daw_ui_notes_sources(DAW_PROJECT *project, const DAW_DEVICE *rack,
                         uint32_t *out, int cap);

/* the racks whose modulators may move `device`'s parameter, innermost first:
 * `device` itself when it's a rack (its own parameters, its macros), then the
 * racks around it; how many into out */
int daw_ui_mod_racks(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                     DAW_DEVICE **out, int cap);
/* whether rack's modulators can go onto d's parameter */
int daw_ui_mod_reaches(DAW_PROJECT *project, DAW_DEVICE *rack,
                       DAW_DEVICE *device, uint32_t param);

/* the travel the routes onto d's parameter sweep it over around norm
 * (0..1, clamped): each modulator's range times its depth, summed; 0 if
 * no route is on it */
int daw_ui_mod_sweep(DAW_PROJECT *project, const DAW_DEVICE *device,
                     uint32_t param, double norm, double *lo, double *hi);

/* rack's modulator k onto d's parameter at depth (a route there: 1 if
 * it's new, 2 its depth set again), 0 refused */
#define DAW_UI_MOD_DEPTH 0.25f
int daw_ui_mod_route(DAW_PROJECT *project, DAW_DEVICE *rack, int idx,
                     DAW_DEVICE *device, uint32_t param, float depth);
/* the route an alt+drag on d's knob param moves: rack prefer's (an id)
 * modulator k's when that's one on it (the one last picked from its
 * menu), else the innermost rack's first; NULL none (*rack its rack) */
DAW_MOD_ROUTE *daw_ui_mod_route_on(DAW_PROJECT *project, DAW_DEVICE *device,
                                   uint32_t param, uint32_t prefer, int idx,
                                   DAW_DEVICE **rack);
/* a depth dragged dy px down from depth0 (up deepens it), px a depth of
 * 1's (a knob's whole travel), fine a tenth as far; clamped -1..1 */
float daw_ui_depth_drag(float depth0, int dy, int px, int fine);

/* "+25 %" -> 0.25 (the sign optional, "%" too); 0 if it isn't one */
int daw_ui_depth_parse(const char *text, float *depth);

/* modulator `idx` of rack in use as kind (its fields at their defaults);
 * taken out (kind off, its routes gone): 0 if there's nothing to do */
int daw_ui_rack_mod_add(DAW_DEVICE *rack, int idx, int kind);
int daw_ui_rack_mod_remove(DAW_DEVICE *rack, int idx);

#endif
