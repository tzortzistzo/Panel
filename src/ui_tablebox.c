/* ui_tablebox.c - the table boxes: real edit controls over the curve table.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

/* ------------------------------------------------------------------ table boxes (real edit controls) */
static void setCellText(HWND h, int v)
{
    wchar_t now[16], want[16];
    wsprintfW(want, L"%d", v);
    GetWindowTextW(h, now, 16);
    if (lstrcmpW(now, want)) SetWindowTextW(h, want);
}

static void fillCells(void)
{
    const Curve *c = curCurve();
    for (int i = 0; i < c->n; i++)
        for (int col = 0; col < 2; col++)
            if (g_cell[i][col]) setCellText(g_cell[i][col], col ? c->y[i] : c->x[i]);
}

/* read the boxes back: clamp, sort by temperature, keep temperatures unique */
static void tableCommit(void)
{
    Curve *c = curCurve();
    Curve nc = *c;
    int lo = rangeLo(), hi = rangeHi(), mn = curMin();
    for (int i = 0; i < c->n; i++) {
        for (int col = 0; col < 2; col++) {
            if (!g_cell[i][col]) continue;
            wchar_t b[16], *end;
            GetWindowTextW(g_cell[i][col], b, 16);
            long v = wcstol(b, &end, 10);
            if (end == b) continue;
            if (col == 0) nc.x[i] = (unsigned char)(v < lo ? lo : v > hi ? hi : v);
            else nc.y[i] = (unsigned char)(v < mn ? mn : v > 100 ? 100 : v);
        }
    }
    normalizeCurve(&nc, lo, hi, mn);
    if (memcmp(&nc, c, sizeof nc)) { *c = nc; changed(); }
    fillCells();
}

static LRESULT CALLBACK CellProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    int id = GetDlgCtrlID(h) - 300, row = id / 2, col = id % 2;
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_TAB || wp == VK_RETURN || wp == VK_DOWN || wp == VK_UP) {
            int n = curCurve()->n, idx = row * 2 + col;
            int back = (wp == VK_TAB && GetKeyState(VK_SHIFT) < 0) || wp == VK_UP;
            if (wp == VK_DOWN || wp == VK_UP) idx += back ? -2 : 2;
            else idx += back ? -1 : 1;
            if (idx < 0) idx = 2 * n - 1;
            if (idx >= 2 * n) idx = 0;
            PostMessageW(g_hwnd, WM_X_TABLE, 1, idx);
            return 0;
        }
        if (wp == VK_ESCAPE) { fillCells(); SetFocus(g_hwnd); return 0; }
        break;
    case WM_CHAR:
        if (wp == '\t' || wp == '\r' || wp == 27) return 0;
        break;
    case WM_KILLFOCUS:
        PostMessageW(g_hwnd, WM_X_TABLE, 0, 0);
        break;
    }
    return CallWindowProcW(g_cellOld, h, msg, wp, lp);
}

static void destroyCells(void)
{
    for (int i = 0; i < LK_MAXPTS; i++)
        for (int col = 0; col < 2; col++)
            if (g_cell[i][col]) { DestroyWindow(g_cell[i][col]); g_cell[i][col] = NULL; }
}

/* (re)creates the boxes when what they show changes */
static void syncTable(void)
{
    int shown = IsWindowVisible(g_hwnd) && g_tab == 2 && g_view == 1 && !pumpFixedShown();   /* 1.1.20: only Fans & Temps has the curves now (the AIO tab showed the boxes) */
    const Curve *c = curCurve();
    if (g_tblSig.view == g_view && g_tblSig.tab == g_curveTab && g_tblSig.active == g_set.active && g_tblSig.n == c->n &&
        g_tblSig.sensor == curProf()->sensor && g_tblSig.dark == T.dark && g_tblSig.shown == shown && g_tblSig.s == S &&
        g_tblSig.gtab == g_tab && g_tblSig.fc == g_fcurve && g_tblSig.ed == g_cvEdit)
        return;
    g_tblSig.gtab = g_tab; g_tblSig.fc = g_fcurve; g_tblSig.ed = g_cvEdit;
    g_tblSig.view = g_view; g_tblSig.tab = g_curveTab; g_tblSig.active = g_set.active; g_tblSig.n = c->n;
    g_tblSig.sensor = curProf()->sensor; g_tblSig.dark = T.dark; g_tblSig.shown = shown; g_tblSig.s = S;
    destroyCells();
    if (!shown) return;
    HFONT f = uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD);
    int eh = (int)(13 * S * 1.45f + 0.5f);
    for (int i = 0; i < c->n; i++) {
        for (int col = 0; col < 2; col++) {
            float bx, by;
            tableBox(col, i, &bx, &by);
            int x0 = (int)((bx + 8) * S), x1 = (int)((bx + TB_W - 8) * S);
            int yc = (int)((by + TB_BH / 2.0f) * S);
            HWND h = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_CENTER | ES_NUMBER | ES_AUTOHSCROLL | (g_cvEdit ? 0 : ES_READONLY),
                                     x0, yc - eh / 2, x1 - x0, eh, g_hwnd, (HMENU)(INT_PTR)(300 + i * 2 + col), g_inst, NULL);
            if (!h) continue;
            SendMessageW(h, WM_SETFONT, (WPARAM)f, 0);
            SendMessageW(h, EM_SETLIMITTEXT, 3, 0);
            g_cellOld = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)CellProc);
            g_cell[i][col] = h;
        }
    }
    fillCells();
}

static void redrawArea(float x, float y, float w, float h)
{
    if (g_inMove) { g_movePending = 1; return; }
    if (!g_hwnd || !g_cacheOk) { if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE); return; }
    RECT r = { (LONG)(x * S) - 2, (LONG)(y * S) - 2, (LONG)((x + w) * S) + 2, (LONG)((y + h) * S) + 2 };
    if (g_dirtyOn) UnionRect(&g_dirty, &g_dirty, &r); else g_dirty = r;
    g_dirtyOn = 1;
    InvalidateRect(g_hwnd, &r, FALSE);
}
static void redraw(void)
{
    if (g_inMove) { g_movePending = 1; return; }
    g_cacheOk = 0;
    g_dirtyOn = 0;
    if (g_hwnd) {
        syncTable();
        chatSync();                                  /* 1.1.24: the Chat tab's edit boxes */
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static void addPoint(int t, int pct)
{
    Curve *c = curCurve();
    if (c->n >= LK_MAXPTS) return;
    int lo = rangeLo(), hi = rangeHi(), mn = curMin();
    if (t < 0) {                                       /* "+ Add": after the last point, or between the last two */
        int last = c->x[c->n - 1];
        if (last + 1 <= hi) t = last + 5 > hi ? hi : last + 5;
        else if (c->n >= 2 && c->x[c->n - 1] - c->x[c->n - 2] > 1) t = (c->x[c->n - 1] + c->x[c->n - 2]) / 2;
        else return;
        if (t == last) return;
        pct = lkCurve(c, (float)t);
    }
    if (t < lo) t = lo;
    if (t > hi) t = hi;
    for (int i = 0; i < c->n; i++) if (c->x[i] == t) return;
    if (pct < mn) pct = mn;
    if (pct > 100) pct = 100;
    int pos = c->n;
    while (pos > 0 && c->x[pos - 1] > t) { c->x[pos] = c->x[pos - 1]; c->y[pos] = c->y[pos - 1]; pos--; }
    c->x[pos] = (unsigned char)t;
    c->y[pos] = (unsigned char)pct;
    c->n++;
    changed();
}

static void delPoint(int i)
{
    Curve *c = curCurve();
    if (c->n <= 2 || i < 0 || i >= c->n) return;
    for (int k = i; k < c->n - 1; k++) { c->x[k] = c->x[k + 1]; c->y[k] = c->y[k + 1]; }
    c->n--;
    changed();
}
