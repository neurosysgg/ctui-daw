/* The screen's command: `ctui-daw [SONG] [-w]`, the song (or a starter)
 * opened in the screen (src/ui/screen/) */
#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/model.h"
#include "import/pack.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "io/config.h"
#include "io/driver.h"
#include "os/os.h"
#include "ui/screen/screen.h"

int daw_cli_cmd_screen(int argc, char **argv) {
  const char *driver = DAW_DRIVER_DEFAULT;
  const char *song = NULL;
  /* config.json's defaults (the Settings view's Audio and Look), the
   * flags over them */
  const DAW_CONFIG *config = daw_config_user();
  static char cfg_driver[32];

  if (daw_config_has(config, "driver")) {
    snprintf(cfg_driver, sizeof cfg_driver, "%s",
             daw_config_str(config, "driver", driver));
    driver = cfg_driver;
  }

  const double q = daw_config_number(config, "quantum", 256);
  uint32_t quantum = q >= 16 && q <= 8192 ? (uint32_t)q : 256;
#ifdef _WIN32
  int window = DAW_SCREEN_WINDOW_OWN; /* no terminal to draw in */
#else
  int window = daw_config_bool(config, "window", 0) ? DAW_SCREEN_WINDOW_OWN : 0;
#endif
  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "-w") == 0 || strcmp(argv[i], "--window") == 0) {
      window = window ? window : DAW_SCREEN_WINDOW_OWN;
    }

    else if (strcmp(argv[i], "--terminal") == 0) {
      window = 0; /* over config.json's "window" */
    }

    else if (strcmp(argv[i], "--ctui-host") == 0) {
      window = DAW_SCREEN_WINDOW_HOST;
    }

    else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
      driver = argv[++i];
    }

    else if (strcmp(argv[i], "--quantum") == 0 && i + 1 < argc) {
      if (!daw_cli_count(argv[i], argv[i + 1], 16, 8192, &quantum)) {
        return 2;
      }

      i++;
    }

    else if (argv[i][0] != '-' && !song) {
      song = argv[i];
    }

    else {
      daw_cli_usage();
      return 2;
    }
  }

  /* a package opens as the folder beside it, unpacked there first */
  char beside[4096];
  if (song && daw_pack_is(song)) {
    char err[512];
    if (!daw_pack_open_beside(song, beside, sizeof beside, err, sizeof err)) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return 1;
    }

    song = beside;
  }

  /* a project's folder whole: an autosave names its files as the model
   * does, and may be read from elsewhere */
  char whole[4096];
  char found[4096];

  if (song && daw_project_is(song, found, sizeof found)) {
    char *real = daw_os_realpath(found);
    if (real && snprintf(whole, sizeof whole, "%s", real) < (int)sizeof whole) {
      song = whole;
    }

    free(real);
  }

  DAW_PROJECT *this_project =
      song ? daw_cli_load_head(song, DAW_SAMPLE_HEAD) : daw_screen_starter();
  if (!this_project) {
    if (!song) {
      fprintf(stderr, "ctui-daw: out of memory\n");
    }

    return 1;
  }

  /* a project's folder is where ctrl+S saves; a .utrk's song is named
   * by the file */
  char dir[4096];
  const int project = song && daw_project_is(song, dir, sizeof dir);
  const char *name = project ? dir : song;
  const char *slash = name ? strrchr(name, '/') : NULL;

  return daw_screen_run(this_project,
                        name ? (slash ? slash + 1 : name) : "new project",
                        project ? dir : NULL, driver, quantum, !song, window,
                        daw_cli_load_warnings());
}
