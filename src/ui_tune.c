/* ui_tune.c - the GPU tab: the Radeon's tuning profiles and the GPU page (it also includes watch_gpu.c at its old place).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ 9070XT tab (gputune.c) */
static GtProfile g_gtEdit;                       /* the profile as edited here */
static int g_gtEditOk;
static float g_gsx0[GK_N], g_gsx1[GK_N];         /* the sliders, as last drawn */
#define GT_DRAG0 20                              /* g_dragSlider = GT_DRAG0 + key while a 9070XT slider is held */
#define GT_CH    64                              /* one control's height */
static int g_gtLock = -1;                        /* the GPU tab's lock: 1 = its controls ignore clicks. Not saved: locked at every
                                                    start. It locks the editor only; Apply at startup and the
                                                    background enforcement still write the saved profile. */
static int gtLocked(void) { if (g_gtLock < 0) g_gtLock = 1; return g_gtLock; }   /* locked every time Panel starts */

/* a padlock in outline (a 24-unit icon grid scaled to `size`): body, shackle, keyhole; open = the shackle's right leg lifted out */
static void padlock(float cx, float cy, int closed, ARGB c)
{
    const float size = 26, k = size / 24, ox = cx - size / 2, oy = cy - size / 2, pw = 2.0f * k;
#define PX(v) ((ox + (v) * k) * S)
#define PY(v) ((oy + (v) * k) * S)
    strokeRR(ox + 5 * k, oy + 11 * k, 14 * k, 10 * k, 2 * k, pw, c);
    GpPen *pen = NULL;
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    float top = closed ? 7 : 5;                                       /* open: the shackle sits 2 units higher */
    GdipDrawLine(G, pen, PX(8), PY(11), PX(8), PY(top));
    GdipDrawArc(G, pen, PX(8), PY(top - 4), 8 * k * S, 8 * k * S, 180, 180);
    if (closed) GdipDrawLine(G, pen, PX(16), PY(top), PX(16), PY(11));
    else GdipDrawLine(G, pen, PX(16), PY(top), PX(16), PY(top + 1.5f));
    GdipDeletePen(pen);
    circle(ox + 12 * k, oy + 16 * k, 1.3f * k, c);
#undef PX
#undef PY
}

static int gtDragKey(void) { return g_dragSlider >= GT_DRAG0 && g_dragSlider < GT_DRAG0 + GK_N ? g_dragSlider - GT_DRAG0 : -1; }

static const wchar_t *const kGtName[GK_N] = { L"Core voltage offset", L"Power limit", L"Max core clock", L"Min core clock",
                                              L"VRAM clock", L"TDC limit" };
static const wchar_t *const kGtUnit[GK_N] = { L"mV", L"%", L"MHz", L"MHz", L"MHz", L"%" };
static const int kGtStep[GK_N] = { 5, 1, 10, 10, 10, 1 };       /* stepper; the slider snaps to the same step */

static float gpuBottomReserved(void)
{
    float gpu = SEC_Y + 28 + GK_N * (GT_CH + 8) + 52 + 20;   /* controls, the lock row, the ADLX note */
    float osd = G_Y + 3 * ROW + 12 + 68 + 6 * 44.0f + 14;     /* Game Overlay: status, RTSS banner, six rows */
    return gpu > osd ? gpu : osd;
}

/* signed for offsets and percentages, plain for absolute clocks */
static void gtFmt(int k, int v, int sign, wchar_t *out, int n)
{
    const wchar_t *unit = kGtUnit[k];
    if (!sign) swprintf(out, n, L"%d %ls", v, unit);
    else if (v < 0) swprintf(out, n, L"\x2212%d %ls", -v, unit);
    else if (v > 0) swprintf(out, n, L"+%d %ls", v, unit);
    else swprintf(out, n, L"0 %ls", unit);
}
static int gtSigned(int k) { const GpuTune *t = &gtView()->cur; return k == GK_VOLT || k == GK_POWER || k == GK_TDC || t->min[k] < 0; }

static const wchar_t *gtStatus(const GtView *v, ARGB *c)
{
    *c = T.faint;
    if (!v->ok) return L"Reading\x2026";
    if (v->resetWaitS > 0 && v->armed) {                 /* 1.1.22 */
        static wchar_t b[64];
        *c = C_AMBER;
        swprintf(b, 64, L"Driver reset \x00B7 re-applying in %d s", v->resetWaitS);
        return b;
    }
    switch (v->state) {
    case GT_NA: return L"No Radeon with manual tuning";
    case GT_WAIT: { static wchar_t b[48]; swprintf(b, 48, L"Applying in %d s", v->waitS); return b; }
    case GT_APPLIED: *c = C_ACCENT(); return v->matches ? L"Applied by Flux" : L"Applying\x2026";
    case GT_REAPPLIED: *c = C_ACCENT(); return L"Re-applied (changed externally)";
    case GT_BLOCKED: *c = C_AMBER; return L"Close MSI Afterburner to let Flux apply";
    case GT_CRASH: *c = C_AMBER; return L"Crashed again and again \x00B7 Apply again?";
    case GT_PAUSED: *c = C_AMBER; return L"Changed externally 3 times in a minute \x00B7 paused";
    case GT_ERROR: *c = C_RED; return L"Apply failed \x00B7 see Copy diagnostics";
    case GT_REJECTED: {
        static wchar_t b[96];
        static const wchar_t *const kn[GK_N] = { L"Core voltage", L"Power limit", L"Max core clock", L"Min core clock", L"VRAM clock", L"TDC" };
        *c = C_AMBER;
        if (v->rejKey == GK_FMAX && v->rejHave > v->rejWant) swprintf(b, 96, L"Max core clock: %+d is the lowest Flux can set (Adrenalin goes lower)", v->rejHave);
        else if (v->rejKey >= 0 && v->rejKey < GK_N) swprintf(b, 96, L"The card didn't take %ls %+d (kept %+d)", kn[v->rejKey], v->rejWant, v->rejHave);
        else lstrcpyW(b, L"The card didn't take the profile");
        return b;
    }
    default: return L"Not applied";
    }
}

static void gtRange(int k, int *lo, int *hi, int *def)
{
    const GpuTune *t = &gtView()->cur;
    *lo = t->min[k]; *hi = t->max[k];
    *def = t->hasDef[k] ? t->def[k] : t->val[k];
    if (k == GK_FMAX) {                                  /* 2.9.114: below what stays when Panel writes it (-400 on a 9070 XT): not offered */
        static int floorV = 0x7FFFFFFF;
        static ULONGLONG at;
        if (!at || GetTickCount64() - at > 5000) { floorV = gpuFmaxFloor(); at = GetTickCount64(); }
        if (floorV != 0x7FFFFFFF && floorV > *lo && floorV < *hi) *lo = floorV;
    }
}

static void gtEditSync(void)
{
    const GtProfile *p = &gtView()->prof;
    if (!g_gtEditOk && p->version) { g_gtEdit = *p; g_gtEditOk = 1; }
}

/* a key the profile sets shows the profile's value; any other key shows what the card has (and is not written) */
static int gtSet(int k) { return (g_gtEdit.cur.mask >> k) & 1; }
static int gtShown(int k) { return gtSet(k) ? g_gtEdit.cur.val[k] : gtView()->cur.val[k]; }

static void gtSetVal(int k, int v, int save)
{
    int lo, hi, def;
    gtRange(k, &lo, &hi, &def);
    if (hi > lo) { if (v < lo) v = lo; if (v > hi) v = hi; }
    g_gtEdit.cur.val[k] = v;
    g_gtEdit.cur.mask |= 1u << k;
    if (save) gtSetProfile(&g_gtEdit);
    redraw();
}

static void gtSlider(int k, float x)
{
    int lo, hi, def;
    gtRange(k, &lo, &hi, &def);
    if (hi <= lo) return;
    float f = g_gsx1[k] > g_gsx0[k] ? (x - g_gsx0[k]) / (g_gsx1[k] - g_gsx0[k]) : 0;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    int v = lo + (int)floorf(f * (hi - lo) + 0.5f);
    int st = kGtStep[k];
    if (v != lo && v != hi && st > 1) v = def + (int)floorf((v - def) / (float)st + 0.5f) * st;   /* steps around stock */
    gtSetVal(k, v, 0);
}

static float gtControl(int k, float x, float y)
{
    const GtView *v = gtView();
    float R = x + COLW - 16;
    int lo, hi, def, val = gtShown(k), sg = gtSigned(k);
    gtRange(k, &lo, &hi, &def);
    wchar_t pv[24], cv[24], sv[24], sub[128];
    gtFmt(k, val, sg, pv, 24);
    gtFmt(k, def, sg, sv, 24);
    gtFmt(k, v->cur.val[k], sg, cv, 24);
    group(x, y, GT_CH);
    text(kGtName[k], x + 16, y + 6, gtSet(k) ? 165 : 220, 20, 13.5f, 0, T.text, 0);
    int differs = gtSet(k) && v->cur.val[k] != val;
    if (gtSet(k)) swprintf(sub, 128, L"Now %ls \x00B7 stock %ls", cv, sv);
    else swprintf(sub, 128, L"Now %ls \x00B7 left to the driver", cv);
    float tw = R - 128 - 8 - x - 16 - (gtSet(k) ? 58 : 0);
    text(sub, x + 16, y + 25, tw, 16, 11, differs ? 1 : 0, differs ? C_AMBER : T.sub, 0);
    if (gtSet(k)) {                                   /* back to "not set by Panel" */
        float bx = R - 128 - 8 - 50;
        fillRR(bx, y + 10, 50, 24, 7, g_hot == H_GTAUTO && g_hotSeg == k ? T.hover : T.track);
        text(L"Auto", bx, y + 10, 50, 24, 11, 0, T.sub, 1);
        zone(H_GTAUTO, bx, y + 10, 50, 24, 0, k);
    }
    stepperW(H_GTSTEP, k, R, y + 22, pv, 128);
    float sx0 = x + 16 + 9, sx1 = R - 9, cy = y + 50;
    float f = hi > lo ? (float)(val - lo) / (hi - lo) : 0;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    float kx = sx0 + (sx1 - sx0) * f;
    float dx = hi > lo ? sx0 + (sx1 - sx0) * (float)(def - lo) / (hi - lo) : sx0;
    fillRR(sx0, cy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
    if (dx >= sx0 && dx <= sx1) {
        fillRR(kx < dx ? kx : dx, cy - 2.5f, fabsf(kx - dx), 5, 2.5f, C_ACCENT());
        if (dx > sx0 + 1 && dx < sx1 - 1) line(dx, cy - 6, dx, cy + 6, 1, T.faint);   /* the stock mark, unless it is an end of the range */
    }
    circle(kx, cy + 0.6f, 8.5f, 0x26000000);
    circle(kx, cy, 8, KNOB_C());
    if (!T.dark) ring(kx, cy, 8, 1, T.line);
    zone(H_GTSLIDER, sx0 - 12, cy - 11, sx1 - sx0 + 24, 22, 0, k);
    g_gsx0[k] = sx0; g_gsx1[k] = sx1;
    return y + GT_CH;
}

/* "-60 mV · -10 % · 3100 MHz" for a slot or the applied values */
static void gtSummary(const GtValues *g, wchar_t *out, int n)
{
    out[0] = 0;
    for (int k = 0; k < GK_N; k++) {
        if (!(g->mask & (1u << k)) || !gtView()->cur.has[k]) continue;
        const GpuTune *t = &gtView()->cur;
        if (k != GK_VOLT && k != GK_POWER && t->hasDef[k] && g->val[k] == t->def[k]) continue;   /* stock: left out */
        wchar_t e[32];
        gtFmt(k, g->val[k], gtSigned(k), e, 32);
        if (out[0]) wcsncat(out, L" \x00B7 ", (size_t)(n - lstrlenW(out) - 1));
        wcsncat(out, e, (size_t)(n - lstrlenW(out) - 1));
    }
    if (!out[0]) lstrcpynW(out, L"Stock", n);
}

#include "watch_gpu.c"                                  /* GPU and cooling watches by day (step 2: moved out, unchanged) */

/* the GPU page's Hotspot section: the gap now, today's (at 250 W), the reference, and the days as a line */
static float g_gtLeftBottom;
static __attribute__((unused)) void paintHotspot(float y)
{
    if (g_hdN < 0) hdLoad();
    float x = LCOL, W = WIN_W - LCOL - RMARG;
    {
        wchar_t st[120], tt[64];
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        hdTuneText(&c, tt, 64);
        swprintf(st, 120, L"hotspot minus GPU \x00B7 each tuning on its own \x00B7 now: %ls", tt);
        sectionTitleSub(L"Hotspot", st, x, y);
    }
    y += 28;
    fillRR(x, y, W, 262, 12, T.group);
    {   /* 2.9.129: stability of this tuning and cooling against its first days, one line at the bottom */
        TlRec *r = tlCur();
        wchar_t ln[220] = L"", part[120];
        if (r) {
            swprintf(part, 120, L"This tuning: %.1f h played \x00B7 %u crash%ls", r->playS / 3600.0f, r->crashes, r->crashes == 1 ? L"" : L"es");
            lstrcatW(ln, part);
        }
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        float g, l, gr, fr;
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].nC >= HD_MIN) { last = &g_hd[i]; break; }
        if (last && hdCoolRef(last, &g, &l, &gr, &fr) && last->day != g_hd[0].day) {
            swprintf(part, 120, L"   \x00B7   Cooling vs first days: GPU %+.1f\x00B0, liquid %+.1f\x00B0", hdCool(last, 0) - g, hdCool(last, 1) - l);
            lstrcatW(ln, part);
        } else lstrcatW(ln, L"   \x00B7   Cooling: compared once there are days to compare");
        ARGB lc = r && r->crashes >= 2 ? C_AMBER : T.sub;
        text(ln, x + 16, y + 232, W - 32, 20, 11.5f, 0, lc, 0);
    }
    DWORD today = hdToday();
    const HdDay *td = NULL;                              /* today's entry with the tuning in use now, if any */
    {
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        for (int i = g_hdN - 1; i >= 0 && g_hd[i].day == today; i--) if (hdSame(&g_hd[i], &c) || (!c.has && !g_hd[i].has)) { td = &g_hd[i]; break; }
    }
    int same = 0;
    HdDay curT;
    memset(&curT, 0, sizeof curT);
    hdTuning(&curT.volt, &curT.fmax, &curT.pwr, &curT.has);
    float tv = td && td->n >= 60 ? hdNorm(td) : NAN, base = hdBaseFor(td ? td : &curT, &same);
    (void)same;
    /* four figures */
    const wchar_t *lab[4] = { L"Now", L"Today, under load", L"At the start", L"Change" };
    wchar_t val[4][24], sub[4][48];
    ARGB vc[4] = { T.text, T.text, T.text, T.text };
    if (!isnan(g_hdLive)) swprintf(val[0], 24, L"%.1f\x00B0", g_hdLive); else lstrcpyW(val[0], L"\x2013");
    lstrcpyW(sub[0], L"hotspot \x2212 GPU");
    if (!isnan(tv)) { swprintf(val[1], 24, L"%.1f\x00B0", tv); swprintf(sub[1], 48, L"at 250 W \x00B7 %u min", td->n / 60); }
    else { lstrcpyW(val[1], L"\x2013"); lstrcpyW(sub[1], L"after 4 min at 200 W+"); }
    if (!isnan(base)) { swprintf(val[2], 24, L"%.1f\x00B0", base); lstrcpyW(sub[2], L"first days with this tuning"); }
    else { lstrcpyW(val[2], L"\x2013"); lstrcpyW(sub[2], L"set by the first days of play"); }
    if (!isnan(tv) && !isnan(base)) {
        float d = tv - base;
        swprintf(val[3], 24, L"%+.1f\x00B0", d);
        lstrcpyW(sub[3], tv >= 30 ? L"high" : d >= 5 ? L"going up: worth a look" : d >= 3 ? L"a little higher" : L"steady");
        vc[3] = tv >= 30 || d >= 5 ? C_RED : d >= 3 ? C_AMBER : ARGBC(0x10B981);
    } else { lstrcpyW(val[3], L"\x2013"); lstrcpyW(sub[3], L"from the second day on"); }
    if (!isnan(g_hdLive)) vc[0] = g_hdLive >= 30 ? C_AMBER : T.text;
    float tw = (W - 32) / 4;
    for (int i = 0; i < 4; i++) {
        float tx = x + 16 + i * tw;
        text(lab[i], tx, y + 12, tw - 8, 16, 11, 0, T.sub, 0);
        text(val[i], tx, y + 28, tw - 8, 30, 22, 1, vc[i], 0);
        text(sub[i], tx, y + 58, tw - 8, 16, 10.5f, 0, T.faint, 0);
    }
    /* the days: one point per day that counted, the reference dashed, 30 degrees in red */
    float gx = x + 16 + 30, gy = y + 86, gw = W - 32 - 30, gh = 120;
    const float lo = 10, hi = 40;
    for (int t = 10; t <= 40; t += 10) {
        float ly = gy + gh - (t - lo) / (hi - lo) * gh;
        line(gx, ly, gx + gw, ly, 1, t == 30 ? alpha(C_RED, 0x80) : T.line);
        wchar_t l[8];
        swprintf(l, 8, L"%d\x00B0", t);
        text(l, x + 16, ly - 8, 28, 16, 10, 0, t == 30 ? C_RED : T.faint, 0);
    }
    int idx[30], n = 0;                                  /* only the days with the tuning in use now */
    for (int i = g_hdN - 1; i >= 0 && n < 30; i--) if (g_hd[i].n >= 60 && (hdSame(&g_hd[i], &curT) || (!curT.has && !g_hd[i].has))) idx[n++] = i;
    if (!isnan(base)) {
        float by = gy + gh - (base - lo) / (hi - lo) * gh;
        for (float dx = 0; dx < gw; dx += 10) line(gx + dx, by, gx + (dx + 5 < gw ? dx + 5 : gw), by, 1, T.sub);
    }
    if (!n) text(L"No days with this tuning yet: it fills in as you play (each day once the GPU has run 200 W+ for 4 minutes)", gx, gy, gw, gh, 11.5f, 0, T.faint, 1);
    else {
        float px = 0, py = 0;
        for (int j = n - 1, k = 0; j >= 0; j--, k++) {
            float v = hdNorm(&g_hd[idx[j]]);
            if (v < lo) v = lo;
            if (v > hi) v = hi;
            float cx = n == 1 ? gx + gw / 2 : gx + 6 + k * (gw - 12) / (n - 1), cy = gy + gh - (v - lo) / (hi - lo) * gh;
            if (k) line(px, py, cx, cy, 2, C_ACCENT());
            fillRR(cx - 3.5f, cy - 3.5f, 7, 7, 3.5f, v >= 30 || (!isnan(base) && v >= base + 5) ? C_RED : C_ACCENT());
            px = cx; py = cy;
        }
        /* the first and last day under the line */
        for (int e = 0; e < 2 && n; e++) {
            const HdDay *dd = &g_hd[idx[e ? 0 : n - 1]];
            ULARGE_INTEGER u; FILETIME ft; SYSTEMTIME st;
            u.QuadPart = (ULONGLONG)dd->day * 864000000000ULL;
            ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
            FileTimeToSystemTime(&ft, &st);
            wchar_t l[16];
            swprintf(l, 16, L"%02d/%02d", st.wDay, st.wMonth);
            text(l, e ? gx + gw - 60 : gx, gy + gh + 4, 60, 14, 10, 0, T.faint, e ? 2 : 0);
            if (n == 1) break;
        }
    }
}

static void paintGpuTune(void)
{
    const GtView *v = gtView();
    gtEditSync();
    float x = LCOL;
    float ty = SEC_Y;
    sectionTitleSub(L"Tuning", L"undervolt, clocks, power", x, ty);
    float y = ty + 28;
    int shown = 0;
    if (v->ok && g_gtEditOk)
        for (int k = 0; k < GK_N; k++) {
            if (!v->cur.has[k]) continue;
            y = gtControl(k, x, y) + 8;
            shown++;
        }
    if (!shown) text(v->ok ? L"The driver reports no adjustable values" : L"Reading\x2026", x + 16, y, COLW - 32, 20, 12.5f, 0, T.sub, 0);
    else {
        int lk = gtLocked();
        if (lk) fillRR(x, ty + 28, COLW, y - 8 - (ty + 28), 12, alpha(T.bg, 0x8C));   /* locked: the controls dimmed */
        group(x, y, 44);
        padlock(x + 30, y + 24, lk, lk ? C_ACCENT() : T.sub);
        text(lk ? L"Locked" : L"Unlocked", x + 52, y + 5, 120, 20, 13, 1, T.text, 0);
        text(lk ? L"Tuning and profiles can't be changed" : L"Lock to keep these values from being changed",
             x + 52, y + 23, COLW - 52 - 112, 16, 11, 0, T.sub, 0);
        float lbx = x + COLW - 16 - 86;
        fillRR(lbx, y + 9, 86, 26, 8, lk || g_hot == H_GTLOCK ? T.hover : T.track);
        if (lk) segRaised(lbx, y + 9, 86, 26);
        text(lk ? L"Unlock" : L"Lock", lbx, y + 9, 86, 26, 12, 1, T.text, 1);
        zone(H_GTLOCK, x, y, COLW, 44, 0, 0);
        y += 44 + 8;
        if (!v->cur.viaAdl) text(L"Through ADLX (AMD's driver API, as Adrenalin)", x + 16, y, COLW - 32, 18, 11, 0, T.faint, 0);
        y += 20;
    }
    g_gtLeftBottom = y;

    x = RCOL;
    float R = x + COLW - 16;
    sectionTitleSub(L"Profiles", L"saved GPU setups", x, SEC_Y);
    ARGB sc;
    const wchar_t *st = gtStatus(v, &sc);
    group(x, G_Y, 4 * ROW);
    /* slots 1..5: a click loads a saved slot into the editor (Apply writes it), like Afterburner's profile buttons */
    static const wchar_t *slotLab[GT_SLOTS] = { L"1", L"2", L"3", L"4", L"5" };
    rowLabel(x, G_Y, ROW, L"Slot", NULL, 120);
    seg(H_GTSLOT, R, G_Y + ROW / 2.0f, 44, slotLab, GT_SLOTS, g_gtEdit.slot, 0x1F);
    for (int i = 0; i < GT_SLOTS; i++)
        if (g_gtEdit.slots[i].mask) circle(R - 44 * (GT_SLOTS - i) + 34, G_Y + ROW / 2.0f - 8, 2.5f, C_ACCENT());
    sep(x, G_Y + ROW);
    {
        const GtValues *sl = &g_gtEdit.slots[g_gtEdit.slot];
        wchar_t sum[96], lab[24];
        if (sl->mask) gtSummary(sl, sum, 96); else lstrcpyW(sum, L"Empty");
        swprintf(lab, 24, L"Slot %d", g_gtEdit.slot + 1);
        rowLabel(x, G_Y + ROW, ROW, lab, sum, COLW - 32 - 170);
        button(H_GTSAVE, R - 80, G_Y + ROW + 10, 80, 28, L"Save");
        if (sl->mask) button(H_GTCLEAR, R - 166, G_Y + ROW + 10, 80, 28, L"Clear");
    }
    sep(x, G_Y + 2 * ROW);
    rowLabel(x, G_Y + 2 * ROW, ROW, L"Apply at startup", L"Only once the values are proven stable", 240);
    toggle(H_GTSTART, R, G_Y + 2 * ROW + ROW / 2.0f, g_gtEdit.atStartup);
    sep(x, G_Y + 3 * ROW);
    text(L"Status", x + 16, G_Y + 3 * ROW, 80, ROW, 13.5f, 0, T.text, 0);
    text(st, x + 96, G_Y + 3 * ROW, COLW - 112, ROW, 12, 1, sc, 2);

    float by = G_Y + 4 * ROW + 16;
    int crash = v->state == GT_CRASH;
    int canWrite = v->ok && v->state != GT_NA && !v->afterburner;
    ARGB pc = crash ? C_AMBER : T.text;
    fillRR(x, by, 120, 36, 10, canWrite ? (g_hot == H_GTAPPLY ? alpha(pc, 0xD0) : pc) : T.track);
    text(crash ? L"Apply again" : L"Apply", x, by, 120, 36, 13, 1, canWrite ? T.bg : T.faint, 1);
    if (canWrite) zone(H_GTAPPLY, x, by, 120, 36, 0, 0);
    button(H_GTCUR, x + 130, by + 4, 150, 28, L"Use current values");
    if (canWrite) button(H_GTRESET, x + 290, by + 4, COLW - 290, 28, L"Reset to stock");
    else { fillRR(x + 290, by + 4, COLW - 290, 28, 8, T.track); text(L"Reset to stock", x + 290, by + 4, COLW - 290, 28, 12.5f, 0, T.faint, 1); }

    if (gtLocked()) fillRR(x - 2, G_Y, COLW + 4, by + 36 + 12 - G_Y, 12, alpha(T.bg, 0x8C));   /* past the buttons: its rounded corner left Apply's corner undimmed */
    float ny = by + 50;
    {
        const OsdView *ov = osdView();
        wchar_t cl[160];
        cl[0] = 0;
        for (int i = 0; i < ov->ncf; i++)
            if (ov->cf[i].what & CF_GPU) { if (cl[0]) wcsncat(cl, L", ", 159 - wcslen(cl)); wcsncat(cl, ov->cf[i].name, 159 - wcslen(cl)); }
        if (cl[0]) {
            wchar_t t2[200];
            swprintf(t2, 200, L"Also tuning the GPU: %ls%ls", cl, v->afterburner ? L" (Flux waits until it closes)" : L"");
            text(t2, x + 16, ny, COLW - 32, 18, 11.5f, 1, C_AMBER, 0);
            ny += 22;
        } else if (v->afterburner) { text(L"MSI Afterburner is running", x + 16, ny, COLW - 32, 18, 11.5f, 1, C_AMBER, 0); ny += 22; }
    }
    if (v->armed) {
        int edited = 0;
        for (int k = 0; k < GK_N; k++)
            if (((v->applied.mask ^ g_gtEdit.cur.mask) >> k & 1) || ((v->applied.mask >> k & 1) && v->applied.val[k] != g_gtEdit.cur.val[k])) edited = 1;
        wchar_t a[96], t[128];
        gtSummary(&v->applied, a, 96);
        swprintf(t, 128, edited ? L"Keeping %ls until Apply" : L"Keeping %ls", a);
        text(t, x + 16, ny, COLW - 32, 18, 11.5f, 0, T.sub, 0);
        ny += 22;
    }
    textWrap(L"Test new values with a stress test and games before turning on Apply at startup. "
             L"If the driver crashes, Flux applies the same profile again 10 s later; 3 crashes in 15 minutes stop it.",
             x + 16, ny, COLW - 32 - 124, 64, 11, T.faint);
    {
        int copied = g_copiedAt && GetTickCount() - g_copiedAt < 1600;
        fillRR(R - 110, ny, 110, 26, 7, g_hot == H_GTCOPY ? T.hover : T.track);
        text(copied ? L"Copied \x2713" : L"Copy diagnostics", R - 110, ny, 110, 26, 11, 0, copied ? C_ACCENT() : T.sub, 1);
        zone(H_GTCOPY, R - 110, ny, 110, 26, 0, 0);
    }
    /* 1.1.15: no Hotspot section on the GPU page any more (the gap watch still runs and logs) */
}
