/* ui_widgets.c - the widgets: buttons, toggles, segmented choices, sliders and the other small controls every page draws.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

/* ------------------------------------------------------------------ widgets */
static void group(float x, float y, float h) { fillRR(x, y, COLW, h, 12, T.group); }
static void sep(float x, float y) { line(x + 16, y, x + COLW - 16, y, 1, T.line); }
static void sectionTitle(const wchar_t *s, float x, float y)
{
    if (T.grid) {                                        /* uppercase micro-label */
        wchar_t u[64];
        int i;
        for (i = 0; s[i] && i < 63; i++) u[i] = (s[i] >= L'a' && s[i] <= L'z') ? (wchar_t)(s[i] - 32) : s[i];
        u[i] = 0;
        text(u, x + 4, y, 280, 22, 12, 1, T.sub, 0);
        return;
    }
    text(s, x + 16, y, 240, 22, 14, 1, T.text, 0);
}
/* a title with what it's about, in grey after it */
static void sectionTitleSub(const wchar_t *s, const wchar_t *sub, float x, float y)
{
    text(s, x + 16, y, 240, 22, 14, 1, T.text, 0);
    float w = textW(s, 14, 1);
    text(sub, x + 16 + w + 8, y + 1, 220, 22, 12, 0, T.sub, 0);
}

static void rowLabel(float x, float y, float h, const wchar_t *label, const wchar_t *sub, float w)
{
    if (sub && sub[0]) {
        text(label, x + 16, y + h / 2 - 19, w, 20, 13.5f, 0, T.text, 0);
        text(sub, x + 16, y + h / 2 + 1, w, 18, 11.5f, 0, T.sub, 0);
    } else {
        text(label, x + 16, y, w, h, 13.5f, 0, T.text, 0);
    }
}

/* the selected segment: a lighter fill with a hairline edge, so it looks raised (no colour) */
static void segRaised(float x, float y, float w, float h)
{
    fillRR(x, y, w, h, 6, T.dark ? ARGBC(0x55555B) : T.knob);
    strokeRR(x + 0.25f, y + 0.25f, w - 0.5f, h - 0.5f, 6, 0.5f, T.dark ? ARGBC(0x6A6A70) : T.line);
}

/* segmented control, right-aligned at `right`, centred on `cy` */
static void seg(int id, float right, float cy, float sw, const wchar_t **lab, int n, int active, unsigned mask)
{
    float x = right - sw * n, y = cy - SEG_H / 2.0f;
    int hot = g_hot == id ? g_hotSeg : -1;
    fillRR(x, y, sw * n, SEG_H, 8, T.track);
    for (int i = 0; i < n; i++) {
        float sx = x + i * sw;
        if (i == active) segRaised(sx + 2, y + 2, sw - 4, SEG_H - 4);   /* selected: a lighter, raised button */
        else if (i == hot && ((mask >> i) & 1)) fillRR(sx + 2, y + 2, sw - 4, SEG_H - 4, 6, T.hover);
    }
    for (int i = 1; i < n; i++)
        if (i - 1 != active && i != active && i - 1 != hot && i != hot)
            line(x + i * sw, y + 9, x + i * sw, y + SEG_H - 9, 1, T.segLine);
    for (int i = 0; i < n; i++) {
        int en = (mask >> i) & 1, on = i == active;
        text(lab[i], x + i * sw, y, sw, SEG_H, 12.5f, 1, on || en ? T.text : T.faint, 1);   /* one weight: no shift */
    }
    zone(id, x, y, sw * n, SEG_H, n, 0);
}

/* segmented control with a width per item (the header tabs: "Game Overlay" needs more room than "AIO") */
static void segW(int id, float right, float cy, const float *sw, const wchar_t **lab, int n, int active)
{
    float tw = 0;
    for (int i = 0; i < n; i++) tw += sw[i];
    float x = right - tw, y = cy - SEG_H / 2.0f;
    int hot = g_hot == id ? g_hotSeg : -1;
    fillRR(x, y, tw, SEG_H, 8, T.track);
    float sx = x;
    for (int i = 0; i < n; i++) {
        if (i == active) segRaised(sx + 2, y + 2, sw[i] - 4, SEG_H - 4);
        else if (i == hot) fillRR(sx + 2, y + 2, sw[i] - 4, SEG_H - 4, 6, T.hover);
        if (i && i - 1 != active && i != active && i - 1 != hot && i != hot) line(sx, y + 9, sx, y + SEG_H - 9, 1, T.segLine);
        text(lab[i], sx, y, sw[i], SEG_H, 12.5f, 1, T.text, 1);
        zone(id, sx, y, sw[i], SEG_H, 0, i);
        sx += sw[i];
    }
}

/* 2.9.148 Ink: a switch is a box with two cells, OFF | ON; the one in force is filled (ON in green) */
static void inkSwitch(float x, float y, float w, float h, int on, int hot)
{
    fillRect(x, y, w, h, hot ? T.hover : T.track);
    GpPen *pen = NULL;
    GdipCreatePen1(ARGBC(0x363636), 1.0f * S, UnitPixel, &pen);
    GdipDrawRectangle(G, pen, x * S, y * S, w * S, h * S);
    GdipDeletePen(pen);
    float cw = (w - 4) / 2;
    if (on) fillRect(x + 2 + cw, y + 2, cw, h - 4, TOGGLE_ON());
    else fillRect(x + 2, y + 2, cw, h - 4, ARGBC(0x3A3A3A));
    text(L"OFF", x + 2, y, cw, h, 11.5f, 0, on ? T.faint : T.text, 1);
    text(L"ON", x + 2 + cw, y, cw, h, 11.5f, on, on ? ARGBC(0x0B0B0B) : T.faint, 1);
}

static void toggle(int id, float right, float cy, int on)
{
    if (T.ink) {
        float w = 76, h = 24, x = right - w, y = cy - h / 2;
        inkSwitch(x, y, w, h, on, g_hot == id);
        zone(id, x - 4, y - 4, w + 8, h + 8, 0, 0);
        return;
    }
    float w = 42, h = 25, x = right - w, y = cy - h / 2;
    fillRR(x, y, w, h, h / 2, on ? TOGGLE_ON() : (g_hot == id ? T.hover : T.track));
    float kx = on ? x + w - h / 2 : x + h / 2;
    circle(kx, cy + 0.6f, h / 2 - 2.2f, 0x22000000);
    circle(kx, cy, h / 2 - 2.5f, KNOB_C());
    zone(id, x - 4, y - 4, w + 8, h + 8, 0, 0);
}

static void button(int id, float x, float y, float w, float h, const wchar_t *label)
{
    fillRR(x, y, w, h, T.ocean ? h / 2 : T.ink || T.grid ? 3 : T.cards || T.early ? 7 : 8, g_hot == id ? T.hover : T.track);
    if (T.ink || T.grid) { GpPen *pen = NULL; GdipCreatePen1(T.grid ? ARGBC(0x33363D) : ARGBC(0x363636), 1.0f * S, UnitPixel, &pen); GdipDrawRectangle(G, pen, x * S, y * S, w * S, h * S); GdipDeletePen(pen); }
    else if (T.cards || T.early) strokeRR(x, y, w, h, 7, 1, T.line);
    text(label, x, y, w, h, 12.5f, 0, T.text, 1);
    zone(id, x, y, w, h, 0, 0);
}

static void chevron(float cx, float cy, ARGB c)
{
    line(cx - 4, cy - 2, cx, cy + 2, 1.5f, c);
    line(cx, cy + 2, cx + 4, cy - 2, 1.5f, c);
}

static void themeButton(float cx, float cy)
{
    if (g_hot == H_THEME) circle(cx, cy, 14, T.track);
    ring(cx, cy, 6.5f, 1.4f, T.text);
    GpSolidFill *b = brush(T.text);
    GdipFillPie(G, (GpBrush *)b, (cx - 6.5f) * S, (cy - 6.5f) * S, 13 * S, 13 * S, 90, 180);
    GdipDeleteBrush((GpBrush *)b);
    zone(H_THEME, cx - 14, cy - 14, 28, 28, 0, 0);
}

static void hueRing(float cx, float cy, float r, float pw, unsigned a)
{
    static const unsigned hues[12] = { 0xFF3B30, 0xFF8A00, 0xFFD400, 0x9BE600, 0x30D158, 0x00D4B4,
                                       0x00B4FF, 0x2F6BFF, 0x6A4BFF, 0xA855F7, 0xFF3BC4, 0xFF3B6E };
    for (int i = 0; i < 12; i++) {
        GpPen *pen = NULL;
        GdipCreatePen1(((ARGB)a << 24) | hues[i], pw * S, UnitPixel, &pen);
        GdipDrawArc(G, pen, (cx - r) * S, (cy - r) * S, 2 * r * S, 2 * r * S, -90 + i * 30.0f, 31.0f);
        GdipDeletePen(pen);
    }
}

/* a ring gauge: a 270 degree track open at the bottom and the value along it */
static float g_gaugeF = -1;                         /* set just before gauge(): the ring's fill as shown (animated), else pct */
static int g_gaugeMoving;                           /* a ring is still on its way: the pulse timer repaints (2.9.122) */
static void gauge(float cx, float cy, float r, float pw, int pct, ARGB c)
{
    float pf = g_gaugeF >= 0 ? g_gaugeF : (float)pct;
    g_gaugeF = -1;
    GpPen *pen = NULL;
    GdipCreatePen1(T.track, pw * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipDrawEllipse(G, pen, (cx - r) * S, (cy - r) * S, 2 * r * S, 2 * r * S);   /* a full ring, as circle-progress */
    GdipDeletePen(pen);
    if (pct <= 0 && pf < 0.5f) return;
    if (pct > 100) pct = 100;
    if (pf > 100) pf = 100;
    if (pf < 0) pf = 0;
    float sweep = 360.0f * pf / 100;
    if (sweep < 0.5f) return;
    if (c == C_ACCENT())                                 /* by how hard it runs: green, amber from 70%, red from 90% */
        c = ARGBC(pct < 70 ? 0x10B981 : pct < 90 ? 0xF59E0B : 0xEF4444);
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipDrawArc(G, pen, (cx - r) * S, (cy - r) * S, 2 * r * S, 2 * r * S, -90, sweep);
    GdipDeletePen(pen);
}

/* the white "FLUX" wordmark (resource 4), tinted to the theme's text colour */
static GpImage *wordmarkImage(void)
{
    static GpImage *img;
    static int tried;
    if (tried) return img;
    tried = 1;
    HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(4), (LPCWSTR)RT_RCDATA);
    HGLOBAL hg = r ? LoadResource(g_inst, r) : NULL;
    void *p = hg ? LockResource(hg) : NULL;
    DWORD sz = r ? SizeofResource(g_inst, r) : 0;
    if (!p || !sz) return NULL;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!mem) return NULL;
    void *dst = GlobalLock(mem);
    if (!dst) { GlobalFree(mem); return NULL; }
    memcpy(dst, p, sz);
    GlobalUnlock(mem);
    IStream *st = NULL;
    if (CreateStreamOnHGlobal(mem, TRUE, &st) != S_OK) { GlobalFree(mem); return NULL; }
    GdipCreateBitmapFromStream(st, (GpBitmap **)&img);
    st->lpVtbl->Release(st);
    return img;
}

static float wordmarkAspect(void)
{
    GpImage *img = wordmarkImage();
    UINT iw = 0, ih = 0;
    if (img) { GdipGetImageWidth(img, &iw); GdipGetImageHeight(img, &ih); }
    return iw && ih ? (float)iw / (float)ih : 434.0f / 85.0f;
}

static void drawWordmark(float x, float y, float w, float h)
{
    GpImage *img = wordmarkImage();
    if (!img || !G) {
        text(L"FLUX", x, y, w, h, h * 0.72f, 1, T.text, 0);
        return;
    }
    UINT iw = 0, ih = 0;
    GdipGetImageWidth(img, &iw);
    GdipGetImageHeight(img, &ih);
    if (!iw || !ih) { text(L"FLUX", x, y, w, h, h * 0.72f, 1, T.text, 0); return; }
    ColorMatrix cm;
    memset(&cm, 0, sizeof cm);
    cm.m[0][0] = ((T.text >> 16) & 0xFF) / 255.0f;
    cm.m[1][1] = ((T.text >>  8) & 0xFF) / 255.0f;
    cm.m[2][2] = ( T.text        & 0xFF) / 255.0f;
    cm.m[3][3] = 1;
    cm.m[4][4] = 1;
    GpImageAttributes *attr = NULL;
    GdipCreateImageAttributes(&attr);
    if (attr) GdipSetImageAttributesColorMatrix(attr, ColorAdjustTypeDefault, TRUE, &cm, NULL, ColorMatrixFlagsDefault);
    GdipDrawImageRectRect(G, img, x * S, y * S, w * S, h * S, 0, 0, (REAL)iw, (REAL)ih, UnitPixel, attr, NULL, NULL);
    if (attr) GdipDisposeImageAttributes(attr);
}

static void fmtTemp(float t, wchar_t *out)
{
    if (isnan(t)) lstrcpyW(out, L"\x2013");
    else swprintf(out, 16, L"%.1f\x00B0", t);
}

static void fmtRpm(int rpm, wchar_t *out)
{
    if (rpm >= 1000) wsprintfW(out, L"%d,%03d RPM", rpm / 1000, rpm % 1000);
    else wsprintfW(out, L"%d RPM", rpm);
}
