/* tune.h - Tune Check (the "Tune Checker" tab): what it reads, and the tab's data */
#pragma once
#include <windows.h>

#define MAXCORES 16

enum { CPU_OK, CPU_NO_PAWNIO, CPU_NO_ACCESS, CPU_UNSUPPORTED, CPU_SMU_FAIL };

typedef struct {
    int state;                    /* CPU_* */
    wchar_t name[64];
    int ncores;
    int co[MAXCORES];             /* Curve Optimizer count per core (negative = undervolt) */
} CpuState;

typedef struct {
    int ok;
    int mts, rated, dimms;        /* configured and JEDEC speed (MT/s), populated slots */
} MemState;

enum { GPU_VOLT = 1, GPU_CLK = 2, GPU_POWER = 4, GPU_VRAM = 8 };

typedef struct {
    int ok, has, noDefaults;
    wchar_t name[64];
    int volt, voltDef;            /* mV: on RX 9000 an offset from the base voltage */
    int maxClk, maxClkDef;        /* MHz */
    int power, powerDef;          /* % */
    int vram, vramDef;            /* MHz */
    int fromAdl;                  /* GPU_VOLT / GPU_POWER: ADLX was stale, the value is the driver's (ADL) */
} GpuState;

/* adlod8.c: the Radeon's Overdrive8 table through ADL (atiadlxx.dll, the API MSI Afterburner uses), read fresh on every call.
 * Called under tunegpu.c's lock. */
#define OD8_N 77
enum { OD8_GFXCLK_FMAX = 0, OD8_GFXCLK_FMIN = 1, OD8_UCLK_FMAX = 8, OD8_POWER_PERCENTAGE = 9, OD8_UCLK_FMIN = 34,
       OD8_OPTIMZED_POWER_MODE = 36, OD8_OD_VOLTAGE = 37, OD8_TDC_PERCENTAGE = 47 };
typedef struct {
    int ok, caps, n;               /* n: entries the driver returned */
    int cur[OD8_N], min[OD8_N], max[OD8_N], def[OD8_N];
} AdlOd8;
int adlOd8Read(int devId, AdlOd8 *o);
int adlFanRpm(int devId);
const wchar_t *adlOd8Why(void);         /* why ADL is not in use (empty when it is) */
/* writes the ids marked in req[] with val[] (reset: back to the driver default), the way AMD's Overdrive8 sample does:
 * manual power mode first, paired ids requested together, range checks, then IsAutoDefault = 0. 1 = the driver took it. */
int adlOd8Write(int devId, const int *val, const unsigned char *req, int reset, wchar_t *err, int errCap);
void gpuRefresh(void);            /* drop the ADLX session, so the next read starts fresh (Check now) */
void gpuTuneDiag(wchar_t *out, int cap); /* ADLX vs ADL values, ranges, session reopens; for Copy diagnostics */

int cpuRead(CpuState *c);
void memRead(MemState *m);
int gpuRead(GpuState *g);


/* ---- tunecheck.c: background reading, saved setup, evaluation (read-only) */
enum { TS_OK, TS_BAD, TS_INFO, TS_NA, TS_WAIT, TS_STOCK };
typedef struct { int st; wchar_t label[40], sub[120], val[40]; } TcRow;
typedef struct {
    int ok;                       /* a reading has arrived */
    CpuState cpu;
    MemState mem;
    GpuState gpu;
    SYSTEMTIME at, savedWhen;
    TcRow co, memRow, volt, clk, power, vram;
    int coBad[MAXCORES];
    int bad, tracked;             /* rows that differ, a setup is saved */
} TcView;

void tcStart(HWND notify, UINT msg);          /* reads every 5 s on its own thread, posts msg */
void tcUpdate(void);                          /* on the UI thread when msg arrives: take the new reading */
const TcView *tcView(void);
void tcRecheck(void);
void tcSaveBaseline(void);
void tcGpuApplied(unsigned flags, int volt, int maxClk, int power, int vram);   /* GPU_* flags: Flux applied these */

/* ---- 9070XT tab (gputune.c / tunegpu.c): voltage offset, power limit, core clocks, VRAM clock, TDC; profiles */
enum { GK_VOLT, GK_POWER, GK_FMAX, GK_FMIN, GK_VRAM, GK_TDC, GK_N };
typedef struct {
    int ok;                        /* a discrete Radeon with manual tuning */
    int viaAdl;                    /* 1: read through ADL Overdrive8 (all keys); 0: ADLX fallback (voltage and power only) */
    int has[GK_N], hasDef[GK_N];
    int val[GK_N], min[GK_N], max[GK_N], def[GK_N];
    int caps, powerMode;           /* ADL: Overdrive8 capability bits, the optimized power mode (3 = manual) */
    wchar_t name[64];
} GpuTune;
int gpuTuneRead(GpuTune *t);
/* writes the keys in mask (only ones the card has, after range checks); reset: back to the card's defaults. 1 = all took */
int gpuTuneApply(const int *val, unsigned mask, int reset);

enum { GT_IDLE, GT_WAIT, GT_APPLIED, GT_REAPPLIED, GT_BLOCKED, GT_CRASH, GT_PAUSED, GT_ERROR, GT_NA, GT_REJECTED };
#define GT_SLOTS 5
typedef struct { unsigned mask; int val[GK_N]; } GtValues;   /* mask: the keys these values set */
typedef struct {
    unsigned version, size;
    GtValues cur;                  /* the profile being edited / kept: Apply writes only the keys in its mask */
    int atStartup;                 /* apply at startup (after the start delay with --tray) and after resume */
    int slot;                      /* the selected slot, 0..GT_SLOTS-1 */
    GtValues slots[GT_SLOTS];      /* saved profiles 1..5 (mask 0 = empty) */
} GtProfile;
#define GTPROF_VERSION 3
typedef struct {
    int ok;
    GpuTune cur;                   /* what the card has now */
    GtProfile prof;
    int state;                     /* GT_* */
    int reapplies;                 /* in the last minute */
    int waitS;
    int afterburner;               /* MSIAfterburner.exe is running */
    int matches;                   /* current == profile */
    int armed;                     /* enforcing applied */
    GtValues applied;              /* what Panel wrote last (the profile as it was at Apply) */
    int lastExternal;              /* the last re-apply followed an outside change */
    int rejKey, rejWant, rejHave;  /* GT_REJECTED: the key the card did not take, what Panel wrote, what the card kept */
    int resets;                    /* 1.1.22: driver resets seen and answered with a re-apply (counts up; main logs each) */
    int resetWaitS;                /* 1.1.22: seconds left before the re-apply after a driver reset (0: none pending) */
    int crashStarts;               /* 1.1.22: starts in a row that found the last session ended in a crash */
} GtView;
void gtStart(HWND notify, UINT msg, int startDelayed, int delayS);
void gtUpdate(void);
const GtView *gtView(void);
void gtSetProfile(const GtProfile *p);         /* saves it too */
void gtApplyNow(void);                         /* the Apply button: also clears a crash prompt */
void gtResetStock(void);                       /* every key back to the card's defaults; enforcement off */
void gtResumed(void);
void gtMarkCrash(void);
int gpuFmaxFloor(void);                            /* the lowest Max core clock offset that stays when Panel writes it, else 0x7FFFFFFF */                           /* a crash: no auto-apply at the next start (as after an apply that crashed) */
void gtSetVisible(int on);                     /* the GPU tab is on screen: refresh ADLX more often */
void gtStop(void);                             /* clean exit: clear the "applying" marker */
