/* ui_osd.c - the Game Overlay tab (RTSS).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ Game Overlay tab (osd.c) */
static OsdCfg g_osd;
static const wchar_t *const kOsdName[OI_N] = { L"GPU temperature", L"GPU hotspot", L"GPU usage", L"GPU core clock", L"GPU board power",
                                               L"GPU voltage", L"VRAM clock", L"CPU temperature", L"Framerate (FPS)", L"Frametime",
                                               L"Frametime graph" };

static void loadOsd(void)
{
    g_osd.on = regGet(L"OsdOn", 0) != 0;
    g_osd.mask = regGet(L"OsdMask", OI_ALL) & OI_ALL;
}
static void saveOsd(void) { regSet(L"OsdOn", (DWORD)g_osd.on); regSet(L"OsdMask", g_osd.mask); osdSetCfg(&g_osd); }

/* the live value next to each item, as the overlay shows it */
static void osdValue(int k, wchar_t *b, int n)
{
    const OsdView *v = osdView();
    lstrcpynW(b, L"\x2013", n);
    switch (k) {
    case OI_GTEMP: if (v->gHas & GO_TEMP) swprintf(b, n, L"%.0f \x00B0" L"C", v->gTemp); break;
    case OI_GHOT: if (v->gHas & GO_HOT) swprintf(b, n, L"%.0f \x00B0" L"C", v->gHot); break;
    case OI_GUSE: if (v->gHas & GO_USE) swprintf(b, n, L"%.0f %%", v->gUse); break;
    case OI_GCLK: if (v->gHas & GO_CLK) swprintf(b, n, L"%d MHz", v->gClk); break;
    case OI_GPWR: if (v->gHas & GO_PWR) swprintf(b, n, L"%.1f W", v->gPwr); break;
    case OI_GVOLT: if (v->gHas & GO_VOLT) swprintf(b, n, L"%.3f V", v->gMv / 1000.0); break;
    case OI_VRAM: if (v->gHas & GO_VRAM) swprintf(b, n, L"%d MHz", v->gVram); break;
    case OI_CPU: if (!isnan(v->cpu)) swprintf(b, n, L"%.0f \x00B0" L"C", v->cpu); break;
    case OI_FT: if (v->ftMs > 0) swprintf(b, n, L"%.1f ms", v->ftMs); else lstrcpynW(b, L"in a game", n); break;
    case OI_GRAPH: if (v->ftMs > 0 && v->graphMax > 0) swprintf(b, n, L"0\x2013%.0f ms", v->graphMax); else lstrcpynW(b, L"in a game", n); break;
    default: lstrcpynW(b, L"from RTSS", n); break;
    }
}

static void osdRows(float x, int k0, int k1, float y)
{
    float R = x + COLW - 22;
    group(x, y, (k1 - k0) * 44.0f);
    for (int k = k0; k < k1; k++) {
        float ry = y + (k - k0) * 44.0f;
        if (k > k0) sep(x, ry);
        text(kOsdName[k], x + 22, ry, 200, 44, 13, 0, T.text, 0);
        wchar_t b[32];
        osdValue(k, b, 32);
        float tg = T.ink ? 64 + 14 : 60;                  /* room for the switch (Ink's OFF | ON box is wider) */
        text(b, R - tg - 130, ry, 130, 44, 12, 0, T.sub, 2);
        ftoggle(H_OSDITEM, k, R, ry + 22, (g_osd.mask >> k) & 1);
    }
}

static void cfWhat(int w, wchar_t *b, int n)
{
    b[0] = 0;
    static const wchar_t *const nm[4] = { L"GPU tuning", L"overlay", L"fans", L"AIO / RGB" };
    for (int i = 0; i < 4; i++)
        if (w & (1 << i)) { if (b[0]) wcsncat(b, L" \x00B7 ", (size_t)(n - lstrlenW(b) - 1)); wcsncat(b, nm[i], (size_t)(n - lstrlenW(b) - 1)); }
}

/* the list of other software doing Panel's jobs; mask: which CF_* to list. Returns the bottom y. */
static float conflictList(float x, float y, int mask, int max)
{
    const OsdView *v = osdView();
    int idx[OSD_MAXCF], n = 0;
    for (int i = 0; i < v->ncf && n < max; i++) if (v->cf[i].what & mask) idx[n++] = i;
    float rh = 38;
    if (!n) {
        group(x, y, rh);
        tcCheck(x + 22, y + 15, 1.8f, C_ACCENT());
        text(v->ok ? L"Nothing else running that does the same jobs" : L"Checking\x2026", x + 40, y, COLW - 62, rh, 12.5f, 0, T.sub, 0);
        return y + rh;
    }
    group(x, y, n * rh);
    for (int j = 0; j < n; j++) {
        const OsdConflict *c = &v->cf[idx[j]];
        float ry = y + j * rh;
        if (j) sep(x, ry);
        circle(x + 25, ry + rh / 2, 3.5f, C_AMBER);
        text(c->name, x + 38, ry, 165, rh, 12.5f, 1, T.text, 0);
        wchar_t w[80];
        if (c->sure) lstrcpyW(w, L"showing its own overlay now");
        else cfWhat(c->what & mask, w, 80);
        text(w, x + 200, ry, COLW - 222, rh, 11.5f, 0, c->sure ? C_AMBER : T.sub, 2);
    }
    return y + n * rh;
}

static void paintOverlay(void)
{
    const OsdView *v = osdView();
    float x = LCOL, R = x + COLW - 22;
    sectionTitle(L"Game Overlay", x, SEC_Y);
    group(x, G_Y, 3 * ROW);
    rowLabel(x + 6, G_Y, ROW, L"Show in games", L"Through RivaTuner Statistics Server", 260);
    toggle(H_OSDON, R, G_Y + ROW / 2.0f, g_osd.on);
    sep(x, G_Y + ROW);
    ARGB sc = T.faint;
    wchar_t st[96];
    if (!v->ok) lstrcpyW(st, L"Reading\x2026");
    else switch (v->rtss) {
    case RT_OK: sc = C_ACCENT(); swprintf(st, 96, L"Showing \x00B7 RTSS %u.%u, slot %d", v->ver >> 16, v->ver & 0xFFFF, v->slot); break;
    case RT_NONE: sc = C_AMBER; lstrcpyW(st, v->rtssProc ? L"RTSS is starting\x2026" : L"RTSS is not running"); break;
    case RT_OLD: sc = C_AMBER; lstrcpyW(st, L"RTSS is too old: update it"); break;
    case RT_FULL: sc = C_AMBER; lstrcpyW(st, L"RTSS has no free overlay slot"); break;
    default: lstrcpyW(st, v->rtssProc ? L"Off \x00B7 RTSS is running" : L"Off \x00B7 RTSS is not running"); break;
    }
    text(L"Status", x + 22, G_Y + ROW, 80, ROW, 13.5f, 0, T.text, 0);
    text(st, x + 102, G_Y + ROW, COLW - 124, ROW, 12, 1, sc, 2);
    sep(x, G_Y + 2 * ROW);
    rowLabel(x + 6, G_Y + 2 * ROW, ROW, L"RivaTuner", v->rtssProc ? L"Running" : L"Not running", 200);
    button(H_RTSSSTART, R - 120, G_Y + 2 * ROW + 10, 120, 28, v->rtssProc ? L"Open RTSS" : L"Launch RTSS");
    float y = G_Y + 3 * ROW + 12;
    if (v->ok && !v->rtssProc) {
        /* the overlay needs RTSS: say so plainly, with a way to start it */
        fillRR(x, y, COLW, 56, 12, alpha(C_AMBER, 0x2A));
        text(L"RTSS is not running", x + 22, y + 8, 240, 20, 13, 1, C_AMBER, 0);
        text(L"The overlay can't show in games without it: press Launch RTSS", x + 22, y + 28, COLW - 44, 18, 11.5f, 0, T.text, 0);
        y += 56 + 12;
    }
    osdRows(x, OI_GTEMP, OI_VRAM, y);

    x = RCOL;
    sectionTitle(L"Memory, CPU and frames", x, SEC_Y);
    osdRows(x, OI_VRAM, OI_N, G_Y);
    y = G_Y + (OI_N - OI_VRAM) * 44.0f + 16;
    sectionTitle(L"Other software", x, y);
    y = conflictList(x, y + 28, CF_GPU | CF_OSD | CF_FANS | CF_AIO, 4) + 10;
    textWrap(L"Flux only sends text to RTSS: nothing is added to the game, so anti-cheat sees the same RTSS as before. "
             L"Keep RTSS installed and starting with Windows after removing Afterburner.",
             x + 22, y, COLW - 44, 60, 11, T.faint);
}
