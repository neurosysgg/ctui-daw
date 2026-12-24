/* module.h on Windows (hosting_win.c), under wine or not: a bundle's
 * DLL -- BUNDLE/Contents/x86_64-win/NAME.vst3, or BUNDLE itself when
 * it's a file -- loaded, its InitDll called, its factory taken. */

#include <windows.h>

#include <stdio.h>
#include <string.h>

#include "module.h"

/* a bundle renamed (its first n bytes the path): the only module there is
 * it, as daw_vst3_bundle_so finds it */
static void only_module(DAW_VST3_MODULE *m, const char *bundle, size_t n) {
  char p[4096];
  WIN32_FIND_DATAA f;
  snprintf(p, sizeof p, "%.*s/Contents/x86_64-win/*.vst3", (int)n, bundle);
  HANDLE d = FindFirstFileA(p, &f);
  if (d != INVALID_HANDLE_VALUE) {
    char name[MAX_PATH];
    snprintf(name, sizeof name, "%s", f.cFileName);
    if (!FindNextFileA(d, &f)) {
      snprintf(m->so, sizeof m->so, "%.*s/Contents/x86_64-win/%s", (int)n,
               bundle, name);
    }
    FindClose(d);
  }
}

int daw_vst3_module_open(DAW_VST3_MODULE *m, const char *bundle, char *err,
                         size_t cap) {
  memset(m, 0, sizeof(*m));
  const DWORD a = GetFileAttributesA(bundle);
  if (a == INVALID_FILE_ATTRIBUTES) {
    snprintf(err, cap, "no %s", bundle);
    return 0;
  }
  if (a & FILE_ATTRIBUTE_DIRECTORY) {
    size_t n = strlen(bundle);
    while (n > 1 && (bundle[n - 1] == '/' || bundle[n - 1] == '\\')) {
      n--;
    }
    size_t b = n;
    while (b && bundle[b - 1] != '/' && bundle[b - 1] != '\\') {
      b--;
    }
    snprintf(m->so, sizeof m->so, "%.*s/Contents/x86_64-win/%.*s", (int)n,
             bundle, (int)(n - b), bundle + b);
    if (GetFileAttributesA(m->so) == INVALID_FILE_ATTRIBUTES) {
      only_module(m, bundle, n);
    }
  } else {
    snprintf(m->so, sizeof m->so, "%s", bundle);
  }
  /* whole and with '\\', what the loader asks for to look beside the
   * module for the DLLs it needs */
  char full[4096];
  const DWORD len = GetFullPathNameA(m->so, sizeof full, full, NULL);
  if (len && len < sizeof full) {
    snprintf(m->so, sizeof m->so, "%s", full);
  }
  HMODULE h = LoadLibraryExA(m->so, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!h) {
    snprintf(err, cap, "LoadLibrary %s: error %lu", m->so, GetLastError());
    return 0;
  }
  m->dl = h;
  typedef BOOL (*INIT)(void);
  INIT init = (INIT)(void (*)(void))GetProcAddress(h, "InitDll");
  if (init && !init()) {
    snprintf(err, cap, "its InitDll failed");
    daw_vst3_module_close(m);
    return 0;
  }
  m->exit = (bool (*)(void))(void (*)(void))GetProcAddress(h, "ExitDll");
  typedef struct Steinberg_IPluginFactory *(*GET)(void);
  GET get = (GET)(void (*)(void))GetProcAddress(h, "GetPluginFactory");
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
  daw_vst3_release(m->factory2);
  daw_vst3_release(m->factory);
  m->factory = NULL;
  m->factory2 = NULL;
  if (m->exit) {
    m->exit(); /* ExitDll: a BOOL, but nothing reads it */
    m->exit = NULL;
  }
  if (m->dl) {
    FreeLibrary((HMODULE)m->dl);
    m->dl = NULL;
  }
}
