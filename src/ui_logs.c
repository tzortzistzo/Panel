/* ui_logs.c - the Logs page: Health on the left, the log on the right, Flux's own use of the PC.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ---- the Logs page (2.9.130): on the left what Panel watches and how each stands, on the right the log, newest first,
 * each line with the reasoning under it */
static int g_logFilt;                                 /* 0 all, 1 warnings and errors */
static volatile LONG g_stoN30 = -1, g_bootN30 = -1;
static volatile LONG g_evtRecount;                     /* 1.1.13: Logs > Clear: count the 30 days again now, from the clear on */     /* 2.9.154: storage problems; blue screens and unclean restarts */
static volatile LONG g_wheaN30, g_tdrN30;            /* defined with the hardware-event thread below */
static int g_ssdNew[4];
/* ---- Flux's own use of the PC (2.9.144): memory, CPU, GDI objects, handles, threads, every 10 s. Over a limit, or memory
 * that keeps growing, goes to the log once with the numbers (a leak shows long before anything goes wrong). */
static struct { ULONGLONG at; float mb, cpu, base; DWORD gdi, user, handles, threads; int bad; } g_self;
static void selfTick(void)
{
    static ULONGLONG lastAt, lastCpu, startAt;
    static unsigned warned;                           /* bit per kind, once per run */
    static float cpuAvg = -1;
    ULONGLONG now = GetTickCount64();
    if (!startAt) startAt = now;
    if (lastAt && now - lastAt < 10000) return;
    PROCESS_MEMORY_COUNTERS_EX pm;
    memset(&pm, 0, sizeof pm);
    pm.cb = sizeof pm;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof pm)) g_self.mb = pm.PrivateUsage / 1048576.0f;
    FILETIME c, e, k, u;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        ULONGLONG cpu = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        if (lastAt && now > lastAt) {
            float p = (float)(cpu - lastCpu) / 10000.0f / (float)(now - lastAt) * 100.0f / (si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1);
            g_self.cpu = p;
            cpuAvg = cpuAvg < 0 ? p : cpuAvg * 0.95f + p * 0.05f;   /* ~3 minutes */
        }
        lastCpu = cpu;
    }
    g_self.gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    g_self.user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    DWORD hc = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &hc)) g_self.handles = hc;
    {
        HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (sn != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te;
            te.dwSize = sizeof te;
            DWORD n = 0, me = GetCurrentProcessId();
            if (Thread32First(sn, &te)) do { if (te.th32OwnerProcessID == me) n++; } while (Thread32Next(sn, &te));
            CloseHandle(sn);
            g_self.threads = n;
        }
    }
    lastAt = now;
    g_self.at = now;
    if (!g_self.base && now - startAt > 600000) g_self.base = g_self.mb;   /* settled, 10 minutes in */
    int bad = 0;
#define SELFWARN(bit, cond, why, ...) do { if (cond) { bad = 1; if (!(warned & (bit))) { warned |= (bit); logWhy(LG_WARN, why, __VA_ARGS__); } } } while (0)
    SELFWARN(1, g_self.mb > 100, L"Why: Flux normally needs 20-40 MB. More than 100 MB means something inside keeps memory it should give back. "
             L"Restarting Flux frees it; the numbers help find the cause.", L"Flux itself: %.0f MB of memory (normal: 20-40 MB)", g_self.mb);
    SELFWARN(2, g_self.base > 0 && g_self.mb > g_self.base + 40, L"Why: the memory Flux uses grows steadily instead of staying level: the sign of a leak, long "
             L"before it gets big.", L"Flux itself: memory grew from %.0f to %.0f MB since start", g_self.base, g_self.mb);
    SELFWARN(4, g_self.gdi > 3000, L"Why: GDI objects are fonts, pens and bitmaps for drawing; Windows stops a program at 10,000. Growing ones are a drawing leak.",
             L"Flux itself: %lu GDI objects (normal: under 1,000)", g_self.gdi);
    SELFWARN(8, g_self.handles > 3000, L"Why: handles are files, threads and events Flux holds open; a growing count is a leak.",
             L"Flux itself: %lu handles (normal: under 1,500)", g_self.handles);
    SELFWARN(16, cpuAvg > 2.0f && now - startAt > 300000, L"Why: Flux reads its sensors once a second and should stay well under 1% of the CPU; more on average "
             L"for minutes means a loop is spinning (or the window is repainting all the time).", L"Flux itself: %.1f%% CPU on average for the last minutes", cpuAvg);
    SELFWARN(32, g_self.threads > 60, L"Why: Flux runs about 10-20 threads; many more means threads are started and never end.",
             L"Flux itself: %lu threads (normal: 10-20)", g_self.threads);
#undef SELFWARN
    g_self.bad = bad;
}
#define HRH HRH_                                       /* a Health row: thirteen fit since 2.9.154 */
/* small words with real spaces between them: at this size Manrope's own space is two or three pixels and the words run together.
 * Returns the width; draws when c isn't 0 (2.9.161) */
static float wordsText(const wchar_t *s, float x, float y, float h, ARGB c)
{
    float at = 0, gap = typeSize(11) * 0.34f;
    g_words = 1;
    while (*s) {
        while (*s == L' ') s++;
        wchar_t w[120];
        int n = 0;
        while (s[n] && s[n] != L' ' && n < 119) { w[n] = s[n]; n++; }
        if (!n) break;
        w[n] = 0;
        s += n;
        float ww = textW(w, 11, 0);
        if (at > 0) at += gap;
        if (c) text(w, x + at, y, ww + 6, h, 11, 0, c, 0);
        at += ww;
    }
    g_words = 0;
    return at;
}
static void healthRow(float x, float y, const wchar_t *name, const wchar_t *state, ARGB dot, int first)
{
    if (!first) sep(x, y);
    fillRR(x + 16, y + HRH / 2.0f - 4, 8, 8, 4, dot);
    text(name, x + 32, y, 106, HRH, 12.5f, 1, T.text, 0);
    float sx = x + 142, w = COLW - 142 - 12;
    if (wordsText(state, 0, 0, 0, 0) <= w) { wordsText(state, sx, y, HRH, T.sub); return; }
    /* a longer one: two lines, broken at a middle dot where one fits */
    wchar_t a[240];
    const wchar_t *b = NULL;
    lstrcpynW(a, state, 240);
    for (int pass = 0; pass < 2 && !b; pass++)
        for (int i = lstrlenW(a) - 1; i > 0 && !b; i--) {
            if (a[i] != L' ' || (!pass && a[i + 1] != 0xB7)) continue;
            a[i] = 0;
            if (wordsText(a, 0, 0, 0, 0) <= w && (pass || i * 3 > lstrlenW(state))) b = state + i + 1; else a[i] = L' ';
        }
    if (b && b[0] == 0xB7 && b[1] == L' ') b += 2;
    wordsText(a, sx, y + 2.5f, 17, T.sub);
    if (b) wordsText(b, sx, y + 19.5f, 17, T.sub);
}
static void logClearAll(void)
{
    g_logCount = 0; g_logHead = 0; g_logUnseen = 0;
    g_hotAlert = 0; regSet(L"HotAlertOn", 0);
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"EvtClearedAt", 0, REG_QWORD, (const BYTE *)&now, sizeof now);
        RegCloseKey(k);
    }
    InterlockedExchange(&g_wheaN30, 0); InterlockedExchange(&g_tdrN30, 0);
    InterlockedExchange(&g_stoN30, 0); InterlockedExchange(&g_bootN30, 0);
    InterlockedExchange(&g_evtRecount, 1);
    faultEventsClear();
    logAdd(LG_INFO, L"Log cleared: the Windows log counts from now on");
    logRefresh();
    redraw();
}

static void paintLogs(void)
{
    float x = LCOL;
    const ARGB OK = ARGBC(0x10B981), WARN = C_AMBER, NONE = T.faint, BAD = C_RED;
    sectionTitleSub(L"Health", L"what Flux watches", x, SEC_Y);
    const float rh = HRH;
    int nrows = 16;                                      /* 1.1.22: + drives at rest */
    group(x, G_Y, nrows * rh);
    float y = G_Y;
    wchar_t st[240];
    /* the fault watch (faults.c, 2.9.154): what is wrong now, against what this PC normally is */
    {
        static const wchar_t *const fn[FR_N] = { L"GPU", L"CPU", L"Memory", L"Drive health", L"Fans and pump", L"PC" };
        for (int i = 0; i < FR_N; i++) {
            const FaultRow *f = faultRow(i);
            healthRow(x, y, fn[i], f->text, f->st == FS_BAD ? BAD : f->st == FS_WARN ? WARN : f->st == FS_OK ? OK : NONE, i == 0);
            y += rh;
        }
    }
    /* 1 the GPU tuning in use */
    {
        TlRec *r = tlCur();
        if (r) swprintf(st, 160, L"%+d mV \x00B7 %+d MHz \x00B7 %+d%% \x00B7 %.1f h played \x00B7 %u crash%ls", r->volt, r->fmax, r->pwr,
                         r->playS / 3600.0f, r->crashes, r->crashes == 1 ? L"" : L"es");
        else lstrcpyW(st, L"Reading the tuning\x2026");
        healthRow(x, y, L"GPU tuning", st, !r ? NONE : r->crashes >= 2 ? WARN : r->playS < 5 * 3600 ? NONE : OK, 0);
        y += rh;
    }
    /* 2 the hotspot gap */
    {
        HdDay c; memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].n >= 60) { last = &g_hd[i]; break; }
        int same = 0;
        float base = last ? hdBaseFor(last, &same) : NAN, v = last ? hdNorm(last) : NAN;
        ARGB d = NONE;
        if (isnan(v)) lstrcpyW(st, L"Collecting: 4 min at 200 W+ a day");
        else if (isnan(base)) { swprintf(st, 160, L"%.1f\x00B0 at 250 W \x00B7 learning the first 3 days", v); d = OK; }
        else { swprintf(st, 160, L"%.1f\x00B0 at 250 W \x00B7 %+.1f\x00B0 against the first days", v, v - base); d = v >= 30 || v - base >= 5 ? WARN : OK; }
        healthRow(x, y, L"GPU hotspot", st, d, 0);
        y += rh;
    }
    /* 3 cooling */
    {
        HdDay c; memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].nC >= HD_MIN) { last = &g_hd[i]; break; }
        float g, l, gr, fr;
        ARGB d = NONE;
        if (last && hdCoolRef(last, &g, &l, &gr, &fr)) {
            float dg = hdCool(last, 0) - g, dl = hdCool(last, 1) - l;
            swprintf(st, 160, L"GPU %+.1f\x00B0, liquid %+.1f\x00B0 against the first days", dg, dl);
            d = dg >= 4 || dl >= 3 ? WARN : OK;
        } else lstrcpyW(st, L"Collecting days to compare");
        healthRow(x, y, L"Dust, cooling", st, d, 0);
        y += rh;
    }
    /* 3b the drives at rest, over the case air (1.1.22) */
    {
        const FanView *fv = fanView();
        ARGB d = NONE;
        st[0] = 0;
        int any = 0, hasRef = 0;
        if (g_dmN > 0) {
            const DrvMon *m = &g_dm[g_dmN - 1];
            for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
                if (m->n[i] < 600) continue;
                float v = m->sum[i] / m->n[i], r = dmRef(i, m->month);
                wchar_t p[70];
                if (isnan(r)) swprintf(p, 70, L"%ls%ls %.1f\x00B0 over case air", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], v);
                else { swprintf(p, 70, L"%ls%ls %+.1f\x00B0", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], v - r); hasRef = 1; if (v - r >= 5) d = WARN; }
                StringCchCatW(st, ARRAYSIZE(st), p);
                any = 1;
            }
        }
        if (!any) lstrcpyW(st, L"Collecting: 10 min at rest at a time");
        else { if (d == NONE) d = OK; StringCchCatW(st, ARRAYSIZE(st), hasRef ? L" against the first month" : L" \x00B7 learning the first month"); }
        healthRow(x, y, L"Drives at rest", st, d, 0);
        y += rh;
    }
    /* 4 fans */
    {
        const FanView *fv = fanView();
        int stalled = fv->ok && GetTickCount64() - fv->at > 8000;
        int trips = fanWatchdogTrips();
        if (!fv->ok) lstrcpyW(st, L"Reading\x2026");
        else if (stalled) swprintf(st, 160, L"The fan loop is stuck in: %ls", fanLoopStep());
        else if (trips) swprintf(st, 160, L"Running \x00B7 handed to the BIOS %d time%ls since start", trips, trips == 1 ? L"" : L"s");
        else lstrcpyW(st, L"Running: every fan answering");
        healthRow(x, y, L"Fan control", st, !fv->ok ? NONE : stalled || trips ? WARN : OK, 0);
        y += rh;
    }
    /* 5 drives */
    {
        const FanView *fv = fanView();
        int any = 0, news = 0;
        st[0] = 0;
        for (int i = 0; i < fv->nssd && i < 4; i++) {
            if (!fv->ssdHealth[i]) continue;
            wchar_t p[60];
            swprintf(p, 60, L"%ls%ls %u slow-downs", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], fv->ssdTmt1Cnt[i] + fv->ssdTmt2Cnt[i]);
            StringCchCatW(st, ARRAYSIZE(st), p);
            any = 1;
            news += g_ssdNew[i];
        }
        if (!any) lstrcpyW(st, fv->nssd ? L"Reading the drives' heat counters\x2026" : L"No NVMe drives");
        else if (news) { wchar_t p[40]; swprintf(p, 40, L" \x00B7 %d new", news); StringCchCatW(st, ARRAYSIZE(st), p); }
        healthRow(x, y, L"Drive heat", st, !any ? NONE : news ? WARN : OK, 0);
        y += rh;
    }
    /* 6 hardware errors */
    {
        LONG w = g_wheaN30, t = g_tdrN30, d = g_stoN30, bt = g_bootN30;
        if (w < 0) lstrcpyW(st, L"Reading the Windows log\x2026");
        else if (!w && !t && d <= 0 && bt <= 0) lstrcpyW(st, L"None in the last 30 days");
        else {
            st[0] = 0;
            const LONG v[4] = { w, t, d, bt };
            static const wchar_t *const nm[4] = { L"hardware", L"driver reset", L"drive", L"bad restart" };
            for (int i = 0; i < 4; i++) if (v[i] > 0) { wchar_t p[50]; swprintf(p, 50, L"%ls%ld %ls", st[0] ? L" \x00B7 " : L"30 days: ", v[i], i == 3 && v[i] != 1 ? L"bad restarts" : i == 1 && v[i] != 1 ? L"driver resets" : nm[i]); StringCchCatW(st, ARRAYSIZE(st), p); }
        }
        healthRow(x, y, L"Windows log", st, w < 0 ? NONE : w > 0 || t > 0 || d > 0 || bt > 0 ? WARN : OK, 0);
        y += rh;
    }
    /* 7 sensors */
    {
        const FanView *fv = fanView();
        st[0] = 0;
        int bad = 0;
        for (int i = 0; i < FSRC_N; i++) if (fv->srcStuck[i]) { if (bad++) StringCchCatW(st, ARRAYSIZE(st), L", "); StringCchCatW(st, ARRAYSIZE(st), fv->srcName[i]); }
        if (bad) StringCchCatW(st, ARRAYSIZE(st), L": not moving, not trusted");
        else lstrcpyW(st, fv->ok ? L"All readings moving and in range" : L"Reading\x2026");
        healthRow(x, y, L"Sensors", st, !fv->ok ? NONE : bad ? WARN : OK, 0);
        y += rh;
    }
    /* 9 the drives' PCIe links (2.9.153) */
    {
        int bad = 0;
        st[0] = 0;
        if (!g_linksAt) lstrcpyW(st, L"Checking\x2026");
        else if (!g_links.n) lstrcpyW(st, L"No NVMe drives");
        else for (int i = 0; i < g_links.n; i++) {
            wchar_t p[96];
            const wchar_t *nm = g_links.l[i].name;
            swprintf(p, 96, L"%ls%.18ls x%d", i ? L" \x00B7 " : L"", nm, g_links.l[i].curW);
            if (g_links.l[i].degraded) {
                swprintf(p, 96, L"%ls%.18ls x%d (should be x%d)", i ? L" \x00B7 " : L"", nm, g_links.l[i].curW, g_links.l[i].expectW);
                bad = 1;
            }
            StringCchCatW(st, ARRAYSIZE(st), p);
        }
        healthRow(x, y, L"Drive links", st, !g_linksAt ? NONE : bad ? BAD : OK, 0);
        y += rh;
    }
    /* 8 Flux itself (2.9.144) */
    {
        if (g_self.at) swprintf(st, 160, L"%.0f MB RAM \x00B7 %.1f%% CPU \x00B7 %lu threads", g_self.mb, g_self.cpu, g_self.threads);
        else lstrcpyW(st, L"Measuring\x2026");
        healthRow(x, y, L"Flux itself", st, !g_self.at ? NONE : g_self.bad ? WARN : OK, 0);
        y += rh;
    }
    textWrap(L"Green fine, amber worth a look, red a fault, grey learning.",
             x + 16, y + 6, COLW - 32, 18, 11, T.faint);
    /* the full check, the sound, and "this is normal" after a change on purpose */
    {
        wchar_t step[80];
        int busy = faultCheckBusy(step, 80), cs = 0;
        const wchar_t *last = faultCheckLast(&cs);
        float by = y + 30, R0 = x + COLW;
        button(H_FCHECK, x, by, 104, 30, busy ? L"Stop" : L"Full check");
        button(H_FTEST, x + 112, by, 90, 30, L"Test sound");
        if (faultCanAccept()) button(H_FACCEPT, x + 210, by, 112, 30, L"This is normal");
        else text(L"Alarms", R0 - 84 - 110, by, 100, 30, 11.5f, 0, T.sub, 2);
        toggle(H_FSOUND, R0, by + 15, faultSoundOn());
        textWrap(busy ? step : last[0] ? last : L"Full check: every drive, CPU core and the memory, about a minute. Not while you play.",
                 x + 16, by + 37, COLW - 32, 34, 11, busy ? T.text : cs == FS_BAD ? C_RED : cs == FS_WARN ? C_AMBER : T.faint);
    }

    /* the log, newest first, with its reasoning */
    x = RCOL;
    float R = x + COLW - 16;
    sectionTitleSub(L"Log", L"newest first", x, SEC_Y);
    static const wchar_t *fl[2] = { L"All", L"Warnings" };
    seg(H_LOGFILT, R, SEC_Y + 12, 76, fl, 2, g_logFilt, 0x3);
    float bottom = g_winH - 18 - 60, ly = G_Y;
    fillRR(x, G_Y, COLW, bottom - G_Y, 12, T.group);
    ly += 10;
    int shown = 0;
    for (int k = g_logCount - 1; k >= 0; k--) {
        int i = (g_logHead + k) % LOG_N;
        if (g_logFilt && g_log[i].lvl == LG_INFO) continue;
        float tw = COLW - 32 - 62;
        int l1 = (int)(textW(g_log[i].s, 12, 0) / (tw - 8)) + 1, l2 = g_log[i].d[0] ? (int)(textW(g_log[i].d, 11, 0) / (tw - 20)) + 1 : 0;
        if (l1 > 3) l1 = 3;
        if (l2 > 8) l2 = 8;                              /* the reason in full (2.9.154) */
        float h = l1 * 17 + (l2 ? l2 * 17 + 4 : 0) + 10;
        if (ly + h > bottom - 8) break;
        if (shown) line(x + 16, ly - 5, R, ly - 5, 1, T.line);
        wchar_t tm[12];
        swprintf(tm, 12, L"%02d:%02d", g_log[i].t.wHour, g_log[i].t.wMinute);
        ARGB lc = g_log[i].lvl == LG_ERR ? C_RED : g_log[i].lvl == LG_WARN ? C_AMBER : T.faint;
        text(tm, x + 16, ly, 44, 17, 11, 0, T.faint, 0);
        fillRR(x + 56, ly + 5, 6, 6, 3, lc);
        textWrap(g_log[i].s, x + 70, ly, tw, l1 * 17 + 2, 12, g_log[i].lvl == LG_INFO ? T.sub : T.text);
        if (l2) textWrap(g_log[i].d, x + 70, ly + l1 * 17 + 3, tw, l2 * 17 + 2, 11, T.faint);
        ly += h + 6;
        shown++;
    }
    if (!shown) text(g_logFilt ? L"No warnings." : L"Nothing logged yet.", x, G_Y, COLW, 60, 12, 0, T.faint, 1);
    button(H_LOGFULL, R - 140, bottom + 10, 140, 30, L"Open full log");
    button(H_REPORT, R - 290, bottom + 10, 140, 30, L"Warranty report");
    button(H_LOGCLEAR, x + 16, bottom + 10, 72, 30, L"Clear");   /* 1.1.13 */
}
