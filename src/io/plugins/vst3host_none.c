/* vst3host.h where no plugin helper is started yet (Windows, until w4
 * brings its own: a helper process, its block in a file mapping, its
 * wakes as events): every open fails, saying so; the rest has no bridge
 * to ask. Built in vst3host.c's place. */
#include "vst3host.h"

#include <stdio.h>
#include <time.h>

DAW_BRIDGE *daw_vst3_bridge_open(void *user, const DAW_SETUP *s,
                                 const void *data) {
  (void)s;
  (void)data;
  DAW_VST3_HOST *h = user;
  snprintf(h->error, sizeof h->error, "no plugin hosting on Windows yet");
  return NULL;
}

void daw_vst3_bridge_close(void *user, DAW_BRIDGE *b) {
  (void)user;
  (void)b;
}

int daw_vst3_bridge_settle(DAW_BRIDGE *b) {
  (void)b;
  return -1;
}

int daw_vst3_bridge_get_state(DAW_BRIDGE *b, void **blob, size_t *len) {
  (void)b;
  *blob = NULL;
  *len = 0;
  return 0;
}

int daw_vst3_bridge_set_state(DAW_BRIDGE *b, const void *blob, size_t len) {
  (void)b;
  (void)blob;
  (void)len;
  return 0;
}

int daw_vst3_bridge_state_ask(DAW_BRIDGE *b) {
  (void)b;
  return 0;
}

int daw_vst3_bridge_state_take(DAW_BRIDGE *b, int64_t deadline, void **blob,
                               size_t *len) {
  (void)b;
  (void)deadline;
  *blob = NULL;
  *len = 0;
  return 0;
}

int64_t daw_vst3_deadline(unsigned ms) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec + (int64_t)ms * 1000000;
}

int daw_vst3_bridge_get_params(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                               float *plain) {
  (void)b;
  (void)t;
  (void)plain;
  return 0;
}

int daw_vst3_bridge_text(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                         uint32_t index, float plain, char *buf, size_t cap) {
  (void)b;
  (void)t;
  (void)index;
  (void)plain;
  (void)buf;
  (void)cap;
  return 0;
}

int daw_vst3_bridge_parse(DAW_BRIDGE *b, const DAW_DEVICE_TYPE *t,
                          uint32_t index, const char *text, float *plain) {
  (void)b;
  (void)t;
  (void)index;
  (void)text;
  (void)plain;
  return 0;
}

int daw_vst3_bridge_editor(DAW_BRIDGE *b, int show, const char *title, int *w,
                           int *h, uint32_t *window, char *err, size_t cap) {
  (void)b;
  (void)show;
  (void)title;
  (void)w;
  (void)h;
  (void)window;
  snprintf(err, cap, "no plugin hosting on Windows yet");
  return 0;
}

int daw_vst3_bridge_editor_shown(const DAW_BRIDGE *b) {
  (void)b;
  return 0;
}

int daw_vst3_bridge_events(DAW_BRIDGE *b, DAW_VST3_EVENT *out, int max) {
  (void)b;
  (void)out;
  (void)max;
  return 0;
}

int daw_vst3_bridge_pid(const DAW_BRIDGE *b) {
  (void)b;
  return -1;
}
