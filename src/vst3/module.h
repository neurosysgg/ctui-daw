#ifndef DAW_VST3_MODULE_H
#define DAW_VST3_MODULE_H

/* A VST3 module loaded (the helper's): a bundle's shared object opened,
 * its ModuleEntry called, its factory taken, the host's context given
 * to it; an instance of a class made from it is instance.h's. */

#include <stdbool.h>
#include <stddef.h>

#include "host.h"
#include "instance.h"

typedef struct {
  void *dl;
  /* ModuleExit, once ModuleEntry said yes (C++'s bool: one byte) */
  bool (*exit)(void);
  struct Steinberg_IPluginFactory *factory;
  struct Steinberg_IPluginFactory2 *factory2; /* NULL: no class info 2 */
  char so[4096];                              /* the file loaded */
} DAW_VST3_MODULE;

/* 0 and why into err if it won't load */
int daw_vst3_module_open(DAW_VST3_MODULE *module, const char *bundle, char *err,
                         size_t cap);
void daw_vst3_module_close(DAW_VST3_MODULE *module);

#define DAW_VST3_AUDIO_CLASS "Audio Module Class" /* kVstAudioEffectClass */

#endif
