#ifndef DAW_CPU_H
#define DAW_CPU_H

/* The machine's cores (ctui-wm's notes/daw-threads.md p2): the threads
 * a render's pool takes by default -- a physical core each, not their
 * SMT siblings (a worker the desktop takes the CPU from mid-task holds
 * the whole block up: 16 threads on 8 cores, a 10 ms block). */

/* the online CPUs that are the first of their core's siblings (sysfs's
 * topology); the online CPUs when that can't be read; at least 1 */
unsigned daw_cpu_cores(void);

/* the threads a pool gets for a setting (config.json's "threads", a
 * --threads): 0 the cores, else itself (1: one, no pool) */
unsigned daw_cpu_threads(int setting);
/* the most daw_cpu_threads gives: twice the physical cores (a typo's 99999
 * would be that many threads, or realtime workers asked of rtkit) */
unsigned daw_cpu_threads_max(void);
/* config.json's "threads" as a setting: past an int, the most */
int daw_cpu_setting(double value);

#endif
