#define _POSIX_C_SOURCE 200809L

#include "scan.h"

#include <stdio.h>
#include <string.h>

#include "module.h"
#include "json/json.h"

/* a fixed-size char8 field (not always NUL-terminated) quoted */
static void quote_n(CTUI_BUF *buf, const char *text, size_t cap) {
  char title[257];
  size_t len = strnlen(text, cap < sizeof title - 1 ? cap : sizeof title - 1);

  memcpy(title, text, len);
  title[len] = 0;
  ctui_json_quote(buf, title);
}

static void quote16(CTUI_BUF *buf, const Steinberg_char16 *char16, size_t max) {
  char text[1024];
  daw_vst3_utf8(char16, max, text, sizeof text);
  ctui_json_quote(buf, text);
}

static void buses(CTUI_BUF *buf, struct Steinberg_Vst_IComponent *component,
                  Steinberg_Vst_BusDirection dir) {
  int32_t count = component->lpVtbl->getBusCount(
      component, Steinberg_Vst_MediaTypes_kAudio, dir);
  ctui_buf_add(buf, "[", 1);

  for (int32_t i = 0, first = 1; i < count; i++) {
    struct Steinberg_Vst_BusInfo bus_info;
    memset(&bus_info, 0, sizeof bus_info);

    if (component->lpVtbl->getBusInfo(component,
                                      Steinberg_Vst_MediaTypes_kAudio, dir, i,
                                      &bus_info) != Steinberg_kResultOk) {
      continue;
    }

    ctui_buf_add(buf, first ? "{\"name\": " : ", {\"name\": ", first ? 9 : 11);
    first = 0;
    quote16(buf, bus_info.name, 128);
    ctui_buf_printf(
        buf, ", \"aux\": %d, \"channels\": %d, \"active\": %d}",
        bus_info.busType == Steinberg_Vst_BusTypes_kAux,
        (int)bus_info.channelCount,
        (bus_info.flags & Steinberg_Vst_BusInfo_BusFlags_kDefaultActive) ? 1
                                                                         : 0);
  }

  ctui_buf_add(buf, "]", 1);
}

static void params(CTUI_BUF *buf,
                   struct Steinberg_Vst_IEditController *controller) {
  int32_t count =
      controller ? controller->lpVtbl->getParameterCount(controller) : 0;
  ctui_buf_add(buf, "[", 1);

  for (int32_t i = 0, first = 1; i < count; i++) {
    struct Steinberg_Vst_ParameterInfo info;
    memset(&info, 0, sizeof info);

    if (controller->lpVtbl->getParameterInfo(controller, i, &info) !=
        Steinberg_kResultOk) {
      continue;
    }

    ctui_buf_printf(buf, "%s{\"id\": %u, \"title\": ", first ? "" : ", ",
                    (unsigned)info.id);
    first = 0;
    quote16(buf, info.title, 128);
    ctui_buf_add(buf, ", \"short\": ", 11);
    quote16(buf, info.shortTitle, 128);
    ctui_buf_add(buf, ", \"units\": ", 11);
    quote16(buf, info.units, 128);
    double defaultNormalizedValue = info.defaultNormalizedValue;

    defaultNormalizedValue =
        defaultNormalizedValue >= 0 && defaultNormalizedValue <= 1
            ? defaultNormalizedValue
            : 0; /* NaN too */
    ctui_buf_printf(buf,
                    ", \"steps\": %d, \"default\": %.17g, \"unit\": %d, "
                    "\"flags\": %d}",
                    (int)info.stepCount, defaultNormalizedValue,
                    (int)info.unitId, (int)info.flags);
  }

  ctui_buf_add(buf, "]", 1);
}

/* the parameters the plugin's IMidiMapping stands controllers for --
 * JUCE's 16 x 130 "MIDI CC" proxies among them: not knobs, and never a
 * value to send back (a CC 7 of 0 is silence) -- as [channel, cc, id] */
static void midi(CTUI_BUF *buf,
                 struct Steinberg_Vst_IEditController *controller) {
  struct Steinberg_Vst_IMidiMapping *mapping =
      daw_vst3_query(controller, Steinberg_Vst_IMidiMapping_iid);
  ctui_buf_add(buf, "[", 1);

  for (int ch = 0, first = 1; mapping && ch < 16; ch++) {
    for (int cc = 0; cc < Steinberg_Vst_ControllerNumbers_kCountCtrlNumber;
         cc++) {
      Steinberg_Vst_ParamID id = 0;
      if (mapping->lpVtbl->getMidiControllerAssignment(
              mapping, 0, (Steinberg_int16)ch, (Steinberg_Vst_CtrlNumber)cc,
              &id) == Steinberg_kResultOk) {
        ctui_buf_printf(buf, "%s[%d, %d, %u]", first ? "" : ", ", ch, cc,
                        (unsigned)id);
        first = 0;
      }
    }
  }

  ctui_buf_add(buf, "]", 1);
  daw_vst3_release(mapping);
}

static void units(CTUI_BUF *buf,
                  struct Steinberg_Vst_IEditController *controller) {
  struct Steinberg_Vst_IUnitInfo *info =
      daw_vst3_query(controller, Steinberg_Vst_IUnitInfo_iid);
  int32_t count = info ? info->lpVtbl->getUnitCount(info) : 0;

  ctui_buf_add(buf, "[", 1);
  for (int32_t i = 0, first = 1; i < count; i++) {
    struct Steinberg_Vst_UnitInfo ui;
    memset(&ui, 0, sizeof ui);

    if (info->lpVtbl->getUnitInfo(info, i, &ui) != Steinberg_kResultOk) {
      continue;
    }

    ctui_buf_printf(buf, "%s{\"id\": %d, \"parent\": %d, \"name\": ",
                    first ? "" : ", ", (int)ui.id, (int)ui.parentUnitId);
    first = 0;
    quote16(buf, ui.name, 128);
    ctui_buf_add(buf, "}", 1);
  }

  ctui_buf_add(buf, "]", 1);
  daw_vst3_release(info);
}

/* a class's info, version 2 where the factory has it (version 1's
 * fields otherwise, the rest empty) */
static int class_info(const DAW_VST3_MODULE *module, int i,
                      struct Steinberg_PClassInfo2 *info) {
  memset(info, 0, sizeof(*info));
  if (module->factory2) {
    return module->factory2->lpVtbl->getClassInfo2(module->factory2, i, info) ==
           Steinberg_kResultOk;
  }

  struct Steinberg_PClassInfo pclass_info;
  if (module->factory->lpVtbl->getClassInfo(module->factory, i, &pclass_info) !=
      Steinberg_kResultOk) {
    return 0;
  }

  memcpy(info->cid, pclass_info.cid, sizeof pclass_info.cid);
  info->cardinality = pclass_info.cardinality;
  memcpy(info->category, pclass_info.category, sizeof pclass_info.category);
  memcpy(info->name, pclass_info.name, sizeof pclass_info.name);

  return 1;
}

static void scan_class(CTUI_BUF *buf, const DAW_VST3_MODULE *module,
                       const struct Steinberg_PClassInfo2 *ci) {
  char hex[33];
  Steinberg_TUID text = {0};

  memcpy(text, ci->cid, sizeof text);
#if defined(_WIN32)
  daw_vst3_tuid_com(text); /* named in text order, as on Linux */
#endif
  daw_vst3_tuid_hex(text, hex);
  ctui_buf_printf(buf, "{\"cid\": \"%s\", \"name\": ", hex);
  quote_n(buf, ci->name, sizeof ci->name);
  ctui_buf_add(buf, ", \"vendor\": ", 12);
  quote_n(buf, ci->vendor, sizeof ci->vendor);
  ctui_buf_add(buf, ", \"version\": ", 13);
  quote_n(buf, ci->version, sizeof ci->version);
  ctui_buf_add(buf, ", \"sdk\": ", 9);
  quote_n(buf, ci->sdkVersion, sizeof ci->sdkVersion);
  ctui_buf_add(buf, ", \"sub\": ", 9);
  quote_n(buf, ci->subCategories, sizeof ci->subCategories);

  DAW_VST3_INSTANCE instance;
  char err[256];

  if (!daw_vst3_instance_open(&instance, module->factory, ci->cid, NULL, err,
                              sizeof err)) {
    ctui_buf_add(buf, ", \"error\": ", 11);
    ctui_json_quote(buf, err);
    ctui_buf_add(buf, "}", 1);

    return;
  }

  struct Steinberg_Vst_IComponent *component = instance.comp;
  ctui_buf_add(buf, ", \"inputs\": ", 12);
  buses(buf, component, Steinberg_Vst_BusDirections_kInput);
  ctui_buf_add(buf, ", \"outputs\": ", 13);
  buses(buf, component, Steinberg_Vst_BusDirections_kOutput);
  ctui_buf_printf(buf, ", \"events\": %d, \"events_out\": %d",
                  (int)component->lpVtbl->getBusCount(
                      component, Steinberg_Vst_MediaTypes_kEvent,
                      Steinberg_Vst_BusDirections_kInput),
                  (int)component->lpVtbl->getBusCount(
                      component, Steinberg_Vst_MediaTypes_kEvent,
                      Steinberg_Vst_BusDirections_kOutput));
  ctui_buf_add(buf, ", \"params\": ", 12);
  params(buf, instance.ctl);
  ctui_buf_add(buf, ", \"units\": ", 11);
  units(buf, instance.ctl);
  ctui_buf_add(buf, ", \"midi\": ", 10);
  midi(buf, instance.ctl);
  ctui_buf_add(buf, "}", 1);
  daw_vst3_instance_close(&instance);
}

int daw_vst3_scan(const char *bundle, CTUI_BUF *buf,
                  void (*flush)(CTUI_BUF *buf, void *ctx), void *ctx) {
  ctui_buf_printf(buf,
                  "{\"ctui-daw-vst3\": \"scan\", \"version\": %d, "
                  "\"bundle\": ",
                  DAW_VST3_SCAN_VERSION);
  ctui_json_quote(buf, bundle);
  DAW_VST3_MODULE module;
  char err[512];

  if (!daw_vst3_module_open(&module, bundle, err, sizeof err)) {
    ctui_buf_add(buf, ", \"error\": ", 11);
    ctui_json_quote(buf, err);
    ctui_buf_add(buf, "}\n", 2);

    return 0;
  }

  struct Steinberg_PFactoryInfo fi;
  memset(&fi, 0, sizeof fi);
  module.factory->lpVtbl->getFactoryInfo(module.factory, &fi);
  ctui_buf_add(buf, ", \"vendor\": ", 12);
  quote_n(buf, fi.vendor, sizeof fi.vendor);
  ctui_buf_add(buf, ", \"classes\": [", 14);
  int32_t count = module.factory->lpVtbl->countClasses(module.factory);

  for (int32_t i = 0, first = 1; i < count; i++) {
    struct Steinberg_PClassInfo2 ci;
    if (!class_info(&module, i, &ci) ||
        strncmp(ci.category, DAW_VST3_AUDIO_CLASS, sizeof ci.category) != 0) {
      continue;
    }

    if (!first) {
      ctui_buf_add(buf, ", ", 2);
    }

    first = 0;
    scan_class(buf, &module, &ci);

    if (flush) {
      flush(buf, ctx);
    }
  }

  ctui_buf_add(buf, "]}\n", 3);
  daw_vst3_module_close(&module);
  return 1;
}
