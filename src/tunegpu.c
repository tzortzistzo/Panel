/* tunegpu.c (Tune Check's gpu.c) - reads the AMD Radeon tuning state through AMD's ADLX API (the same
 * settings Adrenalin and MSI Afterburner change), with the factory defaults. */
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include <strsafe.h>
#include <stdarg.h>
#include "adlx/ADLXHelper/Windows/C/ADLXHelper.h"
#include "adlx/Include/ISystem.h"
#include "adlx/Include/IGPUTuning.h"
#include "adlx/Include/IGPUManualGFXTuning.h"
#include "adlx/Include/IGPUManualPowerTuning.h"
#include "adlx/Include/IGPUManualVRAMTuning.h"
#include "adlx/Include/IGPUManualFanTuning.h"
#include "adlx/Include/IPerformanceMonitoring2.h"
#include "tune.h"
#include "fans.h"

#define REL(p) do { if (p) (p)->pVtbl->Release(p); (p) = NULL; } while (0)

static int g_init = -1;
static SRWLOCK g_lock = SRWLOCK_INIT;       /* the Tune Checker and the Fans tab read from their own threads */

/* ADLX keeps the tuning values of its session: a change another app makes through ADL (MSI Afterburner) may not show.
 * No ADLX interface lives outside g_lock, so the session can be dropped and opened again between calls: on "Check now",
 * and (at most every 30 s) when ADL reports a different live value. */
static int g_devId;                 /* PCI device id of the tuned card, to find the same card in ADL */
static int g_stale;                 /* ADL disagreed with ADLX: open a new ADLX session on the next call */
static DWORD g_lastInit;
static int g_reinits, g_staleAfterReinit;
static wchar_t g_writeDiag[200];
static int tuneReadLocked(GpuTune *t);
static int g_fmaxWrote = -99999, g_fmaxBack = -99999, g_fmaxRetry = -99999;

/* the lowest Max core clock offset that stays when Panel writes it (learned; 0x7FFFFFFF = none known) */
int gpuFmaxFloor(void)
{
    HKEY k;
    DWORD v = 0, sz = sizeof v, type = 0;
    int r = 0x7FFFFFFF;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\TitanControl\\GpuTune", 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"FmaxFloor", NULL, &type, (BYTE *)&v, &sz) == ERROR_SUCCESS && type == REG_DWORD) r = (int)v;
        RegCloseKey(k);
    }
    return r;
}   /* the last Max core clock written through ADLX, and read back at once */
static int g_writes, g_writeFails;
static AdlOd8 g_od;                 /* the last ADL reading, for Copy diagnostics */
static int g_odHave;
static wchar_t g_diag[320], g_diagSaved[320];
static struct {
    int have, adlOk;
    int ax, ap, ahv, ahp, vmin, vmax, pmin, pmax;          /* ADLX, as first read */
    int ov, op, ohv, ohp, ovMin, ovMax, opMin, opMax;      /* ADL Overdrive8 */
    int used;                                              /* GPU_VOLT / GPU_POWER taken from ADL */
} g_last;

static void adlxDrop(void)
{
    if (g_init == 1) ADLXHelper_Terminate();
    g_init = -1;
}

static void ensureInit(void)
{
    if (g_stale && g_init == 1 && GetTickCount() - g_lastInit > 30000) { adlxDrop(); g_reinits++; }
    g_stale = 0;
    if (g_init < 0) {
        g_init = ADLX_SUCCEEDED(ADLXHelper_Initialize()) ? 1 : 0;
        /* a driver older or newer than this SDK: ADLX still works for these queries */
        if (!g_init) g_init = ADLX_SUCCEEDED(ADLXHelper_InitializeWithIncompatibleDriver()) ? 1 : 0;
        g_lastInit = GetTickCount();
    }
}

void gpuRefresh(void)
{
    AcquireSRWLockExclusive(&g_lock);
    adlxDrop();
    g_reinits++;
    ReleaseSRWLockExclusive(&g_lock);
}

static void noteDev(IADLXGPU *gpu)
{
    const char *d = NULL;
    if (!g_devId && ADLX_SUCCEEDED(gpu->pVtbl->DeviceId(gpu, &d)) && d) g_devId = (int)strtol(d, NULL, 16);
}

/* ADL's live value wins when it differs: ADL asks the driver, ADLX may hold its session's value. Both give the voltage
 * as an offset in mV and the power limit in %, so no range comparison is needed (the old check against ADLX's range
 * kept ADLX's stale 0 mV whenever the two APIs reported different ranges). */
static int crossOne(int *val, int *has, int adlHas, int v)
{
    if (!adlHas) return 0;
    if (*has && *val == v) return 0;
    *val = v;
    *has = 1;
    return 1;
}

static int od8Adj(const AdlOd8 *o, int id) { return o->ok && id < o->n && o->min[id] < o->max[id]; }

/* volt / power: the ADLX values; returns GPU_VOLT / GPU_POWER for the ones replaced with ADL's */
static int crossCheck(int *volt, int *hasV, int vmin, int vmax, int *power, int *hasP, int pmin, int pmax)
{
    static AdlOd8 o;
    int adlOk = adlOd8Read(g_devId, &o);
    int ax = *volt, ap = *power, ahv = *hasV, ahp = *hasP;
    int ohv = od8Adj(&o, OD8_OD_VOLTAGE), ohp = od8Adj(&o, OD8_POWER_PERCENTAGE);
    int ov = ohv ? o.cur[OD8_OD_VOLTAGE] : 0, op = ohp ? o.cur[OD8_POWER_PERCENTAGE] : 0;
    int r = 0;
    if (adlOk) {
        int stale = (ohv && *hasV && *volt != ov) || (ohp && *hasP && *power != op);   /* ADLX had a different value */
        if (crossOne(volt, hasV, ohv, ov)) r |= GPU_VOLT;
        if (crossOne(power, hasP, ohp, op)) r |= GPU_POWER;
        if (stale) {
            if (GetTickCount() - g_lastInit < 3000) g_staleAfterReinit++;   /* a fresh ADLX session was still behind */
            g_stale = 1;
        }
        StringCchPrintfW(g_diag, ARRAYSIZE(g_diag), L"ADLX %s%d mV %s%d %% | ADL %d mV [%d..%d] %d %% [%d..%d] | ADLX [%d..%d] [%d..%d] | reinit %d, stale after %d",
                  ahv ? L"" : L"-", ax, ahp ? L"" : L"-", ap, ov, o.min[OD8_OD_VOLTAGE], o.max[OD8_OD_VOLTAGE], op,
                  o.min[OD8_POWER_PERCENTAGE], o.max[OD8_POWER_PERCENTAGE], vmin, vmax, pmin, pmax, g_reinits, g_staleAfterReinit);
    } else StringCchCopyW(g_diag, ARRAYSIZE(g_diag), L"ADL n/a");
    g_last.have = 1;
    g_last.adlOk = adlOk;
    g_last.ax = ax; g_last.ap = ap; g_last.ahv = ahv; g_last.ahp = ahp;
    g_last.vmin = vmin; g_last.vmax = vmax; g_last.pmin = pmin; g_last.pmax = pmax;
    g_last.ov = ov; g_last.op = op; g_last.ohv = ohv; g_last.ohp = ohp;
    g_last.ovMin = o.min[OD8_OD_VOLTAGE]; g_last.ovMax = o.max[OD8_OD_VOLTAGE];
    g_last.opMin = o.min[OD8_POWER_PERCENTAGE]; g_last.opMax = o.max[OD8_POWER_PERCENTAGE];
    g_last.used = r;
    if (r || lstrcmpW(g_diag, g_diagSaved)) {
        /* also kept in HKCU\Software\TitanControl\GpuTune\ReadDiag; Copy diagnostics shows the same values */
        HKEY k;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\TitanControl\\GpuTune", 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(k, L"ReadDiag", 0, REG_SZ, (const BYTE *)g_diag, (DWORD)((lstrlenW(g_diag) + 1) * sizeof(wchar_t)));
            RegCloseKey(k);
        }
        StringCchCopyW(g_diagSaved, ARRAYSIZE(g_diagSaved), g_diag);
    }
    return r;
}



static void dcat(wchar_t *out, int cap, const wchar_t *fmt, ...)
{
    wchar_t t[400];
    va_list a;
    va_start(a, fmt);
    t[0] = 0;
    StringCchVPrintfW(t, ARRAYSIZE(t), fmt, a);
    va_end(a);
    if (!out[0]) StringCchCopyW(out, (size_t)cap, t);
    else {
        StringCchCatW(out, (size_t)cap, L"\r\n");
        StringCchCatW(out, (size_t)cap, t);
    }
}

void gpuTuneDiag(wchar_t *out, int cap)
{
    if (!out || cap <= 1) return;
    out[0] = 0;
    AcquireSRWLockExclusive(&g_lock);
    int have = g_last.have, adlOk = g_last.adlOk, used = g_last.used, re = g_reinits, stale = g_staleAfterReinit, dev = g_devId;
    int ax = g_last.ax, ap = g_last.ap, ahv = g_last.ahv, ahp = g_last.ahp, vmin = g_last.vmin, vmax = g_last.vmax, pmin = g_last.pmin, pmax = g_last.pmax;
    int ov = g_last.ov, op = g_last.op, ohv = g_last.ohv, ohp = g_last.ohp, ovMin = g_last.ovMin, ovMax = g_last.ovMax, opMin = g_last.opMin, opMax = g_last.opMax;
    ReleaseSRWLockExclusive(&g_lock);
    dcat(out, cap, L"9070XT / GPU tuning");
    if (!have) { dcat(out, cap, L"No reading yet"); return; }
    dcat(out, cap, L"ADLX: voltage offset %s%d mV (range %d to %d), power limit %s%d %% (range %d to %d)",
         ahv ? (ax > 0 ? L"+" : L"") : L"(n/a) ", ahv ? ax : 0, vmin, vmax,
         ahp ? (ap > 0 ? L"+" : L"") : L"(n/a) ", ahp ? ap : 0, pmin, pmax);
    if (!adlOk) { AcquireSRWLockExclusive(&g_lock); dcat(out, cap, L"ADL Overdrive8: not available (%s)", adlOd8Why()); ReleaseSRWLockExclusive(&g_lock); }
    else dcat(out, cap, L"ADL Overdrive8 (live, read-only): voltage offset %s%d mV (range %d to %d), power limit %s%d %% (range %d to %d)",
              ohv ? (ov > 0 ? L"+" : L"") : L"(n/a) ", ohv ? ov : 0, ovMin, ovMax,
              ohp ? (op > 0 ? L"+" : L"") : L"(n/a) ", ohp ? op : 0, opMin, opMax);
    if (used & GPU_VOLT && used & GPU_POWER) dcat(out, cap, L"Shown value uses: ADL (ADLX was stale for voltage and power)");
    else if (used & GPU_VOLT) dcat(out, cap, L"Shown value uses: ADL for voltage (ADLX was stale), ADLX for power");
    else if (used & GPU_POWER) dcat(out, cap, L"Shown value uses: ADLX for voltage, ADL for power (ADLX was stale)");
    else if (adlOk) dcat(out, cap, L"Shown value uses: ADLX (agreed with ADL)");
    else dcat(out, cap, L"Shown value uses: ADLX (no ADL cross-check)");
    {   /* 2.9.112: the clocks too (a Max core clock past -400 did not stay on a 9070 XT) */
        static GpuTune ct;
        AcquireSRWLockExclusive(&g_lock);
        int okc = tuneReadLocked(&ct);
        int fw = g_fmaxWrote, fb = g_fmaxBack, fr = g_fmaxRetry;
        ReleaseSRWLockExclusive(&g_lock);
        if (okc) {
            dcat(out, cap, L"ADLX: max core clock %d (has %d, range %d to %d, default %d), min core clock %d (has %d, range %d to %d, default %d)",
                 ct.val[GK_FMAX], ct.has[GK_FMAX], ct.min[GK_FMAX], ct.max[GK_FMAX], ct.def[GK_FMAX],
                 ct.val[GK_FMIN], ct.has[GK_FMIN], ct.min[GK_FMIN], ct.max[GK_FMIN], ct.def[GK_FMIN]);
            dcat(out, cap, L"ADLX: VRAM %d (range %d to %d), TDC %d (range %d to %d)", ct.val[GK_VRAM], ct.min[GK_VRAM], ct.max[GK_VRAM],
                 ct.val[GK_TDC], ct.min[GK_TDC], ct.max[GK_TDC]);
        }
        if (fw != -99999) dcat(out, cap, L"Last max core clock write: %d, the same session read back %d", fw, fb);
        if (fr != -99999) dcat(out, cap, L"  then voltage again + clock again: read back %d", fr);
    }
    dcat(out, cap, L"ADLX session reopens: %d", re);
    dcat(out, cap, L"Times a fresh ADLX session was still stale: %d", stale);
    if (dev) dcat(out, cap, L"PCI device id: %04X", dev);
    AcquireSRWLockExclusive(&g_lock);
    static AdlOd8 o;
    o = g_od;
    int odHave = g_odHave, w = g_writes, wf = g_writeFails;
    wchar_t wd[200];
    StringCchCopyW(wd, ARRAYSIZE(wd), g_writeDiag);
    ReleaseSRWLockExclusive(&g_lock);
    dcat(out, cap, L"9070XT tab writes: %d (%d failed)%s%s", w, wf, wd[0] ? L" \x00B7 last: " : L"", wd);
    if (odHave && o.ok) {
        dcat(out, cap, L"OD8: %d entries, caps 0x%08X, power mode %d (3 = manual)", o.n, (unsigned)o.caps,
             o.n > OD8_OPTIMZED_POWER_MODE ? o.cur[OD8_OPTIMZED_POWER_MODE] : -1);
        wchar_t line[400];
        line[0] = 0;
        for (int i = 0; i < o.n; i++) {
            if (o.min[i] >= o.max[i]) continue;
            wchar_t e[48];
            StringCchPrintfW(e, ARRAYSIZE(e), L"%s%d=%d [%d..%d] d%d", line[0] ? L"; " : L"", i, o.cur[i], o.min[i], o.max[i], o.def[i]);
            if (lstrlenW(line) + lstrlenW(e) > 300) { dcat(out, cap, L"OD8 %s", line); line[0] = 0; }
            StringCchCatW(line, ARRAYSIZE(line), line[0] ? e : (e[0] == L';' ? e + 2 : e));
        }
        if (line[0]) dcat(out, cap, L"OD8 %s", line);
    }
}

static int gpuReadLocked(GpuState *g);
int gpuRead(GpuState *g)
{
    AcquireSRWLockExclusive(&g_lock);
    int r = gpuReadLocked(g);
    ReleaseSRWLockExclusive(&g_lock);
    return r;
}

static int gpuReadLocked(GpuState *g)
{
    memset(g, 0, sizeof *g);
    ensureInit();
    if (!g_init) return 0;

    IADLXSystem *sys = ADLXHelper_GetSystemServices();
    IADLXGPUTuningServices *tun = NULL;
    IADLXGPUList *list = NULL;
    IADLXGPU *gpu = NULL;
    if (!sys || ADLX_FAILED(sys->pVtbl->GetGPUTuningServices(sys, &tun)) ||
        ADLX_FAILED(sys->pVtbl->GetGPUs(sys, &list))) { REL(tun); REL(list); return 0; }

    /* the discrete card that supports manual tuning */
    adlx_uint n = list->pVtbl->Size(list);
    for (adlx_uint i = 0; i < n && !gpu; i++) {
        IADLXGPU *c = NULL;
        if (ADLX_FAILED(list->pVtbl->At_GPUList(list, i, &c)) || !c) { REL(c); continue; }
        ADLX_GPU_TYPE t = GPUTYPE_UNDEFINED;
        adlx_bool sup = 0;
        c->pVtbl->Type(c, &t);
        tun->pVtbl->IsSupportedManualGFXTuning(tun, c, &sup);
        if (t == GPUTYPE_DISCRETE && sup) gpu = c;
        else REL(c);
    }
    if (!gpu) { REL(list); REL(tun); return 0; }
    noteDev(gpu);
    ADLX_IntRange vr = { 0, 0, 0 }, pr = { 0, 0, 0 };

    const char *name = NULL;
    if (ADLX_SUCCEEDED(gpu->pVtbl->Name(gpu, &name)) && name)
        MultiByteToWideChar(CP_UTF8, 0, name, -1, g->name, 64);
    g->ok = 1;

    IADLXInterface *itf = NULL;
    if (ADLX_SUCCEEDED(tun->pVtbl->GetManualGFXTuning(tun, gpu, &itf)) && itf) {
        IADLXManualGraphicsTuning2_1 *m = NULL;
        IADLXManualGraphicsTuning2 *m2 = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualGraphicsTuning2_1(), (void **)&m)) && m) {
            adlx_int v;
            if (ADLX_SUCCEEDED(m->pVtbl->GetGPUVoltage(m, &v))) { g->volt = v; g->has |= GPU_VOLT; }
            m->pVtbl->GetGPUVoltageRange(m, &vr);
            if (ADLX_SUCCEEDED(m->pVtbl->GetGPUVoltageDefault(m, &v))) g->voltDef = v;
            if (ADLX_SUCCEEDED(m->pVtbl->GetGPUMaxFrequency(m, &v))) { g->maxClk = v; g->has |= GPU_CLK; }
            if (ADLX_SUCCEEDED(m->pVtbl->GetGPUMaxFrequencyDefault(m, &v))) g->maxClkDef = v;
            REL(m);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualGraphicsTuning2(), (void **)&m2)) && m2) {
            adlx_int v;
            if (ADLX_SUCCEEDED(m2->pVtbl->GetGPUVoltage(m2, &v))) { g->volt = v; g->has |= GPU_VOLT; }
            m2->pVtbl->GetGPUVoltageRange(m2, &vr);
            if (ADLX_SUCCEEDED(m2->pVtbl->GetGPUMaxFrequency(m2, &v))) { g->maxClk = v; g->has |= GPU_CLK; }
            g->noDefaults = 1;
            REL(m2);
        }
        REL(itf);
    }

    adlx_bool sup = 0;
    if (ADLX_SUCCEEDED(tun->pVtbl->IsSupportedManualPowerTuning(tun, gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(tun->pVtbl->GetManualPowerTuning(tun, gpu, &itf)) && itf) {
        IADLXManualPowerTuning1 *p1 = NULL;
        IADLXManualPowerTuning *p = NULL;
        adlx_int v;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualPowerTuning1(), (void **)&p1)) && p1) {
            if (ADLX_SUCCEEDED(p1->pVtbl->GetPowerLimit(p1, &v))) { g->power = v; g->has |= GPU_POWER; }
            p1->pVtbl->GetPowerLimitRange(p1, &pr);
            if (ADLX_SUCCEEDED(p1->pVtbl->GetPowerLimitDefault(p1, &v))) g->powerDef = v;
            REL(p1);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualPowerTuning(), (void **)&p)) && p) {
            if (ADLX_SUCCEEDED(p->pVtbl->GetPowerLimit(p, &v))) { g->power = v; g->has |= GPU_POWER; }
            p->pVtbl->GetPowerLimitRange(p, &pr);
            REL(p);
        }
        REL(itf);
    }

    sup = 0;
    if (ADLX_SUCCEEDED(tun->pVtbl->IsSupportedManualVRAMTuning(tun, gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(tun->pVtbl->GetManualVRAMTuning(tun, gpu, &itf)) && itf) {
        IADLXManualVRAMTuning2_1 *v1 = NULL;
        IADLXManualVRAMTuning2 *v2 = NULL;
        adlx_int v;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualVRAMTuning2_1(), (void **)&v1)) && v1) {
            if (ADLX_SUCCEEDED(v1->pVtbl->GetMaxVRAMFrequency(v1, &v))) { g->vram = v; g->has |= GPU_VRAM; }
            if (ADLX_SUCCEEDED(v1->pVtbl->GetMaxVRAMFrequencyDefault(v1, &v))) g->vramDef = v;
            REL(v1);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualVRAMTuning2(), (void **)&v2)) && v2) {
            if (ADLX_SUCCEEDED(v2->pVtbl->GetMaxVRAMFrequency(v2, &v))) { g->vram = v; g->has |= GPU_VRAM; }
            REL(v2);
        }
        REL(itf);
    }

    REL(gpu);
    REL(list);
    REL(tun);

    int hv = !!(g->has & GPU_VOLT), hp = !!(g->has & GPU_POWER);
    g->fromAdl = crossCheck(&g->volt, &hv, vr.minValue, vr.maxValue, &g->power, &hp, pr.minValue, pr.maxValue);
    if (hv) g->has |= GPU_VOLT;
    if (hp) g->has |= GPU_POWER;
    return 1;
}


/* ---- Fans tab: GPU metrics and the manual fan tuning state, read-only (no Set call anywhere) */
static int fanReadLocked(GpuFanInfo *f, int full)
{
    memset(f, 0, sizeof *f);
    ensureInit();
    if (!g_init) return 0;
    IADLXSystem *sys = ADLXHelper_GetSystemServices();
    IADLXPerformanceMonitoringServices *pm = NULL;
    IADLXGPUList *list = NULL;
    IADLXGPU *gpu = NULL;
    if (!sys || ADLX_FAILED(sys->pVtbl->GetPerformanceMonitoringServices(sys, &pm)) ||
        ADLX_FAILED(sys->pVtbl->GetGPUs(sys, &list))) { REL(pm); REL(list); return 0; }
    adlx_uint n = list->pVtbl->Size(list);
    for (adlx_uint i = 0; i < n && !gpu; i++) {
        IADLXGPU *c = NULL;
        if (ADLX_FAILED(list->pVtbl->At_GPUList(list, i, &c)) || !c) { REL(c); continue; }
        ADLX_GPU_TYPE t = GPUTYPE_UNDEFINED;
        c->pVtbl->Type(c, &t);
        if (t == GPUTYPE_DISCRETE) gpu = c;
        else REL(c);
    }
    if (!gpu) { REL(list); REL(pm); return 0; }
    const char *name = NULL;
    if (ADLX_SUCCEEDED(gpu->pVtbl->Name(gpu, &name)) && name) MultiByteToWideChar(CP_UTF8, 0, name, -1, f->name, 64);
    f->ok = 1;

    IADLXGPUMetricsSupport *sup = NULL;
    adlx_bool sEdge = 0, sHot = 0, sFan = 0, sMem = 0;
    if (ADLX_SUCCEEDED(pm->pVtbl->GetSupportedGPUMetrics(pm, gpu, &sup)) && sup) {
        sup->pVtbl->IsSupportedGPUTemperature(sup, &sEdge);
        sup->pVtbl->IsSupportedGPUHotspotTemperature(sup, &sHot);
        sup->pVtbl->IsSupportedGPUFanSpeed(sup, &sFan);
        if (sFan) sup->pVtbl->GetGPUFanSpeedRange(sup, &f->rpmMin, &f->rpmMax);
        IADLXGPUMetricsSupport1 *s1 = NULL;
        if (ADLX_SUCCEEDED(sup->pVtbl->QueryInterface(sup, IID_IADLXGPUMetricsSupport1(), (void **)&s1)) && s1) {
            s1->pVtbl->IsSupportedGPUMemoryTemperature(s1, &sMem);
            REL(s1);
        }
        REL(sup);
    }
    IADLXGPUMetrics *m = NULL;
    if (ADLX_SUCCEEDED(pm->pVtbl->GetCurrentGPUMetrics(pm, gpu, &m)) && m) {
        if (sEdge && ADLX_SUCCEEDED(m->pVtbl->GPUTemperature(m, &f->edge))) f->has |= GF_EDGE;
        if (sHot && ADLX_SUCCEEDED(m->pVtbl->GPUHotspotTemperature(m, &f->hot))) f->has |= GF_HOT;
        if (sFan && ADLX_SUCCEEDED(m->pVtbl->GPUFanSpeed(m, &f->rpm))) f->has |= GF_RPM;
        f->rpmAdlx = f->has & GF_RPM ? f->rpm : -1;
        f->rpmAdl = -1;
        if (f->rpmAdlx <= 0 || full) {                   /* 2.9.162: ADLX said 0 rpm while the fans turned: ask the driver's sensor log too */
            static int was = -1;
            static ULONGLONG at;
            if (!at || GetTickCount64() - at > 2500) { at = GetTickCount64(); was = adlFanRpm(g_devId); }
            f->rpmAdl = was;
            if (f->rpmAdlx <= 0 && was > 0) { f->rpm = was; f->has |= GF_RPM; }
        }
        IADLXGPUMetrics1 *m1 = NULL;
        if (sMem && ADLX_SUCCEEDED(m->pVtbl->QueryInterface(m, IID_IADLXGPUMetrics1(), (void **)&m1)) && m1) {
            if (ADLX_SUCCEEDED(m1->pVtbl->GPUMemoryTemperature(m1, &f->mem))) f->has |= GF_MEM;
            REL(m1);
        }
        REL(m);
    }

    IADLXGPUTuningServices *tun = NULL;
    if (full && ADLX_SUCCEEDED(sys->pVtbl->GetGPUTuningServices(sys, &tun)) && tun) {
        adlx_bool s = 0;
        IADLXInterface *itf = NULL;
        if (ADLX_SUCCEEDED(tun->pVtbl->IsSupportedManualFanTuning(tun, gpu, &s)) && s &&
            ADLX_SUCCEEDED(tun->pVtbl->GetManualFanTuning(tun, gpu, &itf)) && itf) {
            IADLXManualFanTuning *ft = NULL;
            if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualFanTuning(), (void **)&ft)) && ft) {
                ADLX_IntRange sr = { 0, 0, 0 }, tr = { 0, 0, 0 }, r = { 0, 0, 0 };
                adlx_bool b = 0;
                f->mft = 1;
                if (ADLX_SUCCEEDED(ft->pVtbl->GetFanTuningRanges(ft, &sr, &tr))) {
                    f->spdMin = sr.minValue; f->spdMax = sr.maxValue; f->spdStep = sr.step; f->tMin = tr.minValue; f->tMax = tr.maxValue;
                }
                IADLXManualFanTuningStateList *sl = NULL;
                if (ADLX_SUCCEEDED(ft->pVtbl->GetFanTuningStates(ft, &sl)) && sl) {
                    adlx_uint k = sl->pVtbl->Size(sl);
                    for (adlx_uint i = 0; i < k && i < 8; i++) {
                        IADLXManualFanTuningState *st = NULL;
                        if (ADLX_SUCCEEDED(sl->pVtbl->At_ManualFanTuningStateList(sl, i, &st)) && st) {
                            st->pVtbl->GetFanSpeed(st, &f->stSpd[i]);
                            st->pVtbl->GetTemperature(st, &f->stTmp[i]);
                            f->nst = (int)i + 1;
                            REL(st);
                        }
                    }
                    REL(sl);
                }
                if (ADLX_SUCCEEDED(ft->pVtbl->IsSupportedZeroRPM(ft, &b)) && b) { f->zeroSup = 1; b = 0; ft->pVtbl->GetZeroRPMState(ft, &b); f->zeroOn = b ? 1 : 0; }
                b = 0;
                if (ADLX_SUCCEEDED(ft->pVtbl->IsSupportedTargetFanSpeed(ft, &b)) && b) {
                    f->tgtSup = 1;
                    ft->pVtbl->GetTargetFanSpeed(ft, &f->tgt);
                    if (ADLX_SUCCEEDED(ft->pVtbl->GetTargetFanSpeedRange(ft, &r))) { f->tgtMin = r.minValue; f->tgtMax = r.maxValue; }
                }
                b = 0;
                if (ADLX_SUCCEEDED(ft->pVtbl->IsSupportedMinFanSpeed(ft, &b)) && b) { f->minSup = 1; ft->pVtbl->GetMinFanSpeed(ft, &f->minSpd); }
                REL(ft);
            }
            REL(itf);
        }
        REL(tun);
    }
    REL(gpu);
    REL(list);
    REL(pm);
    return 1;
}

/* ---- Game Overlay: the GPU line's live values (read-only) */
int gpuOsdRead(GpuOsd *o)
{
    memset(o, 0, sizeof *o);
    AcquireSRWLockExclusive(&g_lock);
    ensureInit();
    IADLXSystem *sys = g_init ? ADLXHelper_GetSystemServices() : NULL;
    IADLXPerformanceMonitoringServices *pm = NULL;
    IADLXGPUList *list = NULL;
    IADLXGPU *gpu = NULL;
    if (sys && ADLX_SUCCEEDED(sys->pVtbl->GetPerformanceMonitoringServices(sys, &pm)) && ADLX_SUCCEEDED(sys->pVtbl->GetGPUs(sys, &list))) {
        adlx_uint n = list->pVtbl->Size(list);
        for (adlx_uint i = 0; i < n && !gpu; i++) {
            IADLXGPU *c = NULL;
            if (ADLX_FAILED(list->pVtbl->At_GPUList(list, i, &c)) || !c) { REL(c); continue; }
            ADLX_GPU_TYPE t = GPUTYPE_UNDEFINED;
            c->pVtbl->Type(c, &t);
            if (t == GPUTYPE_DISCRETE) gpu = c; else REL(c);
        }
    }
    if (gpu) {
        IADLXGPUMetricsSupport *sp = NULL;
        adlx_bool sT = 0, sH = 0, sU = 0, sC = 0, sV = 0, sP = 0, sB = 0, sM = 0;
        if (ADLX_SUCCEEDED(pm->pVtbl->GetSupportedGPUMetrics(pm, gpu, &sp)) && sp) {
            sp->pVtbl->IsSupportedGPUTemperature(sp, &sT);
            sp->pVtbl->IsSupportedGPUHotspotTemperature(sp, &sH);
            sp->pVtbl->IsSupportedGPUUsage(sp, &sU);
            sp->pVtbl->IsSupportedGPUClockSpeed(sp, &sC);
            sp->pVtbl->IsSupportedGPUVRAMClockSpeed(sp, &sV);
            sp->pVtbl->IsSupportedGPUPower(sp, &sP);
            sp->pVtbl->IsSupportedGPUTotalBoardPower(sp, &sB);
            sp->pVtbl->IsSupportedGPUVoltage(sp, &sM);
            REL(sp);
        }
        IADLXGPUMetrics *m = NULL;
        if (ADLX_SUCCEEDED(pm->pVtbl->GetCurrentGPUMetrics(pm, gpu, &m)) && m) {
            o->ok = 1;
            if (sT && ADLX_SUCCEEDED(m->pVtbl->GPUTemperature(m, &o->temp))) o->has |= GO_TEMP;
            if (sH && ADLX_SUCCEEDED(m->pVtbl->GPUHotspotTemperature(m, &o->hot))) o->has |= GO_HOT;
            if (sU && ADLX_SUCCEEDED(m->pVtbl->GPUUsage(m, &o->usage))) o->has |= GO_USE;
            if (sC && ADLX_SUCCEEDED(m->pVtbl->GPUClockSpeed(m, &o->clk))) o->has |= GO_CLK;
            if (sV && ADLX_SUCCEEDED(m->pVtbl->GPUVRAMClockSpeed(m, &o->vram))) o->has |= GO_VRAM;
            /* the whole board's power, as Afterburner shows it; the chip's power when the board's is not reported */
            if (sB && ADLX_SUCCEEDED(m->pVtbl->GPUTotalBoardPower(m, &o->power)) && o->power > 0) o->has |= GO_PWR;
            else if (sP && ADLX_SUCCEEDED(m->pVtbl->GPUPower(m, &o->power))) o->has |= GO_PWR;
            if (sM && ADLX_SUCCEEDED(m->pVtbl->GPUVoltage(m, &o->mv)) && o->mv > 0) o->has |= GO_VOLT;
            REL(m);
        }
    }
    REL(gpu); REL(list); REL(pm);
    ReleaseSRWLockExclusive(&g_lock);
    return o->ok;
}

int gpuFanRead(GpuFanInfo *f, int full)
{
    AcquireSRWLockExclusive(&g_lock);
    int r = fanReadLocked(f, full);
    ReleaseSRWLockExclusive(&g_lock);
    return r;
}

/* the Fans loop's read: never waits. -1 = ADLX is busy (a session being opened, a write): use the last reading */
int gpuFanReadTry(GpuFanInfo *f, int full)
{
    if (!TryAcquireSRWLockExclusive(&g_lock)) return -1;
    int r = fanReadLocked(f, full);
    ReleaseSRWLockExclusive(&g_lock);
    return r;
}

/* ---- Fans tab, phase 2: the Radeon fan curve through ADLX manual fan tuning.
 * Written: SetFanTuningStates (the driver's fan curve points: every point's speed set to the one value Panel
 * wants, the temperatures left where they were), SetZeroRPMState (off while Panel controls, so the fan doesn't
 * stop under the driver's zero-RPM threshold). Restore writes back the points and the zero-RPM state read
 * before the first change. Nothing else (no ResetToFactory: that would also reset the clocks / voltage / power). */
static IADLXManualFanTuning *mftOpen(void)
{
    ensureInit();
    if (!g_init) return NULL;
    IADLXSystem *sys = ADLXHelper_GetSystemServices();
    IADLXGPUTuningServices *tun = NULL;
    IADLXGPUList *list = NULL;
    IADLXGPU *gpu = NULL;
    IADLXInterface *itf = NULL;
    IADLXManualFanTuning *ft = NULL;
    if (!sys || ADLX_FAILED(sys->pVtbl->GetGPUTuningServices(sys, &tun)) || ADLX_FAILED(sys->pVtbl->GetGPUs(sys, &list))) {
        REL(tun); REL(list); return NULL;
    }
    adlx_uint n = list->pVtbl->Size(list);
    for (adlx_uint i = 0; i < n && !gpu; i++) {
        IADLXGPU *c = NULL;
        if (ADLX_FAILED(list->pVtbl->At_GPUList(list, i, &c)) || !c) { REL(c); continue; }
        ADLX_GPU_TYPE t = GPUTYPE_UNDEFINED;
        c->pVtbl->Type(c, &t);
        adlx_bool s = 0;
        if (t == GPUTYPE_DISCRETE && ADLX_SUCCEEDED(tun->pVtbl->IsSupportedManualFanTuning(tun, c, &s)) && s) gpu = c;
        else REL(c);
    }
    if (gpu && ADLX_SUCCEEDED(tun->pVtbl->GetManualFanTuning(tun, gpu, &itf)) && itf)
        itf->pVtbl->QueryInterface(itf, IID_IADLXManualFanTuning(), (void **)&ft);
    REL(itf); REL(gpu); REL(list); REL(tun);
    return ft;
}

static int statesWrite(IADLXManualFanTuning *ft, int n, const int *spd, const int *tmp)
{
    IADLXManualFanTuningStateList *sl = NULL;
    if (ADLX_FAILED(ft->pVtbl->GetFanTuningStates(ft, &sl)) || !sl) return 0;
    adlx_uint k = sl->pVtbl->Size(sl);
    int ok = (int)k == n;
    for (adlx_uint i = 0; ok && i < k; i++) {
        IADLXManualFanTuningState *st = NULL;
        if (ADLX_FAILED(sl->pVtbl->At_ManualFanTuningStateList(sl, i, &st)) || !st) { ok = 0; break; }
        if (tmp) st->pVtbl->SetTemperature(st, tmp[i]);
        st->pVtbl->SetFanSpeed(st, spd[i]);
        REL(st);
    }
    adlx_int err = -1;
    if (ok) ok = ADLX_SUCCEEDED(ft->pVtbl->IsValidFanTuningStates(ft, sl, &err)) && err == -1;
    if (ok) ok = ADLX_SUCCEEDED(ft->pVtbl->SetFanTuningStates(ft, sl));
    REL(sl);
    return ok;
}

static int fanSaveLocked(GpuFanSave *s)
{
    memset(s, 0, sizeof *s);
    IADLXManualFanTuning *ft = mftOpen();
    if (ft) {
        ADLX_IntRange sr = { 0, 0, 0 }, tr = { 0, 0, 0 };
        ft->pVtbl->GetFanTuningRanges(ft, &sr, &tr);
        s->spdMin = sr.minValue; s->spdMax = sr.maxValue;
        IADLXManualFanTuningStateList *sl = NULL;
        if (ADLX_SUCCEEDED(ft->pVtbl->GetFanTuningStates(ft, &sl)) && sl) {
            adlx_uint k = sl->pVtbl->Size(sl);
            for (adlx_uint i = 0; i < k && i < 8; i++) {
                IADLXManualFanTuningState *st = NULL;
                if (ADLX_SUCCEEDED(sl->pVtbl->At_ManualFanTuningStateList(sl, i, &st)) && st) {
                    st->pVtbl->GetFanSpeed(st, &s->spd[i]);
                    st->pVtbl->GetTemperature(st, &s->tmp[i]);
                    s->n = (int)i + 1;
                    REL(st);
                }
            }
            s->ok = s->n > 0 && (int)k == s->n;
            REL(sl);
        }
        adlx_bool b = 0;
        if (ADLX_SUCCEEDED(ft->pVtbl->IsSupportedZeroRPM(ft, &b)) && b) { s->zeroSup = 1; b = 0; ft->pVtbl->GetZeroRPMState(ft, &b); s->zeroOn = b ? 1 : 0; }
        REL(ft);
    }
    return s->ok;
}

int gpuFanSave(GpuFanSave *s)
{
    AcquireSRWLockExclusive(&g_lock);
    int ok = fanSaveLocked(s);
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

int gpuFanSaveTry(GpuFanSave *s)
{
    if (!TryAcquireSRWLockExclusive(&g_lock)) return -1;
    int ok = fanSaveLocked(s);
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

static int fanApplyLocked(const GpuFanSave *s, int pct)
{
    if (!s->ok) return 0;
    int spd[8];
    if (s->spdMax > s->spdMin) { if (pct < s->spdMin) pct = s->spdMin; if (pct > s->spdMax) pct = s->spdMax; }
    for (int i = 0; i < s->n; i++) spd[i] = pct;
    int ok = 0;
    IADLXManualFanTuning *ft = mftOpen();
    if (ft) {
        if (s->zeroSup && s->zeroOn) ft->pVtbl->SetZeroRPMState(ft, 0);
        ok = statesWrite(ft, s->n, spd, NULL);
        REL(ft);
    }
    return ok;
}

int gpuFanApply(const GpuFanSave *s, int pct)
{
    AcquireSRWLockExclusive(&g_lock);
    int ok = fanApplyLocked(s, pct);
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

/* the Fans loop's write: never waits. -1 = ADLX busy, nothing written (the loop tries again next second) */
int gpuFanApplyTry(const GpuFanSave *s, int pct)
{
    if (!s->ok) return 0;
    if (!TryAcquireSRWLockExclusive(&g_lock)) return -1;
    int ok = fanApplyLocked(s, pct);
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

int gpuFanRestore(const GpuFanSave *s)
{
    if (!s->ok) return 0;
    AcquireSRWLockExclusive(&g_lock);
    int ok = 0;
    IADLXManualFanTuning *ft = mftOpen();
    if (ft) {
        ok = statesWrite(ft, s->n, s->spd, s->tmp);
        if (s->zeroSup) ft->pVtbl->SetZeroRPMState(ft, s->zeroOn ? 1 : 0);
        REL(ft);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

/* ---- 9070XT tab: voltage offset, power limit, core clock min/max, VRAM clock, TDC.
 * Read and written through ADL Overdrive8 (adlod8.c), the path MSI Afterburner uses, so a change made by another app
 * shows at once. ADLX is used for the card's name and PCI id, and as a fallback (voltage and power only, SetGPUVoltage
 * and SetPowerLimit) when ADL is not there. No fan, timing or curve writes here, and no ResetToFactory. */
static const int kOd8Id[GK_N] = { OD8_OD_VOLTAGE, OD8_POWER_PERCENTAGE, OD8_GFXCLK_FMAX, OD8_GFXCLK_FMIN, OD8_UCLK_FMAX, OD8_TDC_PERCENTAGE };

typedef struct { IADLXGPUTuningServices *tun; IADLXGPU *gpu; } TuneCtx;

static int tuneOpen(TuneCtx *c, wchar_t *name)
{
    memset(c, 0, sizeof *c);
    ensureInit();
    if (!g_init) return 0;
    IADLXSystem *sys = ADLXHelper_GetSystemServices();
    IADLXGPUList *list = NULL;
    if (!sys || ADLX_FAILED(sys->pVtbl->GetGPUTuningServices(sys, &c->tun)) || ADLX_FAILED(sys->pVtbl->GetGPUs(sys, &list))) {
        REL(c->tun); REL(list); return 0;
    }
    adlx_uint n = list->pVtbl->Size(list);
    for (adlx_uint i = 0; i < n && !c->gpu; i++) {
        IADLXGPU *g = NULL;
        if (ADLX_FAILED(list->pVtbl->At_GPUList(list, i, &g)) || !g) continue;
        ADLX_GPU_TYPE t = GPUTYPE_UNDEFINED;
        adlx_bool s = 0;
        g->pVtbl->Type(g, &t);
        c->tun->pVtbl->IsSupportedManualGFXTuning(c->tun, g, &s);
        if (t == GPUTYPE_DISCRETE && s) c->gpu = g;
        else REL(g);
    }
    REL(list);
    if (!c->gpu) { REL(c->tun); return 0; }
    noteDev(c->gpu);
    if (name) {
        const char *nm = NULL;
        name[0] = 0;
        if (ADLX_SUCCEEDED(c->gpu->pVtbl->Name(c->gpu, &nm)) && nm) MultiByteToWideChar(CP_UTF8, 0, nm, -1, name, 64);
        name[63] = 0;
    }
    return 1;
}

static void tuneClose(TuneCtx *c) { REL(c->gpu); REL(c->tun); }

/* through ADLX (AMD's current API, what Adrenalin uses): every key. On RX 9000 the voltage and the max clock are
 * offsets from the base. Used when ADL Overdrive8 is not there (RX 9000 drivers report no OD8). */
static void kv(GpuTune *t, int k, ADLX_RESULT rv, adlx_int v, ADLX_RESULT rr, const ADLX_IntRange *r)
{
    if (ADLX_FAILED(rv) || ADLX_FAILED(rr) || r->maxValue <= r->minValue) return;
    t->has[k] = 1; t->val[k] = v; t->min[k] = r->minValue; t->max[k] = r->maxValue;
}
static void kd(GpuTune *t, int k, ADLX_RESULT rd, adlx_int d) { if (t->has[k] && ADLX_SUCCEEDED(rd)) { t->def[k] = d; t->hasDef[k] = 1; } }

static void tuneReadAdlx(TuneCtx *c, GpuTune *t)
{
    IADLXInterface *itf = NULL;
    ADLX_IntRange r;
    adlx_int v = 0, d = 0;
    if (ADLX_SUCCEEDED(c->tun->pVtbl->GetManualGFXTuning(c->tun, c->gpu, &itf)) && itf) {
        IADLXManualGraphicsTuning2_1 *m1 = NULL;
        IADLXManualGraphicsTuning2 *m2 = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualGraphicsTuning2_1(), (void **)&m1)) && m1) {
            memset(&r, 0, sizeof r); kv(t, GK_VOLT, m1->pVtbl->GetGPUVoltage(m1, &v), v, m1->pVtbl->GetGPUVoltageRange(m1, &r), &r);
            kd(t, GK_VOLT, m1->pVtbl->GetGPUVoltageDefault(m1, &d), d);
            memset(&r, 0, sizeof r); kv(t, GK_FMAX, m1->pVtbl->GetGPUMaxFrequency(m1, &v), v, m1->pVtbl->GetGPUMaxFrequencyRange(m1, &r), &r);
            kd(t, GK_FMAX, m1->pVtbl->GetGPUMaxFrequencyDefault(m1, &d), d);
            memset(&r, 0, sizeof r); kv(t, GK_FMIN, m1->pVtbl->GetGPUMinFrequency(m1, &v), v, m1->pVtbl->GetGPUMinFrequencyRange(m1, &r), &r);
            kd(t, GK_FMIN, m1->pVtbl->GetGPUMinFrequencyDefault(m1, &d), d);
            REL(m1);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualGraphicsTuning2(), (void **)&m2)) && m2) {
            memset(&r, 0, sizeof r); kv(t, GK_VOLT, m2->pVtbl->GetGPUVoltage(m2, &v), v, m2->pVtbl->GetGPUVoltageRange(m2, &r), &r);
            memset(&r, 0, sizeof r); kv(t, GK_FMAX, m2->pVtbl->GetGPUMaxFrequency(m2, &v), v, m2->pVtbl->GetGPUMaxFrequencyRange(m2, &r), &r);
            memset(&r, 0, sizeof r); kv(t, GK_FMIN, m2->pVtbl->GetGPUMinFrequency(m2, &v), v, m2->pVtbl->GetGPUMinFrequencyRange(m2, &r), &r);
            REL(m2);
        }
        REL(itf);
    }
    adlx_bool sup = 0;
    if (ADLX_SUCCEEDED(c->tun->pVtbl->IsSupportedManualPowerTuning(c->tun, c->gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(c->tun->pVtbl->GetManualPowerTuning(c->tun, c->gpu, &itf)) && itf) {
        IADLXManualPowerTuning1 *p1 = NULL;
        IADLXManualPowerTuning *p = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualPowerTuning1(), (void **)&p1)) && p1) {
            memset(&r, 0, sizeof r); kv(t, GK_POWER, p1->pVtbl->GetPowerLimit(p1, &v), v, p1->pVtbl->GetPowerLimitRange(p1, &r), &r);
            kd(t, GK_POWER, p1->pVtbl->GetPowerLimitDefault(p1, &d), d);
            adlx_bool td = 0;
            if (ADLX_SUCCEEDED(p1->pVtbl->IsSupportedTDCLimit(p1, &td)) && td) {
                memset(&r, 0, sizeof r); kv(t, GK_TDC, p1->pVtbl->GetTDCLimit(p1, &v), v, p1->pVtbl->GetTDCLimitRange(p1, &r), &r);
                kd(t, GK_TDC, p1->pVtbl->GetTDCLimitDefault(p1, &d), d);
            }
            REL(p1);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualPowerTuning(), (void **)&p)) && p) {
            memset(&r, 0, sizeof r); kv(t, GK_POWER, p->pVtbl->GetPowerLimit(p, &v), v, p->pVtbl->GetPowerLimitRange(p, &r), &r);
            adlx_bool td = 0;
            if (ADLX_SUCCEEDED(p->pVtbl->IsSupportedTDCLimit(p, &td)) && td) {
                memset(&r, 0, sizeof r); kv(t, GK_TDC, p->pVtbl->GetTDCLimit(p, &v), v, p->pVtbl->GetTDCLimitRange(p, &r), &r);
            }
            REL(p);
        }
        REL(itf);
    }
    sup = 0;
    if (ADLX_SUCCEEDED(c->tun->pVtbl->IsSupportedManualVRAMTuning(c->tun, c->gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(c->tun->pVtbl->GetManualVRAMTuning(c->tun, c->gpu, &itf)) && itf) {
        IADLXManualVRAMTuning2_1 *v1 = NULL;
        IADLXManualVRAMTuning2 *v2 = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualVRAMTuning2_1(), (void **)&v1)) && v1) {
            memset(&r, 0, sizeof r); kv(t, GK_VRAM, v1->pVtbl->GetMaxVRAMFrequency(v1, &v), v, v1->pVtbl->GetMaxVRAMFrequencyRange(v1, &r), &r);
            kd(t, GK_VRAM, v1->pVtbl->GetMaxVRAMFrequencyDefault(v1, &d), d);
            REL(v1);
        } else if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualVRAMTuning2(), (void **)&v2)) && v2) {
            memset(&r, 0, sizeof r); kv(t, GK_VRAM, v2->pVtbl->GetMaxVRAMFrequency(v2, &v), v, v2->pVtbl->GetMaxVRAMFrequencyRange(v2, &r), &r);
            REL(v2);
        }
        REL(itf);
    }
}

static int tuneReadLocked(GpuTune *t)
{
    memset(t, 0, sizeof *t);
    TuneCtx c;
    int adlxOk = tuneOpen(&c, t->name);       /* the name and the PCI id, so ADL picks the same card */
    if (adlOd8Read(g_devId, &g_od)) {
        g_odHave = 1;
        t->ok = 1;
        t->viaAdl = 1;
        t->caps = g_od.caps;
        t->powerMode = g_od.n > OD8_OPTIMZED_POWER_MODE ? g_od.cur[OD8_OPTIMZED_POWER_MODE] : 0;
        for (int k = 0; k < GK_N; k++) {
            int id = kOd8Id[k];
            if (id >= g_od.n || g_od.min[id] >= g_od.max[id]) continue;
            t->has[k] = t->hasDef[k] = 1;
            t->val[k] = g_od.cur[id];
            t->min[k] = g_od.min[id];
            t->max[k] = g_od.max[id];
            t->def[k] = g_od.def[id];
        }
    } else if (adlxOk) {
        t->ok = 1;
        tuneReadAdlx(&c, t);
    }
    if (adlxOk) tuneClose(&c);
    if (!t->name[0]) lstrcpyW(t->name, L"Radeon");
    return t->ok;
}

int gpuTuneRead(GpuTune *t)
{
    AcquireSRWLockExclusive(&g_lock);
    int r = tuneReadLocked(t);
    ReleaseSRWLockExclusive(&g_lock);
    return r;
}

static int inRange(int v, int lo, int hi) { return hi > lo && v >= lo && v <= hi; }

/* ADLX writes, each after a range check against a fresh session's ranges; then a read back */
static int applyAdlx(const int *val, unsigned mask, int reset)
{
    adlxDrop();                    /* a fresh ADLX session, so it does not skip a write on a value it holds from before */
    g_reinits++;
    TuneCtx c;
    if (!tuneOpen(&c, NULL)) { StringCchCopyW(g_writeDiag, ARRAYSIZE(g_writeDiag), L"ADLX: no tunable Radeon"); return 0; }
    static GpuTune t;
    memset(&t, 0, sizeof t);
    tuneReadAdlx(&c, &t);
    int want[GK_N], ok[GK_N], todo = 0;
    for (int k = 0; k < GK_N; k++) {
        ok[k] = 1;
        want[k] = 0;
        if (!(mask & (1u << k)) || !t.has[k]) continue;
        if (reset && !t.hasDef[k]) continue;                /* no default known: leave it */
        want[k] = reset ? t.def[k] : val[k];
        if (want[k] == t.val[k]) continue;
        if (!inRange(want[k], t.min[k], t.max[k])) { ok[k] = 0; continue; }
        ok[k] = -1;                                         /* to write */
        todo++;
    }
    IADLXInterface *itf = NULL;
    if (todo && (ok[GK_VOLT] < 0 || ok[GK_FMAX] < 0 || ok[GK_FMIN] < 0) &&
        ADLX_SUCCEEDED(c.tun->pVtbl->GetManualGFXTuning(c.tun, c.gpu, &itf)) && itf) {
        IADLXManualGraphicsTuning2 *m2 = NULL;              /* the setters sit at the same place in _2 and _2_1 */
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualGraphicsTuning2(), (void **)&m2)) && m2) {
            /* max before min when raising, min before max when lowering, so min <= max holds in between */
            int raise = ok[GK_FMAX] < 0 && want[GK_FMAX] > t.val[GK_FMAX];
            if (ok[GK_FMIN] < 0 && !raise) ok[GK_FMIN] = ADLX_SUCCEEDED(m2->pVtbl->SetGPUMinFrequency(m2, want[GK_FMIN]));
            if (ok[GK_FMAX] < 0) {
                ok[GK_FMAX] = ADLX_SUCCEEDED(m2->pVtbl->SetGPUMaxFrequency(m2, want[GK_FMAX]));
                adlx_int rb = 0;                            /* 2.9.112: what the same session reads right after (diagnostics) */
                g_fmaxWrote = want[GK_FMAX];
                g_fmaxBack = ADLX_SUCCEEDED(m2->pVtbl->GetGPUMaxFrequency(m2, &rb)) ? rb : -99999;
                g_fmaxRetry = -99999;
                /* 2.9.113: on a 9070 XT a Max core clock past -400 read back -400, while Adrenalin (which writes the
                 * voltage together with it) can set -500. So when it did not stay: the voltage offset again, then the clock again. */
                if (ok[GK_FMAX] == 1 && g_fmaxBack != -99999 && (g_fmaxBack - want[GK_FMAX] > 15 || want[GK_FMAX] - g_fmaxBack > 15)) {
                    adlx_int vcur = 0;
                    int vw = ok[GK_VOLT] < 0 ? want[GK_VOLT] : (ADLX_SUCCEEDED(m2->pVtbl->GetGPUVoltage(m2, &vcur)) ? vcur : t.val[GK_VOLT]);
                    if (t.has[GK_VOLT]) { ADLX_RESULT vr = m2->pVtbl->SetGPUVoltage(m2, vw); if (ok[GK_VOLT] < 0) ok[GK_VOLT] = ADLX_SUCCEEDED(vr); }
                    m2->pVtbl->SetGPUMaxFrequency(m2, want[GK_FMAX]);
                    rb = 0;
                    g_fmaxRetry = ADLX_SUCCEEDED(m2->pVtbl->GetGPUMaxFrequency(m2, &rb)) ? rb : -99998;
                    /* 2.9.114: it stayed at -400 that way too: the lowest Panel can set on this card. Kept, so the slider
                     * stops there (Adrenalin itself can go lower). */
                    if (g_fmaxRetry > want[GK_FMAX] + 15 && g_fmaxRetry > -99998) {
                        HKEY k;
                        DWORD fl = (DWORD)g_fmaxRetry;
                        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\TitanControl\\GpuTune", 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
                            RegSetValueExW(k, L"FmaxFloor", 0, REG_DWORD, (const BYTE *)&fl, sizeof fl);
                            RegCloseKey(k);
                        }
                    }
                }
            }
            if (ok[GK_FMIN] < 0) ok[GK_FMIN] = ADLX_SUCCEEDED(m2->pVtbl->SetGPUMinFrequency(m2, want[GK_FMIN]));
            if (ok[GK_VOLT] < 0) ok[GK_VOLT] = ADLX_SUCCEEDED(m2->pVtbl->SetGPUVoltage(m2, want[GK_VOLT]));
            REL(m2);
        }
        REL(itf);
    }
    adlx_bool sup = 0;
    if (todo && (ok[GK_POWER] < 0 || ok[GK_TDC] < 0) &&
        ADLX_SUCCEEDED(c.tun->pVtbl->IsSupportedManualPowerTuning(c.tun, c.gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(c.tun->pVtbl->GetManualPowerTuning(c.tun, c.gpu, &itf)) && itf) {
        IADLXManualPowerTuning *p = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualPowerTuning(), (void **)&p)) && p) {
            if (ok[GK_POWER] < 0) ok[GK_POWER] = ADLX_SUCCEEDED(p->pVtbl->SetPowerLimit(p, want[GK_POWER]));
            if (ok[GK_TDC] < 0) ok[GK_TDC] = ADLX_SUCCEEDED(p->pVtbl->SetTDCLimit(p, want[GK_TDC]));
            REL(p);
        }
        REL(itf);
    }
    sup = 0;
    if (todo && ok[GK_VRAM] < 0 &&
        ADLX_SUCCEEDED(c.tun->pVtbl->IsSupportedManualVRAMTuning(c.tun, c.gpu, &sup)) && sup &&
        ADLX_SUCCEEDED(c.tun->pVtbl->GetManualVRAMTuning(c.tun, c.gpu, &itf)) && itf) {
        IADLXManualVRAMTuning2 *v2 = NULL;
        if (ADLX_SUCCEEDED(itf->pVtbl->QueryInterface(itf, IID_IADLXManualVRAMTuning2(), (void **)&v2)) && v2) {
            ok[GK_VRAM] = ADLX_SUCCEEDED(v2->pVtbl->SetMaxVRAMFrequency(v2, want[GK_VRAM]));
            REL(v2);
        }
        REL(itf);
    }
    tuneClose(&c);
    static const wchar_t *const nm[GK_N] = { L"voltage", L"power", L"max clock", L"min clock", L"VRAM", L"TDC" };
    wchar_t d[200];
    StringCchCopyW(d, ARRAYSIZE(d), reset ? L"ADLX reset:" : L"ADLX write:");
    int all = 1, n = 0;
    for (int k = 0; k < GK_N; k++) {
        if (ok[k] == 1 && !(mask & (1u << k))) continue;
        if (ok[k] != 1) all = 0;
        if (ok[k] == 1 && want[k] == t.val[k]) continue;    /* unchanged */
        wchar_t e[48];
        StringCchPrintfW(e, ARRAYSIZE(e), L"%s %s %s", n++ ? L"," : L"", nm[k], ok[k] == 1 ? L"ok" : L"failed");
        StringCchCatW(d, ARRAYSIZE(d), e);
    }
    if (!n) StringCchCatW(d, ARRAYSIZE(d), L" nothing to change");
    StringCchCopyW(g_writeDiag, ARRAYSIZE(g_writeDiag), d);
    return all;
}

int gpuTuneApply(const int *val, unsigned mask, int reset)
{
    AcquireSRWLockExclusive(&g_lock);
    int ok = 0;
    AdlOd8 *o = &g_od;
    if (!g_devId) { TuneCtx c; if (tuneOpen(&c, NULL)) tuneClose(&c); }
    if (adlOd8Read(g_devId, o)) {
        unsigned char req[OD8_N];
        int v[OD8_N];
        memset(req, 0, sizeof req);
        memset(v, 0, sizeof v);
        for (int k = 0; k < GK_N; k++) {
            int id = kOd8Id[k];
            if (!(mask & (1u << k)) || id >= o->n || o->min[id] >= o->max[id]) continue;
            if (!reset && o->cur[id] == val[k]) continue;          /* already there */
            req[id] = 1;
            v[id] = val[k];
        }
        wchar_t err[160];
        ok = adlOd8Write(g_devId, v, req, reset, err, ARRAYSIZE(err));
        if (ok) {
            /* check what the driver kept */
            if (adlOd8Read(g_devId, o))
                for (int k = 0; k < GK_N; k++) {
                    int id = kOd8Id[k];
                    if (!req[id]) continue;
                    int want = reset ? o->def[id] : val[k], d = o->cur[id] - want;
                    int tol = (k == GK_FMAX || k == GK_FMIN || k == GK_VRAM) ? 15 : 0;   /* clocks may be rounded */
                    if (d < -tol || d > tol) {
                        ok = 0;
                        StringCchPrintfW(err, ARRAYSIZE(err), L"The driver took the write but OD8 id %d reads %d, not %d", id, o->cur[id], want);
                        break;
                    }
                }
        }
        StringCchPrintfW(g_writeDiag, ARRAYSIZE(g_writeDiag), L"ADL write (%s): %s", reset ? L"reset" : L"apply", ok ? L"ok" : err);
        /* 2.9.111: some values the driver takes through ADL at first and then puts back a moment later (a Max core clock
         * of -500 on a 9070 XT reverted to -400), while the same value through ADLX (what Adrenalin uses) stays. So: look
         * again after 1.5 s, and if anything went back, write it through ADLX. */
        int back = 0;
        if (ok && !reset) {
            Sleep(1500);
            if (adlOd8Read(g_devId, o))
                for (int k = 0; k < GK_N && !back; k++) {
                    int id = kOd8Id[k];
                    if (!req[id]) continue;
                    int d = o->cur[id] - val[k], tol = (k == GK_FMAX || k == GK_FMIN || k == GK_VRAM) ? 15 : 0;
                    if (d < -tol || d > tol) back = 1;
                }
        }
        if (!ok || back) {
            wchar_t was[200];
            StringCchCopyW(was, ARRAYSIZE(was), g_writeDiag);
            int ok2 = applyAdlx(val, mask, reset);
            StringCchPrintfW(g_writeDiag, ARRAYSIZE(g_writeDiag), L"%s%s; then ADLX: %s", was, back ? L" but went back" : L"", ok2 ? L"ok" : L"failed");
            ok = ok2;
        }
    } else ok = applyAdlx(val, mask, reset);
    g_writes++;
    if (!ok) g_writeFails++;
    adlxDrop();                    /* ADLX's session holds the old values: the next read starts fresh */
    g_reinits++;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}
