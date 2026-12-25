#include "cpu.h"

#include "os/os.h"

unsigned daw_cpu_cores(void) { return daw_os_cores(); }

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
