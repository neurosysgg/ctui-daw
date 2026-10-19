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

int daw_vst3_instance_open(DAW_VST3_INSTANCE *in, const DAW_VST3_MODULE *m,
                           const Steinberg_TUID cid,
                           struct Steinberg_Vst_IComponentHandler *handler,
                           char *err, size_t cap) {
  memset(in, 0, sizeof(*in));
  struct Steinberg_IPluginFactory *f = m->factory;
  void *obj = NULL;
  if (f->lpVtbl->createInstance(f, cid,
                                (const char *)Steinberg_Vst_IComponent_iid,
                                &obj) != Steinberg_kResultOk ||
      !obj) {
    snprintf(err, cap, "its component wouldn't be made");
    return 0;
  }
  in->comp = obj;
  if (in->comp->lpVtbl->initialize(in->comp, daw_vst3_host_app()) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its component wouldn't initialize");
    daw_vst3_release(in->comp);
    in->comp = NULL;
    return 0;
  }
  in->proc = daw_vst3_query(in->comp, Steinberg_Vst_IAudioProcessor_iid);
  if (!in->proc) {
    snprintf(err, cap, "no audio processor");
    daw_vst3_instance_close(in);
    return 0;
  }
  /* the controller: a class of its own, or the component itself (a
   * "single component" plugin) */
  Steinberg_TUID ccid;
  obj = NULL;
  if (in->comp->lpVtbl->getControllerClassId(in->comp, ccid) ==
          Steinberg_kResultOk &&
      f->lpVtbl->createInstance(f, ccid,
                                (const char *)Steinberg_Vst_IEditController_iid,
                                &obj) == Steinberg_kResultOk &&
      obj) {
    in->ctl = obj;
    if (in->ctl->lpVtbl->initialize(in->ctl, daw_vst3_host_app()) !=
        Steinberg_kResultOk) {
      daw_vst3_release(in->ctl);
      in->ctl = NULL;
    } else {
      in->ctl_own = 1;
    }
  }
  if (!in->ctl) {
    in->ctl = daw_vst3_query(in->comp, Steinberg_Vst_IEditController_iid);
  }
  if (in->ctl && handler) {
    in->ctl->lpVtbl->setComponentHandler(in->ctl, handler);
  }
  if (in->ctl_own) {
    in->comp_cp = daw_vst3_query(in->comp, Steinberg_Vst_IConnectionPoint_iid);
    in->ctl_cp = daw_vst3_query(in->ctl, Steinberg_Vst_IConnectionPoint_iid);
    if (in->comp_cp && in->ctl_cp) {
      in->comp_cp->lpVtbl->connect(in->comp_cp, in->ctl_cp);
      in->ctl_cp->lpVtbl->connect(in->ctl_cp, in->comp_cp);
    } else {
      daw_vst3_release(in->comp_cp);
      daw_vst3_release(in->ctl_cp);
      in->comp_cp = in->ctl_cp = NULL;
    }
  }
  /* the controller learns the component's state (the SDK's host does
   * this before anything else is asked of it) */
  if (in->ctl) {
    DAW_VST3_STREAM s;
    daw_vst3_stream_init(&s, NULL, 0);
    if (in->comp->lpVtbl->getState(in->comp, daw_vst3_stream(&s)) ==
        Steinberg_kResultOk) {
      s.pos = 0;
      in->ctl->lpVtbl->setComponentState(in->ctl, daw_vst3_stream(&s));
    }
    daw_vst3_stream_free(&s);
  }
  return 1;
}

void daw_vst3_instance_close(DAW_VST3_INSTANCE *in) {
  if (in->comp_cp) {
    in->comp_cp->lpVtbl->disconnect(in->comp_cp, in->ctl_cp);
    in->ctl_cp->lpVtbl->disconnect(in->ctl_cp, in->comp_cp);
    daw_vst3_release(in->comp_cp);
    daw_vst3_release(in->ctl_cp);
  }
  if (in->ctl) {
    if (in->ctl_own) {
      in->ctl->lpVtbl->setComponentHandler(in->ctl, NULL);
      in->ctl->lpVtbl->terminate(in->ctl);
    }
    daw_vst3_release(in->ctl);
  }
  daw_vst3_release(in->proc);
  if (in->comp) {
    in->comp->lpVtbl->terminate(in->comp);
    daw_vst3_release(in->comp);
  }
  memset(in, 0, sizeof(*in));
}
