/* ui_headers.c - the headers of the themes (One line, Grid, Cards), paintAll and the paint buffers.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

static int recOn(void) { return g_rec.on; }
/* One line (1.1.11): no sidebar. The header is the Flux mark and the pages as plain words (the open one underlined),
 * and under it one sentence that says how the PC is: the status first, then the CPU, GPU and liquid, then the fans */
static void paintLineHeader(void)
{
    float x = LCOL + 2, y = HY + 6;
    float wmH = 13, wmW = wmH * wordmarkAspect();
    drawWordmark(x, y + 4, wmW, wmH);
    x += wmW + 34;
    static const wchar_t *names[5] = { L"AIO", L"Volts", L"GPU", L"Fans & Temps", L"Overlay" };
    static const int extra[4] = { 6, 7, 8, 5 };
    static const wchar_t *enames[4] = { L"Tests", L"Logs", L"Chat", L"Settings" };
    tabFix();
    for (int k = 0; k < 9; k++) {
        int i = k < 5 ? k : extra[k - 5];
        if (k < 5 && !tabShown(i)) continue;
        const wchar_t *nm = k < 5 ? names[i] : enames[k - 5];
        int on = k < 5 ? g_tab < 5 && kTabOrder[g_tab] == i : g_tab == i;
        int hot = g_hot == H_TAB && g_hotSeg == i;
        float w = textW(nm, 13, on) + 2;
        text(nm, x, y, w + 4, 22, 13, on, on || hot ? T.text : T.sub, 0);
        if (on) line(x, y + 25, x + w, y + 25, 1.5f, T.text);
        if (i == 7 && (g_hotAlert || g_logUnseen)) text(L"\x25CF", x + w, y - 6, 12, 14, 8, 1, C_AMBER, 0);
        if (i == 6 && recOn()) text(L"\x25CF", x + w, y - 6, 12, 14, 8, 1, C_RED, 0);
        zone(H_TAB, x - 6, y - 4, w + 12, 32, 0, i);
        x += w + 26;
    }

    wchar_t msg[96], lead[110], rest[160];
    int st = statusEval(msg, 96);
    ARGB lc = T.text;
    if (st == ST_OK) lstrcpyW(lead, L"All good.");
    else if (st == ST_WARN) { swprintf(lead, 110, L"%ls.", msg); lc = C_AMBER; }
    else lstrcpyW(lead, L"Checking\x2026");
    const FanView *fv = fanView();
    rest[0] = 0;
    if (fv->ok) {
        static const struct { int src; const wchar_t *nm; } rd[3] = { { FSRC_CPU, L"CPU" }, { FSRC_GEDGE, L"GPU" }, { FSRC_COOL, L"liquid" } };
        int n = 0;
        for (int i = 0; i < 3; i++) {
            if (!fv->srcShow[rd[i].src] || isnan(fv->srcHold[rd[i].src])) continue;
            size_t l = wcslen(rest);
            swprintf(rest + l, 160 - l, L"%ls%ls %.0f\x00B0", n ? L", " : L"", rd[i].nm, fv->srcHold[rd[i].src]);
            n++;
        }
        int mx = -1;
        for (int t = 0; t < FAN_NT; t++) if (fv->canCtl[t] && fv->outPct[t] > mx) mx = fv->outPct[t];
        size_t l = wcslen(rest);
        if (mx >= 0) swprintf(rest + l, 160 - l, mx <= 45 ? L"%ls fans quiet." : L"%ls fans at %d%%.", n ? L";" : L"", mx);
        else if (n) swprintf(rest + l, 160 - l, L".");
    }
    float sx = LCOL + 2, sy = HY + 44, room = WIN_W - RMARG - sx;
    float lw = textW(lead, 20, 0);
    text(lead, sx, sy, lw + 8, 40, 20, 0, lc, 0);
    if (rest[0]) text(rest, sx + lw + 10, sy, room - lw - 10, 40, 20, 0, T.sub, 0);
}

static void kpiTemp(float t, wchar_t *out)
{
    if (isnan(t)) lstrcpyW(out, L"\x2013");
    else swprintf(out, 16, L"%.0f", t);
}

/* Telemetry Grid (1.1.12): top bar with the Flux mark, uppercase tabs, Tests / Logs / Settings and the status,
 * then a strip of six live readings. No sidebar. */
static void paintGridHeader(void)
{
    float y = 18, x = 28;
    float wmH = 16, wmW = wmH * wordmarkAspect();
    drawWordmark(x, y + 6, wmW, wmH);
    x += wmW + 40;
    static const wchar_t *names[5] = { L"AIO", L"VOLTS", L"GPU", L"FANS & TEMPS", L"OVERLAY" };
    static const int extra[4] = { 6, 7, 8, 5 };
    static const wchar_t *enames[4] = { L"Tests", L"Logs", L"Chat", L"Settings" };
    tabFix();
    float gap = WIN_W < 1100 ? 16 : 28;
    for (int k = 0; k < 5; k++) {
        int i = k;
        if (!tabShown(i)) continue;
        const wchar_t *nm = names[i];
        int on = g_tab < 5 && kTabOrder[g_tab] == i;
        int hot = g_hot == H_TAB && g_hotSeg == i;
        float w = textW(nm, 13, 1) + 2;
        text(nm, x, y, w + 4, 28, 13, 1, on || hot ? T.text : T.sub, 0);
        if (on) line(x, y + 30, x + w, y + 30, 2, T.text);
        zone(H_TAB, x - 6, y - 4, w + 12, 40, 0, i);
        x += w + gap;
    }
    float rx = WIN_W - 28;
    wchar_t msg[80];
    int st = statusEval(msg, 80);
    float sw = textW(st == ST_OK ? L"All good" : msg, 13, 0) + 22;
    rx -= sw;
    circle(rx + 4, y + 16, 4, st == ST_WARN ? C_AMBER : C_ACCENT());
    text(st == ST_OK ? L"All good" : st == ST_WARN ? msg : L"Checking\x2026", rx + 14, y, sw - 10, 32, 13, 0, st == ST_WARN ? C_AMBER : T.text, 0);
    if (st == ST_WARN && g_stTab >= 0) zone(H_STATUS, rx, y, sw, 32, 0, g_stTab);
    for (int k = 3; k >= 0; k--) {
        int i = extra[k];
        const wchar_t *nm = enames[k];
        int on = g_tab == i, hot = g_hot == H_TAB && g_hotSeg == i;
        float w = textW(nm, 13, 0) + 4;
        rx -= w + 22;
        text(nm, rx, y, w, 32, 13, on, on || hot ? T.text : T.sub, 0);
        if (i == 7 && (g_hotAlert || g_logUnseen)) text(L"\x25CF", rx + w, y - 4, 12, 14, 8, 1, C_AMBER, 0);
        if (i == 6 && recOn()) text(L"\x25CF", rx + w, y - 4, 12, 14, 8, 1, C_RED, 0);
        zone(H_TAB, rx - 4, y - 2, w + 10, 36, 0, i);
    }
    line(0, 64, WIN_W, 64, 1, T.line);

    const FanView *fv = fanView();
    float kw = WIN_W / 6.0f, ky = 64;
    struct { const wchar_t *lab, *sub; float t; } k[6];
    wchar_t cpuS[48], liqS[48], gpuS[48], mbS[48];
    lstrcpyW(cpuS, L"Tctl/Tdie");
    if (tabShown(0) && g_st.aioName[0]) swprintf(liqS, 48, L"%ls", g_st.aioName); else lstrcpyW(liqS, L"Coolant");
    lstrcpynW(gpuS, fv->gpuName[0] ? fv->gpuName : L"Edge", 48);
    lstrcpynW(mbS, fv->board[0] ? fv->board : L"Board", 48);
    k[0].lab = L"CPU"; k[0].sub = cpuS; k[0].t = fv->ok && fv->srcShow[FSRC_CPU] ? fv->srcHold[FSRC_CPU] : g_st.cpu;
    k[1].lab = L"LIQUID"; k[1].sub = liqS; k[1].t = fv->ok && fv->srcShow[FSRC_COOL] ? fv->srcHold[FSRC_COOL] : g_st.liquid;
    k[2].lab = L"GPU"; k[2].sub = gpuS; k[2].t = fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN;
    k[3].lab = L"HOTSPOT"; k[3].sub = L"over GPU"; k[3].t = fv->ok && fv->srcShow[FSRC_GHOT] ? fv->srcHold[FSRC_GHOT] : NAN;
    k[4].lab = L"GPU MEMORY"; k[4].sub = gpuS; k[4].t = fv->ok && fv->srcShow[FSRC_GMEM] ? fv->srcHold[FSRC_GMEM] : NAN;
    k[5].lab = L"MOTHERBOARD"; k[5].sub = mbS; k[5].t = fv->ok && fv->srcShow[FSRC_MB] ? fv->srcHold[FSRC_MB] : NAN;
    for (int i = 0; i < 6; i++) {
        float kx = i * kw;
        if (i) line(kx, ky, kx, ky + GRID_KPI, 1, T.line);
        text(k[i].lab, kx + 18, ky + 10, kw - 28, 16, 11, 1, T.sub, 0);
        wchar_t tv[16];
        kpiTemp(k[i].t, tv);
        textBig(tv, kx + 18, ky + 26, kw - 40, 40, 32, isnan(k[i].t) ? T.faint : T.text, 0);
        if (!isnan(k[i].t)) text(L"\x00B0", kx + 18 + textW(tv, 20, 0) + 18, ky + 34, 16, 24, 16, 0, T.sub, 0);
        text(k[i].sub, kx + 18, ky + 66, kw - 28, 16, 11, 0, T.faint, 0);
    }
    line(0, ky + GRID_KPI, WIN_W, ky + GRID_KPI, 1, T.line);
    if (isnan(g_st.cpu)) zone(H_CPUINFO, 18, ky + 26, kw - 28, 40, 0, 0);
}

/* Sidebar Cards: three thermal cards under the page title */
static void paintCardsHero(void)
{
    const FanView *fv = fanView();
    float gap = 16, x0 = LCOL, y = HY + HH + 8, h = CARDS_HERO - 16;
    float w = (WIN_W - LCOL - RMARG - 2 * gap) / 3.0f;
    wchar_t tv[16], meta[80], rpm[24];
    float cpu = fv->ok && fv->srcShow[FSRC_CPU] ? fv->srcHold[FSRC_CPU] : g_st.cpu;
    float liq = fv->ok && fv->srcShow[FSRC_COOL] ? fv->srcHold[FSRC_COOL] : g_st.liquid;
    float gpu = fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN;
    float hot = fv->ok && fv->srcShow[FSRC_GHOT] ? fv->srcHold[FSRC_GHOT] : NAN;
    float mem = fv->ok && fv->srcShow[FSRC_GMEM] ? fv->srcHold[FSRC_GMEM] : NAN;

    fillRR(x0, y, w, h, 12, T.group);
    text(L"PROCESSOR", x0 + 16, y + 10, 120, 16, 11, 1, T.sub, 0);
    {
        const TcView *tvw = tcView();
        if (tvw->ok && tvw->cpu.name[0]) text(tvw->cpu.name, x0 + 140, y + 10, w - 156, 16, 11, 0, T.faint, 2);
    }
    kpiTemp(cpu, tv);
    textBig(tv, x0 + 16, y + 28, 90, 40, 32, isnan(cpu) ? T.faint : T.text, 0);
    if (!isnan(cpu)) text(L"\x00B0C", x0 + 78, y + 40, 36, 22, 14, 0, T.sub, 0);
    text(L"Tctl / Tdie", x0 + w - 150, y + 32, 134, 16, 11, 0, T.sub, 2);
    fillRR(x0 + 16, y + h - 16, w - 32, 4, 2, T.track);
    if (!isnan(cpu)) fillRR(x0 + 16, y + h - 16, (w - 32) * (cpu > 100 ? 100 : cpu) / 100.0f, 4, 2, T.text);

    float x1 = x0 + w + gap;
    fillRR(x1, y, w, h, 12, T.group);
    text(L"LIQUID & PUMP", x1 + 16, y + 10, 140, 16, 11, 1, T.sub, 0);
    if (tabShown(0) && g_st.aioName[0]) text(g_st.aioName, x1 + w - 170, y + 10, 154, 16, 11, 0, T.faint, 2);
    kpiTemp(liq, tv);
    textBig(tv, x1 + 16, y + 28, 90, 40, 32, isnan(liq) ? T.faint : T.text, 0);
    if (!isnan(liq)) text(L"\x00B0C", x1 + 78, y + 40, 36, 22, 14, 0, T.sub, 0);
    {
        int pr = pumpRpm();
        if (pr >= 0) { fmtRpm(pr, rpm); swprintf(meta, 80, L"Pump %d%% \x00B7 %ls", g_st.pumpPct, rpm); }
        else lstrcpyW(meta, L"Pump");
        text(meta, x1 + w - 200, y + 32, 184, 16, 11, 0, T.sub, 2);
    }
    fillRR(x1 + 16, y + h - 16, w - 32, 4, 2, T.track);
    if (!isnan(liq)) fillRR(x1 + 16, y + h - 16, (w - 32) * (liq > 100 ? 100 : liq) / 100.0f, 4, 2, C_ACCENT());

    float x2 = x1 + w + gap;
    fillRR(x2, y, w, h, 12, T.group);
    text(L"GRAPHICS", x2 + 16, y + 10, 120, 16, 11, 1, T.sub, 0);
    if (fv->gpuName[0]) text(fv->gpuName, x2 + w - 190, y + 10, 174, 16, 11, 0, T.faint, 2);
    kpiTemp(gpu, tv);
    textBig(tv, x2 + 16, y + 28, 90, 40, 32, isnan(gpu) ? T.faint : T.text, 0);
    if (!isnan(gpu)) text(L"\x00B0C", x2 + 78, y + 40, 36, 22, 14, 0, T.sub, 0);
    {
        wchar_t hs[16], ms[16];
        kpiTemp(hot, hs); kpiTemp(mem, ms);
        swprintf(meta, 80, L"Hotspot %ls\x00B0 \x00B7 VRAM %ls\x00B0", hs, ms);
        text(meta, x2 + w - 210, y + 28, 194, 16, 11, 0, T.sub, 2);
        if (fv->ok && fv->gPct >= 0) swprintf(meta, 80, L"Fans %d%%", fv->gPct); else lstrcpyW(meta, L"Fans");
        text(meta, x2 + w - 210, y + 46, 194, 16, 11, 0, T.sub, 2);
    }
    fillRR(x2 + 16, y + h - 16, w - 32, 4, 2, T.track);
    if (!isnan(gpu)) fillRR(x2 + 16, y + h - 16, (w - 32) * (gpu > 100 ? 100 : gpu) / 100.0f, 4, 2, T.text);
}

static void paintCardsRail(void)
{
    float x = 0, w = SIDE_W, y = 0;
    fillRect(x, y, w, g_winH, ARGBC(0x090B0E));
    line(w, 0, w, g_winH, 1, ARGBC(0x181C22));
    float wmH = 18, wmW = wmH * wordmarkAspect();
    if (wmW > w - 36) { wmW = w - 36; wmH = wmW / wordmarkAspect(); }
    drawWordmark(x + 22, y + 24, wmW, wmH);
    tabFix();
    text(L"MONITOR & CONTROL", x + 22, y + 64, w - 36, 16, 10, 1, T.faint, 0);
    static const wchar_t *names[5] = { L"AIO", L"Volts", L"GPU", L"Fans & Temps", L"Overlay" };
    const FanView *fv = fanView();
    float iy = y + 86;
    int shown = 0;
    for (int i = 0; i < 5; i++) {
        if (!tabShown(i)) continue;
        int on = g_tab < 5 && kTabOrder[g_tab] == i, hot = g_hot == H_TAB && g_hotSeg == i;
        float ry = iy + shown++ * 40;
        if (on) fillRR(x + 12, ry, w - 24, 34, 8, T.hover);
        else if (hot) fillRR(x + 12, ry, w - 24, 34, 8, T.tile);
        text(names[i], x + 24, ry, w - 80, 34, 13, on, on || hot ? T.text : T.sub, 0);
        wchar_t b[16];
        b[0] = 0;
        if (i == 0) { int pr = pumpRpm(); if (pr >= 0) wsprintfW(b, L"%d", pr); }
        else if (i == 1) { const TcView *tv = tcView(); lstrcpyW(b, tv->ok ? (tv->bad ? L"!" : L"OK") : L"\x2026"); }
        else if (i == 2) kpiTemp(fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN, b);
        else if (i == 3) kpiTemp(fv->ok && fv->srcShow[FSRC_COOL] ? fv->srcHold[FSRC_COOL] : g_st.liquid, b);
        else if (i == 4) lstrcpyW(b, g_osd.on ? L"On" : L"Off");
        if (b[0]) text(b, x + w - 62, ry, 40, 34, 11, 0, on ? C_ACCENT() : T.faint, 2);
        zone(H_TAB, x + 12, ry, w - 24, 34, 0, i);
    }
    float sy = iy + shown * 40 + 16;
    text(L"SYSTEM", x + 22, sy, w - 36, 16, 10, 1, T.faint, 0);
    static const int extra[4] = { 6, 7, 8, 5 };
    static const wchar_t *enames[4] = { L"Tests", L"Logs", L"Chat", L"Settings" };
    for (int k = 0; k < 4; k++) {
        int i = extra[k];
        float ry = sy + 22 + k * 40;
        int on = g_tab == i, hot = g_hot == H_TAB && g_hotSeg == i;
        if (on) fillRR(x + 12, ry, w - 24, 34, 8, T.hover);
        else if (hot) fillRR(x + 12, ry, w - 24, 34, 8, T.tile);
        text(enames[k], x + 24, ry, w - 48, 34, 13, on, on || hot ? T.text : T.sub, 0);
        if (i == 7 && (g_hotAlert || g_logUnseen)) text(L"\x25CF", x + w - 40, ry, 16, 34, 11, 1, C_AMBER, 1);
        if (i == 6 && recOn()) text(L"\x25CF", x + w - 40, ry, 16, 34, 11, 1, C_RED, 1);
        zone(H_TAB, x + 12, ry, w - 24, 34, 0, i);
    }
    float fy = g_winH - 86;
    fillRR(x + 14, fy, w - 28, 36, 8, T.tile);
    wchar_t msg[80];
    int st = statusEval(msg, 80);
    circle(x + 28, fy + 18, 3.5f, st == ST_WARN ? C_AMBER : C_ACCENT());
    text(st == ST_OK ? L"All good" : st == ST_WARN ? msg : L"Checking\x2026", x + 38, fy, w - 58, 36, 12, 0, st == ST_WARN ? C_AMBER : T.text, 0);
    wchar_t ver[40];
    swprintf(ver, 40, L"Flux %ls", VSHOW(PANEL_VERSION));
    text(ver, x + 18, fy + 42, w - 36, 16, 11, 0, T.faint, 0);
}

static void paintAll(void)
{
    if (T.grid) paintGridHeader();
    else if (T.oneline) paintLineHeader();
    else { paintSidebar(); paintHeader(); }
    if (T.cards) paintCardsHero();
    if (g_tab == 0) {
        paintLighting();
        if (devShown()) paintDevices();
        paintPump();
    } else if (g_tab == 8) {
        paintChat();                                     /* 1.1.24 */
    } else if (g_tab == 1) {
        paintTune();
    } else if (g_tab == 3) {
        paintGpuTune();
    } else if (g_tab == 5) {
        paintSettings();
    } else if (g_tab == 6) {
        paintTests();
    } else if (g_tab == 7) {
        paintLogs();
    } else if (g_tab == 4) {
        paintOverlay();
    } else {
        paintFans();
    }
    paintFooter();
}

/* cached scene + pulsing dot overlay */
static HDC g_cacheDC, g_frameDC;
static HBITMAP g_cacheBmp, g_frameBmp;
static int g_cacheW, g_cacheH, g_cacheOk;

static void ensureBuffers(HDC ref, int w, int h)
{
    if (g_cacheDC && w <= g_cacheW && h <= g_cacheH && w * 2 > g_cacheW && h * 2 > g_cacheH) return;   /* 2.9.142: kept while it fits */
    if (g_cacheDC) { DeleteDC(g_cacheDC); DeleteObject(g_cacheBmp); DeleteDC(g_frameDC); DeleteObject(g_frameBmp); }
    w = (w + 255) & ~127; h = (h + 255) & ~127;
    g_cacheDC = CreateCompatibleDC(ref); g_cacheBmp = CreateCompatibleBitmap(ref, w, h); SelectObject(g_cacheDC, g_cacheBmp);
    g_frameDC = CreateCompatibleDC(ref); g_frameBmp = CreateCompatibleBitmap(ref, w, h); SelectObject(g_frameDC, g_frameBmp);
    g_cacheW = w; g_cacheH = h; g_cacheOk = 0;
}
