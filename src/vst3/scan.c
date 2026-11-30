#define _POSIX_C_SOURCE 200809L

#include "scan.h"

#include <stdio.h>
#include <string.h>

#include "module.h"
#include "json/json.h"

/* a fixed-size char8 field (not always NUL-terminated) quoted */
static void quote_n(CTUI_BUF *b, const char *s, size_t cap) {
  char t[257];
  size_t n = strnlen(s, cap < sizeof t - 1 ? cap : sizeof t - 1);
  memcpy(t, s, n);
  t[n] = 0;
  ctui_json_quote(b, t);
}

static void quote16(CTUI_BUF *b, const Steinberg_char16 *s, size_t max) {
  char t[1024];
  daw_vst3_utf8(s, max, t, sizeof t);
  ctui_json_quote(b, t);
}

static void buses(CTUI_BUF *b, struct Steinberg_Vst_IComponent *c,
                  Steinberg_Vst_BusDirection dir) {
  int32_t n = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio, dir);
  ctui_buf_add(b, "[", 1);
  for (int32_t i = 0, first = 1; i < n; i++) {
    struct Steinberg_Vst_BusInfo bi;
    memset(&bi, 0, sizeof bi);
    if (c->lpVtbl->getBusInfo(c, Steinberg_Vst_MediaTypes_kAudio, dir, i,
                              &bi) != Steinberg_kResultOk) {
      continue;
    }
    ctui_buf_add(b, first ? "{\"name\": " : ", {\"name\": ", first ? 9 : 11);
    first = 0;
    quote16(b, bi.name, 128);
    ctui_buf_printf(
        b, ", \"aux\": %d, \"channels\": %d, \"active\": %d}",
        bi.busType == Steinberg_Vst_BusTypes_kAux, (int)bi.channelCount,
        (bi.flags & Steinberg_Vst_BusInfo_BusFlags_kDefaultActive) ? 1 : 0);
  }
  ctui_buf_add(b, "]", 1);
}

static void params(CTUI_BUF *b, struct Steinberg_Vst_IEditController *ctl) {
  int32_t n = ctl ? ctl->lpVtbl->getParameterCount(ctl) : 0;
  ctui_buf_add(b, "[", 1);
  for (int32_t i = 0, first = 1; i < n; i++) {
    struct Steinberg_Vst_ParameterInfo p;
    memset(&p, 0, sizeof p);
    if (ctl->lpVtbl->getParameterInfo(ctl, i, &p) != Steinberg_kResultOk) {
      continue;
    }
    ctui_buf_printf(b, "%s{\"id\": %u, \"title\": ", first ? "" : ", ",
                    (unsigned)p.id);
    first = 0;
    quote16(b, p.title, 128);
    ctui_buf_add(b, ", \"short\": ", 11);
    quote16(b, p.shortTitle, 128);
    ctui_buf_add(b, ", \"units\": ", 11);
    quote16(b, p.units, 128);
    double def = p.defaultNormalizedValue;
    def = def >= 0 && def <= 1 ? def : 0; /* NaN too */
    ctui_buf_printf(b,
                    ", \"steps\": %d, \"default\": %.17g, \"unit\": %d, "
                    "\"flags\": %d}",
                    (int)p.stepCount, def, (int)p.unitId, (int)p.flags);
  }
  ctui_buf_add(b, "]", 1);
}

/* the parameters the plugin's IMidiMapping stands controllers for --
 * JUCE's 16 x 130 "MIDI CC" proxies among them: not knobs, and never a
 * value to send back (a CC 7 of 0 is silence) -- as [channel, cc, id] */
static void midi(CTUI_BUF *b, struct Steinberg_Vst_IEditController *ctl) {
  struct Steinberg_Vst_IMidiMapping *m =
      daw_vst3_query(ctl, Steinberg_Vst_IMidiMapping_iid);
  ctui_buf_add(b, "[", 1);
  for (int ch = 0, first = 1; m && ch < 16; ch++) {
    for (int cc = 0; cc < Steinberg_Vst_ControllerNumbers_kCountCtrlNumber;
         cc++) {
      Steinberg_Vst_ParamID id = 0;
      if (m->lpVtbl->getMidiControllerAssignment(m, 0, (Steinberg_int16)ch,
                                                 (Steinberg_Vst_CtrlNumber)cc,
                                                 &id) == Steinberg_kResultOk) {
        ctui_buf_printf(b, "%s[%d, %d, %u]", first ? "" : ", ", ch, cc,
                        (unsigned)id);
        first = 0;
      }
    }
  }
  ctui_buf_add(b, "]", 1);
  daw_vst3_release(m);
}

static void units(CTUI_BUF *b, struct Steinberg_Vst_IEditController *ctl) {
  struct Steinberg_Vst_IUnitInfo *u =
      daw_vst3_query(ctl, Steinberg_Vst_IUnitInfo_iid);
  int32_t n = u ? u->lpVtbl->getUnitCount(u) : 0;
  ctui_buf_add(b, "[", 1);
  for (int32_t i = 0, first = 1; i < n; i++) {
    struct Steinberg_Vst_UnitInfo ui;
    memset(&ui, 0, sizeof ui);
    if (u->lpVtbl->getUnitInfo(u, i, &ui) != Steinberg_kResultOk) {
      continue;
    }
    ctui_buf_printf(b, "%s{\"id\": %d, \"parent\": %d, \"name\": ",
                    first ? "" : ", ", (int)ui.id, (int)ui.parentUnitId);
    first = 0;
    quote16(b, ui.name, 128);
    ctui_buf_add(b, "}", 1);
  }
  ctui_buf_add(b, "]", 1);
  daw_vst3_release(u);
}

/* a class's info, version 2 where the factory has it (version 1's
 * fields otherwise, the rest empty) */
static int class_info(const DAW_VST3_MODULE *m, int i,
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

static void scan_class(CTUI_BUF *b, const DAW_VST3_MODULE *m,
                       const struct Steinberg_PClassInfo2 *ci) {
  char hex[33];
  Steinberg_TUID text = {0};
  memcpy(text, ci->cid, sizeof text);
#if defined(_WIN32)
  daw_vst3_tuid_com(text); /* named in text order, as on Linux */
#endif
  daw_vst3_tuid_hex(text, hex);
  ctui_buf_printf(b, "{\"cid\": \"%s\", \"name\": ", hex);
  quote_n(b, ci->name, sizeof ci->name);
  ctui_buf_add(b, ", \"vendor\": ", 12);
  quote_n(b, ci->vendor, sizeof ci->vendor);
  ctui_buf_add(b, ", \"version\": ", 13);
  quote_n(b, ci->version, sizeof ci->version);
  ctui_buf_add(b, ", \"sdk\": ", 9);
  quote_n(b, ci->sdkVersion, sizeof ci->sdkVersion);
  ctui_buf_add(b, ", \"sub\": ", 9);
  quote_n(b, ci->subCategories, sizeof ci->subCategories);

  DAW_VST3_INSTANCE in;
  char err[256];
  if (!daw_vst3_instance_open(&in, m->factory, ci->cid, NULL, err,
                              sizeof err)) {
    ctui_buf_add(b, ", \"error\": ", 11);
    ctui_json_quote(b, err);
    ctui_buf_add(b, "}", 1);
    return;
  }
  struct Steinberg_Vst_IComponent *c = in.comp;
  ctui_buf_add(b, ", \"inputs\": ", 12);
  buses(b, c, Steinberg_Vst_BusDirections_kInput);
  ctui_buf_add(b, ", \"outputs\": ", 13);
  buses(b, c, Steinberg_Vst_BusDirections_kOutput);
  ctui_buf_printf(
      b, ", \"events\": %d, \"events_out\": %d",
      (int)c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kEvent,
                                  Steinberg_Vst_BusDirections_kInput),
      (int)c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kEvent,
                                  Steinberg_Vst_BusDirections_kOutput));
  ctui_buf_add(b, ", \"params\": ", 12);
  params(b, in.ctl);
  ctui_buf_add(b, ", \"units\": ", 11);
  units(b, in.ctl);
  ctui_buf_add(b, ", \"midi\": ", 10);
  midi(b, in.ctl);
  ctui_buf_add(b, "}", 1);
  daw_vst3_instance_close(&in);
}

int daw_vst3_scan(const char *bundle, CTUI_BUF *b,
                  void (*flush)(CTUI_BUF *b, void *ctx), void *ctx) {
  ctui_buf_printf(b,
                  "{\"ctui-daw-vst3\": \"scan\", \"version\": %d, "
                  "\"bundle\": ",
                  DAW_VST3_SCAN_VERSION);
  ctui_json_quote(b, bundle);
  DAW_VST3_MODULE m;
  char err[512];
  if (!daw_vst3_module_open(&m, bundle, err, sizeof err)) {
    ctui_buf_add(b, ", \"error\": ", 11);
    ctui_json_quote(b, err);
    ctui_buf_add(b, "}\n", 2);
    return 0;
  }
  struct Steinberg_PFactoryInfo fi;
  memset(&fi, 0, sizeof fi);
  m.factory->lpVtbl->getFactoryInfo(m.factory, &fi);
  ctui_buf_add(b, ", \"vendor\": ", 12);
  quote_n(b, fi.vendor, sizeof fi.vendor);
  ctui_buf_add(b, ", \"classes\": [", 14);
  int32_t n = m.factory->lpVtbl->countClasses(m.factory);
  for (int32_t i = 0, first = 1; i < n; i++) {
    struct Steinberg_PClassInfo2 ci;
    if (!class_info(&m, i, &ci) ||
        strncmp(ci.category, DAW_VST3_AUDIO_CLASS, sizeof ci.category) != 0) {
      continue;
    }
    if (!first) {
      ctui_buf_add(b, ", ", 2);
    }
    first = 0;
    scan_class(b, &m, &ci);
    if (flush) {
      flush(b, ctx);
    }
  }
  ctui_buf_add(b, "]}\n", 3);
  daw_vst3_module_close(&m);
  return 1;
}
