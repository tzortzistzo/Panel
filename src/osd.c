/* osd.c - Game Overlay: writes the overlay text into RTSS's shared memory "RTSSSharedMemoryV2" once a second, the way
 * the RTSS SDK sample (RTSSSharedMemorySample) and HWiNFO / AIDA64 do. Text uses RTSS's tags: <Cn=RRGGBB> colours,
 * <Sn=..> sizes, <An=..> alignment, <APP> the 3D API, <FR> framerate, <FT> frametime, <OBJ=offset> an embedded
 * object (here a frametime graph that RTSS fills from its own frame timing). */
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <strsafe.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "osd.h"
#include "fans.h"

/* the parts of RTSSSharedMemory.h (RTSS SDK) used here: v2 header fields up to dwBusy, and the OSD slot entry */
typedef struct {
    DWORD dwSignature, dwVersion;
    DWORD dwAppEntrySize, dwAppArrOffset, dwAppArrSize;
    DWORD dwOSDEntrySize, dwOSDArrOffset, dwOSDArrSize;
    DWORD dwOSDFrame;
    LONG dwBusy;                  /* v2.14+: bit 0 set while a client writes */
} RtssHead;
#define OSD_OFF_OSD     0         /* char szOSD[256] */
#define OSD_OFF_OWNER   256       /* char szOSDOwner[256] */
#define OSD_OFF_OSDEX   512       /* char szOSDEx[4096], v2.7+ */
#define OSD_OFF_BUFFER  4608      /* BYTE buffer[262144], v2.12+ */
#define RTSS_SIG        0x52545353u   /* 'RTSS' */
#define GRAPH_SIG       0x47523030u   /* 'GR00' */
#define GRAPH_FLAG_FRAMETIME 4
/* RTSS_SHARED_MEMORY_APP_ENTRY: DWORD dwProcessID; char szName[MAX_PATH]; DWORD dwFlags, dwTime0, dwTime1, dwFrames, dwFrameTime */
#define APP_OFF_TIME1     (4 + MAX_PATH + 8)
#define APP_OFF_FRAMETIME (4 + MAX_PATH + 16)
typedef struct { DWORD sig, size; LONG w, h, margin; DWORD flags; float mn, mx; DWORD count; } RtssGraph;

#define OWNER "Panel"
static BYTE *rtssMap(void);
static void rtssUnmap(void);
static SIZE_T g_memSize;             /* the mapped view's size: every array RTSS describes must fit inside it */
/* an array of n entries of esz bytes at off, of which Panel touches the first need bytes per entry: inside the view? */
static int rtssFits(DWORD off, DWORD esz, DWORD n, DWORD need)
{
    if (!g_memSize || esz < need || n == 0) return n == 0;
    unsigned long long end = (unsigned long long)off + (unsigned long long)esz * (n - 1) + need;
    return off >= sizeof(DWORD) * 4 && end <= g_memSize;
}

static CRITICAL_SECTION g_cs;
static CRITICAL_SECTION g_wcs;     /* held for a whole RTSS write, so osdStop's clear comes last */
static HANDLE g_wake;
static HWND g_notify;
static UINT g_msg;
static OsdCfg g_cfg;
static float g_cpu = NAN;
static OsdView g_view, g_ui;
static volatile LONG g_started, g_stopping;
static HANDLE g_thread;

/* software that overlaps with Panel, by process name */
static const struct { const wchar_t *exe, *name; int what; } kSoft[] = {
    { L"MSIAfterburner.exe", L"MSI Afterburner", CF_GPU | CF_OSD },
    { L"PrecisionX_x64.exe", L"EVGA Precision X1", CF_GPU | CF_OSD },
    { L"GPUTweakIII.exe", L"ASUS GPU Tweak III", CF_GPU | CF_OSD },
    { L"GPUTweakII.exe", L"ASUS GPU Tweak II", CF_GPU | CF_OSD },
    { L"TriXX.exe", L"Sapphire TriXX", CF_GPU },
    { L"OverdriveNTool.exe", L"OverdriveNTool", CF_GPU },
    { L"AORUS.exe", L"Gigabyte AORUS Engine", CF_GPU | CF_FANS },
    { L"GCC.exe", L"Gigabyte Control Center", CF_GPU | CF_FANS },
    { L"GigabyteControlCenter.exe", L"Gigabyte Control Center", CF_GPU | CF_FANS },
    { L"HWiNFO64.exe", L"HWiNFO", CF_OSD },
    { L"HWiNFO32.exe", L"HWiNFO", CF_OSD },
    { L"aida64.exe", L"AIDA64", CF_OSD },
    { L"CapFrameX.exe", L"CapFrameX", CF_OSD },
    { L"FanControl.exe", L"Fan Control", CF_FANS },
    { L"ArmouryCrate.exe", L"Armoury Crate", CF_FANS },
    { L"ArmouryCrate.Service.exe", L"Armoury Crate", CF_FANS },
    { L"iCUE.exe", L"Corsair iCUE", CF_AIO | CF_FANS },
    { L"NZXT CAM.exe", L"NZXT CAM", CF_AIO | CF_FANS | CF_OSD },
    { L"SignalRgb.exe", L"SignalRGB", CF_AIO },
    { L"OpenRGB.exe", L"OpenRGB", CF_AIO },
};

static void addCf(OsdView *v, const wchar_t *name, int what, int sure)
{
    for (int i = 0; i < v->ncf; i++)
        if (!lstrcmpiW(v->cf[i].name, name)) { v->cf[i].what |= what; v->cf[i].sure |= sure; return; }
    if (v->ncf >= OSD_MAXCF) return;
    lstrcpynW(v->cf[v->ncf].name, name, 40);
    v->cf[v->ncf].what = what;
    v->cf[v->ncf].sure = sure;
    v->ncf++;
}

static void scanProcs(OsdView *v)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (!lstrcmpiW(pe.szExeFile, L"RTSS.exe")) v->rtssProc = 1;
        if (!lstrcmpiW(pe.szExeFile, L"MSIAfterburner.exe")) v->afterburner = 1;
        for (unsigned i = 0; i < sizeof kSoft / sizeof kSoft[0]; i++)
            if (!lstrcmpiW(pe.szExeFile, kSoft[i].exe)) addCf(v, kSoft[i].name, kSoft[i].what, 0);
    }
    CloseHandle(snap);
}

/* other RTSS clients showing text now (by their slot owner name): a second overlay for certain */
static volatile LONG g_quiet;        /* RTSS runs and no 3D application is hooked: Panel may do slower background work */
static volatile LONG g_game;         /* RTSS reports a hooked 3D application right now */
static volatile LONG g_ftUs;         /* the most recently active 3D application's frametime (µs), from RTSS */
static volatile LONG g_gamePid;      /* that application's process id (0 = none) */
int osdQuiet(void) { return g_quiet != 0; }
int osdGame(void) { return g_game != 0; }

static void rtssOthers(OsdView *v)
{
    BYTE *p = rtssMap();
    if (p) {
        /* the 3D applications RTSS is drawing into: any of them means a game (or a 3D app) is running */
        const RtssHead *mh = (const RtssHead *)p;
        int apps = 0;
        if (mh->dwSignature == RTSS_SIG && mh->dwVersion >= 0x00020000 && mh->dwAppArrSize <= 1024 && mh->dwAppEntrySize >= 4 &&
            rtssFits(mh->dwAppArrOffset, mh->dwAppEntrySize, mh->dwAppArrSize, mh->dwAppEntrySize >= 4 + MAX_PATH + 6 * 4 ? 4 + MAX_PATH + 6 * 4 : 4))
        {
            DWORD best = 0, bestFt = 0, bestPid = 0;
            for (DWORD e = 0; e < mh->dwAppArrSize; e++) {
                const BYTE *ae = p + mh->dwAppArrOffset + e * mh->dwAppEntrySize;
                DWORD pid = *(const DWORD *)ae;
                if (!pid || pid == GetCurrentProcessId()) continue;
                apps++;
                /* dwProcessID, szName[MAX_PATH], dwFlags, dwTime0, dwTime1, dwFrames, dwFrameTime (µs) */
                if (mh->dwAppEntrySize >= 4 + MAX_PATH + 6 * 4) {
                    DWORD t1 = *(const DWORD *)(ae + APP_OFF_TIME1), ft = *(const DWORD *)(ae + APP_OFF_FRAMETIME);
                    if (t1 >= best && ft > 0 && ft < 1000000) { best = t1; bestFt = ft; bestPid = pid; }
                }
            }
            InterlockedExchange(&g_ftUs, (LONG)bestFt);
            InterlockedExchange(&g_gamePid, (LONG)bestPid);
        }
        v->apps3d = apps;
        InterlockedExchange(&g_quiet, apps == 0);
        InterlockedExchange(&g_game, apps != 0);
        const RtssHead *m = (const RtssHead *)p;
        if (m->dwSignature == RTSS_SIG && m->dwVersion >= 0x00020000 && m->dwOSDArrSize <= 64 &&
            m->dwOSDEntrySize >= (m->dwVersion >= 0x00020007 ? OSD_OFF_OSDEX + 4096 : OSD_OFF_OSDEX) &&
            rtssFits(m->dwOSDArrOffset, m->dwOSDEntrySize, m->dwOSDArrSize, m->dwOSDEntrySize))
            for (DWORD e = 0; e < m->dwOSDArrSize; e++) {
                const BYTE *en = p + m->dwOSDArrOffset + e * m->dwOSDEntrySize;
                char owner[64];
                memcpy(owner, en + OSD_OFF_OWNER, 63); owner[63] = 0;   /* bounded: RTSS's string may lack its 0 */
                if (!owner[0] || !strcmp(owner, OWNER)) continue;
                int shows = en[OSD_OFF_OSD] != 0 || (m->dwVersion >= 0x00020007 && en[OSD_OFF_OSDEX] != 0);
                if (!shows) continue;
                wchar_t w[64];
                MultiByteToWideChar(CP_ACP, 0, owner, -1, w, 64);
                /* Afterburner registers as "RTSSHooksLoader"-style ids in some versions: name it by what is running */
                addCf(v, v->afterburner && (strstr(owner, "MSI") || strstr(owner, "Afterburner") || e == 0) ? L"MSI Afterburner" : w, CF_OSD, 1);
            }
    }
}

/* RTSS starts hidden in the tray, and a second start does nothing: find its window and show it */
typedef struct { DWORD pid; HWND found; } RtssFind;
static BOOL CALLBACK findRtssWnd(HWND h, LPARAM lp)
{
    RtssFind *f = (RtssFind *)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || GetWindow(h, GW_OWNER)) return TRUE;
    wchar_t t[128];
    GetWindowTextW(h, t, 128);
    if (wcsstr(t, L"RivaTuner") || wcsstr(t, L"RTSS")) { f->found = h; return FALSE; }
    if (!f->found && t[0]) f->found = h;         /* any titled top-level window of RTSS.exe */
    return TRUE;
}

static DWORD rtssPid(wchar_t *path, DWORD cap)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !pid; ok = Process32NextW(snap, &pe))
        if (!lstrcmpiW(pe.szExeFile, L"RTSS.exe")) pid = pe.th32ProcessID;
    CloseHandle(snap);
    if (pid && path) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        path[0] = 0;
        if (p) { DWORD n = cap; if (!QueryFullProcessImageNameW(p, 0, path, &n)) path[0] = 0; CloseHandle(p); }
    }
    return pid;
}

static int showRtss(DWORD pid)
{
    RtssFind f = { pid, NULL };
    EnumWindows(findRtssWnd, (LPARAM)&f);
    if (!f.found) return 0;
    ShowWindow(f.found, IsIconic(f.found) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(f.found);
    return 1;
}

static int findRtssExe(wchar_t *path)
{
    static const wchar_t *const dirs[] = { L"%ProgramFiles(x86)%\\RivaTuner Statistics Server\\RTSS.exe",
                                           L"%ProgramFiles%\\RivaTuner Statistics Server\\RTSS.exe",
                                           L"%ProgramFiles(x86)%\\MSI Afterburner\\RivaTuner Statistics Server\\RTSS.exe" };
    for (unsigned i = 0; i < sizeof dirs / sizeof dirs[0]; i++)
        if (ExpandEnvironmentStringsW(dirs[i], path, MAX_PATH) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return 1;
    /* the install folder RTSS's installer records */
    HKEY k;
    static const wchar_t *const keys[] = { L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RTSS",
                                           L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\RTSS" };
    for (unsigned i = 0; i < 2; i++)
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keys[i], 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            wchar_t d[MAX_PATH];
            DWORD sz = sizeof d, ty = 0;
            int ok = RegQueryValueExW(k, L"InstallLocation", NULL, &ty, (BYTE *)d, &sz) == ERROR_SUCCESS && ty == REG_SZ;
            RegCloseKey(k);
            if (ok) {
                d[MAX_PATH - 1] = 0;
                int n = lstrlenW(d);
                if (n && d[n - 1] == L'\\') d[n - 1] = 0;
                if (FAILED(StringCchPrintfW(path, MAX_PATH, L"%s\\RTSS.exe", d))) continue;
                if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return 1;
            }
        }
    return 0;
}

static DWORD WINAPI launchThread(LPVOID unused)
{
    (void)unused;
    wchar_t path[MAX_PATH];
    DWORD pid = rtssPid(NULL, 0);
    if (!pid) {
        if (!findRtssExe(path)) {
            MessageBoxW(NULL, L"RTSS was not found in Program Files (x86)\\RivaTuner Statistics Server. "
                              L"Start it from the Start menu, or install it from guru3d.com.", L"Alfred", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if ((INT_PTR)ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL) <= 32) return 0;
        for (int i = 0; i < 30 && !(pid = rtssPid(NULL, 0)); i++) Sleep(100);
    }
    /* its window: right away if it was running, after it has started otherwise */
    for (int i = 0; i < 30 && pid; i++) { if (showRtss(pid)) return 1; Sleep(100); }
    MessageBoxW(NULL, L"RTSS is running in the tray: click its icon next to the clock to open its settings.",
                L"Alfred", MB_OK | MB_ICONINFORMATION);
    return 0;
}

int osdStartRtss(void)
{
    HANDLE h = CreateThread(NULL, 0, launchThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    return 1;
}

/* RTSS's shared memory, mapped once and kept: dropped when RTSS marks it dead (0xDEAD) or exits */
static HANDLE g_map;
static BYTE *g_mem;
static BYTE *rtssMap(void)
{
    if (g_mem && ((RtssHead *)g_mem)->dwSignature == RTSS_SIG) return g_mem;
    if (g_mem) { UnmapViewOfFile(g_mem); g_mem = NULL; }
    if (g_map) { CloseHandle(g_map); g_map = NULL; }
    g_map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, L"RTSSSharedMemoryV2");
    if (!g_map) return NULL;
    g_mem = (BYTE *)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!g_mem) { CloseHandle(g_map); g_map = NULL; return NULL; }
    MEMORY_BASIC_INFORMATION mi;
    g_memSize = VirtualQuery(g_mem, &mi, sizeof mi) ? mi.RegionSize : 0;
    if (g_memSize < sizeof(RtssHead)) { rtssUnmap(); return NULL; }
    return g_mem;
}
static void rtssUnmap(void)
{
    if (g_mem) UnmapViewOfFile(g_mem);
    if (g_map) CloseHandle(g_map);
    g_mem = NULL; g_map = NULL; g_memSize = 0;
}

/* text == NULL frees Panel's slot. Returns RT_* and the slot / version used. Called on the worker thread only
 * (and by osdStop after the worker stopped writing). */
static int rtssWrite(const char *text, const void *obj, DWORD objSize, int *slotOut, unsigned *verOut)
{
    BYTE *p = rtssMap();
    if (!p) return RT_NONE;
    RtssHead *m = (RtssHead *)p;
    int r = RT_NONE;
    if (m->dwSignature == RTSS_SIG && m->dwVersion >= 0x00020000 && m->dwOSDArrSize > 1 && m->dwOSDArrSize <= 64 &&
        m->dwOSDEntrySize >= (m->dwVersion >= 0x00020007 ? OSD_OFF_OSDEX + 4096 : OSD_OFF_OSDEX) &&   /* szOSDEx[4096] is written below */
        rtssFits(m->dwOSDArrOffset, m->dwOSDEntrySize, m->dwOSDArrSize, m->dwOSDEntrySize)) {
        DWORD ver = m->dwVersion;
        *verOut = ver;
        int busy = ver >= 0x0002000E;
        int locked = 0;
        if (busy)
            for (int i = 0; i < 50 && !locked; i++) {
                if (!InterlockedBitTestAndSet(&m->dwBusy, 0)) locked = 1;
                else Sleep(1);
            }
        if (!busy || locked) {
            r = text ? RT_FULL : RT_OK;
            /* 1st pass: our slot from before; 2nd: the first free one. Slot 0 stays for the primary client. */
            for (int pass = 0; pass < 2 && (r == RT_FULL || !text); pass++)
                for (DWORD e = 1; e < m->dwOSDArrSize; e++) {
                    BYTE *en = p + m->dwOSDArrOffset + e * m->dwOSDEntrySize;
                    char *owner = (char *)en + OSD_OFF_OWNER;
                    if (!text) {
                        if (!strncmp(owner, OWNER, 256)) { memset(en + OSD_OFF_OSD, 0, 256); if (ver >= 0x00020007) memset(en + OSD_OFF_OSDEX, 0, 4096); owner[0] = 0; }
                        continue;
                    }
                    if (pass == 1 && owner[0]) continue;
                    if (pass == 0 && strncmp(owner, OWNER, 256)) continue;
                    if (pass == 1) lstrcpynA(owner, OWNER, 256);
                    if (ver >= 0x0002000C && obj && objSize && m->dwOSDEntrySize >= OSD_OFF_BUFFER + objSize)
                        memcpy(en + OSD_OFF_BUFFER, obj, objSize);
                    if (ver >= 0x00020007) lstrcpynA((char *)en + OSD_OFF_OSDEX, text, 4096);
                    else lstrcpynA((char *)en + OSD_OFF_OSD, text, 256);
                    *slotOut = (int)e;
                    r = RT_OK;
                    break;
                }
            m->dwOSDFrame++;                 /* RTSS redraws the OSD */
            if (locked) InterlockedBitTestAndReset(&m->dwBusy, 0);
        } else r = RT_FULL;
    } else if (m->dwSignature == RTSS_SIG) r = RT_OLD;
    return r;
}

/* RTSS's ANSI text: one line per row; the colours of the Afterburner layout this replaces */
static void build(char *s, size_t n, unsigned mk, const GpuOsd *g, float cpu, int withObj)
{
    char *o = s;
    size_t left = n;
#define ADD(...) do { int k_ = _snprintf(o, left, __VA_ARGS__); if (k_ > 0 && (size_t)k_ < left) { o += k_; left -= (size_t)k_; } } while (0)
    /* C0 green labels, C1 orange values, C2 blue CPU label, C3 pink API / Frametime, C4 white FPS; S1 small units */
    ADD("<C0=4CFF4C><C1=FF9A2E><C2=4CB4FF><C3=FF96B4><C4=FFFFFF><S0=-50><S1=50><A0=-5><A1=4>");
    unsigned gm = mk & ((1u << OI_GTEMP) | (1u << OI_GHOT) | (1u << OI_GUSE) | (1u << OI_GCLK) | (1u << OI_GPWR) | (1u << OI_GVOLT));
    if (gm && g->ok) {
        ADD("<C0>GPU<C><C1>");
        if (mk & (1u << OI_GTEMP) && g->has & GO_TEMP) ADD("\t<A0>%.0f<A><S1> \xB0" "C<S>", g->temp);
        if (mk & (1u << OI_GHOT) && g->has & GO_HOT) ADD("\t<A0>%.0f<A><S1> \xB0" "C<S>", g->hot);
        if (mk & (1u << OI_GUSE) && g->has & GO_USE) ADD("\t<A0>%.0f<A><S1> %%<S>", g->usage);
        if (mk & (1u << OI_GCLK) && g->has & GO_CLK) ADD("\t<A0>%d<A><S1> MHz<S>", g->clk);
        if (mk & (1u << OI_GPWR) && g->has & GO_PWR) ADD("\t<A0>%.1f<A><S1> W<S>", g->power);
        if (mk & (1u << OI_GVOLT) && g->has & GO_VOLT) ADD("\t<A0>%.3f<A><S1> V<S>", g->mv / 1000.0);
        ADD("<C>\n");
    }
    if (mk & (1u << OI_VRAM) && g->ok && g->has & GO_VRAM) ADD("<C0>MEM<C><C1>\t<A0>%d<A><S1> MHz<S><C>\n", g->vram);
    if (mk & (1u << OI_CPU) && !isnan(cpu)) ADD("<C2>CPU<C><C1>\t<A0>%.0f<A><S1> \xB0" "C<S><C>\n", cpu);
    if (mk & ((1u << OI_FPS) | (1u << OI_FT))) {
        ADD("<C3><APP><C><C4>");
        if (mk & (1u << OI_FPS)) ADD("\t<A0><FR><A><S1> FPS<S>");
        if (mk & (1u << OI_FT)) ADD("\t<A0><FT><A><S1> ms<S>");
        ADD("<C>\n");
    }
    if (withObj) ADD("<C3><S0>Frametime<S><C>\n<OBJ=00000000>\n");
#undef ADD
    while (o > s && o[-1] == '\n') *--o = 0;   /* no empty line at the end */
}

/* ---- the frametime graph, the way RTSS's own SDK sample (RTSSSharedMemorySample) and MSI Afterburner do it: the
 * object carries no data (count 0) and the FRAMETIME flag, and RTSS draws every frame itself in the game. Its range
 * is in microseconds (the sample uses 0-50000). The top follows the game: about 2.5x its frametime, in steady steps
 * (10 / 20 / 33 / 50 / 100 ms), changed only after 5 s in a new band, so the line does not jump. */
static DWORD makeGraph(BYTE *buf, float *topMs)
{
    static float band = 0;
    static int pending, pendBand;
    float ft = g_ftUs / 1000.0f;
    float want = ft <= 0 ? 33 : ft * 2.5f <= 10 ? 10 : ft * 2.5f <= 20 ? 20 : ft * 2.5f <= 33 ? 33 : ft * 2.5f <= 50 ? 50 : 100;
    if (band == 0) band = want;
    else if (want != band) {
        if (pendBand != (int)want) { pendBand = (int)want; pending = 0; }
        if (++pending >= 5) { band = want; pending = 0; }
    } else pending = 0;
    RtssGraph gr;
    memset(&gr, 0, sizeof gr);
    gr.sig = GRAPH_SIG;
    gr.size = sizeof gr;
    gr.w = -32;                      /* in characters, as the sample */
    gr.h = 30;                       /* in (zoomed) pixels */
    gr.margin = 1;
    gr.flags = GRAPH_FLAG_FRAMETIME;
    gr.mn = 0;
    gr.mx = band * 1000.0f;          /* microseconds */
    gr.count = 0;
    memcpy(buf, &gr, sizeof gr);
    *topMs = band;
    return sizeof gr;
}

static DWORD WINAPI osdWorker(LPVOID unused)
{
    (void)unused;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    int had = 0, woke = 1;
    int writes = 0;
    static char text[4096];
    static BYTE grBuf[sizeof(RtssGraph)];
    int graphOn = 0;
    ULONGLONG nextFull = 0;
    static OsdView v;
    for (;;) {
        if (g_stopping) break;
        ULONGLONG now = GetTickCount64();
        OsdCfg c;
        float cpu;
        EnterCriticalSection(&g_cs);
        c = g_cfg;
        cpu = g_cpu;
        LeaveCriticalSection(&g_cs);

        if (woke || now >= nextFull) {               /* the full update, once a second */
            nextFull = now + 1000;
            memset(&v, 0, sizeof v);
            v.ok = 1;
            v.cpu = cpu;
            v.slot = -1;
            GpuOsd g;
            gpuOsdRead(&g);
            v.gpuOk = g.ok; v.gHas = g.has;
            v.gTemp = g.temp; v.gHot = g.hot; v.gUse = g.usage; v.gPwr = g.power;
            v.gClk = g.clk; v.gVram = g.vram; v.gMv = g.mv;
            /* other software: a process list every 3 s (kept in between) */
            static OsdView last;
            static unsigned tick;
            if (tick++ % 3 == 0) {
                scanProcs(&v);
                InterlockedExchange(&g_quiet, 0);    /* unknown until RTSS answers: no RTSS, no background refresh */
                InterlockedExchange(&g_game, 0);
                EnterCriticalSection(&g_wcs);
                if (!g_stopping) rtssOthers(&v);
                LeaveCriticalSection(&g_wcs);
                last = v;
            }
            else { v.rtssProc = last.rtssProc; v.afterburner = last.afterburner; v.ncf = last.ncf; v.apps3d = last.apps3d; memcpy(v.cf, last.cf, sizeof v.cf); }
            if (c.on && c.mask) {
                graphOn = (c.mask & (1u << OI_GRAPH)) != 0;
                build(text, sizeof text, c.mask, &g, cpu, graphOn);
                float top = 0;
                DWORD gsz = graphOn ? makeGraph(grBuf, &top) : 0;
                v.graphMax = top;
                EnterCriticalSection(&g_wcs);
                v.rtss = g_stopping ? RT_OFF : rtssWrite(text, graphOn ? grBuf : NULL, gsz, &v.slot, &v.ver);
                LeaveCriticalSection(&g_wcs);
                if (v.rtss == RT_OK) { had = 1; writes++; }
            } else {
                v.rtss = RT_OFF;
                if (had) {
                    int s; unsigned ver;
                    EnterCriticalSection(&g_wcs);
                    if (!g_stopping) rtssWrite(NULL, NULL, 0, &s, &ver);
                    LeaveCriticalSection(&g_wcs);
                    had = 0;
                }
            }
            v.writes = writes;
            v.ftMs = g_ftUs / 1000.0f;
            EnterCriticalSection(&g_cs);
            g_view = v;
            LeaveCriticalSection(&g_cs);
            if (g_notify) PostMessageW(g_notify, g_msg, 0, 0);
        }

        woke = WaitForSingleObject(g_wake, (DWORD)(nextFull > now ? (nextFull - now > 1000 ? 1000 : nextFull - now) : 1)) == WAIT_OBJECT_0;
    }
    return 0;
}

void osdStart(HWND notify, UINT msg)
{
    if (InterlockedExchange(&g_started, 1)) return;
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_wcs);
    g_notify = notify;
    g_msg = msg;
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, osdWorker, NULL, 0, NULL);
}

void osdSetCfg(const OsdCfg *c)
{
    if (!g_started) return;
    EnterCriticalSection(&g_cs);
    g_cfg = *c;
    g_cfg.mask &= OI_ALL;
    LeaveCriticalSection(&g_cs);
    SetEvent(g_wake);
}

void osdSetCpu(float t)
{
    if (!g_started) return;
    EnterCriticalSection(&g_cs);
    g_cpu = t;
    LeaveCriticalSection(&g_cs);
}

void osdUpdate(void)
{
    if (!g_started) return;
    EnterCriticalSection(&g_cs);
    g_ui = g_view;
    LeaveCriticalSection(&g_cs);
}

const OsdView *osdView(void) { return &g_ui; }

void osdStop(void)
{
    if (!g_started) return;
    InterlockedExchange(&g_stopping, 1);
    if (g_thread) {                           /* the worker ends its loop: wake it and wait (it finishes in well under a second) */
        SetEvent(g_wake);
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    int s;
    unsigned ver;
    EnterCriticalSection(&g_wcs);             /* the worker may not map or write any more */
    rtssWrite(NULL, NULL, 0, &s, &ver);       /* the overlay goes with Panel */
    rtssUnmap();
    LeaveCriticalSection(&g_wcs);
}
