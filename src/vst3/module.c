#define _GNU_SOURCE

#include "module.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include "io/plugins/vst3_bundle.h"
#include "runloop.h"

int daw_vst3_module_open(DAW_VST3_MODULE *module, const char *bundle, char *err,
                         size_t cap) {
  memset(module, 0, sizeof(*module));
  if (!daw_vst3_bundle_so(bundle, module->so, sizeof module->so)) {
    snprintf(err, cap, "no %s module in %s", "linux", bundle);
    return 0;
  }

  module->dl = dlopen(module->so, RTLD_NOW | RTLD_LOCAL);
  if (!module->dl) {
    snprintf(err, cap, "%s", dlerror());
    return 0;
  }

  bool (*entry)(void *) = (bool (*)(void *))dlsym(module->dl, "ModuleEntry");
  if (entry) {
    if (!entry(module->dl)) {
      snprintf(err, cap, "its ModuleEntry failed");
      daw_vst3_module_close(module);
      return 0;
    }

    module->exit = (bool (*)(void))dlsym(module->dl, "ModuleExit");
  }

  struct Steinberg_IPluginFactory *(*get)(void) =
      (struct Steinberg_IPluginFactory * (*)(void))
          dlsym(module->dl, "GetPluginFactory");
  module->factory = get ? get() : NULL;

  if (!module->factory) {
    snprintf(err, cap, "no plugin factory");
    daw_vst3_module_close(module);
    return 0;
  }

  module->factory2 =
      daw_vst3_query(module->factory, Steinberg_IPluginFactory2_iid);
  struct Steinberg_IPluginFactory3 *f3 =
      daw_vst3_query(module->factory, Steinberg_IPluginFactory3_iid);

  if (f3) {
    f3->lpVtbl->setHostContext(f3, daw_vst3_host_app());
    daw_vst3_release(f3);
  }

  return 1;
}

void daw_vst3_module_close(DAW_VST3_MODULE *module) {
  daw_vst3_loop_reset(); /* its handlers, while their code's there */
  daw_vst3_release(module->factory2);
  daw_vst3_release(module->factory);
  module->factory = NULL;
  module->factory2 = NULL;

  if (module->exit) {
    module->exit();
    module->exit = NULL;
  }

  if (module->dl) {
    dlclose(module->dl);
    module->dl = NULL;
  }
}
