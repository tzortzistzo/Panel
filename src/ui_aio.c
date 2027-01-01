/* ui_aio.c - the AIO tab: lighting (effects, colours, brightness) and the iCUE LINK devices.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

static void paintLighting(void)
{
    float x = LCOL, R = x + COLW - 16;
    Light *L = curLight();
    sectionTitle(L"Lighting", x, SEC_Y);
    if (!g_set.sync && g_ntgt == 1) {
        /* one device with lights (the pump): nothing to choose between */
    } else if (!g_set.sync && g_ntgt > 0) {
        const wchar_t *tg[8];
        for (int i = 0; i < g_ntgt; i++) tg[i] = g_tgtName[i];
        float sw = g_ntgt <= 3 ? 78 : 290.0f / g_ntgt;
        seg(H_TARGET, R, SEC_Y + 11, sw, tg, g_ntgt, g_tgtSel, 0xFF);
    } else {
        text(g_set.sync ? L"All devices" : L"Connect the hub to set each device", R - 260, SEC_Y, 260, 22, 12.5f, 0, T.sub, 2);
    }

    if (!g_set.sync && g_ntgt == 0) {
        /* the hub has not listed its devices yet: each device has its own lighting, so showing the shared settings
         * meanwhile would flash colours that are not yours. A short placeholder until the list arrives. */
        group(x, G_Y, lightH());
        float cy = G_Y + lightH() / 2.0f;
        float t = (GetTickCount() % 1200) / 1200.0f;
        for (int i = 0; i < 3; i++) {
            float ph = t * 3 - i; ph -= floorf(ph / 3) * 3;
            circle(x + COLW / 2.0f - 14 + i * 14, cy - 14, 3.2f, alpha(T.sub, ph < 1 ? 0xFF : 0x55));
        }
        const wchar_t *msg = g_st.state == LK_ICUE ? L"Paused while iCUE is running" : g_st.state == LK_NOTFOUND ? L"No iCUE LINK hub found" :
                             g_st.state == LK_ERROR ? L"The hub didn't answer \x00B7 retrying" : L"Connecting to the hub\x2026";
        text(msg, x, cy, COLW, 24, 13, 0, T.sub, 1);
        return;
    }
    group(x, G_Y, lightH());
    float y = G_Y;
    rowLabel(x, y, ROW, L"RGB", L->fx != FX_OFF ? L"on" : L"off", 160);
    toggle(H_RGBON, R, y + ROW / 2.0f, L->fx != FX_OFF);
    if (L->fx == FX_OFF) return;                         /* off: the effect, colours and speed stay hidden */
    y += ROW; sep(x, y);
    text(L"Effect", x + 16, y + 9, 60, 30, 13.5f, 0, T.text, 0);
    {
        int pos = 0;
        const wchar_t *lab[FX_COUNT];
        for (int i = 0; i < FX_COUNT; i++) { lab[i] = FXNAME[FXORDER[i]]; if (FXORDER[i] == L->fx) pos = i; }
        static const int ids[4] = { H_FX, H_FX2, H_FX3, H_FX4 };
        for (int r = 0; r < 4; r++)
            seg(ids[r], R, y + 24 + r * 36, 82, lab + r * 4, 4, pos / 4 == r ? pos % 4 : -1, 15);
    }

    y += FXROW; sep(x, y);
    int uses = lkFxUsesColor(L->fx);
    int pal = L->palette ? L->palette : lkFxDefaultPalette(L->fx);
    if (uses == 3) {                                       /* palette chips */
        rowLabel(x, y, ROW, L"Colors", NULL, 80);
        for (int i = 1; i < PAL_COUNT; i++) {
            float w = 30, h = 18, px = R - (PAL_COUNT - i) * 37 + 7, py = y + ROW / 2.0f - h / 2;
            unsigned st[8];
            int n = lkPalStops(i, L, st);
            if (n == 0) { static const unsigned sp[7] = { 0xFF3B30, 0xFF9F0A, 0xFFD60A, 0x30D158, 0x00C7FF, 0x5E5CE6, 0xFF2DAA }; memcpy(st, sp, sizeof sp); n = 7; }
            if (i == pal) strokeRR(px - 4, py - 4, w + 8, h + 8, (h + 8) / 2, 1.8f, T.text);
            else if (g_hot == H_PALETTE && g_hotSeg == i) strokeRR(px - 4, py - 4, w + 8, h + 8, (h + 8) / 2, 1.2f, T.faint);
            gradientPill(px, py, w, h, st, n, 0xFF);
            zone(H_PALETTE, px - 4, py - 8, w + 8, h + 16, 0, i);
        }
    }
    if (uses == 3 && pal == PAL_CUSTOM) { y += ROW; sep(x, y); }
    if (uses == 1 || uses == 2 || (uses == 3 && pal == PAL_CUSTOM)) {
        int two = uses != 1, bgSlot = lkFxBackground(L->fx);
        if (!two) g_slot = 0;
        unsigned cur = g_slot ? L->color2 : L->color;
        if (two) {
            for (int s2 = 0; s2 < 2; s2++) {
                float cx = x + 30 + s2 * 34, cy = y + ROW / 2.0f - 5;
                unsigned cc = s2 ? L->color2 : L->color;
                if (s2 == g_slot) ring(cx, cy, 13, 1.8f, T.text);
                else if (g_hot == H_SLOT && g_hotSeg == s2) ring(cx, cy, 13, 1.2f, T.faint);
                circle(cx, cy, 9.5f, ARGBC(cc));
                if ((!T.dark && cc == 0xFFFFFF) || (T.dark && cc == 0)) ring(cx, cy, 9.5f, 1, T.line);
                text(s2 ? (bgSlot ? L"Back" : L"2") : (bgSlot ? L"Color" : L"1"), cx - 20, y + ROW - 17, 40, 13, 9.5f, s2 == g_slot, s2 == g_slot ? T.text : T.sub, 1);
                zone(H_SLOT, cx - 16, y + 2, 32, ROW - 4, 0, s2);
            }
        } else {
            rowLabel(x, y, ROW, L"Color", NULL, 70);
        }
        int bgPick = two && g_slot == 1 && bgSlot;            /* background: offer black first */
        int matched = -1;
        for (int i = 0; i < 8; i++) if ((bgPick && i == 0 ? 0x000000u : SWATCH[i]) == cur) matched = i;
        for (int i = 0; i < 9; i++) {
            float cx = R - 11 - (8 - i) * 29.5f, cy = y + ROW / 2.0f;
            unsigned sw = bgPick && i == 0 ? 0x000000u : (i < 8 ? SWATCH[i] : 0);
            int sel = i == matched || (i == 8 && matched < 0);
            if (sel) ring(cx, cy, 13.5f, 1.8f, T.text);
            else if (g_hot == H_SWATCH && g_hotSeg == i) ring(cx, cy, 13.5f, 1.2f, T.faint);
            if (i < 8) {
                circle(cx, cy, 10, ARGBC(sw));
                if ((sw == 0xFFFFFF && !T.dark) || (sw == 0 && T.dark)) ring(cx, cy, 10, 1, T.line);
            } else if (matched < 0) {
                circle(cx, cy, 6.5f, ARGBC(cur));
                hueRing(cx, cy, 9, 2.6f, 0xFF);
            } else {
                hueRing(cx, cy, 9, 2.6f, 0xFF);
                line(cx - 3.5f, cy, cx + 3.5f, cy, 1.5f, T.text);
                line(cx, cy - 3.5f, cx, cy + 3.5f, 1.5f, T.text);
            }
            zone(H_SWATCH, cx - 14, cy - 16, 29, 32, 0, i);
        }
    } else if (uses == 0) {
        rowLabel(x, y, ROW, L"Color", NULL, 70);
        text(L"Lights off", R - 200, y, 200, ROW, 12.5f, 0, T.faint, 2);
    }

    y += ROW; sep(x, y);
    int brOn = L->fx != FX_OFF;
    if (brOn) rowLabel(x, y, ROW, L"Brightness", NULL, 90);
    else text(L"Brightness", x + 16, y, 90, ROW, 13.5f, 0, T.faint, 0);
    float sx0 = x + 16 + 100, sx1 = R - 64, cy = y + ROW / 2.0f;
    float kx = sx0 + (sx1 - sx0) * L->bright / 100.0f;
    fillRR(sx0, cy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
    if (brOn) fillRR(sx0, cy - 2.5f, kx - sx0, 5, 2.5f, T.text);
    circle(kx, cy + 0.6f, 9.5f, 0x26000000);
    circle(kx, cy, 9, brOn ? KNOB_C() : T.track);    /* lights off: greyed, like Speed */
    if (!T.dark) ring(kx, cy, 9, 1, T.line);
    wchar_t v[16];
    wsprintfW(v, L"%d%%", L->bright);
    text(brOn ? v : L"\x2013", R - 56, y, 56, ROW, 13, 1, brOn ? T.text : T.faint, 2);
    if (brOn) zone(H_BRIGHT, sx0 - 12, y, sx1 - sx0 + 24, ROW, 0, 0);

    y += ROW; sep(x, y);
    int spOn = lkFxAnimated(L->fx);
    rowLabel(x, y, ROW, L"Speed", NULL, 70);
    cy = y + ROW / 2.0f;
    kx = sx0 + (sx1 - sx0) * L->speed / 100.0f;
    fillRR(sx0, cy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
    if (spOn) fillRR(sx0, cy - 2.5f, kx - sx0, 5, 2.5f, T.text);
    line(sx0 + (sx1 - sx0) / 2, cy - 7, sx0 + (sx1 - sx0) / 2, cy - 5, 1.2f, T.faint);   /* "normal" tick */
    circle(kx, cy + 0.6f, 9.5f, 0x26000000);
    circle(kx, cy, 9, spOn ? KNOB_C() : T.track);
    if (!T.dark) ring(kx, cy, 9, 1, T.line);
    {
        int sp = L->speed;
        const wchar_t *sl = sp < 20 ? L"Slow" : sp < 40 ? L"Calm" : sp < 61 ? L"Normal" : sp < 81 ? L"Quick" : L"Fast";
        text(spOn ? sl : L"\x2013", R - 56, y, 56, ROW, 13, 1, spOn ? T.text : T.faint, 2);
    }
    if (spOn) zone(H_SPEED, sx0 - 12, y, sx1 - sx0 + 24, ROW, 0, 0);

    if (hubFanCount() > 0) {                             /* how the hub's own fans share the lighting: only with fans on it */
        y += ROW; sep(x, y);
        static const wchar_t *gm[3] = { L"Separate", L"Link fans", L"All same" };
        rowLabel(x, y, ROW, L"Mode", NULL, 80);
        seg(H_GROUP, R, y + ROW / 2.0f, 92, gm, 3, g_set.sync ? 2 : g_set.linkFans ? 1 : 0, 7);
    }
}

static int colorRows(void)
{
    const Light *L = curLight();
    int pal = L->palette ? L->palette : lkFxDefaultPalette(L->fx);
    return lkFxUsesColor(L->fx) == 3 && pal == PAL_CUSTOM ? 2 : 1;
}

static void paintDevices(void)
{
    float x = LCOL, R = x + COLW - 16;
    float ty = devTop();
    sectionTitleSub(L"Devices", L"on the iCUE hub", x, ty);
    float y = ty + 28;
    group(x, y, devRows() * DROW);
    if (g_st.state != LK_OK || g_st.ndev == 0) {
        const wchar_t *a = L"Connecting\x2026", *b = L"";
        if (g_st.state == LK_ICUE) { a = L"iCUE is running"; b = L"Quit it so the two don't fight"; }
        else if (g_st.state == LK_NOTFOUND) { a = L"No iCUE LINK hub found"; b = L"Check the hub's USB cable"; }
        else if (g_st.state == LK_ERROR) { a = L"The hub didn't answer"; b = L"Retrying every 2 seconds"; }
        else if (g_st.state == LK_OK) { a = L"Nothing connected to the hub"; }
        rowLabel(x, y, DROW, a, b, 240);
        if (g_st.state == LK_ICUE) button(H_QUITICUE, R - 96, y + 8, 96, 30, L"Quit iCUE");
        if (g_st.state == LK_NOTFOUND && g_noAio) button(H_AIOGONE, R - 130, y + 8, 130, 30, L"I don't have it");
        return;
    }
    for (int i = 0; i < g_st.ndev; i++) {
        const LkDev *d = &g_st.dev[i];
        wchar_t sub[64], v[32], p[16];
        if (i) sep(x, y);
        if (d->isPump) wsprintfW(sub, L"Pump \x00B7 %d LEDs", d->leds);
        else if (d->hasSpeed) wsprintfW(sub, d->leds ? L"Fan \x00B7 %d LEDs" : L"Fan", d->leds);
        else wsprintfW(sub, L"%d LEDs", d->leds);
        rowLabel(x, y, DROW, d->name, sub, 200);
        if (d->hasSpeed) {
            fmtRpm(d->rpm, v);
            wsprintfW(p, L"%d%%", d->pct);
            text(v, R - 140, y + DROW / 2.0f - 19, 140, 20, 13.5f, 1, T.text, 2);
            text(p, R - 140, y + DROW / 2.0f + 1, 140, 18, 11.5f, 0, T.sub, 2);
        }
        y += DROW;
    }
}
