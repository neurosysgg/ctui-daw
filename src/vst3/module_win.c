/* module.h on Windows (hosting_win.c), under wine or not: a bundle's
 * DLL -- BUNDLE/Contents/x86_64-win/NAME.vst3, or BUNDLE itself when
 * it's a file -- loaded, its InitDll called, its factory taken. */

#include <windows.h>

#include <stdio.h>
#include <string.h>

#include "module.h"

/* a bundle renamed (its first `len` bytes the path): the only module there is
 * it, as daw_vst3_bundle_so finds it */
static void only_module(DAW_VST3_MODULE *module, const char *bundle,
                        size_t len) {
  char path_buf[4096];
  WIN32_FIND_DATAA found;
  snprintf(path_buf, sizeof path_buf, "%.*s/Contents/x86_64-win/*.vst3",
           (int)len, bundle);
  HANDLE handle = FindFirstFileA(path_buf, &found);

  if (handle != INVALID_HANDLE_VALUE) {
    char name[MAX_PATH];
    snprintf(name, sizeof name, "%s", found.cFileName);

    if (!FindNextFileA(handle, &found)) {
      snprintf(module->so, sizeof module->so, "%.*s/Contents/x86_64-win/%s",
               (int)len, bundle, name);
    }

    FindClose(handle);
  }
}

int daw_vst3_module_open(DAW_VST3_MODULE *module, const char *bundle, char *err,
                         size_t cap) {
  memset(module, 0, sizeof(*module));
  const DWORD a = GetFileAttributesA(bundle);

  if (a == INVALID_FILE_ATTRIBUTES) {
    snprintf(err, cap, "no %s", bundle);
    return 0;
  }

  if (a & FILE_ATTRIBUTE_DIRECTORY) {
    size_t len = strlen(bundle);
    while (len > 1 && (bundle[len - 1] == '/' || bundle[len - 1] == '\\')) {
      len--;
    }

    size_t b = len;
    while (b && bundle[b - 1] != '/' && bundle[b - 1] != '\\') {
      b--;
    }

    snprintf(module->so, sizeof module->so, "%.*s/Contents/x86_64-win/%.*s",
             (int)len, bundle, (int)(len - b), bundle + b);
    if (GetFileAttributesA(module->so) == INVALID_FILE_ATTRIBUTES) {
      only_module(module, bundle, len);
    }
  }

  else {
    snprintf(module->so, sizeof module->so, "%s", bundle);
  }

  /* whole and with '\\', what the loader asks for to look beside the
   * module for the DLLs it needs */
  char full[4096];
  const DWORD len = GetFullPathNameA(module->so, sizeof full, full, NULL);

  if (len && len < sizeof full) {
    snprintf(module->so, sizeof module->so, "%s", full);
  }

  HMODULE h = LoadLibraryExA(module->so, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!h) {
    snprintf(err, cap, "LoadLibrary %s: error %lu", module->so, GetLastError());
    return 0;
  }

  module->dl = h;
  typedef BOOL (*INIT)(void);
  INIT init = (INIT)(void (*)(void))GetProcAddress(h, "InitDll");

  if (init && !init()) {
    snprintf(err, cap, "its InitDll failed");
    daw_vst3_module_close(module);
    return 0;
  }

  module->exit = (bool (*)(void))(void (*)(void))GetProcAddress(h, "ExitDll");
  typedef struct Steinberg_IPluginFactory *(*GET)(void);
  GET get = (GET)(void (*)(void))GetProcAddress(h, "GetPluginFactory");

  module->factory = get ? get() : NULL;
  if (!module->factory) {
    snprintf(err, cap, "no plugin factory");
    daw_vst3_module_close(module);
    return 0;
  }

  module->factory2 =
      daw_vst3_query(module->factory, Steinberg_IPluginFactory2_iid);
  struct Steinberg_IPluginFactory3 *f3 =
      daw_vst3_query(module->factory, Steinberg_IPluginFactory3_iid);

  if (f3) {
    f3->lpVtbl->setHostContext(f3, daw_vst3_host_app());
    daw_vst3_release(f3);
  }

  return 1;
}

void daw_vst3_module_close(DAW_VST3_MODULE *module) {
  daw_vst3_release(module->factory2);
  daw_vst3_release(module->factory);
  module->factory = NULL;
  module->factory2 = NULL;

  if (module->exit) {
    module->exit(); /* ExitDll: a BOOL, but nothing reads it */
    module->exit = NULL;
  }

  if (module->dl) {
    FreeLibrary((HMODULE)module->dl);
    module->dl = NULL;
  }
}
