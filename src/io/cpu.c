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

unsigned daw_cpu_threads(int setting) {
  return setting > 0 ? (unsigned)setting : daw_cpu_cores();
}
