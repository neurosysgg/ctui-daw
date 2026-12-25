#ifndef DAW_TEST_PROC_H
#define DAW_TEST_PROC_H

/* a helper's process from outside, by its pid: killed, held (not gone, not
 * answering), let go on. Included before the rest: windows.h wants to be
 * first */

#ifdef _WIN32
#include <windows.h>

static inline void daw_test_kill(int pid) {
  HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)pid);
  if (h) {
    TerminateProcess(h, 1);
    CloseHandle(h);
  }
}
/* ntdll's NtSuspendProcess / NtResumeProcess: no call of kernel32's holds
 * a whole process */
static inline void daw_test_nt(int pid, const char *name) {
  HANDLE h = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, (DWORD)pid);
  LONG(NTAPI * f)(HANDLE) = (LONG(NTAPI *)(HANDLE))(
      void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name);

  if (h && f) {
    f(h);
  }

  if (h) {
    CloseHandle(h);
  }
}
static inline void daw_test_hold(int pid) {
  daw_test_nt(pid, "NtSuspendProcess");
}
static inline void daw_test_go_on(int pid) {
  daw_test_nt(pid, "NtResumeProcess");
}
#else
#include <signal.h>

static inline void daw_test_kill(int pid) { kill(pid, SIGKILL); }
static inline void daw_test_hold(int pid) { kill(pid, SIGSTOP); }
static inline void daw_test_go_on(int pid) { kill(pid, SIGCONT); }
#endif

#endif
