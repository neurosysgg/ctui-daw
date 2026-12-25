#define _GNU_SOURCE

#include "cli_internal.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "engine/engine.h"
#include "import/syx.h"
#include "io/driver.h"
#include "os/os.h"
#include "ui/screen/screen.h"

/* The librarian on the command line (m5b): the system's MIDI ports, a
 * .syx sent to one a message at a time, a dump received from one into a
 * .syx. The driver and an engine with an empty song, as the screen runs
 * them (its MIDI out, its SysEx sent and seen). */

#define SYSEX_GAP_MS 20.0 /* between two messages sent, by default */

static volatile sig_atomic_t stop;

static void on_signal(int sig) {
  (void)sig;
  stop = 1;
}

static void sleep_ms(long ms) {
  struct timespec now = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&now, NULL);
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *cycle) {
  DAW_ENGINE *engine = user;
  daw_engine_midi(engine, cycle->midi, cycle->n_midi);
  daw_engine_process(engine, out, frames);

  if (cycle->midi_out && cycle->n_midi_out) {
    DAW_ENGINE_MIDI_OUT midi_outs[DAW_DRIVER_MIDI];
    const size_t cap = cycle->midi_out_cap < DAW_DRIVER_MIDI
                           ? cycle->midi_out_cap
                           : DAW_DRIVER_MIDI;
    const size_t count = daw_engine_midi_out(engine, midi_outs, cap);

    for (size_t i = 0; i < count; i++) {
      cycle->midi_out[i] = (DAW_DRIVER_MIDI_OUT){
          midi_outs[i].offset,
          midi_outs[i].slot,
          midi_outs[i].len,
          {midi_outs[i].b[0], midi_outs[i].b[1], midi_outs[i].b[2]},
          midi_outs[i].sx_len,
          midi_outs[i].sx};
    }

    *cycle->n_midi_out = (uint32_t)count;
  }
}

typedef struct {
  DAW_PROJECT *p;
  DAW_ENGINE *e;
  DAW_DRIVER *d;
} LIVE;

static void live_close(LIVE *live) {
  if (live->d) {
    daw_driver_close(live->d);
  }

  daw_engine_free(live->e);
  daw_project_free(live->p);
}

static int live_open(LIVE *live, const char *driver) {
  memset(live, 0, sizeof *live);
  char err[256];

  live->p = daw_project_new(48000);
  live->e = live->p ? daw_engine_new(live->p->rate) : NULL;

  if (!live->e || !daw_engine_install(live->e, live->p, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", live->e ? err : "out of memory");
    live_close(live);
    return 0;
  }

  DAW_DRIVER_CONFIG config = {"ctui-daw-sysex", live->p->rate, 256,
                              on_cycle,         live->e,       1};
  live->d = daw_driver_open(driver, &config, err, sizeof err);

  if (!live->d) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    live_close(live);
    return 0;
  }

  daw_driver_active(live->d, 1);
  sleep_ms(300); /* the registry's ports come in */
  return 1;
}

/* the ports (outputs: the synths' inputs; else the sources) */
static size_t ports(DAW_DRIVER *driver, int outputs, DAW_DRIVER_PORT *out) {
  return outputs ? daw_driver_midi_ports(driver, out, DAW_DRIVER_PORTS)
                 : daw_driver_midi_sources(driver, out, DAW_DRIVER_PORTS);
}

/* the port `want` names: its alias whole, else the one alias or
 * description it's part of (any case); NULL, said, for none or several */
static const DAW_DRIVER_PORT *find(DAW_DRIVER *driver, int outputs,
                                   const char *want, DAW_DRIVER_PORT *list) {
  size_t len = 0;
  for (int tries = 0; tries < 10 && len == 0; tries++) {
    len = ports(driver, outputs, list);
    if (!len) {
      sleep_ms(100);
    }
  }

  const DAW_DRIVER_PORT *hit = NULL;
  int hits = 0;

  for (size_t i = 0; i < len; i++) {
    if (!strcmp(list[i].name, want)) {
      return &list[i];
    }

    if (daw_os_strcasestr(list[i].name, want) ||
        daw_os_strcasestr(list[i].desc, want)) {
      hit = &list[i];
      hits++;
    }
  }

  if (hits == 1) {
    return hit;
  }

  fprintf(stderr, "ctui-daw: %s MIDI %s \"%s\"%s\n",
          hits ? "more than one" : "no", outputs ? "output" : "input", want,
          len ? "; there are:" : " (none at all)");
  for (size_t i = 0; i < len; i++) {
    fprintf(stderr, "  %s\n", list[i].name);
  }

  return NULL;
}

static int cmd_ports(const char *driver) {
  LIVE live;
  if (!live_open(&live, driver)) {
    return 1;
  }

  DAW_DRIVER_PORT list[DAW_DRIVER_PORTS];
  for (int out = 1; out >= 0; out--) {
    size_t len = 0;
    for (int tries = 0; tries < 5 && len == 0; tries++) {
      len = ports(live.d, out, list);
      if (!len) {
        sleep_ms(100);
      }
    }

    printf("%s:%s\n",
           out ? "MIDI outputs (send to)" : "MIDI inputs (receive from)",
           len ? "" : " none");
    for (size_t i = 0; i < len; i++) {
      printf("  %s\n", list[i].name);
    }
  }

  live_close(&live);
  return 0;
}

static int cmd_send(const char *file, const char *port, double gap_ms,
                    const char *driver) {
  DAW_SYX syx;
  char err[512];

  if (!daw_syx_read(file, &syx, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s\n", err);
    return 1;
  }

  LIVE live;
  if (!live_open(&live, driver)) {
    daw_syx_free(&syx);
    return 1;
  }

  DAW_DRIVER_PORT list[DAW_DRIVER_PORTS];
  const DAW_DRIVER_PORT *to = find(live.d, 1, port, list);

  if (!to) {
    live_close(&live);
    daw_syx_free(&syx);
    return 1;
  }

  const char *patch[1] = {to->name};
  daw_driver_midi_patch(live.d, patch, 1);
  sleep_ms(300); /* linked */
  static DAW_ENGINE_SYSEX job;

  job = (DAW_ENGINE_SYSEX){
      syx.bytes, syx.at, syx.len,
      syx.n,     0,      (uint32_t)(gap_ms * live.p->rate / 1000.0 + 0.5),
      0,         0,      0};
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  daw_engine_sysex_send(live.e, &job);
  uint32_t shown = UINT32_MAX;

  while (!atomic_load(&job.done)) {
    if (stop) {
      atomic_store(&job.cancel, 1);
    }

    const uint32_t sent = atomic_load(&job.sent);
    if (sent != shown) {
      fprintf(stderr, "\r%u / %zu messages", sent, syx.n);
      shown = sent;
    }

    sleep_ms(10);
  }

  sleep_ms(100); /* the last one's pieces out */
  const uint32_t sent = atomic_load(&job.sent);

  fprintf(stderr, "\r%u / %zu messages (%zu bytes) to %s%s\n", sent, syx.n,
          syx.n_bytes, to->desc, sent < syx.n ? ": stopped" : "");
  if (syx.skipped || syx.dropped) {
    fprintf(stderr,
            "ctui-daw: %zu bytes outside a message skipped, %zu "
            "broken messages left out\n",
            syx.skipped, syx.dropped);
  }

  live_close(&live);
  daw_syx_free(&syx);
  return sent < syx.n;
}

static int cmd_receive(const char *file, const char *port, double idle,
                       const char *driver) {
  LIVE live;
  if (!live_open(&live, driver)) {
    return 1;
  }

  DAW_DRIVER_PORT list[DAW_DRIVER_PORTS];
  const DAW_DRIVER_PORT *from = find(live.d, 0, port, list);

  if (!from) {
    live_close(&live);
    return 1;
  }

  const char *patch[1] = {from->name}; /* slot 1 */
  daw_driver_midi_in_patch(live.d, patch, 1);
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);
  fprintf(stderr,
          "listening to %s: start the dump on the synth (ctrl+C "
          "ends it%s)\n",
          from->desc, idle > 0 ? ", or a pause" : "");
  size_t cap = 1 << 16;
  size_t len = 0;
  size_t msgs = 0;
  uint8_t *all = malloc(cap);
  static uint8_t buf[DAW_MIDI_SYSEX_MAX];
  struct timespec last = {0, 0};

  while (all && !stop) {
    uint8_t slot;
    size_t idx;

    while ((idx = daw_engine_sysex_seen(live.e, buf, sizeof buf, &slot)) > 0) {
      if (slot != 1) {
        continue;
      }

      if (len + idx > cap) {
        uint8_t *bytes = realloc(all, (cap = (len + idx) * 2));
        if (!bytes) {
          free(all);
          all = NULL;
          break;
        }

        all = bytes;
      }

      memcpy(all + len, buf, idx);
      len += idx;
      msgs++;
      clock_gettime(CLOCK_MONOTONIC, &last);
      fprintf(stderr, "\r%zu messages, %zu bytes", msgs, len);
    }

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    if (msgs && idle > 0 &&
        (double)(now.tv_sec - last.tv_sec) +
                (double)(now.tv_nsec - last.tv_nsec) / 1e9 >
            idle) {
      break;
    }

    sleep_ms(10);
  }

  live_close(&live);
  if (!all) {
    fprintf(stderr, "ctui-daw: out of memory\n");
    return 1;
  }

  fprintf(stderr, "%s", msgs ? "\n" : "");
  int rc = 0;
  char err[512];

  if (!msgs) {
    fprintf(stderr, "ctui-daw: nothing came: nothing written\n");
    rc = 1;
  }

  else if (!daw_syx_write(file, all, len, err, sizeof err)) {
    fprintf(stderr, "ctui-daw: %s: %s\n", file, err);
    rc = 1;
  }

  else {
    printf("%s: %zu messages, %zu bytes\n", file, msgs, len);
  }

  free(all);
  return rc;
}

int daw_cli_cmd_sysex(int argc, char **argv) {
  const char *driver = DAW_DRIVER_DEFAULT;
  double gap = daw_screen_config_number("sysex_gap_ms", SYSEX_GAP_MS);
  double idle = 3.0;
  const char *pos[3] = {NULL, NULL, NULL};
  int npos = 0;

  for (int i = 0; i < argc; i++) {
    if (!strcmp(argv[i], "--driver") && i + 1 < argc) {
      driver = argv[++i];
    }

    else if (!strcmp(argv[i], "--gap") && i + 1 < argc) {
      if (!daw_cli_number("--gap", argv[++i], 0, 10000, &gap)) {
        return 2;
      }
    }

    else if (!strcmp(argv[i], "--idle") && i + 1 < argc) {
      if (!daw_cli_number("--idle", argv[++i], 0, 3600, &idle)) {
        return 2;
      }
    }

    else if (npos < 3 && argv[i][0] != '-') {
      pos[npos++] = argv[i];
    }

    else {
      daw_cli_usage();
      return 2;
    }
  }

  if (npos == 1 && !strcmp(pos[0], "ports")) {
    return cmd_ports(driver);
  }

  if (npos == 3 && !strcmp(pos[0], "send")) {
    return cmd_send(pos[1], pos[2], gap, driver);
  }

  if (npos == 3 && !strcmp(pos[0], "receive")) {
    return cmd_receive(pos[1], pos[2], idle, driver);
  }

  daw_cli_usage();
  return 2;
}
