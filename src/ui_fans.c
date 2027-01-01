/* ui_fans.c - the Fans & Temps tab: the fan rows, the curve editor and the simulator.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ Fans tab */
#define FC_H   112
#define FC_GAP 10
#define FS_ROW 38
#define FS_PAD 6                         /* space above the first and below the last sensor row */
#define FR_BOT (GR_TOP + GR_H + 44 + ROW)             /* bottom of the curve group */

static const wchar_t *FSRC_DEF[FSRC_N] = { L"CPU", L"GPU", L"GPU hotspot", L"GPU memory", L"Coolant", L"Motherboard",
                                           L"SSD 1", L"SSD 2", L"SSD 3", L"SSD 4" };
static const wchar_t *srcLabel(const FanView *v, int i) { return v->srcName[i][0] ? v->srcName[i] : FSRC_DEF[i]; }
static int srcExists(const FanView *v, int i) { return i < FSRC_SSD0 || i - FSRC_SSD0 < v->nssd; }

/* the green marker in the graph: the temperature the curve is read at, and what Panel asks for */
/* the curve's value at t, as fans.c evaluates it (above the last point: 100%), capped by Max */
static int fanCurveAt(const FanCurve *f, float t)
{
    const Curve *c = &f->cv;
    int n = c->n < 1 ? 1 : c->n, p;
    if (t <= c->x[0]) p = c->y[0];
    else if (t > c->x[n - 1]) p = 100;
    else {
        p = c->y[n - 1];
        for (int i = 1; i < n; i++)
            if (t <= c->x[i]) {
                float a = (t - c->x[i - 1]) / (float)(c->x[i] - c->x[i - 1]);
                p = (int)lroundf(c->y[i - 1] + a * (c->y[i] - c->y[i - 1]));
                break;
            }
    }
    return p > f->maxSpd ? f->maxSpd : p;
}

/* the graph's markers: the blue one always sits on the curve (the temperature it is read at and the curve's %);
 * a manual override is a second, amber marker at the manual % (GPU: only when it is above the curve) */
static void fanLive(float *t, int *pct, int *live, int *man)
{
    const FanView *v = fanView();
    if (aioSel()) {                                      /* the AIO's curves: read on the hub's sensor */
        *t = g_st.state == LK_OK ? g_st.sensorUsed : NAN;
        *live = g_st.state == LK_OK && !isnan(*t);
        *pct = !*live ? -1 : aioSel() == 2 ? g_st.pumpPct : g_cpuFansUi ? v->outPct[FT_CPU] : g_st.fanPct;
        *man = -1;
        return;
    }
    const FanCurve *f = &g_fcfg.c[g_fcurve];
    FanCurve tmp;
    if (g_fcurve == FT_CPU && cpuSyncActive()) { tmp = *f; tmp.cv = curProf()->fan; tmp.src = FSRC_COOL; tmp.mix = FMIX_ONE; f = &tmp; }
    *t = v->inT[g_fcurve];
    if (isnan(*t) && f->mix == FMIX_ONE) *t = v->src[f->src];
    *live = v->ok && !isnan(*t);
    *pct = *live ? fanCurveAt(f, *t) : -1;
    *man = -1;
    int m = v->manual[g_fcurve];
    if (*live && m >= 0 && v->ctl[g_fcurve] == FCTL_ON && (g_fcurve == FT_GPU ? m > *pct : m != *pct)) *man = m;
}

static int fansCards(const FanView *v)
{
    int n = 1;                                            /* the Radeon */
    if (v->sio == SIO_OK) { for (int i = 0; i < v->nch; i++) if (v->ch[i].shown) n++; }
    else if (v->ok) n++;                                  /* one card that says why the board is not readable */
    return n;
}

/* one row per visible sensor, in the same order paintFans draws them (the card is sized from this) */
static int fansSensorRows(const FanView *v)
{
    int n = 0;
    if (!T.grid && !T.cards) {                           /* Grid / Cards already show these in the KPI strip or hero cards */
        if (v->srcShow[FSRC_CPU]) n++;
        if (v->srcShow[FSRC_COOL]) n++;
        if (v->srcShow[FSRC_GEDGE]) n++;
        if (v->srcShow[FSRC_GHOT]) n++;
        if (v->srcShow[FSRC_GMEM]) n++;
    }
    n += v->nsen;                                                 /* motherboard Super I/O, already 30 s held */
    for (int i = 0; i < v->nssd; i++) if (v->srcShow[FSRC_SSD0 + i]) n++;
    return n;
}

static int rolesHint(const FanView *v)              /* the board can be driven, and no header has a role yet */
{
    if (!v->ok || !v->canRole) return 0;
    int any = 0;
    for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) { if (v->role[i]) return 0; if (v->ch[i].shown) any = 1; }
    return any;
}
static int fansWarnLines(const FanView *v) { return rolesHint(v) + (v->fanControlRunning ? 1 : 0) + (v->warn[0] ? 1 : 0); }
static float fansSensTop(const FanView *v)
{
    return G_Y + fansCards(v) * FROW_H + 8 + fansWarnLines(v) * 18 + 22;
}

/* reserved Fans height: enough cards and sensors that showing or hiding a row never resizes the window */
#define FAN_RESERVE_CARDS 3
#define FAN_RESERVE_WARN  2
#define FAN_RESERVE_SENS  11        /* CPU, coolant, GPU x3, motherboard (+ optional), 4 NVMe */
/* ---- the simulator (2.9.118; typed values and Apply / Reset since 2.9.119): to hear the fans as they would run at a
 * GPU / liquid temperature. Type a temperature (either or both), Apply: the curves see it, if above the real one
 * (never slower than real). Reset: back to the real temperatures. The readings stay real. */
static int g_simOn[2], g_simVal[2] = { -1, -1 };    /* 0: GPU, 1: liquid; -1: blank */
static float g_simBox[2][4];                         /* the typed fields (x0, y0, x1, y1) */
static void simPush(void)
{
    float g = g_simOn[0] ? (float)g_simVal[0] : NAN, l = g_simOn[1] ? (float)g_simVal[1] : NAN;
    fanSimulate(g, l);
    lkSimulateLiquid(l);
}
#define SIM_H (28 + 3 * ROW + 34)
static HWND g_rpmEdit;
static int g_rpmEditT = -1;
static void paintSim(float x, float y)
{
    float R = x + COLW - 16;
    sectionTitle(L"Simulate", x, y);
    y += 28;
    group(x, y, 3 * ROW);
    static const wchar_t *lab[2] = { L"GPU temp", L"Liquid temp" };
    static const wchar_t *sub[2] = { L"Top fans and GPU fans", L"Front fans and pump" };
    for (int i = 0; i < 2; i++) {
        float ry = y + i * ROW;
        if (i) sep(x, ry);
        wchar_t sb[96], vs[16];
        if (g_simOn[i]) swprintf(sb, 96, L"Running as at %d\x00B0", g_simVal[i]);
        else lstrcpyW(sb, sub[i]);
        rowLabel(x, ry, ROW, lab[i], sb, COLW - 32 - 110);
        float bx = R - 96, by = ry + ROW / 2.0f - 15;
        g_simBox[i][0] = bx; g_simBox[i][1] = by; g_simBox[i][2] = bx + 96; g_simBox[i][3] = by + 30;
        fillRR(bx, by, 96, 30, 8, g_hot == H_SIMBOX && g_hotSeg == i ? T.hover : T.track);
        if (!(g_rpmEdit && g_rpmEditT == 100 + i)) {
            if (g_simVal[i] >= 0) swprintf(vs, 16, L"%d \x00B0C", g_simVal[i]); else lstrcpyW(vs, L"\x2013");
            text(vs, bx, by, g_simVal[i] >= 0 ? 96 - 12 : 96, 30, 12.5f, g_simVal[i] >= 0, g_simVal[i] >= 0 ? (g_simOn[i] ? C_ACCENT() : T.text) : T.faint, g_simVal[i] >= 0 ? 2 : 1);
        }
        zone(H_SIMBOX, bx, by, 96, 30, 0, i);
    }
    float ry = y + 2 * ROW;
    sep(x, ry);
    int on = g_simOn[0] || g_simOn[1];
    text(on ? L"Simulating" : L"Off: the fans follow the real temperatures", x + 16, ry, COLW - 32 - 2 * 96 - 20, ROW, 12, on, on ? C_ACCENT() : T.sub, 0);
    button(H_SIMRESET, R - 96, ry + (ROW - 30) / 2.0f, 96, 30, L"Reset");
    button(H_SIMAPPLY, R - 2 * 96 - 10, ry + (ROW - 30) / 2.0f, 96, 30, L"Apply");
    textWrap(L"Type a temperature, Apply, and listen. The fans never run slower than the real temperature needs. Reset: back to the curves.",
             x + 16, y + 3 * ROW + 4, COLW - 32, 30, 11, T.sub);
}

static float fansBottomReserved(void)
{
    float left = G_Y + FAN_RESERVE_CARDS * FROW_H + 8 + FAN_RESERVE_WARN * 18 + 22 + 28 + FAN_RESERVE_SENS * FS_ROW + 2 * FS_PAD;
    float right = FR_BOT + 22 + SIM_H;                   /* the simulator under the curves */
    if (right > left) left = right;
    return left > FR_BOT ? left : FR_BOT;
}

/* Tune Checker: processor block (16 cores = 2 rows of chips) + save buttons + note, and
 * graphics (4 rows + the Fans check row). */
static float tuneBottomReserved(void)
{
    const float CH = 46;
    int crow = (16 + 7) / 8;                                  /* MAXCORES in two rows */
    float gh = ROW + crow * (CH + 8) + 6 + ROW;
    float left = G_Y + gh + 16 + 36 + 50 + 80;                /* buttons + the read-only note */
    float right = G_Y + 4 * ROW + 16 + ROW;                   /* graphics + Fans row */
    return left > right ? left : right;
}

static void ftoggle(int id, int val, float right, float cy, int on)
{
    int hot = g_hot == id && g_hotSeg == val;
    if (T.ink) {
        float w = 64, h = 22, x = right - w, y = cy - h / 2;
        inkSwitch(x, y, w, h, on, hot);
        zone(id, x - 4, y - 4, w + 8, h + 8, 0, val);
        return;
    }
    float w = 36, h = 21, x = right - w, y = cy - h / 2;
    fillRR(x, y, w, h, h / 2, on ? TOGGLE_ON() : (hot ? T.hover : T.track));
    float kx = on ? x + w - h / 2 : x + h / 2;
    circle(kx, cy + 0.6f, h / 2 - 2.2f, 0x22000000);
    circle(kx, cy, h / 2 - 2.5f, KNOB_C());
    zone(id, x - 4, y - 4, w + 8, h + 8, 0, val);
}

#define FT_AIO FAN_NT                               /* the Titan's radiator fans: a third manual slider (link.c, not fans.c) */
static float g_fsx0[FAN_NT + 1], g_fsx1[FAN_NT + 1]; /* the manual sliders (Top Intake, GPU Fan, AIO Fans), as last drawn */
static int g_fmanDrag = -1, g_fmanT;               /* the value being dragged, and which output */
static DWORD g_fmanAt;
#define FDRAG(t) ((t) == FT_GPU ? 6 : (t) == FT_AIO ? 7 : (t) == FT_CPU ? 8 : 3)   /* g_dragSlider while a fan slider is held */

/* a typed RPM target (click the RPM figure): Panel moves the manual % until the fans run at it (rpmTick, every second) */
static int g_rpmTgt[FAN_NT + 1], g_rpmCmd[FAN_NT + 1], g_rpmP0[FAN_NT + 1], g_rpmR0[FAN_NT + 1];   /* P0/R0: the last settled point */
static ULONGLONG g_rpmAt[FAN_NT + 1];
static float g_rpmBox[FAN_NT + 1][4];              /* where each card's RPM figure is, as last drawn */
static int rpmNow(int t);
static WNDPROC g_rpmEditOld;

/* slider: -1 a plain bar; else the knob's %, and the card gets the manual override slider (Titan style) */
/* titanLines: the CPU Fan card shows the Titan 280 RX's two fans as two fixed rows (no board PWM, no bar). */
static int titanFans(int rpm[2], int pct[2])
{
    int n = 0;
    if (g_st.state != LK_OK) return 0;
    for (int i = 0; i < g_st.ndev && n < 2; i++)
        if (devIsFan(&g_st.dev[i])) { rpm[n] = g_st.dev[i].rpm; pct[n] = g_st.dev[i].pct; n++; }
    return n;
}
/* the first header that follows a curve: its RPM stands for the curve's fans */
static int boardCh(int t)
{
    const FanView *v = fanView();
    int want = t == FT_CPU ? HR_CPU : HR_CASE;
    for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) if (v->role[i] == want && v->ch[i].shown) return i;
    return t == FT_CPU ? 1 : 0;
}
/* an AIO that isn't there (an air cooler now, or a different one): after half a minute without a hub the CPU fans follow the
 * CPU's temperature; the hub coming back turns it round (2.9.156) */
static void cpuCurveKeep(int back)                  /* the curve that follows the liquid: kept while there is no AIO, put back with it */
{
    HKEY k;
    FanCurve c;
    DWORD sz = sizeof c, ty = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (!back) RegSetValueExW(k, L"CpuCurveAio", 0, REG_BINARY, (const BYTE *)&g_fcfg.c[FT_CPU], sizeof c);
    else if (RegQueryValueExW(k, L"CpuCurveAio", NULL, &ty, (BYTE *)&c, &sz) == ERROR_SUCCESS) {
        if (ty == REG_BINARY && sz == sizeof c && c.src == FSRC_COOL) {
            c.name[ARRAYSIZE(c.name) - 1] = 0;
            g_fcfg.c[FT_CPU] = c;
            fanSetCfg(&g_fcfg);
            saveFanCfg();
        }
        RegDeleteValueW(k, L"CpuCurveAio");
    }
    RegCloseKey(k);
}
static void aioPresence(void)
{
    static int had; static ULONGLONG goneAt;
    ULONGLONG now = GetTickCount64();
    static int back;
    if (g_st.state == LK_OK || g_st.state == LK_ICUE) { had = 1; goneAt = 0; if (!back) { back = 1; cpuCurveKeep(1); } }
    else if (g_st.state == LK_NOTFOUND && !goneAt) goneAt = now;
    int no = goneAt && now - goneAt > (had ? 120000u : 30000u);
    if (no == g_noAio) return;
    g_noAio = no;
    if (no && g_fcfg.c[FT_CPU].src == FSRC_COOL && g_fcfg.c[FT_CPU].mix == FMIX_ONE) {
        wchar_t nm[24];
        cpuCurveKeep(0);
        back = 0;
        lstrcpynW(nm, g_fcfg.c[FT_CPU].name, 24);
        fanDefaultAir(&g_fcfg.c[FT_CPU]);
        if (nm[0]) lstrcpynW(g_fcfg.c[FT_CPU].name, nm, 24);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
    }
    pushAioCurve();
    logWhy(LG_INFO, no ? L"Why: without the AIO's hub there is no liquid temperature to follow. An air cooler's fans, or another maker's cooler, belong on the CPU's own temperature."
                       : L"Why: the hub answers again, so the radiator fans follow the liquid as before.",
           no ? L"No iCUE LINK cooler: the CPU fans follow the CPU temperature" : L"The iCUE LINK cooler is here: the CPU fans follow the liquid");
    redraw();
}
/* fans on the board's CPU_FAN instead of the AIO hub: the hub reports no fans of its own and CPU_FAN turns.
 * Decided only when both are readable; otherwise the last verdict (registry) stands. */
static void cpuFansCheck(void)
{
    const FanView *v = fanView();
    if (v->ok && v->canRole) {                           /* 2.9.156: a header given to the CPU curve by hand, or no AIO at all and CPU_FAN turns */
        int by = 0, mine = !lstrcmpiW(v->board, L"ROG STRIX B850-I GAMING WIFI");   /* there CPU_FAN may hold only the AIO's tach lead: judged below */
        for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) if (v->role[i] == HR_CPU && (i != 1 || !mine)) by = 1;
        if (g_noAio && v->role[1] == HR_CPU && v->ch[1].rpm >= 150) by = 1;
        if (by) {
            if (!g_cpuFansUi) { g_cpuFansUi = 1; regSet(L"CpuFansOnBoard", 1); redraw(); }
            fanSetCpuFans(1);
            return;
        }
    }
    if (g_noAio) return;
    if (g_st.state != LK_OK || !v->ok || v->sio != SIO_OK || v->nch < 2) return;
    int tr[2] = { -1, -1 }, tp[2], hubFans = titanFans(tr, tp), on, r = v->ch[1].rpm;
    static int pend = -1, seen;                          /* the same verdict 3 seconds running before it changes */
    if (hubFans > 0) on = 0;
    else if (r >= 150 && r <= 10000) on = 1;             /* a real reading, not a Super I/O glitch */
    else return;
    if (on == g_cpuFansUi) { pend = -1; return; }
    if (on != pend) { pend = on; seen = 1; return; }
    if (++seen < 3) return;
    pend = -1;
    g_cpuFansUi = on;
    fanSetCpuFans(on);
    regSet(L"CpuFansOnBoard", (DWORD)on);
    logAdd(LG_INFO, on ? L"Fans found on the board's CPU_FAN and none on the AIO hub: Flux controls them as Radiator Fans (AIO fan curve)"
                       : L"The AIO hub has its own fans again: CPU_FAN goes back to BIOS");
    if (!on && g_fcurve == FT_CPU) g_fcurve = FT_CHASSIS;
    redraw();
}

/* 2.9.91: the fans as full-width rows in one card (was a 2 + 1 grid): a coloured ring with the % inside, the name and
 * "following -> what" on the top line, the manual slider under it with the RPM at its right end */
static int g_rowHdr = -1, g_rowKey;                /* set before a row: its board header (a menu on what it follows), and its own ring animation */
static void fanRow(float x, float y, float w, const wchar_t *name, const wchar_t *tag, ARGB tagC, int pct, int rpm, int dim, int tgt,
                   int slider, int manual, int titanLines)
{
    float R = x + w - 18, cy = y + FROW_H / 2.0f;
    wchar_t ttb[64], pv[16], rv[48];
    if (slider >= 0 && tgt >= 0 && tgt <= FAN_NT && g_rpmTgt[tgt] > 0) {   /* a typed RPM target says so */
        if (g_rpmCmd[tgt] >= 100 && rpmNow(tgt) >= 0 && rpmNow(tgt) < g_rpmTgt[tgt] * 97 / 100) swprintf(ttb, 64, L"Max \x00B7 the fans top out below %d RPM", g_rpmTgt[tgt]);
        else swprintf(ttb, 64, L"Manual \x00B7 target %d RPM", g_rpmTgt[tgt]);
        tag = ttb; tagC = C_AMBER;
    }
    /* the ring (green, amber from 70%, red from 90%) with the % inside; it fills smoothly to a new value (~0.4 s) */
    {
        /* 2.9.124: from where it was to the new value over 0.45 s (ease-out), timed from when the value changed:
         * before, the time since the last repaint (~1 s) made the first frame do nearly all of it */
        static float from[16], to[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }, shown[16];
        static ULONGLONG at[16];
        int k = tgt >= 0 && tgt < 7 ? tgt : 7 + g_rowKey % 8;
        float want = pct >= 0 ? (float)pct : 0;
        ULONGLONG now = GetTickCount64();
        if (to[k] < 0) { from[k] = to[k] = shown[k] = want; at[k] = now; }
        else if (want != to[k]) { from[k] = shown[k]; to[k] = want; at[k] = now; }
        float t = (float)(now - at[k]) / 450.0f;
        if (t >= 1) shown[k] = to[k];
        else {
            float e = 1 - (1 - t) * (1 - t) * (1 - t);   /* ease-out cubic */
            shown[k] = from[k] + (to[k] - from[k]) * e;
            if (!g_gaugeMoving) SetTimer(g_hwnd, TIMER_RING, 16, NULL);
            g_gaugeMoving = 1;
        }
        g_gaugeF = shown[k];
    }
    if (pct >= 0) wsprintfW(pv, L"%d%%", pct); else lstrcpyW(pv, L"\x2013");
    if (T.ink) {                                         /* 2.9.135 Ink: the % large in mono over a 10-segment bar */
        float pf = g_gaugeF >= 0 ? g_gaugeF : (float)(pct > 0 ? pct : 0);
        g_gaugeF = -1;
        if (pf > 100) pf = 100;
        if (pf < 0) pf = 0;
        ARGB on = dim ? T.faint : ARGBC(pct >= 90 ? 0xEF4444 : pct >= 70 ? 0xF59E0B : ACCENT_INK);
        text(pv, x + 14, cy - 24, 72, 26, 20, 1, dim ? T.faint : T.text, 0);
        float bx = x + 15, by = cy + 7, sw = 5.4f, gap = 1.35f, bh = 10;
        for (int i = 0; i < 10; i++) {
            float sx = bx + i * (sw + gap), lit = pf / 10.0f - i;    /* how much of this segment is lit, 0..1 */
            if (lit >= 1) fillRect(sx, by, sw, bh, on);
            else {
                fillRect(sx, by, sw, bh, T.hover);
                if (lit > 0.02f) fillRect(sx, by, sw * lit, bh, on);   /* the segment it is filling, smoothly */
            }
        }
    } else {
        gauge(x + 46, cy, 27, 4, pct, dim ? T.faint : C_ACCENT());
        text(pv, x + 16, cy - 12, 60, 24, pct >= 100 ? 13 : 14.5f, 2, dim ? T.faint : T.text, 1);
    }

    float nx = x + 92, ty = y + 15, sy = y + FROW_H - 22;
    /* the RPM, at the right end of the slider's line (click it to type a target) */
    int typable = slider >= 0 && tgt >= 0 && tgt <= FAN_NT;
    if (titanLines || tgt == FT_AIO) {
        int tr[2] = { -1, -1 }, tp[2] = { -1, -1 };
        int n = titanFans(tr, tp);
        if (typable && g_rpmTgt[tgt] > 0 && tr[0] >= 0) wsprintfW(rv, L"%d / %d RPM", tr[0], g_rpmTgt[tgt]);
        else if (n == 2) wsprintfW(rv, L"%d \x00B7 %d RPM", tr[0], tr[1]);
        else if (tr[0] >= 0) fmtRpm(tr[0], rv);
        else lstrcpyW(rv, L"\x2013 RPM");
    } else if (typable && g_rpmTgt[tgt] > 0) {
        if (rpm >= 0) wsprintfW(rv, L"%d / %d RPM", rpm, g_rpmTgt[tgt]); else wsprintfW(rv, L"\x2013 / %d RPM", g_rpmTgt[tgt]);
    } else if (rpm >= 0) fmtRpm(rpm, rv); else lstrcpyW(rv, L"\x2013 RPM");
    float rw = textW(rv, 13, 1) + 6;
    if (rw < 76) rw = 76;
    int hot = typable && g_hot == H_FRPM && g_hotSeg == tgt;
    float ry = sy - 12;
    if (!(typable && g_rpmEdit && g_rpmEditT == tgt))
        text(rv, R - rw, ry, rw, 24, 13, 1, hot ? T.text : typable && g_rpmTgt[tgt] > 0 ? C_AMBER : dim ? T.faint : T.sub, 2);
    if (typable) {
        if (hot) fillRR(R - rw, ry + 21, rw, 1.5f, 0.75f, T.sub);
        zone(H_FRPM, R - rw - 4, ry, rw + 8, 24, 0, tgt);
        g_rpmBox[tgt][0] = R - rw - 4; g_rpmBox[tgt][1] = ry; g_rpmBox[tgt][2] = R; g_rpmBox[tgt][3] = ry + 24;
    }
    /* Auto (back to the curve) at the right of the top line when manual */
    float right = R;
    int ft = tgt >= 0 ? tgt : FT_CHASSIS;
    if (slider >= 0 && manual) {
        float aw = 50, ax = R - aw;
        fillRR(ax, ty, aw, 24, 7, g_hot == H_FAUTO && g_hotSeg == ft ? T.hover : T.track);
        text(L"Auto", ax, ty, aw, 24, 11.5f, 1, T.text, 1);
        zone(H_FAUTO, ax, ty, aw, 24, 0, ft);
        right = ax - 12;
    }
    /* the name, then "following -> what" (or the manual / other state) */
    float nw = textW(name, 14, 1);
    if (nw > right - nx) nw = right - nx;
    text(name, nx, ty, nw + 2, 24, 14, 1, dim ? T.faint : T.text, 0);
    float tx = nx + nw + 16, tagEnd = tx;
    if (tag && tag[0] && tx + 40 < right) {
        if (!wcsncmp(tag, L"Following ", 10)) {
            float fw2 = textW(L"following", 12, 0);
            text(L"following", tx, ty + 1, fw2 + 2, 24, 12, 0, T.sub, 0);
            float ax = tx + fw2 + 8, ay = ty + 13;
            line(ax, ay, ax + 12, ay, 1.4f, T.sub);
            line(ax + 8, ay - 3.5f, ax + 12, ay, 1.4f, T.sub);
            line(ax + 8, ay + 3.5f, ax + 12, ay, 1.4f, T.sub);
            text(tag + 10, ax + 20, ty + 1, right - ax - 20, 24, 12, 1, tagC, 0);
            tagEnd = ax + 20 + textW(tag + 10, 12, 1);
        } else { text(tag, tx, ty + 1, right - tx, 24, 12, 0, tagC, 0); tagEnd = tx + textW(tag, 12, 0); }
        if (g_rowHdr >= 0) {                             /* what this header follows: a menu */
            if (tagEnd > right - 4) tagEnd = right - 4;
            /* 1.1.18: no chevron (the user didn't like it): the text itself still opens the menu */
            zone(H_HDR, tx - 4, ty, tagEnd + 8 - tx, 24, 0, g_rowHdr);
        }
    }
    /* the slider (or a bar when Panel doesn't control it) */
    float sx0 = nx + 9, sx1 = R - rw - 18;
    if (titanLines) {
    } else if (slider < 0) {
        fillRR(sx0, sy - 2, sx1 - sx0, 4, 2, T.track);
        if (pct > 0) fillRR(sx0, sy - 2, (sx1 - sx0) * (pct > 100 ? 100 : pct) / 100.0f, 4, 2, dim ? T.faint : C_ACCENT());
    } else {
        float kx = sx0 + (sx1 - sx0) * (slider > 100 ? 100 : slider) / 100.0f;
        fillRR(sx0, sy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
        fillRR(sx0, sy - 2.5f, kx - sx0, 5, 2.5f, manual ? C_AMBER : C_ACCENT());
        circle(kx, sy + 0.6f, 9.5f, 0x26000000);
        circle(kx, sy, 9, KNOB_C());
        if (!T.dark) ring(kx, sy, 9, 1, T.line);
        zone(H_FSLIDER, sx0 - 12, sy - 12, sx1 - sx0 + 24, 24, 0, ft);
        g_fsx0[ft] = sx0; g_fsx1[ft] = sx1;
    }
}

static void fanCard(float x, float y, float w, const wchar_t *name, const wchar_t *tag, ARGB tagC, int pct, int rpm, int dim, int tgt, int en,
                    int slider, int manual, int titanLines)
{
    (void)en;
    fanRow(x, y, w, name, tag, tagC, pct, rpm, dim, tgt, slider, manual, titanLines);
}

/* the Titan 280 RX's two fans, from the same readings the Titan tab already shows (g_st; link.c is not touched) */

/* the Titan 280 RX's radiator fans in the Fans tab: what the AIO tab's curve gives them, and a manual override that can
 * only make them faster (link.c ends it by itself if the liquid reaches 50 C) */
static void aioCard(float x, float y, float w)
{
    wchar_t tb[64], lv[16];
    ARGB tc = T.faint;
    const wchar_t *tag;
    int ok = g_st.state == LK_OK, sl = -1, man = 0;
    int pct = ok ? g_st.fanPct : -1, m = ok ? g_st.fanManual : -1, cur = ok ? g_st.fanCurvePct : -1;
    if (!ok) tag = L"Titan not connected";
    else {
        man = m >= 0;
        sl = man ? m : pct;
        if (g_fmanT == FT_AIO && g_fmanDrag >= 0 && (g_dragSlider == 7 || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; m = g_fmanDrag; }
        if (man) {
            tc = C_AMBER;
            if (cur > m) swprintf(tb, 64, L"Manual %d%% \x00B7 curve is higher: %d%%", m, cur);
            else swprintf(tb, 64, L"Manual %d%%", m);
        } else {
            fmtTemp(g_st.sensorUsed, lv);
            swprintf(tb, 64, L"Following %ls %ls", g_st.sensorFallback || curProf()->sensor == SENS_LIQUID ? L"Liquid" : L"CPU", lv);
            tc = C_ACCENT();
        }
        tag = tb;
    }
    fanCard(x, y, w, L"AIO Fans", tag, tc, pct, -1, !ok, ok ? FT_AIO : -1, 0, sl, man, 0);
}

static void fanSourceText(const FanView *v, const FanCurve *f, wchar_t *out);

/* what a controllable fan's card says under its name */
#ifndef C_GREEN
#define C_GREEN (T.ocean ? ARGBC(0x6FD3B0) : ARGBC(0x10B981))
#endif
static const wchar_t *ctlTag(const FanView *v, int t, ARGB *c, wchar_t *buf)
{
    *c = T.faint;
    switch (v->ctl[t]) {
    case FCTL_ON:
        if (v->manual[t] >= 0) { *c = C_AMBER; swprintf(buf, 48, L"Manual %d%%", v->manual[t]); return buf; }
        else {
            wchar_t sn[48], tv[16];
            FanCurve onLiq;
            const FanCurve *fc = &g_fcfg.c[t];
            if (t == FT_CPU && v->nvmeBoost && v->nvmeSrc >= FSRC_SSD0 && v->nvmeSrc < FSRC_N) {
                /* 1.1.17: the NVMe boost is on: shown in green, so it reads as for a while */
                fmtTemp(v->src[v->nvmeSrc], tv);
                const wchar_t *dn = v->srcName[v->nvmeSrc];   /* "SSD D:" */
                swprintf(buf, 48, L"Following NVMe %ls %ls", !wcsncmp(dn, L"SSD ", 4) ? dn + 4 : dn, tv);
                *c = C_GREEN;
                return buf;
            }
            if (t == FT_CPU && cpuSyncActive()) { onLiq = *fc; onLiq.src = FSRC_COOL; onLiq.mix = FMIX_ONE; onLiq.mask = 1u << FSRC_COOL; fc = &onLiq; }
            fanSourceText(v, fc, sn);
            /* the live reading, as in the header (2.9.104): the curve itself works on the held value (hysteresis), shown under the graph */
            float live = fc->mix == FMIX_ONE && fc->src >= 0 && fc->src < FSRC_N && !isnan(v->src[fc->src]) ? v->src[fc->src] : v->inT[t];
            fmtTemp(live, tv);
            *c = C_ACCENT();
            swprintf(buf, 48, L"Following %ls %ls", sn, tv);
            return buf;
        }
    case FCTL_SAFE: *c = C_AMBER; return L"Sensor lost \x00B7 100%";
    case FCTL_WAIT: if (v->waitS > 0) { swprintf(buf, 48, L"Flux in %d s", v->waitS); return buf; } return L"Waiting for the sensor";
    case FCTL_BLOCKED: *c = C_AMBER; return L"Fan Control is running";
    case FCTL_ERR: *c = C_RED; return L"Write failed";
    default: return t == FT_GPU ? L"Driver" : L"BIOS";
    }
}

static void sensorRow(float x, float y, const wchar_t *label, const wchar_t *sub, float t, int first)
{
    float R = x + COLW - 16;
    if (!first) sep(x, y);
    if (sub && sub[0]) {
        text(label, x + 16, y + FS_ROW / 2.0f - 17, 250, 17, 12.5f, 0, T.text, 0);
        text(sub, x + 16, y + FS_ROW / 2.0f + 1, 270, 15, 10.5f, 0, T.faint, 0);
    } else text(label, x + 16, y, 250, FS_ROW, 12.5f, 0, T.text, 0);
    wchar_t v[16];
    fmtTemp(t, v);
    text(v, R - 120, y, 120, FS_ROW, 13.5f, 1, T.text, 2);
}

static const wchar_t *sioHint(int s)
{
    switch (s) {
    case SIO_NO_PAWNIO: return L"Install LibreHardwareMonitor once (it sets up PawnIO)";
    case SIO_NO_ACCESS: return L"Run Flux as administrator";
    case SIO_NO_MODULE: return L"PawnIO refused the LpcIO module";
    case SIO_BUSY: return L"Another program holds the ISA bus; retrying";
    case SIO_NOT_FOUND: return L"No Nuvoton Super I/O at 0x2E / 0x4E";
    case SIO_DENIED: return L"PawnIO refused the hardware-monitor ports";
    case SIO_BADVENDOR: return L"The chip did not answer as Nuvoton";
    case SIO_UNKNOWN: return L"Unsupported chip or base address";
    default: return L"Looking for the Super I/O\x2026";
    }
}

/* [ - value + ] right-aligned at `right`; code: 0 hysteresis, 1 response time, 2 max speed, 3 start delay */
static void stepperW(int id, int code, float right, float cy, const wchar_t *val, float w)
{
    float h = 28, x = right - w, y = cy - h / 2;
    fillRR(x, y, w, h, 8, T.track);
    for (int k = 0; k < 2; k++) {
        float bx = k ? x + w - 28 : x;
        if (g_hot == id && g_hotSeg == code * 2 + k) fillRR(bx + 2, y + 2, 24, h - 4, 6, T.hover);
        text(k ? L"+" : L"\x2212", bx, y, 28, h, 14, 0, T.text, 1);
        zone(id, bx, y, 28, h, 0, code * 2 + k);
    }
    text(val, x + 28, y, w - 56, h, 12.5f, 1, T.text, 1);
}
static void stepperId(int id, int code, float right, float cy, const wchar_t *val) { stepperW(id, code, right, cy, val, 104); }
static void stepper(int code, float right, float cy, const wchar_t *val) { stepperId(H_FSTEP, code, right, cy, val); }

static void fanSourceText(const FanView *v, const FanCurve *f, wchar_t *out)
{
    int n = 0;
    for (int i = 0; i < FSRC_N; i++) if (f->mask & (1u << i)) n++;
    if (f->mix == FMIX_MAX) swprintf(out, 48, L"Highest of %d", n);
    else if (f->mix == FMIX_AVG) swprintf(out, 48, L"Average of %d", n);
    else lstrcpynW(out, srcLabel(v, f->src), 48);
}

/* the curve tabs that apply here (by position: Front/AIO, Top, GPU, Pump): no AIO, no AIO or pump curve (2.9.140) */
static unsigned curveMask(void)
{
    if (tabShown(0)) return 0xF;
    return g_cpuFansUi ? 0x7 : 0x6;
}
static void paintFans(void)
{
    const FanView *v = fanView();
    if (!((curveMask() >> (g_fcurve == 2 ? 0 : g_fcurve == 0 ? 1 : g_fcurve == 1 ? 2 : 3)) & 1)) g_fcurve = FT_GPU;
    float x = LCOL, R = x + COLW - 16;

    /* controls */
    sectionTitle(T.grid ? L"Fans" : T.cards ? L"Cooling Channels" : L"Controls", x, SEC_Y);
    float cw = COLW;
    group(x, G_Y, fansCards(v) * FROW_H);            /* one card, a row per fan */
    int k = 0;
    wchar_t tb[48];
    ARGB tc;
    if (v->sio == SIO_OK) {
        /* order: the CPU's (Titan) fans first, top left; Top Intake right of them; the GPU card follows the rest */
        int ord[FAN_MAXCH], no = 0;
        for (int i = 0; i < v->nch; i++) if (i == 1 && !lstrcmpW(v->ch[i].name, L"CPU Fan")) ord[no++] = i;
        for (int i = 0; i < v->nch; i++) if (!(i == 1 && !lstrcmpW(v->ch[i].name, L"CPU Fan"))) ord[no++] = i;
        for (int oi = 0; oi < no; oi++) {
            int i = ord[oi];
            const FanCh *c = &v->ch[i];
            if (!c->shown) continue;
            float cx = x, cy = G_Y + k * FROW_H;
            if (k) sep(x, cy);
            int pct = c->pwm >= 0 ? (c->pwm * 100 + 127) / 255 : -1;
            int role = v->role[i], ft = role == HR_CPU ? FT_CPU : FT_CHASSIS;
            int ctl = (role == HR_CPU || role == HR_CASE) && v->canCtl[ft], lead = ctl && boardCh(ft) == i;
            int titan = i == 1 && !lstrcmpW(c->name, L"CPU Fan") && !g_cpuFansUi && tabShown(0); /* CPU_FAN with the Titan's tach lead only: the AIO card */
            g_rowKey = i;
            g_rowHdr = v->canRole && !titan ? i : -1;
            if (titan) {                                  /* the Titan's radiator fans: curve in the AIO tab, override here */
                aioCard(cx, cy, cw);
                k++;
                continue;
            }
            const wchar_t *tag = ctl ? ctlTag(v, ft, &tc, tb) : role == HR_FULL ? (g_fcfg.master ? L"Full speed (pump)" : L"BIOS") : L"BIOS";
            if (!ctl) tc = T.faint;
            int sl = -1, man = 0;
            if (lead && v->ctl[ft] == FCTL_ON) {                 /* manual override slider while Panel controls it */
                man = v->manual[ft] >= 0;
                sl = v->outPct[ft] >= 0 ? v->outPct[ft] : pct;
                if (g_fmanT == ft && g_fmanDrag >= 0 && (g_dragSlider == FDRAG(ft) || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; }
                if (man && g_fmanT == ft && g_fmanDrag >= 0 && g_dragSlider == FDRAG(ft)) { swprintf(tb, 48, L"Manual %d%%", g_fmanDrag); tag = tb; tc = C_AMBER; }
            }
            fanCard(cx, cy, cw, lead ? g_fcfg.c[ft].name : c->name, tag, tc, pct, c->rpm, 0, lead ? ft : -1,
                    g_fcfg.en[ft], sl, man, 0);
            g_rowHdr = -1;
            k++;
        }
    } else if (v->ok) {
        float cx = x, cy = G_Y;
        text(L"Motherboard fans", cx + 14, cy + 9, cw - 28, 20, 12.5f, 1, T.text, 0);
        textWrap(sioHint(v->sio), cx + 14, cy + 32, cw - 28, FC_H - 40, 11, C_AMBER);
        k++;
    }
    {
        float cx = x, cy = G_Y + k * FROW_H;
        if (k) sep(x, cy);
        int ctl = v->canCtl[FT_GPU];
        const wchar_t *tag = ctl ? ctlTag(v, FT_GPU, &tc, tb) : L"Driver";
        if (!ctl) tc = T.faint;
        int sl = -1, man = 0;
        if (ctl && v->ctl[FT_GPU] == FCTL_ON) {            /* manual slider: below the curve only for 10 minutes and under 70 C (fans.c) */
            man = v->manual[FT_GPU] >= 0;
            sl = man ? v->manual[FT_GPU] : v->outPct[FT_GPU] >= 0 ? v->outPct[FT_GPU] : v->gPct;
            if (g_fmanT == FT_GPU && g_fmanDrag >= 0 && (g_dragSlider == 6 || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; }
            if (man) {
                int m2 = sl;
                swprintf(tb, 48, L"Manual %d%%", m2);
                if (m2 < v->gMin) swprintf(tb, 48, L"Manual %d%% \x00B7 the card\x2019s minimum is %d%%", m2, v->gMin);
                else if (v->curvePct[FT_GPU] > m2 + 1) swprintf(tb, 48, L"Manual %d%% \x00B7 below the curve, for 10 min", m2);
                tag = tb; tc = C_AMBER;
            }
        }
        fanCard(cx, cy, cw, L"GPU Fans", tag, tc, v->gPct, v->gRpm, !v->gpuOk || v->gRpm <= 0, ctl ? FT_GPU : -1, g_fcfg.en[FT_GPU], sl, man, 0);
        k++;
    }
    float wy = G_Y + k * FROW_H + 8;
    if (rolesHint(v)) { text(L"Click BIOS on a fan to choose the curve it follows", x + 4, wy, COLW, 18, 11, 0, T.sub, 0); wy += 18; }
    if (v->fanControlRunning) { text(L"Fan Control is running \x2014 close it to let Flux control the fans", x + 4, wy, COLW, 18, 11, 0, C_AMBER, 0); wy += 18; }
    if (v->warn[0]) { text(v->warn, x + 4, wy, COLW, 18, 11, 0, C_AMBER, 0); wy += 18; }

    /* sensors */
    float sy = fansSensTop(v);
    sectionTitle(T.grid ? L"Drives" : T.cards ? L"Storage & Board" : L"Sensors", x, sy);
    int copied = g_copiedAt && GetTickCount() - g_copiedAt < 1600;
    fillRR(R - 110, sy - 3, 110, 26, 7, g_hot == H_FCOPY ? T.hover : T.track);
    text(copied ? L"Copied \x2713" : L"Copy diagnostics", R - 110, sy - 3, 110, 26, 11, 0, copied ? C_ACCENT() : T.sub, 1);
    zone(H_FCOPY, R - 110, sy - 3, 110, 26, 0, 0);
    int n = fansSensorRows(v);
    float y = sy + 28;
    if (n) group(x, y, n * FS_ROW + 2 * FS_PAD);
    y += FS_PAD;
    int first = 1;
#define SROW(lab, sub, show, val) do { if (show) { sensorRow(x, y, lab, sub, val, first); first = 0; y += FS_ROW; } } while (0)
    if (!T.grid && !T.cards) {
        SROW(L"CPU", L"Tctl/Tdie", v->srcShow[FSRC_CPU], v->srcHold[FSRC_CPU]);
        SROW(L"Coolant", L"Titan 280 RX", v->srcShow[FSRC_COOL], v->srcHold[FSRC_COOL]);
        SROW(L"GPU", v->gpuName, v->srcShow[FSRC_GEDGE], v->srcHold[FSRC_GEDGE]);
        SROW(L"GPU hotspot", NULL, v->srcShow[FSRC_GHOT], v->srcHold[FSRC_GHOT]);
        SROW(L"GPU memory", NULL, v->srcShow[FSRC_GMEM], v->srcHold[FSRC_GMEM]);
    }
    for (int i = 0; i < v->nsen; i++) SROW(v->sen[i].name, NULL, 1, v->sen[i].t);
    for (int i = 0; i < v->nssd; i++) SROW(v->srcName[FSRC_SSD0 + i], v->srcSub[FSRC_SSD0 + i], v->srcShow[FSRC_SSD0 + i], v->srcHold[FSRC_SSD0 + i]);
#undef SROW

    /* curves: the Titan tab's editor */
    x = RCOL; R = x + COLW - 16;
    int sel = aioSel();                                  /* 1: the AIO's fan curve, 2: the pump curve */
    FanCurve *f = &g_fcfg.c[g_fcurve < FAN_NT ? g_fcurve : FT_CPU];
    sectionTitle(T.grid ? L"Curve" : T.cards ? L"Active Curve" : L"Curves", x, SEC_Y);
    group(x, G_Y, FR_BOT - G_Y);
    y = G_Y;
    /* 1: whose curve is shown: the two board / GPU fans, the radiator (or the hub's own) fans, the pump */
    rowLabel(x, y, ROW, L"Curve", NULL, 60);
    {
        /* shown as Front, Top, GPU, Pump (2.9.117); g_fcurve keeps its values (0 top, 1 GPU, 2 front/AIO, 3 pump) */
        const wchar_t *c4[4] = { g_cpuFansUi ? g_fcfg.c[FT_CPU].name : L"AIO Fans", g_fcfg.c[FT_CHASSIS].name, L"GPU Fans", L"Pump" };
        int shown = 0;
        for (int i = 0; i < 4; i++) if (kCurveOrder[i] == g_fcurve) shown = i;
        seg(H_FCURVE, R, y + ROW / 2.0f, 80, c4, 4, shown, curveMask());
    }

    /* 2: the temperature it follows; for the GPU fan also Normal / Quiet */
    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Follow", NULL, 70);
    wchar_t sname[48];
    int synced = sel != 0;                               /* the AIO's curves follow the profile's sensor */
    if (synced) lstrcpyW(sname, curProf()->sensor ? L"CPU" : L"Liquid");
    else fanSourceText(v, f, sname);
    float pw = textW(sname, 12.5f, 1) + 40, px = x + 16 + 76;
    float pmax = g_fcurve == FT_GPU ? R - 2 * 72 - 12 - px : R - px;
    if (pw > pmax) pw = pmax;
    fillRR(px, y + ROW / 2.0f - 15, pw, 30, 8, g_hot == H_FSENSOR ? T.hover : T.track);
    text(sname, px + 12, y + ROW / 2.0f - 15, pw - 34, 30, 12.5f, 1, T.text, 0);
    chevron(px + pw - 15, y + ROW / 2.0f, T.sub);
    if (!synced) zone(H_FSENSOR, px, y + ROW / 2.0f - 15, pw, 30, 0, 0);
    else if (!(sel == 1 && g_cpuFansUi)) zone(H_SENSORDD, px, y + ROW / 2.0f - 15, pw, 30, 0, 0);   /* the profile's sensor */
    if (g_fcurve == FT_GPU) {
        static const wchar_t *gq[2] = { L"Normal", L"Quiet" };
        seg(H_FGQUIET, R, y + ROW / 2.0f, 72, gq, 2, g_gpuQuiet, 3);
    }

    y += ROW; sep(x, y);
    if (sel) {                                           /* the AIO's curves belong to the profile */
        rowLabel(x, y, ROW, L"Profile", sel == 2 ? L"pump mode is on the AIO page" : NULL, 200);
        dropBox(H_PROFILE, R, y + ROW / 2.0f, curProf()->name);
    } else {                                             /* the rarely changed settings, behind one box */
        wchar_t adv[96];
        swprintf(adv, 96, L"%d\x00B0" L"C \x00B7 %d s \x00B7 max %d%% \x00B7 delay %d s", f->hyst, f->resp, f->maxSpd, g_fcfg.delay);
        rowLabel(x, y, ROW, L"Advanced", NULL, 90);
        dropBox(H_FADV, R, y + ROW / 2.0f, adv);
    }

    y += ROW; sep(x, y);
    const Curve *c = curCurve();
    if (pumpFixedShown()) {                              /* a fixed pump mode: the curve is kept but not used */
        wchar_t msg[96];
        static const wchar_t *mn[4] = { L"", L"Quiet", L"Balanced", L"Extreme" };
        int pm = curProf()->pumpMode;
        swprintf(msg, 96, L"The pump runs %ls \x2014 a steady %d%%", mn[pm >= 1 && pm <= 3 ? pm : 2], LK_PUMP_FIXED[pm >= 1 && pm <= 3 ? pm : 2]);
        text(msg, x + 16, GR_TOP + GR_H / 2.0f - 22, COLW - 32, 24, 14, 1, T.text, 1);
        text(L"Set the pump to Curve on the AIO page to use this curve", x + 16, GR_TOP + GR_H / 2.0f + 6, COLW - 32, 20, 12, 0, T.sub, 1);
    } else {
        if (g_view == 0) paintGraph(c);
        else paintTable(c);
    }
    if (g_view == 0 && !pumpFixedShown()) {              /* what this graph is */
        static const wchar_t *fn[4] = { L"Top fan", L"GPU fan", L"Radiator fan", L"Pump" };
        wchar_t cap[96];
        swprintf(cap, 96, L"%ls speed by %ls", g_fcurve == FT_CPU && !g_cpuFansUi ? L"AIO fan" : fn[g_fcurve], sname);
        text(cap, PX0, GR_TOP + 6, PX1 - PX0, 18, 11.5f, 1, T.sub, 1);   /* midway between the row line above and the 100% line */
    }

    y = GR_TOP + GR_H;
    sep(x, y);
    wchar_t nowS[120], tv[16];
    ARGB nc = T.sub;
    int t = g_fcurve < FAN_NT ? g_fcurve : FT_CPU;
    if (sel) {                                           /* the AIO's curves: what the hub runs now */
        float lt; int lp, ll, lm;
        fanLive(&lt, &lp, &ll, &lm);
        if (ll) { fmtTemp(lt, tv); swprintf(nowS, 120, L"Now %ls \x2192 %d%%", tv, lp); }
        else lstrcpyW(nowS, L"The curve applies once the hub is connected");
    } else switch (v->ctl[t]) {
    case FCTL_ON: fmtTemp(v->inT[t], tv); swprintf(nowS, 120, L"Now %ls \x2192 %d%%", tv, v->outPct[t]); break;
    case FCTL_SAFE: nc = C_AMBER; lstrcpyW(nowS, L"Sensor lost \x2014 running at 100%"); break;
    case FCTL_WAIT: if (v->waitS > 0) swprintf(nowS, 120, L"Flux takes over in %d s", v->waitS); else lstrcpyW(nowS, L"Waiting for the sensor"); break;
    case FCTL_BLOCKED: nc = C_AMBER; lstrcpyW(nowS, L"Close Fan Control to let Flux control the fans"); break;
    case FCTL_ERR: nc = C_RED; lstrcpyW(nowS, L"Couldn't write the fan setting"); break;
    case FCTL_NA: lstrcpyW(nowS, t == FT_GPU ? L"The Radeon's fan tuning isn't available" : L"This fan can't be controlled here"); break;
    default:
        if (!g_fcfg.master) lstrcpyW(nowS, L"Turn on Flux control to use the curves");
        else lstrcpyW(nowS, t == FT_GPU ? L"Off for the GPU \x2014 the driver keeps control" : L"Off for this fan \x2014 BIOS keeps control");
    }
    float bw = pumpFixedShown() ? 0 : cvButtons(x, y);
    if (!pumpFixedShown()) {                             /* Graph / Table, next to Edit curve */
        static const wchar_t *vw[2] = { L"Graph", L"Table" };
        seg(H_VIEW, x + COLW - 16 - bw + 4, y + 22, 56, vw, 2, g_view, 3);
        bw += 2 * 56 + 8;
    }
    text(nowS, x + 16, y, COLW - 32 - bw, 44, 12.5f, 0, nc, 0);
    paintSim(x, FR_BOT + 22);
}

static void fanStep(int code, int plus)
{
    FanCurve *f = &g_fcfg.c[g_fcurve];
    int d = plus ? 1 : -1;
    switch (code) {
    case 0: f->hyst += d; if (f->hyst < 0) f->hyst = 0; if (f->hyst > 10) f->hyst = 10; break;
    case 1: f->resp += d; if (f->resp < 0) f->resp = 0; if (f->resp > 30) f->resp = 30; break;
    case 2: f->maxSpd += 5 * d; if (f->maxSpd < 30) f->maxSpd = 30; if (f->maxSpd > 100) f->maxSpd = 100; break;
    case 3: g_fcfg.delay += 5 * d; if (g_fcfg.delay < 0) g_fcfg.delay = 0; if (g_fcfg.delay > 300) g_fcfg.delay = 300; break;
    }
    changed();
}

static void fanSensorMenu(HWND hwnd)
{
    const FanView *v = fanView();
    FanCurve *f = &g_fcfg.c[g_fcurve];
    POINT pt = { (LONG)((RCOL + 16 + 76) * S), (LONG)((G_Y + ROW + ROW / 2.0f + 16) * S) };   /* under the Follow box (row 2) */
    ClientToScreen(hwnd, &pt);
    HMENU m = CreatePopupMenu(), mx = CreatePopupMenu(), av = CreatePopupMenu();
    for (int i = 0; i < FSRC_N; i++) {
        if (!srcExists(v, i)) continue;
        wchar_t lab[96];
        if (v->srcSub[i][0] && i >= FSRC_SSD0) swprintf(lab, 96, L"%ls  %ls", srcLabel(v, i), v->srcSub[i]);
        else lstrcpynW(lab, srcLabel(v, i), 96);
        AppendMenuW(m, MF_STRING | (f->mix == FMIX_ONE && f->src == i ? MF_CHECKED : 0), 100 + i, lab);
        AppendMenuW(mx, MF_STRING | (f->mix == FMIX_MAX && (f->mask & (1u << i)) ? MF_CHECKED : 0), 200 + i, lab);
        AppendMenuW(av, MF_STRING | (f->mix == FMIX_AVG && (f->mask & (1u << i)) ? MF_CHECKED : 0), 300 + i, lab);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_POPUP | (f->mix == FMIX_MAX ? MF_CHECKED : 0), (UINT_PTR)mx, L"Highest of");
    AppendMenuW(m, MF_POPUP | (f->mix == FMIX_AVG ? MF_CHECKED : 0), (UINT_PTR)av, L"Average of");
    int cmd = TrackMenuOD(m, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);                                     /* destroys the submenus too */
    if (cmd >= 100 && cmd < 100 + FSRC_N) { f->mix = FMIX_ONE; f->src = cmd - 100; f->mask = 1u << f->src; changed(); }
    else if (cmd >= 200 && cmd < 400) {
        int mode = cmd < 300 ? FMIX_MAX : FMIX_AVG, i = cmd % 100;
        if (f->mix != mode) { f->mask = f->mix == FMIX_ONE ? 1u << f->src : f->mask; f->mix = mode; }
        f->mask ^= 1u << i;
        if (!f->mask) { f->mix = FMIX_ONE; f->src = i; f->mask = 1u << i; }
        changed();
    }
}
