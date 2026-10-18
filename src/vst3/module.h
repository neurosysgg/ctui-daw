#ifndef DAW_VST3_MODULE_H
#define DAW_VST3_MODULE_H

/* A VST3 module loaded (the helper's): a bundle's shared object opened,
 * its ModuleEntry called, its factory taken, the host's context given
 * to it -- and one instance of a class made from it, its component,
 * processor and controller found and connected the way the SDK's
 * PlugProvider does. */

#include <stdbool.h>
#include <stddef.h>

#include "host.h"

typedef struct {
  void *dl;
  /* ModuleExit, once ModuleEntry said yes (C++'s bool: one byte) */
  bool (*exit)(void);
  struct Steinberg_IPluginFactory *factory;
  struct Steinberg_IPluginFactory2 *factory2; /* NULL: no class info 2 */
  char so[4096];                              /* the file loaded */
} DAW_VST3_MODULE;

/* 0 and why into err if it won't load */
int daw_vst3_module_open(DAW_VST3_MODULE *m, const char *bundle, char *err,
                         size_t cap);
void daw_vst3_module_close(DAW_VST3_MODULE *m);

/* a class's info, version 2 where the factory has it (version 1's
 * fields otherwise, the rest empty) */
int daw_vst3_class_info(const DAW_VST3_MODULE *m, int i,
                        struct Steinberg_PClassInfo2 *info);

#define DAW_VST3_AUDIO_CLASS "Audio Module Class" /* kVstAudioEffectClass */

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
int daw_vst3_instance_open(DAW_VST3_INSTANCE *in, const DAW_VST3_MODULE *m,
                           const Steinberg_TUID cid,
                           struct Steinberg_Vst_IComponentHandler *handler,
                           char *err, size_t cap);
void daw_vst3_instance_close(DAW_VST3_INSTANCE *in);

#endif
