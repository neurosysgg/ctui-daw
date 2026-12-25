#define _GNU_SOURCE

#include "cli_internal.h"
#include "version.h"

#include <stdio.h>
#include <string.h>

#include "engine/effects/irgen.h"
#include "import/dawproject/dawproject.h"
#include "import/flp/flp.h"
#include "import/impulses.h"
#include "import/project.h"
#include "import/smf/smf.h"
#include "io/driver.h"
#include "io/plugins/plugins.h"

/* ctui-daw's command line: the screen (d2b), or a song rendered, shown
 * as a tree, played from the terminal. */

static void usage_to(FILE *file) {
  fputs(
      "usage: ctui-daw [SONG] [--driver " DAW_DRIVER_NAMES "] [--quantum N]\n"
      "                [-w | --window | --ctui-host | --terminal]\n"
      "       ctui-daw --version | -V\n"
      "       ctui-daw --help | -h\n"
      "       ctui-daw render SONG OUT.wav [--tail-ms N] [--float]\n"
      "                       [--threads N]\n"
      "       ctui-daw export SONG OUT.wav|OUT.flac [--range BAR-BAR]\n"
      "                       [--bits 16|24|32] [--rate HZ] [--no-dither]\n"
      "                       [--peak DBFS | --lufs LUFS] [--stems]\n"
      "                       [--tail-ms N] [--threads N] [--tag KEY=VALUE]\n"
      "       ctui-daw export SONG OUT.mid [--range BAR-BAR]  (its MIDI)\n"
      "       ctui-daw tree SONG\n"
      "       ctui-daw info SONG [KEY=VALUE...]  (the song's title, artist,\n"
      "                       album, genre, year, track, comment, copyright,\n"
      "                       url; set in a project's folder)\n"
      "       ctui-daw save SONG FOLDER\n"
      "       ctui-daw import FILE.dawproject|FILE.flp|FL.zip|FILE.mid FOLDER\n"
      "       ctui-daw pack FOLDER [OUT.tar.gz]  (the project packed:\n"
      "                       FOLDER.tar.gz beside it unless named)\n"
      "       ctui-daw unpack PACKAGE.tar.gz FOLDER\n"
      "       ctui-daw library scan|list [--kind KIND] [ROOT]\n"
      "                       (what recurs through the projects, ranked; KIND\n"
      "                       tracks, racks, devices, runs)\n"
      "       ctui-daw library save N NAME [--kind KIND] [ROOT]  (`list`'s\n"
      "                       N-th as a preset: what varies on macros)\n"
      "       ctui-daw take FOLDER FROM TRACK...  (another project's\n"
      "                       tracks -- by name or index, a group with its\n"
      "                       tracks -- brought whole into FOLDER's,\n"
      "                       saved)\n"
      "       ctui-daw import [--keep-plugins] [--live] FILE.flp|FL.zip\n"
      "                       FOLDER  (--keep-plugins: its Kilohearts and\n"
      "                       iZotope VST3s as themselves, where ours\n"
      "                       stand in: under wine with $CTUI_DAW_WINE;\n"
      "                       --live: its consolidated parts played from\n"
      "                       their MIDI, the renders muted)\n"
      "       ctui-daw import --map MAP.json FILE.flp|FL.zip FOLDER  (what\n"
      "                       FL's mixer and channels became, for\n"
      "                       tools/flp_verify.py)\n"
      "       ctui-daw map FILE.sfz|FOLDER\n"
      "       ctui-daw plugins [--rescan]  (the VST3 plugins there are)\n"
      "       ctui-daw plugins --editor NAME|CID [SECONDS]  (its own\n"
      "                       editor, until its window's closed)\n"
      "       ctui-daw plugins --try NAME|CID  (one played offline: a note\n"
      "                       or a test signal, its times and levels)\n"
      "       ctui-daw play SONG [--driver " DAW_DRIVER_NAMES
      "] [--quantum N]\n"
      "                     [--loop BAR-BAR] [--metronome] [--seconds S]\n"
      "                     [--threads N] [--ahead MS] [--stats]\n"
      "       ctui-daw impulses  (the factory impulse responses, where\n"
      "                       missing: ~/Documents/ctui-daw/Impulses)\n"
      "       ctui-daw sysex ports | send FILE.syx PORT [--gap MS] |\n"
      "                       receive FILE.syx PORT [--idle S]\n"
      "                       [--driver D]  (a synth's SysEx: sent a\n"
      "                       message at a time, a dump saved)\n"
      "       ctui-daw latency [--input SOURCE[:CHANNEL]] [--driver D]\n"
      "                       [--quantum N]  (clicks out, back in: the\n"
      "                       round trip vs the reported latency)\n"
      "SONG: a project's folder (or its project.json), a packed one\n"
      "      (.tar.gz, .tgz), a .dawproject, an FL Studio project (.flp, or\n"
      "      FL's zipped package), a MIDI file (.mid) or a .utrk\n",
      file);
}

void daw_cli_usage(void) { usage_to(stderr); }

static int run(int argc, char **argv) {
  if (argc >= 2 &&
      (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0 ||
       strcmp(argv[1], "help") == 0)) {
    usage_to(stdout);
    return 0;
  }

  if (argc >= 3 && strcmp(argv[1], "render") == 0) {
    return daw_cli_cmd_render(argc - 2, argv + 2);
  }

  if (argc >= 4 && strcmp(argv[1], "export") == 0) {
    return daw_cli_cmd_export(argc - 2, argv + 2);
  }

  if (argc == 2 && strcmp(argv[1], "impulses") == 0) {
    char dir[4096];
    char err[512];

    if (!daw_impulses_dir(dir, sizeof dir)) {
      fprintf(stderr, "ctui-daw: no home to put them in\n");
      return 1;
    }

    int count = daw_impulses_make(dir, err, sizeof err);
    if (count < 0) {
      fprintf(stderr, "ctui-daw: %s\n", err);
      return 1;
    }

    printf("%s: %d written, %zu in the factory set\n", dir, count,
           daw_irgen_count());
    return 0;
  }

  if (argc >= 3 && strcmp(argv[1], "sysex") == 0) {
    return daw_cli_cmd_sysex(argc - 2, argv + 2);
  }

  if (argc >= 2 && strcmp(argv[1], "latency") == 0) {
    return daw_cli_cmd_latency(argc - 2, argv + 2);
  }

  if (argc >= 3 && strcmp(argv[1], "play") == 0) {
    return daw_cli_cmd_play(argc - 2, argv + 2);
  }

  if (argc == 3 && strcmp(argv[1], "tree") == 0) {
    return daw_cli_cmd_tree(argv[2]);
  }

  if (argc >= 3 && strcmp(argv[1], "info") == 0) {
    return daw_cli_cmd_info(argc - 2, argv + 2);
  }

  if (argc == 3 && strcmp(argv[1], "map") == 0) {
    return daw_cli_cmd_map(argv[2]);
  }

  if ((argc == 3 || argc == 4) && strcmp(argv[1], "pack") == 0) {
    return daw_cli_cmd_pack(argv[2], argc == 4 ? argv[3] : NULL);
  }

  if (argc == 4 && strcmp(argv[1], "unpack") == 0) {
    return daw_cli_cmd_unpack(argv[2], argv[3]);
  }

  if (argc >= 5 && strcmp(argv[1], "take") == 0) {
    return daw_cli_cmd_take(argc - 2, argv + 2);
  }

  if (argc >= 3 && strcmp(argv[1], "library") == 0 &&
      (strcmp(argv[2], "scan") == 0 || strcmp(argv[2], "list") == 0 ||
       (strcmp(argv[2], "save") == 0 && argc >= 5))) {
    return daw_cli_cmd_library(argc - 2, argv + 2);
  }

  if (argc == 6 && strcmp(argv[1], "import") == 0 &&
      strcmp(argv[2], "--map") == 0 && daw_flp_is(argv[4])) {
    daw_cli_import_map = argv[3];
    return daw_cli_cmd_save(argv[4], argv[5]);
  }

  if (argc >= 5 && strcmp(argv[1], "import") == 0 &&
      (strcmp(argv[2], "--keep-plugins") == 0 ||
       strcmp(argv[2], "--live") == 0)) {
    unsigned flags = 0;
    int idx = 2;

    for (; idx < argc - 2; idx++) {
      if (strcmp(argv[idx], "--keep-plugins") == 0) {
        flags |= DAW_FLP_KEEP_PLUGINS;
      }

      else if (strcmp(argv[idx], "--live") == 0) {
        flags |= DAW_FLP_LIVE;
      }

      else {
        break;
      }
    }

    if (idx == argc - 2 && daw_flp_is(argv[idx])) {
      daw_cli_import_flags = flags;
      return daw_cli_cmd_save(argv[idx], argv[idx + 1]);
    }
  }

  if (argc == 4 && (strcmp(argv[1], "save") == 0 ||
                    (strcmp(argv[1], "import") == 0 &&
                     (daw_dawproject_is(argv[2]) || daw_flp_is(argv[2]) ||
                      daw_smf_is(argv[2]))))) {
    return daw_cli_cmd_save(argv[2], argv[3]);
  }

  if (argc >= 2 &&
      (strcmp(argv[1], "render") == 0 || strcmp(argv[1], "play") == 0 ||
       strcmp(argv[1], "tree") == 0 || strcmp(argv[1], "map") == 0 ||
       strcmp(argv[1], "save") == 0 || strcmp(argv[1], "import") == 0 ||
       strcmp(argv[1], "pack") == 0 || strcmp(argv[1], "unpack") == 0 ||
       strcmp(argv[1], "take") == 0 || strcmp(argv[1], "library") == 0 ||
       strcmp(argv[1], "export") == 0 || strcmp(argv[1], "impulses") == 0 ||
       strcmp(argv[1], "info") == 0 || strcmp(argv[1], "sysex") == 0)) {
    daw_cli_usage();
    return 2;
  }

  return daw_cli_cmd_screen(argc - 1, argv + 1);
}

static int command(int argc, char **argv) {
  if (argc == 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V"))) {
    printf("ctui-daw %s\n", DAW_VERSION);
    return 0;
  }

  if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h") ||
                    !strcmp(argv[1], "help"))) {
    usage_to(stdout);
    return 0;
  }

  if (argc >= 2 && strcmp(argv[1], "plugins") == 0) {
    return daw_cli_cmd_plugins(argc - 2, argv + 2);
  }

  /* the cache's plugins known before a project naming them loads (the
   * screen scans the rest behind) */
  daw_plugins_init();
  int rc = run(argc, argv);

  daw_plugins_fini();
  return rc;
}

int main(int argc, char **argv) {
#ifdef _WIN32
  daw_cli_gui_begin();
  const int r = command(argc, argv);

  daw_cli_gui_end(r);
  return r;
#else
  return command(argc, argv);
#endif
}
