/* gputune.c - the "9070XT" tab: keeps the Radeon's tuning (voltage offset, power limit, core clocks, VRAM clock, TDC)
 * at the saved profile, in place of MSI Afterburner, with 5 profile slots. Writes go only through tunegpu.c's
 * gpuTuneApply (ADL Overdrive8, as Afterburner does). Apply at startup is off until the user turns it on.
 * Safety: an "applying" marker in HKCU\Software\TitanControl\GpuTune is set before every write and cleared after 60 s
 * of stable values (or on a clean exit).
 * 1.1.22 (the user's choice): a crash does not drop the tuning. Values back at stock on their own (a driver reset) are
 * written again 10 s later, the profile as it was last applied; a start after a crash applies at startup as usual. Only a
 * loop stops it: 3 driver resets within 15 minutes, or 3 starts in a row after a crash, and then Apply is needed.
 * Enforcement polls with Get calls only every 2.5 s, re-applies at most 3 times a minute, and stops while
 * MSIAfterburner.exe runs. */
#include <windows.h>
#include <tlhelp32.h>
#include <string.h>
#include "tune.h"
#include "fans.h"
#include "osd.h"

#define GT_KEY      L"Software\\TitanControl\\GpuTune"
#define POLL_MS     2500
#define STABLE_MS   60000
#define MAX_REAPPLY 3

static CRITICAL_SECTION g_cs;
static CRITICAL_SECTION g_wcs;     /* held for a whole write (marker + setters) */
static HANDLE g_wake;
static HWND g_notify;
static UINT g_msg;
static GtView g_view;
static GtProfile g_prof;
static volatile LONG g_reqApply, g_reqReset, g_reqResume, g_started;
static int g_delayS, g_delayed;
static volatile LONG g_stopping;    /* exit: no more writes or markers */
static volatile LONG g_wrote;
static volatile LONG g_visible;     /* the GPU tab is on screen */       /* this session wrote (the marker is ours to clear on exit) */

/* safe defaults: nothing set, nothing applied at startup. A profile holds only the keys the user changed (mask);
 * Apply writes those and leaves every other setting as the driver has it. */
static void defaults(GtProfile *p)
{
    memset(p, 0, sizeof *p);
    p->version = GTPROF_VERSION;
    p->size = sizeof *p;
}

static int sane(const GtValues *v)
{
    for (int k = 0; k < GK_N; k++) if (v->val[k] < -100000 || v->val[k] > 100000) return 0;
    return !(v->mask & ~((1u << GK_N) - 1));
}

typedef struct { unsigned version, size; int volt, power, atStartup; } GtProfileV1;   /* the first Panel versions */

static void loadProfile(GtProfile *p)
{
    defaults(p);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    static GtProfile t;
    DWORD sz = sizeof t, ty = 0;
    if (RegQueryValueExW(k, L"Profile2", NULL, &ty, (BYTE *)&t, &sz) == ERROR_SUCCESS && ty == REG_BINARY && sz == sizeof t &&
        (t.version == GTPROF_VERSION || t.version == 2) && t.size == sizeof t && sane(&t.cur) && t.slot >= 0 && t.slot < GT_SLOTS) {
        int ok = 1;
        for (int i = 0; i < GT_SLOTS; i++) if (!sane(&t.slots[i])) ok = 0;
        if (ok && t.version == 2) {
            /* v2 filled every key from the card's values (and could hold a wrong VRAM value): keep voltage and power only */
            const unsigned vp = (1u << GK_VOLT) | (1u << GK_POWER);
            t.cur.mask &= vp;
            for (int i = 0; i < GT_SLOTS; i++) t.slots[i].mask &= vp;
            t.version = GTPROF_VERSION;
        }
        if (ok) *p = t;
    } else {
        /* the old profile: its voltage and power, kept, but no longer applied at startup by itself */
        GtProfileV1 o;
        sz = sizeof o;
        if (RegQueryValueExW(k, L"Profile", NULL, &ty, (BYTE *)&o, &sz) == ERROR_SUCCESS && ty == REG_BINARY && sz == sizeof o &&
            o.version == 1 && o.size == sizeof o && o.volt >= -500 && o.volt <= 500 && o.power >= -100 && o.power <= 100) {
            p->cur.val[GK_VOLT] = o.volt;
            p->cur.val[GK_POWER] = o.power;
            p->cur.mask = (1u << GK_VOLT) | (1u << GK_POWER);
        }
    }
    RegCloseKey(k);
}

static void saveProfile(const GtProfile *p)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, L"Profile2", 0, REG_BINARY, (const BYTE *)p, sizeof *p);
    RegCloseKey(k);
}

static void markerSet(int on)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (on) { DWORD v = 1; RegSetValueExW(k, L"Applying", 0, REG_DWORD, (const BYTE *)&v, sizeof v); }
    else RegDeleteValueW(k, L"Applying");
    RegCloseKey(k);
}

static DWORD regDw(const wchar_t *name)
{
    HKEY k;
    DWORD v = 0, sz = sizeof v, ty = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExW(k, name, NULL, &ty, (BYTE *)&v, &sz) != ERROR_SUCCESS || ty != REG_DWORD) v = 0;
    RegCloseKey(k);
    return v;
}
static void regDwSet(const wchar_t *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
    RegCloseKey(k);
}

static int markerGet(void)
{
    HKEY k;
    DWORD v = 0, sz = sizeof v, ty = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GT_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExW(k, L"Applying", NULL, &ty, (BYTE *)&v, &sz) != ERROR_SUCCESS || ty != REG_DWORD) v = 0;
    RegCloseKey(k);
    return v != 0;
}

static int afterburnerRunning(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    int found = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        if (!lstrcmpiW(pe.szExeFile, L"MSIAfterburner.exe")) found = 1;
    CloseHandle(snap);
    return found;
}

static unsigned hasMask(const GpuTune *t)
{
    unsigned m = 0;
    for (int k = 0; k < GK_N; k++) if (t->has[k]) m |= 1u << k;
    return m;
}

static int clampTo(int v, int lo, int hi)
{
    if (hi <= lo) return v;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

/* the profile clamped to the card's ranges, only the keys the card has */
static GtValues target(const GtValues *p, const GpuTune *t)
{
    GtValues v = *p;
    v.mask &= hasMask(t);
    for (int k = 0; k < GK_N; k++) if (v.mask & (1u << k)) v.val[k] = clampTo(v.val[k], t->min[k], t->max[k]);
    return v;
}

/* clocks may come back rounded to the driver's step; voltage, power and TDC must match exactly */
static int matches(const GtValues *a, const GpuTune *t)
{
    static const int tol[GK_N] = { 0, 0, 15, 15, 15, 0 };
    for (int k = 0; k < GK_N; k++) {
        if (!(a->mask & (1u << k)) || !t->has[k]) continue;
        int d = t->val[k] - a->val[k];
        if (d < -tol[k] || d > tol[k]) return 0;
    }
    return 1;
}

/* every kept key is at the card's default (needs the defaults) */
static int atStock(const GtValues *a, const GpuTune *t, int useCard)
{
    int any = 0;
    for (int k = 0; k < GK_N; k++) {
        if (!(a->mask & (1u << k)) || !t->has[k]) continue;
        if (!t->hasDef[k]) continue;              /* a key without a default says nothing either way */
        if ((useCard ? t->val[k] : a->val[k]) != t->def[k]) return 0;
        any = 1;
    }
    return any;
}

/* the write: marker first, then the setters, then the Fans tab re-writes its GPU curve if it holds one */
static int doWrite(const GtValues *v, int reset, ULONGLONG *wroteAt)
{
    EnterCriticalSection(&g_wcs);
    if (g_stopping) { LeaveCriticalSection(&g_wcs); return 0; }
    if (!reset) { markerSet(1); InterlockedExchange(&g_wrote, 1); }
    int ok = gpuTuneApply(v->val, v->mask, reset);
    LeaveCriticalSection(&g_wcs);
    *wroteAt = GetTickCount64();
    fanNudgeGpu();
    return ok;
}

static DWORD WINAPI gtWorker(LPVOID unused)
{
    (void)unused;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    GtProfile prof;
    EnterCriticalSection(&g_cs);
    prof = g_prof;
    LeaveCriticalSection(&g_cs);

    int crash = markerGet();                 /* left from a session that did not finish an apply (or marked by a crash) */
    /* 1.1.22: a crash no longer blocks the start-up apply; only 3 starts in a row after a crash do (a loop: the tuning may
     * take the PC down every time) */
    int crashStarts = crash ? regDw(L"CrashStarts") + 1 : 0;
    regDwSet(L"CrashStarts", (DWORD)crashStarts);
    int loop = crashStarts >= 3;
    GtValues av;                             /* the values being kept: the profile as it was when applied */
    memset(&av, 0, sizeof av);
    int armed = 0, state = loop ? GT_CRASH : GT_IDLE, external = 0, mismatch = 0, verify = 0, rejKey = -1, rejWant = 0, rejHave = 0;
    int startPending = !loop && prof.atStartup;
    int resets = 0;                          /* driver resets answered with a re-apply */
    ULONGLONG resetAt[3] = { 0 }, reapplyAt = 0;
    int held = state;                        /* 2.9.155: the state under GT_NA / GT_BLOCKED, back when that passes */
    ULONGLONG start = GetTickCount64(), wroteAt = 0, hist[MAX_REAPPLY] = { 0 };
    ULONGLONG waitUntil = start + (ULONGLONG)(g_delayed ? g_delayS : 0) * 1000;
    static GpuTune t;
    unsigned polls = 0;

    for (;;) {
        ULONGLONG now = GetTickCount64();
        /* 1.1.29: a session that has run 5 minutes is not a crash loop, whether or not it wrote anything (a start that found
         * the card already right never wrote, so the count never went back to 0 and three ordinary restarts tripped it) */
        if (crashStarts && now - start > 300000) { crashStarts = 0; regDwSet(L"CrashStarts", 0); }
        /* ADLX keeps its session's values: a fresh session shows changes made by Adrenalin or Afterburner. Opening one
         * takes a while under tunegpu.c's lock (the Fans loop does not wait for it: it keeps its last reading). Every
         * minute while the GPU tab is on screen (not while RTSS reports a game); every 2 minutes otherwise, but only when RTSS reports no 3D application
         * running (no RTSS: no background refresh, as Panel cannot tell whether a game runs); also on Apply, Reset and
         * the CPU/RAM tab's "Check now". */
        ++polls;
        if (g_visible ? polls % 24 == 0 && !osdGame() : polls % 48 == 0 && osdQuiet()) gpuRefresh();
        int ok = gpuTuneRead(&t) && hasMask(&t);
        EnterCriticalSection(&g_cs);
        prof = g_prof;
        LeaveCriticalSection(&g_cs);

        int ab = afterburnerRunning();
        GtValues pv = ok ? target(&prof.cur, &t) : prof.cur;
        if (!armed) av = pv;                     /* an edited profile takes effect on Apply, not by itself */
        int match = ok && av.mask && matches(&av, &t);

        if (InterlockedExchange(&g_reqResume, 0)) {
            if (armed || (prof.atStartup && state != GT_CRASH && held != GT_CRASH)) { startPending = 1; armed = 0; reapplyAt = 0; }
            waitUntil = now + (ULONGLONG)g_delayS * 1000;
        }
        int wantReset = InterlockedExchange(&g_reqReset, 0);
        int wantApply = InterlockedExchange(&g_reqApply, 0);

        /* 2.9.110: right after a write, a value the card did not take (e.g. a clock offset past what the driver allows) is
         * the card's answer, not an outside change: say so and stop, instead of re-writing it 3 times and pausing */
        if (ok && verify && !wantApply && !wantReset) {
            if (match) verify = 0;
            else if (now - wroteAt >= 2000) {
                verify = 0;
                rejKey = -1;
                for (int k = 0; k < GK_N && rejKey < 0; k++) {
                    if (!(av.mask & (1u << k)) || !t.has[k]) continue;
                    int d = t.val[k] - av.val[k];
                    if (d < -15 || d > 15 || ((k == GK_VOLT || k == GK_POWER) && d)) { rejKey = k; rejWant = av.val[k]; rejHave = t.val[k]; }
                }
                armed = 0; startPending = 0;
                state = GT_REJECTED;
                if (!g_stopping) markerSet(0);
            }
        }
        /* the card not answering for a moment, or Afterburner open: shown, then the state from before comes back (a crash
         * is not forgotten, and "Close MSI Afterburner" goes away once it is closed). Apply / Reset wait for it. */
        if (state != GT_NA && state != GT_BLOCKED) held = state;
        else if (ok && !ab) state = held;
        if (!ok || ab) {
            if (wantReset) InterlockedExchange(&g_reqReset, 1);
            if (wantApply) InterlockedExchange(&g_reqApply, 1);
        }
        if (!ok) state = GT_NA;
        else if (ab) state = held == GT_CRASH ? GT_CRASH : GT_BLOCKED;
        else if (wantReset) {
            /* only what Panel sets (the profile's keys, and what it applied last): other settings stay as they are */
            GtValues all;
            memset(&all, 0, sizeof all);
            all.mask = (prof.cur.mask | (armed ? av.mask : 0)) & hasMask(&t);
            armed = 0; startPending = 0;
            state = doWrite(&all, 1, &wroteAt) ? GT_IDLE : GT_ERROR;
        } else if (wantApply) {
            startPending = 0; external = 0; mismatch = 0; crash = 0; reapplyAt = 0;
            memset(hist, 0, sizeof hist);
            memset(resetAt, 0, sizeof resetAt);
            av = pv;
            if (doWrite(&av, 0, &wroteAt)) { armed = 1; state = GT_APPLIED; verify = 1; }
            else { armed = 0; state = GT_ERROR; }
        } else if (startPending) {
            if (now < waitUntil) state = GT_WAIT;
            else {
                startPending = 0;
                if (match) { armed = 1; state = GT_APPLIED; }
                else if (doWrite(&av, 0, &wroteAt)) { armed = 1; state = GT_APPLIED; verify = 1; }
                else state = GT_ERROR;
            }
        } else if (armed) {
            if (state == GT_BLOCKED) state = GT_APPLIED;       /* Afterburner closed: enforce again */
            mismatch = match ? 0 : mismatch + 1;
            if (reapplyAt) {                                   /* 1.1.22: after a driver reset, the profile again once the driver settled */
                if (match) reapplyAt = 0;
                else if (now >= reapplyAt) {
                    reapplyAt = 0; mismatch = 0;
                    state = doWrite(&av, 0, &wroteAt) ? GT_REAPPLIED : GT_ERROR;
                    if (state == GT_ERROR) armed = 0; else verify = 1;
                }
            } else if (mismatch >= 2 && now - wroteAt > 5000) { /* two polls in a row, not right after a write */
                if (!atStock(&av, &t, 0) && atStock(&av, &t, 1)) {
                    /* every key back to stock without us: a driver reset (TDR) after an unstable setting, or Adrenalin's reset.
                     * 1.1.22: the same profile again in 10 s (the user's choice), unless it is the 3rd reset in 15 minutes */
                    int n = 0;
                    for (int i = 0; i < 3; i++) if (resetAt[i] && now - resetAt[i] < 900000) n++;
                    for (int i = 0; i < 3; i++) if (!resetAt[i] || now - resetAt[i] >= 900000) { resetAt[i] = now; break; }
                    resets++;
                    if (n >= 2) {
                        armed = 0; state = GT_CRASH;
                        if (!g_stopping) markerSet(1);             /* a loop: no auto-apply at the next start either */
                        InterlockedExchange(&g_wrote, 0);
                    } else {
                        reapplyAt = now + 10000;
                        mismatch = 0;
                    }
                } else {
                    int n = 0;
                    for (int i = 0; i < MAX_REAPPLY; i++) if (hist[i] && now - hist[i] < 60000) n++;
                    if (n >= MAX_REAPPLY) { armed = 0; state = GT_PAUSED; }
                    else {
                        for (int i = 0; i < MAX_REAPPLY; i++) if (!hist[i] || now - hist[i] >= 60000) { hist[i] = now; break; }
                        external = 1;
                        state = doWrite(&av, 0, &wroteAt) ? GT_REAPPLIED : GT_ERROR;
                        if (state == GT_ERROR) armed = 0;
                        mismatch = 0;
                    }
                }
            }
        }
        /* the marker goes once the values stayed as written for a minute */
        if (wroteAt && now - wroteAt > STABLE_MS && (match || !armed) && state != GT_CRASH && !g_stopping) {
            markerSet(0); wroteAt = 0;
            if (crashStarts) { crashStarts = 0; regDwSet(L"CrashStarts", 0); }   /* 1.1.22: ran a minute fine: the loop count starts over */
        }

        static GtView v;
        memset(&v, 0, sizeof v);
        v.ok = 1;
        v.cur = t;
        v.prof = prof;
        v.state = state;
        v.afterburner = ab;
        v.matches = match;
        v.armed = armed;
        v.applied = av;
        v.lastExternal = external;
        v.rejKey = rejKey; v.rejWant = rejWant; v.rejHave = rejHave;
        v.resets = resets;
        v.resetWaitS = reapplyAt && reapplyAt > now ? (int)((reapplyAt - now + 999) / 1000) : 0;
        v.crashStarts = crashStarts;
        v.waitS = state == GT_WAIT ? (int)((waitUntil - now + 999) / 1000) : 0;
        for (int i = 0; i < MAX_REAPPLY; i++) if (hist[i] && now - hist[i] < 60000) v.reapplies++;
        EnterCriticalSection(&g_cs);
        g_view = v;
        LeaveCriticalSection(&g_cs);
        if (g_notify) PostMessageW(g_notify, g_msg, 1, 0);
        WaitForSingleObject(g_wake, state == GT_WAIT ? 1000 : POLL_MS);
    }
    return 0;
}

void gtStart(HWND notify, UINT msg, int startDelayed, int delayS)
{
    if (InterlockedExchange(&g_started, 1)) return;
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_wcs);
    loadProfile(&g_prof);
    g_view.prof = g_prof;
    g_notify = notify;
    g_msg = msg;
    g_delayed = startDelayed;
    g_delayS = delayS < 0 ? 0 : delayS > 300 ? 300 : delayS;
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE h = CreateThread(NULL, 0, gtWorker, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static GtView g_ui;                 /* the UI thread's copy */
void gtUpdate(void)
{
    if (!g_started) return;
    EnterCriticalSection(&g_cs);
    g_ui = g_view;
    LeaveCriticalSection(&g_cs);
}
const GtView *gtView(void) { return &g_ui; }

void gtSetProfile(const GtProfile *p)
{
    if (!g_started) return;
    GtProfile t = *p;
    t.version = GTPROF_VERSION;
    t.size = sizeof t;
    if (t.slot < 0 || t.slot >= GT_SLOTS) t.slot = 0;
    if (!sane(&t.cur)) return;
    EnterCriticalSection(&g_cs);
    g_prof = t;
    g_view.prof = t;
    LeaveCriticalSection(&g_cs);
    g_ui.prof = t;
    saveProfile(&t);
}

static void kick(volatile LONG *f) { if (!g_started) return; InterlockedExchange(f, 1); if (g_wake) SetEvent(g_wake); }
void gtApplyNow(void) { kick(&g_reqApply); }
void gtResetStock(void) { kick(&g_reqReset); }
void gtResumed(void) { kick(&g_reqResume); }
void gtMarkCrash(void) { markerSet(1); }
void gtSetVisible(int on) { InterlockedExchange(&g_visible, on ? 1 : 0); }

void gtStop(void)
{
    /* a clean exit is not a crash: clear our own marker, but keep one that stands for a crash */
    if (!g_started) return;
    InterlockedExchange(&g_stopping, 1);
    EnterCriticalSection(&g_wcs);      /* a write that was running has finished */
    LeaveCriticalSection(&g_wcs);
    EnterCriticalSection(&g_cs);
    int crash = g_view.state == GT_CRASH;
    LeaveCriticalSection(&g_cs);
    if (g_wrote && !crash) markerSet(0);
}