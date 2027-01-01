/* ui_popups.c - the profile name box, the colour picker, typed RPM targets and the simulator's boxes, sliders, and the small actions (copy, quit iCUE).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

/* ------------------------------------------------------------------ profile name box */
static LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_RETURN) { PostMessageW(g_hwnd, WM_X_EDIT, 1, 0); return 0; }
        if (wp == VK_ESCAPE) { PostMessageW(g_hwnd, WM_X_EDIT, 0, 0); return 0; }
        break;
    case WM_CHAR:
        if (wp == '\r' || wp == 27) return 0;
        break;
    case WM_KILLFOCUS:
        PostMessageW(g_hwnd, WM_X_EDIT, 1, 0);
        break;
    }
    return CallWindowProcW(g_editOld, h, msg, wp, lp);
}

static void regStr(const wchar_t *name, wchar_t *out, int n, const wchar_t *set)
{
    HKEY k;
    if (set) {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
        RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)set, (DWORD)((wcslen(set) + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
        return;
    }
    out[0] = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    DWORD type, sz = (DWORD)(n * sizeof(wchar_t));
    if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)out, &sz) != ERROR_SUCCESS || type != REG_SZ) out[0] = 0;
    out[n - 1] = 0;
    RegCloseKey(k);
}

static void openNameEditAt(int mode)
{
    if (g_edit) return;
    g_editMode = mode;
    float R = RCOL + COLW - 16;
    int x0 = (int)((R - 190) * S), x1 = (int)(R * S), y0 = (int)((SEC_Y - 1) * S), y1 = (int)((SEC_Y + 23) * S);
    if (mode == 1) { x0 = (int)((RCOL + 16) * S); x1 = (int)((RCOL + 16 + 220) * S); y0 = (int)((g_radEditY + 10) * S); y1 = (int)((g_radEditY + 36) * S); }
    g_edit = CreateWindowExW(0, L"EDIT", mode == 1 ? g_radName : curProf()->name, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                             x0, y0, x1 - x0, y1 - y0, g_hwnd, (HMENU)100, g_inst, NULL);
    if (!g_edit) return;
    SendMessageW(g_edit, WM_SETFONT, (WPARAM)uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD), 0);
    SendMessageW(g_edit, EM_SETLIMITTEXT, mode == 1 ? 46 : 30, 0);
    SendMessageW(g_edit, EM_SETSEL, 0, -1);
    g_editOld = (WNDPROC)SetWindowLongPtrW(g_edit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SetFocus(g_edit);
    redraw();
}

static void openNameEdit(void) { openNameEditAt(0); }

static void closeNameEdit(int commit)
{
    if (!g_edit) return;
    if (commit && g_editMode == 1) {                     /* the radiator fans' name: empty goes back to "Radiator fans" */
        wchar_t b[48];
        GetWindowTextW(g_edit, b, 48);
        lstrcpynW(g_radName, b, 48);
        regStr(L"RadName", NULL, 0, g_radName);
    } else if (commit) {
        wchar_t b[32];
        GetWindowTextW(g_edit, b, 32);
        if (b[0]) { lstrcpynW(curProf()->name, b, 32); changed(); }
    }
    g_editMode = 0;
    HWND e = g_edit;
    g_edit = NULL;
    DestroyWindow(e);
    redraw();
}

static void copySetup(HWND hwnd);
/* a small menu at the mouse: returns the picked index or -1 */
static int popupPick(HWND hwnd, const wchar_t *const *items, int n, int cur)
{
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < n; i++) AppendMenuW(m, MF_STRING | (i == cur ? MF_CHECKED : 0), 100 + i, items[i]);
    int c = TrackMenuOD(m, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
    return c >= 100 && c < 100 + n ? c - 100 : -1;
}

static void profileMenu(HWND hwnd)
{
    POINT pt = { (LONG)((RCOL + COLW - 16) * S), (LONG)((SEC_Y + 28) * S) };
    ClientToScreen(hwnd, &pt);
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < g_set.nprof; i++)
        AppendMenuW(m, MF_STRING | (i == g_set.active ? MF_CHECKED : 0), 100 + i, g_set.prof[i].name);
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING | (g_set.nprof >= LK_MAXPROF ? MF_GRAYED : 0), 1, L"New profile (copy of this one)");
    AppendMenuW(m, MF_STRING, 2, L"Rename\x2026");
    AppendMenuW(m, MF_STRING | (g_set.nprof <= 1 ? MF_GRAYED : 0), 3, L"Delete");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 4, L"Restore the built-in profiles");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 5, L"Copy setup (to share or keep)");
    int cmd = TrackMenuOD(m, TPM_RETURNCMD | TPM_RIGHTALIGN, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
    if (cmd >= 100 && cmd < 100 + g_set.nprof) { g_set.active = (unsigned char)(cmd - 100); changed(); }
    else if (cmd == 1 && g_set.nprof < LK_MAXPROF) {
        Profile np = *curProf();
        wsprintfW(np.name, L"Profile %d", g_set.nprof + 1);
        g_set.prof[g_set.nprof] = np;
        g_set.active = g_set.nprof++;
        changed();
        openNameEdit();
    } else if (cmd == 2) openNameEdit();
    else if (cmd == 5) copySetup(hwnd);
    else if (cmd == 3 && g_set.nprof > 1) {
        wchar_t q[96];
        StringCchPrintfW(q, ARRAYSIZE(q), L"Delete the profile \"%ls\"?", curProf()->name);
        if (MessageBoxW(hwnd, q, L"Flux", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
            for (int i = g_set.active; i < g_set.nprof - 1; i++) g_set.prof[i] = g_set.prof[i + 1];
            g_set.nprof--;
            if (g_set.active >= g_set.nprof) g_set.active = g_set.nprof - 1;
            changed();
        }
    } else if (cmd == 4) {
        Settings d;
        lkDefaults(&d);
        for (int i = 0; i < d.nprof; i++) {
            int found = -1;
            for (int j = 0; j < g_set.nprof; j++) if (!lstrcmpW(g_set.prof[j].name, d.prof[i].name)) found = j;
            if (found >= 0) g_set.prof[found] = d.prof[i];
            else if (g_set.nprof < LK_MAXPROF) g_set.prof[g_set.nprof++] = d.prof[i];
        }
        changed();
    }
}

/* ------------------------------------------------------------------ actions */
/* ---- the colour picker: an in-app popup (saturation / brightness square, hue bar, hex, presets), live on the AIO */
#define PK_W 300
#define PK_H 352
static HWND g_pk, g_pkHex;
static float g_pkH, g_pkS, g_pkV;
static unsigned g_pkOrig, *g_pkDst;
static int g_pkDrag, g_pkHexBusy;

static unsigned hsv2rgb(float h, float s, float v)
{
    float r, g, b, c = v * s, x = c * (1 - fabsf(fmodf(h / 60.0f, 2) - 1)), mm = v - c;
    if (h < 60) { r = c; g = x; b = 0; } else if (h < 120) { r = x; g = c; b = 0; } else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; } else if (h < 300) { r = x; g = 0; b = c; } else { r = c; g = 0; b = x; }
    return (unsigned)((r + mm) * 255 + 0.5f) << 16 | (unsigned)((g + mm) * 255 + 0.5f) << 8 | (unsigned)((b + mm) * 255 + 0.5f);
}

static void rgb2hsv(unsigned c, float *h, float *s, float *v)
{
    float r = ((c >> 16) & 0xFF) / 255.0f, g = ((c >> 8) & 0xFF) / 255.0f, b = (c & 0xFF) / 255.0f;
    float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) return;                              /* grey: keep the hue as it was */
    float hh = mx == r ? fmodf((g - b) / d, 6) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
    hh *= 60;
    if (hh < 0) hh += 360;
    *h = hh;
}

static void pkSet(int fromHex)
{
    unsigned c = hsv2rgb(g_pkH, g_pkS, g_pkV);
    if (g_pkDst && *g_pkDst != c) { *g_pkDst = c; changed(); }   /* live on the AIO */
    if (!fromHex && g_pkHex) {
        wchar_t b[16];
        wsprintfW(b, L"#%06X", c);
        g_pkHexBusy = 1;
        SetWindowTextW(g_pkHex, b);
        g_pkHexBusy = 0;
    }
    if (g_pk) InvalidateRect(g_pk, NULL, FALSE);
}

static void pkClose(int keep)
{
    if (!keep && g_pkDst && *g_pkDst != g_pkOrig) { *g_pkDst = g_pkOrig; changed(); }
    g_pkDst = NULL;
    if (g_pk) { HWND h = g_pk; g_pk = NULL; g_pkHex = NULL; DestroyWindow(h); }
    redraw();
}

static const unsigned PK_SW[8] = { 0xFFFFFF, 0xFF2D2D, 0xFF8A00, 0xFFD400, 0x30D158, 0x00D4FF, 0x2F6BFF, 0xA855F7 };
#define PK_SV_Y 16
#define PK_SV_H 168
#define PK_HUE_Y 198
#define PK_ROW_Y 228
#define PK_SW_Y 280
#define PK_BTN_Y 312

static void pkPaint(void)
{
    float x0 = 16, w = PK_W - 32;
    fillRR(0, 0, PK_W, PK_H, 0, GROUP_SOLID());
    /* saturation (left to right) and brightness (top to bottom) for the hue */
    fillRR(x0, PK_SV_Y, w, PK_SV_H, 10, ARGBC(hsv2rgb(g_pkH, 1, 1)));
    {
        GpPath *p = rrPath(x0, PK_SV_Y, w, PK_SV_H, 10);
        GpLineGradient *lb = NULL;
        PointF a = { x0 * S - 1, 0 }, b = { (x0 + w) * S + 1, 0 };
        GdipCreateLineBrush(&a, &b, 0xFFFFFFFF, 0x00FFFFFF, WrapModeTileFlipX, &lb);
        GdipFillPath(G, (GpBrush *)lb, p);
        GdipDeleteBrush((GpBrush *)lb);
        PointF c1 = { 0, PK_SV_Y * S - 1 }, c2 = { 0, (PK_SV_Y + PK_SV_H) * S + 1 };
        GdipCreateLineBrush(&c1, &c2, 0x00000000, 0xFF000000, WrapModeTileFlipX, &lb);
        GdipFillPath(G, (GpBrush *)lb, p);
        GdipDeleteBrush((GpBrush *)lb);
        GdipDeletePath(p);
    }
    unsigned cur = hsv2rgb(g_pkH, g_pkS, g_pkV);
    float kx = x0 + w * g_pkS, ky = PK_SV_Y + PK_SV_H * (1 - g_pkV);
    circle(kx, ky, 9, 0x40000000);
    circle(kx, ky, 8, ARGBC(0xFFFFFF));
    circle(kx, ky, 5.5f, ARGBC(cur));
    /* hue */
    static const unsigned hue[7] = { 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFF0000 };
    gradientPill(x0, PK_HUE_Y, w, 14, hue, 7, 0xFF);
    float hx = x0 + w * g_pkH / 360.0f, hy = PK_HUE_Y + 7;
    circle(hx, hy, 10, 0x40000000);
    circle(hx, hy, 9, ARGBC(0xFFFFFF));
    circle(hx, hy, 6.5f, ARGBC(hsv2rgb(g_pkH, 1, 1)));
    /* preview; the hex box is a child EDIT next to it */
    fillRR(x0, PK_ROW_Y, 40, 36, 9, ARGBC(cur));
    strokeRR(x0 + 0.25f, PK_ROW_Y + 0.25f, 39.5f, 35.5f, 9, 0.5f, T.line);
    fillRR(x0 + 50, PK_ROW_Y, w - 50, 36, 8, T.track);
    /* presets */
    for (int i = 0; i < 8; i++) {
        float cx = x0 + 12 + i * (w - 24) / 7.0f, cy = PK_SW_Y + 4;
        circle(cx, cy, 12, ARGBC(PK_SW[i]));
        if (PK_SW[i] == cur) ring(cx, cy, 15, 1.6f, T.text);
    }
    /* Cancel / Done */
    fillRR(PK_W - 16 - 76 - 8 - 76, PK_BTN_Y, 76, 28, 8, T.track);
    text(L"Cancel", PK_W - 16 - 76 - 8 - 76, PK_BTN_Y, 76, 28, 12.5f, 0, T.text, 1);
    segRaised(PK_W - 16 - 76, PK_BTN_Y, 76, 28);
    text(L"Done", PK_W - 16 - 76, PK_BTN_Y, 76, 28, 12.5f, 1, T.text, 1);
}

static void pkMouse(float x, float y, int down)
{
    float x0 = 16, w = PK_W - 32;
    if (down) {
        g_pkDrag = 0;
        if (x >= x0 - 4 && x <= x0 + w + 4 && y >= PK_SV_Y - 4 && y <= PK_SV_Y + PK_SV_H + 4) g_pkDrag = 1;
        else if (x >= x0 - 8 && x <= x0 + w + 8 && y >= PK_HUE_Y - 8 && y <= PK_HUE_Y + 22) g_pkDrag = 2;
        else if (y >= PK_SW_Y - 12 && y <= PK_SW_Y + 20) {
            for (int i = 0; i < 8; i++) {
                float cx = x0 + 12 + i * (w - 24) / 7.0f;
                if (fabsf(x - cx) <= 13) { rgb2hsv(PK_SW[i], &g_pkH, &g_pkS, &g_pkV); pkSet(0); }
            }
            return;
        } else if (y >= PK_BTN_Y && y <= PK_BTN_Y + 28) {
            if (x >= PK_W - 16 - 76) pkClose(1);
            else if (x >= PK_W - 16 - 76 - 8 - 76) pkClose(0);
            return;
        }
        if (g_pkDrag) SetCapture(g_pk);
    }
    if (g_pkDrag == 1) {
        float s = (x - x0) / w, v = 1 - (y - PK_SV_Y) / PK_SV_H;
        g_pkS = s < 0 ? 0 : s > 1 ? 1 : s;
        g_pkV = v < 0 ? 0 : v > 1 ? 1 : v;
        pkSet(0);
    } else if (g_pkDrag == 2) {
        float hh = (x - x0) / w * 360;
        g_pkH = hh < 0 ? 0 : hh > 359.9f ? 359.9f : hh;
        pkSet(0);
    }
}

static LRESULT CALLBACK PickProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HDC mdc = CreateCompatibleDC(dc);
        HBITMAP bm = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mdc, bm);
        GpGraphics *keep = G;
        GdipCreateFromHDC(mdc, &G);
        GdipSetSmoothingMode(G, SmoothingModeAntiAlias);
        GdipSetPixelOffsetMode(G, PixelOffsetModeHalf);
        pkPaint();
        GdipDeleteGraphics(G);
        G = keep;
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mdc, 0, 0, SRCCOPY);
        SelectObject(mdc, old);
        DeleteObject(bm);
        DeleteDC(mdc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: pkMouse(GET_X_LPARAM(lp) / S, GET_Y_LPARAM(lp) / S, 1); return 0;
    case WM_MOUSEMOVE: if (g_pkDrag) pkMouse(GET_X_LPARAM(lp) / S, GET_Y_LPARAM(lp) / S, 0); return 0;
    case WM_LBUTTONUP: if (g_pkDrag) { g_pkDrag = 0; ReleaseCapture(); } return 0;
    case WM_CAPTURECHANGED: g_pkDrag = 0; return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) pkClose(0);
        else if (wp == VK_RETURN) pkClose(1);
        return 0;
    case WM_COMMAND:
        if ((HWND)lp == g_pkHex && HIWORD(wp) == EN_CHANGE && !g_pkHexBusy) {
            wchar_t b[16];
            GetWindowTextW(g_pkHex, b, 16);
            const wchar_t *p = b[0] == L'#' ? b + 1 : b;
            unsigned v = 0;
            int n = 0;
            for (; p[n]; n++) {
                wchar_t ch = p[n];
                int d = ch >= L'0' && ch <= L'9' ? ch - L'0' : ch >= L'a' && ch <= L'f' ? ch - L'a' + 10 : ch >= L'A' && ch <= L'F' ? ch - L'A' + 10 : -1;
                if (d < 0) { n = -1; break; }
                v = v << 4 | (unsigned)d;
            }
            if (n == 6) { rgb2hsv(v, &g_pkH, &g_pkS, &g_pkV); pkSet(1); }
        }
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, T.textRGB);
        SetBkColor(dc, T.trackRGB);
        return (LRESULT)g_cellBrush;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && g_pk && !g_pkDrag) PostMessageW(h, WM_CLOSE, 0, 0);   /* a click elsewhere keeps the colour */
        return 0;
    case WM_CLOSE: if (g_pk) pkClose(1); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static LRESULT CALLBACK PickHexProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && (wp == VK_RETURN || wp == VK_ESCAPE)) { PostMessageW(GetParent(h), WM_KEYDOWN, wp, 0); return 0; }
    if (msg == WM_CHAR && (wp == '\r' || wp == 27)) return 0;
    return CallWindowProcW((WNDPROC)GetPropW(h, L"old"), h, msg, wp, lp);
}

static void openPicker(HWND owner, unsigned *dst)
{
    if (g_pk) pkClose(1);
    static int reg;
    if (!reg) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = PickProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"PanelPicker";
        wc.style = CS_DROPSHADOW;
        RegisterClassExW(&wc);
        reg = 1;
    }
    g_pkDst = dst;
    g_pkOrig = *dst;
    g_pkH = 0; g_pkS = 0; g_pkV = 1;
    rgb2hsv(*dst, &g_pkH, &g_pkS, &g_pkV);
    POINT pt;
    GetCursorPos(&pt);
    int w = (int)(PK_W * S + 0.5f), h = (int)(PK_H * S + 0.5f);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(mon, &mi);
    int x = pt.x - w / 2, y = pt.y + (int)(18 * S);
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
    if (y + h > mi.rcWork.bottom) y = pt.y - h - (int)(18 * S);
    g_pk = CreateWindowExW(WS_EX_TOOLWINDOW, L"PanelPicker", L"Color", WS_POPUP, x, y, w, h, owner, NULL, g_inst, NULL);
    if (!g_pk) { g_pkDst = NULL; return; }
    DWORD corner = 2;
    DwmSetWindowAttribute(g_pk, 33, &corner, sizeof corner);   /* rounded corners on Windows 11 */
    COLORREF border = T.borderRGB;
    DwmSetWindowAttribute(g_pk, 34, &border, sizeof border);
    float x0 = 16, wf = PK_W - 32;
    g_pkHex = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                              (int)((x0 + 62) * S), (int)((PK_ROW_Y + 9) * S), (int)((wf - 74) * S), (int)(19 * S), g_pk, NULL, g_inst, NULL);
    SendMessageW(g_pkHex, WM_SETFONT, (WPARAM)uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD), 0);
    SendMessageW(g_pkHex, EM_SETLIMITTEXT, 7, 0);
    SetPropW(g_pkHex, L"old", (HANDLE)SetWindowLongPtrW(g_pkHex, GWLP_WNDPROC, (LONG_PTR)PickHexProc));
    pkSet(0);
    ShowWindow(g_pk, SW_SHOW);
    SetForegroundWindow(g_pk);
}

static void pickCustomColor(HWND hwnd)
{
    Light *L = curLight();
    openPicker(hwnd, g_slot ? &L->color2 : &L->color);
}

static BOOL CALLBACK closeIcueWnd(HWND h, LPARAM lp)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    const DWORD *pids = (const DWORD *)lp;
    for (int i = 1; i <= (int)pids[0]; i++) if (pids[i] == pid) PostMessageW(h, WM_CLOSE, 0, 0);
    return TRUE;
}

static int icuePids(DWORD *pids, int cap)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int n = 0;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && n < cap; ok = Process32NextW(snap, &pe))
        if (!lstrcmpiW(pe.szExeFile, L"iCUE.exe") || !lstrcmpiW(pe.szExeFile, L"iCUEDevicePluginHost.exe"))
            pids[n++] = pe.th32ProcessID;
    CloseHandle(snap);
    return n;
}

/* ask iCUE to close, give it a few seconds, and only then end what is left */
static DWORD WINAPI quitIcueThread(LPVOID unused)
{
    (void)unused;
    DWORD pids[33];
    pids[0] = (DWORD)icuePids(pids + 1, 32);
    if (!pids[0]) return 0;
    EnumWindows(closeIcueWnd, (LPARAM)pids);
    for (int i = 0; i < 30; i++) {
        Sleep(200);
        DWORD left[32];
        if (!icuePids(left, 32)) return 0;
    }
    DWORD left[32];
    int n = icuePids(left, 32);
    for (int i = 0; i < n; i++) {
        HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, left[i]);
        if (p) { TerminateProcess(p, 0); CloseHandle(p); }
    }
    return 0;
}

static void quitIcue(void) { CloseHandle(CreateThread(NULL, 0, quitIcueThread, NULL, 0, NULL)); }

static void dragPoint(int i, float x, float y)
{
    Curve *c = curCurve();
    if (i < 0 || i >= c->n) return;
    int mn = curMin();
    int v = (int)((PY1 - y) / (PY1 - PY0) * 100 + 0.5f);
    if (v < mn) v = mn;
    if (v > 100) v = 100;
    int t = (int)floorf(x2t(x) + 0.5f);
    int lo = i > 0 ? c->x[i - 1] + 1 : rangeLo(), hi = i < c->n - 1 ? c->x[i + 1] - 1 : rangeHi();
    if (t < lo) t = lo;
    if (t > hi) t = hi;
    if (c->y[i] != v || c->x[i] != t) { c->y[i] = (unsigned char)v; c->x[i] = (unsigned char)t; changed(); }
}

/* which: 1 brightness (snaps to 5%), 2 speed */
/* ---- typed RPM targets */
static int rpmNow(int t)
{
    if (t == FT_AIO) {
        int tr[2] = { -1, -1 }, tp[2], n = titanFans(tr, tp);
        if (n == 2 && tr[0] >= 0 && tr[1] >= 0) return (tr[0] + tr[1]) / 2;
        return n >= 1 ? tr[0] : -1;
    }
    const FanView *v = fanView();
    if (t == FT_GPU) return v->gpuOk ? v->gRpm : -1;
    int ch = boardCh(t);
    return v->nch > ch ? v->ch[ch].rpm : -1;
}

static int pctNow(int t)
{
    if (t == FT_AIO) return g_st.state == LK_OK ? g_st.fanPct : -1;
    const FanView *v = fanView();
    if (v->outPct[t] >= 0) return v->outPct[t];
    if (t == FT_GPU) return v->gPct;
    int ch = boardCh(t);
    return v->nch > ch && v->ch[ch].pwm >= 0 ? (v->ch[ch].pwm * 100 + 127) / 255 : -1;
}

static int manNow(int t) { return t == FT_AIO ? (g_st.state == LK_OK ? g_st.fanManual : -1) : fanView()->manual[t]; }

static void rpmCmd(int t, int p)
{
    if (p < 0) p = 0;
    if (p > 100) p = 100;
    g_rpmCmd[t] = p;
    g_rpmAt[t] = GetTickCount64();
    if (t == FT_AIO) lkSetFanManual(p); else fanSetManual(t, p);
}

static void rpmStop(int t) { if (t >= 0 && t <= FAN_NT) g_rpmTgt[t] = 0; }

static void rpmStart(int t, int target)
{
    if (target < 200) target = 200;
    int r = rpmNow(t), p = pctNow(t);
    if (p < 0) p = 50;
    /* RPM is only roughly proportional to the duty, so the first move goes 70% of the way (better short than over),
     * and later steps use the slope measured between the settled points (secant) */
    int guess = r > 100 ? (int)(p + ((double)p * target / r - p) * 0.7 + 0.5) : p;
    g_rpmP0[t] = p; g_rpmR0[t] = r;
    g_rpmTgt[t] = target;
    rpmCmd(t, guess);
    logAdd(LG_INFO, L"%ls: target %d RPM (now %d RPM at %d%%, starting at %d%%)",
           t == FT_AIO ? L"AIO Fans" : t == FT_GPU ? L"GPU Fan" : g_fcfg.c[t].name, target, r, p, g_rpmCmd[t]);
}

/* every second: let the fans settle 2.5 s after each change, then step the duty toward the target. The safety limits stay
 * where they are: fans.c / link.c end a manual setting by themselves when it gets hot, and that ends the target too. */
static void rpmTick(void)
{
    ULONGLONG now = GetTickCount64();
    for (int t = 0; t <= FAN_NT; t++) {
        if (g_rpmTgt[t] <= 0) continue;
        if (now - g_rpmAt[t] < 3000) continue;
        if (manNow(t) < 0) { g_rpmTgt[t] = 0; redraw(); continue; }        /* ended elsewhere (Auto, heat, Panel stopped) */
        int r = rpmNow(t), tg = g_rpmTgt[t], c = g_rpmCmd[t];
        if (r <= 0) { if (c < 100) rpmCmd(t, c + 5); continue; }           /* stopped: more until it turns */
        int err = tg - r, band = tg * 3 / 100;
        if (band < 20) band = 20;
        if (err <= band && err >= -band) continue;
        double want;
        if (g_rpmR0[t] > 0 && c != g_rpmP0[t] && abs(r - g_rpmR0[t]) >= 30) {
            double slope = (double)(r - g_rpmR0[t]) / (c - g_rpmP0[t]);   /* RPM per % here */
            want = slope > 1 ? err / slope * 0.85 : (double)c * err / r * 0.6;
        } else want = (double)c * err / r * 0.6;
        g_rpmP0[t] = c; g_rpmR0[t] = r;
        int step = (int)(want + (err > 0 ? 0.5 : -0.5));
        if (step > 10) step = 10;
        if (step < -10) step = -10;
        if (!step) step = err > 0 ? 1 : -1;
        if ((c == 0 && step < 0) || (c == 100 && step > 0)) continue;      /* as far as it goes (or the curve is higher) */
        rpmCmd(t, c + step);
        redraw();
    }
}

static LRESULT CALLBACK RpmEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_RETURN) { PostMessageW(g_hwnd, WM_X_RPM, 1, 0); return 0; }
        if (wp == VK_ESCAPE) { PostMessageW(g_hwnd, WM_X_RPM, 0, 0); return 0; }
        break;
    case WM_CHAR:
        if (wp == '\r' || wp == 27) return 0;
        break;
    case WM_KILLFOCUS:
        PostMessageW(g_hwnd, WM_X_RPM, 1, 0);
        break;
    }
    return CallWindowProcW(g_rpmEditOld, h, msg, wp, lp);
}

static void openRpmEdit(int t)
{
    if (g_rpmEdit || t < 0 || t > FAN_NT) return;
    float *b = g_rpmBox[t];
    float x0 = b[2] - 86;
    wchar_t init[16] = L"";
    int r = g_rpmTgt[t] > 0 ? g_rpmTgt[t] : rpmNow(t);
    if (r > 0) wsprintfW(init, L"%d", r);
    g_rpmEdit = CreateWindowExW(0, L"EDIT", init, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL,
                                (int)(x0 * S), (int)(b[1] * S), (int)((b[2] - x0) * S), (int)((b[3] - b[1]) * S), g_hwnd, (HMENU)101, g_inst, NULL);
    if (!g_rpmEdit) return;
    g_rpmEditT = t;
    SendMessageW(g_rpmEdit, WM_SETFONT, (WPARAM)uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD), 0);
    SendMessageW(g_rpmEdit, EM_SETLIMITTEXT, 4, 0);
    SendMessageW(g_rpmEdit, EM_SETSEL, 0, -1);
    g_rpmEditOld = (WNDPROC)SetWindowLongPtrW(g_rpmEdit, GWLP_WNDPROC, (LONG_PTR)RpmEditProc);
    SetFocus(g_rpmEdit);
    redraw();
}

/* a simulator field: an edit box over it; Enter / leaving keeps the number (empty: blank) */
static void openSimEdit(int i)
{
    if (g_rpmEdit || i < 0 || i > 1) return;
    float *b = g_simBox[i];
    wchar_t init[16] = L"";
    if (g_simVal[i] >= 0) wsprintfW(init, L"%d", g_simVal[i]);
    g_rpmEdit = CreateWindowExW(0, L"EDIT", init, WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
                                (int)((b[0] + 8) * S), (int)((b[1] + 6) * S), (int)((b[2] - b[0] - 36) * S), (int)((b[3] - b[1] - 12) * S),
                                g_hwnd, (HMENU)102, g_inst, NULL);
    if (!g_rpmEdit) return;
    g_rpmEditT = 100 + i;
    SendMessageW(g_rpmEdit, WM_SETFONT, (WPARAM)uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD), 0);
    SendMessageW(g_rpmEdit, EM_SETLIMITTEXT, 3, 0);
    SendMessageW(g_rpmEdit, EM_SETSEL, 0, -1);
    g_rpmEditOld = (WNDPROC)SetWindowLongPtrW(g_rpmEdit, GWLP_WNDPROC, (LONG_PTR)RpmEditProc);
    SetFocus(g_rpmEdit);
    redraw();
}

static void closeRpmEdit(int commit)
{
    if (!g_rpmEdit) return;
    int t = g_rpmEditT;
    if (t >= 100) {                                      /* a simulator field */
        if (commit) {
            wchar_t b[8];
            GetWindowTextW(g_rpmEdit, b, 8);
            int v = b[0] ? _wtoi(b) : -1, i = t - 100, lo = i ? 20 : 25, hi = i ? 60 : 100;
            if (v >= 0 && v < lo) v = lo;
            if (v > hi) v = hi;
            g_simVal[i] = v;
        }
        HWND e = g_rpmEdit;
        g_rpmEdit = NULL;
        g_rpmEditT = -1;
        DestroyWindow(e);
        SetFocus(g_hwnd);
        redraw();
        return;
    }
    if (commit) {
        wchar_t b[8];
        GetWindowTextW(g_rpmEdit, b, 8);
        int v = _wtoi(b);
        if (v > 3000) {                                  /* more than any of these fans can do: simply full speed */
            g_fmanDrag = -1; rpmStop(t); rpmCmd(t, 100);
            logAdd(LG_INFO, L"Typed %d RPM: more than the fans can do, set to 100%%", v);
        } else if (v > 0) { g_fmanDrag = -1; rpmStart(t, v); }
    }
    HWND e = g_rpmEdit;
    g_rpmEdit = NULL;
    g_rpmEditT = -1;
    DestroyWindow(e);
    SetFocus(g_hwnd);
    redraw();
}

static void setSlider(int which, float x)
{
    if (which == 3 || which == 6 || which == 7 || which == 8) {   /* Fans tab: Top Intake / GPU Fan / AIO Fans / Radiator Fans */
        int t = which == 6 ? FT_GPU : which == 7 ? FT_AIO : which == 8 ? FT_CPU : FT_CHASSIS;
        int p = g_fsx1[t] > g_fsx0[t] ? (int)((x - g_fsx0[t]) / (g_fsx1[t] - g_fsx0[t]) * 100 + 0.5f) : 0;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        g_fmanT = t;
        if (p != g_fmanDrag) { g_fmanDrag = p; if (t == FT_AIO) lkSetFanManual(p); else fanSetManual(t, p); }
        g_fmanAt = GetTickCount();
        redraw();
        return;
    }
    float sx0 = LCOL + 16 + 100, sx1 = LCOL + COLW - 16 - 64;
    int v = (int)((x - sx0) / (sx1 - sx0) * 100 + 0.5f);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    Light *L = curLight();
    if (which == 1) {
        v = (v + 2) / 5 * 5;
        if (L->bright != v) { L->bright = (unsigned char)v; changed(); }
    } else {
        if (v > 46 && v < 54) v = 50;                     /* a gentle snap to "normal" */
        if (L->speed != v) { L->speed = (unsigned char)v; changed(); }
    }
}

/* copy Unicode text to the clipboard and flash "Copied" on the diagnostics / setup buttons */
static void copyWide(HWND hwnd, const wchar_t *text)
{
    if (!text || !OpenClipboard(hwnd)) return;
    EmptyClipboard();
    size_t bytes = (lstrlenW(text) + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *dst = g ? GlobalLock(g) : NULL;
    if (dst) {
        memcpy(dst, text, bytes);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    } else if (g) GlobalFree(g);
    CloseClipboard();
    g_copiedAt = GetTickCount();
    if (!g_copiedAt) g_copiedAt = 1;
    SetTimer(hwnd, TIMER_COPY, 1700, NULL);
    redraw();
}

/* everything about the current setup as text, to paste into a chat */
static void copySetup(HWND hwnd)
{
    static wchar_t s[6000];
    wchar_t t1[16], t2[16];
    int n = 0;
    const Profile *p = curProf();
    const wchar_t *sens = p->sensor == SENS_CPU ? L"CPU" : L"liquid";
#define ADD(...) do { if (n < 5999) { int k_ = swprintf(s + n, 6000 - n, __VA_ARGS__); if (k_ > 0) n += k_; else { n = 5999; s[n] = 0; } } } while (0)
    ADD(L"Flux \x2014 current setup\r\n");
    ADD(L"Cooler: %ls (hub firmware %ls)\r\n", g_st.aioName[0] ? g_st.aioName : L"?", g_st.fw[0] ? g_st.fw : L"?");
    ADD(L"Profile: %ls \x2014 curves follow the %ls temperature\r\n\r\n", p->name, sens);
    {
        static const wchar_t *mn[4] = { L"Curve (below)", L"Quiet", L"Balanced", L"Extreme" };
        int pmode = p->pumpMode <= 3 ? p->pumpMode : 0;
        if (pmode) ADD(L"Pump mode: %ls \x2014 fixed %d%%\r\n\r\n", mn[pmode], LK_PUMP_FIXED[pmode]);
        else ADD(L"Pump mode: Curve\r\n\r\n");
    }
    for (int k = 0; k < 2; k++) {
        const Curve *c = k ? &p->pump : &p->fan;
        if (k && p->pumpMode) continue;
        ADD(L"%ls curve (%ls \x00B0" L"C \x2192 %%):\r\n", k ? L"Pump" : L"Fans", sens);
        for (int i = 0; i < c->n; i++)
            ADD(L"  %ls%d\x00B0  %d%%\r\n", i == 0 ? L"up to " : i == c->n - 1 ? L"from " : L"", c->x[i], c->y[i]);
        ADD(L"\r\n");
    }
    fmtTemp(g_st.liquid, t1);
    fmtTemp(g_st.cpu, t2);
    ADD(L"Right now: liquid %ls, CPU %ls", t1, t2);
    if (g_st.state == LK_OK) ADD(L" \x2192 fans %d%%, pump %d%%", g_st.fanPct, g_st.pumpPct);
    ADD(L"\r\n");
    for (int i = 0; g_st.state == LK_OK && i < g_st.ndev; i++) {
        const LkDev *d = &g_st.dev[i];
        if (d->hasSpeed) ADD(L"  %ls: %d RPM (%d%%)\r\n", d->name, d->rpm, d->pct);
    }
    ADD(L"\r\nLimits: pump never below %d%%, fans never below %d%%, liquid at %d\x00B0 or more runs everything at 100%%. "
        L"Speed changes ramp up by 10%%/s and down by 3%%/s.\r\n", LK_PUMP_MIN, LK_FAN_MIN, LK_CRIT_LIQ);
#undef ADD
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    size_t bytes = (lstrlenW(s) + 1) * sizeof(wchar_t);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *dst = g ? GlobalLock(g) : NULL;
    if (dst) {
        memcpy(dst, s, bytes);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    } else if (g) GlobalFree(g);
    CloseClipboard();
    g_copiedAt = GetTickCount();
    if (!g_copiedAt) g_copiedAt = 1;
    SetTimer(hwnd, TIMER_COPY, 1700, NULL);
    redraw();
}
