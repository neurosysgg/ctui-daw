#ifndef DAW_CLI_INTERNAL_H
#define DAW_CLI_INTERNAL_H

#include <stdint.h>

#include "engine/model.h"

/* the command line's files' shared state (CLAUDE.md "Files"): main.c
 * the usage and the dispatch, cli_project.c the project's commands and
 * the loading, cli_render.c render and export, cli_play.c the live ones
 * (play, the screen, latency), cli_plugins.c plugins, cli_sysex.c the
 * librarian */

/* main.c */
void daw_cli_usage(void);

/* cli_render.c: --threads' value into *out; 0 (said on stderr) if it isn't
 * one, past the most it's the most */
int daw_cli_threads(const char *text, int *out);
/* OPT's value TEXT as a number from LO to HI, the whole text; 0 (said on
 * stderr) if it isn't one. _count: a whole one */
int daw_cli_number(const char *opt, const char *text, double lo, double hi,
                   double *out);
int daw_cli_count(const char *opt, const char *text, uint32_t lo, uint32_t hi,
                  uint32_t *out);

/* cli_project.c */
extern unsigned daw_cli_import_flags;
extern const char *daw_cli_import_map;
DAW_PROJECT *daw_cli_load_head(const char *path, uint64_t head);
/* what the last load warned about */
const char *daw_cli_load_warnings(void);
DAW_PROJECT *daw_cli_load(const char *path);
/* the same, its clips' renders made (engine/tonal.h): what's played or
 * rendered */
DAW_PROJECT *daw_cli_load_played(const char *path);
int daw_cli_cmd_save(const char *song, const char *dir);
int daw_cli_cmd_tree(const char *path);
int daw_cli_cmd_pack(const char *folder, const char *out);
int daw_cli_cmd_unpack(const char *pkg, const char *folder);
int daw_cli_cmd_take(int argc, char **argv);
int daw_cli_cmd_library(int argc, char **argv);
int daw_cli_cmd_map(const char *path);
/* `info SONG [KEY=VALUE...]`; KEY=VALUE's DAW_INFO field (-1 none) */
int daw_cli_cmd_info(int argc, char **argv);
int daw_cli_info_pair(const char *arg, const char **value);

/* cli_render.c */
int daw_cli_cmd_render(int argc, char **argv);
int daw_cli_cmd_export(int argc, char **argv);
/* the bar a tick is in, from 1, and a bar's first tick (play's too) */
int64_t daw_cli_bar_of(const DAW_PROJECT *project, int64_t tick);
int64_t daw_cli_bar_tick(const DAW_PROJECT *project, int64_t bar);
/* --range / --loop's A-B: bar A's start to bar B's end, B included; 0
 * (out untouched) when A is under 1 or B before A */
int daw_cli_bar_range(const DAW_PROJECT *project, int a, int b, int64_t out[2]);

/* cli_play.c */
int daw_cli_cmd_play(int argc, char **argv);
int daw_cli_cmd_latency(int argc, char **argv);

/* cli_screen.c */
int daw_cli_cmd_screen(int argc, char **argv);

/* cli_plugins.c */
int daw_cli_cmd_plugins(int argc, char **argv);

/* cli_sysex.c: sysex ports / send FILE PORT / receive FILE PORT (m5b) */
int daw_cli_cmd_sysex(int argc, char **argv);

#ifdef _WIN32
/* the windowed program without a stderr (cli_gui_win.c): kept from begin,
 * shown in a box at end when status isn't 0. Nothing in a console's */
void daw_cli_gui_begin(void);
void daw_cli_gui_end(int status);
#endif

#endif
