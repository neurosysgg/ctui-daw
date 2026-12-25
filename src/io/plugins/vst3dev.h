#ifndef DAW_VST3DEV_H
#define DAW_VST3DEV_H

/* A VST3 class the scan found, as a device type made at run time (the
 * engine's bridge.c plays it through its helper): "vst3.<class id>",
 * its role from its subcategories, a parameter per the plugin's (the
 * plugin's own ids: what projects store), its buses as the plan routes
 * them -- stereo each, the bridge converting to what the plugin has. A
 * parameter's plain value is its normalized one, or 0..n for one of n + 1
 * steps (a switch a toggle); read-only or hidden ones are off the panel,
 * and read-only ones never sent, nor the ones the plugin's IMidiMapping
 * stands controllers for (JUCE's 2080 "MIDI CC" proxies). */

#include "engine/device.h"
#include "vst3scan.h"

/* the type made (not added: daw_device_type_add does that); NULL out of
 * memory or for a class that wasn't made at its scan */
DAW_DEVICE_TYPE *daw_vst3_type_new(const DAW_VST3_BUNDLE *bundle,
                                   const DAW_VST3_CLASS *class_info);
void daw_vst3_type_free(DAW_DEVICE_TYPE *type);

/* "vst3." and the class id */
#define DAW_VST3_TYPE_PREFIX "vst3."

#endif
