/* faults.h (2.9.154): Flux's fault watch. Small faults that nothing in Windows says out loud: a GPU on fewer PCIe lanes,
 * memory back at its standard speed, a fan that turns but slower than it used to, a drive counting media errors, a cable
 * linking at 100 Mbit. Slow readings come from their own thread every minute; everything else from what Flux reads anyway.
 * Read-only: it never changes a setting. The full check (faultCheckStart) is the only part that makes load, on request. */
#pragma once
#include <windows.h>

enum { FS_NONE, FS_OK, FS_WARN, FS_BAD };
enum { FR_GPU, FR_CPU, FR_MEM, FR_DRIVE, FR_FANS, FR_SYS, FR_N };
typedef struct { int st; wchar_t text[200]; } FaultRow;

/* what the window's thread knows already, once a second */
typedef struct { wchar_t name[40]; int rpm, pct, pump; } FaultFan;              /* rpm / pct -1: unknown */
typedef struct { wchar_t name[48]; int ok, crit, spare, spareMin, used; ULONGLONG media; } FaultSsd;
typedef struct {
    float cpu;                                     /* deg C, NAN unknown */
    int gpuOk, gUse, gPow, gClk, gLanes, gThrT;    /* -1 unknown; gThrT: the driver says the GPU is slowing down from heat */
    float gHot, gMem;
    int nfan; FaultFan fan[16];
    int nssd; FaultSsd ssd[4];
    int hub;                                       /* 1 the AIO hub answers, 0 it doesn't (and should), -1 no hub / another program has it */
} FaultFeed;

/* sev: 0 noted in the log, 1 a warning (one soft sound), 2 a fault (the alarm) */
typedef void (*FaultFn)(int sev, const wchar_t *title, const wchar_t *msg, const wchar_t *why);

void faultStart(HWND notify, UINT msg, FaultFn raise);
void faultMonitorsGone(int n);                     /* 1.1.22: monitors missing now: no refresh-rate warning meanwhile */
void faultMsg(WPARAM wp, LPARAM lp);               /* on the UI thread when msg arrives */
void faultTick(const FaultFeed *f);                /* on the UI thread, once a second */
const FaultRow *faultRow(int i);
int  faultWorst(wchar_t *msg, int n);              /* FS_*; the worst row's text */
int  faultCanAccept(void);                         /* something is below what this PC used to have */
void faultAccept(void);                            /* "this is normal now": today's values become the reference */
void faultEvent(int row, int n);
void faultEventsClear(void);                      /* Logs > Clear (1.1.13): the Windows events counted since start, back to 0 */                   /* a Windows hardware event that belongs to a row (counted since start) */
void faultDiag(wchar_t *out, int cap);

int  faultCheckStart(void);                        /* the full check, about a minute; 0: one is running */
void faultCheckStop(void);
int  faultCheckBusy(wchar_t *step, int n);         /* 1 while running, with the step */
const wchar_t *faultCheckLast(int *st);            /* the last result ("" never) */

void faultSoundSay(const wchar_t *text);          /* the next faultSound also says this (a string literal) */
void faultSoundDrive(void);                       /* the next faultSound also says it is a drive */
void faultSound(int sev, int force);               /* 1 soft, 2 alarm; silent when switched off unless forced */
void faultSoundSet(int on);
int  faultSoundOn(void);
