/* ui_volts.c - the Volts tab (Tune Check, read-only: Curve Optimizer, memory speed, the Radeon's tuning against the saved setup).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ Tune Checker tab (Tune Check, read-only) */
static void tcCheck(float x, float y, float pw, ARGB c)
{
    line(x, y + 3.5f, x + 3, y + 6.5f, pw, c);
    line(x + 3, y + 6.5f, x + 9, y, pw, c);
}

static void tcIcon(float cx, float cy, int st)
{
    switch (st) {
    case TS_OK: circle(cx, cy, 9, TOGGLE_ON()); tcCheck(cx - 4.5f, cy - 3.3f, 1.8f, KNOB_C()); break;
    case TS_BAD:
        circle(cx, cy, 9, C_RED);
        line(cx - 3.3f, cy - 3.3f, cx + 3.3f, cy + 3.3f, 1.8f, KNOB_C());
        line(cx - 3.3f, cy + 3.3f, cx + 3.3f, cy - 3.3f, 1.8f, KNOB_C());
        break;
    case TS_INFO: case TS_WAIT: ring(cx, cy, 8, 1.6f, T.faint); break;
    default: line(cx - 4, cy, cx + 4, cy, 1.8f, T.faint); break;
    }
}

static void tcRow(float x, float y, const TcRow *r)
{
    float R = x + COLW - 16;
    if (r->sub[0]) {
        text(r->label, x + 16, y + ROW / 2.0f - 19, 250, 20, 13.5f, 0, T.text, 0);
        text(r->sub, x + 16, y + ROW / 2.0f + 1, 270, 18, 11.5f, 0, r->st == TS_BAD ? C_RED : T.sub, 0);
    } else {
        text(r->label, x + 16, y, 250, ROW, 13.5f, 0, T.text, 0);
    }
    if (r->st == TS_STOCK) {
        if (r->val[0]) text(r->val, R - 52 - 120, y, 120, ROW, 14, 1, T.text, 2);
        text(L"STOCK", R - 48, y, 48, ROW, 11.5f, 0, T.sub, 2);
    } else {
        if (r->val[0]) text(r->val, R - 30 - 130, y, 130, ROW, 14, 1, r->st == TS_BAD ? C_RED : T.text, 2);
        tcIcon(R - 9, y + ROW / 2.0f, r->st);
    }
}

static void paintTune(void)
{
    const TcView *v = tcView();
    float x = LCOL, R = x + COLW - 16;
    int crow = v->cpu.state == CPU_OK && v->cpu.ncores > 0 ? (v->cpu.ncores + 7) / 8 : 0;
    const float CH = 46;

    /* processor */
    sectionTitle(L"Processor", x, SEC_Y);
    text(L"Curve Optimizer \x00B7 memory", R - 240, SEC_Y, 240, 22, 11.5f, 0, T.faint, 2);
    float gh = ROW + crow * (CH + 8) + (crow ? 6 : 0) + ROW, y = G_Y;
    group(x, G_Y, gh);
    tcRow(x, y, &v->co);
    if (v->co.st == TS_NA) zone(H_TCINFO, x, y, COLW, ROW, 0, 0);
    y += ROW;
    if (crow) {
        float cw = (COLW - 32 - 7 * 6) / 8.0f;
        for (int i = 0; i < v->cpu.ncores; i++) {
            float cx = x + 16 + (i % 8) * (cw + 6), cy = y + 2 + (i / 8) * (CH + 8);
            int bad = v->coBad[i];
            fillRR(cx, cy, cw, CH, 10, bad ? alpha(C_RED, T.dark ? 0x2A : 0x1C) : T.track);
            wchar_t lab[16], val[16];
            wsprintfW(lab, L"Core %d", i);
            int c = v->cpu.co[i];
            if (c > 0) wsprintfW(val, L"+%d", c); else if (c < 0) wsprintfW(val, L"\x2212%d", -c); else lstrcpyW(val, L"0");
            text(lab, cx, cy + 5, cw, 16, 10, 0, T.sub, 1);
            text(val, cx, cy + 19, cw, 22, 14, 1, bad ? C_RED : T.text, 1);
        }
        y += crow * (CH + 8) + 6;
    }
    sep(x, y);
    tcRow(x, y, &v->memRow);

    /* buttons: save the setup you have now, read again */
    float by = G_Y + gh + 16;
    int saved = g_tcSavedAt && GetTickCount() - g_tcSavedAt < 1800;
    fillRR(x, by, 160, 36, 10, g_hot == H_TCSAVE ? alpha(T.text, 0xD0) : T.text);
    text(saved ? L"Saved \x2713" : L"Save as my setup", x, by, 160, 36, 13, 1, T.bg, 1);
    if (v->ok) zone(H_TCSAVE, x, by, 160, 36, 0, 0);
    button(H_TCCHECK, x + 170, by + 4, 104, 28, L"Check now");
    textWrap(L"Read-only: reads the Curve Optimizer (PawnIO + RyzenSMU), the memory speed (SMBIOS) and the Radeon tuning (AMD ADLX), "
             L"and compares them with the setup you saved. When Flux starts with Windows it checks again a minute later "
             L"and opens this tab if something changed.",
             x + 16, by + 50, COLW - 32, 80, 11, T.faint);

    /* graphics */
    x = RCOL; R = x + COLW - 16;
    sectionTitle(L"Graphics", x, SEC_Y);
    text(L"Voltage \x00B7 clocks \x00B7 power", R - 240, SEC_Y, 240, 22, 11.5f, 0, T.faint, 2);
    group(x, G_Y, 4 * ROW);
    if (v->ok && !v->gpu.ok) {
        TcRow r;
        memset(&r, 0, sizeof r);
        r.st = TS_NA;
        lstrcpyW(r.label, L"No AMD Radeon card found");
        lstrcpyW(r.sub, L"Reads the settings AMD Adrenalin and MSI Afterburner change");
        tcRow(x, G_Y, &r);
    } else {
        tcRow(x, G_Y, &v->volt);
        sep(x, G_Y + ROW); tcRow(x, G_Y + ROW, &v->clk);
        sep(x, G_Y + 2 * ROW); tcRow(x, G_Y + 2 * ROW, &v->power);
        sep(x, G_Y + 3 * ROW); tcRow(x, G_Y + 3 * ROW, &v->vram);
    }

    /* fans: what Panel wrote, read back from the chip and the driver every second */
    {
        const FanView *fv = fanView();
        TcRow r;
        memset(&r, 0, sizeof r);
        lstrcpyW(r.label, L"Fans");
        if (!fv->ok) r.st = TS_WAIT;
        else if (fv->chkSt == 0) { r.st = TS_NA; lstrcpyW(r.val, L"BIOS / driver"); }
        else if (GetTickCount64() - fv->at > 8000) { r.st = TS_BAD; lstrcpyW(r.sub, L"Flux's fan loop has stopped"); }
        else if (fv->chkSt == 1) { r.st = TS_OK; lstrcpynW(r.sub, fv->chk, 120); }
        else { r.st = TS_BAD; lstrcpynW(r.sub, fv->chk, 120); }
        float fy = G_Y + 4 * ROW + 16;
        group(x, fy, ROW);
        tcRow(x, fy, &r);
    }
}
