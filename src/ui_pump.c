/* ui_pump.c - the AIO tab's pump card (and the old cooling card, kept unused).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

static int pumpRpm(void)
{
    if (g_st.state == LK_OK) for (int i = 0; i < g_st.ndev; i++) if (g_st.dev[i].isPump) return g_st.dev[i].rpm;
    return -1;
}

/* the AIO page's right column (2.9.61): the pump only; every curve is on Fans & Temps */
static void paintPump(void)
{
    float x = RCOL, R = x + COLW - 16;
    Profile *p = curProf();
    sectionTitle(L"Pump", x, SEC_Y);
    int radRow = g_cpuFansUi || hubFanCount() > 0;
    group(x, G_Y, (4 + radRow) * ROW);
    float y = G_Y;
    static const wchar_t *pmn[4] = { L"Quiet", L"Balanced", L"Extreme", L"Curve" };
    rowLabel(x, y, ROW, L"Mode", p->pumpMode == PUMP_CURVE ? L"follows the pump curve" : L"a steady speed", 200);
    dropBox(H_PUMPDD, R, y + ROW / 2.0f, pmn[p->pumpMode >= 1 && p->pumpMode <= 3 ? p->pumpMode - 1 : 3]);

    y += ROW; sep(x, y);
    wchar_t v[48], rv[20];
    int prpm = pumpRpm();
    rowLabel(x, y, ROW, L"Speed", NULL, 120);
    if (prpm >= 0 && g_st.state == LK_OK) { fmtRpm(prpm, rv); swprintf(v, 48, L"%ls \x00B7 %d%%", rv, g_st.pumpPct); }
    else lstrcpyW(v, L"\x2013");
    text(v, R - 200, y, 200, ROW, 13.5f, 1, T.text, 2);

    y += ROW; sep(x, y);
    {
        wchar_t lsub[64];
        LkCalStatus cst;
        lkCalGet(&cst);
        if (cst.state == CAL_RUNNING && !isnan(g_st.liquidRaw)) {   /* the shown value is held during the test: say what the sensor reads */
            wchar_t rv2[16]; fmtTemp(g_st.liquidRaw, rv2);
            swprintf(lsub, 64, L"held for the LED test \x00B7 sensor %ls", rv2);
        } else if (g_st.ledHeat > 0.05f && g_st.ledCorr && !isnan(g_st.liquidRaw)) {
            wchar_t rv2[16]; fmtTemp(g_st.liquidRaw, rv2);
            swprintf(lsub, 64, L"sensor %ls \x00B7 LED heat \x2212%.1f\x00B0", rv2, g_st.ledHeat);
        } else if (g_st.ledHeat > 0.05f) swprintf(lsub, 64, L"as read \x00B7 LED heat \x2248%.1f\x00B0, not taken off", g_st.ledHeat);
        else lstrcpyW(lsub, L"the AIO's own sensor");
        rowLabel(x, y, ROW, L"Liquid", lsub, 240);
    }
    fmtTemp(g_st.liquid, v);
    text(v, R - 120, y, 120, ROW, 13.5f, 1, T.text, 2);

    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Profile", L"curves are on Fans & Temps", 220);
    dropBox(H_PROFILE, R, y + ROW / 2.0f, p->name);

    if (radRow) {                                        /* the radiator fans: on the board (CPU_FAN) or on the hub */
        y += ROW; sep(x, y);
        g_radEditY = y;
        wchar_t nm[64], sb[64], val[48];
        int rpm = -1, pct = -1;
        if (g_cpuFansUi) {
            const FanView *fv = fanView();
            rpm = fv->nch > 1 ? fv->ch[1].rpm : -1;
            pct = fv->outPct[FT_CPU];
            swprintf(sb, 64, L"MB \x00B7 CPU_FAN \x00B7 click to name it");
        } else {
            int tr[2] = { -1, -1 }, tp[2] = { -1, -1 };
            if (titanFans(tr, tp) >= 1) { rpm = tr[0]; pct = tp[0]; }
            lstrcpyW(sb, L"iCUE LINK hub");
        }
        if (g_radName[0]) { if (g_radCount > 1) swprintf(nm, 64, L"%d\x00D7 %ls", g_radCount, g_radName); else lstrcpynW(nm, g_radName, 64); }
        else if (g_radCount > 1) swprintf(nm, 64, L"Radiator fans (%d)", g_radCount);
        else lstrcpyW(nm, L"Radiator fans");
        if (!(g_edit && g_editMode == 1)) rowLabel(x, y, ROW, nm, sb, 260);
        wchar_t rv[20];
        if (rpm >= 0) { fmtRpm(rpm, rv); if (pct >= 0) swprintf(val, 48, L"%ls \x00B7 %d%%", rv, pct); else lstrcpyW(val, rv); }
        else lstrcpyW(val, L"\x2013");
        text(val, R - 160, y, 160, ROW, 13.5f, 1, T.text, 2);
        if (g_cpuFansUi) zone(H_RADROW, x + 8, y + 2, COLW - 16, ROW - 4, 0, 0);
    }

    button(H_GOCURVES, x + COLW - 16 - 170, G_Y + (4 + radRow) * ROW + 14, 170, 32, L"Open fan & pump curves");

    /* LED heat (2.9.92): measure how much the pump's LEDs warm the liquid sensor, then take it off */
    {
        LkCalStatus cs;
        LedCal lc;
        lkCalGet(&cs);
        lkGetLedCal(&lc);
        float ty = G_Y + (4 + radRow) * ROW + 14 + 32 + 22, gy = ty + 30;
        sectionTitle(L"LED heat", x, ty);
        int run = cs.state == CAL_RUNNING;
        group(x, gy, 3 * ROW);
        float yy = gy;
        wchar_t sb[96];
        /* the switch: off by default, the liquid as read until the user turns it on */
        rowLabel(x, yy, ROW, L"Take LED heat off the liquid", g_st.ledCorr ? L"on: the liquid without the LEDs' heat" : L"off: the liquid as the sensor reads it", 300);
        toggle(H_LEDCORR, R, yy + ROW / 2.0f, g_st.ledCorr);
        yy += ROW; sep(x, yy);
        if (lc.valid && lc.ver == 2) swprintf(sb, 96, L"R +%.1f \x00B7 G +%.1f \x00B7 B +%.1f \x00B7 W50 +%.1f \x00B7 W100 +%.1f\x00B0",
                                         lc.k[0], lc.k[1], lc.k[2], lc.h50, lc.h100);
        else lstrcpyW(sb, L"not measured yet");
        rowLabel(x, yy, ROW, L"Measured", sb, 300);
        button(H_LEDCAL, R - 104, yy + (ROW - 30) / 2.0f, 104, 30, run ? L"Cancel" : L"Calibrate heat");
        yy += ROW; sep(x, yy);
        if (run) {                                       /* progress: the step, a bar over the six steps, the minutes */
            float f = (cs.step + fminf(cs.stepSecs / 420.0f, 0.95f)) / (float)(cs.nsteps ? cs.nsteps : 6);
            text(cs.msg, x + 16, yy + 6, COLW - 32, 20, 12, 1, T.text, 0);
            fillRR(x + 16, yy + 32, COLW - 32 - 70, 5, 2.5f, T.track);
            fillRR(x + 16, yy + 32, (COLW - 32 - 70) * f, 5, 2.5f, C_ACCENT());
            wchar_t tm[24];
            swprintf(tm, 24, L"%d:%02d", cs.secs / 60, cs.secs % 60);
            text(tm, R - 60, yy + 24, 60, 20, 12, 0, T.sub, 2);
        } else if (cs.state == CAL_DONE || cs.state == CAL_FAILED) {
            textWrap(cs.msg, x + 16, yy + 6, COLW - 32, ROW - 8, 11.5f, cs.state == CAL_FAILED ? C_AMBER : T.sub);
        } else {
            textWrap(L"About 60\x2013" L"90 min, PC idle. Flux cycles the lights by itself "
                     L"and waits for the liquid to settle at each step.", x + 16, yy + 6, COLW - 32, ROW - 8, 11, T.sub);
        }
    }
}

static __attribute__((unused)) void paintCooling(void)
{
    float x = RCOL, R = x + COLW - 16;
    Profile *p = curProf();
    sectionTitleSub(L"Cooling", L"pump & radiator fans", x, SEC_Y);

    float cbx = x + 16 + 76;                             /* "Copy setup" is in the profile menu now */

    /* profile pill */
    float pw = textW(p->name, 12.5f, 1) + 40;
    if (pw > 190) pw = 190;
    if (!g_edit) {
        fillRR(R - pw, SEC_Y - 4, pw, 30, 8, g_hot == H_PROFILE ? T.hover : T.track);
        text(p->name, R - pw + 12, SEC_Y - 4, pw - 34, 30, 12.5f, 1, T.text, 0);
        chevron(R - 15, SEC_Y + 11, T.sub);
        zone(H_PROFILE, R - pw, SEC_Y - 4, pw, 30, 0, 0);
    }
    if (R - pw - 62 > cbx + 96) text(L"Profile", R - pw - 62, SEC_Y - 4, 54, 30, 12, 0, T.sub, 2);

    group(x, G_Y, 3 * ROW + GR_H + 44);
    float y = G_Y;
    rowLabel(x, y, ROW, L"Follow", L"what the curves go by", 160);
    dropBox(H_SENSORDD, R, y + ROW / 2.0f, p->sensor ? L"CPU" : L"Liquid");

    y += ROW; sep(x, y);
    static const wchar_t *pmn[4] = { L"Quiet", L"Balanced", L"Extreme", L"Curve" };
    wchar_t psub[32] = L"";
    int prpm = pumpRpm();
    if (prpm >= 0) { wchar_t rv[20]; fmtRpm(prpm, rv); swprintf(psub, 32, L"now %ls", rv); }
    rowLabel(x, y, ROW, L"Pump", psub, 160);
    dropBox(H_PUMPDD, R, y + ROW / 2.0f, pmn[p->pumpMode >= 1 && p->pumpMode <= 3 ? p->pumpMode - 1 : 3]);

    y += ROW; sep(x, y);
    static const wchar_t *cv[2] = { L"Radiator fans", L"Pump" };
    rowLabel(x, y, ROW, L"Curve", NULL, 80);
    seg(H_CURVE, R, y + ROW / 2.0f, 104, cv, 2, g_curveTab, 3);

    y += ROW; sep(x, y);
    const Curve *c = curCurve();
    if (!pumpFixedShown()) {
        if (g_view == 0) paintGraph(c);
        else paintTable(c);
        wchar_t cap[80];                                 /* what this graph is */
        swprintf(cap, 80, L"%ls speed by %ls temperature", g_curveTab ? L"Pump" : L"Radiator fan", p->sensor ? L"CPU" : L"liquid");
        if (g_view == 0) text(cap, PX0, GR_TOP + 6, PX1 - PX0, 18, 11.5f, 1, T.sub, 1);   /* midway between the row line above and the 100% line */
    } else {
        /* a fixed pump mode is on: the pump curve is kept but not used, so it isn't shown */
        wchar_t msg[96];
        static const wchar_t *mn[4] = { L"", L"Quiet", L"Balanced", L"Extreme" };
        float cx = x + COLW / 2.0f, cy = GR_TOP + GR_H / 2.0f - 46;
        circle(cx, cy, 20, T.track);
        ring(cx, cy, 9, 2, T.sub);
        line(cx, cy, cx + 5, cy - 4, 2, T.sub);
        wsprintfW(msg, L"Pump mode is %s \x2014 a steady %d%%", mn[p->pumpMode], LK_PUMP_FIXED[p->pumpMode]);
        text(msg, x + 16, GR_TOP + GR_H / 2.0f - 12, COLW - 32, 24, 14, 1, T.text, 1);
        text(L"Choose Curve in the Pump row to edit a pump curve", x + 16, GR_TOP + GR_H / 2.0f + 14, COLW - 32, 20, 12, 0, T.sub, 1);
    }

    y = GR_TOP + GR_H;
    sep(x, y);
    wchar_t nowS[160], tv[16];
    if (g_st.state == LK_OK) {
        fmtTemp(g_st.sensorUsed, tv);
        if (g_st.sensorFallback)
            wsprintfW(nowS, L"CPU temperature unavailable \x2014 following liquid %s", tv);
        else
            wsprintfW(nowS, L"Now %s \x2192 fans %d%% \x00B7 pump %d%%", tv, g_st.fanPct, g_st.pumpPct);
    } else lstrcpyW(nowS, L"Curves apply once the hub is connected");
    float bw = pumpFixedShown() ? 0 : cvButtons(x, y);
    if (!pumpFixedShown()) {                             /* Graph / Table, next to Edit curve */
        static const wchar_t *vw[2] = { L"Graph", L"Table" };
        seg(H_VIEW, x + COLW - 16 - bw + 4, y + 22, 56, vw, 2, g_view, 3);
        bw += 2 * 56 + 8;
    }
    if (g_st.state == LK_OK && !g_st.sensorFallback) {   /* shorter, to fit beside the buttons */
        fmtTemp(g_st.sensorUsed, tv);
        wsprintfW(nowS, L"Now %s \x2192 %d%%", tv, g_curveTab ? g_st.pumpPct : g_st.fanPct);
    }
    text(nowS, x + 16, y, COLW - 32 - bw, 44, 12.5f, 0, g_st.sensorFallback ? C_AMBER : T.sub, 0);
}
