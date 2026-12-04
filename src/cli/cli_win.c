/* The command line on Windows until it has audio (w3): what cli_play.c
 * gives elsewhere (play, a terminal's player; latency, an input's clicks)
 * says it isn't there yet. Built in cli_play.c's place. */
#include "cli_internal.h"

#include <stdio.h>

static int not_yet(const char *what) {
  fprintf(stderr, "ctui-daw: %s isn't on Windows yet\n", what);
  return 1;
}

int daw_cli_cmd_play(int argc, char **argv) {
  (void)argc;
  (void)argv;
  return not_yet("play");
}

int daw_cli_cmd_latency(int argc, char **argv) {
  (void)argc;
  (void)argv;
  return not_yet("latency");
}
