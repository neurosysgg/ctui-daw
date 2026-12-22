#ifndef DAW_CLI_TTY_H
#define DAW_CLI_TTY_H

/* The terminal under `play` (cli_play.c), as each system has it:
 * cli_tty.c POSIX's, cli_tty_win.c Windows' console. */

/* stdin a key at a time, unechoed: 1, or 0 when it's no terminal (then no
 * keys). stderr takes the status line's escapes from here on */
int daw_cli_tty_raw(void);
void daw_cli_tty_restore(void);
/* a key, waited for ms at most; 0 none (without raw: only the wait) */
char daw_cli_tty_key(int ms);
/* whether stderr is a terminal: a line rewritten in place */
int daw_cli_tty_err(void);

/* the processor time this process has used, seconds */
double daw_cli_cpu_s(void);

#endif
