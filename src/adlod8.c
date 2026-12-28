/* adlod8.c - the Radeon's Overdrive8 settings through the older ADL API (atiadlxx.dll, the API MSI Afterburner uses).
 * ADLX keeps the tuning state it read at start-up inside its own session, so a change made by another app can stay
 * invisible to it; ADL asks the driver every time. Reads: Init_SettingX2_Get / Current_SettingX2_Get. The one write,
 * adlOd8Write, follows AMD's Overdrive8 sample (SetOD8PlusRange). Callers hold tunegpu.c's lock. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "tune.h"

/* the parts of the ADL SDK headers (adl_structures.h / adl_defines.h) used here */
#define ADL_PATH 256
typedef struct {
    int iSize, iAdapterIndex;
    char strUDID[ADL_PATH];
    int iBusNumber, iDeviceNumber, iFunctionNumber, iVendorID;
    char strAdapterName[ADL_PATH], strDisplayName[ADL_PATH];
    int iPresent, iExist;
    char strDriverPath[ADL_PATH], strDriverPathExt[ADL_PATH], strPNPString[ADL_PATH];
    int iOSDisplayIndex;
} AdlAdapterInfo;
typedef struct { int featureID, minValue, maxValue, defaultValue; } AdlOd8Init;
typedef struct { int value, requested, reset; } AdlOd8One;
typedef struct { int count; AdlOd8One t[OD8_N]; } AdlOd8Set;
typedef struct { int count; int t[OD8_N]; } AdlOd8Cur;
#define CAP_POWER_MODE (1 << 16)    /* ADL_OD8_OPTIMIZED_GPU_POWER_MODE */

typedef void *(__stdcall *AdlMalloc)(int);
typedef int (*FnCreate)(AdlMalloc, int, void **);
typedef int (*FnDestroy)(void *);
typedef int (*FnNum)(void *, int *);
typedef int (*FnInfo)(void *, AdlAdapterInfo *, int);
typedef int (*FnCaps)(void *, int, int *, int *, int *);
typedef int (*FnInitX2)(void *, int, int *, int *, AdlOd8Init **);
typedef int (*FnCurX2)(void *, int, int *, int **);
typedef int (*FnSet)(void *, int, AdlOd8Set *, AdlOd8Cur *);
typedef int (*FnRegSet)(void *, int, int, const char *, const char *, int);

static HMODULE g_dll;
static void *g_ctx;
static int g_state;                 /* 0 not tried, 1 ready, -1 not available (tried again after a minute),
                                       -2 the Radeon has no Overdrive8 (RX 9000): not tried again until Panel restarts */
static int g_noOd8;
static DWORD g_retryAt;
static int g_idx = -1;
static wchar_t g_why[160];          /* why ADL is not used, for Copy diagnostics */
static FnCaps pCaps;
static FnInitX2 pInit;
static FnCurX2 pCur;
static FnSet pSet;
static FnRegSet pRegSet;
/* the driver's sensor log: a second source for the fan's speed (2.9.162) */
typedef struct { int size; struct { int supported, value; } s[256]; } AdlPmLog;
typedef int (*FnPmLog)(void *, int, AdlPmLog *);
static FnPmLog pPmLog;

static void *__stdcall adlAlloc(int n) { return calloc(1, n > 0 ? (size_t)n : 1); }

static int containsDev(const char *s, const char *dev)
{
    char up[ADL_PATH];
    size_t i;
    for (i = 0; i + 1 < sizeof up && s[i]; i++) up[i] = (s[i] >= 'a' && s[i] <= 'z') ? (char)(s[i] - 32) : s[i];
    up[i] = 0;
    return strstr(up, dev) != NULL;
}

static void adlClose(void)
{
    if (g_ctx && g_dll) {
        FnDestroy pDestroy = (FnDestroy)(void *)GetProcAddress(g_dll, "ADL2_Main_Control_Destroy");
        if (pDestroy) pDestroy(g_ctx);
    }
    g_ctx = NULL;
    if (g_dll) FreeLibrary(g_dll);
    g_dll = NULL;
    pCaps = NULL; pInit = NULL; pCur = NULL; pSet = NULL; pRegSet = NULL;
    g_idx = -1;
}

static int adlTry(int devId)
{
    g_dll = LoadLibraryExW(L"atiadlxx.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g_dll) { wsprintfW(g_why, L"atiadlxx.dll not loaded (error %lu)", GetLastError()); return 0; }
    FnCreate pCreate = (FnCreate)(void *)GetProcAddress(g_dll, "ADL2_Main_Control_Create");
    FnNum pNum = (FnNum)(void *)GetProcAddress(g_dll, "ADL2_Adapter_NumberOfAdapters_Get");
    FnInfo pInfo = (FnInfo)(void *)GetProcAddress(g_dll, "ADL2_Adapter_AdapterInfo_Get");
    pCaps = (FnCaps)(void *)GetProcAddress(g_dll, "ADL2_Overdrive_Caps");
    pInit = (FnInitX2)(void *)GetProcAddress(g_dll, "ADL2_Overdrive8_Init_SettingX2_Get");
    pCur = (FnCurX2)(void *)GetProcAddress(g_dll, "ADL2_Overdrive8_Current_SettingX2_Get");
    pSet = (FnSet)(void *)GetProcAddress(g_dll, "ADL2_Overdrive8_Setting_Set");
    pRegSet = (FnRegSet)(void *)GetProcAddress(g_dll, "ADL2_Adapter_RegValueInt_Set");
    pPmLog = (FnPmLog)(void *)GetProcAddress(g_dll, "ADL2_New_QueryPMLogData_Get");
    int n = 0;
    if (!pCreate || !pNum || !pInfo || !pCaps || !pInit || !pCur || pCreate(adlAlloc, 1, &g_ctx) != 0 || !g_ctx ||
        pNum(g_ctx, &n) != 0 || n <= 0 || n > 64) {
        lstrcpyW(g_why, !pCreate || !pNum || !pInfo || !pCaps || !pInit || !pCur ? L"ADL functions missing in atiadlxx.dll"
                                                                                 : L"ADL did not start or reports no adapters");
        return 0;
    }
    AdlAdapterInfo *a = calloc((size_t)n, sizeof *a);
    if (!a) return 0;
    for (int i = 0; i < n; i++) a[i].iSize = (int)sizeof *a;
    if (pInfo(g_ctx, a, (int)(sizeof *a * (size_t)n)) == 0) {
        char dev[16];
        wsprintfA(dev, "DEV_%04X", devId & 0xFFFF);
        for (int pass = 0; pass < 2 && g_idx < 0; pass++)      /* the ADLX card's device id first, then any Radeon */
            for (int i = 0; i < n && g_idx < 0; i++) {
                a[i].strUDID[ADL_PATH - 1] = a[i].strPNPString[ADL_PATH - 1] = 0;
                if (a[i].iVendorID != 0x1002) continue;
                if (!pass && devId && !containsDev(a[i].strUDID, dev) && !containsDev(a[i].strPNPString, dev)) continue;
                int sup = 0, en = 0, ver = 0, rc = pCaps(g_ctx, a[i].iAdapterIndex, &sup, &en, &ver);
                if (rc == 0 && sup && ver == 8) g_idx = a[i].iAdapterIndex;
                else { wsprintfW(g_why, L"Radeon found, Overdrive caps: result %d, supported %d, enabled %d, version %d (8 needed)", rc, sup, en, ver); g_noOd8 = 1; }
            }
    }
    free(a);
    return g_idx >= 0;
}

static int adlOpen(int devId)
{
    if (g_state > 0) return 1;
    if (g_state == -2) return 0;
    if (g_state < 0 && (int)(GetTickCount() - g_retryAt) < 0) return 0;
    g_why[0] = 0;
    g_noOd8 = 0;
    if (adlTry(devId)) { g_state = 1; return 1; }
    if (!g_why[0]) lstrcpyW(g_why, L"no Radeon adapter found in ADL");
    adlClose();
    g_state = g_noOd8 ? -2 : -1;
    g_retryAt = GetTickCount() + 60000;
    return 0;
}

/* the fan's rpm from the sensor log, -1 when the driver doesn't give it */
int adlFanRpm(int devId)
{
    enum { FAN_RPM = 14 };
    if (!adlOpen(devId) || !pPmLog) return -1;
    AdlPmLog *l = calloc(1, sizeof *l);
    if (!l) return -1;
    l->size = (int)sizeof *l;
    int r = pPmLog(g_ctx, g_idx, l) == 0 && l->s[FAN_RPM].supported && l->s[FAN_RPM].value >= 0 && l->s[FAN_RPM].value < 20000 ? l->s[FAN_RPM].value : -1;
    free(l);
    return r;
}

/* devId: the PCI device id of the card ADLX picked (0 = unknown). Fills only what the driver reports. */
int adlOd8Read(int devId, AdlOd8 *o)
{
    memset(o, 0, sizeof *o);
    if (!adlOpen(devId)) return 0;
    int caps = 0, ni = 0, nc = 0;
    AdlOd8Init *init = NULL;
    int *cur = NULL;
    if (pInit(g_ctx, g_idx, &caps, &ni, &init) == 0 && init && pCur(g_ctx, g_idx, &nc, &cur) == 0 && cur && ni > 0 && nc > 0) {
        o->ok = 1;
        o->caps = caps;
        o->n = ni < nc ? ni : nc;
        if (o->n > OD8_N) o->n = OD8_N;
        for (int i = 0; i < o->n; i++) {
            o->cur[i] = cur[i];
            o->min[i] = init[i].minValue;
            o->max[i] = init[i].maxValue;
            o->def[i] = init[i].defaultValue;
        }
    } else {
        /* the driver went away (a reset, an update): open again on the next call */
        adlClose();
        g_state = 0;
    }
    free(init);                    /* both lists come from adlAlloc */
    free(cur);
    return o->ok;
}

static void req1(AdlOd8Set *s, int id, int v, int reset)
{
    s->t[id].requested = 1;
    s->t[id].value = v;
    s->t[id].reset = reset;
}

int adlOd8Write(int devId, const int *val, const unsigned char *req, int reset, wchar_t *err, int errCap)
{
    if (err && errCap > 0) err[0] = 0;
    AdlOd8 o;
    if (!adlOd8Read(devId, &o) || !pSet) { if (err) lstrcpynW(err, L"ADL not available", errCap); return 0; }
    static AdlOd8Set s;
    static AdlOd8Cur c;
    int any = 0;
    memset(&s, 0, sizeof s);
    s.count = OD8_N;
    for (int i = 0; i < o.n; i++) {
        if (!req[i]) continue;
        if (o.max[i] <= o.min[i]) { if (err) wsprintfW(err, L"OD8 id %d is not adjustable on this card", i); return 0; }
        int v = reset ? o.def[i] : val[i];
        if (v < o.min[i] || v > o.max[i]) { if (err) wsprintfW(err, L"OD8 id %d: %d is outside %d..%d", i, v, o.min[i], o.max[i]); return 0; }
        req1(&s, i, v, reset);
        any = 1;
    }
    if (!any) return 1;
    /* pairs the driver wants together (AMD's sample): the core clock min and max, the memory clock min and max */
    if (s.t[OD8_GFXCLK_FMAX].requested && !s.t[OD8_GFXCLK_FMIN].requested && o.max[OD8_GFXCLK_FMIN] > o.min[OD8_GFXCLK_FMIN])
        req1(&s, OD8_GFXCLK_FMIN, o.cur[OD8_GFXCLK_FMIN], 0);
    if (s.t[OD8_GFXCLK_FMIN].requested && !s.t[OD8_GFXCLK_FMAX].requested && o.max[OD8_GFXCLK_FMAX] > o.min[OD8_GFXCLK_FMAX])
        req1(&s, OD8_GFXCLK_FMAX, o.cur[OD8_GFXCLK_FMAX], 0);
    if (s.t[OD8_UCLK_FMAX].requested && !s.t[OD8_UCLK_FMIN].requested && o.n > OD8_UCLK_FMIN)
        req1(&s, OD8_UCLK_FMIN, o.cur[OD8_UCLK_FMIN], 0);
    if (s.t[OD8_UCLK_FMIN].requested && !s.t[OD8_UCLK_FMAX].requested)
        req1(&s, OD8_UCLK_FMAX, o.cur[OD8_UCLK_FMAX], 0);

    /* manual tuning mode first, as its own Set (only when the card has the mode and it is not manual already) */
    if (!reset && (o.caps & CAP_POWER_MODE) && o.n > OD8_OPTIMZED_POWER_MODE && o.cur[OD8_OPTIMZED_POWER_MODE] != 3) {
        static AdlOd8Set m;
        memset(&m, 0, sizeof m);
        m.count = OD8_N;
        req1(&m, OD8_OPTIMZED_POWER_MODE, 3, 0);
        memset(&c, 0, sizeof c);
        c.count = OD8_N;
        int r = pSet(g_ctx, g_idx, &m, &c);
        if (r != 0) { if (err) wsprintfW(err, L"Setting manual tuning mode failed (ADL %d)", r); return 0; }
    }
    if (reset && (o.caps & CAP_POWER_MODE) && o.n > OD8_OPTIMZED_POWER_MODE)
        req1(&s, OD8_OPTIMZED_POWER_MODE, o.def[OD8_OPTIMZED_POWER_MODE], 1);
    memset(&c, 0, sizeof c);
    c.count = OD8_N;
    int r = pSet(g_ctx, g_idx, &s, &c);
    if (r != 0) { if (err) wsprintfW(err, L"ADL2_Overdrive8_Setting_Set failed (ADL %d)", r); return 0; }
    /* tells Adrenalin the tuning is custom (0) or back to default (1), as AMD's sample and Adrenalin do */
    if (pRegSet) pRegSet(g_ctx, g_idx, 1, NULL, "IsAutoDefault", reset ? 1 : 0);
    return 1;
}

const wchar_t *adlOd8Why(void) { return g_why; }
