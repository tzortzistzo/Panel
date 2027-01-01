/* ui_curve.c - the curve editor: the graph, its buttons and the table view.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

static float t2x(float t) { return PX0 + (PX1 - PX0) * (t - rangeLo()) / (float)(rangeHi() - rangeLo()); }
static float x2t(float x) { return rangeLo() + (x - PX0) / (PX1 - PX0) * (rangeHi() - rangeLo()); }
static float gy(float pct) { return PY1 - (PY1 - PY0) * pct / 100.0f; }

static void fanLive(float *t, int *pct, int *live, int *man);
static void syncTable(void);

static void cvStop(void) { if (g_cvEdit) { g_cvEdit = 0; g_cvSnapPtr = NULL; syncTable(); } }

/* the Edit / Revert / Done buttons on the "Now" row under a curve, right-aligned; returns the room they take */
static float cvButtons(float x, float y)
{
    float R = x + COLW - 16, cy = y + 9;
    if (g_cvEdit && g_cvSnapPtr != curCurve()) cvStop();          /* another curve was picked: editing ends */
    if (!g_cvEdit) {
        button(H_CVEDIT, R - 96, cy, 96, 26, L"Edit curve");
        return 96 + 12;
    }
    int changedNow = memcmp(&g_cvSnap, g_cvSnapPtr, sizeof g_cvSnap) != 0;
    segRaised(R - 66, cy, 66, 26);
    text(L"Done", R - 66, cy, 66, 26, 12.5f, 1, T.text, 1);
    zone(H_CVDONE, R - 66, cy, 66, 26, 0, 0);
    fillRR(R - 66 - 8 - 72, cy, 72, 26, 8, g_hot == H_CVREVERT && changedNow ? T.hover : T.track);
    text(L"Revert", R - 66 - 8 - 72, cy, 72, 26, 12.5f, 0, changedNow ? T.text : T.faint, 1);
    if (changedNow) zone(H_CVREVERT, R - 66 - 8 - 72, cy, 72, 26, 0, 0);
    return 66 + 8 + 72 + 12;
}


static void paintGraph(const Curve *c)
{
    float x = RCOL;
    int mn = curMin();
    for (int k = 0; k <= 4; k++) {
        float yy = gy(k * 25.0f);
        line(PX0, yy, PX1, yy, 1, k ? T.line : T.faint);
        wchar_t l[8];
        wsprintfW(l, L"%d%%", k * 25);
        text(l, x + 8, yy - 9, PX0 - x - 16, 18, 10.5f, 0, T.sub, 2);
    }
    fillRR(PX0, gy((float)mn), PX1 - PX0, gy(0) - gy((float)mn), 0, alpha(T.text, T.dark ? 0x10 : 0x0A));
    for (int tt = rangeLo(); tt <= rangeHi(); tt += 10) {
        wchar_t l[8];
        wsprintfW(l, L"%d\x00B0", tt);
        line(t2x((float)tt), PY1, t2x((float)tt), PY1 + 4, 1, T.faint);
        text(l, t2x((float)tt) - 24, PY1 + 7, 48, 18, 10.5f, 0, T.sub, 1);
    }

    /* area + line, flat before the first point and after the last */
    PointF poly[LK_MAXPTS + 5];
    int k = 0;
    poly[k].X = PX0 * S; poly[k].Y = gy(c->y[0]) * S; k++;
    for (int i = 0; i < c->n; i++) { poly[k].X = t2x(c->x[i]) * S; poly[k].Y = gy(c->y[i]) * S; k++; }
    int jump = g_tab == 2 && c->y[c->n - 1] < 100;     /* Fans tab: 100% above the last point */
    if (jump) { poly[k].X = t2x(c->x[c->n - 1]) * S; poly[k].Y = gy(100) * S; k++; }
    poly[k].X = PX1 * S; poly[k].Y = gy(g_tab == 2 ? 100 : c->y[c->n - 1]) * S; k++;
    int nl = k;
    poly[k].X = PX1 * S; poly[k].Y = gy(0) * S; k++;
    poly[k].X = PX0 * S; poly[k].Y = gy(0) * S; k++;
    GpSolidFill *b = brush(alpha(T.text, T.dark ? 0x22 : 0x14));
    GdipFillPolygon(G, (GpBrush *)b, poly, k, FillModeAlternate);
    GdipDeleteBrush((GpBrush *)b);
    GpPen *pen = NULL;
    GdipCreatePen1(T.text, 2.2f * S, UnitPixel, &pen);
    GdipSetPenLineJoin(pen, LineJoinRound);
    GdipDrawLines(G, pen, poly + 1, c->n);
    GdipDeletePen(pen);
    GdipCreatePen1(alpha(T.text, 0x70), 1.6f * S, UnitPixel, &pen);
    GdipSetPenDashStyle(pen, DashStyleDot);
    GdipDrawLine(G, pen, poly[0].X, poly[0].Y, poly[1].X, poly[1].Y);
    GdipDrawLine(G, pen, poly[nl - 2].X, poly[nl - 2].Y, poly[nl - 1].X, poly[nl - 1].Y);
    if (jump) GdipDrawLine(G, pen, poly[nl - 3].X, poly[nl - 3].Y, poly[nl - 2].X, poly[nl - 2].Y);
    GdipDeletePen(pen);

    /* live marker */
    float t = g_st.sensorUsed;
    int live = g_st.state == LK_OK, now = g_curveTab ? g_st.pumpPct : g_st.fanPct, man = -1;
    if (g_tab == 2) fanLive(&t, &now, &live, &man);
    if (live && !isnan(t)) {
        float tc = t < rangeLo() ? rangeLo() : t > rangeHi() ? rangeHi() : t;
        float mx = t2x(tc);
        GdipCreatePen1(C_ACCENT(), 1.0f * S, UnitPixel, &pen);   /* 1 px at 100% DPI, solid */
        GdipDrawLine(G, pen, mx * S, PY0 * S, mx * S, PY1 * S);
        GdipDeletePen(pen);
        if (now >= 0) circle(mx, gy((float)now), 5, C_ACCENT());
        if (man >= 0) {                                   /* manual override: amber, labelled */
            float my = gy((float)man);
            circle(mx, my, 5, C_AMBER);
            wchar_t ml[24];
            swprintf(ml, 24, L"Manual %d%%", man);
            float lw = textW(ml, 11, 1) + 12, lx = mx + 9;
            if (lx + lw > PX1 + 16) lx = mx - 9 - lw;
            text(ml, lx, my - 10, lw, 20, 11, 1, C_AMBER, 0);
        }
    }

    zone(H_GRAPH, PX0 - 10, PY0 - 10, PX1 - PX0 + 20, PY1 - PY0 + 20, 0, 0);
    for (int i = 0; i < c->n; i++) {
        float cx = t2x(c->x[i]), cy = gy(c->y[i]);
        int hot = (g_hot == H_POINT && g_hotSeg == i) || g_drag == i;
        circle(cx, cy, hot ? 8 : 6.5f, T.text);
        circle(cx, cy, hot ? 5.5f : 4, GROUP_SOLID());
        zone(H_POINT, cx - 13, cy - 13, 26, 26, 0, i);
    }
    for (int i = 0; i < c->n; i++) {
        int hot = (g_hot == H_POINT && g_hotSeg == i) || g_drag == i;
        if (!hot) continue;
        float cx = t2x(c->x[i]), cy = gy(c->y[i]);
        wchar_t l[24];
        wsprintfW(l, L"%d\x00B0 \x00B7 %d%%", c->x[i], c->y[i]);
        float w = textW(l, 11.5f, 1) + 16;
        float lx = cx - w / 2, ly = cy - 32 < PY0 - 14 ? cy + 13 : cy - 32;
        if (lx < PX0 - 30) lx = PX0 - 30;
        if (lx + w > PX1 + 16) lx = PX1 + 16 - w;
        fillRR(lx, ly, w, 21, 6, T.text);
        text(l, lx, ly, w, 21, 11.5f, 1, T.bg, 1);
    }
}

static void tableBox(int col, int row, float *bx, float *by)
{
    *bx = col ? TB_BX : TB_AX;
    *by = TB_ROW0 + row * TB_RH + (TB_RH - TB_BH) / 2.0f;
}

static void paintTable(const Curve *c)
{
    float x = RCOL, R = x + COLW - 16;
    if (g_tab == 2) {
        text(L"Temp (\x00B0" L"C)", TB_AX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
        text(L"Fan (%)", TB_BX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
    } else {
        text(curProf()->sensor == SENS_CPU ? L"CPU (\x00B0" L"C)" : L"Liquid (\x00B0" L"C)", TB_AX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
        text(g_curveTab ? L"Pump (%)" : L"Fans (%)", TB_BX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
    }
    if (c->n < LK_MAXPTS) {
        float w = 70;
        fillRR(R - w, TB_HEAD - 2, w, 26, 7, g_hot == H_ADDPT ? T.hover : T.track);
        text(L"+ Add", R - w, TB_HEAD - 2, w, 26, 12, 0, T.text, 1);
        zone(H_ADDPT, R - w, TB_HEAD - 2, w, 26, 0, 0);
    }
    for (int i = 0; i < c->n; i++) {
        float bx, by;
        float ry = TB_ROW0 + i * TB_RH;
        if (i == 0) text(L"up to", x + 16, ry, 60, TB_RH, 11.5f, 0, T.sub, 0);
        else if (i == c->n - 1) text(L"from", x + 16, ry, 60, TB_RH, 11.5f, 0, T.sub, 0);
        for (int col = 0; col < 2; col++) {
            tableBox(col, i, &bx, &by);
            fillRR(bx, by, TB_W, TB_BH, 6, T.track);
        }
        text(L"\x2192", TB_AX + TB_W, ry, TB_BX - TB_AX - TB_W, TB_RH, 12, 0, T.faint, 1);
        if (c->n > 2) {
            float cx = R - 12, cy = ry + TB_RH / 2.0f;
            int hot = g_hot == H_DELPT && g_hotSeg == i;
            if (hot) circle(cx, cy, 10, T.track);
            line(cx - 3.5f, cy - 3.5f, cx + 3.5f, cy + 3.5f, 1.4f, hot ? T.text : T.sub);
            line(cx - 3.5f, cy + 3.5f, cx + 3.5f, cy - 3.5f, 1.4f, hot ? T.text : T.sub);
            zone(H_DELPT, cx - 12, cy - 12, 24, 24, 0, i);
        }
    }
}

/* a dropdown box: the value and a chevron, right edge at r; opens a menu on click (the handler) */
static float dropBox(int id, float r, float cy, const wchar_t *label)
{
    float w = textW(label, 12.5f, 1) + 40;
    if (w < 110) w = 110;
    fillRR(r - w, cy - 15, w, 30, 8, g_hot == id ? T.hover : T.track);
    text(label, r - w + 12, cy - 15, w - 34, 30, 12.5f, 1, T.text, 0);
    chevron(r - 15, cy, T.sub);
    zone(id, r - w, cy - 15, w, 30, 0, 0);
    return w;
}
