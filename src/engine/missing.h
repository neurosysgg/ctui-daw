#ifndef DAW_MISSING_H
#define DAW_MISSING_H

#include "device.h"

/* A plugin a project names that can't be played yet (d3e: a
 * .dawproject's VST3, CLAP, VST2 or AU device -- third-party hosting is
 * d6): a placeholder holding its DAW_PLUGIN (model.h: the format, name,
 * vendor, id and its state file, kept for when it can be loaded). As an
 * effect it passes its input through; as an instrument it's silent. No
 * parameters. */

extern const DAW_DEVICE_TYPE daw_missing_type; /* "daw.missing" */
extern const DAW_DEVICE_TYPE
    daw_missing_instrument_type; /* "daw.missing_instrument" */

#endif
