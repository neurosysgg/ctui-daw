#ifndef DAW_LIVEHINT_H
#define DAW_LIVEHINT_H

/* The live pool's count a project was left on (ctui-wm's
 * notes/daw-threads.md p3, the user's call), read when it's opened so it
 * starts there: $XDG_CACHE_HOME/ctui-daw/live/<its path's hash>.json
 * (~/.cache without it), {"project": its real path, "quantum": frames a
 * cycle, "threads": n} -- a cycle's load, so the count, is the quantum's.
 * Only a hint: missing, unreadable, another project's or quantum's, or
 * out of 1 .. most, it isn't taken, and the engine works the count out as
 * it plays (engine/adapt.h). */

/* the count project was left on at quantum, 0: none to take */
unsigned daw_live_hint(const char *project, unsigned quantum, unsigned most);
/* threads as project's at quantum (written whole, then renamed) */
void daw_live_hint_save(const char *project, unsigned quantum,
                        unsigned threads);

#endif
