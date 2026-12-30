/* tunecheck.c - the "Tune Checker" tab's logic, ported from Claude's Tune Check (tune.c):
 * reads the CPU / memory / GPU tuning every 5 s on a background thread (tunecpu.c, tunegpu.c)
 * and compares it with the setup you saved. Read-only: it never changes a setting.
 * The saved setup lives in Panel's registry key, value "TuneBaseline". */
#include <windows.h>
#include <objbase.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "tune.h"

#define TC_KEY L"Software\\TitanControl"           /* same key as main.c APP_KEY; name unchanged so settings survive */

typedef struct { int ok; CpuState cpu; MemState mem; GpuState gpu; SYSTEMTIME at; } Snap;

enum { B_CPU = 1, B_MEM = 2, B_GPU = 4 };
typedef struct {
    unsigned version, has;
    int ncores, co[MAXCORES];
    int mts;
    int gpuHas, volt, maxClk, power, vram;
    SYSTEMTIME when;
} Baseline;

static CRITICAL_SECTION g_tcs;
static Snap g_snap, g_pending;
static Baseline g_base;
static TcView g_view;
static HANDLE g_wake;
static volatile LONG g_fresh;        /* "Check now": open a new ADLX session first */
static HWND g_notify;
static UINT g_msg;

static void loadBaseline(void)
{
    HKEY k;
    DWORD sz = sizeof g_base, type = 0;
    memset(&g_base, 0, sizeof g_base);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, TC_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"TuneBaseline", NULL, &type, (BYTE *)&g_base, &sz) != ERROR_SUCCESS || type != REG_BINARY ||
            sz != sizeof g_base || g_base.version != 1 || g_base.ncores < 0 || g_base.ncores > MAXCORES)
            memset(&g_base, 0, sizeof g_base);
        RegCloseKey(k);
    }
}

static DWORD WINAPI tcWorker(LPVOID unused)
{
    (void)unused;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (;;) {
        Snap s;
        memset(&s, 0, sizeof s);
        cpuRead(&s.cpu);
        memRead(&s.mem);
        if (InterlockedExchange(&g_fresh, 0)) gpuRefresh();
        gpuRead(&s.gpu);
        GetLocalTime(&s.at);
        s.ok = 1;
        EnterCriticalSection(&g_tcs);
        g_pending = s;
        LeaveCriticalSection(&g_tcs);
        if (g_notify) PostMessageW(g_notify, g_msg, 0, 0);
        WaitForSingleObject(g_wake, 5000);         /* every 5 s, or now when "Check now" is pressed */
    }
    return 0;
}

/* ------------------------------------------------------------------ evaluation (as in Tune Check) */
static void fmtSigned(int v, const wchar_t *unit, wchar_t *out)
{
    if (v > 0) wsprintfW(out, L"+%d%s", v, unit);
    else if (v < 0) wsprintfW(out, L"\x2212%d%s", -v, unit);
    else wsprintfW(out, L"0%s", unit);
}

static void fmtMhz(int v, wchar_t *out)
{
    if (v >= 1000) wsprintfW(out, L"%d,%03d MHz", v / 1000, v % 1000);
    else wsprintfW(out, L"%d MHz", v);
}

static void evalCo(TcRow *r, int *coBad)
{
    const CpuState *c = &g_snap.cpu;
    lstrcpyW(r->label, L"Curve Optimizer");
    memset(coBad, 0, sizeof(int) * MAXCORES);
    if (!g_snap.ok) { r->st = TS_WAIT; lstrcpyW(r->sub, L"Reading\x2026"); return; }
    if (c->state != CPU_OK) {
        r->st = TS_NA;
        lstrcpyW(r->sub, c->state == CPU_NO_PAWNIO ? L"Needs PawnIO (comes with LibreHardwareMonitor)" :
                         c->state == CPU_NO_ACCESS ? L"Needs to run as administrator" :
                         c->state == CPU_UNSUPPORTED ? L"Only Ryzen 7000 / 9000 desktop CPUs" : L"The CPU didn't answer");
        return;
    }
    int lo = 0, hi = 0, zero = 1;
    for (int i = 0; i < c->ncores; i++) {
        if (i == 0 || c->co[i] < lo) lo = c->co[i];
        if (i == 0 || c->co[i] > hi) hi = c->co[i];
        if (c->co[i]) zero = 0;
    }
    wchar_t a[16], b[16];
    fmtSigned(lo, L"", a);
    fmtSigned(hi, L"", b);
    if (lo == hi) lstrcpyW(r->val, a); else wsprintfW(r->val, L"%s \x2026 %s", a, b);
    if (g_base.has & B_CPU) {
        int bad = 0;
        for (int i = 0; i < c->ncores && i < g_base.ncores; i++) if (c->co[i] != g_base.co[i]) { coBad[i] = 1; bad++; }
        if (g_base.ncores != c->ncores) bad = c->ncores;
        if (!bad) { r->st = TS_OK; lstrcpyW(r->sub, L"Same as your saved setup"); }
        else {
            r->st = TS_BAD;
            /* 2.9.159: what it was, so it can be set again */
            int sl = 0, sh = 0;
            for (int i = 0; i < g_base.ncores && i < MAXCORES; i++) {
                if (!i || g_base.co[i] < sl) sl = g_base.co[i];
                if (!i || g_base.co[i] > sh) sh = g_base.co[i];
            }
            fmtSigned(sl, L"", a);
            fmtSigned(sh, L"", b);
            wchar_t w[40];
            if (sl == sh) lstrcpyW(w, a); else wsprintfW(w, L"%s to %s", a, b);
            if (zero) wsprintfW(r->sub, L"Off (the BIOS reset it?) \x00B7 yours was %s", w);
            else wsprintfW(r->sub, L"%d core%s changed \x00B7 yours was %s", bad, bad == 1 ? L"" : L"s", w);
        }
    } else {
        r->st = zero ? TS_BAD : TS_OK;
        lstrcpyW(r->sub, zero ? L"Off \x2014 no undervolt on any core" : L"Undervolt active");
    }
}

static void evalMem(TcRow *r)
{
    const MemState *m = &g_snap.mem;
    lstrcpyW(r->label, L"Memory speed");
    if (!g_snap.ok) { r->st = TS_WAIT; return; }
    if (!m->ok) { r->st = TS_NA; lstrcpyW(r->sub, L"Not reported by the BIOS"); return; }
    wsprintfW(r->val, L"%d MT/s", m->mts);
    int expo = m->mts > m->rated || m->mts > 5600;
    if (g_base.has & B_MEM) {
        r->st = m->mts == g_base.mts ? TS_OK : TS_BAD;
        if (r->st == TS_OK) wsprintfW(r->sub, L"%s \x00B7 %d module%s", expo ? L"EXPO / XMP on" : L"Standard speed", m->dimms, m->dimms == 1 ? L"" : L"s");
        else wsprintfW(r->sub, L"Saved %d MT/s%s", g_base.mts, expo ? L"" : L" \x2014 EXPO / XMP is off");
    } else {
        r->st = expo ? TS_OK : TS_INFO;
        wsprintfW(r->sub, L"%s \x00B7 %d module%s", expo ? L"EXPO / XMP on" : L"Standard (JEDEC) speed", m->dimms, m->dimms == 1 ? L"" : L"s");
    }
}

/* one GPU row: vs saved (X only if it differs), else vs stock (check if changed, "STOCK" if not) */
static void evalGpuRow(TcRow *r, const wchar_t *label, int flag, int cur, int def, int saved, int tol, int undervolt, int kind)
{
    const GpuState *g = &g_snap.gpu;
    wchar_t dv[24], sv[24];
    lstrcpyW(r->label, label);
    if (!g_snap.ok) { r->st = TS_WAIT; return; }
    if (!g->ok || !(g->has & flag)) { r->st = TS_NA; lstrcpyW(r->sub, L"Not available on this card"); return; }
    if (kind == 0) fmtSigned(cur, L" mV", r->val);
    else if (kind == 1) fmtMhz(cur, r->val);
    else fmtSigned(cur, L"%", r->val);
    if (kind == 0) fmtSigned(def, L" mV", dv); else if (kind == 1) fmtMhz(def, dv); else fmtSigned(def, L"%", dv);
    if (kind == 0) fmtSigned(saved, L" mV", sv); else if (kind == 1) fmtMhz(saved, sv); else fmtSigned(saved, L"%", sv);
    int stock = !g->noDefaults && abs(cur - def) <= tol;
    int hasSaved = (g_base.has & B_GPU) && (g_base.gpuHas & flag);
    if (hasSaved && abs(cur - saved) > tol) {
        r->st = TS_BAD;
        if (stock) wsprintfW(r->sub, L"Back to stock \x2014 you saved %s", sv);
        else wsprintfW(r->sub, L"You saved %s", sv);
    } else if (stock) {
        r->st = TS_STOCK;                               /* plain "STOCK" in the UI, no badge */
        r->sub[0] = 0;
    } else if (!g->noDefaults) {
        r->st = TS_OK;
        if (hasSaved) wsprintfW(r->sub, L"Saved value \x00B7 stock %s", dv);
        else if (undervolt) lstrcpyW(r->sub, L"Undervolt active");
        else wsprintfW(r->sub, L"Changed \x00B7 stock %s", dv);
    } else if (hasSaved) {
        r->st = TS_OK;
        lstrcpyW(r->sub, L"Saved value");
    } else {
        r->st = TS_INFO;
        lstrcpyW(r->sub, L"Save your setup to track it");
    }
}

static void evaluate(void)
{
    TcView v;
    memset(&v, 0, sizeof v);
    v.ok = g_snap.ok;
    v.cpu = g_snap.cpu;
    v.mem = g_snap.mem;
    v.gpu = g_snap.gpu;
    v.at = g_snap.at;
    v.savedWhen = g_base.when;
    evalCo(&v.co, v.coBad);
    evalMem(&v.memRow);
    const GpuState *g = &g_snap.gpu;
    evalGpuRow(&v.volt, L"Voltage offset", GPU_VOLT, g->volt, g->voltDef, g_base.volt, 0, 1, 0);
    evalGpuRow(&v.clk, L"Max clock", GPU_CLK, g->maxClk, g->maxClkDef, g_base.maxClk, 5, 0, 1);
    evalGpuRow(&v.power, L"Power limit", GPU_POWER, g->power, g->powerDef, g_base.power, 0, 0, 2);
    evalGpuRow(&v.vram, L"Memory clock", GPU_VRAM, g->vram, g->vramDef, g_base.vram, 5, 0, 1);
    TcRow *rows[6] = { &v.co, &v.memRow, &v.volt, &v.clk, &v.power, &v.vram };
    for (int i = 0; i < 6; i++) if (rows[i]->st == TS_BAD) v.bad++;
    v.tracked = g_base.has != 0;
    g_view = v;
}

/* ------------------------------------------------------------------ API (UI thread) */
void tcStart(HWND notify, UINT msg)
{
    InitializeCriticalSection(&g_tcs);
    g_notify = notify;
    g_msg = msg;
    loadBaseline();
    evaluate();
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, tcWorker, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

void tcUpdate(void)
{
    if (!g_notify) return;
    EnterCriticalSection(&g_tcs);
    g_snap = g_pending;
    LeaveCriticalSection(&g_tcs);
    evaluate();
}

const TcView *tcView(void) { return &g_view; }

void tcRecheck(void) { InterlockedExchange(&g_fresh, 1); if (g_wake) SetEvent(g_wake); }

void tcSaveBaseline(void)
{
    Baseline b;
    memset(&b, 0, sizeof b);
    b.version = 1;
    if (g_snap.cpu.state == CPU_OK) {
        b.has |= B_CPU;
        b.ncores = g_snap.cpu.ncores;
        memcpy(b.co, g_snap.cpu.co, sizeof b.co);
    }
    if (g_snap.mem.ok) { b.has |= B_MEM; b.mts = g_snap.mem.mts; }
    if (g_snap.gpu.ok) {
        b.has |= B_GPU;
        b.gpuHas = g_snap.gpu.has;
        b.volt = g_snap.gpu.volt;
        b.maxClk = g_snap.gpu.maxClk;
        b.power = g_snap.gpu.power;
        b.vram = g_snap.gpu.vram;
    }
    GetLocalTime(&b.when);
    g_base = b;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, TC_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"TuneBaseline", 0, REG_BINARY, (const BYTE *)&g_base, sizeof g_base);
        RegCloseKey(k);
    }
    evaluate();
}
/* 1.1.15: a GPU profile applied from Flux is the setup you chose: the saved GPU values follow it (only the keys it sets;
 * CPU and memory stay as saved), so the Volts tab does not show the tuning you applied as a change. UI thread. */
void tcGpuApplied(unsigned flags, int volt, int maxClk, int power, int vram)
{
    if (!flags) return;
    if (g_base.version != 1) { memset(&g_base, 0, sizeof g_base); g_base.version = 1; GetLocalTime(&g_base.when); }
    if (!(g_base.has & B_GPU)) g_base.gpuHas = 0;
    g_base.has |= B_GPU;
    g_base.gpuHas |= (int)flags;
    if (flags & GPU_VOLT) g_base.volt = volt;
    if (flags & GPU_CLK) g_base.maxClk = maxClk;
    if (flags & GPU_POWER) g_base.power = power;
    if (flags & GPU_VRAM) g_base.vram = vram;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, TC_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"TuneBaseline", 0, REG_BINARY, (const BYTE *)&g_base, sizeof g_base);
        RegCloseKey(k);
    }
    evaluate();
    tcRecheck();
}
