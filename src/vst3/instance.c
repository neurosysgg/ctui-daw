#include "instance.h"

#include <stdio.h>
#include <string.h>

int daw_vst3_instance_open(DAW_VST3_INSTANCE *instance,
                           struct Steinberg_IPluginFactory *factory,
                           const Steinberg_TUID cid,
                           struct Steinberg_Vst_IComponentHandler *handler,
                           char *err, size_t cap) {
  memset(instance, 0, sizeof(*instance));
  void *obj = NULL;

  if (factory->lpVtbl->createInstance(
          factory, cid, (const char *)Steinberg_Vst_IComponent_iid, &obj) !=
          Steinberg_kResultOk ||
      !obj) {
    snprintf(err, cap, "its component wouldn't be made");
    return 0;
  }

  instance->comp = obj;
  if (instance->comp->lpVtbl->initialize(instance->comp, daw_vst3_host_app()) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its component wouldn't initialize");
    daw_vst3_release(instance->comp);
    instance->comp = NULL;

    return 0;
  }

  instance->proc =
      daw_vst3_query(instance->comp, Steinberg_Vst_IAudioProcessor_iid);
  if (!instance->proc) {
    snprintf(err, cap, "no audio processor");
    daw_vst3_instance_close(instance);
    return 0;
  }

  /* the controller: a class of its own, or the component itself (a
   * "single component" plugin) */
  Steinberg_TUID ccid;
  obj = NULL;

  if (instance->comp->lpVtbl->getControllerClassId(instance->comp, ccid) ==
          Steinberg_kResultOk &&
      factory->lpVtbl->createInstance(
          factory, ccid, (const char *)Steinberg_Vst_IEditController_iid,
          &obj) == Steinberg_kResultOk &&
      obj) {
    instance->ctl = obj;
    if (instance->ctl->lpVtbl->initialize(instance->ctl, daw_vst3_host_app()) !=
        Steinberg_kResultOk) {
      daw_vst3_release(instance->ctl);
      instance->ctl = NULL;
    }

    else {
      instance->ctl_own = 1;
    }
  }

  if (!instance->ctl) {
    instance->ctl =
        daw_vst3_query(instance->comp, Steinberg_Vst_IEditController_iid);
  }

  if (instance->ctl && handler) {
    instance->ctl->lpVtbl->setComponentHandler(instance->ctl, handler);
  }

  if (instance->ctl_own) {
    instance->comp_cp =
        daw_vst3_query(instance->comp, Steinberg_Vst_IConnectionPoint_iid);
    instance->ctl_cp =
        daw_vst3_query(instance->ctl, Steinberg_Vst_IConnectionPoint_iid);

    if (instance->comp_cp && instance->ctl_cp) {
      instance->comp_cp->lpVtbl->connect(instance->comp_cp, instance->ctl_cp);
      instance->ctl_cp->lpVtbl->connect(instance->ctl_cp, instance->comp_cp);
    }

    else {
      daw_vst3_release(instance->comp_cp);
      daw_vst3_release(instance->ctl_cp);
      instance->comp_cp = instance->ctl_cp = NULL;
    }
  }

  /* the controller learns the component's state (the SDK's host does
   * this before anything else is asked of it) */
  if (instance->ctl) {
    DAW_VST3_STREAM stream;
    daw_vst3_stream_init(&stream, NULL, 0);

    if (instance->comp->lpVtbl->getState(
            instance->comp, daw_vst3_stream(&stream)) == Steinberg_kResultOk) {
      stream.pos = 0;
      instance->ctl->lpVtbl->setComponentState(instance->ctl,
                                               daw_vst3_stream(&stream));
    }

    daw_vst3_stream_free(&stream);
  }

  return 1;
}

void daw_vst3_instance_close(DAW_VST3_INSTANCE *instance) {
  if (instance->comp_cp) {
    instance->comp_cp->lpVtbl->disconnect(instance->comp_cp, instance->ctl_cp);
    instance->ctl_cp->lpVtbl->disconnect(instance->ctl_cp, instance->comp_cp);
    daw_vst3_release(instance->comp_cp);
    daw_vst3_release(instance->ctl_cp);
  }

  if (instance->ctl) {
    if (instance->ctl_own) {
      instance->ctl->lpVtbl->setComponentHandler(instance->ctl, NULL);
      instance->ctl->lpVtbl->terminate(instance->ctl);
    }

    daw_vst3_release(instance->ctl);
  }

  daw_vst3_release(instance->proc);
  if (instance->comp) {
    instance->comp->lpVtbl->terminate(instance->comp);
    daw_vst3_release(instance->comp);
  }

  memset(instance, 0, sizeof(*instance));
}
