#define _GNU_SOURCE

#include "module.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include "io/vst3_bundle.h"
#include "runloop.h"

int daw_vst3_module_open(DAW_VST3_MODULE *m, const char *bundle, char *err,
                         size_t cap) {
  memset(m, 0, sizeof(*m));
  if (!daw_vst3_bundle_so(bundle, m->so, sizeof m->so)) {
    snprintf(err, cap, "no %s module in %s", "linux", bundle);
    return 0;
  }
  m->dl = dlopen(m->so, RTLD_NOW | RTLD_LOCAL);
  if (!m->dl) {
    snprintf(err, cap, "%s", dlerror());
    return 0;
  }
  bool (*entry)(void *) = (bool (*)(void *))dlsym(m->dl, "ModuleEntry");
  if (entry) {
    if (!entry(m->dl)) {
      snprintf(err, cap, "its ModuleEntry failed");
      daw_vst3_module_close(m);
      return 0;
    }
    m->exit = (bool (*)(void))dlsym(m->dl, "ModuleExit");
  }
  struct Steinberg_IPluginFactory *(*get)(void) =
      (struct Steinberg_IPluginFactory * (*)(void))
          dlsym(m->dl, "GetPluginFactory");
  m->factory = get ? get() : NULL;
  if (!m->factory) {
    snprintf(err, cap, "no plugin factory");
    daw_vst3_module_close(m);
    return 0;
  }
  m->factory2 = daw_vst3_query(m->factory, Steinberg_IPluginFactory2_iid);
  struct Steinberg_IPluginFactory3 *f3 =
      daw_vst3_query(m->factory, Steinberg_IPluginFactory3_iid);
  if (f3) {
    f3->lpVtbl->setHostContext(f3, daw_vst3_host_app());
    daw_vst3_release(f3);
  }
  return 1;
}

void daw_vst3_module_close(DAW_VST3_MODULE *m) {
  daw_vst3_loop_reset(); /* its handlers, while their code's there */
  daw_vst3_release(m->factory2);
  daw_vst3_release(m->factory);
  m->factory = NULL;
  m->factory2 = NULL;
  if (m->exit) {
    m->exit();
    m->exit = NULL;
  }
  if (m->dl) {
    dlclose(m->dl);
    m->dl = NULL;
  }
}

int daw_vst3_class_info(const DAW_VST3_MODULE *m, int i,
                        struct Steinberg_PClassInfo2 *info) {
  memset(info, 0, sizeof(*info));
  if (m->factory2) {
    return m->factory2->lpVtbl->getClassInfo2(m->factory2, i, info) ==
           Steinberg_kResultOk;
  }
  struct Steinberg_PClassInfo c;
  if (m->factory->lpVtbl->getClassInfo(m->factory, i, &c) !=
      Steinberg_kResultOk) {
    return 0;
  }
  memcpy(info->cid, c.cid, sizeof c.cid);
  info->cardinality = c.cardinality;
  memcpy(info->category, c.category, sizeof c.category);
  memcpy(info->name, c.name, sizeof c.name);
  return 1;
}
