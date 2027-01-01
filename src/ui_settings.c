/* ui_settings.c - the Settings page: start-up, theme, updates, versions.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ Settings: start-up, theme, updates, versions */
static void paintSettings(void)
{
    float x = LCOL, R = x + COLW - 16, y;
    sectionTitleSub(L"General", L"Flux itself", x, SEC_Y);
    group(x, G_Y, 7 * ROW);
    y = G_Y;
    rowLabel(x, y, ROW, L"Start with Windows", L"runs in the tray after sign-in", 260);
    toggle(H_AUTOSTART, R, y + ROW / 2.0f, g_autostart == 1);
    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Fan control", L"off: the BIOS and the driver run the fans", 280);   /* moved here from Fans & Temps (2.9.83) */
    toggle(H_FMASTER, R, y + ROW / 2.0f, g_fcfg.master);
    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Theme", L"Grid and Cards are new in 1.1.12", 280);
    y += ROW;
    {
        static const wchar_t *th[7] = { L"Line", L"List", L"Ink", L"Early", L"Light", L"Grid", L"Cards" };
        int sel = T.cards ? 6 : T.grid ? 5 : T.oneline ? 0 : T.list ? 1 : T.ink ? 2 : T.dark ? 3 : 4;
        float sw = (COLW - 32) / 4.0f, x0 = x + 16, y0 = y + 6;
        for (int i = 0; i < 7; i++) {
            int row = i < 4 ? 0 : 1, col = i < 4 ? i : i - 4;
            float sx = x0 + col * sw, sy = y0 + row * 34;
            int on = i == sel, hot = g_hot == H_THEMESEG && g_hotSeg == i;
            if (on) fillRR(sx + 2, sy, sw - 6, 26, 5, T.sel);
            else if (hot) fillRR(sx + 2, sy, sw - 6, 26, 5, T.hover);
            text(th[i], sx, sy, sw - 4, 26, 12, on, on ? T.selText : T.sub, 1);
            zone(H_THEMESEG, sx, sy, sw - 2, 26, 0, i);
        }
    }
    y += 2 * ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Size", L"also Ctrl + mouse wheel", 200);   /* 2.9.150 */
    {
        static const wchar_t *zs[5] = { L"80%", L"90%", L"100%", L"110%", L"125%" };
        static const int zv[5] = { 80, 90, 100, 110, 125 };
        int zi = -1, zc = (int)(g_zoom * 100 + 0.5f);
        for (int i = 0; i < 5; i++) if (zv[i] == zc) zi = i;
        seg(H_SIZESEG, R, y + ROW / 2.0f, 50, zs, 5, zi, 0x1F);
    }

    /* updates */
    x = RCOL; R = x + COLW - 16;
    sectionTitleSub(L"Updates", L"from GitHub", x, SEC_Y);
    group(x, G_Y, 3 * ROW);
    y = G_Y;
    wchar_t uv[24], uw[96], st[140], vb[40];
    int us = updState(uv, 24, uw, 96), locked = updLocked();
    swprintf(vb, 40, L"v%ls", VSHOW(PANEL_VERSION));
    switch (us) {
    case UPD_AVAILABLE: swprintf(st, 140, L"%ls is out", VSHOW(uv)); break;
    case UPD_CHECKING: lstrcpyW(st, L"checking\x2026"); break;
    case UPD_BUSY: swprintf(st, 140, L"downloading %ls\x2026", VSHOW(uv)); break;
    case UPD_READY: swprintf(st, 140, L"restarting with %ls\x2026", VSHOW(uv)); break;
    case UPD_LATEST: lstrcpyW(st, L"up to date \x2713"); break;
    case UPD_CHECKFAIL: swprintf(st, 140, L"couldn't check (%ls)", uw); break;
    case UPD_FAILED: swprintf(st, 140, L"update failed: %ls", uw); break;
    default: lstrcpyW(st, locked ? L"locked: no checks" : L"checks every 6 hours"); break;
    }
    rowLabel(x, y, ROW, L"Version", st, 260);
    text(vb, R - 120, y, 120, ROW, 13.5f, 1, T.text, 2);
    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Lock this version", L"no update checks while on", 260);
    toggle(H_UPDLOCK, R, y + ROW / 2.0f, locked);
    y += ROW; sep(x, y);
    if (us == UPD_AVAILABLE) {
        wchar_t b[48];
        swprintf(b, 48, L"Update to %ls", VSHOW(uv));
        rowLabel(x, y, ROW, L"Update", L"installs and restarts Flux", 220);
        button(H_UPDATE, R - 150, y + ROW / 2.0f - 16, 150, 32, b);
    } else {
        rowLabel(x, y, ROW, L"Check now", NULL, 160);
        if (!locked && us != UPD_CHECKING && us != UPD_BUSY && us != UPD_READY) button(H_UPDCHECK, R - 150, y + ROW / 2.0f - 16, 150, 32, L"Check for updates");
    }

    /* the last releases */
    float vy = G_Y + 3 * ROW + 22;
    sectionTitleSub(L"Versions", L"go back or forward to any of these", x, vy);
    UpdItem it[UPD_LISTMAX];
    int n = updList(it, UPD_LISTMAX);
    if (n > 5) n = 5;
    group(x, vy + 28, (n > 0 ? n : 1) * ROW);
    y = vy + 28;
    if (n <= 0) { rowLabel(x, y, ROW, n < 0 ? L"Couldn't load the list" : L"Loading\x2026", NULL, 260); return; }
    for (int i = 0; i < n; i++) {
        if (i) sep(x, y);
        int cur = !lstrcmpW(it[i].ver, PANEL_VERSION);
        wchar_t vv[32];
        swprintf(vv, 32, L"v%ls", VSHOW(it[i].ver));
        rowLabel(x, y, ROW, vv, cur ? L"installed" : i == 0 ? L"the newest" : NULL, 200);
        if (!cur && us != UPD_BUSY && us != UPD_READY) button(H_VERINST, R - 96, y + ROW / 2.0f - 15, 96, 30, L"Install");
        if (!cur) zone(H_VERINST, R - 96, y + ROW / 2.0f - 15, 96, 30, 0, i);
        y += ROW;
    }
}
