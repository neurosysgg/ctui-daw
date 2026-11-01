#define _DEFAULT_SOURCE /* sysconf's _SC_NPROCESSORS_* */
#include "cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* cpu i's core's first sibling (thread_siblings_list: "0,8", "0-1"),
 * -1 when it can't be read (offline, no sysfs) */
static long first_sibling(long i) {
  char path[96];
  snprintf(path, sizeof path,
           "/sys/devices/system/cpu/cpu%ld/topology/thread_siblings_list", i);
  FILE *f = fopen(path, "r");
  if (!f) {
    return -1;
  }
  long first = -1;
  if (fscanf(f, "%ld", &first) != 1) {
    first = -1;
  }
  fclose(f);
  return first;
}

unsigned daw_cpu_cores(void) {
  const long conf = sysconf(_SC_NPROCESSORS_CONF);
  const long online = sysconf(_SC_NPROCESSORS_ONLN);
  unsigned cores = 0;
  for (long i = 0; i < conf; i++) {
    cores += first_sibling(i) == i;
  }
  if (!cores) {
    cores = online > 0 ? (unsigned)online : 1;
  }
  return cores;
}

unsigned daw_cpu_threads_max(void) { return daw_cpu_cores() * 2; }

unsigned daw_cpu_threads(int setting) {
  const unsigned most = daw_cpu_threads_max();
  if (setting <= 0) {
    return daw_cpu_cores();
  }
  return (unsigned)setting < most ? (unsigned)setting : most;
}

int daw_cpu_setting(double value) {
  return value >= 1.0 && value < 1e6 ? (int)value : value >= 1e6 ? 1000000 : 0;
}
