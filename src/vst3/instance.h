#ifndef DAW_VST3_INSTANCE_H
#define DAW_VST3_INSTANCE_H

/* One instance of a VST3 class made from a module's factory: its
 * component, processor and controller found and connected the way the
 * SDK's PlugProvider does. Portable C over the factory alone, so
 * tools/winhost's Windows host builds it too (module.c, which loads the
 * module, is the Linux helper's). */

#include "host.h"

/* one instance of a class (an "Audio Module Class"): its component
 * (initialized), processor and controller (its own object, initialized
 * too, or the component itself), connected, the controller given the
 * component's state */
typedef struct {
  struct Steinberg_Vst_IComponent *comp;
  struct Steinberg_Vst_IAudioProcessor *proc;
  struct Steinberg_Vst_IEditController *ctl;               /* NULL: none */
  int ctl_own;                                             /* its own object */
  struct Steinberg_Vst_IConnectionPoint *comp_cp, *ctl_cp; /* connected */
} DAW_VST3_INSTANCE;

/* handler (NULL: none) is what the controller reports edits to */
int daw_vst3_instance_open(DAW_VST3_INSTANCE *instance,
                           struct Steinberg_IPluginFactory *factory,
                           const Steinberg_TUID cid,
                           struct Steinberg_Vst_IComponentHandler *handler,
                           char *err, size_t cap);
void daw_vst3_instance_close(DAW_VST3_INSTANCE *instance);

#endif
