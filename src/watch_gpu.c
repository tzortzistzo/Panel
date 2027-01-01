/* watch_gpu.c - the long-term GPU and cooling watches: the hotspot gap by day, the cooling (dust) watch, crashes per GPU tuning, the week and the month in one line, and their once-a-second tick (hdTick).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 2 as a pure move (no code changed). */

/* ---- GPU hotspot gap watch (2.9.127). The gap hotspot - GPU grows when the paste / pads under the cooler age (reported
 * on Gigabyte RX 9070 XT cards). Each day, once the card has run 200 W+ for 4 minutes, every second of it adds to that
 * day's average gap, scaled to 250 W (the gap grows with power, so days of different games compare). The first days
 * are the reference; a day 5 degrees above it, or 30+, is logged as a warning and Logs pulses amber until opened.
 * Nothing extra is read: the same readings the fans and overlay already have. */
typedef struct {
    DWORD day; short volt, fmax, pwr, has;              /* has: the tuning was known */
    float sumD, sumP; DWORD n;                          /* the hotspot gap, the power */
    float sumGm, sumLm, sumGr, sumFr; DWORD nC;         /* 2.9.129, cooling: GPU - board, liquid - board, GPU fan rpm, front fans rpm */
} HdDay;
#define HD_N 120
#define HD_MIN 180                                       /* seconds under load before a day counts */
static HdDay g_hd[HD_N];
static int g_hdN = -1;
static float g_hdLive = NAN;
static DWORD hdToday(void)
{
    SYSTEMTIME st; FILETIME ft; ULARGE_INTEGER u;
    GetLocalTime(&st);
    st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
    SystemTimeToFileTime(&st, &ft);
    u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (DWORD)(u.QuadPart / 864000000000ULL);
}
static void hdLoad(void)
{
    HKEY k;
    g_hdN = 0;
    DWORD type = 0, sz = sizeof g_hd;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"HotDelta3", NULL, &type, (BYTE *)g_hd, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz % sizeof(HdDay) == 0)
            g_hdN = (int)(sz / sizeof(HdDay));
        RegCloseKey(k);
    }
    g_hotAlert = regGet(L"HotAlertOn", 0) != 0;
}
static void hdSave(void)
{
    HKEY k;
    if (g_hdN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"HotDelta3", 0, REG_BINARY, (const BYTE *)g_hd, g_hdN * (DWORD)sizeof(HdDay));
        RegCloseKey(k);
    }
}
static float hdNorm(const HdDay *d) { return d->n && d->sumP > 0 ? (d->sumD / d->n) * 250.0f / (d->sumP / d->n) : NAN; }
/* the GPU tuning now (2.9.128: each entry keeps the tuning it ran with: a day's entry is per day and per tuning) */
static void hdTuning(short *volt, short *fmax, short *pwr, short *has)
{
    const GtView *gv = gtView();
    *volt = *fmax = *pwr = 0; *has = 0;
    if (gv->ok && gv->cur.ok) {
        *has = 1;
        if (gv->cur.has[GK_VOLT]) *volt = (short)gv->cur.val[GK_VOLT];
        if (gv->cur.has[GK_FMAX]) *fmax = (short)gv->cur.val[GK_FMAX];
        if (gv->cur.has[GK_POWER]) *pwr = (short)gv->cur.val[GK_POWER];
    }
}
static int hdSame(const HdDay *a, const HdDay *b) { return a->has && b->has && a->volt == b->volt && a->fmax == b->fmax && a->pwr == b->pwr; }
static void hdTuneText(const HdDay *d, wchar_t *o, int n)
{
    if (d->has) swprintf(o, n, L"%+d mV \x00B7 %+d MHz \x00B7 %+d%%", d->volt, d->fmax, d->pwr); else lstrcpynW(o, L"tuning unknown", n);
}
/* the reference for an entry: the first three days that counted with the same tuning (not today). Different tunings
 * are never compared: a month at stock and a month at -400 MHz each get their own reference. */
static float hdBaseFor(const HdDay *ref, int *same)
{
    DWORD today = hdToday();
    float s = 0; int n = 0;
    for (int i = 0; i < g_hdN && n < 3; i++)
        if (g_hd[i].n >= HD_MIN && g_hd[i].day != today && ref && hdSame(&g_hd[i], ref)) { s += hdNorm(&g_hd[i]); n++; }
    if (same) *same = n > 0;
    return n ? s / n : NAN;
}
static void hdCheck(const HdDay *t)
{
    int same = 0;
    float now = hdNorm(t), base = hdBaseFor(t, &same);
    if (isnan(now)) return;
    wchar_t tt[64];
    hdTuneText(t, tt, 64);
    int high = now >= 30.0f, up = same && !isnan(base) && now >= base + 5.0f;
    if ((high || up) && regGet(L"HotAlertDay", 0) != t->day) {
        regSet(L"HotAlertDay", t->day);
        g_hotAlert = 1;
        regSet(L"HotAlertOn", 1);
        g_logDetail = up ? L"Why: the gap between the hottest spot and the GPU temperature depends on the power (scaled away to 250 W) and on how well the chip touches the cooler. "
                           L"With the same tuning, a 5+ degree rise points at the paste / putty under the cooler ageing (reported on Gigabyte RX 9070 XT cards). "
                           L"Not proof: watch a few more days; if it keeps rising, a repaste or the warranty."
                         : L"Why: above 30 degrees the gap is large for this card at 250 W. Watch whether it keeps rising; the GPU page shows the days.";
        if (up) logAdd(LG_WARN, L"GPU hotspot: %.1f\x00B0 above the GPU today (at 250 W, %ls), %.1f\x00B0 more than the first days with the same tuning (%.1f\x00B0). The paste under the cooler may be ageing",
                       now, tt, now - base, base);
        else logAdd(LG_WARN, L"GPU hotspot: %.1f\x00B0 above the GPU today (at 250 W, %ls): high", now, tt);
        if (g_hwnd) redraw();
    }
}
/* ---- cooling watch (2.9.129): dust in the filters, the radiator or the GPU cooler shows as the GPU and the liquid
 * sitting further above the case air at the same power and the same fan speeds. Compared, per tuning, with the first
 * days; once a week at most it says so. */
static float hdCool(const HdDay *d, int which) { return d->nC ? (which ? d->sumLm : d->sumGm) / d->nC : NAN; }
static int hdCoolRef(const HdDay *ref, float *g, float *l, float *gr, float *fr)
{
    float sg = 0, sl = 0, sgr = 0, sfr = 0; int n = 0;
    DWORD today = hdToday();
    for (int i = 0; i < g_hdN && n < 3; i++)
        if (g_hd[i].nC >= HD_MIN && g_hd[i].day != today && hdSame(&g_hd[i], ref)) {
            sg += hdCool(&g_hd[i], 0); sl += hdCool(&g_hd[i], 1); sgr += g_hd[i].sumGr / g_hd[i].nC; sfr += g_hd[i].sumFr / g_hd[i].nC; n++;
        }
    if (!n) return 0;
    *g = sg / n; *l = sl / n; *gr = sgr / n; *fr = sfr / n;
    return 1;
}
static void coolCheck(const HdDay *t)
{
    float g, l, gr, fr;
    if (t->nC < HD_MIN || !hdCoolRef(t, &g, &l, &gr, &fr)) return;
    float tg = hdCool(t, 0), tl = hdCool(t, 1), tgr = t->sumGr / t->nC, tfr = t->sumFr / t->nC;
    DWORD wk = t->day / 7;
    if (regGet(L"DustWeek", 0) == wk) return;
    /* same fans (within 10%): warmer means the air does not get through as well */
    int gpuDust = tg >= g + 4.0f && fabsf(tgr - gr) <= gr * 0.10f;
    int radDust = tl >= l + 3.0f && fabsf(tfr - fr) <= fr * 0.10f;
    if (!gpuDust && !radDust) return;
    regSet(L"DustWeek", wk);
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
    g_logDetail = L"Why: the board sensor stands in for the case air; at the same power and the same fan speeds as the first days, a warmer GPU / liquid means "
                  L"the air gets through less well. Most often dust on the filters, the radiator or the GPU cooler. Not proof: the board sensor also warms with the board itself.";
    if (gpuDust) logAdd(LG_WARN, L"Cooling: the GPU runs %.1f\x00B0 warmer over the case air than in the first days (same power, same fan speed). Dust on the GPU cooler or the case filters?", tg - g);
    if (radDust) { g_logDetail = L"Why: at the same front fan speed, the liquid sits higher above the case air than in the first days: the radiator passes heat less well. Check the front filter and the radiator fins."; }
    if (radDust) logAdd(LG_WARN, L"Cooling: the liquid runs %.1f\x00B0 warmer over the case air than in the first days (same fan speed). Dust on the radiator or the front filter?", tl - l);
}

/* ---- stability per GPU tuning (2.9.129): hours played with it, and its crashes (a driver reset to stock, seen by
 * Panel). Two crashes with one tuning: the log suggests 10 mV less undervolt. */
typedef struct { short volt, fmax, pwr, has; DWORD playS, firstDay, lastCrashDay; WORD crashes, pad; } TlRec;
#define TL_N 16
static TlRec g_tl[TL_N];
static int g_tlN = -1;
static void tlLoad(void)
{
    HKEY k;
    DWORD type = 0, sz = sizeof g_tl;
    g_tlN = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"TuneLog", NULL, &type, (BYTE *)g_tl, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz % sizeof(TlRec) == 0)
            g_tlN = (int)(sz / sizeof(TlRec));
        RegCloseKey(k);
    }
}
static void tlSave(void)
{
    HKEY k;
    if (g_tlN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"TuneLog", 0, REG_BINARY, (const BYTE *)g_tl, g_tlN * (DWORD)sizeof(TlRec));
        RegCloseKey(k);
    }
}
/* the tuning in force: what Panel applied last (after a driver reset the card itself reads stock), else what it reads */
static void tlTuning(short *volt, short *fmax, short *pwr, short *has)
{
    const GtView *gv = gtView();
    if (gv->ok && gv->applied.mask) {
        *has = 1;
        *volt = gv->applied.mask & (1u << GK_VOLT) ? (short)gv->applied.val[GK_VOLT] : 0;
        *fmax = gv->applied.mask & (1u << GK_FMAX) ? (short)gv->applied.val[GK_FMAX] : 0;
        *pwr = gv->applied.mask & (1u << GK_POWER) ? (short)gv->applied.val[GK_POWER] : 0;
    } else hdTuning(volt, fmax, pwr, has);
}
static TlRec *tlCur(void)
{
    if (g_tlN < 0) tlLoad();
    TlRec c;
    memset(&c, 0, sizeof c);
    tlTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
    if (!c.has) return NULL;
    for (int i = 0; i < g_tlN; i++) if (g_tl[i].volt == c.volt && g_tl[i].fmax == c.fmax && g_tl[i].pwr == c.pwr) return &g_tl[i];
    if (g_tlN == TL_N) { memmove(g_tl, g_tl + 1, (TL_N - 1) * sizeof(TlRec)); g_tlN--; }
    c.firstDay = hdToday();
    g_tl[g_tlN] = c;
    return &g_tl[g_tlN++];
}
static void weekCrash(void);
static void tlCrash(void)
{
    static ULONGLONG lastAt;                             /* one event seen twice (driver reset + Windows' timeout record): once */
    ULONGLONG nowT = GetTickCount64();
    if (lastAt && nowT - lastAt < 180000) return;
    lastAt = nowT;
    TlRec *r = tlCur();
    weekCrash();
    if (!r) return;
    r->crashes++;
    r->lastCrashDay = hdToday();
    tlSave();
    g_logDetail = L"Why: the driver reset the GPU (or Windows reported a display driver timeout). With an undervolt, the usual cause is too little voltage at some clock. "
                  L"One crash can be the game; two with the same tuning point at the tuning.";
    logAdd(LG_WARN, L"GPU tuning %+d mV \x00B7 %+d MHz \x00B7 %+d%%: a driver crash, #%u with it, after %.1f h of play with it",
           r->volt, r->fmax, r->pwr, r->crashes, r->playS / 3600.0f);
    if (r->crashes >= 2 && r->volt < 0)
        logAdd(LG_WARN, L"GPU tuning: it crashed %u times with %+d mV. Try %+d mV (10 less undervolt), the rest the same", r->crashes, r->volt, r->volt + 10 > 0 ? 0 : r->volt + 10);
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
}

/* ---- the week in one line (2.9.129): at the first second of a new week, last week's play time, temperatures,
 * hotspot gap and crashes go to the log */
typedef struct { DWORD start, playS, n, nD; float sumG, sumH, sumL, sumC, sumD, maxG, maxH, maxL, maxC, maxS; WORD crashes, pad; } WkSum;
static WkSum g_wk;
static int g_wkLoaded;
static DWORD weekOf(DWORD day) { return day - (day + 0) % 7; }   /* day 0 (1 Jan 1601) was a Monday: weeks from Monday */
static void wkSave(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"WeekSum", 0, REG_BINARY, (const BYTE *)&g_wk, sizeof g_wk);
        RegCloseKey(k);
    }
}
static void wkLoad(void)
{
    HKEY k;
    DWORD type = 0, sz = sizeof g_wk;
    g_wkLoaded = 1;
    memset(&g_wk, 0, sizeof g_wk);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"WeekSum", NULL, &type, (BYTE *)&g_wk, &sz) != ERROR_SUCCESS || type != REG_BINARY || sz != sizeof g_wk) memset(&g_wk, 0, sizeof g_wk);
        RegCloseKey(k);
    }
}
static void wkDate(DWORD day, wchar_t *o)
{
    ULARGE_INTEGER u; FILETIME ft; SYSTEMTIME st;
    u.QuadPart = (ULONGLONG)day * 864000000000ULL;
    ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    swprintf(o, 8, L"%02d/%02d", st.wDay, st.wMonth);
}
static void wkRoll(DWORD today)
{
    if (!g_wkLoaded) wkLoad();
    DWORD ws = weekOf(today);
    if (g_wk.start == ws) return;
    if (g_wk.start && g_wk.n) {
        wchar_t a[8], b[8], l[640];
        wkDate(g_wk.start, a);
        wkDate(g_wk.start + 6, b);
        float n = (float)g_wk.n;
        swprintf(l, 640, L"Week %ls\x2013%ls: %.1f h played \x00B7 GPU avg %.0f\x00B0 max %.0f\x00B0 \x00B7 hotspot avg %.0f\x00B0 max %.0f\x00B0",
                 a, b, g_wk.playS / 3600.0f, g_wk.sumG / n, g_wk.maxG, g_wk.sumH / n, g_wk.maxH);
        wchar_t m[240], gp[40] = L"";
        if (g_wk.nD) swprintf(gp, 40, L" \x00B7 hotspot gap %.1f\x00B0 (at 250 W)", g_wk.sumD / g_wk.nD);
        swprintf(m, 240, L"%ls \x00B7 liquid avg %.1f\x00B0 max %.1f\x00B0 \x00B7 CPU avg %.0f\x00B0 max %.0f\x00B0 \x00B7 SSD max %.0f\x00B0 \x00B7 %u crash%ls",
                 gp, g_wk.sumL / n, g_wk.maxL, g_wk.sumC / n, g_wk.maxC, g_wk.maxS, g_wk.crashes, g_wk.crashes == 1 ? L"" : L"es");
        lstrcatW(l, m);
        logAdd(LG_INFO, L"%ls", l);
    }
    memset(&g_wk, 0, sizeof g_wk);
    g_wk.start = ws;
    g_wk.maxG = g_wk.maxH = g_wk.maxL = g_wk.maxC = g_wk.maxS = -1000;
    wkSave();
}
static void weekCrash(void) { wkRoll(hdToday()); g_wk.crashes++; wkSave(); }

/* every second (from hdTick): play time per tuning, and the week's numbers while playing (GPU at 120 W+) */
static void playTick(float p, float gEdge, float gHot)
{
    static int sinceSave;
    DWORD today = hdToday();
    wkRoll(today);
    if (isnan(p) || p < 120.0f) return;
    TlRec *r = tlCur();
    if (r) r->playS++;
    const FanView *fv = fanView();
    float lq = g_st.state == LK_OK ? (isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw) : NAN;
    float cpu = !isnan(g_st.cpu) ? g_st.cpu : fv->ok && fv->srcShow[FSRC_CPU] ? fv->srcHold[FSRC_CPU] : NAN;
    g_wk.playS++;
    if (!isnan(gEdge) && !isnan(gHot) && !isnan(lq) && !isnan(cpu)) {
        g_wk.n++;
        g_wk.sumG += gEdge; g_wk.sumH += gHot; g_wk.sumL += lq; g_wk.sumC += cpu;
        if (gEdge > g_wk.maxG) g_wk.maxG = gEdge;
        if (gHot > g_wk.maxH) g_wk.maxH = gHot;
        if (lq > g_wk.maxL) g_wk.maxL = lq;
        if (cpu > g_wk.maxC) g_wk.maxC = cpu;
    }
    for (int i = 0; i < 4 && i < fv->nssd; i++)
        if (fv->srcShow[FSRC_SSD0 + i] && fv->srcHold[FSRC_SSD0 + i] > g_wk.maxS) g_wk.maxS = fv->srcHold[FSRC_SSD0 + i];
    if (++sinceSave >= 300) { sinceSave = 0; tlSave(); wkSave(); }
}

/* ---- 1.1.22 the month, like for like. How much someone plays changes how many readings a month has, not what they say:
 * only like-for-like ones count. The GPU numbers come from the days above (the hotspot gap and the GPU over the case air,
 * both scaled to 250 W, the liquid over the case air), each day against the first days with the same tuning. The drives
 * are read at rest: no game or load, GPU under 60 W, CPU under 55 C, for 10 minutes in a row; then each second adds
 * drive minus case air (the board sensor), so the room's temperature drops out. At the first second of a new month, last
 * month goes to the log against the first month; Health shows the drives' row. */
typedef struct { DWORD month; float sum[FAN_MAXSSD]; DWORD n[FAN_MAXSSD]; } DrvMon;
#define DM_N 24
static DrvMon g_dm[DM_N];
static int g_dmN = -1;
static DWORD monthOfDay(DWORD day)                       /* days since 1601 -> year * 12 + month - 1 */
{
    ULARGE_INTEGER u; u.QuadPart = (ULONGLONG)day * 864000000000ULL;
    FILETIME ft; ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME st; FileTimeToSystemTime(&ft, &st);
    return (DWORD)st.wYear * 12 + st.wMonth - 1;
}
static void dmSave(void)
{
    HKEY k;
    if (g_dmN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"DrvIdle", 0, REG_BINARY, (const BYTE *)g_dm, g_dmN * (DWORD)sizeof(DrvMon));
        RegCloseKey(k);
    }
}
static void dmLoad(void)
{
    HKEY k; DWORD ty = 0, sz = sizeof g_dm;
    g_dmN = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"DrvIdle", NULL, &ty, (BYTE *)g_dm, &sz) == ERROR_SUCCESS && ty == REG_BINARY && sz % sizeof(DrvMon) == 0) g_dmN = (int)(sz / sizeof(DrvMon));
        RegCloseKey(k);
    }
}
static float dmRef(int i, DWORD notMonth)               /* the first month with an hour of rest readings for drive i */
{
    for (int m = 0; m < g_dmN; m++) if (g_dm[m].month != notMonth && g_dm[m].n[i] >= 3600) return g_dm[m].sum[i] / g_dm[m].n[i];
    return NAN;
}
static const wchar_t *monthName(DWORD m)
{
    static const wchar_t *const nm[12] = { L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December" };
    return nm[m % 12];
}
static void monthReport(DWORD m)
{
    float sg = 0, sc = 0, sl = 0; DWORD wg = 0, wc = 0; int days = 0;
    for (int i = 0; i < g_hdN; i++) {
        const HdDay *d = &g_hd[i];
        if (monthOfDay(d->day) != m) continue;
        if (d->n >= HD_MIN) {
            int same = 0; float b = hdBaseFor(d, &same), v = hdNorm(d);
            if (!isnan(b) && !isnan(v)) { sg += (v - b) * d->n; wg += d->n; days++; }
        }
        float g, l, gr, fr;
        if (d->nC >= HD_MIN && hdCoolRef(d, &g, &l, &gr, &fr)) { sc += (hdCool(d, 0) - g) * d->nC; sl += (hdCool(d, 1) - l) * d->nC; wc += d->nC; }
    }
    wchar_t line[480], part[120];
    swprintf(line, 480, L"%ls, like for like:", monthName(m));
    int warn = 0, any = 0;
    if (days >= 3 && wg) {
        float dg = sg / wg;
        swprintf(part, 120, L" hotspot gap %+.1f\x00B0 against the first days (%d days of play)", dg, days);
        StringCchCatW(line, 480, part); any = 1; if (dg >= 4) warn = 1;
    } else StringCchCatW(line, 480, L" too few days of play for the GPU"), any = 1;
    if (days >= 3 && wc) {
        float dc = sc / wc, dl = sl / wc;
        swprintf(part, 120, L" \x00B7 GPU over case air %+.1f\x00B0, liquid %+.1f\x00B0", dc, dl);
        StringCchCatW(line, 480, part); if (dc >= 4 || dl >= 3) warn = 1;
    }
    const FanView *fv = fanView();
    for (int k = 0; k < g_dmN; k++) if (g_dm[k].month == m) {
        for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
            if (g_dm[k].n[i] < 3600) continue;
            float v = g_dm[k].sum[i] / g_dm[k].n[i], r = dmRef(i, m);
            if (isnan(r)) swprintf(part, 120, L" \x00B7 %ls at rest %.1f\x00B0 over case air (the first month)", fv->srcName[FSRC_SSD0 + i], v);
            else { swprintf(part, 120, L" \x00B7 %ls at rest %+.1f\x00B0", fv->srcName[FSRC_SSD0 + i], v - r); if (v - r >= 5) warn = 1; }
            StringCchCatW(line, 480, part);
        }
    }
    if (!any) return;
    g_logDetail = L"Why: each number compares readings taken in the same conditions (the GPU at the same power, the drives at rest, all against the case air), "
                  L"so a month with little play shows fewer readings, not different ones. A few degrees up over months: dust in the filters, paste ageing, a tired pump.";
    logAdd(warn ? LG_WARN : LG_INFO, L"%ls", line);
}
static int thrOn(void);
static void monthTick(void)
{
    if (g_dmN < 0) dmLoad();
    DWORD m = monthOfDay(hdToday());
    DWORD last = (DWORD)regGet(L"MonthLast", 0);
    if (!last) regSet(L"MonthLast", (int)m);
    else if (last != m) { monthReport(last); regSet(L"MonthLast", (int)m); }
    /* the drives at rest */
    static int restS, sinceSave;
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    float mb = fv->ok && fv->srcShow[FSRC_MB] && !fv->srcStuck[FSRC_MB] ? fv->src[FSRC_MB] : NAN;
    float cpu = fv->ok && fv->srcShow[FSRC_CPU] ? fv->src[FSRC_CPU] : NAN;
    float p = ov->ok && ov->gpuOk && (ov->gHas & GO_PWR) ? (float)ov->gPwr : NAN;
    int rest = !isnan(mb) && !isnan(cpu) && cpu < 55.0f && !isnan(p) && p < 60.0f && !osdGame() && !thrOn();
    restS = rest ? restS + 1 : 0;
    if (restS < 600) return;
    if (!g_dmN || g_dm[g_dmN - 1].month != m) {
        if (g_dmN == DM_N) { memmove(g_dm + 1, g_dm + 2, (DM_N - 2) * sizeof(DrvMon)); g_dmN--; }   /* full: keep the first (the reference) */
        memset(&g_dm[g_dmN], 0, sizeof(DrvMon));
        g_dm[g_dmN++].month = m;
    }
    DrvMon *d = &g_dm[g_dmN - 1];
    for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
        int k = FSRC_SSD0 + i;
        if (!fv->srcShow[k] || fv->srcStuck[k] || isnan(fv->src[k])) continue;
        d->sum[i] += fv->src[k] - mb; d->n[i]++;
    }
    if (++sinceSave >= 300) { sinceSave = 0; dmSave(); }
}

static void hdTick(void)
{
    if (g_hdN < 0) hdLoad();
    monthTick();
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    float e = fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN;
    float h = fv->ok && fv->srcShow[FSRC_GHOT] ? fv->srcHold[FSRC_GHOT] : NAN;
    g_hdLive = !isnan(e) && !isnan(h) ? h - e : NAN;
    float p = ov->ok && ov->gpuOk && (ov->gHas & GO_PWR) ? (float)ov->gPwr : NAN;
    playTick(p, e, h);
    static int loadS, sinceSave;
    if (!isnan(p) && p >= 200.0f && !isnan(g_hdLive)) loadS++; else loadS = 0;
    if (loadS < 240) return;
    DWORD d = hdToday();
    HdDay cur;
    memset(&cur, 0, sizeof cur);
    cur.day = d;
    hdTuning(&cur.volt, &cur.fmax, &cur.pwr, &cur.has);
    if (!g_hdN || g_hd[g_hdN - 1].day != d || !(hdSame(&g_hd[g_hdN - 1], &cur) || (!cur.has && !g_hd[g_hdN - 1].has))) {
        if (g_hdN == HD_N) { memmove(g_hd + 3, g_hd + 4, (HD_N - 4) * sizeof(HdDay)); g_hdN--; }   /* full: keep the first 3 (the reference) */
        g_hd[g_hdN++] = cur;                             /* a new day, or a new tuning the same day: its own entry */
        if (g_hdN > 1 && g_hd[g_hdN - 2].day == d) { wchar_t tt[64]; hdTuneText(&cur, tt, 64); logAdd(LG_INFO, L"GPU hotspot: new tuning (%ls), counted on its own", tt); }
    }
    HdDay *t = &g_hd[g_hdN - 1];
    t->sumD += g_hdLive; t->sumP += p; t->n++;
    {   /* cooling: how far above the case air (the board sensor) the GPU and the liquid sit, and at what fan speeds */
        float mb = fv->ok && fv->srcShow[FSRC_MB] ? fv->srcHold[FSRC_MB] : NAN;
        float lq = g_st.state == LK_OK ? (isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw) : NAN;
        int gr = fv->gpuOk ? fv->gRpm : -1, fr = rpmNow(FT_CPU);
        if (!isnan(mb) && !isnan(lq) && gr >= 0 && fr >= 0) {
            t->sumGm += (e - mb) * 250.0f / p; t->sumLm += lq - mb; t->sumGr += (float)gr; t->sumFr += (float)fr; t->nC++;
        }
    }
    if (++sinceSave >= 60) { sinceSave = 0; hdSave(); }
    if (t->n == HD_MIN) { wchar_t tt[64]; hdTuneText(t, tt, 64); logAdd(LG_INFO, L"GPU hotspot today: %.1f\x00B0 above the GPU (at 250 W, %ls)", hdNorm(t), tt); }
    if (t->n == HD_MIN || (t->n > HD_MIN && t->n % 600 == 0)) { hdCheck(t); coolCheck(t); }
    if (p > 0) { g_wk.sumD += g_hdLive * 250.0f / p; g_wk.nD++; }
}
