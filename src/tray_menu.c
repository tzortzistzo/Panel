/* tray_menu.c - the tray icon and its menu, and the menus drawn by Flux (owner-drawn popups).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 4 as a pure move (no code changed). */

/* ------------------------------------------------------------------ tray */
static UINT g_wmTaskbarCreated;
static void logAdd(int lvl, const wchar_t *fmt, ...);
static void trayAdd(HWND hwnd)
{
    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_X_TRAY;
    g_nid.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                    GetSystemMetrics(SM_CYSMICON), 0);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    lstrcpyW(g_nid.szTip, L"Flux");
    g_trayOk = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    /* at sign-in Panel can start before the taskbar is ready and the add fails: TIMER_STATUS retries every second */
}

/* the taskbar was (re)created, or an earlier add failed: put the icon (back) */
static void trayEnsure(HWND hwnd)
{
    if (g_trayOk) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    if (!n.hWnd) { trayAdd(hwnd); return; }
    Shell_NotifyIconW(NIM_DELETE, &n);              /* a stale one from before an Explorer restart */
    g_trayOk = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
    if (g_trayOk) logAdd(LG_INFO, L"Tray icon added");
}

static void trayTip(void)
{
    wchar_t tip[128], l[16], c[16];
    fmtTemp(g_st.liquid, l);
    fmtTemp(g_st.cpu, c);
    if (g_st.state == LK_OK) swprintf(tip, 128, L"Flux\nLiquid %ls \x00B7 CPU %ls\n%ls", l, c, curProf()->name);
    else if (g_st.state == LK_ICUE) lstrcpyW(tip, L"Flux \x2014 paused, iCUE is running");
    else lstrcpyW(tip, L"Flux \x2014 hub not connected");
    if (lstrcmpW(tip, g_nid.szTip)) {
        lstrcpynW(g_nid.szTip, tip, 128);
        g_nid.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    }
}

/* 2.9.150: where the window was and how big (or maximized), kept between runs like any Windows program */
static void savePlace(HWND hwnd)
{
    if (!hwnd || IsIconic(hwnd) || !IsWindowVisible(hwnd)) return;
    WINDOWPLACEMENT wp;
    wp.length = sizeof wp;
    if (!GetWindowPlacement(hwnd, &wp)) return;
    LONG v[5] = { wp.rcNormalPosition.left, wp.rcNormalPosition.top, wp.rcNormalPosition.right, wp.rcNormalPosition.bottom, IsZoomed(hwnd) ? 1 : 0 };
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"WinPlace2", 0, REG_BINARY, (const BYTE *)v, sizeof v);
        RegCloseKey(k);
    }
}
static int g_placeMax;
static void loadPlace(HWND hwnd)
{
    LONG v[5];
    HKEY k; DWORD type, sz = sizeof v;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExW(k, L"WinPlace2", NULL, &type, (BYTE *)v, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof v;
        RegCloseKey(k);
    }
    if (!ok) return;
    RECT r = { v[0], v[1], v[2], v[3] };
    int mw, mh;
    minTrack(hwnd, &mw, &mh);
    if (r.right - r.left < mw || r.bottom - r.top < mh || r.right - r.left > 8000 || r.bottom - r.top > 5000) return;
    HMONITOR mon = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);   /* still on a screen that is there */
    if (!mon) return;
    WINDOWPLACEMENT wp;
    wp.length = sizeof wp;
    if (!GetWindowPlacement(hwnd, &wp)) return;
    wp.rcNormalPosition = r;
    wp.showCmd = SW_HIDE;                                /* placed, not shown: start-up decides that */
    wp.flags = 0;
    SetWindowPlacement(hwnd, &wp);
    g_placeMax = v[4] != 0;
}

static void showWin(HWND hwnd)
{
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd);
    SetTimer(hwnd, TIMER_PULSE, 40, NULL);
    relayout();
    redraw();
}

static void trayMenu(HWND hwnd)
{
    POINT pt;
    GetCursorPos(&pt);
    HMENU m = CreatePopupMenu(), pm = CreatePopupMenu();
    for (int i = 0; i < g_set.nprof; i++)
        AppendMenuW(pm, MF_STRING | (i == g_set.active ? MF_CHECKED : 0), 100 + i, g_set.prof[i].name);
    AppendMenuW(m, MF_STRING, 1, L"Open Flux");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)pm, L"Profile");
    AppendMenuW(m, MF_STRING | (g_autostart == 1 ? MF_CHECKED : 0), 2, L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 3, L"Exit");
    SetForegroundWindow(hwnd);
    int cmd = TrackMenuOD(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
    if (cmd == 1) showWin(hwnd);
    else if (cmd == 2) autostartAsync(g_autostart == 1 ? 2 : 1);
    else if (cmd == 3) DestroyWindow(hwnd);
    else if (cmd >= 100 && cmd < 100 + g_set.nprof) { g_set.active = (unsigned char)(cmd - 100); titanChanged(); }
}

/* ------------------------------------------------------------------ window procedure */

/* ------------------------------------------------------------------ menus (2.9.85): drawn by Panel, not the old Windows look.
 * Every item of a popup (and its submenus) is made owner-drawn just before it opens: the theme's card colour behind,
 * Manrope 13 px, 32 px rows with a rounded highlight, a check for the chosen item, a chevron for a submenu. */
#define MOD_N 128
static wchar_t g_modTxt[MOD_N][96];
static unsigned char g_modSub[MOD_N];
static int g_modN;
static HBRUSH g_modBrush;
static COLORREF g_modBrushC = (COLORREF)-1;
static COLORREF rgbOf(ARGB c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }

static void menuMakeOD(HMENU m)
{
    int n = GetMenuItemCount(m);
    for (int i = 0; i < n && g_modN < MOD_N; i++) {
        wchar_t buf[96] = L"";
        MENUITEMINFOW mi = { sizeof mi };
        mi.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_SUBMENU;
        mi.dwTypeData = buf; mi.cch = 96;
        if (!GetMenuItemInfoW(m, i, TRUE, &mi)) continue;
        if (mi.hSubMenu) menuMakeOD(mi.hSubMenu);
        int k = g_modN++;
        if (mi.fType & MFT_SEPARATOR) g_modTxt[k][0] = 0; else lstrcpynW(g_modTxt[k], buf, 96);
        g_modSub[k] = mi.hSubMenu != NULL;
        MENUITEMINFOW m2 = { sizeof m2 };
        m2.fMask = MIIM_FTYPE | MIIM_DATA;
        m2.fType = (mi.fType & MFT_SEPARATOR) | MFT_OWNERDRAW;
        m2.dwItemData = (ULONG_PTR)(k + 1);
        SetMenuItemInfoW(m, i, TRUE, &m2);
    }
    if (g_modBrushC != T.groupRGB) { if (g_modBrush) DeleteObject(g_modBrush); g_modBrush = CreateSolidBrush(T.groupRGB); g_modBrushC = T.groupRGB; }
    MENUINFO inf = { sizeof inf };
    inf.fMask = MIM_BACKGROUND;
    inf.hbrBack = g_modBrush;
    SetMenuInfo(m, &inf);
}

static int TrackMenuOD(HMENU m, UINT f, int x, int y, int r, HWND h, const RECT *rc)
{
    g_modN = 0;
    menuMakeOD(m);
    return TrackPopupMenu(m, f, x, y, r, h, rc);
}

static int menuMeasure(HWND hwnd, MEASUREITEMSTRUCT *mi)
{
    if (mi->CtlType != ODT_MENU) return 0;
    int k = (int)mi->itemData - 1;
    if (k < 0 || k >= MOD_N) return 0;
    if (!g_modTxt[k][0]) { mi->itemWidth = (UINT)(40 * S); mi->itemHeight = (UINT)(9 * S); return 1; }
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = SelectObject(dc, uiFont((int)(13.5f * S + 0.5f), FW_SEMIBOLD));
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(dc, g_modTxt[k], lstrlenW(g_modTxt[k]), &sz);
    SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    int w = sz.cx + (int)((34 + 22 + (g_modSub[k] ? 14 : 0)) * S) - GetSystemMetrics(SM_CXMENUCHECK);
    mi->itemWidth = (UINT)(w > (int)(120 * S) ? w : (int)(120 * S));
    mi->itemHeight = (UINT)(32 * S);
    return 1;
}

static int menuDraw(DRAWITEMSTRUCT *d)
{
    if (d->CtlType != ODT_MENU) return 0;
    int k = (int)d->itemData - 1;
    if (k < 0 || k >= MOD_N) return 0;
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    HBRUSH bg = CreateSolidBrush(T.groupRGB);
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    if (!g_modTxt[k][0]) {                               /* separator: a hairline */
        int my = (r.top + r.bottom) / 2;
        RECT l = { r.left + (LONG)(10 * S), my, r.right - (LONG)(10 * S), my + (S > 1.5f ? 2 : 1) };
        HBRUSH lb = CreateSolidBrush(rgbOf(T.line));
        FillRect(dc, &l, lb);
        DeleteObject(lb);
        return 1;
    }
    int dis = (d->itemState & (ODS_GRAYED | ODS_DISABLED)) != 0, sel = (d->itemState & ODS_SELECTED) && !dis;
    if (sel) {                                           /* the highlight: a rounded block inset from the edges */
        HBRUSH hb = CreateSolidBrush(rgbOf(T.hover));
        HGDIOBJ ob = SelectObject(dc, hb), op = SelectObject(dc, GetStockObject(NULL_PEN));
        int rr = (int)(8 * S);
        RoundRect(dc, r.left + (int)(5 * S), r.top + (int)(2 * S), r.right - (int)(5 * S) + 1, r.bottom - (int)(2 * S) + 1, rr, rr);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(hb);
    }
    if (d->itemState & ODS_CHECKED) {                    /* the chosen one: a check in the accent colour */
        HPEN pen = CreatePen(PS_SOLID, (int)(1.8f * S + 0.5f), rgbOf(C_ACCENT()));
        HGDIOBJ op = SelectObject(dc, pen);
        int cx = r.left + (int)(18 * S), cy = (r.top + r.bottom) / 2;
        MoveToEx(dc, cx - (int)(4.5f * S), cy, NULL);
        LineTo(dc, cx - (int)(1.5f * S), cy + (int)(3 * S));
        LineTo(dc, cx + (int)(4.5f * S), cy - (int)(3.5f * S));
        SelectObject(dc, op);
        DeleteObject(pen);
    }
    HGDIOBJ old = SelectObject(dc, uiFont((int)(13.5f * S + 0.5f), (d->itemState & ODS_CHECKED) ? FW_SEMIBOLD : FW_NORMAL));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, rgbOf(dis ? T.faint : T.text));
    RECT tr = { r.left + (int)(34 * S), r.top, r.right - (int)(14 * S), r.bottom };
    DrawTextW(dc, g_modTxt[k], -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
    if (g_modSub[k]) {                                   /* a submenu: our chevron, and no system arrow over it */
        HPEN pen = CreatePen(PS_SOLID, (int)(1.5f * S + 0.5f), rgbOf(T.sub));
        HGDIOBJ op = SelectObject(dc, pen);
        int cx = r.right - (int)(16 * S), cy = (r.top + r.bottom) / 2;
        MoveToEx(dc, cx - (int)(2 * S), cy - (int)(4 * S), NULL);
        LineTo(dc, cx + (int)(2 * S), cy);
        LineTo(dc, cx - (int)(2 * S), cy + (int)(4 * S) + 1);
        SelectObject(dc, op);
        DeleteObject(pen);
        ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
    }
    return 1;
}
