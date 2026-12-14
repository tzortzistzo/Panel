/* link.h - Corsair iCUE LINK System Hub (VID 1B1C, PID 0C3F): lighting, fan and
 * pump control. Protocol from OpenLinkHub / OpenRGB / FanControl.CorsairLink. */
#pragma once
#include <windows.h>

#define LK_MAXDEV   24
#define LK_MAXCH    25           /* hub channels 1..24 */
#define LK_MAXPTS   8            /* curve points */
#define LK_MAXPROF  16
#define LK_FAN_MIN  20
#define LK_PUMP_MIN 50
#define LK_CRIT_LIQ 57           /* liquid at/above this: everything 100% ... */
#define LK_CRIT_CLR 52           /* ... until it is back below this */
#define LK_MAXLEDS  1000         /* LEDs driven in total */

/* values are stored in the settings: only ever append */
enum { FX_STATIC, FX_BREATHE, FX_SPINNER, FX_GRADIENT, FX_FADE,
       FX_RAINBOW, FX_WAVE, FX_TWINKLE, FX_TEMP, FX_OFF,
       FX_FIRE, FX_AURORA, FX_PULSE, FX_POLICE, FX_STROBE, FX_RADAR, FX_COUNT };
enum { SENS_LIQUID, SENS_CPU };
/* colour palettes for the spectrum-style effects; 0 = the effect's own default */
enum { PAL_DEFAULT, PAL_SPECTRUM, PAL_FIRE, PAL_AURORA, PAL_OCEAN, PAL_SUNSET, PAL_ICE, PAL_THERMAL, PAL_CUSTOM, PAL_COUNT };
enum { PUMP_CURVE, PUMP_QUIET, PUMP_BALANCED, PUMP_EXTREME };
extern const unsigned char LK_PUMP_FIXED[4];   /* percent for the fixed pump modes */

typedef struct {
    unsigned char fx, speed, bright, palette; /* speed 0..100 (50 = normal), bright 0..100, PAL_* */
    unsigned color, color2;                   /* 0xRRGGBB; color2 = second colour or background */
} Light;

typedef struct {
    unsigned char n;                          /* 2..LK_MAXPTS */
    unsigned char x[LK_MAXPTS], y[LK_MAXPTS]; /* deg C (ascending), percent */
} Curve;

typedef struct {
    wchar_t name[32];
    unsigned char sensor, pumpMode;           /* PUMP_* */
    Curve fan, pump;
} Profile;

typedef struct {
    unsigned version;                         /* 5 */
    Light all;                                /* used when sync is on */
    Light ch[LK_MAXCH];                       /* per hub channel */
    unsigned char sync, nprof, active, unused1;   /* was keepOnExit: the hub's watchdog makes it impossible */
    Profile prof[LK_MAXPROF];
    /* added in version 4 */
    Light fans;                               /* used for every fan when linkFans is on */
    unsigned char linkFans, pad2[3];
} Settings;

enum { LK_SEARCHING, LK_OK, LK_NOTFOUND, LK_ICUE, LK_ERROR };
enum { CPU_NONE, CPU_PAWNIO, CPU_LHM };

typedef struct {
    int channel, type, model, leds, hasSpeed, isPump;
    wchar_t name[40];
    int rpm, pct;
} LkDev;

typedef struct {
    int state;
    wchar_t fw[16], aioName[40];
    int ndev;
    LkDev dev[LK_MAXDEV];
    float liquid, cpu;                        /* NAN when unknown */
    int cpuSrc;
    int fanPct, pumpPct;                      /* what the curve asked for */
    float sensorUsed;                         /* the temperature the curve followed */
    int sensorFallback;                       /* CPU chosen but not available */
    int fanManual, fanCurvePct;               /* Fans tab override (-1 none) and what the curve alone asks for */
    float liquidRaw;                          /* the AIO's sensor as read (liquid = this minus the LED heat, see LedCal) */
    float ledHeat;                            /* the pump LEDs' heat on the sensor now, as calibrated (0: not calibrated / LEDs off) */
    int ledCorr;                              /* ... and whether it is taken off the liquid (the user's switch, off by default) */
} LkStatus;

/* LED heat calibration (2.9.92): the pump cap's LEDs warm the liquid sensor next to them. Measured once at idle per colour
 * channel (red, green, blue at full on the pump's LEDs), checked at 50% white for how it scales; then the reading is
 * corrected all the time from the colours Panel itself sends (averaged over ~2 minutes, as the sensor warms slowly). */
typedef struct {
    unsigned ver;                             /* 2 (2.9.98): white 50% and 100% measured, nothing assumed to add up */
    float k[3];                               /* deg C with every pump LED at 255 on that channel alone */
    float h50, h100;                          /* deg C with white at 50% and at 100% (measured) */
    float pumpPct;                            /* the pump speed it was measured at */
    float drift;                              /* how much the idle liquid moved during the test (deg C) */
    int valid;
} LedCal;
enum { CAL_IDLE, CAL_RUNNING, CAL_DONE, CAL_FAILED };
typedef struct {
    int state, step, nsteps, secs, stepSecs;  /* step 0..nsteps-1 while running */
    float raw, spread;                        /* the sensor now, and how much it moved over the last 90 s */
    wchar_t msg[120];                         /* the step / the result / why it stopped */
    int done;                                 /* steps finished so far, with their values: */
    float val[8];
    int estimated[8];                         /* that step's value worked out from its warming curve */
} LkCalStatus;
int  lkCalSaved(int *step, int *ageMin);       /* an unfinished test kept from before Panel last closed (0: none) */
void lkCalResume(void);                        /* carry on with it from its next step */
void lkCalDiscard(void);
void lkSetLedCal(const LedCal *c);
void lkGetLedCal(LedCal *c);
void lkCalStart(void);
void lkCalCancel(void);
void lkSimulateLiquid(float t);                   /* the simulator: the pump / AIO fan curves see the liquid at least at t (NAN: off) */
void lkSetLedCorr(int on);                     /* take the LED heat off the liquid reading (0: show the sensor as read) */
void lkCalGet(LkCalStatus *st);

extern const unsigned char LK_RANGE[2][2];    /* graph range (deg C) per sensor */

void lkStart(HWND notify, UINT msg);
void lkSetSettings(const Settings *s);
void lkGetStatus(LkStatus *st);
void lkSetFanManual(int pct);                 /* Fans tab: radiator fans at least pct (-1 = curve only); not saved, ends by
                                                 itself when the liquid reaches 50 C */
void lkStop(void);                            /* hands the hub back to hardware mode */
void lkSuspend(void);                         /* before sleep: hand the hub back and wait */
void lkResume(void);                          /* after sleep: take it again a few seconds later */
int  lkCurve(const Curve *c, float t);
void lkMkCurve(Curve *c, int n, const unsigned char *x, const unsigned char *y);
void lkDefaults(Settings *s);
int  lkFxUsesColor(int fx);                   /* 0 none, 1 one colour, 2 two colours, 3 a palette */
int  lkFxBackground(int fx);                  /* colour 2 is the background */
int  lkFxDefaultPalette(int fx);
int  lkPalStops(int pal, const Light *L, unsigned *stops);   /* 0 = full spectrum */
int  lkFxAnimated(int fx);
