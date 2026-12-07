/* osd.h - the "Game Overlay" tab: Panel's values in RivaTuner Statistics Server's on-screen display, in place of
 * MSI Afterburner. Panel only writes text into RTSS's shared memory (one OSD slot, owner "Panel"); RTSS draws it
 * in the game, measures the framerate and frametime, and draws the frametime graph. Nothing is injected by Panel. */
#pragma once
#include <windows.h>

enum { OI_GTEMP, OI_GHOT, OI_GUSE, OI_GCLK, OI_GPWR, OI_GVOLT, OI_VRAM, OI_CPU, OI_FPS, OI_FT, OI_GRAPH, OI_N };
#define OI_ALL ((1u << OI_N) - 1)

typedef struct { int on; unsigned mask; } OsdCfg;

enum { RT_OFF, RT_OK, RT_NONE, RT_OLD, RT_FULL };

/* other software that does the same jobs as Panel (what it overlaps with: CF_* bits) */
enum { CF_GPU = 1, CF_OSD = 2, CF_FANS = 4, CF_AIO = 8 };
#define OSD_MAXCF 12
typedef struct { wchar_t name[40]; int what; int sure; } OsdConflict;   /* sure: seen writing to RTSS right now */
typedef struct {
    int ok;
    int rtss;                     /* RT_*: RT_NONE = RTSS is not running */
    unsigned ver;                 /* RTSS shared memory version (major << 16 | minor) */
    int slot;
    int afterburner;              /* MSIAfterburner.exe is running (its OSD would show as well) */
    int gpuOk, gHas;
    double gTemp, gHot, gUse, gPwr;
    int gClk, gVram, gMv;
    float cpu;                    /* NAN when unknown */
    int writes;
    int rtssProc;                 /* RTSS.exe is running (RT_NONE with it: still starting) */
    int apps3d;                   /* 3D applications RTSS is hooked into now */
    float ftMs;                   /* the game's frametime as RTSS reports it (0 = none) */
    float graphMax;               /* the frametime graph's top, ms */
    int ncf;
    OsdConflict cf[OSD_MAXCF];
} OsdView;
int osdStartRtss(void);           /* starts RTSS from its usual install folders; 1 = launched */

void osdStart(HWND notify, UINT msg);
void osdSetCfg(const OsdCfg *c);
void osdSetCpu(float t);          /* CPU temperature from the Fans tab's reading (UI thread) */
void osdUpdate(void);
const OsdView *osdView(void);
void osdStop(void);
int osdGame(void);                /* RTSS reports a 3D application running (any thread) */
int osdQuiet(void);               /* RTSS is running and no 3D application is: safe for background work (any thread) */               /* frees Panel's RTSS slot */
