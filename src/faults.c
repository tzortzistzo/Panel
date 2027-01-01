/* faults.c (2.9.154): see faults.h */
#include <winsock2.h>
#include <windows.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <winioctl.h>
#include <mmsystem.h>
#include <ole2.h>
#include <oleauto.h>
#include <strsafe.h>
#include <immintrin.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "faults.h"
#include "pciwatch.h"
#include "tune.h"

#define KEY L"Software\\TitanControl"

static HWND g_nw;
static UINT g_nm;
static FaultFn g_raise;
static FaultRow g_row[FR_N];

/* ---------------------------------------------------------------- small registry helpers */
static ULONGLONG rget(const wchar_t *name, ULONGLONG def)
{
    HKEY k; ULONGLONG v = 0; DWORD t = 0, sz = sizeof v;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return def;
    LONG r = RegQueryValueExW(k, name, NULL, &t, (BYTE *)&v, &sz);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && t == REG_QWORD ? v : def;
}
static void rsetRaw(const wchar_t *name, DWORD type, const void *p, DWORD n)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, name, 0, type, (const BYTE *)p, n);
    RegCloseKey(k);
}
static void rset(const wchar_t *name, ULONGLONG v) { rsetRaw(name, REG_QWORD, &v, sizeof v); }

/* a condition that must hold for a while before it counts, reported once until it has been clear for a minute */
typedef struct { ULONGLONG since, clear; int told; } Hold;
static int hold(Hold *h, int cond, ULONGLONG ms)             /* 0 no, 1 just now, 2 still */
{
    ULONGLONG now = GetTickCount64();
    if (!cond) {
        h->since = 0;
        if (h->told) { if (!h->clear) h->clear = now; else if (now - h->clear > 60000) h->told = 0; }
        return 0;
    }
    h->clear = 0;
    if (!h->since) h->since = now;
    if (now - h->since < ms) return 0;
    if (h->told) return 2;
    h->told = 1;
    return 1;
}
static void raisef(int sev, const wchar_t *title, const wchar_t *why, const wchar_t *fmt, ...)
{
    wchar_t m[240];
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(m, ARRAYSIZE(m), fmt, a);
    va_end(a);
    if (g_raise) g_raise(sev, title, m, why);
}

/* ---------------------------------------------------------------- what is normal for this PC: the best value seen, kept.
 * Falling below it is a small fault worth a word (a BIOS that reset, a cable, a slot), whatever the hardware is. */
enum { B_MTS, B_GB, B_DIMMS, B_CPUS, B_REBAR, B_HZ, B_LAN, B_GSPD, B_LANES, B_N };
static const wchar_t *const kBase[B_N] = { L"FbMemMts", L"FbMemGB", L"FbDimms", L"FbCpus", L"FbRebar", L"FbHz", L"FbLan", L"FbGpuGen", L"FbGpuLanes" };
static int g_best[B_N], g_now[B_N], g_low[B_N];
static void baseLoad(void) { for (int i = 0; i < B_N; i++) g_best[i] = (int)rget(kBase[i], 0); }
static int below(int i, int v)                               /* v <= 0: not known, never a fault */
{
    if (v <= 0) return g_low[i];
    g_now[i] = v;
    if (v > g_best[i]) { g_best[i] = v; rset(kBase[i], (ULONGLONG)v); }
    return g_low[i] = v < g_best[i];
}

/* ---------------------------------------------------------------- slow readings (own thread) */
typedef struct { wchar_t name[80], cls[24]; ULONG code; wchar_t id[200]; } BadDev;
typedef struct {
    int first;
    PciLink gpu; int hasGpu;
    int rebarMB;                                             /* the GPU's largest memory window, MB; 0 unknown */
    int mts, dimms, gb, cpus, cores;
    int hz, hzW, hzH;
    int lanUp, lanMbit; wchar_t lan[80];
    int nbad; BadDev bad[12];
} Probe;
typedef struct { int st, sev; wchar_t text[200], why[300]; } CheckNote;    /* from the full check's thread */

static int gpuWindowMB(const wchar_t *inst)
{
    DEVINST d; LOG_CONF lc; ULONGLONG best = 0;
    if (CM_Locate_DevNodeW(&d, (wchar_t *)inst, 0) != CR_SUCCESS) return 0;
    if (CM_Get_First_Log_Conf(&lc, d, ALLOC_LOG_CONF) != CR_SUCCESS) return 0;
    static const RESOURCEID kinds[2] = { ResType_Mem, 7 /* ResType_MemLarge */ };
    for (int k = 0; k < 2; k++) {
        RES_DES rd = (RES_DES)lc, nx;
        int own = 0;
        while (CM_Get_Next_Res_Des(&nx, rd, kinds[k], NULL, 0) == CR_SUCCESS) {
            if (own) CM_Free_Res_Des_Handle(rd);
            rd = nx; own = 1;
            ULONG sz = 0;
            if (CM_Get_Res_Des_Data_Size(&sz, rd, 0) != CR_SUCCESS || sz < 40 || sz > 65536) continue;
            BYTE *b = malloc(sz);
            if (b && CM_Get_Res_Des_Data(rd, b, sz, 0) == CR_SUCCESS) {
                /* MEM_DES and MEM_LARGE_DES begin alike: count, type, allocated base, allocated end */
                ULONGLONG lo, hi;
                memcpy(&lo, b + 8, 8); memcpy(&hi, b + 16, 8);
                if (hi > lo && hi - lo + 1 > best) best = hi - lo + 1;
            }
            free(b);
        }
        if (own) CM_Free_Res_Des_Handle(rd);
    }
    CM_Free_Log_Conf_Handle(lc);
    return (int)(best >> 20);
}

static void probeLan(Probe *p)
{
    static ULONG (WINAPI *tab)(PMIB_IF_TABLE2 *); static VOID (WINAPI *fr)(PVOID); static int tried;
    if (!tried) {
        tried = 1;
        HMODULE m = LoadLibraryExW(L"iphlpapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) { tab = (void *)GetProcAddress(m, "GetIfTable2"); fr = (void *)GetProcAddress(m, "FreeMibTable"); }
    }
    PMIB_IF_TABLE2 t = NULL;
    if (!tab || !fr || tab(&t) != 0 || !t) return;
    for (ULONG i = 0; i < t->NumEntries; i++) {
        MIB_IF_ROW2 *r = &t->Table[i];
        if (r->Type != IF_TYPE_ETHERNET_CSMACD || !r->InterfaceAndOperStatusFlags.HardwareInterface ||
            !r->InterfaceAndOperStatusFlags.ConnectorPresent || r->OperStatus != IfOperStatusUp) continue;
        if (r->PhysicalMediumType != NdisPhysicalMedium802_3) continue;            /* cable only: no Wi-Fi, no Bluetooth */
        int mb = (int)(r->TransmitLinkSpeed / 1000000ull);
        if (mb > p->lanMbit) { p->lanMbit = mb; p->lanUp = 1; lstrcpynW(p->lan, r->Description, 80); }
    }
    fr(t);
}

static void probeDevices(Probe *p)
{
    HDEVINFO s = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (s == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA d;
    d.cbSize = sizeof d;
    for (DWORD i = 0; p->nbad < 12 && SetupDiEnumDeviceInfo(s, i, &d); i++) {
        ULONG st = 0, code = 0;
        if (CM_Get_DevNode_Status(&st, &code, d.DevInst, 0) != CR_SUCCESS || !(st & DN_HAS_PROBLEM)) continue;
        /* switched off by the user, unplugged, waiting for a restart: not faults */
        if (code == CM_PROB_DISABLED || code == CM_PROB_PHANTOM || code == CM_PROB_HELD_FOR_EJECT || code == CM_PROB_NEED_RESTART ||
            code == CM_PROB_WILL_BE_REMOVED || code == CM_PROB_DEVICE_NOT_THERE || code == 0) continue;
        BadDev *b = &p->bad[p->nbad];
        b->code = code;
        SetupDiGetDeviceInstanceIdW(s, &d, b->id, ARRAYSIZE(b->id), NULL);
        if (!SetupDiGetDeviceRegistryPropertyW(s, &d, SPDRP_FRIENDLYNAME, NULL, (BYTE *)b->name, sizeof b->name - 2, NULL) &&
            !SetupDiGetDeviceRegistryPropertyW(s, &d, SPDRP_DEVICEDESC, NULL, (BYTE *)b->name, sizeof b->name - 2, NULL)) lstrcpyW(b->name, L"An unknown device");
        SetupDiGetDeviceRegistryPropertyW(s, &d, SPDRP_CLASS, NULL, (BYTE *)b->cls, sizeof b->cls - 2, NULL);
        p->nbad++;
    }
    SetupDiDestroyDeviceInfoList(s);
}

static void countCores(Probe *p)
{
    DWORD n = 0;
    p->cpus = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    GetLogicalProcessorInformation(NULL, &n);
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION *b = n ? malloc(n) : NULL;
    if (b && GetLogicalProcessorInformation(b, &n))
        for (DWORD i = 0; i < n / sizeof *b; i++) if (b[i].Relationship == RelationProcessorCore) p->cores++;
    free(b);
}

static DWORD WINAPI probeThread(LPVOID unused)
{
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    Sleep(15000);                                            /* after start-up: drivers and Windows settled */
    int rebar = 0;
    MemState mem;
    memRead(&mem);                                           /* the BIOS's own table: it cannot change while Windows runs */
    for (int first = 1; ; first = 0) {
        Probe *p = calloc(1, sizeof *p);
        if (p) {
            p->first = first;
            p->hasGpu = pciGpuLink(&p->gpu) == 1;
            if (first && p->hasGpu) rebar = gpuWindowMB(p->gpu.inst);
            p->rebarMB = rebar;
            if (mem.ok) { p->mts = mem.mts; p->dimms = mem.dimms; }
            ULONGLONG kb = 0;
            if (GetPhysicallyInstalledSystemMemory(&kb)) p->gb = (int)((kb + 524288) >> 20);
            countCores(p);
            DEVMODEW dm;
            memset(&dm, 0, sizeof dm);
            dm.dmSize = sizeof dm;
            if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm)) { p->hz = (int)dm.dmDisplayFrequency; p->hzW = (int)dm.dmPelsWidth; p->hzH = (int)dm.dmPelsHeight; }
            {   /* 1.1.22: the fastest active screen, not only the main one (a second 75 Hz screen made main at times read as "480 -> 75") */
                DISPLAY_DEVICEW dd;
                for (DWORD di = 0; di < 16; di++) {
                    memset(&dd, 0, sizeof dd); dd.cb = sizeof dd;
                    if (!EnumDisplayDevicesW(NULL, di, &dd, 0)) break;
                    if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
                    DEVMODEW d2; memset(&d2, 0, sizeof d2); d2.dmSize = sizeof d2;
                    if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &d2) && (int)d2.dmDisplayFrequency > p->hz) {
                        p->hz = (int)d2.dmDisplayFrequency; p->hzW = (int)d2.dmPelsWidth; p->hzH = (int)d2.dmPelsHeight;
                    }
                }
            }
            probeLan(p);
            probeDevices(p);
            if (!PostMessageW(g_nw, g_nm, 0, (LPARAM)p)) free(p);
        }
        Sleep(60000);
    }
    return 0;
}

/* ---------------------------------------------------------------- the readings, judged (UI thread) */
static Probe g_p; static int g_pOk;
static int g_load;                                           /* the GPU is working: its link and clocks mean something */
static volatile LONG g_monGone;                              /* 1.1.22: monitors missing now (main.c's display watch) */
void faultMonitorsGone(int n) { InterlockedExchange(&g_monGone, n > 0 ? n : 0); }
static int g_ev[FR_N];
static float g_cpuT = NAN;
static ULONGLONG g_loadAt;
static int g_lanesLow, g_genLow;
static int g_devBad, g_wide, g_gpuLinkBad, g_gpuHeat, g_gpuSlow, g_gpuHotNow;

static void probeDone(Probe *p)
{
    static Hold hW, hHz, hLan;
    if (!g_pOk) baseLoad();
    /* the GPU's link: judged only while it works (it idles on a slower link by design) and seen twice in a row */
    int linkLow = p->hasGpu && g_load && p->gpu.curW > 0 && p->gpu.expectW > 0 && p->gpu.curW < p->gpu.expectW;
    if (hold(&hW, linkLow, 50000) == 1) {
        g_gpuLinkBad = 1;
        if (!g_lanesLow) raisef(2, L"The GPU is on fewer PCIe lanes",
               L"Why: the card and its slot can do more lanes than they are using while the card is working. The usual causes are a riser or a card that is not "
               L"fully seated, dirt on the contacts, or a slot or CPU socket contact that is failing. Power off, reseat the card and the riser, and look here again in a game.",
               L"%ls: PCIe x%d, should be x%d", p->gpu.name, p->gpu.curW, p->gpu.expectW);
    }
    if (p->hasGpu && g_load && p->gpu.curW >= p->gpu.expectW) g_gpuLinkBad = 0;
    g_wide = p->hasGpu && g_load ? p->gpu.curW : g_wide;
    if (p->hasGpu && g_load && p->gpu.curS > 0) {
        static Hold hS;
        int gh = hold(&hS, below(B_GSPD, p->gpu.curS), 110000);
        g_genLow = gh != 0;
        if (gh == 1)
            raisef(1, L"The GPU's PCIe link is slower than before", L"Why: in games this card used to run on a faster PCIe generation. A BIOS that went back to its defaults, a "
                   L"different slot setting or a riser that no longer holds the speed does this. If you set it yourself, press \"This is normal\".",
                   L"%ls: PCIe Gen%d in use, it used to be Gen%d", p->gpu.name, p->gpu.curS, g_best[B_GSPD]);
    }
    if (p->first) {
        if (below(B_REBAR, p->rebarMB > 0 ? (p->rebarMB > 256 ? 2 : 1) : 0))
            raisef(1, L"Resizable BAR is off", L"Why: it was on before, and it is worth a few percent in games. A BIOS update or Clear CMOS switches it off: BIOS, Resizable BAR (and Above 4G Decoding) on.",
                   L"Resizable BAR is off: the CPU sees only %d MB of the GPU's memory", p->rebarMB);
        int fewer = below(B_DIMMS, p->dimms), less = below(B_GB, p->gb);
        if (fewer || less)
            raisef(2, L"Some memory is missing", L"Why: this PC had more memory at an earlier start. A module that lost contact, a slot or the CPU's memory contacts: power off and reseat the modules.",
                   L"Memory: %d GB in %d module%ls, it used to be %d GB in %d", p->gb, p->dimms, p->dimms == 1 ? L"" : L"s", g_best[B_GB], g_best[B_DIMMS]);
        if (below(B_MTS, p->mts))
            raisef(1, L"The memory runs slower than before", L"Why: the memory profile (EXPO / XMP) is off or a slower one is in use. A BIOS update, Clear CMOS or a failed memory training puts it back to "
                   L"the standard speed without a word. If you chose this speed, press \"This is normal\".",
                   L"Memory at %d MT/s, it used to run at %d", p->mts, g_best[B_MTS]);
        if (below(B_CPUS, p->cpus))
            raisef(2, L"The CPU shows fewer cores", L"Why: Windows sees fewer processors than at an earlier start: a BIOS setting (SMT, core count) or, rarely, a failing core.",
                   L"CPU: %d threads, it used to be %d", p->cpus, g_best[B_CPUS]);
    }
    /* the screen: only outside games (they change the mode themselves), and (1.1.22) not while a monitor has gone: the display
     * watch in main.c says that one, and the refresh rate then is another screen's */
    if (!g_load && !g_monGone && p->hz > 1 && hold(&hHz, below(B_HZ, p->hz) && p->hz < g_best[B_HZ] * 3 / 4, 100000) == 1)
        raisef(1, L"The screen runs at a lower refresh rate", L"Why: a driver update or reset, or a different cable, often puts the screen back to 60 Hz. Windows Settings, System, Display, Advanced display.",
               L"The screen is at %d Hz, it used to be %d Hz", p->hz, g_best[B_HZ]);
    if (p->lanUp && hold(&hLan, below(B_LAN, p->lanMbit), 50000) == 1)
        raisef(1, L"The network cable links slower than before", L"Why: 100 Mbit on a gigabit port almost always means one broken pair in the cable, or a plug that isn't fully in. Try another cable or port.",
               L"%ls: %d Mbit/s, it used to be %d", p->lan, p->lanMbit, g_best[B_LAN]);
    /* devices Windows could not start */
    static wchar_t seen[24][200], sname[24][64]; static ULONG code[24]; static int ns;
    g_devBad = 0;
    for (int k = 0; k < ns; k++) {                       /* 2.9.157: over again (a driver went in, a replug): say so, and be ready to report it anew */
        int still = 0;
        for (int i = 0; i < p->nbad; i++) if (!lstrcmpiW(seen[k], p->bad[i].id)) still = 1;
        if (still || p->nbad >= (int)ARRAYSIZE(p->bad)) continue;
        raisef(0, L"", L"Why: Windows' Device Manager no longer shows a problem code for it.", L"%ls: the problem is gone", sname[k]);
        ns--;
        lstrcpynW(seen[k], seen[ns], 200); lstrcpynW(sname[k], sname[ns], 64); code[k] = code[ns];
        k--;
    }
    for (int i = 0; i < p->nbad; i++) {
        BadDev *b = &p->bad[i];
        int big = !lstrcmpiW(b->cls, L"Display") || !lstrcmpiW(b->cls, L"DiskDrive") || !lstrcmpiW(b->cls, L"SCSIAdapter") || !lstrcmpiW(b->cls, L"HDC") ||
                  !lstrcmpiW(b->cls, L"Net") || !lstrcmpiW(b->cls, L"USB");
        if (b->code != CM_PROB_FAILED_INSTALL && b->code != CM_PROB_NOT_CONFIGURED) g_devBad++;      /* no driver yet: said, not counted */
        int k = 0;
        while (k < ns && (lstrcmpiW(seen[k], b->id) || code[k] != b->code)) k++;
        if (k < ns) continue;
        if (ns < 24) { lstrcpynW(seen[ns], b->id, 200); lstrcpynW(sname[ns], b->name, 64); code[ns++] = b->code; }
        int nodrv = b->code == CM_PROB_FAILED_INSTALL || b->code == CM_PROB_NOT_CONFIGURED;
        raisef(nodrv ? 0 : big ? 2 : 1, L"A device is not working",
               nodrv ? L"Why: Windows has no driver for it. Normal right after installing Windows; the board maker's page has it."
               : b->code == CM_PROB_FAILED_POST_START ? L"Why: code 43: the device itself reported a problem to Windows. Seen with a failing device, a bad cable or connection, or a driver crash. Restart once; if it stays, reseat or swap it."
               : L"Why: Windows' Device Manager shows this device with a problem code. Restart once; if it stays, the driver, the connection or the device is at fault.",
               L"%ls: Windows reports problem code %lu", b->name, b->code);
    }
    g_p = *p;
    g_pOk = 1;
}

/* ---------------------------------------------------------------- fans: turning at all, and as fast as they used to.
 * For each fan or pump the speed per percent is learnt in steps of 10% (ten half-minutes of steady running each), then a
 * lasting drop of 18% or more is reported: dust, a cable in the blades, a bearing going, long before it stops. */
typedef struct { WORD v[11]; BYTE n[11]; BYTE pad; } FanLearn;
typedef struct {
    wchar_t name[40]; int used, spun, pctLast, cnt; float sum; FanLearn L; int lowN, slow, upN; Hold stop; ULONGLONG again;
} FanState;
static FanState g_fs[16];
static int g_stopped, g_nfans;
static wchar_t g_stopName[40];
static void fanKey(const wchar_t *name, wchar_t *k) { StringCchPrintfW(k, 60, L"FbFan_%ls", name); }

static void fanTick(const FaultFeed *f)
{
    g_stopped = 0; g_nfans = 0;
    for (int i = 0; i < f->nfan; i++) {
        const FaultFan *n = &f->fan[i];
        FanState *s = NULL;
        for (int k = 0; k < 16 && !s; k++) if (g_fs[k].used && !lstrcmpW(g_fs[k].name, n->name)) s = &g_fs[k];
        for (int k = 0; k < 16 && !s; k++) if (!g_fs[k].used) {
            wchar_t key[60]; HKEY h; DWORD t = 0, sz = sizeof(FanLearn);
            s = &g_fs[k]; s->used = 1; s->pctLast = -1;
            lstrcpynW(s->name, n->name, 40);
            fanKey(s->name, key);
            if (RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_QUERY_VALUE, &h) == ERROR_SUCCESS) {
                if (RegQueryValueExW(h, key, NULL, &t, (BYTE *)&s->L, &sz) != ERROR_SUCCESS || t != REG_BINARY || sz != sizeof(FanLearn)) memset(&s->L, 0, sizeof s->L);
                RegCloseKey(h);
            }
        }
        if (!s) continue;
        if (n->rpm > 0) { s->spun = 1; g_nfans++; }
        /* a pump must always turn; a fan when it is asked for at least a quarter speed, once it has turned */
        int stopped = n->rpm == 0 && (n->pump ? n->pct > 0 || s->spun : s->spun && n->pct >= 25);
        int h = hold(&s->stop, stopped, n->pump ? 6000 : 15000);
        ULONGLONG now = GetTickCount64();
        if (h) { g_stopped = 1; lstrcpynW(g_stopName, n->name, 40); }
        static int cool;                                 /* 2.9.162: a graphics card that is cool may only have lost the reading: said softly, the alarm when it gets warm */
        int gpu = !n->pump && !lstrcmpW(n->name, L"GPU fans"), warm = f->gHot >= 65;
        if (gpu && !stopped) cool = 0;
        if (gpu && h == 1 && !warm) {
            cool = 1;
            raisef(1, L"The GPU's fans report 0 rpm", L"Why: the driver says 0 rpm while they are asked to turn, and the card is cool. Look at them: if they turn, only the reading is lost, and a restart brings it back. If they stand still, don't play until it is clear why.",
                   L"%ls: the driver reports 0 rpm at %d%%", n->name, n->pct);
            continue;
        }
        if (gpu && cool && h == 2 && warm) { cool = 0; h = 1; }
        if (h == 1 || (h == 2 && n->pump && now > s->again)) {      /* a stopped pump: said again every minute */
            s->again = now + 60000;
            if (n->pump) raisef(2, L"THE PUMP HAS STOPPED", L"Why: the pump reports 0 rpm. Without it the CPU overheats within a minute or two of load. Save your work and shut down; check the pump's power and its cable.",
                                L"%ls: 0 rpm. Save your work and shut the PC down", n->name);
            else raisef(2, L"A fan has stopped", L"Why: it was turning, it is being asked to turn, and it reports 0 rpm: a cable in the blades, a plug that came loose or a fan that died.",
                        L"%ls: 0 rpm at %d%%", n->name, n->pct);
        }
        /* learning: half a minute at a steady percent, after ten seconds to settle */
        if (n->rpm <= 0 || n->pct < 25 || n->pct > 100) { s->cnt = 0; s->pctLast = -1; continue; }
        if (s->pctLast < 0 || abs(n->pct - s->pctLast) > 1) { s->pctLast = n->pct; s->cnt = 0; s->sum = 0; continue; }
        s->cnt++;
        if (s->cnt > 10) s->sum += (float)n->rpm / n->pct;
        if (s->cnt < 40) continue;
        float r = s->sum / 30 * 100;                         /* rpm per percent, x100 */
        int b = n->pct / 10;
        s->cnt = 0; s->sum = 0;
        if (r > 65000) continue;
        if (s->L.n[b] < 10) {
            s->L.v[b] = (WORD)((s->L.v[b] * s->L.n[b] + r) / (s->L.n[b] + 1));
            s->L.n[b]++;
            wchar_t key[60];
            fanKey(s->name, key);
            rsetRaw(key, REG_BINARY, &s->L, sizeof s->L);
            continue;
        }
        if (r > s->L.v[b] * 1.25f) {                         /* much faster than learnt: another fan is on it now. Learn that one */
            if (++s->upN >= 3) {
                wchar_t key[60];
                memset(&s->L, 0, sizeof s->L);
                s->upN = s->lowN = s->slow = 0;
                fanKey(s->name, key);
                rsetRaw(key, REG_BINARY, &s->L, sizeof s->L);
                raisef(0, L"", L"Why: at the same setting it turns much faster than the fan Flux knew here, so its usual speed is learnt again.", L"%ls: this looks like a different fan", s->name);
            }
            continue;
        }
        s->upN = 0;
        if (r < s->L.v[b] * 0.82f) s->lowN++; else { s->lowN = 0; s->slow = 0; }
        if (s->lowN == 5) {
            s->slow = 1;
            raisef(1, L"A fan turns slower than it used to", L"Why: at the same setting it reaches fewer rpm than when Flux learnt it: dust, something touching the blades, or a bearing that is wearing out. "
                   L"If you changed the fan, press \"This is normal\".",
                   L"%ls: %d rpm at %d%%, it used to be about %d", n->name, n->rpm, n->pct, (int)(s->L.v[b] * n->pct / 100));
        }
    }
}

/* ---------------------------------------------------------------- once a second */
static int g_ssdSt; static wchar_t g_ssdTxt[200];
static void ssdTick(const FaultFeed *f)
{
    static Hold hc[4], hs[4], hu[4];
    int st = f->nssd ? FS_NONE : FS_OK, any = 0;
    g_ssdTxt[0] = 0;
    for (int i = 0; i < f->nssd && i < 4; i++) {
        const FaultSsd *s = &f->ssd[i];
        if (!s->ok) continue;
        any = 1;
        wchar_t key[80], w[120];
        StringCchPrintfW(key, 80, L"FbMedia_%ls", s->name);
        ULONGLONG was = rget(key, (ULONGLONG)-1);
        int mine = FS_OK;
        const wchar_t *say = NULL;
        if (was == (ULONGLONG)-1) {
            rset(key, s->media);
            if (s->media) raisef(1, L"A drive has media errors on record", L"Why: the drive counts reads it could not correct. A few old ones can be harmless; from now on any new one is reported. Keep a backup.",
                                 L"%ls: %llu media errors in its life so far", s->name, s->media);
        } else if (s->media > was) {
            rset(key, s->media);
            raisef(2, L"A drive is losing data", L"Why: the drive found data it could not read back correctly. New media errors are the clearest sign of a failing SSD: back up what matters now, then replace it (warranty).",
                   L"%ls: %llu new media error%ls (%llu in all)", s->name, s->media - was, s->media - was == 1 ? L"" : L"s", s->media);
        } else if (s->media < was) rset(key, s->media);      /* another drive of the same model */
        if (s->media) { mine = FS_WARN; say = L"media errors on record"; }
        if (s->used >= 90) { mine = FS_WARN; say = L"near the end of its rated writes"; }
        if (hold(&hu[i], s->used >= 90, 0) == 1)
            raisef(1, L"A drive is nearly worn out", L"Why: the drive's own wear counter. At 100% it has written what the maker rated it for; many go on, but plan a replacement.", L"%ls: %d%% of its rated life used", s->name, s->used);
        if (s->spareMin > 0 && s->spare < s->spareMin) { mine = FS_BAD; say = L"spare blocks used up"; }
        if (hold(&hs[i], s->spareMin > 0 && s->spare < s->spareMin, 0) == 1)
            raisef(2, L"A drive is out of spare blocks", L"Why: an SSD replaces worn blocks from a reserve; this one's reserve is below the maker's limit. Back up now and replace it.",
                   L"%ls: %d%% spare left (limit %d%%)", s->name, s->spare, s->spareMin);
        int crit = s->crit & ~2;                             /* bit 1 is temperature: the heat counters watch that */
        if (crit) { mine = FS_BAD; say = crit & 8 ? L"READ-ONLY" : L"the drive reports a critical fault"; }
        if (hold(&hc[i], crit != 0, 0) == 1)
            raisef(2, L"A drive reports a critical fault", L"Why: the drive's own critical-warning flag. Back up what matters before anything else.",
                   L"%ls: %ls", s->name, crit & 8 ? L"it has gone read-only" : crit & 4 ? L"its reliability is degraded" : crit & 1 ? L"its spare space is low" : L"its backup power has failed");
        if (mine > st) st = mine;
        if (say) StringCchPrintfW(w, 120, L"%ls%ls: %ls", g_ssdTxt[0] ? L" \x00B7 " : L"", s->name, say);
        else StringCchPrintfW(w, 120, L"%ls%.18ls %d%% life left", g_ssdTxt[0] ? L" \x00B7 " : L"", s->name, s->used > 100 ? 0 : 100 - s->used);
        StringCchCatW(g_ssdTxt, ARRAYSIZE(g_ssdTxt), w);
    }
    if (!f->nssd) lstrcpyW(g_ssdTxt, L"No NVMe drives");
    else if (!any) lstrcpyW(g_ssdTxt, L"Reading the drives' own health data\x2026");
    g_ssdSt = st;
}

static void rowSet(int i, int st, const wchar_t *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(g_row[i].text, ARRAYSIZE(g_row[i].text), fmt, a);
    va_end(a);
    g_row[i].st = st;
}

void faultTick(const FaultFeed *f)
{
    static Hold hT, hH, hC, hL, hK, hHub;
    ULONGLONG now = GetTickCount64();
    g_cpuT = f->cpu;
    g_load = f->gpuOk && f->gUse >= 70 && (f->gPow < 0 || f->gPow >= 90);
    if (g_load) { if (!g_loadAt) g_loadAt = now; } else g_loadAt = 0;
    int steady = g_loadAt && now - g_loadAt > 20000;

    /* GPU */
    if (g_pOk && steady && f->gLanes > 0) {
        /* the driver's own lane count: compared only with itself, whatever unit it uses */
        int low = below(B_LANES, f->gLanes);
        int lh = hold(&hL, low, 30000);
        g_lanesLow = lh != 0;
        if (lh == 1 && !g_gpuLinkBad) {
            raisef(2, L"The GPU is on fewer PCIe lanes", L"Why: in games the driver used to report a wider PCIe link for this card. A riser or a card that is not fully seated is the usual cause: power off, reseat both, and check again.",
                   L"The GPU's PCIe link is narrower than it used to be (driver value %d, was %d)", f->gLanes, g_best[B_LANES]);
        }
    }
    int h = hold(&hT, steady && f->gThrT > 0, 60000);
    g_gpuHeat = h != 0;
    if (h == 1) raisef(1, L"The GPU slows itself down from heat", L"Why: the driver reports that a temperature limit (core, memory or power stages) is holding the card back. Dust, a slow fan curve, or thermal paste that has moved.",
                       L"GPU: limited by temperature for a minute (hotspot %.0f\x00B0, memory %.0f\x00B0)", isnan(f->gHot) ? 0 : f->gHot, isnan(f->gMem) ? 0 : f->gMem);
    h = hold(&hH, (!isnan(f->gHot) && f->gHot >= 105) || (!isnan(f->gMem) && f->gMem >= 104), 20000);
    g_gpuHotNow = h != 0;
    if (h == 1) raisef(2, L"The GPU is too hot", L"Why: near 110\x00B0 the card protects itself by slowing down, then by switching off. Check that every GPU fan turns and that the case gets air.",
                       L"GPU: hotspot %.0f\x00B0, memory %.0f\x00B0", isnan(f->gHot) ? 0 : f->gHot, isnan(f->gMem) ? 0 : f->gMem);
    static int clkBest;
    if (steady && f->gClk > clkBest) clkBest = f->gClk;
    h = hold(&hC, clkBest > 1500 && f->gUse >= 95 && f->gClk > 0 && f->gClk < clkBest * 2 / 5, 180000);
    g_gpuSlow = h != 0;
    if (h == 1) raisef(1, L"The GPU is stuck at a low clock", L"Why: it is fully busy but runs at a fraction of the clock it reached earlier. After a driver hiccup the card can stay in a low power state: a restart clears it. If it returns, look at the power cables.",
                       L"GPU: %d%% busy at only %d MHz (it reached %d)", f->gUse, f->gClk, clkBest);
    {
        if (g_gpuHotNow) rowSet(FR_GPU, FS_BAD, L"Too hot: hotspot %.0f\x00B0, memory %.0f\x00B0", f->gHot, f->gMem);
        else if (g_gpuLinkBad) rowSet(FR_GPU, FS_BAD, L"PCIe x%d, should be x%d: reseat the card and the riser", g_wide, g_p.gpu.expectW);
        else if (g_lanesLow) rowSet(FR_GPU, FS_BAD, L"The PCIe link is narrower than it used to be");
        else if (g_gpuHeat) rowSet(FR_GPU, FS_WARN, L"Slowing itself down from heat");
        else if (g_gpuSlow) rowSet(FR_GPU, FS_WARN, L"Busy, but stuck at a low clock");
        else if (g_low[B_REBAR]) rowSet(FR_GPU, FS_WARN, L"Resizable BAR is off: it was on before");
        else if (g_genLow) rowSet(FR_GPU, FS_WARN, L"PCIe Gen%d in games, it used to be Gen%d", g_now[B_GSPD], g_best[B_GSPD]);
        else if (g_ev[FR_GPU]) rowSet(FR_GPU, FS_WARN, L"%d driver reset%ls since start", g_ev[FR_GPU], g_ev[FR_GPU] == 1 ? L"" : L"s");
        else if (!g_pOk) rowSet(FR_GPU, FS_NONE, L"Checking\x2026");
        else if (!g_p.hasGpu) rowSet(FR_GPU, FS_NONE, L"No graphics card on PCIe");
        else {
            wchar_t lk[40], rb[40];
            if (g_wide > 0) StringCchPrintfW(lk, 40, L"PCIe x%d", g_wide); else lstrcpyW(lk, L"PCIe link is read in games");
            lstrcpyW(rb, g_p.rebarMB > 256 ? L" \x00B7 Resizable BAR on" : g_p.rebarMB > 0 ? L" \x00B7 Resizable BAR off" : L"");
            rowSet(FR_GPU, g_wide > 0 ? FS_OK : FS_NONE, L"%ls%ls \x00B7 no faults", lk, rb);
        }
    }

    /* CPU */
    h = hold(&hK, !isnan(f->cpu) && f->cpu >= 94, 30000);
    if (h == 1) raisef(2, L"The CPU is at its heat limit", L"Why: at 95\x00B0 a Ryzen slows itself down. Half a minute there means the cooling can't keep up: check that the pump and the radiator fans turn, then the cooler's contact and paste.",
                       L"CPU at %.0f\x00B0 for half a minute", f->cpu);
    if (h) rowSet(FR_CPU, FS_BAD, L"%.0f\x00B0: at its heat limit", f->cpu);
    else if (g_low[B_CPUS]) rowSet(FR_CPU, FS_BAD, L"%d threads, it used to be %d", g_now[B_CPUS], g_best[B_CPUS]);
    else if (g_ev[FR_CPU]) rowSet(FR_CPU, FS_WARN, L"%d error%ls or speed limit%ls reported since start", g_ev[FR_CPU], g_ev[FR_CPU] == 1 ? L"" : L"s", g_ev[FR_CPU] == 1 ? L"" : L"s");
    else if (!g_pOk) rowSet(FR_CPU, FS_NONE, L"Checking\x2026");
    else rowSet(FR_CPU, FS_OK, L"%d cores, %d threads \x00B7 no errors since start", g_p.cores, g_p.cpus);

    /* memory */
    if (g_low[B_DIMMS] || g_low[B_GB]) rowSet(FR_MEM, FS_BAD, L"%d GB in %d, it used to be %d GB in %d", g_now[B_GB], g_now[B_DIMMS], g_best[B_GB], g_best[B_DIMMS]);
    else if (g_low[B_MTS]) rowSet(FR_MEM, FS_WARN, L"%d MT/s, it used to run at %d: EXPO / XMP off?", g_now[B_MTS], g_best[B_MTS]);
    else if (g_ev[FR_MEM]) rowSet(FR_MEM, FS_WARN, L"%d memory error%ls corrected since start", g_ev[FR_MEM], g_ev[FR_MEM] == 1 ? L"" : L"s");
    else if (!g_pOk) rowSet(FR_MEM, FS_NONE, L"Checking\x2026");
    else if (g_p.mts) rowSet(FR_MEM, FS_OK, L"%d GB \x00B7 %d MT/s \x00B7 %d module%ls", g_p.gb, g_p.mts, g_p.dimms, g_p.dimms == 1 ? L"" : L"s");
    else rowSet(FR_MEM, FS_OK, L"%d GB", g_p.gb);

    /* drives */
    static int every;
    if (every++ % 10 == 0) ssdTick(f);
    if (g_ev[FR_DRIVE] && g_ssdSt < FS_BAD) rowSet(FR_DRIVE, FS_WARN, L"%d read / write problem%ls in Windows since start", g_ev[FR_DRIVE], g_ev[FR_DRIVE] == 1 ? L"" : L"s");
    else rowSet(FR_DRIVE, g_ssdSt, L"%ls", g_ssdTxt);

    /* fans, pump, hub */
    fanTick(f);
    h = hold(&hHub, f->hub == 0, 30000);
    if (h == 1) raisef(2, L"The AIO hub stopped answering", L"Why: Flux can't reach the iCUE LINK hub, so it no longer sets or sees the pump. The hub then runs on its own. A loose USB plug on the board or the hub is the usual cause.",
                       L"The iCUE LINK hub has not answered for half a minute");
    int slow = 0; const wchar_t *sn = NULL;
    for (int i = 0; i < 16; i++) if (g_fs[i].used && g_fs[i].slow) { slow++; sn = g_fs[i].name; }
    if (g_stopped) rowSet(FR_FANS, FS_BAD, L"%ls: stopped", g_stopName);
    else if (h) rowSet(FR_FANS, FS_BAD, L"The AIO hub does not answer");
    else if (slow) rowSet(FR_FANS, FS_WARN, L"%ls turns slower than it used to", sn);
    else if (!g_nfans) rowSet(FR_FANS, FS_NONE, L"Reading\x2026");
    else rowSet(FR_FANS, FS_OK, L"%d turning, at their usual speed", g_nfans);

    /* screen, network, devices */
    int hzLow = g_low[B_HZ] && g_now[B_HZ] < g_best[B_HZ] * 3 / 4;
    if (!g_pOk) rowSet(FR_SYS, FS_NONE, L"Checking\x2026");
    else if (g_devBad) rowSet(FR_SYS, FS_WARN, L"%d device%ls with a problem (the log says which)", g_devBad, g_devBad == 1 ? L"" : L"s");
    else if (g_low[B_LAN]) rowSet(FR_SYS, FS_WARN, L"Network cable at %d Mbit/s, it used to be %d", g_now[B_LAN], g_best[B_LAN]);
    else if (hzLow) rowSet(FR_SYS, FS_WARN, L"Screen at %d Hz, it used to be %d", g_now[B_HZ], g_best[B_HZ]);
    else {
        wchar_t a[40] = L"", b[40] = L"";
        if (g_p.hz > 1) StringCchPrintfW(a, 40, L"%d Hz \x00B7 ", g_p.hz);
        if (g_p.lanUp) StringCchPrintfW(b, 40, L"cable %d Mbit/s \x00B7 ", g_p.lanMbit);
        rowSet(FR_SYS, FS_OK, L"%ls%lsevery device working", a, b);
    }
}

const FaultRow *faultRow(int i) { return &g_row[i]; }
void faultEvent(int row, int n) { if (row >= 0 && row < FR_N) g_ev[row] += n; }
void faultEventsClear(void) { memset(g_ev, 0, sizeof g_ev); }

int faultWorst(wchar_t *msg, int n)
{
    static const wchar_t *const nm[FR_N] = { L"GPU", L"CPU", L"Memory", L"Drive", L"Fans", L"System" };
    int w = 0;
    for (int i = 0; i < FR_N; i++) if (g_row[i].st > w) w = g_row[i].st;
    if (w >= FS_WARN && msg) for (int i = 0; i < FR_N; i++) if (g_row[i].st == w) { StringCchPrintfW(msg, n, L"%ls: %ls", nm[i], g_row[i].text); break; }
    return w;
}

int faultCanAccept(void)
{
    for (int i = 0; i < B_N; i++) if (g_low[i] && (i != B_HZ || g_now[i] < g_best[i] * 3 / 4)) return 1;
    for (int i = 0; i < 16; i++) if (g_fs[i].used && g_fs[i].slow) return 1;
    return 0;
}
void faultAccept(void)
{
    g_lanesLow = g_genLow = 0;
    for (int i = 0; i < B_N; i++) if (g_low[i]) { g_best[i] = g_now[i]; g_low[i] = 0; rset(kBase[i], (ULONGLONG)g_now[i]); }
    for (int i = 0; i < 16; i++) if (g_fs[i].used && g_fs[i].slow) {
        wchar_t key[60];
        fanKey(g_fs[i].name, key);
        memset(&g_fs[i].L, 0, sizeof g_fs[i].L);
        g_fs[i].slow = g_fs[i].lowN = 0;
        rsetRaw(key, REG_BINARY, &g_fs[i].L, sizeof g_fs[i].L);
    }
}

/* ---------------------------------------------------------------- sound: made here, so it doesn't depend on Windows' sound scheme */
static int g_snd = 1;
static volatile LONG g_playing;
static BYTE *g_wav[2];
static const wchar_t *volatile g_say;                    /* after the sound, a voice says this (a drive, the GPU hotspot) */
/* 2.9.160: a low, wide call of two notes, with a little room around it: three times and loud for a fault, once and quiet for a
 * warning. Struck tones (partials that die away one after the other), not beeps. */
static void wavMake(int k)
{
    enum { R = 44100 };
    static const struct { float r, l, d; } P[5] = { { 1, 1, 0.75f }, { 1.004f, 0.8f, 0.75f }, { 2, 0.35f, 0.5f }, { 3, 0.12f, 0.3f }, { 0.5f, 0.35f, 0.8f } };
    static const struct { float at, hz, g; } T[4] = { { 0, 440, 1 }, { 0, 659.3f, 0.5f }, { 0.38f, 349.2f, 1.1f }, { 0.38f, 523.3f, 0.5f } };
    int rep = k ? 3 : 1, n = (int)((k ? 5.0f : 2.2f) * R);
    float *b = calloc((size_t)n, sizeof *b), *c = calloc(4 * 2600, sizeof *c), top = 0.001f;
    DWORD bytes = (DWORD)n * 2;
    BYTE *w = malloc(44 + bytes);
    if (!b || !c || !w) { free(b); free(c); free(w); return; }
    for (int r = 0; r < rep; r++) for (int t = 0; t < 4; t++) for (int p = 0; p < 5; p++) {
        int s0 = (int)((r * 1.35f + T[t].at) * R);
        for (int i = 0; i < 3 * R && s0 + i < n; i++) {
            float x = (float)i / R, e = expf(-x / P[p].d * 3) * (x < 0.004f ? x / 0.004f : 1);
            b[s0 + i] += T[t].g * P[p].l * e * sinf(6.2831853f * T[t].hz * P[p].r * x);
        }
    }
    static const int d[4] = { 1687, 1931, 2203, 2473 };
    int q[4] = { 0 };
    for (int i = 0; i < n; i++) {
        float o = 0;
        for (int m = 0; m < 4; m++) { float *y = c + m * 2600 + q[m], v = *y; *y = b[i] + v * 0.62f; q[m] = (q[m] + 1) % d[m]; o += v; }
        b[i] += o * 0.07f;
        if (fabsf(b[i]) > top) top = fabsf(b[i]);
    }
    struct { char riff[4]; DWORD sz; char wf[8]; DWORD fsz; WORD fmt, ch; DWORD rate, bps; WORD al, bits; char d[4]; DWORD dsz; } hd =
        { { 'R', 'I', 'F', 'F' }, 36 + bytes, { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' }, 16, 1, 1, R, R * 2, 2, 16, { 'd', 'a', 't', 'a' }, bytes };
    memcpy(w, &hd, 44);
    for (int i = 0; i < n; i++) {
        float f = i > n - R / 5 ? (float)(n - i) / (R / 5) : 1;
        short v = (short)((k ? 25000 : 11000) * f * b[i] / top);
        memcpy(w + 44 + 2 * i, &v, 2);
    }
    free(b); free(c);
    g_wav[k] = w;
}
/* Windows' own voice (SAPI), an English one if there is one. 1 when it spoke */
static int say(const wchar_t *text)
{
    CLSID id;
    IDispatch *v = NULL;
    DISPID m;
    LPOLESTR nm = (LPOLESTR)L"Speak";
    int ok = 0, co = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    if (SUCCEEDED(CLSIDFromProgID(L"SAPI.SpVoice", &id)) && SUCCEEDED(CoCreateInstance(&id, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&v)) && v) {
        if (SUCCEEDED(v->lpVtbl->GetIDsOfNames(v, &IID_NULL, &nm, 1, LOCALE_USER_DEFAULT, &m)))
            for (int plain = 0; plain < 2 && !ok; plain++) {
                wchar_t x[300];
                if (plain) lstrcpynW(x, text, 300); else StringCchPrintfW(x, 300, L"<voice required=\"Language=409\"><rate speed=\"-1\">%ls</rate></voice>", text);
                VARIANTARG a[2];
                VariantInit(&a[0]); VariantInit(&a[1]);
                a[1].vt = VT_BSTR; a[1].bstrVal = SysAllocString(x);
                a[0].vt = VT_I4; a[0].lVal = plain ? 16 : 8;   /* 16: as it stands, 8: the text holds XML */
                DISPPARAMS dp = { a, NULL, 2, 0 };
                ok = SUCCEEDED(v->lpVtbl->Invoke(v, m, &IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &dp, NULL, NULL, NULL));
                VariantClear(&a[1]);
            }
        v->lpVtbl->Release(v);
    }
    if (co) CoUninitialize();
    return ok;
}
static DWORD WINAPI soundThread(LPVOID p)
{
    int k = (int)(INT_PTR)p;
    static BOOL (WINAPI *play)(LPCWSTR, HMODULE, DWORD);
    if (!play) {
        HMODULE m = LoadLibraryExW(L"winmm.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (m) play = (void *)GetProcAddress(m, "PlaySoundW");
    }
    if (!g_wav[k]) wavMake(k);
    if (!play || !g_wav[k] || !play((LPCWSTR)g_wav[k], NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT))
        for (int i = 0; i < (k ? 3 : 1); i++) { MessageBeep(MB_ICONHAND); Sleep(900); }
    const wchar_t *sy = InterlockedExchangePointer((PVOID volatile *)&g_say, NULL);
    if (sy) say(sy);
    InterlockedExchange(&g_playing, 0);
    return 0;
}
void faultSoundSay(const wchar_t *text) { InterlockedExchangePointer((PVOID volatile *)&g_say, (PVOID)text); }   /* a string literal; before faultSound */
void faultSoundDrive(void) { faultSoundSay(L"S S D, N V M E error. Check logs."); }
void faultSound(int sev, int force)
{
    if (sev < 1 || (!g_snd && !force)) { faultSoundSay(NULL); return; }
    if (InterlockedExchange(&g_playing, 1)) return;
    HANDLE h = CreateThread(NULL, 0, soundThread, (LPVOID)(INT_PTR)(sev >= 2), 0, NULL);
    if (h) CloseHandle(h); else InterlockedExchange(&g_playing, 0);
}
void faultSoundSet(int on) { g_snd = on != 0; rset(L"FbSound", (ULONGLONG)g_snd); }
int faultSoundOn(void) { return g_snd; }

/* ---------------------------------------------------------------- the full check (on request, about a minute)
 * 1 every NVMe drive: fast reads for two seconds, every error counted, the speed kept to compare the next time
 * 2 every CPU core alone for four seconds: the same sums again and again, each result compared bit for bit. One core at
 *   its highest boost is where a Curve Optimizer value that is a little too much gives itself away.
 * 3 memory with every core busy: a pattern written, read back and compared. */
static volatile LONG g_ckRun, g_ckStop;
static wchar_t g_ckStep[80], g_ckLast[260];
static CRITICAL_SECTION g_ckCs;
static int g_ckSt;

static void ckStep(const wchar_t *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    EnterCriticalSection(&g_ckCs);
    StringCchVPrintfW(g_ckStep, ARRAYSIZE(g_ckStep), fmt, a);
    LeaveCriticalSection(&g_ckCs);
    va_end(a);
    PostMessageW(g_nw, g_nm, 2, 0);
}
static void ckNote(int sev, const wchar_t *why, const wchar_t *fmt, ...)
{
    CheckNote *n = calloc(1, sizeof *n);
    if (!n) return;
    n->sev = sev;
    lstrcpynW(n->why, why, ARRAYSIZE(n->why));
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(n->text, ARRAYSIZE(n->text), fmt, a);
    va_end(a);
    if (!PostMessageW(g_nw, g_nm, 1, (LPARAM)n)) free(n);
}

#define KN 4096
/* the same work every time: multiply-adds over 128 KB, folded into one number */
__attribute__((target("avx2,fma"))) static ULONGLONG kernAvx(double *a)
{
    for (int i = 0; i < KN * 4; i++) a[i] = 1.0 + (i % 977) * 0.001;
    __m256d m = _mm256_set1_pd(0.999999913), c = _mm256_set1_pd(1.3e-7);
    __m256i x = _mm256_set1_epi64x(0x1234567), k = _mm256_set1_epi32((int)0x9E3779B1);
    for (int r = 0; r < 40; r++)
        for (int i = 0; i < KN * 4; i += 16) {
            __m256d p = _mm256_load_pd(a + i), q = _mm256_load_pd(a + i + 4), s = _mm256_load_pd(a + i + 8), t = _mm256_load_pd(a + i + 12);
            p = _mm256_fmadd_pd(p, m, c); q = _mm256_fmadd_pd(q, m, p); s = _mm256_fmadd_pd(s, m, q); t = _mm256_fmadd_pd(t, m, s);
            q = _mm256_mul_pd(q, _mm256_set1_pd(0.5)); s = _mm256_mul_pd(s, _mm256_set1_pd(0.33)); t = _mm256_mul_pd(t, _mm256_set1_pd(0.25));
            _mm256_store_pd(a + i, p); _mm256_store_pd(a + i + 4, q); _mm256_store_pd(a + i + 8, s); _mm256_store_pd(a + i + 12, t);
            x = _mm256_xor_si256(_mm256_mullo_epi32(x, k), _mm256_xor_si256(_mm256_castpd_si256(p), _mm256_castpd_si256(t)));
            x = _mm256_add_epi64(x, _mm256_srli_epi64(x, 29));
        }
    ULONGLONG o[4];
    _mm256_storeu_si256((__m256i *)o, x);
    return o[0] ^ (o[1] * 3) ^ (o[2] * 5) ^ (o[3] * 7);
}
static ULONGLONG kernPlain(double *a)
{
    ULONGLONG x = 0x1234567;
    for (int i = 0; i < KN * 4; i++) a[i] = 1.0 + (i % 977) * 0.001;
    for (int r = 0; r < 20; r++)
        for (int i = 0; i < KN * 4; i++) {
            ULONGLONG b;
            a[i] = a[i] * 0.999999913 + 1.3e-7;
            memcpy(&b, &a[i], 8);
            x = (x ^ b) * 0x9E3779B97F4A7C15ull;
            x ^= x >> 29;
        }
    return x;
}
static ULONGLONG kern(double *a)
{
    static int avx = -1;
    if (avx < 0) avx = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    return avx ? kernAvx(a) : kernPlain(a);
}

typedef struct { ULONG_PTR mask; int core; DWORD ms; ULONGLONG ref; int bad; ULONGLONG runs; } CoreJob;
static DWORD WINAPI coreThread(LPVOID p)
{
    CoreJob *j = p;
    SetThreadAffinityMask(GetCurrentThread(), j->mask);
    double *a = _aligned_malloc(KN * 4 * sizeof(double), 64);
    if (!a) return 0;
    ULONGLONG t = GetTickCount64();
    do { if (kern(a) != j->ref) j->bad++; j->runs++; } while (GetTickCount64() - t < j->ms && !g_ckStop);
    _aligned_free(a);
    return 0;
}

typedef struct { ULONG_PTR mask; ULONGLONG *b; size_t n; ULONGLONG seed; ULONGLONG bad; } MemJob;
static ULONGLONG pat(ULONGLONG i, ULONGLONG s) { i = (i + s) * 0x9E3779B97F4A7C15ull; return i ^ (i >> 31); }
static DWORD WINAPI memThread(LPVOID p)
{
    MemJob *j = p;
    SetThreadAffinityMask(GetCurrentThread(), j->mask);
    for (int r = 0; r < 4 && !g_ckStop; r++) {
        ULONGLONG inv = r & 1 ? ~0ull : 0;
        for (size_t i = 0; i < j->n; i++) j->b[i] = pat(i, j->seed + r / 2) ^ inv;
        for (size_t i = 0; i < j->n; i++) if (j->b[i] != (pat(i, j->seed + r / 2) ^ inv)) j->bad++;
    }
    return 0;
}

static int driveCheck(wchar_t *sum, int cap)                 /* returns FS_* */
{
    int st = FS_OK;
    for (int d = 0; d < 16 && !g_ckStop; d++) {
        wchar_t path[40];
        StringCchPrintfW(path, 40, L"\\\\.\\PhysicalDrive%d", d);
        HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        STORAGE_PROPERTY_QUERY q;
        memset(&q, 0, sizeof q);
        BYTE buf[1024] = { 0 };
        GET_LENGTH_INFORMATION gl = { { { 0 } } };
        DWORD ret = 0;
        OVERLAPPED o;
        memset(&o, 0, sizeof o);
        o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
#define IOC(code, in, ni, out, no) ((DeviceIoControl(h, code, in, ni, out, no, NULL, &o) || GetLastError() == ERROR_IO_PENDING) && GetOverlappedResult(h, &o, &ret, TRUE))
        int ok = IOC(IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf - 1);
        STORAGE_DEVICE_DESCRIPTOR *sd = (STORAGE_DEVICE_DESCRIPTOR *)buf;
        ok = ok && sd->BusType == BusTypeNvme && IOC(IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &gl, sizeof gl);
#undef IOC
        CloseHandle(o.hEvent);
        if (!ok || gl.Length.QuadPart < 4ll << 30) { CloseHandle(h); continue; }
        char am[48] = "";
        wchar_t nm[48];
        if (sd->ProductIdOffset && sd->ProductIdOffset < sizeof buf - 48) lstrcpynA(am, (char *)buf + sd->ProductIdOffset, 48);
        for (int k = lstrlenA(am) - 1; k >= 0 && am[k] == ' '; k--) am[k] = 0;
        MultiByteToWideChar(CP_ACP, 0, am, -1, nm, 48);
        ckStep(L"Reading from %ls", nm);
        enum { QD = 8, BS = 1 << 20 };
        BYTE *mem = VirtualAlloc(NULL, QD * BS, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        OVERLAPPED ov[QD];
        HANDLE ev[QD];
        memset(ov, 0, sizeof ov);
        ULONGLONG off = 0, end = (ULONGLONG)gl.Length.QuadPart / BS * BS, got = 0;
        int err = 0, live = 0;
        LARGE_INTEGER f, t0, t1;
        QueryPerformanceFrequency(&f);
        for (int i = 0; i < QD; i++) ev[i] = ov[i].hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        int act[QD] = { 0 };
        QueryPerformanceCounter(&t0);
        for (int i = 0; mem && i < QD; i++) {
            ov[i].Offset = (DWORD)off; ov[i].OffsetHigh = (DWORD)(off >> 32); off += BS;
            if (ReadFile(h, mem + i * BS, BS, NULL, &ov[i]) || GetLastError() == ERROR_IO_PENDING) { act[i] = 1; live++; } else err++;
        }
        t1 = t0;
        while (live) {
            DWORD w = WaitForMultipleObjects(QD, ev, FALSE, 10000);
            if (w >= WAIT_OBJECT_0 + QD) { err++; CancelIo(h); for (int i = 0; i < QD; i++) if (act[i]) GetOverlappedResult(h, &ov[i], &ret, TRUE); break; }
            int i = (int)(w - WAIT_OBJECT_0);
            if (!act[i]) continue;
            act[i] = 0; live--;
            if (GetOverlappedResult(h, &ov[i], &ret, FALSE) && ret == BS) got += BS; else err++;
            QueryPerformanceCounter(&t1);
            if (t1.QuadPart - t0.QuadPart < 2 * f.QuadPart && off + BS <= end && err < 5 && !g_ckStop) {
                ov[i].Offset = (DWORD)off; ov[i].OffsetHigh = (DWORD)(off >> 32); off += BS;
                if (ReadFile(h, mem + i * BS, BS, NULL, &ov[i]) || GetLastError() == ERROR_IO_PENDING) { act[i] = 1; live++; } else err++;
            }
        }
        for (int i = 0; i < QD; i++) CloseHandle(ev[i]);
        if (mem) VirtualFree(mem, 0, MEM_RELEASE);
        CloseHandle(h);
        double s = (double)(t1.QuadPart - t0.QuadPart) / f.QuadPart;
        int mbs = s > 0.05 ? (int)(got / 1e6 / s) : 0;
        wchar_t key[80], one[90];
        StringCchPrintfW(key, 80, L"FbRead_%ls", nm);
        int best = (int)rget(key, 0);
        if (mbs > best && !err) rset(key, (ULONGLONG)mbs);
        if (err) {
            st = FS_BAD;
            ckNote(2, L"Why: Windows could not read part of the drive. Back up what matters first; then reseat the drive, and test it in another slot or PC to tell the drive from the slot.",
                   L"Full check: %ls failed %d read%ls", nm, err, err == 1 ? L"" : L"s");
        } else if (best && mbs && mbs < best * 6 / 10) {
            if (st < FS_WARN) st = FS_WARN;
            ckNote(1, L"Why: the same read test was much faster before. Look at Drive links (fewer lanes halve it) and at the drive's temperature; other programs reading at the same time also lower it.",
                   L"Full check: %ls read at %d MB/s, it has done %d", nm, mbs, best);
        }
        StringCchPrintfW(one, 90, L"%ls%.18ls %d MB/s", sum[0] ? L" \x00B7 " : L"", nm, mbs);
        StringCchCatW(sum, cap, one);
    }
    return st;
}

static DWORD WINAPI checkThread(LPVOID unused)
{
    (void)unused;
    wchar_t sum[160] = L"";
    int st = driveCheck(sum, ARRAYSIZE(sum));

    /* the cores: one mask each (the first processor group) */
    ULONG_PTR mask[64];
    int nc = 0;
    {
        DWORD n = 0;
        GetLogicalProcessorInformation(NULL, &n);
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION *b = n ? malloc(n) : NULL;
        if (b && GetLogicalProcessorInformation(b, &n))
            for (DWORD i = 0; i < n / sizeof *b && nc < 64; i++) if (b[i].Relationship == RelationProcessorCore) mask[nc++] = b[i].ProcessorMask & (~b[i].ProcessorMask + 1);
        free(b);
    }
    if (!nc) { mask[0] = 1; nc = 1; }
    /* the right answer: what most of three runs on different cores say */
    ULONGLONG ref[3] = { 0 };
    for (int i = 0; i < 3; i++) {
        double *a = _aligned_malloc(KN * 4 * sizeof(double), 64);
        ULONG_PTR old = SetThreadAffinityMask(GetCurrentThread(), mask[i % nc]);
        if (a) ref[i] = kern(a);
        if (old) SetThreadAffinityMask(GetCurrentThread(), old);
        _aligned_free(a);
    }
    ULONGLONG good = ref[0] == ref[1] || ref[0] == ref[2] ? ref[0] : ref[1];
    int badCores = 0;
    for (int i = 0; i < nc && !g_ckStop; i++) {
        ckStep(L"CPU core %d of %d", i + 1, nc);
        CoreJob j = { mask[i], i, nc > 16 ? 2000 : 4000, good, 0, 0 };
        HANDLE t = CreateThread(NULL, 0, coreThread, &j, 0, NULL);
        if (!t) continue;
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
        if (j.bad) {
            badCores++;
            st = FS_BAD;
            ckNote(2, L"Why: the core gave a wrong result for a sum with one right answer. With Curve Optimizer on, that core's value is too low: raise it by 5 (for example -20 to -15). At stock settings it points at the memory profile or the CPU.",
                   L"Full check: CPU core %d calculated wrong %d of %llu times", i, j.bad, j.runs);
        }
    }
    /* memory, every core busy */
    ULONGLONG badMem = 0;
    int gbt = 0;
    if (!g_ckStop) {
        MEMORYSTATUSEX ms;
        ms.dwLength = sizeof ms;
        GlobalMemoryStatusEx(&ms);
        ULONGLONG want = ms.ullAvailPhys / 3;
        if (want > 4ull << 30) want = 4ull << 30;
        int nt = nc > 32 ? 32 : nc;
        size_t each = (size_t)(want / nt / 8 & ~511ull);
        BYTE *b = each ? VirtualAlloc(NULL, each * 8 * nt, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE) : NULL;
        if (b) {
            ckStep(L"Memory: %llu MB, every core", (ULONGLONG)each * 8 * nt >> 20);
            gbt = (int)(((ULONGLONG)each * 8 * nt + (1 << 29)) >> 30);
            MemJob j[32];
            HANDLE t[32];
            for (int i = 0; i < nt; i++) {
                j[i] = (MemJob){ mask[i], (ULONGLONG *)(b + each * 8 * i), each, (ULONGLONG)(i + 1) << 40, 0 };
                t[i] = CreateThread(NULL, 0, memThread, &j[i], 0, NULL);
            }
            for (int i = 0; i < nt; i++) if (t[i]) { WaitForSingleObject(t[i], INFINITE); CloseHandle(t[i]); badMem += j[i].bad; }
            VirtualFree(b, 0, MEM_RELEASE);
            if (badMem) {
                st = FS_BAD;
                ckNote(2, L"Why: what was written is not what came back. The memory profile (EXPO / XMP) is too tight for this memory, board and CPU: use the slower profile, then test again.",
                       L"Full check: %llu wrong values in memory", badMem);
            }
        }
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    EnterCriticalSection(&g_ckCs);
    if (g_ckStop) StringCchPrintfW(g_ckLast, ARRAYSIZE(g_ckLast), L"Stopped");
    else StringCchPrintfW(g_ckLast, ARRAYSIZE(g_ckLast), L"%02d/%02d %02d:%02d \x00B7 %ls \x00B7 %d core%ls%ls \x00B7 %d GB memory%ls%ls%ls", now.wDay, now.wMonth, now.wHour, now.wMinute,
                          st == FS_BAD ? L"FAULT FOUND" : st == FS_WARN ? L"passed, slower than before" : L"passed", nc, nc == 1 ? L"" : L"s", badCores ? L" (errors)" : L"", gbt, badMem ? L" (errors)" : L"",
                          sum[0] ? L" \x00B7 " : L"", sum);
    g_ckSt = g_ckStop ? FS_NONE : st;
    if (!g_ckStop) { rsetRaw(L"FbLast", REG_SZ, g_ckLast, (DWORD)(lstrlenW(g_ckLast) + 1) * 2); rset(L"FbLastSt", (ULONGLONG)st); }
    LeaveCriticalSection(&g_ckCs);
    if (!g_ckStop) ckNote(st == FS_OK ? 0 : -1, L"", L"Full check: %ls", g_ckLast);
    InterlockedExchange(&g_ckRun, 0);
    PostMessageW(g_nw, g_nm, 2, 0);
    return 0;
}

int faultCheckStart(void)
{
    if (InterlockedExchange(&g_ckRun, 1)) return 0;
    g_ckStop = 0;
    lstrcpyW(g_ckStep, L"Starting\x2026");
    HANDLE t = CreateThread(NULL, 0, checkThread, NULL, 0, NULL);
    if (!t) { InterlockedExchange(&g_ckRun, 0); return 0; }
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(t);
    return 1;
}
void faultCheckStop(void) { InterlockedExchange(&g_ckStop, 1); }
int faultCheckBusy(wchar_t *step, int n)
{
    if (!g_ckRun) return 0;
    EnterCriticalSection(&g_ckCs);
    if (step) lstrcpynW(step, g_ckStep, n);
    LeaveCriticalSection(&g_ckCs);
    return 1;
}
const wchar_t *faultCheckLast(int *st)
{
    static wchar_t s[260];
    EnterCriticalSection(&g_ckCs);
    lstrcpynW(s, g_ckLast, 260);
    if (st) *st = g_ckSt;
    LeaveCriticalSection(&g_ckCs);
    return s;
}

/* ---------------------------------------------------------------- */
void faultMsg(WPARAM wp, LPARAM lp)
{
    if (wp == 0 && lp) { probeDone((Probe *)lp); free((void *)lp); }
    else if (wp == 1 && lp) {
        CheckNote *n = (CheckNote *)lp;
        if (g_raise && n->sev >= 0) g_raise(n->sev, L"The full check found a fault", n->text, n->why);
        free(n);
    }
}

void faultStart(HWND notify, UINT msg, FaultFn raise)
{
    g_nw = notify; g_nm = msg; g_raise = raise;
    InitializeCriticalSection(&g_ckCs);
    g_snd = (int)rget(L"FbSound", 1);
    HKEY k; DWORD t = 0, sz = sizeof g_ckLast - 2;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"FbLast", NULL, &t, (BYTE *)g_ckLast, &sz) != ERROR_SUCCESS || t != REG_SZ) g_ckLast[0] = 0;
        RegCloseKey(k);
    }
    g_ckSt = (int)rget(L"FbLastSt", FS_NONE);
    for (int i = 0; i < FR_N; i++) rowSet(i, FS_NONE, L"Checking\x2026");
    HANDLE h = CreateThread(NULL, 0, probeThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

void faultDiag(wchar_t *out, int cap)
{
    wchar_t l[300];
    out[0] = 0;
    StringCchPrintfW(l, 300, L"Fault watch: GPU link x%d / x%d Gen%d (card Gen%d, slot x%d), window %d MB\r\n", g_p.gpu.curW, g_p.gpu.expectW, g_p.gpu.curS, g_p.gpu.maxS, g_p.gpu.portW, g_p.rebarMB);
    StringCchCatW(out, cap, l);
    for (int i = 0; i < B_N; i++) { StringCchPrintfW(l, 300, L"  %ls now %d best %d%ls\r\n", kBase[i], g_now[i], g_best[i], g_low[i] ? L" LOW" : L""); StringCchCatW(out, cap, l); }
    for (int i = 0; i < FR_N; i++) { StringCchPrintfW(l, 300, L"  row %d: %d %ls\r\n", i, g_row[i].st, g_row[i].text); StringCchCatW(out, cap, l); }
}
