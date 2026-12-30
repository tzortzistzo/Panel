/* fans.h - the "Fans" tab: a Fan Control replacement.
 * Motherboard fans and temperatures from the Nuvoton Super I/O hardware monitor through PawnIO + its signed
 * LpcIO module (resource 9), the Radeon's fan and temperatures through AMD ADLX (tunegpu.c) and ADL's PMLog,
 * NVMe temperatures through IOCTL_STORAGE_QUERY_PROPERTY.
 * Control (phase 2) is limited to two confirmed outputs: the board's Chassis Fan (NCT6701D channel 0 on the
 * ROG STRIX B850-I) and the Radeon's fans (ADLX manual fan tuning). Every other header stays on BIOS control. */
#pragma once
#include <windows.h>
#include "link.h"                 /* Curve: the same curve type (and editor) as the Titan tab */

#define FAN_MAXCH  7
#define FAN_MAXSEN 12

enum { SIO_WAIT, SIO_OK, SIO_NO_PAWNIO, SIO_NO_ACCESS, SIO_NO_MODULE, SIO_BUSY, SIO_NOT_FOUND, SIO_UNKNOWN, SIO_DENIED, SIO_BADVENDOR };

typedef struct {
    int shown;                    /* a header the board has */
    wchar_t name[32];
    int rpm;                      /* -1 unknown */
    int pwm;                      /* 0..255, -1 unknown */
    int mode;                     /* bits 7:4 of the mode register, -1 unknown */
} FanCh;

typedef struct { wchar_t name[40]; float t; } FanSen;   /* t NAN when unknown */

/* ADLX read-only (tunegpu.c), shares ADLX with the Tune Checker */
enum { GF_EDGE = 1, GF_HOT = 2, GF_MEM = 4, GF_RPM = 8 };
typedef struct {
    int ok, has;
    wchar_t name[64];
    double edge, hot, mem;
    int rpm, rpmMin, rpmMax;
    int mft;                      /* manual fan tuning supported */
    int spdMin, spdMax, spdStep, tMin, tMax, nst, stSpd[8], stTmp[8];
    int rpmAdlx, rpmAdl;                           /* both sources of the fan's speed, -1 none (2.9.162) */
    int zeroSup, zeroOn, tgtSup, tgt, tgtMin, tgtMax, minSup, minSpd;
} GpuFanInfo;
int gpuFanRead(GpuFanInfo *g, int full);
int gpuFanReadTry(GpuFanInfo *g, int full);   /* -1: busy, nothing read (the Fans loop keeps its last reading) */

/* Game Overlay (tunegpu.c, read-only) */
enum { GO_TEMP = 1, GO_HOT = 2, GO_USE = 4, GO_CLK = 8, GO_VRAM = 16, GO_PWR = 32, GO_VOLT = 64 };
typedef struct { int ok, has; double temp, hot, usage, power; int clk, vram, mv; } GpuOsd;
int gpuOsdRead(GpuOsd *o);

/* ADLX fan curve write (tunegpu.c) */
typedef struct { int ok, n, spd[8], tmp[8], zeroSup, zeroOn, spdMin, spdMax; } GpuFanSave;
int gpuFanSave(GpuFanSave *s);                 /* read the driver's curve points and zero-RPM state (Get only) */
int gpuFanApply(const GpuFanSave *s, int pct); /* every point at pct (temperatures kept), zero RPM off */
int gpuFanRestore(const GpuFanSave *s);
int gpuFanSaveTry(GpuFanSave *s);              /* the same, but -1 instead of waiting when ADLX is busy */
int gpuFanApplyTry(const GpuFanSave *s, int pct);        /* points and zero-RPM state back as saved */

/* ---- control (phase 2) */
#define FAN_NT 3                  /* controllable outputs */
enum { FT_CHASSIS, FT_GPU, FT_CPU };   /* FT_CPU: the board's CPU_FAN header, when fans (not the AIO's tach lead) are on it */
#define FAN_MAXSSD 4
enum { FSRC_CPU, FSRC_GEDGE, FSRC_GHOT, FSRC_GMEM, FSRC_COOL, FSRC_MB, FSRC_SSD0, FSRC_N = FSRC_SSD0 + FAN_MAXSSD };
enum { FMIX_ONE, FMIX_MAX, FMIX_AVG };
typedef struct {
    wchar_t name[24];
    int src;                      /* FSRC_* when mix == FMIX_ONE */
    int mix;                      /* FMIX_*: one sensor, the highest or the average of the sensors in mask */
    unsigned mask;                /* 1 << FSRC_* */
    Curve cv;                     /* deg C -> %, flat below the first point, 100% above the last */
    int hyst, resp;               /* deg C, seconds */
    int maxSpd;                   /* % */
    int tMin, tMax;               /* editor range */
} FanCurve;
typedef struct {
    unsigned version, size;
    int master;                   /* "Panel controls fans" */
    int delay;                    /* seconds before taking control when started with --tray (and after resume) */
    int en[FAN_NT];
    FanCurve c[FAN_NT];           /* c[FT_CHASSIS] "Top Intake", c[FT_GPU] "GPU Fans", c[FT_CPU] "Radiator Fans" */
    int cpuSync;                  /* FT_CPU follows the AIO tab's fan curve (on the coolant), as the AIO's own fans did */
} FanCfg;
#define FANCFG_VERSION 2
typedef struct {                  /* version 1 (before 2.9.47), read once to carry the settings over */
    unsigned version, size;
    int master, delay, en[2];
    FanCurve c[2];
} FanCfgV1;
enum { FCTL_OFF, FCTL_WAIT, FCTL_ON, FCTL_SAFE, FCTL_BLOCKED, FCTL_NA, FCTL_ERR };

void fanDefaults(FanCfg *c);
void fanDefaultCpu(FanCurve *f);
void fanDefaultAir(FanCurve *f);                  /* CPU fans on an air cooler: on the CPU's temperature */
/* what each board header follows (2.9.156) */
enum { HR_BIOS, HR_CASE, HR_CPU, HR_FULL, HR_N };
void fanSetRoles(const unsigned char *r);         /* FAN_MAXCH values HR_*; NULL: the board's defaults */
void fanSetCfg(const FanCfg *c);
void fanSetExternal(float cpu, float coolant);    /* CPU Tctl/Tdie and the Titan's coolant, from the UI thread */
const wchar_t *fanLoopStep(void);                 /* the step the fan worker is in now (for the stall log) */
int fanWatchdogTrips(void);                        /* times the board fans went back to the BIOS (worker stalled 10 s) */
void fanSimulate(float gpu, float coolant);       /* the curves see the GPU / coolant at least at these (NAN: off); never lower than real */
void fanRestoreGpu(void);                          /* crash: the GPU fan back to the driver (may wait on the ADLX lock) */
void fanRestoreBoard(void);                        /* crash: the board fans only, never waiting on a lock or a GPU driver call */
void fanRestoreAll(int halt);                     /* back to BIOS / driver now (exit, sleep, crash); halt: stay off until fanResumed */
void fanNudgeGpu(void);                           /* write the GPU curve again on the next tick (after a 9070XT tab write) */
void fanResumed(void);                            /* after resume: take control again after the delay */
void fanSetCpuFans(int on);                       /* the UI's verdict: real fans on CPU_FAN (the AIO hub has none of its own) */
void fanSetAioCurve(const Curve *cv, int onCoolant); /* the AIO tab's fan curve, for cpuSync */
void fanSetManual(int t, int pct);                /* testing override, not saved: pct -1 = back to the curve; also back to
                                                     the curve by itself when the curve's sensor goes above 80 C */

typedef struct {
    int ok;                       /* a reading has arrived */
    ULONGLONG at;                 /* GetTickCount64 of this reading: the loop is alive */
    int sio;                      /* SIO_* */
    wchar_t board[64], chip[32];
    int chipId, rev, slot, base, baseRaw;
    int nch;
    FanCh ch[FAN_MAXCH];
    int nsen;
    FanSen sen[FAN_MAXSEN];
    int gpuOk;
    wchar_t gpuName[64];
    float gEdge, gHot, gMem;      /* NAN when unknown */
    int gRpm, gPct;               /* -1 unknown */
    int fanControlRunning;        /* Fan Control (Rem0o) is open: it may be setting the fans */
    /* sources for the curves (FSRC_*): NAN when unknown or older than 3 s (failsafe treats that as lost).
     * srcHold / srcShow: last valid value, kept on the Sensors list for 30 s so a one-second miss doesn't flicker. */
    float src[FSRC_N], srcHold[FSRC_N];
    int srcShow[FSRC_N];          /* 1 = keep the row (has been valid; last valid no older than 30 s) */
    wchar_t srcName[FSRC_N][40], srcSub[FSRC_N][48];
    int nssd;
    int senShow[FAN_MAXSEN];      /* motherboard Super I/O sensors, same 30 s hold */
    /* control */
    int ctl[FAN_NT];              /* FCTL_* */
    int outPct[FAN_NT];           /* what Panel asks for */
    int gpuGlitch;                /* count of failed GPU fan readings bridged with the last good one */
    int curvePct[FAN_NT];          /* what the curve alone asks for (with a manual value set) */
    int manual[FAN_NT];           /* manual override in %, -1 = following the curve */
    float inT[FAN_NT];            /* the (hysteresis-held) temperature the curve was read at */
    int waitS;                    /* seconds left of the start delay */
    int canCtl[FAN_NT];           /* the output exists and is confirmed */
    int canRole, role[FAN_MAXCH]; /* 2.9.156: the board's headers can be driven; what each one follows (HR_*) */
    int gMin, gMax;               /* driver fan speed limits (%) */
    wchar_t warn[96];             /* other fan software running (Armoury Crate, GCC, iCUE) */
    /* Tune Checker "Fans" row: 0 BIOS / driver, 1 controlled by Panel, 2 something differs */
    int chkSt;
    wchar_t chk[120];
    /* 2.9.130: the NVMe health log (read every minute): its own heat counters since the drive was made */
    int ssdHealth[4];             /* 1 = the counters below were read */
    unsigned ssdTmt1Cnt[4], ssdTmt2Cnt[4], ssdTmt1S[4], ssdTmt2S[4], ssdWarnMin[4], ssdCritMin[4];
    int ssdCritWarn[4];           /* the critical warning byte */
    int ssdSpare[4], ssdSpareMin[4], ssdUsed[4]; ULONGLONG ssdMedia[4];   /* 2.9.154 */
    int gUse, gPow, gClk, gLanes, gThrT;   /* 2.9.154, from the driver's sensor list; -1 unknown (gThrT: held back by temperature) */
    /* 2.9.130: a sensor whose reading has not moved for too long (stuck): the curves treat it as lost */
    int srcStuck[FSRC_N];
    /* 1.1.17: a hot NVMe drive while the CPU is cool: the front fans run a little above their curve, for a while */
    int nvmeBoost;                /* % added to the front fans now (0 = off) */
    int nvmeSrc;                  /* FSRC_SSD0 + i: the drive that asked for it */
} FanView;

void fanStart(HWND notify, UINT msg, int startDelayed);   /* reads (and controls) every second on its own thread, posts msg */
void fanUpdate(void);                      /* on the UI thread when msg arrives */
const FanView *fanView(void);
void fanDiag(wchar_t *out, int cap);       /* chip id, register reads, PWM raw values, modes, control state */
const wchar_t *fanModeName(int mode);