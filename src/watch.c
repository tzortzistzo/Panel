/* watch.c - the watches: the Windows event log (WHEA, display timeouts), GPU-tuning-went-down detection, the drive-link watch, alarms and pop-ups, the fault-watch feed, SSD heat, stuck sensors, screen loss vs GPU crash, throttling, and the once-a-second status tick.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 2 as a pure move (no code changed). */

/* ---- hardware events (2.9.130): Windows' own records of hardware errors (WHEA-Logger: CPU, memory, PCIe) and of display
 * driver timeouts (Display 4101). A thread reads the System event log once a minute (wevtapi, loaded on demand) for
 * records newer than the last one seen; the first time, the last 30 days are counted once. */
#include <winevt.h>
/* 2.9.154: also the storage drivers, the file system, blue screens, unclean restarts and the firmware holding the CPU back;
 * the same event many times in a minute is one note with a count */
enum { EV_WHEA, EV_TDR, EV_DISK, EV_NTFS, EV_BUGCHECK, EV_UNCLEAN, EV_CPULIMIT };
typedef struct { int kind, id, n; wchar_t when[24]; wchar_t det[120]; int core, bank; } EvtNote;
static volatile LONG g_wheaN30 = -1;                 /* WHEA records in the last 30 days (-1: not read) */
static volatile LONG g_tdrN30 = -1;
/* <Data Name='X'>value</Data> */
static int evtData(const wchar_t *xml, const wchar_t *name, wchar_t *out, int n)
{
    wchar_t a[60];
    out[0] = 0;
    swprintf(a, 60, L"Name='%ls'>", name);
    const wchar_t *p = wcsstr(xml, a);
    if (!p) { swprintf(a, 60, L"Name=\"%ls\">", name); p = wcsstr(xml, a); }
    if (!p) return 0;
    p += wcslen(a);
    int i = 0;
    while (*p && *p != L'<' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return i > 0;
}
static int evtNum(const wchar_t *xml, const wchar_t *name) { wchar_t v[40]; return evtData(xml, name, v, 40) ? (int)wcstoul(v, NULL, 0) : -1; }
static int evtKind(const wchar_t *xml, int id)
{
    if (wcsstr(xml, L"WHEA-Logger")) return EV_WHEA;
    if (wcsstr(xml, L"Kernel-Processor-Power")) return EV_CPULIMIT;
    if (wcsstr(xml, L"WER-SystemErrorReporting")) return EV_BUGCHECK;
    if (id == 41) return EV_UNCLEAN;
    if (id == 4101) return EV_TDR;
    if (id == 55) return EV_NTFS;
    return EV_DISK;
}
static int evtTag(const wchar_t *xml, const wchar_t *tag, wchar_t *out, int n)
{
    wchar_t open[40];
    swprintf(open, 40, L"<%ls", tag);
    const wchar_t *p = wcsstr(xml, open);
    if (!p) return 0;
    p = wcschr(p, L'>');
    if (!p) return 0;
    p++;
    int i = 0;
    while (*p && *p != L'<' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return 1;
}
/* 2.9.141: a GPU tuning that takes the whole PC down (a freeze, a black screen, a reboot) leaves no driver reset behind,
 * so the next start would apply it again. While a tuning is applied and kept, GtLiveAt holds the time (every minute);
 * a clean exit clears it. At the next start, a Kernel-Power 41 (Windows: "the system rebooted without cleanly shutting
 * down") newer than that time means the PC went down with the tuning on: treated as a crash (no auto-apply). */
static void gtLiveSet(int on)
{
    static int was = -1;
    if (!on && was == 0) return;
    ULONGLONG ft = 0;
    if (on) GetSystemTimeAsFileTime((FILETIME *)&ft);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"GtLiveAt", 0, REG_QWORD, (const BYTE *)&ft, sizeof ft);
        RegCloseKey(k);
        was = on;
    }
}
static int gtWentDownLive(wchar_t *when, int n)
{
    ULONGLONG ft = 0;
    HKEY k; DWORD type, sz = sizeof ft;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExW(k, L"GtLiveAt", NULL, &type, (BYTE *)&ft, &sz) != ERROR_SUCCESS || type != REG_QWORD) ft = 0;
    RegCloseKey(k);
    if (!ft) return 0;
    SYSTEMTIME st;
    if (!FileTimeToSystemTime((FILETIME *)&ft, &st)) return 0;
    HMODULE m = LoadLibraryExW(L"wevtapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return 0;
    EVT_HANDLE (WINAPI *q)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD) = (void *)GetProcAddress(m, "EvtQuery");
    BOOL (WINAPI *nx)(EVT_HANDLE, DWORD, EVT_HANDLE *, DWORD, DWORD, PDWORD) = (void *)GetProcAddress(m, "EvtNext");
    BOOL (WINAPI *cl)(EVT_HANDLE) = (void *)GetProcAddress(m, "EvtClose");
    int found = 0;
    if (q && nx && cl) {
        wchar_t qq[300];
        swprintf(qq, 300, L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41 and "
                          L"TimeCreated[@SystemTime>='%04d-%02d-%02dT%02d:%02d:%02d.000Z']]]",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
        if (r) {
            EVT_HANDLE ev[1]; DWORD got = 0;
            if (nx(r, 1, ev, 2000, 0, &got) && got) { found = 1; cl(ev[0]); }
            cl(r);
        }
    }
    FreeLibrary(m);
    SYSTEMTIME lt;
    if (found && SystemTimeToTzSpecificLocalTime(NULL, &st, &lt)) swprintf(when, n, L"%02d/%02d %02d:%02d", lt.wDay, lt.wMonth, lt.wHour, lt.wMinute);
    return found;
}

/* ---- 2.9.153 drive-link watch. Every NVMe drive's PCIe link, every minute: a drive running on fewer lanes than it and its
 * slot can do (x2 instead of x4: half the speed, and the first sign of a bad M.2 slot), or a drive that has gone, sounds an
 * alarm, shows a notification and goes to the log with the reason. It happened: the first B850-I's M.2_1 ran a Corsair at x2
 * for weeks and then stopped seeing drives at all, and nothing said so. */
static DWORD WINAPI linkThread(LPVOID unused)
{
    (void)unused;
    Sleep(20000);                         /* after start-up: drives and Windows settled */
    for (;;) {
        LinkScan *s = (LinkScan *)calloc(1, sizeof *s);
        if (s) {
            s->n = pciNvmeLinks(s->l, 8);
            int low = 0;
            for (int i = 0; i < s->n; i++) if (s->l[i].degraded || s->l[i].slow) low = 1;
            if (low) { Sleep(5000); s->n = pciNvmeLinks(s->l, 8); }      /* never on one reading (2.9.154) */
            if (s->n < 0 || !PostMessageW(g_hwnd, WM_X_LINK, 0, (LPARAM)s)) free(s);
        }
        Sleep(60000);
    }
    return 0;
}
/* a drive's fault also gets a window that stays until it is closed (2.9.158): only drives do. On its own thread, on top, and
 * without taking the keyboard from a game */
static volatile LONG g_popN;
static DWORD WINAPI popThread(LPVOID p)
{
    wchar_t *t = p;                                      /* title, then text */
    MessageBoxW(NULL, t + 100, t, MB_OK | MB_ICONWARNING | MB_TOPMOST);
    free(t);
    InterlockedDecrement(&g_popN);
    return 0;
}
static void drivePopup(const wchar_t *title, const wchar_t *msg)
{
    if (g_popN >= 4) return;
    wchar_t *t = calloc(900, sizeof(wchar_t));
    if (!t) return;
    int slot = wcsstr(title, L"lanes") || wcsstr(title, L"gone") || wcsstr(title, L"slower") || wcsstr(title, L"disappeared");
    SYSTEMTIME n;
    GetLocalTime(&n);
    swprintf(t, 100, L"Flux: %ls", title);
    swprintf(t + 100, 800, L"%ls\n\n%ls\n\n%02d/%02d/%04d %02d:%02d", msg,
             slot ? L"What to do: save your work. At the next start open the BIOS and check that the drive is listed and that its M.2 slot's Link Mode is still set by hand "
                    L"(Gen4 for a Gen4 drive): a BIOS update or reset puts it back to Auto. If it is set and this comes again, write to the shop: the Warranty report in Logs has the dates."
                  : L"What to do: back up what matters from this drive first. Logs says why this was reported.",
             n.wDay, n.wMonth, n.wYear, n.wHour, n.wMinute);
    InterlockedIncrement(&g_popN);
    HANDLE h = CreateThread(NULL, 0, popThread, t, 0, NULL);
    if (h) CloseHandle(h); else { InterlockedDecrement(&g_popN); free(t); }
}
/* a fault: the sound (faults.c), a notification with its text, the amber Logs tab. sev 1 soft, 2 the alarm */
static ULONGLONG g_gpuResetAt;                           /* 1.1.22: when the last GPU driver reset was seen (any source) */
static void faultAlarm(int sev, const wchar_t *title, const wchar_t *msg)
{
    int drive = !wcsncmp(title, L"A drive", 7) || !wcsncmp(title, L"A volume", 8);
    if (drive) faultSoundDrive();
    faultSound(sev, 0);
    if (drive) drivePopup(title, msg);
    repEvent(sev, title, msg);                           /* the history for the warranty report (2.9.156) */
    if (g_trayOk) {
        g_nid.uFlags = NIF_INFO;
        swprintf(g_nid.szInfoTitle, ARRAYSIZE(g_nid.szInfoTitle), L"Flux: %ls", title);
        StringCchCopyW(g_nid.szInfo, ARRAYSIZE(g_nid.szInfo), msg);
        g_nid.dwInfoFlags = (sev >= 2 ? NIIF_ERROR : NIIF_WARNING) | NIIF_NOSOUND;   /* Flux makes its own sound */
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    }
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
}
static void faultRaise(int sev, const wchar_t *title, const wchar_t *msg, const wchar_t *why)      /* from faults.c, on the UI thread */
{
    logWhy(sev >= 2 ? LG_ERR : sev == 1 ? LG_WARN : LG_INFO, why, L"%ls", msg);
    if (sev >= 1) faultAlarm(sev, title, msg);
}
static const wchar_t *genName(int s)
{
    static const wchar_t *g[] = { L"?", L"Gen1", L"Gen2", L"Gen3", L"Gen4", L"Gen5", L"Gen6" };
    return s >= 1 && s <= 6 ? g[s] : g[0];
}
static void linkScanDone(LinkScan *s)
{
    static struct { wchar_t inst[200]; int w, s; } told[8];   /* a degraded drive alarms once per run; by its controller (2.9.154) */
    static int first = 1;
    /* a drive that was here last time and isn't now: by name, kept between runs */
    wchar_t now[600] = L"", seen[600] = L"";
    for (int i = 0; i < s->n; i++) { StringCchCatW(now, ARRAYSIZE(now), s->l[i].name); StringCchCatW(now, ARRAYSIZE(now), L"|"); }
    {
        HKEY k; DWORD type, sz = sizeof seen - sizeof(wchar_t);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"NvmeSeen", NULL, &type, (BYTE *)seen, &sz) != ERROR_SUCCESS || type != REG_SZ) seen[0] = 0;
            seen[ARRAYSIZE(seen) - 1] = 0;
            RegCloseKey(k);
        }
    }
    const wchar_t *prev = first ? seen : NULL;
    static wchar_t last[600];
    if (!first) prev = last;
    if (prev && prev[0]) {
        const wchar_t *p = prev;
        while (*p) {
            const wchar_t *e = wcschr(p, L'|');
            if (!e) break;
            wchar_t nm[100];
            int len = (int)(e - p) < 99 ? (int)(e - p) : 99;
            memcpy(nm, p, len * sizeof(wchar_t)); nm[len] = 0;
            int found = 0;
            for (int i = 0; i < s->n; i++) if (!lstrcmpW(s->l[i].name, nm)) found = 1;
            if (!found && nm[0]) {
                wchar_t m[200];
                swprintf(m, 200, L"%ls is no longer seen by Windows. A drive that drops out is a loose M.2 slot or a failing drive.", nm);
                faultAlarm(2, L"A drive has gone", m);
                logWhy(LG_ERR, L"Why: this drive was there before and Windows no longer lists it. If you didn't remove it, the M.2 slot is losing "
                               L"contact or the drive is failing: save your work, and check it in the BIOS at the next start.",
                       first ? L"Drive missing since last start: %ls" : L"Drive dropped out: %ls", nm);
            }
            p = e + 1;
        }
    }
    StringCchCopyW(last, ARRAYSIZE(last), now);
    if (lstrcmpW(seen, now)) regSetStr(L"NvmeSeen", now);
    for (int i = 0; i < s->n && i < (int)ARRAYSIZE(s->l); i++) {
        PciLink *l = &s->l[i];
        repLink(l);
        int k = 0;
        while (k < 7 && told[k].inst[0] && lstrcmpiW(told[k].inst, l->inst)) k++;
        if (lstrcmpiW(told[k].inst, l->inst)) { memset(&told[k], 0, sizeof told[k]); lstrcpynW(told[k].inst, l->inst, 200); }
        if (l->slow && !told[k].s) {
            told[k].s = 1;
            int es = l->portS < l->maxS ? l->portS : l->maxS;
            wchar_t m[200];
            swprintf(m, 200, L"%ls runs at PCIe %ls; drive and slot can both do %ls.", l->name, genName(l->curS), genName(es));
            faultAlarm(1, L"A drive's link is slower", m);
            logWhy(LG_WARN, L"Why: the link fell back to a slower generation. Either the slot's Link Mode is set lower in the BIOS, or the signal is too weak for the full speed: "
                            L"a drive that isn't fully in, dirt on the contacts, or a slot that is failing.",
                   L"%ls: PCIe %ls, should be %ls", l->name, genName(l->curS), genName(es));
        } else if (!l->slow) told[k].s = 0;
        if (l->degraded && !told[k].w) {
            told[k].w = 1;
            wchar_t m[200];
            swprintf(m, 200, L"%ls runs on PCIe %ls x%d; it should be x%d. Half the lanes: half the speed, and often a bad M.2 slot.",
                     l->name, genName(l->curS), l->curW, l->expectW);
            faultAlarm(2, L"A drive is on fewer PCIe lanes", m);
            logWhy(LG_ERR, L"Why: an NVMe drive and its slot can do more lanes than they are using. It is how the first B850-I's M.2_1 failed: "
                           L"x2 for weeks, then no drive at all. Reseat the drive once, carefully; if it stays below, the slot (or the drive) is faulty.",
                   L"%ls: PCIe link x%d (%ls), should be x%d (%ls)", l->name, l->curW, genName(l->curS), l->expectW, genName(l->maxS));
        } else if (!l->degraded && told[k].w) {
            told[k].w = 0;
            logAdd(LG_INFO, L"%ls: PCIe link back to x%d", l->name, l->curW);
        }
        wchar_t slot[24] = L"";                          /* not every board tells what the slot can do */
        if (l->portW > 0) swprintf(slot, 24, L", slot x%d", l->portW);
        if (first) logAdd(LG_INFO, L"Drive link: %ls PCIe %ls x%d (can do %ls x%d%ls)", l->name, genName(l->curS), l->curW,
                          genName(l->maxS), l->maxW, slot);
    }
    first = 0;
    g_links = *s;
    g_linksAt = 1;
}

static DWORD WINAPI evtThread(LPVOID unused)
{
    (void)unused;
    HMODULE m = LoadLibraryExW(L"wevtapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return 0;
    EVT_HANDLE (WINAPI *q)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD) = (void *)GetProcAddress(m, "EvtQuery");
    BOOL (WINAPI *nx)(EVT_HANDLE, DWORD, EVT_HANDLE *, DWORD, DWORD, PDWORD) = (void *)GetProcAddress(m, "EvtNext");
    BOOL (WINAPI *rd)(EVT_HANDLE, EVT_HANDLE, DWORD, DWORD, PVOID, PDWORD, PDWORD) = (void *)GetProcAddress(m, "EvtRender");
    BOOL (WINAPI *cl)(EVT_HANDLE) = (void *)GetProcAddress(m, "EvtClose");
    if (!q || !nx || !rd || !cl) return 0;
    /* Level 1-3: critical, error, warning (WHEA also logs that it started) */
    static const wchar_t *kSel = L"(Level=1 or Level=2 or Level=3) and (Provider[@Name='Microsoft-Windows-WHEA-Logger'] or (Provider[@Name='Display'] and EventID=4101) or "
        L"(Provider[@Name='disk'] and (EventID=7 or EventID=11 or EventID=51 or EventID=52 or EventID=153 or EventID=157)) or "
        L"((Provider[@Name='stornvme'] or Provider[@Name='storahci']) and (EventID=11 or EventID=129)) or "
        L"((Provider[@Name='Ntfs'] or Provider[@Name='Microsoft-Windows-Ntfs']) and EventID=55) or "
        L"(Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting'] and EventID=1001) or "
        L"(Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41) or "
        L"(Provider[@Name='Microsoft-Windows-Kernel-Processor-Power'] and EventID=37))";
    Sleep(20000);                                        /* not during start-up */
    ULONGLONG last = 0;
    {
        HKEY k; DWORD type, sz = sizeof last;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"EvtLastRec", NULL, &type, (BYTE *)&last, &sz) != ERROR_SUCCESS || type != REG_QWORD) last = 0;
            RegCloseKey(k);
        }
    }
    static wchar_t xml[16384];
    for (;;) {
        /* the last 30 days, counted again every hour (for the Logs page) */
        static ULONGLONG countAt;
        if (InterlockedExchange(&g_evtRecount, 0)) countAt = 0;
        if (!countAt || GetTickCount64() - countAt > 3600000) {
            countAt = GetTickCount64();
            static wchar_t qq[1600];
            LONG nw = 0, nt = 0, ns = 0, nb = 0;
            ULONGLONG clr = 0;                           /* 1.1.13: after Logs > Clear only what came later counts */
            {
                HKEY k; DWORD type, sz = sizeof clr;
                if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
                    if (RegQueryValueExW(k, L"EvtClearedAt", NULL, &type, (BYTE *)&clr, &sz) != ERROR_SUCCESS || type != REG_QWORD) clr = 0;
                    RegCloseKey(k);
                }
            }
            if (clr) {
                FILETIME ft; SYSTEMTIME s;
                ft.dwLowDateTime = (DWORD)clr; ft.dwHighDateTime = (DWORD)(clr >> 32);
                FileTimeToSystemTime(&ft, &s);
                swprintf(qq, 1600, L"*[System[%ls and TimeCreated[timediff(@SystemTime) <= 2592000000] and TimeCreated[@SystemTime >= '%04d-%02d-%02dT%02d:%02d:%02d.000Z']]]",
                         kSel, s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
            } else swprintf(qq, 1600, L"*[System[%ls and TimeCreated[timediff(@SystemTime) <= 2592000000]]]", kSel);
            EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
            if (r) {
                EVT_HANDLE ev[16]; DWORD got = 0;
                while (nx(r, 16, ev, 2000, 0, &got) && got) {
                    for (DWORD i = 0; i < got; i++) {
                        DWORD used = 0, props = 0;
                        if (rd(NULL, ev[i], EvtRenderEventXml, sizeof xml, xml, &used, &props)) {
                            wchar_t id[16] = L"";
                            evtTag(xml, L"EventID", id, 16);
                            switch (evtKind(xml, _wtoi(id))) {
                            case EV_WHEA: nw++; break; case EV_TDR: nt++; break;
                            case EV_DISK: case EV_NTFS: ns++; break; case EV_BUGCHECK: case EV_UNCLEAN: nb++; break;
                            }
                        }
                        cl(ev[i]);
                    }
                }
                cl(r);
                InterlockedExchange(&g_wheaN30, nw);
                InterlockedExchange(&g_tdrN30, nt);
                InterlockedExchange(&g_stoN30, ns);
                InterlockedExchange(&g_bootN30, nb);
            }
        }
        /* new records since the last one seen */
        static wchar_t qq[1600];
        if (last) swprintf(qq, 1600, L"*[System[%ls and EventRecordID > %llu]]", kSel, (unsigned long long)last);
        else swprintf(qq, 1600, L"*[System[%ls]]", kSel);
        EvtNote *pend[24];
        int np = 0;
        EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
        ULONGLONG maxRec = last;
        int first = last == 0;
        if (r) {
            EVT_HANDLE ev[16]; DWORD got = 0;
            while (nx(r, 16, ev, 2000, 0, &got) && got) {
                for (DWORD i = 0; i < got; i++) {
                    DWORD used = 0, props = 0;
                    if (rd(NULL, ev[i], EvtRenderEventXml, sizeof xml, xml, &used, &props)) {
                        wchar_t id[16] = L"", rec[32] = L"", tm[40] = L"";
                        evtTag(xml, L"EventID", id, 16);
                        evtTag(xml, L"EventRecordID", rec, 32);
                        const wchar_t *tp = wcsstr(xml, L"SystemTime='");
                        if (!tp) tp = wcsstr(xml, L"SystemTime=\"");
                        if (tp) { lstrcpynW(tm, tp + 12, 20); }
                        ULONGLONG rn = _wcstoui64(rec, NULL, 10);
                        if (rn > maxRec) maxRec = rn;
                        if (!first && rn > last) {           /* the first run only learns where the log is */
                            EvtNote t;
                            memset(&t, 0, sizeof t);
                            t.id = _wtoi(id);
                            t.kind = evtKind(xml, t.id);
                            t.n = 1; t.core = t.bank = -1;
                            lstrcpynW(t.when, tm, 24);
                            if (t.kind == EV_WHEA) {
                                int apic = evtNum(xml, L"ApicId"), bus = evtNum(xml, L"Bus");
                                t.bank = evtNum(xml, L"MCABank");
                                if (t.id != 17 && apic >= 0) t.core = apic;
                                if (bus >= 0) {
                                    int sb = evtNum(xml, L"SecondaryBus");
                                    if (!pciBehind(bus, evtNum(xml, L"Device"), evtNum(xml, L"Function"), t.det, 120) && sb > 0) pciBehind(sb, 0, 0, t.det, 120);
                                }
                            } else if (t.kind == EV_BUGCHECK) evtData(xml, L"param1", t.det, 120);
                            else if (t.kind == EV_UNCLEAN) { int c = evtNum(xml, L"BugcheckCode"); if (c > 0) swprintf(t.det, 120, L"0x%X", c); }
                            else if (t.kind == EV_DISK) {                /* the first data: \Device\Harddisk1\DR1 */
                                const wchar_t *hd = wcsstr(xml, L"Harddisk");
                                if (hd) { int dn = _wtoi(hd + 8); swprintf(t.det, 120, L"disk %d", dn); }
                                else if (wcsstr(xml, L"stornvme")) lstrcpyW(t.det, L"an NVMe drive");
                            }
                            int k = 0;
                            while (k < np && !(pend[k]->kind == t.kind && pend[k]->id == t.id && pend[k]->core == t.core && !lstrcmpW(pend[k]->det, t.det))) k++;
                            if (k < np) { pend[k]->n++; lstrcpyW(pend[k]->when, t.when); }
                            else if (np < 24) { pend[np] = (EvtNote *)malloc(sizeof t); if (pend[np]) *pend[np++] = t; }
                        }
                    }
                    cl(ev[i]);
                }
            }
            cl(r);
        }
        for (int k = 0; k < np; k++) if (!PostMessageW(g_hwnd, WM_X_EVT, 0, (LPARAM)pend[k])) free(pend[k]);
        if (maxRec != last) {
            last = maxRec;
            HKEY k;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, L"EvtLastRec", 0, REG_QWORD, (const BYTE *)&last, sizeof last);
                RegCloseKey(k);
            }
        }
        Sleep(60000);
    }
}
static void tlCrash(void);
static void evtNote(EvtNote *e)                       /* on the UI thread */
{
    wchar_t m[240], tms[24] = L"", at[24], c[60] = L"";
    const wchar_t *why, *title;
    int sev = 1, row = -1;
    {   /* the event's own time, in local time */
        SYSTEMTIME u, l;
        memset(&u, 0, sizeof u);
        int y, mo, d, h, mi, sc;
        lstrcpyW(at, e->when);
        if (swscanf(e->when, L"%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) == 6) {
            u.wYear = (WORD)y; u.wMonth = (WORD)mo; u.wDay = (WORD)d; u.wHour = (WORD)h; u.wMinute = (WORD)mi; u.wSecond = (WORD)sc;
            if (SystemTimeToTzSpecificLocalTime(NULL, &u, &l)) swprintf(at, 24, L"%02d/%02d %02d:%02d", l.wDay, l.wMonth, l.wHour, l.wMinute);
        }
    }
    if (e->n > 1) swprintf(tms, 24, L" \x00D7%d", e->n);
    switch (e->kind) {
    case EV_TDR:
        row = FR_GPU; title = L"The display driver was reset";
        why = L"Why: Windows restarts the display driver when the GPU stops answering for ~2 s (a TDR). With an undervolt this is the classic sign "
              L"of too little voltage; it can also be the game or the driver. It counts as a crash for the tuning in use.";
        swprintf(m, 240, L"The display driver stopped responding and was recovered%ls (%ls)", tms, at);
        break;
    case EV_DISK:
        row = FR_DRIVE;
        sev = e->id == 7 || e->id == 52 || e->id == 157 ? 2 : 1;
        title = e->id == 157 ? L"A drive disappeared" : L"A drive had a problem";
        why = e->id == 7 ? L"Why: Windows found a bad block. Back up what matters now, then look at the drive's health on this page."
            : e->id == 52 ? L"Why: the drive itself predicts that it will fail. Back up now and replace it."
            : e->id == 157 ? L"Why: Windows lost the drive while running. For an M.2 drive: the slot or its contact, or the drive. For a USB drive: the cable."
            : e->id == 129 ? L"Why: the drive did not answer in time and Windows reset it (a short freeze). Once is little; repeated ones point at the drive, its slot, its firmware or an unstable CPU / memory setting."
            : L"Why: a read or write had to be repeated or failed. Repeated ones point at the drive, its slot or cable.";
        swprintf(m, 240, L"Windows: %ls on %ls%ls (event %d, %ls)", e->id == 7 ? L"a bad block" : e->id == 52 ? L"a failure predicted" : e->id == 157 ? L"the drive was removed without warning" :
                 e->id == 129 ? L"the drive had to be reset" : L"a read / write problem", e->det[0] ? e->det : L"a drive", tms, e->id, at);
        break;
    case EV_NTFS:
        row = FR_DRIVE; sev = 2; title = L"A volume is damaged";
        why = L"Why: the file system's own structure doesn't add up: after a hard power-off, or a drive or memory that returns wrong data. Run: chkdsk C: /scan (the letter of the volume), and check the memory with the full check.";
        swprintf(m, 240, L"Windows: the file system on a volume is damaged%ls (event 55, %ls)", tms, at);
        break;
    case EV_BUGCHECK:
        title = L"There was a blue screen";
        why = L"Why: Windows stopped itself to protect the data. The first number is the kind: 0x124 is hardware (CPU, voltage), 0x1A / 0x50 often memory, 0x116 / 0x119 the graphics card or its driver.";
        swprintf(m, 240, L"Blue screen%ls: %.60ls (%ls)", tms, e->det[0] ? e->det : L"code unknown", at);
        break;
    case EV_UNCLEAN:
        title = L"The PC went down without shutting down";
        why = L"Why: a power cut, the reset or power button, a freeze, or a protection that switched the PC off (heat, power supply). If you didn't do it, look at what ran then: load on the GPU points at power, idle at the CPU's undervolt.";
        swprintf(m, 240, L"The PC restarted without shutting down%ls%ls%ls (%ls)", tms, e->det[0] ? L", blue screen " : L"", e->det, at);
        break;
    case EV_CPULIMIT:
        row = FR_CPU; title = L"The CPU is being held back";
        why = L"Why: the board's firmware limits the CPU's speed: heat (its own or the voltage regulators'), a power limit, or a BIOS setting.";
        swprintf(m, 240, L"The board's firmware limited the CPU's speed%ls (%ls)", tms, at);
        break;
    default: {
        int mem = e->id == 47 || e->bank >= 19;          /* memory controller banks sit high on Ryzen; 47 is memory by itself */
        int pci = e->id == 17 || e->det[0];
        int cpu = !pci && !mem;
        row = pci ? FR_SYS : mem ? FR_MEM : FR_CPU;
        if (pci && wcsstr(e->det, L"Radeon")) row = FR_GPU;
        if (pci && wcsstr(e->det, L"GeForce")) row = FR_GPU;
        sev = e->id == 18 || e->id == 20 ? 2 : 1;
        title = pci ? L"A PCIe error was corrected" : mem ? L"A memory error" : L"A CPU error";
        if (pci && sev == 2) title = L"A PCIe error";
        if (cpu && e->core >= 0) {                        /* APIC ids: two per core with SMT on */
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            const TcView *tv = tcView();
            int smt = tv->cpu.ncores > 0 && (int)si.dwNumberOfProcessors > tv->cpu.ncores ? 2 : tv->cpu.ncores > 0 ? 1 : 2;
            swprintf(c, 60, L" on core %d", e->core / smt);
        }
        why = pci ? L"Why: the PCIe link had to repeat data. Once is harmless; many point at a riser, a card or drive that isn't fully seated, or a link speed (Gen 5 / 4) the slot can't hold."
            : mem ? L"Why: a wrong bit in memory. The early sign of a memory profile (EXPO) that is a little too tight, before any crash."
            : L"Why: the core reported a wrong result to Windows. With Curve Optimizer on, that core's value is probably too low: raise it by 5. At stock settings, look at the memory profile first.";
        swprintf(m, 240, L"Hardware: %ls %ls%ls%ls%ls%ls (WHEA %d, %ls)", sev == 2 ? L"a fatal" : L"a corrected", pci ? L"PCIe error" : mem ? L"memory error" : L"CPU error", c,
                 e->det[0] ? L", " : L"", e->det, tms, e->id, at);
        InterlockedExchangeAdd(&g_wheaN30, e->n);
        break;
    }
    }
    faultEvent(row, e->n);
    /* a flood of the same corrected error: the sound once every ten minutes, the log every time */
    static ULONGLONG lastAt[8]; static int lastId[8];
    ULONGLONG now = GetTickCount64();
    int k = e->kind & 7, quiet = sev < 2 && lastAt[k] && lastId[k] == e->id && now - lastAt[k] < 600000;
    logWhy(sev >= 2 ? LG_ERR : LG_WARN, why, L"%ls", m);
    if (!quiet) { faultAlarm(sev, title, m); lastAt[k] = now; lastId[k] = e->id; }
    if (e->kind == EV_TDR) { tlCrash(); g_gpuResetAt = GetTickCount64(); }
}

/* what the fault watch looks at, once a second (2.9.154) */
static FaultFeed g_feed;
static void faultFeedTick(void)
{
#define f g_feed
    const FanView *fv = fanView();
    memset(&f, 0, sizeof f);
    f.cpu = !isnan(g_st.cpu) ? g_st.cpu : fv->ok ? fv->src[FSRC_CPU] : NAN;
    f.gpuOk = fv->ok && fv->gpuOk;
    f.gUse = f.gPow = f.gClk = f.gLanes = f.gThrT = -1;
    f.gHot = f.gMem = NAN;
    f.hub = g_st.state == LK_OK ? 1 : -1;
    static int hubSeen;
    if (g_st.state == LK_OK) hubSeen = 1;
    else if (hubSeen && (g_st.state == LK_ERROR || g_st.state == LK_NOTFOUND)) f.hub = 0;
#define FADD(nm, r, p, pu) do { if (f.nfan < 16) { FaultFan *q = &f.fan[f.nfan++]; lstrcpynW(q->name, nm, 40); q->rpm = r; q->pct = p; q->pump = pu; } } while (0)
    if (g_st.state == LK_OK) for (int i = 0; i < g_st.ndev; i++) {
        const LkDev *d = &g_st.dev[i];
        wchar_t nm[40];
        if (!d->hasSpeed) continue;
        if (d->isPump) swprintf(nm, 40, L"Pump"); else swprintf(nm, 40, L"%.28ls (hub %d)", d->name, d->channel);
        FADD(nm, d->rpm, d->pct, d->isPump);
    }
    if (fv->ok && GetTickCount64() - fv->at < 5000) {
        for (int i = 0; i < fv->nch && i < FAN_MAXCH; i++) {
            wchar_t nm[40];
            swprintf(nm, 40, L"%.30ls", fv->ch[i].name[0] ? fv->ch[i].name : L"Board fan");
            FADD(nm, fv->ch[i].rpm, fv->ch[i].pwm >= 0 ? (int)lroundf(fv->ch[i].pwm / 2.55f) : -1, 0);
        }
        if (f.gpuOk) FADD(L"GPU fans", fv->gRpm, fv->gPct, 0);
        f.gUse = fv->gUse; f.gPow = fv->gPow; f.gClk = fv->gClk; f.gLanes = fv->gLanes; f.gThrT = fv->gThrT;
        f.gHot = fv->gHot; f.gMem = fv->gMem;
        f.nssd = fv->nssd < 4 ? fv->nssd : 4;
        for (int i = 0; i < f.nssd; i++) {
            FaultSsd *d = &f.ssd[i];
            lstrcpynW(d->name, fv->srcSub[FSRC_SSD0 + i][0] ? fv->srcSub[FSRC_SSD0 + i] : fv->srcName[FSRC_SSD0 + i], 48);
            d->ok = fv->ssdHealth[i]; d->crit = fv->ssdCritWarn[i];
            d->spare = fv->ssdSpare[i]; d->spareMin = fv->ssdSpareMin[i]; d->used = fv->ssdUsed[i]; d->media = fv->ssdMedia[i];
        }
    }
#undef FADD
    faultTick(&f);
#undef f
}

/* the warranty report (2.9.156): one page in Documents, opened in the browser */
static void reportMake(void)
{
    static RepData d;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    int cs = 0;
    SYSTEMTIME t;
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    memset(&d, 0, sizeof d);
    d.nlink = pciNvmeLinks(d.link, 8);
    if (d.nlink < 0) { d.nlink = g_links.n > 0 ? g_links.n : 0; memcpy(d.link, g_links.l, sizeof d.link); }
    for (int i = 0; i < d.nlink; i++) repLink(&d.link[i]);
    d.feed = g_feed;
    d.whea = g_wheaN30; d.tdr = g_tdrN30; d.storage = g_stoN30; d.boots = g_bootN30;
    d.check = faultCheckLast(&cs);
    d.version = VSHOW(PANEL_VERSION);
    GetLocalTime(&t);
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, dir))) dir[0] = 0;
    swprintf(path, MAX_PATH, L"%ls\\Flux report %04d-%02d-%02d %02d%02d.html", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    int ok = dir[0] && repWrite(path, &d);
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
    if (!ok) { logAdd(LG_WARN, L"The warranty report couldn't be written to Documents"); redraw(); return; }
    logWhy(LG_INFO, L"Why: it holds the parts with their serial numbers, the drives' PCIe links over time, their health and every fault recorded, for the shop or the maker. Ctrl+P in the browser saves it as PDF.",
           L"Warranty report saved in Documents: %ls", wcsrchr(path, L'\\') + 1);
    /* through Explorer, so the browser doesn't run with Flux's administrator rights */
    wchar_t ex[MAX_PATH], cmd[2 * MAX_PATH + 8];
    GetWindowsDirectoryW(ex, MAX_PATH - 14);
    lstrcatW(ex, L"\\explorer.exe");
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" \"%ls\"", ex, path);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(ex, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    redraw();
}

/* ---- SSD heat (2.9.130): each NVMe drive counts by itself how often and how long it slowed down from heat. Panel keeps
 * the counts it last saw per drive; new ones while you use the PC are reported with the temperature then. */
typedef struct { unsigned t1c, t2c, t1s, t2s, wm, cm; } SsdSeen;
static int g_ssdNew[4];                              /* throttle events seen since Panel started, per drive */
static void ssdWatch(void)
{
    const FanView *fv = fanView();
    if (!fv->ok) return;
    for (int i = 0; i < fv->nssd && i < 4; i++) {
        if (!fv->ssdHealth[i]) continue;
        wchar_t key[80];
        swprintf(key, 80, L"Ssd_%ls", fv->srcSub[FSRC_SSD0 + i]);
        SsdSeen now = { fv->ssdTmt1Cnt[i], fv->ssdTmt2Cnt[i], fv->ssdTmt1S[i], fv->ssdTmt2S[i], fv->ssdWarnMin[i], fv->ssdCritMin[i] }, was;
        HKEY k; DWORD type, sz = sizeof was; int have = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            have = RegQueryValueExW(k, key, NULL, &type, (BYTE *)&was, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof was;
            RegCloseKey(k);
        }
        if (have && !memcmp(&was, &now, sizeof now)) continue;
        const wchar_t *nm = fv->srcName[FSRC_SSD0 + i];
        float t = fv->srcShow[FSRC_SSD0 + i] ? fv->srcHold[FSRC_SSD0 + i] : NAN;
        if (!have) {
            if (now.t1c || now.t2c || now.wm || now.cm)
                logWhy(LG_INFO, L"Why: these are the drive's own counters since it was made, read once now so that from here on only new slow-downs are reported.",
                       L"%ls %ls: in its life it slowed itself down from heat %u + %u times (%u s light, %u s heavy); %u min above its warning temperature",
                       nm, fv->srcSub[FSRC_SSD0 + i], now.t1c, now.t2c, now.t1s, now.t2s, now.wm);
        } else if (now.t1c > was.t1c || now.t2c > was.t2c || now.wm > was.wm || now.cm > was.cm) {
            unsigned d1 = now.t1c - was.t1c, d2 = now.t2c - was.t2c, ds = (now.t1s - was.t1s) + (now.t2s - was.t2s);
            wchar_t ts[16];
            if (!isnan(t)) swprintf(ts, 16, L"%.0f\x00B0", t); else lstrcpyW(ts, L"?");
            g_ssdNew[i] += (int)(d1 + d2);
            logWhy(d2 || now.cm > was.cm ? LG_WARN : LG_WARN,
                   L"Why: an NVMe drive slows its own reads and writes when it gets too hot, to protect itself. In a mini-ITX case the drive on the back of the board "
                   L"gets almost no air. Short light slow-downs during big copies or game installs are normal; heavy ones or many while playing are worth a heatsink or a thermal pad to the case.",
                   L"%ls %ls slowed itself down from heat: %u light + %u heavy, %u s in all (now %ls)", nm, fv->srcSub[FSRC_SSD0 + i], d1, d2, ds, ts);
            if (d2 || d1 >= 3) { g_hotAlert = 1; regSet(L"HotAlertOn", 1); }
        }
        if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(k, key, 0, REG_BINARY, (const BYTE *)&now, sizeof now);
            RegCloseKey(k);
        }
    }
}

/* ---- stuck sensors (2.9.130): the fan loop stops believing a reading that has not moved while everything around it did */
static void sensorWatch(void)
{
    const FanView *fv = fanView();
    static int was[FSRC_N];
    if (!fv->ok) return;
    for (int i = 0; i < FSRC_N; i++) {
        if (fv->srcStuck[i] == was[i]) continue;
        was[i] = fv->srcStuck[i];
        const wchar_t *nm = fv->srcName[i][0] ? fv->srcName[i] : L"A sensor";
        int follow = 0;                                  /* 1.1.14: does a fan curve follow it? if none, it is only a note */
        for (int t = 0; t < FAN_NT; t++) {
            const FanCurve *c = &g_fcfg.c[t];
            if (c->mix == FMIX_ONE ? c->src == i : (c->mask >> i & 1)) follow = 1;
        }
        if (fv->srcStuck[i] && !follow) {
            logWhy(LG_INFO, L"Why: a real temperature always moves a little. No fan follows this reading, so nothing changes; Flux only notes it.",
                   L"%ls: its reading hasn't moved for a while (no fan follows it)", nm);
        } else if (fv->srcStuck[i]) {
            logWhy(LG_WARN, L"Why: a real temperature always moves a little, and the readings around it moved. A frozen value can be a sensor or driver that stopped updating; "
                            L"trusting it could leave the fans slow while things heat up, so the curves that follow it run at full speed until it moves again.",
                   L"%ls: its reading has not changed for a long time: not trusted (the fans following it run safe)", nm);
            g_hotAlert = 1; regSet(L"HotAlertOn", 1);
        } else logAdd(LG_INFO, L"%ls: its reading moves again: trusted again", nm);
    }
}

/* ---- 1.1.22: "the screen lost signal" vs "the GPU crashed". Every 5 s the active monitors (their names, as Windows gets
 * them from the monitor) are compared with the last list. A monitor that goes is judged a minute later, when every sign
 * of a GPU driver reset has had time to arrive (Flux's own GPU tuning seeing stock values, Windows' display timeout
 * event 4101, a new WATCHDOG report in C:\Windows\LiveKernelReports): with one within a minute of the loss, the screen
 * went dark because of the crash; without, the GPU kept running and it is the screen, its cable or its port (or it was
 * switched off, which outside a game is just noted). A monitor back within seconds is a link drop-out. */
#define MON_MAX 8
typedef struct { wchar_t name[64]; LUID ad; UINT32 id; } MonId;
typedef struct { MonId m; ULONGLONG at; int game, judged; } MonLost;
static MonId g_mon[MON_MAX];
static int g_monN = -1;
static MonLost g_monLost[MON_MAX];
static int g_monLostN;
static int monList(MonId *out, int max)
{
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np || np > 64 || nm > 128) return -1;
    DISPLAYCONFIG_PATH_INFO pa[64];
    DISPLAYCONFIG_MODE_INFO mo[128];
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, pa, &nm, mo, NULL) != ERROR_SUCCESS) return -1;
    int n = 0;
    for (UINT32 i = 0; i < np && n < max; i++) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME tn;
        memset(&tn, 0, sizeof tn);
        tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tn.header.size = sizeof tn;
        tn.header.adapterId = pa[i].targetInfo.adapterId;
        tn.header.id = pa[i].targetInfo.id;
        MonId *m = &out[n];
        memset(m, 0, sizeof *m);
        m->ad = pa[i].targetInfo.adapterId; m->id = pa[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tn.header) == ERROR_SUCCESS && tn.monitorFriendlyDeviceName[0]) lstrcpynW(m->name, tn.monitorFriendlyDeviceName, 64);
        else swprintf(m->name, 64, L"Screen %u", (unsigned)m->id);
        int dup = 0;
        for (int j = 0; j < n; j++) if (out[j].id == m->id && out[j].ad.LowPart == m->ad.LowPart && out[j].ad.HighPart == m->ad.HighPart) dup = 1;
        if (!dup) n++;
    }
    return n;
}
static int monSame(const MonId *a, const MonId *b) { return a->id == b->id && !lstrcmpW(a->name, b->name); }   /* adapter LUIDs change with a driver reset */
static void monDur(ULONGLONG ms, wchar_t *o, int n)
{
    ULONGLONG sN = ms / 1000;
    if (sN < 60) swprintf(o, n, L"%llu s", sN);
    else if (sN < 3600) swprintf(o, n, L"%llu min %llu s", sN / 60, sN % 60);
    else swprintf(o, n, L"%llu h %llu min", sN / 3600, sN / 60 % 60);
}
/* a new WATCHDOG report (a GPU driver timeout, LiveKernelEvent 141 / 117) since the last look: logged, and counted as a
 * reset. The first look only learns the newest one (older crashes were already seen, or not ours to report now). */
static void lkrScan(void)
{
    static ULONGLONG seen = (ULONGLONG)-1;
    if (seen == (ULONGLONG)-1) {
        HKEY k; DWORD ty, sz = sizeof seen;
        seen = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"LkrSeen", NULL, &ty, (BYTE *)&seen, &sz) != ERROR_SUCCESS || ty != REG_QWORD) seen = 0;
            RegCloseKey(k);
        }
        if (!seen) seen = 1;                             /* never looked: learn the newest without a log line */
    }
    wchar_t dir[MAX_PATH], pat[MAX_PATH];
    if (!GetWindowsDirectoryW(dir, MAX_PATH)) return;
    swprintf(pat, MAX_PATH, L"%ls\\LiveKernelReports\\WATCHDOG\\*.dmp", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { if (seen == 1) seen = 2; return; }
    ULONGLONG best = 0; wchar_t bestName[MAX_PATH] = L"";
    do {
        ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (t > best) { best = t; lstrcpynW(bestName, fd.cFileName, MAX_PATH); }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (!best || best <= seen) { if (seen == 1) seen = 2; return; }
    int first = seen == 1;                               /* never looked before: learn it, no line */
    seen = best;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"LkrSeen", 0, REG_QWORD, (const BYTE *)&seen, sizeof seen);
        RegCloseKey(k);
    }
    if (first) return;
    ULONGLONG nowT = GetTickCount64();
    int known = g_gpuResetAt && nowT - g_gpuResetAt < 180000;
    g_logDetail = L"Why: Windows writes a WATCHDOG report when the display driver stops answering (LiveKernelEvent 141: the GPU hung; 117: "
                  L"Windows reset the driver). In a game with an undervolt this is the classic sign of a little too little voltage.";
    logAdd(known ? LG_INFO : LG_WARN, known ? L"Windows' report of that GPU driver reset: %ls" : L"GPU driver timeout recorded by Windows (%ls): the GPU hung and the driver was reset", bestName);
    if (!known) { g_gpuResetAt = nowT; tlCrash(); g_hotAlert = 1; regSet(L"HotAlertOn", 1); }
}
static void monJudge(MonLost *l, ULONGLONG nowT, int back)
{
    int crash = g_gpuResetAt && g_gpuResetAt + 60000 >= l->at && g_gpuResetAt <= nowT;
    wchar_t d[32];
    monDur(nowT - l->at, d, 32);
    if (crash) {
        g_logDetail = L"Why: when the GPU driver resets, every screen goes dark for a moment; a fast screen on DisplayPort with DSC (like 480 Hz) "
                      L"often stays on \"no signal\" afterwards, while a simpler one comes back. Win+Ctrl+Shift+B or switching the screen off and on usually brings it back.";
        logAdd(LG_WARN, back ? L"%ls lost signal for %ls because the GPU driver reset (see above)" : L"%ls lost signal because the GPU driver reset (see above)", l->m.name, d);
    } else if (back) {
        g_logDetail = L"Why: the screen disappeared from Windows and came back within seconds, and the GPU kept running (no driver reset). "
                      L"That is the link between the card and the screen: the cable (best a certified DP 2.1 one at 480 Hz), its plugs, the port, or the screen's firmware.";
        logAdd(l->game ? LG_WARN : LG_INFO, L"%ls dropped out for %ls and came back; the GPU was fine: the cable or the link%ls", l->m.name, d, l->game ? L" (during a game)" : L"");
    } else if (l->game) {
        g_logDetail = L"Why: the screen disappeared from Windows during a game, and nothing says the GPU crashed (no driver reset, no Windows timeout record). "
                      L"So it is the screen, its cable or its port, not the graphics card. Try another cable or port; check the screen's firmware.";
        logAdd(LG_WARN, L"%ls lost signal during a game while the GPU kept running: the screen, its cable or its port (not the graphics card)", l->m.name);
        g_hotAlert = 1; regSet(L"HotAlertOn", 1);
    } else logAdd(LG_INFO, L"%ls is off or disconnected (the GPU is fine)", l->m.name);
    l->judged = 1;
}
static void monTick(void)
{
    static unsigned n;
    ULONGLONG nowT = GetTickCount64();
    if (++n % 30 == 0) lkrScan();
    if (n % 5) return;
    MonId cur[MON_MAX];
    int cn = monList(cur, MON_MAX);
    if (cn < 0) return;
    if (g_monN < 0) { memcpy(g_mon, cur, sizeof cur); g_monN = cn; return; }
    if (cn == 0) return;                                 /* every screen gone at once: a mode change in progress, or all off */
    for (int i = 0; i < g_monN; i++) {                   /* gone */
        int still = 0;
        for (int j = 0; j < cn; j++) if (monSame(&g_mon[i], &cur[j])) still = 1;
        if (!still && g_monLostN < MON_MAX) {
            MonLost *l = &g_monLost[g_monLostN++];
            l->m = g_mon[i]; l->at = nowT; l->game = osdGame(); l->judged = 0;
        }
    }
    for (int j = 0; j < cn; j++) {                       /* back */
        for (int i = 0; i < g_monLostN; i++) if (monSame(&g_monLost[i].m, &cur[j])) {
            MonLost *l = &g_monLost[i];
            if (!l->judged) { lkrScan(); monJudge(l, nowT, 1); }
            else { wchar_t d[32]; monDur(nowT - l->at, d, 32); logAdd(LG_INFO, L"%ls is back (after %ls)", l->m.name, d); }
            g_monLost[i] = g_monLost[--g_monLostN];
            break;
        }
    }
    for (int i = 0; i < g_monLostN; i++)                 /* judged a minute after it went */
        if (!g_monLost[i].judged && nowT - g_monLost[i].at >= 60000) { lkrScan(); monJudge(&g_monLost[i], nowT, 0); }
    for (int i = g_monLostN - 1; i >= 0; i--)            /* gone for an hour: unplugged for good, not a loss any more */
        if (g_monLost[i].judged && nowT - g_monLost[i].at >= 3600000) g_monLost[i] = g_monLost[--g_monLostN];
    memcpy(g_mon, cur, sizeof cur); g_monN = cn;
    faultMonitorsGone(g_monLostN);
}

/* ---- 1.1.22 throttling: while the GPU is busy (90%+ in use, in a game or a load), its clock against the session's typical
 * clock. A dip under 85% of it for 5 s or more is put down to what held it back: heat (hotspot 105+ or GPU 95+), the power
 * limit (at the session's top power), or neither. Heat and unexplained dips go to the log when they happen (at most one line
 * per kind every 10 minutes); power-limit dips are normal with a lowered limit and are only counted. The CPU at its
 * limit (95 C on the 9800X3D) goes to the log too. When the session ends (30 s without load), one line sums it up.
 * Only the readings Flux already has (the overlay's GPU numbers every second). */
typedef struct {
    int on; ULONGLONG start, lastAct, lastTh, lastUnk, lastCpu;
    DWORD busyS, plS, thS, cpuS; int pwrPct, hasPct;
    unsigned clkH[160], pwH[300];
    int run, runTh, runPl; float runMinClk;
    int dPl, dTh, dUnk;
    float maxHot, maxEdge, maxCpu; int cpuRun;
} ThrSess;
static ThrSess g_thr;
static int thrOn(void) { return g_thr.on; }
static int thrPct(const unsigned *h, int nb, DWORD tot, float q)
{
    DWORD want = (DWORD)(tot * q), acc = 0;
    for (int i = 0; i < nb; i++) { acc += h[i]; if (acc > want) return i; }
    return nb - 1;
}
static void thrEnd(ULONGLONG nowT)
{
    ThrSess *t = &g_thr;
    if (t->busyS >= 300) {
        wchar_t d[32], pl[40] = L"", l[400];
        monDur(nowT - t->start, d, 32);
        int med = thrPct(t->clkH, 160, t->busyS, 0.5f) * 25 + 12, cap = thrPct(t->pwH, 300, t->busyS, 0.95f) * 2 + 1;
        if (t->hasPct) swprintf(pl, 40, L", power limit %+d%%", t->pwrPct);
        swprintf(l, 400, L"Game session %ls: GPU busy %lu min, at its power limit %.0f%% of it (about %d W%ls), typical clock %d MHz \x00B7 "
                         L"clock dips: %d at the power limit, %d from heat, %d unexplained \x00B7 hottest: hotspot %.0f\x00B0, GPU %.0f\x00B0, CPU %.0f\x00B0%ls",
                 d, (unsigned long)(t->busyS / 60), 100.0f * t->plS / t->busyS, cap, pl, med, t->dPl, t->dTh, t->dUnk,
                 t->maxHot, t->maxEdge, t->maxCpu, t->cpuS ? L" \x00B7 the CPU reached its limit" : L"");
        g_logDetail = L"Why: with a lowered power limit the GPU spends much of a game at that limit, and its clock moves with the scene: that is normal "
                      L"and costs only what the limit costs. Dips from heat mean the cooling can't keep up; unexplained ones are worth a look if they come with stutter.";
        logAdd(t->dTh || t->cpuS ? LG_WARN : LG_INFO, L"%ls", l);
    }
    memset(t, 0, sizeof *t);
}
static void thrTick(void)
{
    ThrSess *t = &g_thr;
    const OsdView *ov = osdView();
    const FanView *fv = fanView();
    ULONGLONG nowT = GetTickCount64();
    float hot = fv->ok && fv->srcShow[FSRC_GHOT] && !fv->srcStuck[FSRC_GHOT] ? fv->src[FSRC_GHOT] : NAN;
    float edge = fv->ok && fv->srcShow[FSRC_GEDGE] && !fv->srcStuck[FSRC_GEDGE] ? fv->src[FSRC_GEDGE] : NAN;
    float cpu = fv->ok && fv->srcShow[FSRC_CPU] && !fv->srcStuck[FSRC_CPU] ? fv->src[FSRC_CPU] : NAN;
    int have = ov->ok && ov->gpuOk && (ov->gHas & GO_CLK) && (ov->gHas & GO_USE) && (ov->gHas & GO_PWR);
    float p = have ? (float)ov->gPwr : NAN;
    int busy = have && ov->gUse >= 90 && ov->gClk > 0 && p > 0;
    int act = osdGame() || (busy && p >= 150);
    if (!t->on) {
        if (!act) return;
        memset(t, 0, sizeof *t);
        t->on = 1; t->start = nowT;
        t->maxHot = t->maxEdge = t->maxCpu = -1000;
    }
    if (act) t->lastAct = nowT;
    else if (nowT - t->lastAct > 30000) { thrEnd(nowT); return; }
    const GtView *gv = gtView();
    int pct = gv->ok && gv->cur.ok && gv->cur.has[GK_POWER] ? gv->cur.val[GK_POWER] : 0, hp = gv->ok && gv->cur.ok && gv->cur.has[GK_POWER];
    if (t->busyS && (hp != t->hasPct || pct != t->pwrPct)) {   /* the power limit changed: the old top power means nothing now */
        memset(t->clkH, 0, sizeof t->clkH); memset(t->pwH, 0, sizeof t->pwH); t->busyS = t->plS = 0; t->run = 0;
    }
    t->pwrPct = pct; t->hasPct = hp;
    if (!isnan(hot) && hot > t->maxHot) t->maxHot = hot;
    if (!isnan(edge) && edge > t->maxEdge) t->maxEdge = edge;
    if (!isnan(cpu) && cpu > t->maxCpu) t->maxCpu = cpu;
    if (!isnan(cpu) && cpu >= 95.0f) {                   /* the 9800X3D's limit: it lowers its clocks to stay there */
        t->cpuS++;
        if (++t->cpuRun == 3 && (!t->lastCpu || nowT - t->lastCpu >= 600000)) {
            t->lastCpu = nowT;
            g_logDetail = L"Why: the CPU holds itself at 95\x00B0 by lowering its clocks, so in a CPU-heavy game the FPS can drop. The cooler (pump, fans, liquid) is the place to look.";
            logAdd(LG_WARN, L"CPU reached its temperature limit (%.0f\x00B0): it lowers its clocks to stay there", cpu);
        }
    } else t->cpuRun = 0;
    if (!busy) { t->run = 0; return; }                   /* not busy (a menu, a loading screen): low clocks are not throttling */
    int ci = ov->gClk / 25, pi = (int)(p / 2);
    t->clkH[ci < 160 ? ci : 159]++; t->pwH[pi < 300 ? pi : 299]++; t->busyS++;
    if (t->busyS < 60) return;                           /* the typical clock needs a minute of load first */
    float med = thrPct(t->clkH, 160, t->busyS, 0.5f) * 25.0f + 12.0f, cap = thrPct(t->pwH, 300, t->busyS, 0.95f) * 2.0f + 1.0f;
    int atPl = p >= cap * 0.97f, heat = (!isnan(hot) && hot >= 105.0f) || (!isnan(edge) && edge >= 95.0f);
    if (atPl) t->plS++;
    if (heat) t->thS++;
    if (ov->gClk < med * 0.85f) {
        if (!t->run++) { t->runTh = t->runPl = 0; t->runMinClk = (float)ov->gClk; }
        if (heat) t->runTh = 1;
        if (atPl) t->runPl = 1;
        if (ov->gClk < t->runMinClk) t->runMinClk = (float)ov->gClk;
        return;
    }
    if (t->run >= 5) {                                   /* a dip of 5 s or more has ended: what held the clock back */
        if (t->runTh) {
            t->dTh++;
            if (!t->lastTh || nowT - t->lastTh >= 600000) {
                t->lastTh = nowT;
                g_logDetail = L"Why: the GPU lowers its clock when the hotspot nears its limit (about 110\x00B0) or the GPU itself gets very hot. More GPU fan, "
                              L"more case airflow, or a look at the paste helps.";
                logAdd(LG_WARN, L"GPU throttled from heat for %d s: clock down to %.0f MHz (typical %.0f), hotspot %.0f\x00B0", t->run, t->runMinClk, med, t->maxHot);
            }
        } else if (t->runPl) t->dPl++;
        else {
            t->dUnk++;
            if (!t->lastUnk || nowT - t->lastUnk >= 600000) {
                t->lastUnk = nowT;
                g_logDetail = L"Why: the clock fell while the GPU was busy, not hot and not at its power limit. It can be the game itself (a CPU-bound scene), "
                              L"the driver, or the voltage curve with an undervolt.";
                logAdd(LG_INFO, L"GPU clock dipped for %d s to %.0f MHz (typical %.0f) with no heat and not at the power limit", t->run, t->runMinClk, med);
            }
        }
    }
    t->run = 0;
}

/* once a second, shown or not: changes of state become log lines */
static void statusTick(void)
{
    thrTick();
    monTick();
    hdTick();
    { static int n; if (++n % 10 == 0) ssdWatch(); }
    sensorWatch();
    static int lastHub = -1, lastCtl[FAN_NT] = { -1, -1 }, lastGt = -1, lastTcBad = -1, lastRt = -1, lastNcf = -1, lastSt = -1, lastLoop = 0;
    static wchar_t lastMsg[80];
    const FanView *fv = fanView();
    const GtView *gv = gtView();
    const TcView *tv = tcView();
    const OsdView *ov = osdView();
    if (g_st.state != lastHub) {
        static const wchar_t *const hn[] = { L"connecting", L"connected", L"paused: iCUE is running", L"not found", L"not answering" };
        int s = g_st.state;
        const wchar_t *nm = s == LK_OK ? hn[1] : s == LK_ICUE ? hn[2] : s == LK_NOTFOUND ? hn[3] : s == LK_ERROR ? hn[4] : hn[0];
        logAdd(s == LK_OK || lastHub < 0 ? LG_INFO : s == LK_ERROR ? LG_ERR : LG_WARN, L"AIO hub: %ls", nm);
        lastHub = s;
    }
    if (fv->ok) {
        static const wchar_t *const fn[FAN_NT] = { L"Chassis fan", L"GPU fan", L"Radiator fans (CPU_FAN)" };
        for (int t = 0; t < FAN_NT; t++) {
            int c = fv->ctl[t];
            if (c == lastCtl[t]) continue;
            const wchar_t *d = c == FCTL_ON ? L"controlled by Flux" : c == FCTL_WAIT ? L"waiting (start delay)" : c == FCTL_SAFE ? L"SAFE MODE: sensor lost, 100%" :
                               c == FCTL_BLOCKED ? L"blocked: Fan Control is running" : c == FCTL_ERR ? L"write failed" : c == FCTL_NA ? L"not available" : L"BIOS / driver";
            logAdd(c == FCTL_SAFE || c == FCTL_ERR ? LG_ERR : c == FCTL_BLOCKED ? LG_WARN : LG_INFO, L"%ls: %ls", fn[t], d);
            lastCtl[t] = c;
        }
        static int lastGl;
        if (fv->gpuGlitch != lastGl) {
            if (fv->gpuGlitch > lastGl) logAdd(LG_WARN, L"GPU fan: a reading from the AMD driver failed; Flux kept control with the last reading (%d so far)", fv->gpuGlitch);
            lastGl = fv->gpuGlitch;
        }
        int stalled = GetTickCount64() - fv->at > 8000;
        static int healGaveUp;
        if (GetTickCount64() - fv->at > 20000 && !healGaveUp) {
            wchar_t why[120];
            swprintf(why, 120, L"Fan loop stuck for 20 s in: %ls", fanLoopStep());
            if (healAllowed()) selfRestart(why, L"--healed");
            healGaveUp = 1;
            logAdd(LG_ERR, L"%ls. Restarted 3 times in 30 minutes already: the front and top fans stay with the BIOS until Windows restarts", why);
        }
        if (stalled != lastLoop) {
            if (stalled) logAdd(LG_ERR, L"Fan loop stopped answering \x00B7 stuck in: %ls", fanLoopStep());
            else logAdd(LG_INFO, L"Fan loop running again");
            lastLoop = stalled;
        }
        static int lastWd;
        int wd = fanWatchdogTrips();
        if (wd != lastWd) { if (wd > lastWd) logAdd(LG_WARN, L"Front and top fans handed back to the BIOS until the fan loop runs again"); lastWd = wd; }
    }
    {   /* 1.1.22: a driver reset answered with a re-apply of the same profile */
        static int lastResets;
        if (gv->ok && gv->resets != lastResets) {
            if (gv->resets > lastResets) {
                wchar_t a[96];
                gtSummary(&gv->applied, a, 96);
                g_logDetail = L"Why: the driver reset the GPU (a TDR: it stopped answering for ~2 s), which puts the tuning back to stock. "
                              L"You chose to keep your profile after a crash, so Flux writes it again once the driver has settled. "
                              L"3 resets within 15 minutes stop that (a loop). If it keeps happening in one game, a little less undervolt helps.";
                logAdd(LG_WARN, gv->state == GT_CRASH ? L"GPU driver reset: the 3rd in 15 minutes, so the profile (%ls) is not applied again until Apply"
                                                     : L"GPU driver reset: the tuning went to stock; Flux applies the same profile again in 10 s (%ls)", a);
                tlCrash();
                g_gpuResetAt = GetTickCount64();
            }
            lastResets = gv->resets;
        }
    }
    if (gv->ok && gv->state != lastGt) {
        static const wchar_t *const gn[] = { L"not applied", L"waiting for the start delay", L"profile applied", L"re-applied after an outside change",
                                             L"blocked: MSI Afterburner is running", L"crashed again and again (3 driver resets in 15 minutes, or 3 starts in a row after a crash): not applied again until Apply",
                                             L"paused: changed from outside 3 times in a minute", L"apply failed (Copy diagnostics on the GPU tab)", L"no Radeon with manual tuning",
                                             L"not taken by the card (a value past what the driver allows): not applied again" };
        int s = gv->state;
        if (s == GT_CRASH && (gv->resets || gv->crashStarts >= 3)) {   /* 1.1.22: the 3rd reset: already counted above. 1.1.29: nor the */
                                                         /* start-up loop guard: those crashes were counted when they happened */
        } else if (s == GT_CRASH) {                      /* 2.9.129: counted for the tuning that was in force */
            if (GetTickCount64() > 90000) { if (!regGet(L"TlCounted", 0)) { tlCrash(); regSet(L"TlCounted", 1); } }   /* seen live, once */
            else if (regGet(L"TlCounted", 0)) regSet(L"TlCounted", 0);              /* at start: counted when it happened */
            else tlCrash();                                                         /* at start, not seen then (the PC froze) */
        } else if (s == GT_APPLIED) regSet(L"TlCounted", 0);
        if (s == GT_REJECTED) { ARGB cc; logAdd(LG_WARN, L"GPU tuning: %ls", gtStatus(gv, &cc)); }
        else if (s >= 0 && s <= GT_NA)
            logAdd(s == GT_CRASH || s == GT_ERROR ? LG_ERR : s == GT_BLOCKED || s == GT_PAUSED || s == GT_REAPPLIED ? LG_WARN : LG_INFO, L"GPU tuning: %ls", gn[s]);
        lastGt = s;
    }
    if (tv->ok && tv->tracked) {
        int b = tv->bad != 0;
        if (b != lastTcBad) { logAdd(b ? LG_WARN : LG_INFO, b ? L"CPU/RAM: %d setting(s) differ from the saved setup" : L"CPU/RAM: matches the saved setup", tv->bad); lastTcBad = b; }
    }
    if (ov->ok) {
        int rt = g_osd.on ? ov->rtssProc : -2;
        if (rt != lastRt) {
            if (g_osd.on) logAdd(ov->rtssProc ? LG_INFO : LG_WARN, ov->rtssProc ? L"Game Overlay: RTSS is running" : L"Game Overlay: RTSS is not running");
            lastRt = rt;
        }
        if (ov->ncf != lastNcf) {
            if (ov->ncf) {
                wchar_t l[128];
                l[0] = 0;
                for (int i = 0; i < ov->ncf; i++) { if (i) wcsncat(l, L", ", 127 - wcslen(l)); wcsncat(l, ov->cf[i].name, 127 - wcslen(l)); }
                logAdd(LG_WARN, L"Other software running: %ls", l);
            } else if (lastNcf > 0) logAdd(LG_INFO, L"No other conflicting software running");
            lastNcf = ov->ncf;
        }
    }
    wchar_t sm[80];
    int st = statusEval(sm, 80);
    if (st != lastSt && st != ST_CHECKING) {
        if (st == ST_OK) logAdd(LG_INFO, lastSt == ST_CHECKING || lastSt < 0 ? L"Start-up checks passed" : L"All checks pass again");
        lastSt = st;
    } else if (st == ST_CHECKING && lastSt < 0) lastSt = ST_CHECKING;
    (void)lastMsg;
}
