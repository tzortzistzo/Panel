/* hw.h: the rest of what Flux reads from the Mac without any rights */
#pragma once
#include <stdint.h>
#include "smc.h"
typedef struct {
    int pid, resp;                  /* resp: the app a helper process belongs to */
    char name[64];
    uint64_t cpu_ns, energy_nj, mem;
} ProcS;
int hw_procs(ProcS *out, int max);  /* this user's processes */
typedef struct { int ok; int crit, temp, spare, spareMin, used; double readTB, writtenTB; uint64_t media, hours, unsafe; } SsdS;
void hw_ssd(SsdS *s);
int hw_cores(double *busy, int max);/* per core, 0..1 since the last call; how many */
int hw_mem(double *used, double *app, double *wired, double *compressed, double *cached, double *total);   /* GB */
/* one line to the fan helper; 1 with its answer in out */
int hw_fand(const char *cmd, char *out, int cap);
