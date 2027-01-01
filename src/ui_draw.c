/* ui_draw.c - drawing: GDI+ shapes and brushes, the fonts, text (GDI ClearType) and hit areas.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux's UI, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in 1.1.24 as a pure move (no code changed). */

/* ------------------------------------------------------------------ GDI+ shapes */
static GpSolidFill *brush(ARGB c) { GpSolidFill *b = NULL; GdipCreateSolidFill(c, &b); return b; }

static GpPath *rrPath(float x, float y, float w, float h, float r)
{
    GpPath *p = NULL;
    x *= S; y *= S; w *= S; h *= S; r *= S;
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    float d = r * 2;
    GdipCreatePath(FillModeAlternate, &p);
    if (d <= 0) { GdipAddPathRectangle(p, x, y, w, h); return p; }
    GdipAddPathArc(p, x, y, d, d, 180, 90);
    GdipAddPathArc(p, x + w - d, y, d, d, 270, 90);
    GdipAddPathArc(p, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArc(p, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(p);
    return p;
}

static void fillRect(float x, float y, float w, float h, ARGB c)
{
    GpSolidFill *b = NULL;
    GdipCreateSolidFill(c, &b);
    GdipFillRectangle(G, (GpBrush *)b, x * S, y * S, w * S, h * S);
    GdipDeleteBrush((GpBrush *)b);
}
static void fillRR(float x, float y, float w, float h, float r, ARGB c)
{
    if (T.ink && c == T.group && r >= 10 && h >= 40) {  /* Ink: a square card, lighter at the top, a fine border, corner marks */
        GpPointF p1 = { 0, y * S }, p2 = { 0, (y + h) * S };
        GpLineGradient *lg = NULL;
        GdipCreateLineBrush(&p1, &p2, ARGBC(0x1E1E1E), ARGBC(0x181818), WrapModeTileFlipX, &lg);
        GdipFillRectangle(G, (GpBrush *)lg, x * S, y * S, w * S, h * S);
        GdipDeleteBrush((GpBrush *)lg);
        GpPen *pen = NULL;
        GdipCreatePen1(ARGBC(0x262626), 1.0f * S, UnitPixel, &pen);
        GdipDrawRectangle(G, pen, x * S, y * S, w * S, h * S);
        GdipDeletePen(pen);
        GdipCreatePen1(ARGBC(0x4A4A4A), 1.5f * S, UnitPixel, &pen);
        const float k = 10, o = 5;                       /* the marks: 10 long, 5 outside the corner */
        float L = x - o, Tp = y - o, Rr = x + w + o, B = y + h + o;
        GdipDrawLine(G, pen, L * S, Tp * S, (L + k) * S, Tp * S);  GdipDrawLine(G, pen, L * S, Tp * S, L * S, (Tp + k) * S);
        GdipDrawLine(G, pen, Rr * S, Tp * S, (Rr - k) * S, Tp * S); GdipDrawLine(G, pen, Rr * S, Tp * S, Rr * S, (Tp + k) * S);
        GdipDrawLine(G, pen, L * S, B * S, (L + k) * S, B * S);    GdipDrawLine(G, pen, L * S, B * S, L * S, (B - k) * S);
        GdipDrawLine(G, pen, Rr * S, B * S, (Rr - k) * S, B * S);  GdipDrawLine(G, pen, Rr * S, B * S, Rr * S, (B - k) * S);
        GdipDeletePen(pen);
        return;
    }
    if (T.oneline && c == T.group && r >= 10 && h >= 40) {  /* One line: no card, a hairline above and below */
        GpPen *pen = NULL;
        GdipCreatePen1(ARGBC(0x232326), 1.0f, UnitPixel, &pen);
        GdipDrawLine(G, pen, x * S, y * S + 0.5f, (x + w) * S, y * S + 0.5f);
        GdipDrawLine(G, pen, x * S, (y + h) * S - 0.5f, (x + w) * S, (y + h) * S - 0.5f);
        GdipDeletePen(pen);
        return;
    }
    if (T.grid && c == T.group && r >= 10 && h >= 40) {  /* Telemetry Grid: a hairline box, square corners */
        GpPen *pen = NULL;
        GdipCreatePen1(ARGBC(0x1C1E23), 1.0f, UnitPixel, &pen);
        GdipDrawRectangle(G, pen, x * S, y * S, w * S, h * S);
        GdipDeletePen(pen);
        return;
    }
    if ((T.cards || T.early) && c == T.group && r >= 10 && h >= 40) {  /* Sidebar Cards (and Early since 1.1.13): elevated fill and a #1b2028 rim */
        int ca = T.cards, ea = T.early;
        T.cards = T.early = 0;
        fillRR(x, y, w, h, 12, c);
        T.cards = ca; T.early = ea;
        GpPath *pa = NULL;
        GdipCreatePath(FillModeAlternate, &pa);
        float R2 = 12 * S, X = x * S + 0.5f, Y = y * S + 0.5f, W = w * S - 1, H = h * S - 1;
        GdipAddPathArc(pa, X, Y, 2 * R2, 2 * R2, 180, 90); GdipAddPathArc(pa, X + W - 2 * R2, Y, 2 * R2, 2 * R2, 270, 90);
        GdipAddPathArc(pa, X + W - 2 * R2, Y + H - 2 * R2, 2 * R2, 2 * R2, 0, 90); GdipAddPathArc(pa, X, Y + H - 2 * R2, 2 * R2, 2 * R2, 90, 90);
        GdipClosePathFigure(pa);
        GpPen *pen = NULL;
        GdipCreatePen1(ARGBC(0x1B2028), 1.0f, UnitPixel, &pen);
        GdipDrawPath(G, pen, pa);
        GdipDeletePen(pen);
        GdipDeletePath(pa);
        return;
    }
    if (T.list && c == T.group && r >= 10 && h >= 40) {  /* List: Windows 11 cards, 8 px corners and a fine rim */
        T.list = 0;
        fillRR(x, y, w, h, 8, c);
        T.list = 1;
        GpPath *pa = NULL;
        GdipCreatePath(FillModeAlternate, &pa);
        float R2 = 8 * S, X = x * S + 0.5f, Y = y * S + 0.5f, W = w * S - 1, H = h * S - 1;
        GdipAddPathArc(pa, X, Y, 2 * R2, 2 * R2, 180, 90); GdipAddPathArc(pa, X + W - 2 * R2, Y, 2 * R2, 2 * R2, 270, 90);
        GdipAddPathArc(pa, X + W - 2 * R2, Y + H - 2 * R2, 2 * R2, 2 * R2, 0, 90); GdipAddPathArc(pa, X, Y + H - 2 * R2, 2 * R2, 2 * R2, 90, 90);
        GdipClosePathFigure(pa);
        GpPen *pen = NULL;
        GdipCreatePen1(ARGBC(0x383838), 1.0f, UnitPixel, &pen);
        GdipDrawPath(G, pen, pa);
        GdipDeletePen(pen);
        GdipDeletePath(pa);
        return;
    }
    if (T.ink && r > 3 && w > 2 * r + 1 && h > 2 * r + 1 && r < h / 2 - 0.5f) r = 3;   /* Ink: near-square corners elsewhere (pills stay round) */
    int card = T.ocean && c == T.group && r >= 10 && h >= 40;   /* Ocean: the cards rounder, with a faint light rim */
    if (card) r = h >= 90 ? 20 : 16;
    GpPath *p = rrPath(x, y, w, h, r);
    GpSolidFill *b = brush(c);
    GdipFillPath(G, (GpBrush *)b, p);
    GdipDeleteBrush((GpBrush *)b);
    if (card) {
        GpPen *pen = NULL;
        GdipCreatePen1(0x14FFFFFF, 1.0f * S, UnitPixel, &pen);
        GdipDrawPath(G, pen, p);
        GdipDeletePen(pen);
    }
    GdipDeletePath(p);
}

/* the dark theme's neon: cyan to violet, left to right across the shape */
static GpLineGradient *neonBrush(float x, float y, float w, unsigned a1, unsigned a2)
{
    GpPointF p1 = { x * S, y * S }, p2 = { (x + w) * S, y * S };
    GpLineGradient *lb = NULL;
    GdipCreateLineBrush(&p1, &p2, ((ARGB)a1 << 24) | ACCENT_DARK, ((ARGB)a2 << 24) | NEON_2, WrapModeTileFlipX, &lb);
    return lb;
}

static void fillRRNeon(float x, float y, float w, float h, float r, unsigned a)
{
    GpPath *p = rrPath(x, y, w, h, r);
    GpLineGradient *b = neonBrush(x, y, w, a, a);
    GdipFillPath(G, (GpBrush *)b, p);
    GdipDeleteBrush((GpBrush *)b);
    GdipDeletePath(p);
}

static void strokeRRNeon(float x, float y, float w, float h, float r, float pw, unsigned a1, unsigned a2)
{
    GpPath *p = rrPath(x, y, w, h, r);
    GpLineGradient *b = neonBrush(x, y, w, a1, a2);
    GpPen *pen = NULL;
    GdipCreatePen2((GpBrush *)b, pw * S, UnitPixel, &pen);
    GdipDrawPath(G, pen, p);
    GdipDeletePen(pen);
    GdipDeleteBrush((GpBrush *)b);
    GdipDeletePath(p);
}

/* a soft glow: a few widening, fading rounded rectangles around a shape */
static void glowRR(float x, float y, float w, float h, float r, ARGB c)
{
    for (int i = 3; i >= 1; i--) {
        float g = i * 2.5f;
        fillRR(x - g, y - g, w + 2 * g, h + 2 * g, r + g, (c & 0x00FFFFFFu) | ((ARGB)(0x10 + (3 - i) * 0x08) << 24));
    }
}

static void circle(float cx, float cy, float r, ARGB c)
{
    GpSolidFill *b = brush(c);
    GdipFillEllipse(G, (GpBrush *)b, (cx - r) * S, (cy - r) * S, 2 * r * S, 2 * r * S);
    GdipDeleteBrush((GpBrush *)b);
}

static void ring(float cx, float cy, float r, float pw, ARGB c)
{
    GpPen *pen = NULL;
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipDrawEllipse(G, pen, (cx - r) * S, (cy - r) * S, 2 * r * S, 2 * r * S);
    GdipDeletePen(pen);
}

static void line(float x1, float y1, float x2, float y2, float pw, ARGB c)
{
    GpPen *pen = NULL;
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipDrawLine(G, pen, x1 * S, y1 * S, x2 * S, y2 * S);
    GdipDeletePen(pen);
}

static ARGB alpha(ARGB c, unsigned a) { return (c & 0x00FFFFFFu) | (a << 24); }

static void strokeRR(float x, float y, float w, float h, float r, float pw, ARGB c)
{
    GpPath *p = rrPath(x, y, w, h, r);
    GpPen *pen = NULL;
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipDrawPath(G, pen, p);
    GdipDeletePen(pen);
    GdipDeletePath(p);
}

/* a rounded pill filled with a left-to-right blend of the given colours */
static void gradientPill(float x, float y, float w, float h, const unsigned *cols, int n, unsigned a)
{
    GpPath *p = rrPath(x, y, w, h, h / 2);
    GpLineGradient *lb = NULL;
    PointF p1 = { x * S - 1, 0 }, p2 = { (x + w) * S + 1, 0 };
    ARGB c[8];
    REAL pos[8];
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) { c[i] = ((ARGB)a << 24) | (cols[i] & 0xFFFFFF); pos[i] = n > 1 ? (REAL)i / (n - 1) : 0; }
    GdipCreateLineBrush(&p1, &p2, c[0], c[n - 1], WrapModeTileFlipX, &lb);
    if (n > 2) GdipSetLinePresetBlend(lb, c, pos, n);
    GdipFillPath(G, (GpBrush *)lb, p);
    GdipDeleteBrush((GpBrush *)lb);
    GdipDeletePath(p);
}

/* ------------------------------------------------------------------ text (GDI ClearType) */
static struct { int px, weight; HFONT f; } g_fonts[48];
static int g_nfonts;

/* Manrope (embedded as RCDATA 5..8), loaded privately for this process; Segoe UI if that fails */
static int g_manrope, g_mono;
static void loadFonts(void)
{
    for (int id = 5; id <= 8; id++) {
        HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
        HGLOBAL hg = r ? LoadResource(g_inst, r) : NULL;
        void *p = hg ? LockResource(hg) : NULL;
        DWORD sz = r ? SizeofResource(g_inst, r) : 0, n = 0;
        if (p && sz && AddFontMemResourceEx(p, sz, NULL, &n) && n) g_manrope++;
    }
    for (int id = 10; id <= 11; id++) {                  /* JetBrains Mono (2.9.133) */
        HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
        HGLOBAL hg = r ? LoadResource(g_inst, r) : NULL;
        void *p = hg ? LockResource(hg) : NULL;
        DWORD sz = r ? SizeofResource(g_inst, r) : 0, n = 0;
        if (p && sz && AddFontMemResourceEx(p, sz, NULL, &n) && n) g_mono++;
    }
}

/* weight: FW_NORMAL, FW_MEDIUM, FW_SEMIBOLD or FW_BOLD. The static Medium and SemiBold files have their own
 * GDI family names ("Manrope Medium", "Manrope SemiBold"); Regular and Bold are "Manrope" at 400 / 700. */
static int CALLBACK segVarCb(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM p) { (void)lf; (void)tm; (void)type; *(int *)p = 1; return 0; }
static int hasSegVar(void)
{
    static int has = -1;
    if (has < 0) {
        int a = 0, b = 0;
        HDC dc = GetDC(NULL);
        LOGFONTW lf = { 0 };
        lf.lfCharSet = DEFAULT_CHARSET;
        lstrcpyW(lf.lfFaceName, L"Segoe UI Variable Text");
        EnumFontFamiliesExW(dc, &lf, segVarCb, (LPARAM)&a, 0);
        lstrcpyW(lf.lfFaceName, L"Segoe UI Variable Text Semibold");
        EnumFontFamiliesExW(dc, &lf, segVarCb, (LPARAM)&b, 0);
        ReleaseDC(NULL, dc);
        has = a && b;
    }
    return has;
}

static HFONT uiFont(int px, int weight)
{
    for (int i = 0; i < g_nfonts; i++)
        if (g_fonts[i].px == px && g_fonts[i].weight == weight) return g_fonts[i].f;
    /* 2.9.131: Segoe UI, the Windows UI font: hinted for ClearType, so it stays sharp at every size and on an OLED.
     * Manrope (embedded) was softer at the small sizes. Semibold is its own family name under GDI. */
    const wchar_t *face = weight >= FW_BOLD ? L"Segoe UI" : weight >= FW_SEMIBOLD ? L"Segoe UI Semibold" : L"Segoe UI";
    int w = weight >= FW_BOLD ? FW_BOLD : FW_NORMAL;
    if (px < 0 && g_mono) {                              /* Ink / Grid / Cards figures: JetBrains Mono (asked for with px < 0) */
        face = weight >= FW_SEMIBOLD ? L"JetBrains Mono SemiBold" : L"JetBrains Mono";
        w = FW_NORMAL;
    } else if ((T.list || T.oneline) && hasSegVar()) {                 /* List: Segoe UI Variable, the Windows 11 face (Windows 10: Segoe UI) */
        face = weight >= FW_SEMIBOLD && weight < FW_BOLD ? L"Segoe UI Variable Text Semibold" : L"Segoe UI Variable Text";
        w = weight >= FW_BOLD ? FW_BOLD : FW_NORMAL;
    } else if ((T.ink || T.grid || T.cards || T.early) && g_manrope >= 4) {
        if (weight >= FW_BOLD) { face = L"Manrope"; w = FW_BOLD; }
        else if (weight >= FW_SEMIBOLD) { face = L"Manrope SemiBold"; w = FW_NORMAL; }
        else if (weight >= FW_MEDIUM) { face = L"Manrope Medium"; w = FW_NORMAL; }
        else { face = L"Manrope"; w = FW_NORMAL; }
    }
    HFONT f = CreateFontW(-(px < 0 ? -px : px), 0, 0, 0, w, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    if (!f) return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    /* full (e.g. after DPI changes): start the cache over, so no font is ever created without being kept and deleted.
     * Safe here: text() selects a font only for the one DrawText call, so none of these is selected anywhere now. */
    if (g_nfonts >= 48) { for (int i = 0; i < g_nfonts; i++) DeleteObject(g_fonts[i].f); g_nfonts = 0; }
    g_fonts[g_nfonts].px = px; g_fonts[g_nfonts].weight = weight; g_fonts[g_nfonts].f = f; g_nfonts++;
    return f;
}

/* 1.1.23: fonts from before a theme change. A child window (an edit box) may still have one selected, so each is deleted
 * only when no child window of Flux reports it with WM_GETFONT; checked at each theme change. */
static HFONT g_retired[256];
static int g_nretired;
typedef struct { HFONT f; int used; } FontUse;
static BOOL CALLBACK fontUseCb(HWND h, LPARAM lp) { FontUse *u = (FontUse *)lp; if ((HFONT)SendMessageW(h, WM_GETFONT, 0, 0) == u->f) { u->used = 1; return FALSE; } return TRUE; }
static int fontInUse(HFONT f)
{
    FontUse u = { f, 0 };
    if (g_hwnd) EnumChildWindows(g_hwnd, fontUseCb, (LPARAM)&u);
    return u.used;
}
static void fontsRetire(void)
{
    int k = 0;
    for (int i = 0; i < g_nretired; i++) { if (fontInUse(g_retired[i])) g_retired[k++] = g_retired[i]; else DeleteObject(g_retired[i]); }
    g_nretired = k;
    for (int i = 0; i < g_nfonts; i++) {
        if (g_nretired < 256) g_retired[g_nretired++] = g_fonts[i].f;
        else if (!fontInUse(g_fonts[i].f)) DeleteObject(g_fonts[i].f);   /* full (can't happen in practice): never delete one in use */
    }
    g_nfonts = 0;
}

static int fw(int weight) { return weight >= 2 ? FW_BOLD : weight ? FW_SEMIBOLD : FW_NORMAL; }

/* 2.9.131, one type scale for the whole app: every size asked for lands on one of four, so the same kind of text is the
 * same size on every page. Secondary (captions, units, notes) 12, body 13.5, section headings 15, page titles / big
 * figures 20. */
static float typeSize(float size) { return size <= 11.75f ? 12.0f : size <= 13.75f ? 13.5f : size <= 17.0f ? 15.0f : 20.0f; }

/* Ink: a short reading (starts with a digit, a sign or a dash: "61.4°", "1,204 RPM", "-80 mV", "–") is set in the mono */
static int g_words;                                     /* set around a text() that is words even if it starts with a digit */
static int isFigure(const wchar_t *s)
{
    if (g_words || !s || !s[0] || lstrlenW(s) > 16) return 0;
    wchar_t c = s[0];
    return (c >= L'0' && c <= L'9') || c == L'-' || c == L'+' || c == 0x2212 || (c == 0x2013 && !s[1]);
}
static void text(const wchar_t *s, float x, float y, float w, float h, float size, int weight, ARGB c, int align)
{
    HDC dc = NULL;
    if (!G || GdipGetDC(G, &dc) != Ok || !dc) return;
    int px = (int)(typeSize(size) * S + 0.5f);
    if (themeMono() && g_mono && isFigure(s)) px = -(int)(typeSize(size) * 0.94f * S + 0.5f);   /* the mono runs a little larger */
    HGDIOBJ old = SelectObject(dc, uiFont(px, fw(weight)));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
    RECT r = { (LONG)(x * S + 0.5f), (LONG)(y * S + 0.5f), (LONG)((x + w) * S + 0.5f), (LONG)((y + h) * S + 0.5f) };
    UINT fl = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS |
              (align == 1 ? DT_CENTER : align == 2 ? DT_RIGHT : DT_LEFT);
    DrawTextW(dc, s, -1, &r, fl);
    SelectObject(dc, old);
    GdipReleaseDC(G, dc);
}

/* large telemetry figures: the requested size, not the four-step scale (Grid KPIs, Cards heroes) */
static void textBig(const wchar_t *s, float x, float y, float w, float h, float size, ARGB c, int align)
{
    HDC dc = NULL;
    if (!G || GdipGetDC(G, &dc) != Ok || !dc) return;
    int px = (int)(size * S + 0.5f);
    if (g_mono) px = -px;
    HGDIOBJ old = SelectObject(dc, uiFont(px, FW_NORMAL));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
    RECT r = { (LONG)(x * S + 0.5f), (LONG)(y * S + 0.5f), (LONG)((x + w) * S + 0.5f), (LONG)((y + h) * S + 0.5f) };
    UINT fl = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS |
              (align == 1 ? DT_CENTER : align == 2 ? DT_RIGHT : DT_LEFT);
    DrawTextW(dc, s, -1, &r, fl);
    SelectObject(dc, old);
    GdipReleaseDC(G, dc);
}

static void textWrap(const wchar_t *s, float x, float y, float w, float h, float size, ARGB c)
{
    HDC dc = NULL;
    if (!G || GdipGetDC(G, &dc) != Ok || !dc) return;
    HGDIOBJ old = SelectObject(dc, uiFont((int)(typeSize(size) * S + 0.5f), FW_NORMAL));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
    RECT r = { (LONG)(x * S + 0.5f), (LONG)(y * S + 0.5f), (LONG)((x + w) * S + 0.5f), (LONG)((y + h) * S + 0.5f) };
    DrawTextW(dc, s, -1, &r, DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    GdipReleaseDC(G, dc);
}

static float textW(const wchar_t *s, float size, int weight)
{
    HDC dc = NULL;
    if (!G || GdipGetDC(G, &dc) != Ok || !dc) return lstrlenW(s) * typeSize(size) * 0.55f;
    int px = (int)(typeSize(size) * S + 0.5f);
    if (themeMono() && g_mono && isFigure(s)) px = -(int)(typeSize(size) * 0.94f * S + 0.5f);
    HGDIOBJ old = SelectObject(dc, uiFont(px, fw(weight)));
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz);
    SelectObject(dc, old);
    GdipReleaseDC(G, dc);
    return sz.cx / S;
}

static void zone(int id, float x, float y, float w, float h, int n, int val)
{
    if (g_nz >= 96) return;
    Zone z = { id, x, y, w, h, n, val };
    g_z[g_nz++] = z;
}

static int hitTest(float x, float y, int *val)
{
    *val = -1;
    for (int i = g_nz - 1; i >= 0; i--) {
        Zone *z = &g_z[i];
        if (x >= z->x && x < z->x + z->w && y >= z->y && y < z->y + z->h) {
            if (z->n > 0) { int s = (int)((x - z->x) / (z->w / z->n)); *val = s < z->n ? s : z->n - 1; }
            else *val = z->val;
            return z->id;
        }
    }
    return H_NONE;
}
