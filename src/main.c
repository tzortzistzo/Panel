/*
 * Panel - lighting, fan and pump curves for the Corsair iCUE LINK
 * TITAN AIO (and anything else on the iCUE LINK System Hub), without iCUE.
 *  - lighting per device (pump, fan 1, fan 2 ...) or one for all, 10 effects
 *  - fan and pump curves: drag on a graph or type them in a table
 *  - profiles, liquid or CPU temperature as the curve sensor
 *  - CPU temperature read directly through PawnIO (needs admin), with
 *    LibreHardwareMonitor's web server as a fallback
 *  - lives in the tray, starts with Windows through Task Scheduler
 */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stddef.h>
#include <strsafe.h>
#include "link.h"
#include "tune.h"
#include "fans.h"
#include "osd.h"
#include "update.h"
#include "pciwatch.h"
#include "faults.h"
#include "report.h"

#include "ui_theme.c"                                   /* the themes (1.1.24: moved out, unchanged) */

/* ------------------------------------------------------------------ layout (DIP) */
#define SIDE_W  (T.grid || T.oneline ? 0 : T.cards ? 220 : 176)  /* One line / Grid: tabs in the header; Cards: a wider rail */
#define WIN_W_BASE (880 + SIDE_W)  /* the smallest width the layout is drawn for */
#define COLW_BASE  413
/* 2.9.139: a normal window. Resizing gives the pages more room (wider columns, the footer at the bottom) instead of
 * zooming everything; the text size changes only with Ctrl + wheel / Ctrl +/- / Ctrl 0, like a browser */
static int g_winW = 880 + 176, g_colW = COLW_BASE;
#define WIN_W   g_winW
#define COLW    g_colW
#define RMARG   18                  /* right margin */
#define LCOL    (SIDE_W + 18)
#define RCOL    (LCOL + COLW + 18)
#define HY      16
#define HH      76
#define GRID_KPI 88                 /* Telemetry Grid: the strip of six live readings under the top bar */
#define CARDS_HERO 118              /* Sidebar Cards: three thermal cards under the page title */
#define SEC_Y   (T.grid ? 120 + GRID_KPI : T.cards ? 120 + CARDS_HERO : 120)
#define G_Y     (T.grid ? 148 + GRID_KPI : T.cards ? 148 + CARDS_HERO : 148)
#define ROW     48
#define FXROW   156
#define SEG_H   30
#define DROW    50
#define FROW_H  84                  /* a fan row on Fans & Temps (2.9.91) */

/* curve area (right column) */
#define GR_TOP  (G_Y + 3 * ROW)
#define GR_H    262
#define PX0     (RCOL + 16 + 34)
#define PX1     (RCOL + COLW - 22)
#define PY0     (GR_TOP + 30)                       /* room above for the caption (2.9.85: it sat on the 100% line) */
#define PY1     (GR_TOP + GR_H - 34)

/* table view */
#define TB_HEAD (GR_TOP + 8)
#define TB_ROW0 (GR_TOP + 38)
#define TB_RH   27
#define TB_AX   (RCOL + 16 + 76)
#define TB_BX   (TB_AX + 92 + 40)
#define TB_W    92
#define TB_BH   23

enum { H_NONE, H_TAB, H_EXITINFO, H_PUMPMODE, H_THEME, H_TARGET, H_FX, H_FX2, H_FX3, H_FX4, H_GROUP, H_SLOT, H_SWATCH, H_PALETTE, H_BRIGHT, H_SPEED, H_SYNC, H_PROFILE, H_COPY,
       H_SENSOR, H_VIEW, H_CURVE, H_POINT, H_GRAPH, H_ADDPT, H_DELPT, H_AUTOSTART, H_QUITICUE, H_CPUINFO, H_TCSAVE, H_TCCHECK, H_TCINFO, H_FCOPY,
       H_FMASTER, H_FEN, H_FCURVE, H_FSENSOR, H_FSTEP, H_FSLIDER, H_FAUTO, H_FRPM, H_FGQUIET, H_SENSORDD, H_PUMPDD, H_FADV, H_RGBON, H_GOCURVES, H_RADROW, H_VERINST, H_THEMESEG, H_SIZESEG,
       H_GTSTEP, H_GTSLIDER, H_GTAPPLY, H_GTRESET, H_GTCUR, H_GTSTART, H_GTCOPY, H_GTSLOT, H_GTSAVE, H_GTCLEAR, H_OSDON, H_OSDITEM, H_GTAUTO, H_RTSSSTART, H_GTLOCK, H_STATUS, H_LOGS, H_CVEDIT, H_CVREVERT, H_CVDONE, H_UPDATE, H_UPDCHECK, H_UPDLOCK, H_UPDVERS, H_LEDCAL, H_LEDCORR, H_REC, H_TESTCOPY, H_SIMBOX, H_SIMAPPLY, H_SIMRESET, H_LOGFULL, H_LOGFILT, H_FCHECK, H_FSOUND, H_FTEST, H_FACCEPT, H_HDR, H_AIOGONE, H_REPORT, H_LOGCLEAR };

#define WM_X_STATUS (WM_APP + 1)
#define WM_X_EDIT   (WM_APP + 2)
#define WM_X_TRAY   (WM_APP + 3)
#define WM_X_TABLE  (WM_APP + 4)
#define WM_X_AUTOST (WM_APP + 5)
#define WM_X_TUNE   (WM_APP + 7)
#define WM_X_FANS   (WM_APP + 8)
#define WM_X_GT     (WM_APP + 9)
#define WM_X_OSD    (WM_APP + 10)
#define WM_X_UPD    (WM_APP + 11)
#define WM_X_FAULT  (WM_APP + 42)        /* the fault watch (faults.c, 2.9.154) */
#define WM_X_LINK   (WM_APP + 41)        /* the drive-link watch: a fresh scan of the NVMe PCIe links (2.9.153) */
#define WM_X_EVT    (WM_APP + 40)        /* the hardware-event thread: a WHEA error or a display driver timeout (2.9.130) */
#define WM_X_RPM    (WM_APP + 12)
#define TIMER_PULSE 1
#define TIMER_SAVE  2
#define TIMER_COPY  3
#define TIMER_TCSAVED 4
#define TIMER_TCSIGNIN 5
#define TIMER_FSAVE 6
#define TIMER_RING 21                  /* 2.9.124: ~60 fps only while a fan ring moves */
#define TIMER_STATUS 7                 /* every second, window shown or not: status changes go to the log */

static const unsigned SWATCH[8] = { 0xFFFFFF, 0xFF2D2D, 0xFF8A00, 0xFFD400, 0x30D158, 0x00D4FF, 0x2F6BFF, 0xA855F7 };
static const wchar_t *FXNAME[FX_COUNT] = { L"Static", L"Breathe", L"Spinner", L"Gradient", L"Fade",
                                           L"Rainbow", L"Wave", L"Twinkle", L"Temp", L"Off",
                                           L"Fire", L"Aurora", L"Pulse", L"Police", L"Strobe", L"Radar" };
/* how the effects are laid out: four rows of four */
static const int FXORDER[FX_COUNT] = { FX_STATIC, FX_BREATHE, FX_SPINNER, FX_RADAR,
                                       FX_GRADIENT, FX_FADE, FX_RAINBOW, FX_WAVE,
                                       FX_TWINKLE, FX_FIRE, FX_AURORA, FX_PULSE,
                                       FX_POLICE, FX_STROBE, FX_TEMP, FX_OFF };

/* ------------------------------------------------------------------ state */
static HWND g_hwnd;
static HINSTANCE g_inst;
static const int kTabOrder[5] = { 0, 1, 3, 2, 4 };   /* tab position <-> g_tab (the map is its own inverse) */
static float S = 1.0f, g_dpiScale = 1.0f, g_zoom = 1.0f;   /* S = DPI scale x the user's window size */
static GpGraphics *G;
static int g_hot = H_NONE, g_hotSeg = -1;
static int g_winH = 660, g_winHBase = 660;
static float g_pulseX, g_pulseY;
static UINT g_msgShow;

static Settings g_set;
static int g_tab;                              /* 0 Titan, 1 Tune Checker, 2 Fans */
static int g_updNow;
static const int kCurveOrder[4] = { 2, 0, 1, 3 };   /* the curve tabs left to right: Front, Top, GPU, Pump (g_fcurve values) */                            /* "Check for updates" clicked: install what it finds at once */
static FanCfg g_fcfg;                          /* Fans tab: the two curves and the switches */
static int g_gpuQuiet;                          /* the GPU fan curve in use is the Quiet one; the other is kept in GpuCurveAlt */
static int g_cpuFansUi;                        /* fans on the board's CPU_FAN (the AIO hub has none): "Radiator Fans" */
static int g_fcurve;
static int g_freshInstall;                       /* 2.9.140: first start on this PC */
static int aioSel(void);                           /* curve shown in the Fans tab editor: FT_CHASSIS or FT_GPU */
static DWORD g_tcSavedAt;                      /* Tune Checker: "Saved" shown on the button */
static int g_tcSignIn;                         /* started at sign-in: show the window if the tuning changed */
static LkStatus g_st;
static int g_tgtCh[8], g_ntgt, g_tgtSel;      /* lighting targets: hub channels with LEDs */
static wchar_t g_tgtName[8][16];
static int g_slot;                             /* colour slot being edited: 0 or 1 */
static int g_view;                             /* curve: 0 graph, 1 table */
static int g_curveTab;                         /* 0 fans, 1 pump */
static int g_drag = -1, g_dragSlider;
static int g_autostart = -1;                   /* -1 unknown yet */
static DWORD g_copiedAt;
static NOTIFYICONDATAW g_nid;
typedef struct { int n; PciLink l[8]; } LinkScan;
static LinkScan g_links;                  /* the last scan (UI thread) */
static int g_linksAt;                     /* 0 before the first scan */
static int g_trayOk;

typedef struct { int id; float x, y, w, h; int n, val; } Zone;
static Zone g_z[96];
static int g_nz;

static HWND g_edit;                            /* profile name box */
static WNDPROC g_editOld;
static HBRUSH g_editBrush, g_cellBrush;

static HWND g_cell[LK_MAXPTS][2];              /* table boxes */
static WNDPROC g_cellOld;
static struct { int view, tab, active, n, sensor, dark, shown, gtab, fc, ed; float s; } g_tblSig = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0 };
/* curve editing: the curves are locked until "Edit curve"; Revert puts back the curve as it was at Edit */
static int g_cvEdit;
static Curve g_cvSnap;
static Curve *g_cvSnapPtr;

#define APP_KEY L"Software\\TitanControl"
#define RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#include "ui_draw.c"                                    /* shapes, fonts, text (1.1.24: moved out, unchanged) */

#include "settings.c"                                    /* step 3: moved out, unchanged */

/* ------------------------------------------------------------------ current selections */
static Light *curLight(void)
{
    if (g_set.sync || g_ntgt == 0) return &g_set.all;
    if (g_tgtSel >= g_ntgt) g_tgtSel = 0;
    if (g_tgtCh[g_tgtSel] < 0) return &g_set.fans;            /* the linked fans */
    return &g_set.ch[g_tgtCh[g_tgtSel]];
}

static int devIsFan(const LkDev *d) { return !d->isPump && d->type != 0x06 && d->hasSpeed; }
static Profile *curProf(void) { return &g_set.prof[g_set.active]; }
/* the curve editor serves the Titan tab and the Fans tab (g_tab == 2: the curve picked there) */
static int cpuSyncActive(void);
#define FC_PUMP 3                                 /* g_fcurve: the pump curve (the AIO profile's), after the three fan outputs */
/* 1: the Fans tab shows the AIO profile's fan curve (radiator fans synced, or the hub's own fans); 2: its pump curve */
static int aioSel(void)
{
    if (g_tab != 2) return 0;
    if (g_fcurve == FC_PUMP) return 2;
    if (g_fcurve == FT_CPU && (!g_cpuFansUi || cpuSyncActive())) return 1;
    return 0;
}
static Curve *curCurve(void) { if (aioSel()) return aioSel() == 2 ? &curProf()->pump : &curProf()->fan;
                               return g_tab == 2 ? &g_fcfg.c[g_fcurve].cv : g_curveTab ? &curProf()->pump : &curProf()->fan; }
static int curMin(void)
{
    if (aioSel() == 2) return LK_PUMP_MIN;
    if (aioSel() == 1) return g_cpuFansUi ? 20 : LK_FAN_MIN;
    if (g_tab == 2 && g_fcurve == FT_CPU) return 20;   /* the radiator fans never stop */
    if (g_tab == 2) { const FanView *v = fanView(); return g_fcurve == FT_GPU && v->gMax > v->gMin && v->gMin > 0 ? v->gMin : 0; }
    return g_curveTab ? LK_PUMP_MIN : LK_FAN_MIN;
}
static int pumpFixedShown(void) { return aioSel() == 2 && curProf()->pumpMode != PUMP_CURVE; }
static int rangeLo(void) { if (aioSel()) return LK_RANGE[curProf()->sensor][0];
                           return g_tab == 2 ? g_fcfg.c[g_fcurve].tMin : LK_RANGE[curProf()->sensor][0]; }
static int rangeHi(void) { if (aioSel()) return LK_RANGE[curProf()->sensor][1];
                           return g_tab == 2 ? g_fcfg.c[g_fcurve].tMax : LK_RANGE[curProf()->sensor][1]; }

static void buildTargets(void)
{
    int fans = 0;
    g_ntgt = 0;
    if (g_st.state != LK_OK) return;
    int fansAdded = 0;
    for (int i = 0; i < g_st.ndev && g_ntgt < 8; i++) {
        const LkDev *d = &g_st.dev[i];
        if (!d->leds) continue;
        if (g_set.linkFans && devIsFan(d)) {
            if (!fansAdded) { g_tgtCh[g_ntgt] = -1; lstrcpyW(g_tgtName[g_ntgt], L"Fans"); g_ntgt++; fansAdded = 1; }
            continue;
        }
        if (d->channel <= 0 || d->channel >= LK_MAXCH) continue;
        g_tgtCh[g_ntgt] = d->channel;
        if (d->isPump) lstrcpyW(g_tgtName[g_ntgt], L"Pump");
        else if (d->hasSpeed) wsprintfW(g_tgtName[g_ntgt], L"Fan %d", ++fans);
        else if (d->type == 0x06) lstrcpyW(g_tgtName[g_ntgt], L"Screen");
        else lstrcpynW(g_tgtName[g_ntgt], d->name, 16);
        g_ntgt++;
    }
}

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

/* ------------------------------------------------------------------ painting */
static int devRows(void) { return g_st.state == LK_OK && g_st.ndev > 0 ? g_st.ndev : 1; }
static int colorRows(void);
static int hubFanCount(void)                     /* fans on the iCUE LINK hub itself (0 once they moved to the board) */
{
    int n = 0;
    if (g_st.state == LK_OK) for (int i = 0; i < g_st.ndev; i++) if (devIsFan(&g_st.dev[i])) n++;
    return n;
}
static int devShown(void) { return g_st.state != LK_OK || hubFanCount() > 0 || g_st.ndev > 1; }   /* pump alone: no list */
static int lightOn(void) { return curLight()->fx != FX_OFF; }
static float lightH(void) { return lightOn() ? ROW + FXROW + (colorRows() + 2 + (hubFanCount() > 0)) * ROW : ROW; }
static float devTop(void) { return G_Y + lightH() + 22; }

static float fansBottomReserved(void);
static float tuneBottomReserved(void);
static float gpuBottomReserved(void);

/* a fixed client height for every tab: the tallest of Titan (current content), Tune Checker
 * (16 cores) and the Fans tab with space reserved for its cards and sensors, plus the footer.
 * Tab switches and appearing/hiding rows do not change the window; only a DPI change does. */
#define HRH_ 39
static int layoutHeight(void)
{
    float titanL = devTop() + 28 + devRows() * DROW;
    float titanR = GR_TOP + GR_H + 44 + 62;
    float titan = titanL > titanR ? titanL : titanR;
    float fans = fansBottomReserved();
    float tune = tuneBottomReserved();
    float gpu = gpuBottomReserved();
    float bottom = titan;
    if (gpu > bottom) bottom = gpu;
    if (fans > bottom) bottom = fans;
    if (tune > bottom) bottom = tune;
    float logs = G_Y + 15 * HRH_ + 30 + 37 + 34;            /* the Logs page: fifteen Health rows, the check (2.9.154) */
    if (logs > bottom) bottom = logs;
    float tests = G_Y + 3 * ROW + 68 + 66 + 16 * 25 + 4 * 8 + 14;   /* the Tests page (three tests) with two SSDs */
    if (tests > bottom) bottom = tests;
    float settings = G_Y + 3 * ROW + 22 + 28 + 5 * ROW;     /* Settings: Updates, then five earlier versions */
    if (G_Y + 7 * ROW > settings) settings = G_Y + 7 * ROW; /* General grew by the two-row Theme picker */
    if (settings > bottom) bottom = settings;
    return (int)(bottom + 14 + 46);
}

static const wchar_t *gtStatus(const GtView *v, ARGB *c);
static void paintGpuTune(void);

static int tabShown(int pos);
static void paintHeader(void)
{
    wchar_t sub[160], v[24];
    if (!T.cards) fillRR(LCOL, HY, WIN_W - LCOL - RMARG, HH, 14, T.group);
    /* the page's name; the navigation is on the left now */
    static const wchar_t *titles[8] = { L"AIO", L"Volts", L"Fans & Temps", L"GPU", L"Game Overlay", L"Settings", L"Tests", L"Logs" };   /* by g_tab */
    float after = LCOL + 20;
    text(titles[g_tab], after, HY + 12, 300, 30, 20, 1, T.text, 0);

    if (g_tab == 1) {
        const TcView *tv = tcView();
        if (!tv->ok) lstrcpyW(sub, L"Reading\x2026");
        else if (tv->tracked)
            swprintf(sub, 160, L"%ls \x00B7 checked %02d:%02d:%02d \x00B7 saved %d/%d %02d:%02d",
                     tv->bad ? L"Something changed" : L"All set", tv->at.wHour, tv->at.wMinute, tv->at.wSecond,
                     tv->savedWhen.wDay, tv->savedWhen.wMonth, tv->savedWhen.wHour, tv->savedWhen.wMinute);
        else swprintf(sub, 160, L"Not saved yet \x00B7 checked %02d:%02d:%02d", tv->at.wHour, tv->at.wMinute, tv->at.wSecond);
    } else if (g_tab == 3) {
        const GtView *gv = gtView();
        ARGB c;
        if (!gv->ok) lstrcpyW(sub, L"Reading\x2026");
        else swprintf(sub, 160, L"%ls \x00B7 %ls", gv->cur.name[0] ? gv->cur.name : L"Radeon", gtStatus(gv, &c));
    } else if (g_tab == 5) {
        swprintf(sub, 160, L"Flux %ls \x00B7 start-up and updates", VSHOW(PANEL_VERSION));
    } else if (g_tab == 6) {
        lstrcpyW(sub, L"Record everything while you play, then compare two runs");
    } else if (g_tab == 7) {
        lstrcpyW(sub, L"What Flux watches, what it saw, and why it thinks so");
    } else if (g_tab == 4) {
        const OsdView *ov = osdView();
        lstrcpyW(sub, !ov->ok ? L"Reading\x2026" : !ov->rtssProc ? L"RTSS is not running" : ov->rtss == RT_OK ? L"Showing in games through RTSS" :
                      ov->rtss == RT_OFF ? L"Off" : ov->rtss == RT_NONE ? L"RTSS is starting\x2026" : L"RTSS did not take the overlay");
        if (ov->ok && ov->ncf) { size_t l = wcslen(sub); swprintf(sub + l, 160 - l, L" \x00B7 %d other tool%ls running", ov->ncf, ov->ncf == 1 ? L"" : L"s"); }
    } else if (g_tab == 2) {
        const FanView *fv = fanView();
        if (!fv->ok) lstrcpyW(sub, L"Reading\x2026");
        else {
            int on = 0;
            for (int t = 0; t < FAN_NT; t++) if (fv->ctl[t] == FCTL_ON || fv->ctl[t] == FCTL_SAFE) on = 1;
            swprintf(sub, 160, L"%ls \x00B7 %ls", fv->board, on ? L"Flux control" : L"BIOS control");
        }
    } else switch (g_st.state) {
    case LK_OK: {
        int fans = 0;
        for (int i = 0; i < g_st.ndev; i++) if (!g_st.dev[i].isPump && g_st.dev[i].hasSpeed) fans++;
        wchar_t fw[64];
        if (fans) swprintf(fw, 64, L"%d fan%ls on the hub", fans, fans == 1 ? L"" : L"s");
        else if (g_cpuFansUi) {                          /* the radiator fans are on the board: what the board reads */
            const FanView *fv = fanView();
            int r = fv->nch > 1 ? fv->ch[1].rpm : -1;
            wchar_t rv[20];
            wchar_t nm[56];
            if (g_radName[0]) { if (g_radCount > 1) swprintf(nm, 56, L"%d\x00D7 %ls", g_radCount, g_radName); else lstrcpynW(nm, g_radName, 56); }
            else lstrcpyW(nm, L"radiator fans on CPU_FAN");
            if (r >= 0) { fmtRpm(r, rv); swprintf(fw, 64, L"%ls (%ls)", nm, rv); }
            else lstrcpynW(fw, nm, 64);
        } else lstrcpyW(fw, L"no fans on the hub");
        StringCchPrintfW(sub, ARRAYSIZE(sub), L"%ls%ls%ls \x00B7 hub firmware %ls", g_st.aioName[0] ? g_st.aioName : L"",
                  g_st.aioName[0] ? L" \x00B7 " : L"", fw, g_st.fw);
        break;
    }
    case LK_ICUE: lstrcpyW(sub, L"Paused \x2014 iCUE is running"); break;
    case LK_NOTFOUND: lstrcpyW(sub, L"No iCUE LINK hub found"); break;
    case LK_ERROR: lstrcpyW(sub, L"The hub didn't answer \x00B7 retrying"); break;
    default: lstrcpyW(sub, L"Connecting\x2026"); break;
    }
    text(sub, after, HY + 46, 370, 20, 12.5f, 0, T.sub, 0);
    if (T.cards) return;                                 /* the three thermal cards under the title carry the readings */

    /* CPU · Liquid · GPU | GPU hotspot · Δ (2.9.132), right-aligned columns 72 apart; a thin line before the hotspot pair */
    float r = WIN_W - RMARG - 20;
    {
        const FanView *fv = fanView();
        float g = fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN;   /* the Radeon's edge temperature */
        float h = fv->ok && fv->srcShow[FSRC_GHOT] ? fv->srcHold[FSRC_GHOT] : NAN;
        float d = !isnan(g) && !isnan(h) ? h - g : NAN;
        if (!isnan(d)) swprintf(v, 24, L"%.1f\x00B0", d); else lstrcpyW(v, L"\x2013");
        text(v, r - 110, HY + 30, 110, 34, 21, 1, isnan(d) ? T.faint : d >= 30 ? C_AMBER : T.text, 2);
        text(L"\x0394 hotspot", r - 110, HY + 12, 110, 18, 11.5f, 0, T.sub, 2);
        r -= 72;
        fmtTemp(h, v);
        text(v, r - 110, HY + 30, 110, 34, 21, 1, isnan(h) ? T.faint : T.text, 2);
        text(L"Hotspot", r - 110, HY + 12, 110, 18, 11.5f, 0, T.sub, 2);
        r -= 62;
        line(r + 2, HY + 18, r + 2, HY + 58, 1, T.line);   /* the GPU's own pair, apart from the rest */
        r -= 10;
        fmtTemp(g, v);
        text(v, r - 110, HY + 30, 110, 34, 21, 1, isnan(g) ? T.faint : T.text, 2);
        text(L"GPU", r - 110, HY + 12, 110, 18, 11.5f, 0, T.sub, 2);
    }
    if (tabShown(0)) {                                   /* no AIO: no liquid temperature */
        r -= 72;
        fmtTemp(g_st.liquid, v);
        text(v, r - 110, HY + 30, 110, 34, 21, 1, T.text, 2);
        text(L"Liquid", r - 110, HY + 12, 110, 18, 11.5f, 0, T.sub, 2);
    }
    r -= 72;
    fmtTemp(g_st.cpu, v);
    text(v, r - 110, HY + 30, 110, 34, 21, 1, isnan(g_st.cpu) ? T.faint : T.text, 2);
    text(isnan(g_st.cpu) ? L"CPU  \x24D8" : L"CPU", r - 110, HY + 12, 110, 18, 11.5f, 0, T.sub, 2);
    if (isnan(g_st.cpu)) zone(H_CPUINFO, r - 110, HY + 8, 110, 60, 0, 0);
}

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

static float t2x(float t) { return PX0 + (PX1 - PX0) * (t - rangeLo()) / (float)(rangeHi() - rangeLo()); }
static float x2t(float x) { return rangeLo() + (x - PX0) / (PX1 - PX0) * (rangeHi() - rangeLo()); }
static float gy(float pct) { return PY1 - (PY1 - PY0) * pct / 100.0f; }

static void fanLive(float *t, int *pct, int *live, int *man);
static void syncTable(void);

static void cvStop(void) { if (g_cvEdit) { g_cvEdit = 0; g_cvSnapPtr = NULL; syncTable(); } }

/* the Edit / Revert / Done buttons on the "Now" row under a curve, right-aligned; returns the room they take */
static float cvButtons(float x, float y)
{
    float R = x + COLW - 16, cy = y + 9;
    if (g_cvEdit && g_cvSnapPtr != curCurve()) cvStop();          /* another curve was picked: editing ends */
    if (!g_cvEdit) {
        button(H_CVEDIT, R - 96, cy, 96, 26, L"Edit curve");
        return 96 + 12;
    }
    int changedNow = memcmp(&g_cvSnap, g_cvSnapPtr, sizeof g_cvSnap) != 0;
    segRaised(R - 66, cy, 66, 26);
    text(L"Done", R - 66, cy, 66, 26, 12.5f, 1, T.text, 1);
    zone(H_CVDONE, R - 66, cy, 66, 26, 0, 0);
    fillRR(R - 66 - 8 - 72, cy, 72, 26, 8, g_hot == H_CVREVERT && changedNow ? T.hover : T.track);
    text(L"Revert", R - 66 - 8 - 72, cy, 72, 26, 12.5f, 0, changedNow ? T.text : T.faint, 1);
    if (changedNow) zone(H_CVREVERT, R - 66 - 8 - 72, cy, 72, 26, 0, 0);
    return 66 + 8 + 72 + 12;
}


static void paintGraph(const Curve *c)
{
    float x = RCOL;
    int mn = curMin();
    for (int k = 0; k <= 4; k++) {
        float yy = gy(k * 25.0f);
        line(PX0, yy, PX1, yy, 1, k ? T.line : T.faint);
        wchar_t l[8];
        wsprintfW(l, L"%d%%", k * 25);
        text(l, x + 8, yy - 9, PX0 - x - 16, 18, 10.5f, 0, T.sub, 2);
    }
    fillRR(PX0, gy((float)mn), PX1 - PX0, gy(0) - gy((float)mn), 0, alpha(T.text, T.dark ? 0x10 : 0x0A));
    for (int tt = rangeLo(); tt <= rangeHi(); tt += 10) {
        wchar_t l[8];
        wsprintfW(l, L"%d\x00B0", tt);
        line(t2x((float)tt), PY1, t2x((float)tt), PY1 + 4, 1, T.faint);
        text(l, t2x((float)tt) - 24, PY1 + 7, 48, 18, 10.5f, 0, T.sub, 1);
    }

    /* area + line, flat before the first point and after the last */
    PointF poly[LK_MAXPTS + 5];
    int k = 0;
    poly[k].X = PX0 * S; poly[k].Y = gy(c->y[0]) * S; k++;
    for (int i = 0; i < c->n; i++) { poly[k].X = t2x(c->x[i]) * S; poly[k].Y = gy(c->y[i]) * S; k++; }
    int jump = g_tab == 2 && c->y[c->n - 1] < 100;     /* Fans tab: 100% above the last point */
    if (jump) { poly[k].X = t2x(c->x[c->n - 1]) * S; poly[k].Y = gy(100) * S; k++; }
    poly[k].X = PX1 * S; poly[k].Y = gy(g_tab == 2 ? 100 : c->y[c->n - 1]) * S; k++;
    int nl = k;
    poly[k].X = PX1 * S; poly[k].Y = gy(0) * S; k++;
    poly[k].X = PX0 * S; poly[k].Y = gy(0) * S; k++;
    GpSolidFill *b = brush(alpha(T.text, T.dark ? 0x22 : 0x14));
    GdipFillPolygon(G, (GpBrush *)b, poly, k, FillModeAlternate);
    GdipDeleteBrush((GpBrush *)b);
    GpPen *pen = NULL;
    GdipCreatePen1(T.text, 2.2f * S, UnitPixel, &pen);
    GdipSetPenLineJoin(pen, LineJoinRound);
    GdipDrawLines(G, pen, poly + 1, c->n);
    GdipDeletePen(pen);
    GdipCreatePen1(alpha(T.text, 0x70), 1.6f * S, UnitPixel, &pen);
    GdipSetPenDashStyle(pen, DashStyleDot);
    GdipDrawLine(G, pen, poly[0].X, poly[0].Y, poly[1].X, poly[1].Y);
    GdipDrawLine(G, pen, poly[nl - 2].X, poly[nl - 2].Y, poly[nl - 1].X, poly[nl - 1].Y);
    if (jump) GdipDrawLine(G, pen, poly[nl - 3].X, poly[nl - 3].Y, poly[nl - 2].X, poly[nl - 2].Y);
    GdipDeletePen(pen);

    /* live marker */
    float t = g_st.sensorUsed;
    int live = g_st.state == LK_OK, now = g_curveTab ? g_st.pumpPct : g_st.fanPct, man = -1;
    if (g_tab == 2) fanLive(&t, &now, &live, &man);
    if (live && !isnan(t)) {
        float tc = t < rangeLo() ? rangeLo() : t > rangeHi() ? rangeHi() : t;
        float mx = t2x(tc);
        GdipCreatePen1(C_ACCENT(), 1.0f * S, UnitPixel, &pen);   /* 1 px at 100% DPI, solid */
        GdipDrawLine(G, pen, mx * S, PY0 * S, mx * S, PY1 * S);
        GdipDeletePen(pen);
        if (now >= 0) circle(mx, gy((float)now), 5, C_ACCENT());
        if (man >= 0) {                                   /* manual override: amber, labelled */
            float my = gy((float)man);
            circle(mx, my, 5, C_AMBER);
            wchar_t ml[24];
            swprintf(ml, 24, L"Manual %d%%", man);
            float lw = textW(ml, 11, 1) + 12, lx = mx + 9;
            if (lx + lw > PX1 + 16) lx = mx - 9 - lw;
            text(ml, lx, my - 10, lw, 20, 11, 1, C_AMBER, 0);
        }
    }

    zone(H_GRAPH, PX0 - 10, PY0 - 10, PX1 - PX0 + 20, PY1 - PY0 + 20, 0, 0);
    for (int i = 0; i < c->n; i++) {
        float cx = t2x(c->x[i]), cy = gy(c->y[i]);
        int hot = (g_hot == H_POINT && g_hotSeg == i) || g_drag == i;
        circle(cx, cy, hot ? 8 : 6.5f, T.text);
        circle(cx, cy, hot ? 5.5f : 4, GROUP_SOLID());
        zone(H_POINT, cx - 13, cy - 13, 26, 26, 0, i);
    }
    for (int i = 0; i < c->n; i++) {
        int hot = (g_hot == H_POINT && g_hotSeg == i) || g_drag == i;
        if (!hot) continue;
        float cx = t2x(c->x[i]), cy = gy(c->y[i]);
        wchar_t l[24];
        wsprintfW(l, L"%d\x00B0 \x00B7 %d%%", c->x[i], c->y[i]);
        float w = textW(l, 11.5f, 1) + 16;
        float lx = cx - w / 2, ly = cy - 32 < PY0 - 14 ? cy + 13 : cy - 32;
        if (lx < PX0 - 30) lx = PX0 - 30;
        if (lx + w > PX1 + 16) lx = PX1 + 16 - w;
        fillRR(lx, ly, w, 21, 6, T.text);
        text(l, lx, ly, w, 21, 11.5f, 1, T.bg, 1);
    }
}

static void tableBox(int col, int row, float *bx, float *by)
{
    *bx = col ? TB_BX : TB_AX;
    *by = TB_ROW0 + row * TB_RH + (TB_RH - TB_BH) / 2.0f;
}

static void paintTable(const Curve *c)
{
    float x = RCOL, R = x + COLW - 16;
    if (g_tab == 2) {
        text(L"Temp (\x00B0" L"C)", TB_AX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
        text(L"Fan (%)", TB_BX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
    } else {
        text(curProf()->sensor == SENS_CPU ? L"CPU (\x00B0" L"C)" : L"Liquid (\x00B0" L"C)", TB_AX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
        text(g_curveTab ? L"Pump (%)" : L"Fans (%)", TB_BX - 10, TB_HEAD, TB_W + 20, 22, 11.5f, 1, T.sub, 1);
    }
    if (c->n < LK_MAXPTS) {
        float w = 70;
        fillRR(R - w, TB_HEAD - 2, w, 26, 7, g_hot == H_ADDPT ? T.hover : T.track);
        text(L"+ Add", R - w, TB_HEAD - 2, w, 26, 12, 0, T.text, 1);
        zone(H_ADDPT, R - w, TB_HEAD - 2, w, 26, 0, 0);
    }
    for (int i = 0; i < c->n; i++) {
        float bx, by;
        float ry = TB_ROW0 + i * TB_RH;
        if (i == 0) text(L"up to", x + 16, ry, 60, TB_RH, 11.5f, 0, T.sub, 0);
        else if (i == c->n - 1) text(L"from", x + 16, ry, 60, TB_RH, 11.5f, 0, T.sub, 0);
        for (int col = 0; col < 2; col++) {
            tableBox(col, i, &bx, &by);
            fillRR(bx, by, TB_W, TB_BH, 6, T.track);
        }
        text(L"\x2192", TB_AX + TB_W, ry, TB_BX - TB_AX - TB_W, TB_RH, 12, 0, T.faint, 1);
        if (c->n > 2) {
            float cx = R - 12, cy = ry + TB_RH / 2.0f;
            int hot = g_hot == H_DELPT && g_hotSeg == i;
            if (hot) circle(cx, cy, 10, T.track);
            line(cx - 3.5f, cy - 3.5f, cx + 3.5f, cy + 3.5f, 1.4f, hot ? T.text : T.sub);
            line(cx - 3.5f, cy + 3.5f, cx + 3.5f, cy - 3.5f, 1.4f, hot ? T.text : T.sub);
            zone(H_DELPT, cx - 12, cy - 12, 24, 24, 0, i);
        }
    }
}

/* a dropdown box: the value and a chevron, right edge at r; opens a menu on click (the handler) */
static float dropBox(int id, float r, float cy, const wchar_t *label)
{
    float w = textW(label, 12.5f, 1) + 40;
    if (w < 110) w = 110;
    fillRR(r - w, cy - 15, w, 30, 8, g_hot == id ? T.hover : T.track);
    text(label, r - w + 12, cy - 15, w - 34, 30, 12.5f, 1, T.text, 0);
    chevron(r - 15, cy, T.sub);
    zone(id, r - w, cy - 15, w, 30, 0, 0);
    return w;
}

static int pumpRpm(void)
{
    if (g_st.state == LK_OK) for (int i = 0; i < g_st.ndev; i++) if (g_st.dev[i].isPump) return g_st.dev[i].rpm;
    return -1;
}

/* the AIO page's right column (2.9.61): the pump only; every curve is on Fans & Temps */
static void paintPump(void)
{
    float x = RCOL, R = x + COLW - 16;
    Profile *p = curProf();
    sectionTitle(L"Pump", x, SEC_Y);
    int radRow = g_cpuFansUi || hubFanCount() > 0;
    group(x, G_Y, (4 + radRow) * ROW);
    float y = G_Y;
    static const wchar_t *pmn[4] = { L"Quiet", L"Balanced", L"Extreme", L"Curve" };
    rowLabel(x, y, ROW, L"Mode", p->pumpMode == PUMP_CURVE ? L"follows the pump curve" : L"a steady speed", 200);
    dropBox(H_PUMPDD, R, y + ROW / 2.0f, pmn[p->pumpMode >= 1 && p->pumpMode <= 3 ? p->pumpMode - 1 : 3]);

    y += ROW; sep(x, y);
    wchar_t v[48], rv[20];
    int prpm = pumpRpm();
    rowLabel(x, y, ROW, L"Speed", NULL, 120);
    if (prpm >= 0 && g_st.state == LK_OK) { fmtRpm(prpm, rv); swprintf(v, 48, L"%ls \x00B7 %d%%", rv, g_st.pumpPct); }
    else lstrcpyW(v, L"\x2013");
    text(v, R - 200, y, 200, ROW, 13.5f, 1, T.text, 2);

    y += ROW; sep(x, y);
    {
        wchar_t lsub[64];
        LkCalStatus cst;
        lkCalGet(&cst);
        if (cst.state == CAL_RUNNING && !isnan(g_st.liquidRaw)) {   /* the shown value is held during the test: say what the sensor reads */
            wchar_t rv2[16]; fmtTemp(g_st.liquidRaw, rv2);
            swprintf(lsub, 64, L"held for the LED test \x00B7 sensor %ls", rv2);
        } else if (g_st.ledHeat > 0.05f && g_st.ledCorr && !isnan(g_st.liquidRaw)) {
            wchar_t rv2[16]; fmtTemp(g_st.liquidRaw, rv2);
            swprintf(lsub, 64, L"sensor %ls \x00B7 LED heat \x2212%.1f\x00B0", rv2, g_st.ledHeat);
        } else if (g_st.ledHeat > 0.05f) swprintf(lsub, 64, L"as read \x00B7 LED heat \x2248%.1f\x00B0, not taken off", g_st.ledHeat);
        else lstrcpyW(lsub, L"the AIO's own sensor");
        rowLabel(x, y, ROW, L"Liquid", lsub, 240);
    }
    fmtTemp(g_st.liquid, v);
    text(v, R - 120, y, 120, ROW, 13.5f, 1, T.text, 2);

    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Profile", L"curves are on Fans & Temps", 220);
    dropBox(H_PROFILE, R, y + ROW / 2.0f, p->name);

    if (radRow) {                                        /* the radiator fans: on the board (CPU_FAN) or on the hub */
        y += ROW; sep(x, y);
        g_radEditY = y;
        wchar_t nm[64], sb[64], val[48];
        int rpm = -1, pct = -1;
        if (g_cpuFansUi) {
            const FanView *fv = fanView();
            rpm = fv->nch > 1 ? fv->ch[1].rpm : -1;
            pct = fv->outPct[FT_CPU];
            swprintf(sb, 64, L"MB \x00B7 CPU_FAN \x00B7 click to name it");
        } else {
            int tr[2] = { -1, -1 }, tp[2] = { -1, -1 };
            if (titanFans(tr, tp) >= 1) { rpm = tr[0]; pct = tp[0]; }
            lstrcpyW(sb, L"iCUE LINK hub");
        }
        if (g_radName[0]) { if (g_radCount > 1) swprintf(nm, 64, L"%d\x00D7 %ls", g_radCount, g_radName); else lstrcpynW(nm, g_radName, 64); }
        else if (g_radCount > 1) swprintf(nm, 64, L"Radiator fans (%d)", g_radCount);
        else lstrcpyW(nm, L"Radiator fans");
        if (!(g_edit && g_editMode == 1)) rowLabel(x, y, ROW, nm, sb, 260);
        wchar_t rv[20];
        if (rpm >= 0) { fmtRpm(rpm, rv); if (pct >= 0) swprintf(val, 48, L"%ls \x00B7 %d%%", rv, pct); else lstrcpyW(val, rv); }
        else lstrcpyW(val, L"\x2013");
        text(val, R - 160, y, 160, ROW, 13.5f, 1, T.text, 2);
        if (g_cpuFansUi) zone(H_RADROW, x + 8, y + 2, COLW - 16, ROW - 4, 0, 0);
    }

    button(H_GOCURVES, x + COLW - 16 - 170, G_Y + (4 + radRow) * ROW + 14, 170, 32, L"Open fan & pump curves");

    /* LED heat (2.9.92): measure how much the pump's LEDs warm the liquid sensor, then take it off */
    {
        LkCalStatus cs;
        LedCal lc;
        lkCalGet(&cs);
        lkGetLedCal(&lc);
        float ty = G_Y + (4 + radRow) * ROW + 14 + 32 + 22, gy = ty + 30;
        sectionTitle(L"LED heat", x, ty);
        int run = cs.state == CAL_RUNNING;
        group(x, gy, 3 * ROW);
        float yy = gy;
        wchar_t sb[96];
        /* the switch: off by default, the liquid as read until the user turns it on */
        rowLabel(x, yy, ROW, L"Take LED heat off the liquid", g_st.ledCorr ? L"on: the liquid without the LEDs' heat" : L"off: the liquid as the sensor reads it", 300);
        toggle(H_LEDCORR, R, yy + ROW / 2.0f, g_st.ledCorr);
        yy += ROW; sep(x, yy);
        if (lc.valid && lc.ver == 2) swprintf(sb, 96, L"R +%.1f \x00B7 G +%.1f \x00B7 B +%.1f \x00B7 W50 +%.1f \x00B7 W100 +%.1f\x00B0",
                                         lc.k[0], lc.k[1], lc.k[2], lc.h50, lc.h100);
        else lstrcpyW(sb, L"not measured yet");
        rowLabel(x, yy, ROW, L"Measured", sb, 300);
        button(H_LEDCAL, R - 104, yy + (ROW - 30) / 2.0f, 104, 30, run ? L"Cancel" : L"Calibrate heat");
        yy += ROW; sep(x, yy);
        if (run) {                                       /* progress: the step, a bar over the six steps, the minutes */
            float f = (cs.step + fminf(cs.stepSecs / 420.0f, 0.95f)) / (float)(cs.nsteps ? cs.nsteps : 6);
            text(cs.msg, x + 16, yy + 6, COLW - 32, 20, 12, 1, T.text, 0);
            fillRR(x + 16, yy + 32, COLW - 32 - 70, 5, 2.5f, T.track);
            fillRR(x + 16, yy + 32, (COLW - 32 - 70) * f, 5, 2.5f, C_ACCENT());
            wchar_t tm[24];
            swprintf(tm, 24, L"%d:%02d", cs.secs / 60, cs.secs % 60);
            text(tm, R - 60, yy + 24, 60, 20, 12, 0, T.sub, 2);
        } else if (cs.state == CAL_DONE || cs.state == CAL_FAILED) {
            textWrap(cs.msg, x + 16, yy + 6, COLW - 32, ROW - 8, 11.5f, cs.state == CAL_FAILED ? C_AMBER : T.sub);
        } else {
            textWrap(L"About 60\x2013" L"90 min, PC idle. Flux cycles the lights by itself "
                     L"and waits for the liquid to settle at each step.", x + 16, yy + 6, COLW - 32, ROW - 8, 11, T.sub);
        }
    }
}

static __attribute__((unused)) void paintCooling(void)
{
    float x = RCOL, R = x + COLW - 16;
    Profile *p = curProf();
    sectionTitleSub(L"Cooling", L"pump & radiator fans", x, SEC_Y);

    float cbx = x + 16 + 76;                             /* "Copy setup" is in the profile menu now */

    /* profile pill */
    float pw = textW(p->name, 12.5f, 1) + 40;
    if (pw > 190) pw = 190;
    if (!g_edit) {
        fillRR(R - pw, SEC_Y - 4, pw, 30, 8, g_hot == H_PROFILE ? T.hover : T.track);
        text(p->name, R - pw + 12, SEC_Y - 4, pw - 34, 30, 12.5f, 1, T.text, 0);
        chevron(R - 15, SEC_Y + 11, T.sub);
        zone(H_PROFILE, R - pw, SEC_Y - 4, pw, 30, 0, 0);
    }
    if (R - pw - 62 > cbx + 96) text(L"Profile", R - pw - 62, SEC_Y - 4, 54, 30, 12, 0, T.sub, 2);

    group(x, G_Y, 3 * ROW + GR_H + 44);
    float y = G_Y;
    rowLabel(x, y, ROW, L"Follow", L"what the curves go by", 160);
    dropBox(H_SENSORDD, R, y + ROW / 2.0f, p->sensor ? L"CPU" : L"Liquid");

    y += ROW; sep(x, y);
    static const wchar_t *pmn[4] = { L"Quiet", L"Balanced", L"Extreme", L"Curve" };
    wchar_t psub[32] = L"";
    int prpm = pumpRpm();
    if (prpm >= 0) { wchar_t rv[20]; fmtRpm(prpm, rv); swprintf(psub, 32, L"now %ls", rv); }
    rowLabel(x, y, ROW, L"Pump", psub, 160);
    dropBox(H_PUMPDD, R, y + ROW / 2.0f, pmn[p->pumpMode >= 1 && p->pumpMode <= 3 ? p->pumpMode - 1 : 3]);

    y += ROW; sep(x, y);
    static const wchar_t *cv[2] = { L"Radiator fans", L"Pump" };
    rowLabel(x, y, ROW, L"Curve", NULL, 80);
    seg(H_CURVE, R, y + ROW / 2.0f, 104, cv, 2, g_curveTab, 3);

    y += ROW; sep(x, y);
    const Curve *c = curCurve();
    if (!pumpFixedShown()) {
        if (g_view == 0) paintGraph(c);
        else paintTable(c);
        wchar_t cap[80];                                 /* what this graph is */
        swprintf(cap, 80, L"%ls speed by %ls temperature", g_curveTab ? L"Pump" : L"Radiator fan", p->sensor ? L"CPU" : L"liquid");
        if (g_view == 0) text(cap, PX0, GR_TOP + 6, PX1 - PX0, 18, 11.5f, 1, T.sub, 1);   /* midway between the row line above and the 100% line */
    } else {
        /* a fixed pump mode is on: the pump curve is kept but not used, so it isn't shown */
        wchar_t msg[96];
        static const wchar_t *mn[4] = { L"", L"Quiet", L"Balanced", L"Extreme" };
        float cx = x + COLW / 2.0f, cy = GR_TOP + GR_H / 2.0f - 46;
        circle(cx, cy, 20, T.track);
        ring(cx, cy, 9, 2, T.sub);
        line(cx, cy, cx + 5, cy - 4, 2, T.sub);
        wsprintfW(msg, L"Pump mode is %s \x2014 a steady %d%%", mn[p->pumpMode], LK_PUMP_FIXED[p->pumpMode]);
        text(msg, x + 16, GR_TOP + GR_H / 2.0f - 12, COLW - 32, 24, 14, 1, T.text, 1);
        text(L"Choose Curve in the Pump row to edit a pump curve", x + 16, GR_TOP + GR_H / 2.0f + 14, COLW - 32, 20, 12, 0, T.sub, 1);
    }

    y = GR_TOP + GR_H;
    sep(x, y);
    wchar_t nowS[160], tv[16];
    if (g_st.state == LK_OK) {
        fmtTemp(g_st.sensorUsed, tv);
        if (g_st.sensorFallback)
            wsprintfW(nowS, L"CPU temperature unavailable \x2014 following liquid %s", tv);
        else
            wsprintfW(nowS, L"Now %s \x2192 fans %d%% \x00B7 pump %d%%", tv, g_st.fanPct, g_st.pumpPct);
    } else lstrcpyW(nowS, L"Curves apply once the hub is connected");
    float bw = pumpFixedShown() ? 0 : cvButtons(x, y);
    if (!pumpFixedShown()) {                             /* Graph / Table, next to Edit curve */
        static const wchar_t *vw[2] = { L"Graph", L"Table" };
        seg(H_VIEW, x + COLW - 16 - bw + 4, y + 22, 56, vw, 2, g_view, 3);
        bw += 2 * 56 + 8;
    }
    if (g_st.state == LK_OK && !g_st.sensorFallback) {   /* shorter, to fit beside the buttons */
        fmtTemp(g_st.sensorUsed, tv);
        wsprintfW(nowS, L"Now %s \x2192 %d%%", tv, g_curveTab ? g_st.pumpPct : g_st.fanPct);
    }
    text(nowS, x + 16, y, COLW - 32 - bw, 44, 12.5f, 0, g_st.sensorFallback ? C_AMBER : T.sub, 0);
}

/* ------------------------------------------------------------------ log: what happened since Panel started
 * Kept in memory (the last 300 lines) and appended to %LOCALAPPDATA%\\Panel\\panel.log (cut back to its newest 128 KB past 256 KB). */
enum { LG_INFO, LG_WARN, LG_ERR };
#define LOG_N 300
static struct { SYSTEMTIME t; int lvl; wchar_t s[320]; wchar_t d[400]; } g_log[LOG_N];   /* d: the reasoning under it (2.9.130) */   /* 320 since 2.9.129 (128 cut the longer warnings) */
static int g_hotAlert;                          /* the GPU hotspot gap went up: Logs blinks amber until they are opened (2.9.127) */
static int g_logHead, g_logCount, g_logUnseen;     /* unseen: warnings / errors since the log window was last opened */
static HWND g_logWnd, g_logEdit;
static void logRefresh(void);

static void logFile(const wchar_t *line)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 20) return;
    lstrcatW(dir, L"\\Panel");
    CreateDirectoryW(dir, NULL);
    wsprintfW(path, L"%s\\panel.log", dir);
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 256 * 1024) {      /* too big: keep the newest half, from a line start */
        CloseHandle(h);
        h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD keep = 128 * 1024, rd = 0;
        char *b = malloc(keep);
        LARGE_INTEGER off;
        off.QuadPart = sz.QuadPart - keep;
        if (b && SetFilePointerEx(h, off, NULL, FILE_BEGIN) && ReadFile(h, b, keep, &rd, NULL)) {
            DWORD s = 0;
            while (s < rd && b[s] != '\n') s++;
            if (s < rd) s++;
            LARGE_INTEGER z = { 0 };
            SetFilePointerEx(h, z, NULL, FILE_BEGIN);
            DWORD w;
            WriteFile(h, b + s, rd - s, &w, NULL);
            SetEndOfFile(h);
        }
        free(b);
        LARGE_INTEGER e = { 0 };
        SetFilePointerEx(h, e, NULL, FILE_END);
    }
    char u[1700];                                  /* 420 characters can take three bytes each in UTF-8 (was 512: a long line was lost) */
    int k = WideCharToMultiByte(CP_UTF8, 0, line, -1, u, sizeof u - 2, NULL, NULL);
    if (k > 0) { u[k - 1] = '\r'; u[k] = '\n'; DWORD w; WriteFile(h, u, (DWORD)k + 1, &w, NULL); }
    CloseHandle(h);
}

static const wchar_t *g_logDetail;              /* set just before logAdd: the "why" kept under the line */
static void logAdd(int lvl, const wchar_t *fmt, ...)
{
    int i = (g_logHead + g_logCount) % LOG_N;
    if (g_logCount == LOG_N) g_logHead = (g_logHead + 1) % LOG_N; else g_logCount++;
    GetLocalTime(&g_log[i].t);
    g_log[i].lvl = lvl;
    va_list a;
    va_start(a, fmt);
    vswprintf(g_log[i].s, 320, fmt, a);
    va_end(a);
    lstrcpynW(g_log[i].d, g_logDetail ? g_logDetail : L"", 400);
    g_logDetail = NULL;
    if (lvl != LG_INFO && !(g_logWnd && IsWindowVisible(g_logWnd))) g_logUnseen++;
    wchar_t line[400];
    swprintf(line, 400, L"%04d-%02d-%02d %02d:%02d:%02d  %ls  %ls", g_log[i].t.wYear, g_log[i].t.wMonth, g_log[i].t.wDay,
             g_log[i].t.wHour, g_log[i].t.wMinute, g_log[i].t.wSecond, lvl == LG_ERR ? L"ERROR" : lvl == LG_WARN ? L"WARN " : L"info ", g_log[i].s);
    logFile(line);
    if (g_log[i].d[0]) { wchar_t dl[420]; StringCchPrintfW(dl, 420, L"                     \x21B3 %ls", g_log[i].d); logFile(dl); }
    if (g_logWnd) logRefresh();
    if (g_hwnd && g_tab == 7) redraw();
}
/* a log line with its reasoning under it */
static void logWhy(int lvl, const wchar_t *why, const wchar_t *fmt, ...)
{
    wchar_t b[320];
    va_list a;
    va_start(a, fmt);
    vswprintf(b, 320, fmt, a);
    va_end(a);
    g_logDetail = why;
    logAdd(lvl, L"%ls", b);
}

static ULONGLONG g_startAt, g_checksAt;
enum { ST_CHECKING, ST_OK, ST_WARN };
static int statusEval(wchar_t *msg, int n);
static int g_stLast = -1;
static wchar_t g_stMsg[80];
static int g_stTab = -1;                         /* the tab the current warning is about */

static int g_verListBusy;                        /* "Versions": the list is loading; the menu opens when it arrives */
static float g_verMenuX, g_verMenuY;

static void padlock(float cx, float cy, int closed, ARGB c);
static void paintFooter(void)
{
    float fy = g_winH - 46;
    float x = LCOL;
    {                                                    /* the version; an update shows here too (Settings has the rest) */
        wchar_t uv[24], uw[96], ut[80];
        int us = updState(uv, 24, uw, 96);
        swprintf(ut, 80, L"Flux %ls", VSHOW(PANEL_VERSION));
        text(ut, x + 16, fy + 6, 140, 28, 11.5f, 0, T.faint, 0);
        float ux = x + 16 + textW(ut, 11.5f, 0) + 20;   /* room for the dot between, both sides alike */
        if (us == UPD_AVAILABLE) {
            swprintf(ut, 80, L"Update to %ls", VSHOW(uv));
            float bw = textW(ut, 12, 1) + 28;
            fillRR(ux, fy + 7, bw, 26, 13, g_hot == H_UPDATE ? alpha(C_ACCENT(), 0xD0) : C_ACCENT());
            text(ut, ux, fy + 7, bw, 26, 12, 1, ARGBC(0xFFFFFF), 1);
            zone(H_UPDATE, ux, fy + 7, bw, 26, 0, 0);
        } else if (us == UPD_BUSY || us == UPD_READY) {
            swprintf(ut, 80, us == UPD_BUSY ? L"Downloading %ls\x2026" : L"Restarting with %ls\x2026", VSHOW(uv));
            text(ut, ux, fy + 6, 220, 28, 11.5f, 0, C_ACCENT(), 0);
        } else {                                         /* always here: Check for updates (or what the last check said) */
            int id = H_UPDCHECK;
            ARGB uc = T.sub;
            switch (us) {
            case UPD_CHECKING: lstrcpyW(ut, L"Checking for updates\x2026"); id = 0; break;
            case UPD_LATEST: lstrcpyW(ut, L"Up to date \x2713"); break;
            case UPD_CHECKFAIL: swprintf(ut, 80, L"Couldn't check (%ls) \x00B7 retry", uw); uc = C_AMBER; break;
            case UPD_FAILED: swprintf(ut, 80, L"Update failed \x00B7 retry"); uc = C_AMBER; id = H_UPDATE; break;
            default: lstrcpyW(ut, L"Check for updates"); break;
            }
            if (updLocked() && us != UPD_FAILED) { lstrcpyW(ut, L"Locked, no updates (Settings)"); id = 0; uc = T.faint; }
            text(L"\x00B7", ux - 15, fy + 6, 10, 28, 11.5f, 0, T.faint, 1);
            float tw = textW(ut, 11.5f, 0) + 4;
            text(ut, ux, fy + 6, tw, 28, 11.5f, 0, id && g_hot == id ? T.text : uc, 0);
            if (id) zone(id, ux - 4, fy + 8, tw + 8, 24, 0, 0);
        }
    }
    {
        /* right side, quiet: [status] [dot] [theme] */
        wchar_t sm[80];
        int st = statusEval(sm, 80);
        float dotX = WIN_W - RMARG - 20 - 34;
        float sw = 200, sx = dotX - 16 - sw;
        text(sm, sx, fy + 6, sw, 28, 11.5f, 0, st == ST_WARN ? C_AMBER : T.sub, 2);
        if (st == ST_WARN && g_stTab >= 0) zone(H_STATUS, sx, fy + 8, sw, 24, 0, g_stTab);
        /* 2.9.143: no Logs link here any more: the Logs tab on the left has it (and its amber dot) */
    }
    themeButton(WIN_W - RMARG - 20, fy + 20);
    g_pulseX = WIN_W - RMARG - 20 - 34;                  /* the hub status dot, left of the theme button */
    g_pulseY = fy + 20;
}

#include "ui_volts.c"                                    /* step 3: moved out, unchanged */

#include "ui_fans.c"                                     /* step 3: moved out, unchanged */

#include "ui_tune.c"                                     /* step 3: moved out, unchanged */

#include "ui_osd.c"                                      /* step 3: moved out, unchanged */

#include "ui_settings.c"                                 /* step 3: moved out, unchanged */

/* ------------------------------------------------------------------ navigation (left) */
#include "lucide_icons.inc"

/* a Lucide icon (24x24 line art) centred on cx, cy at size px, stroked as Lucide draws it: 2 units, round ends */
static void lucide(const float *d, float cx, float cy, float size, ARGB c)
{
    float k = size / 24.0f, ox = cx - size / 2, oy = cy - size / 2;
#define IX(v) ((ox + (v) * k) * S)
#define IY(v) ((oy + (v) * k) * S)
    GpPath *path = NULL;
    if (GdipCreatePath(FillModeAlternate, &path) != Ok) return;
    float lx = 0, ly = 0;
    for (int i = 0; d[i] != 9;) {
        int op = (int)d[i++];
        if (op == 0) { GdipStartPathFigure(path); lx = d[i]; ly = d[i + 1]; i += 2; }
        else if (op == 1) { GdipAddPathLine(path, IX(lx), IY(ly), IX(d[i]), IY(d[i + 1])); lx = d[i]; ly = d[i + 1]; i += 2; }
        else if (op == 2) {
            GdipAddPathBezier(path, IX(lx), IY(ly), IX(d[i]), IY(d[i + 1]), IX(d[i + 2]), IY(d[i + 3]), IX(d[i + 4]), IY(d[i + 5]));
            lx = d[i + 4]; ly = d[i + 5]; i += 6;
        } else GdipClosePathFigure(path);
    }
#undef IX
#undef IY
    GpPen *pen = NULL;
    GdipCreatePen1(c, 2.0f * k * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    GdipSetPenLineJoin(pen, LineJoinRound);
    GdipDrawPath(G, pen, path);
    GdipDeletePen(pen);
    GdipDeletePath(path);
}

/* the sidebar's icons: AIO, Volts, GPU, Fans & Temps, Game Overlay, Settings (Lucide: droplets, zap, gpu, fan,
 * gamepad-2, settings) */
/* the selected page in the navigation: the accent bar, or in Ocean a mint dot at the end of the pill */
static void navMark(float x, float ry, float w)
{
    if (T.ocean) fillRR(x + w - 26, ry + 15.5f, 5, 5, 2.5f, ARGBC(0x6FD3B0));
    else fillRR(x + 8, ry + 9, 3, 18, 1.5f, C_ACCENT());
}
static void navIcon(int i, float cx, float cy, ARGB c) { if (i >= 0 && i < 8) lucide(kNavIco[i], cx, cy, 19, c); }

static int recOn(void);
/* 2.9.140: Flux runs on any PC. A tab for hardware that isn't there is hidden: the AIO tab without a supported hub,
 * Volts without a Ryzen 7000 / 9000, GPU without a Radeon it can tune. Once seen, a tab stays (a hub unplugged for a
 * moment, a driver restarting); until the first reading says otherwise, it shows. */
static DWORD g_hwCache[3] = { 2, 2, 2 };
static int hwSeen(const wchar_t *key, int now, int gone)
{
    DWORD *cache = g_hwCache;
    int i = key[0] == L'A' ? 0 : key[0] == L'C' ? 1 : 2;
    if (cache[i] == 2) cache[i] = regGet(key, 0);
    if (now && !cache[i]) { cache[i] = 1; regSet(key, 1); }
    return cache[i] || !gone;
}
static int tabShown(int pos)                         /* pos: 0 AIO, 1 Volts, 2 GPU, 3 Fans & Temps, 4 Game Overlay */
{
    if (pos == 0) return hwSeen(L"AioSeen", g_st.state == LK_OK || g_st.state == LK_ICUE, g_st.state == LK_NOTFOUND);
    if (pos == 1) { const TcView *v = tcView(); return hwSeen(L"CpuSeen", v->ok && v->cpu.state == CPU_OK, v->ok && v->cpu.state == CPU_UNSUPPORTED); }
    if (pos == 2) { const GtView *v = gtView(); return hwSeen(L"GpuSeen", v->ok && v->cur.ok, v->ok && v->state == GT_NA); }
    return 1;
}
/* the page shown is hidden (no such hardware): go to Fans & Temps, which every PC has */
static void tabFix(void)
{
    if (g_tab < 5 && !tabShown(kTabOrder[g_tab])) g_tab = 2;
}
static void paintCardsRail(void);
static void paintSidebar(void)
{
    if (T.cards) { paintCardsRail(); return; }
    float x = 18, w = SIDE_W - 18, y = HY;
    if (!T.list) fillRR(x, y, w, g_winH - HY - 18, 14, T.group);   /* List: the navigation sits on the page, as in Windows 11 */
    float wmH = 17, wmW = wmH * wordmarkAspect();
    if (wmW > w - 32) { wmW = w - 32; wmH = wmW / wordmarkAspect(); }
    drawWordmark(x + 16, y + 26, wmW, wmH);
    /* shown in the order AIO, Volts, GPU, Fans & Temps, Game Overlay; g_tab keeps its numbers (kTabOrder) */
    static const wchar_t *names[5] = { L"AIO", L"Volts", L"GPU", L"Fans & Temps", L"Game Overlay" };
    float iy = y + 78;
    text(L"CONTROLS", x + 16, iy - 22, w - 32, 16, 10, 1, T.faint, 0);
    tabFix();
    int shown = 0;
    for (int i = 0; i < 5; i++) {
        if (!tabShown(i)) continue;
        int on = g_tab < 5 && kTabOrder[g_tab] == i, hot = g_hot == H_TAB && g_hotSeg == i;
        float ry = iy + shown++ * 42;
        if (on) {
            fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.track);
            navMark(x, ry, w);
        } else if (hot) fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.hover);
        ARGB c = on ? T.text : hot ? T.text : T.sub;
        navIcon(i, x + 32, ry + 18, on ? C_ACCENT() : c);
        text(names[i], x + 50, ry, w - 58, 36, 13, on, c, 0);
        zone(H_TAB, x + 8, ry, w - 16, 36, 0, i);
    }
    {                                                    /* Tests (2.9.98), under the controls */
        float ry = iy + shown * 42 + 14;
        int on = g_tab == 6, hot = g_hot == H_TAB && g_hotSeg == 6;
        text(L"TOOLS", x + 16, ry - 18, w - 32, 16, 10, 1, T.faint, 0);
        ry += 6;
        if (on) { fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.track); navMark(x, ry, w); }
        else if (hot) fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.hover);
        ARGB c = on || hot ? T.text : T.sub;
        navIcon(6, x + 32, ry + 18, on ? C_ACCENT() : c);
        text(L"Tests", x + 50, ry, w - 58, 36, 13, on, c, 0);
        if (recOn()) text(L"\x25CF", x + w - 34, ry, 16, 36, 11, 1, C_RED, 1);   /* recording */
        zone(H_TAB, x + 8, ry, w - 16, 36, 0, 6);
        ry += 42;                                        /* Logs (2.9.130) */
        on = g_tab == 7; hot = g_hot == H_TAB && g_hotSeg == 7;
        if (on) { fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.track); navMark(x, ry, w); }
        else if (hot) fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.hover);
        c = on || hot ? T.text : T.sub;
        navIcon(7, x + 32, ry + 18, on ? C_ACCENT() : c);
        text(L"Logs", x + 50, ry, w - 58, 36, 13, on, c, 0);
        if (g_hotAlert || g_logUnseen) {                 /* something to look at: an amber dot, pulsing with the footer */
            int ph = (GetTickCount() / 600) & 1;
            text(L"\x25CF", x + w - 34, ry, 16, 36, 11, 1, g_hotAlert && ph ? alpha(C_AMBER, 0x70) : C_AMBER, 1);
        }
        zone(H_TAB, x + 8, ry, w - 16, 36, 0, 7);
    }
    {                                                    /* Settings, at the bottom */
        float ry = g_winH - 18 - 14 - 36;
        int on = g_tab == 5, hot = g_hot == H_TAB && g_hotSeg == 5;
        line(x + 16, ry - 12, x + w - 16, ry - 12, 1, T.line);
        if (on) { fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.track); navMark(x, ry, w); }
        else if (hot) fillRR(x + 8, ry, w - 16, 36, T.ocean ? 18 : 9, T.hover);
        ARGB c = on || hot ? T.text : T.sub;
        navIcon(5, x + 32, ry + 18, on ? C_ACCENT() : c);
        text(L"Settings", x + 50, ry, w - 58, 36, 13, on, c, 0);
        zone(H_TAB, x + 8, ry, w - 16, 36, 0, 5);
    }
}

static int pumpRpm(void);
static int pctNow(int t);
#ifndef C_GREEN
#define C_GREEN (T.ocean ? ARGBC(0x6FD3B0) : ARGBC(0x10B981))
#endif
#include "ui_tests.c"                                    /* step 3: moved out, unchanged */

#include "ui_logs.c"                                     /* step 3: moved out, unchanged */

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
    static const int extra[3] = { 6, 7, 5 };
    static const wchar_t *enames[3] = { L"Tests", L"Logs", L"Settings" };
    tabFix();
    for (int k = 0; k < 8; k++) {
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
    static const int extra[3] = { 6, 7, 5 };
    static const wchar_t *enames[3] = { L"Tests", L"Logs", L"Settings" };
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
    for (int k = 2; k >= 0; k--) {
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
    static const int extra[3] = { 6, 7, 5 };
    static const wchar_t *enames[3] = { L"Tests", L"Logs", L"Settings" };
    for (int k = 0; k < 3; k++) {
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

/* ------------------------------------------------------------------ the status dot (footer)
 * Red, pulsing: starting up, the start delay and the first checks are still running. Blue: every check passed.
 * Amber: running, but something wants a look (the text next to the dot says what; a click opens that tab). */

static int statusEval(wchar_t *msg, int n)
{
    g_stTab = -1;
    ULONGLONG now = GetTickCount64();
    const FanView *fv = fanView();
    const GtView *gv = gtView();
    const TcView *tv = tcView();
    const OsdView *ov = osdView();
    int waiting = now < g_checksAt || !fv->ok || !gv->ok || !tv->ok || !ov->ok;
    for (int t = 0; t < FAN_NT; t++) if (fv->ctl[t] == FCTL_WAIT) waiting = 1;
    if (gv->state == GT_WAIT) waiting = 1;
    if (waiting) {
        int left = now < g_checksAt ? (int)((g_checksAt - now + 999) / 1000) : 0;
        if (left) swprintf(msg, n, L"Starting \x00B7 checks in %d s", left); else lstrcpynW(msg, L"Checking\x2026", n);
        return ST_CHECKING;
    }
    /* first problem wins: hardware first, then settings, then other software */
    if (g_st.state != LK_OK && tabShown(0)) { lstrcpynW(msg, g_st.state == LK_ICUE ? L"iCUE is running" : L"AIO hub not connected", n); g_stTab = 0; return ST_WARN; }
    for (int t = 0; t < FAN_NT; t++)
        if (fv->ctl[t] == FCTL_SAFE || fv->ctl[t] == FCTL_ERR) { lstrcpynW(msg, L"A fan is in safe mode", n); g_stTab = 2; return ST_WARN; }
    if (GetTickCount64() - fv->at > 8000) { lstrcpynW(msg, L"Fan loop stopped", n); g_stTab = 2; return ST_WARN; }
    if (gv->state == GT_CRASH || gv->state == GT_ERROR || gv->state == GT_PAUSED || gv->state == GT_BLOCKED || gv->state == GT_REJECTED) {
        lstrcpynW(msg, gv->state == GT_CRASH ? L"GPU tuning: last apply may have crashed" : gv->state == GT_BLOCKED ? L"GPU tuning blocked by Afterburner" :
                       gv->state == GT_REJECTED ? L"GPU tuning: the card didn't take a value" :
                       gv->state == GT_PAUSED ? L"GPU tuning paused" : L"GPU tuning failed", n);
        g_stTab = 3; return ST_WARN;
    }
    if (gv->prof.atStartup && gv->state != GT_APPLIED && gv->state != GT_REAPPLIED) { lstrcpynW(msg, L"GPU profile not applied", n); g_stTab = 3; return ST_WARN; }
    if (tv->tracked && tv->bad) { lstrcpynW(msg, L"CPU/RAM settings changed", n); g_stTab = 1; return ST_WARN; }
    /* other software turns the dot amber only when it shows a second overlay right now; tools that are just running
     * (an Armoury Crate service, HWiNFO) are listed on the Game Overlay tab and in the log. Afterburner, Fan Control
     * and iCUE already show above through what they block (GPU tuning, a fan, the AIO hub). */
    for (int i = 0; i < ov->ncf; i++)
        if (ov->cf[i].sure) { swprintf(msg, n, L"%ls overlay also showing", ov->cf[i].name); g_stTab = 4; return ST_WARN; }
    if (g_osd.on && !ov->rtssProc) { lstrcpynW(msg, L"RTSS is not running", n); g_stTab = 4; return ST_WARN; }
    if (g_linksAt) for (int i = 0; i < g_links.n; i++)
        if (g_links.l[i].degraded) { swprintf(msg, n, L"A drive is on x%d, not x%d", g_links.l[i].curW, g_links.l[i].expectW); g_stTab = 7; return ST_WARN; }
    {
        wchar_t fm[240];
        int fs = faultWorst(fm, 240);
        if (fs >= FS_WARN) { swprintf(msg, n, L"%.38ls%ls", fm, lstrlenW(fm) > 38 ? L"\x2026" : L""); g_stTab = 7; return ST_WARN; }
    }
    lstrcpynW(msg, L"All checks passed", n);
    return ST_OK;
}

/* ------------------------------------------------------------------ the log window */
static void logRefresh(void)
{
    if (!g_logEdit) return;
    static wchar_t buf[LOG_N * 360];
    buf[0] = 0;
    size_t len = 0;
    for (int k = g_logCount - 1; k >= 0; k--) {               /* newest first */
        int i = (g_logHead + k) % LOG_N;
        wchar_t line[360];
        int n = swprintf(line, 360, L"%02d:%02d:%02d   %ls%ls\r\n", g_log[i].t.wHour, g_log[i].t.wMinute, g_log[i].t.wSecond,
                         g_log[i].lvl == LG_ERR ? L"ERROR  " : g_log[i].lvl == LG_WARN ? L"WARN   " : L"", g_log[i].s);
        if (n <= 0 || len + (size_t)n + 1 >= sizeof buf / sizeof buf[0]) break;
        memcpy(buf + len, line, (size_t)n * sizeof(wchar_t));
        len += (size_t)n;
        buf[len] = 0;
    }
    if (!len) lstrcpyW(buf, L"Nothing logged yet.");
    SetWindowTextW(g_logEdit, buf);
}

static LRESULT CALLBACK LogProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        if (g_logEdit) MoveWindow(g_logEdit, 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, T.textRGB);
        SetBkColor(dc, T.bgRGB);
        return (LRESULT)g_editBrush;
    }
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    case WM_DESTROY:
        g_logWnd = NULL; g_logEdit = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void logShow(void)
{
    if (!g_logWnd) {
        WNDCLASSEXW wc;
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = LogProc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = L"PanelLogs";
        wc.hIcon = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        RegisterClassExW(&wc);
        RECT r;
        GetWindowRect(g_hwnd, &r);
        int w = (int)(620 * g_dpiScale), hh = (int)(420 * g_dpiScale);
        g_logWnd = CreateWindowExW(0, L"PanelLogs", L"Flux · logs", WS_OVERLAPPEDWINDOW, r.left + 40, r.top + 60, w, hh, g_hwnd, NULL, g_inst, NULL);
        if (!g_logWnd) return;
        g_logEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                    0, 0, 10, 10, g_logWnd, NULL, g_inst, NULL);
        SendMessageW(g_logEdit, WM_SETFONT, (WPARAM)uiFont((int)(13.5f * g_dpiScale + 0.5f), FW_NORMAL), 0);
        SendMessageW(g_logEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM((int)(12 * g_dpiScale), (int)(12 * g_dpiScale)));
        BOOL d = T.dark;
        DwmSetWindowAttribute(g_logWnd, 20, &d, sizeof d);
        RECT cr;
        GetClientRect(g_logWnd, &cr);
        MoveWindow(g_logEdit, 0, 0, cr.right, cr.bottom, FALSE);
    }
    g_logUnseen = 0;
    logRefresh();
    ShowWindow(g_logWnd, SW_SHOW);
    SetForegroundWindow(g_logWnd);
    redraw();
}

/* self-healing (2.9.103): a fan loop stuck for 20 s (a driver call that never returns) cannot be freed from inside
 * Panel, so Panel restarts itself: the front and top fans go to the BIOS first, then a new Panel takes over (no start
 * delay). At most 3 times in 30 minutes; after that the fans stay with the BIOS and the log says so. */
static DWORD WINAPI healFans(LPVOID p) { (void)p; fanRestoreBoard(); return 0; }
static void selfRestart(const wchar_t *why, const wchar_t *flag)
{
    logAdd(LG_ERR, L"%ls: restarting Flux", why);
    recStop(L"Flux restarted itself");                    /* a running test keeps its result (2.9.155) */
    HANDLE ft = CreateThread(NULL, 0, healFans, NULL, 0, NULL);   /* the stuck thread may hold the port lock: wait 2 s at most */
    if (ft) { WaitForSingleObject(ft, 2000); CloseHandle(ft); }
    wchar_t self[MAX_PATH], cl[MAX_PATH + 64];
    if (GetModuleFileNameW(NULL, self, MAX_PATH)) {
        swprintf(cl, MAX_PATH + 64, L"\"%ls\" %ls%ls", self, IsWindowVisible(g_hwnd) ? L"" : L"--tray ", flag);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessW(self, cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    TerminateProcess(GetCurrentProcess(), 3);           /* not a normal exit: that would wait on the stuck call */
}
static int healAllowed(void)
{
    ULONGLONG nowMin = GetTickCount64() / 60000;        /* minutes since Windows started */
    HKEY k;
    DWORD t[3] = { 0 }, sz = sizeof t, type = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"HealTimes", NULL, &type, (BYTE *)t, &sz) != ERROR_SUCCESS || type != REG_BINARY || sz != sizeof t) memset(t, 0, sizeof t);
        RegCloseKey(k);
    }
    int n = 0;
    for (int i = 0; i < 3; i++) if (t[i] && t[i] <= nowMin + 1 && nowMin + 1 - t[i] <= 30) n++;
    if (n >= 3) return 0;
    t[0] = t[1]; t[1] = t[2]; t[2] = (DWORD)nowMin + 1;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"HealTimes", 0, REG_BINARY, (const BYTE *)t, sizeof t);
        RegCloseKey(k);
    }
    return 1;
}

#include "watch.c"                                      /* the watches and alarms (step 2: moved out, unchanged) */

static void drawPulse(void)
{
    if (g_pulseX <= 0) return;
    int st = g_stLast < 0 ? ST_CHECKING : g_stLast;
    unsigned rgb = st == ST_OK ? accentRgb() : st == ST_WARN ? 0xFF9F0A : 0xFF3B30;
    float t = (GetTickCount() % 1800) / 1800.0f, e = 1 - (1 - t) * (1 - t);
    circle(g_pulseX, g_pulseY, 3.5f + 7.5f * e, ((ARGB)(unsigned)(0x55 * (1 - t)) << 24) | rgb);
    circle(g_pulseX, g_pulseY, 3.6f, ARGBC(rgb));
}

static void setupG(HDC dc)
{
    GdipCreateFromHDC(dc, &G);
    GdipSetSmoothingMode(G, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(G, PixelOffsetModeHalf);
}

/* the dark page's soft colour light: three large blurred spots (a path gradient from the colour to clear) */
static void paintMesh(int w, int h)
{
    static const struct { float cx, cy, r; ARGB c; } spot[3] = {   /* Ocean: blue top left, green right, coral bottom */
        { 0.18f, 0.02f, 0.55f, 0x40468CC8 },
        { 0.98f, 0.45f, 0.50f, 0x302EA080 },
        { 0.45f, 1.10f, 0.55f, 0x1EE6785F },
    };
    for (int i = 0; i < 3; i++) {
        float r = spot[i].r * w, cx = spot[i].cx * w, cy = spot[i].cy * h;
        GpPath *p = NULL;
        GpPathGradient *b = NULL;
        if (GdipCreatePath(FillModeAlternate, &p) != Ok) continue;
        GdipAddPathEllipse(p, cx - r, cy - r * 0.8f, 2 * r, 1.6f * r);
        if (GdipCreatePathGradientFromPath(p, &b) == Ok) {
            ARGB edge = spot[i].c & 0x00FFFFFFu;
            INT one = 1;
            GdipSetPathGradientCenterColor(b, spot[i].c);
            GdipSetPathGradientSurroundColorsWithCount(b, &edge, &one);
            GdipFillPath(G, (GpBrush *)b, p);
            GdipDeleteBrush((GpBrush *)b);
        }
        GdipDeletePath(p);
    }
}

static void paint(HDC hdc, int pulseOnly)
{
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    (void)pulseOnly;
    ensureBuffers(hdc, rc.right, rc.bottom);
    int part = g_cacheOk && g_dirtyOn;
    if (!g_cacheOk || part) {
        if (part) IntersectClipRect(g_cacheDC, g_dirty.left, g_dirty.top, g_dirty.right, g_dirty.bottom);   /* only that area */
        setupG(g_cacheDC);
        GdipGraphicsClear(G, T.bg);
        if (T.ocean) paintMesh(rc.right, rc.bottom);
        if (T.ink) {                                     /* a fine diagonal hatch, 10 px apart: one small tile, repeated (2.9.142) */
            static GpTexture *tex;
            static int texStep;
            int step = (int)(10 * S + 0.5f);
            if (step < 4) step = 4;
            if (!tex || texStep != step) {
                if (tex) GdipDeleteBrush((GpBrush *)tex);
                tex = NULL;
                GpBitmap *bm = NULL;
                if (GdipCreateBitmapFromScan0(step, step, 0, PixelFormat32bppARGB, NULL, &bm) == Ok) {
                    for (int i = 0; i < step; i++) GdipBitmapSetPixel(bm, i, step - 1 - i, 0x0DFFFFFF);
                    GdipCreateTexture((GpImage *)bm, WrapModeTile, &tex);
                    GdipDisposeImage((GpImage *)bm);
                }
                texStep = step;
            }
            if (tex) {
                GdipSetSmoothingMode(G, SmoothingModeNone);
                GdipFillRectangleI(G, (GpBrush *)tex, 0, 0, rc.right, rc.bottom);
                GdipSetSmoothingMode(G, SmoothingModeAntiAlias);
            }
        }
        g_nz = 0;
        paintAll();
        GdipDeleteGraphics(G);
        G = NULL;
        if (part) SelectClipRgn(g_cacheDC, NULL);
        g_cacheOk = 1;
        g_dirtyOn = 0;
    }
    BitBlt(g_frameDC, 0, 0, rc.right, rc.bottom, g_cacheDC, 0, 0, SRCCOPY);
    setupG(g_frameDC);
    drawPulse();
    GdipDeleteGraphics(G);
    G = NULL;
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, g_frameDC, 0, 0, SRCCOPY);
}

static RECT pulseRect(void)
{
    RECT r = { (LONG)((g_pulseX - 14) * S), (LONG)((g_pulseY - 14) * S),
               (LONG)((g_pulseX + 14) * S) + 1, (LONG)((g_pulseY + 14) * S) + 1 };
    return r;
}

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

/* ------------------------------------------------------------------ window */
/* popup menus follow the theme: uxtheme's SetPreferredAppMode (ordinal 135) and FlushMenuThemes (136), the
 * calls Windows' own apps use for dark menus (Windows 10 1903 and later; elsewhere they're missing and nothing
 * happens). AllowDarkModeForWindow (133) lets this window's menus pick it up. */
static void darkMenus(HWND hwnd, int dark)
{
    static HMODULE ux;
    static int (WINAPI *setMode)(int);
    static void (WINAPI *flush)(void);
    static BOOL (WINAPI *allowWnd)(HWND, BOOL);
    if (!ux) {
        ux = LoadLibraryExW(L"uxtheme.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!ux) return;
        OSVERSIONINFOW vi = { sizeof vi };
        typedef LONG (WINAPI *RtlGV)(OSVERSIONINFOW *);
        RtlGV gv = (RtlGV)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        if (!gv || gv(&vi) != 0 || vi.dwBuildNumber < 18362) return;   /* the ordinals are only these calls from 1903 */
        setMode = (int (WINAPI *)(int))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
        flush = (void (WINAPI *)(void))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
        allowWnd = (BOOL (WINAPI *)(HWND, BOOL))(void *)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    }
    if (setMode) setMode(dark ? 2 : 3);                 /* 2 = force dark, 3 = force light */
    if (allowWnd && hwnd) allowWnd(hwnd, dark);
    if (flush) flush();
}

static void minTrack(HWND hwnd, int *mw, int *mh);
static void canvasFromClient(int cw, int ch);
static void frameSize(HWND hwnd, int *fw, int *fh);
static void applyTheme(int dark)                   /* 0 light, 1 dark, 2 ocean */
{
    if (dark == 2) dark = 3;                             /* Ocean (2.9.132) was taken out in 2.9.134: Ink instead */
    T = dark == 7 ? CARDS : dark == 6 ? GRID : dark == 5 ? LINE : dark == 4 ? LIST : dark == 3 ? INK : dark ? DARK : LIGHT;
    if (g_winW < WIN_W_BASE) g_winW = WIN_W_BASE;
    g_colW = (g_winW - LCOL - RMARG - 18) / 2;          /* One line / Grid have no sidebar: the columns take its room */
    if (g_colW < COLW_BASE) g_colW = COLW_BASE;
    {
        int nh = layoutHeight();
        g_winHBase = nh;
        if (g_winH < nh) g_winH = nh;
    }
    fontsRetire();                                       /* Ink uses other faces: start the font cache over. 1.1.23: the old ones
                                                          * are kept aside and deleted later, once no edit box has one */
    darkMenus(g_hwnd, dark);
    if (g_editBrush) DeleteObject(g_editBrush);
    if (g_cellBrush) DeleteObject(g_cellBrush);
    g_editBrush = CreateSolidBrush(T.bgRGB);
    g_cellBrush = CreateSolidBrush(T.trackRGB);
    if (!g_hwnd) return;
    BOOL d = T.dark;
    COLORREF cap = T.bgRGB, txt = T.capRGB, border = T.borderRGB;
    DWORD corner = 2;
    DwmSetWindowAttribute(g_hwnd, 19, &d, sizeof d);
    DwmSetWindowAttribute(g_hwnd, 20, &d, sizeof d);
    DwmSetWindowAttribute(g_hwnd, 35, &cap, sizeof cap);
    DwmSetWindowAttribute(g_hwnd, 36, &txt, sizeof txt);
    DwmSetWindowAttribute(g_hwnd, 34, &border, sizeof border);
    DwmSetWindowAttribute(g_hwnd, 33, &corner, sizeof corner);
    if (!IsZoomed(g_hwnd)) {                             /* Grid / Cards change the reserved height and the sidebar width */
        int fw, fh, mw, mh;
        frameSize(g_hwnd, &fw, &fh);
        minTrack(g_hwnd, &mw, &mh);
        RECT wr, wa;
        GetWindowRect(g_hwnd, &wr);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        float sb = g_dpiScale * g_zoom;
        int wantW = (int)(WIN_W_BASE * sb + 0.5f) + fw;
        int wantH = (int)(g_winHBase * sb + 0.5f) + fh;
        if (wantW > wa.right - wa.left) wantW = wa.right - wa.left;
        if (wantH > wa.bottom - wa.top) wantH = wa.bottom - wa.top;
        int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
        if (ww < wantW) ww = wantW;
        if (wh < wantH) wh = wantH;
        if (ww < mw) ww = mw;
        if (wh < mh) wh = mh;
        int x = wr.left, y = wr.top;
        if (x + ww > wa.right) x = wa.right - ww;
        if (y + wh > wa.bottom) y = wa.bottom - wh;
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
        if (ww != wr.right - wr.left || wh != wr.bottom - wr.top || x != wr.left || y != wr.top)
            SetWindowPos(g_hwnd, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    {                                                    /* keep the canvas inside the client, even if the window could not grow */
        RECT cr;
        GetClientRect(g_hwnd, &cr);
        if (cr.right > 0 && cr.bottom > 0) canvasFromClient(cr.right, cr.bottom);
    }
    redraw();
    for (int i = 0; i < LK_MAXPTS; i++)
        for (int col = 0; col < 2; col++)
            if (g_cell[i][col]) InvalidateRect(g_cell[i][col], NULL, TRUE);
}

static int defaultDark(void)
{
    HKEY k;
    DWORD v = 1, sz = sizeof v, type;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"AppsUseLightTheme", NULL, &type, (BYTE *)&v, &sz) != ERROR_SUCCESS) v = 1;
        RegCloseKey(k);
    }
    return v == 0;
}

typedef BOOL (WINAPI *PFN_AdjustForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);

static void closeNameEdit(int commit);
static void closeRpmEdit(int commit);
static void frameSize(HWND hwnd, int *fw, int *fh);
static void sizeWindow(HWND hwnd, int center)
{
    PFN_AdjustForDpi adj = (PFN_AdjustForDpi)(void *)GetProcAddress(GetModuleHandleW(L"user32"), "AdjustWindowRectExForDpi");
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    S = g_dpiScale * g_zoom;
    if (center) {                                        /* a small screen (a laptop at 150%): smaller text so it fits, and no bigger than the screen */
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int fw, fh;
        frameSize(hwnd, &fw, &fh);
        float zw = (wa.right - wa.left - fw) / (WIN_W_BASE * g_dpiScale), zh = (wa.bottom - wa.top - fh) / (g_winHBase * g_dpiScale);
        float zf = zw < zh ? zw : zh;
        if (g_zoom > zf) { g_zoom = zf < 0.7f ? 0.7f : zf; S = g_dpiScale * g_zoom; }
        if (g_winW * S > wa.right - wa.left - fw) g_winW = (int)((wa.right - wa.left - fw) / S);
        if (g_winH * S > wa.bottom - wa.top - fh) g_winH = (int)((wa.bottom - wa.top - fh) / S);
        if (g_winW < WIN_W_BASE) g_winW = WIN_W_BASE;
        if (g_winH < g_winHBase) g_winH = g_winHBase;
        g_colW = (g_winW - LCOL - RMARG - 18) / 2;
    }
    RECT r = { 0, 0, (LONG)(WIN_W * S + 0.5f), (LONG)(g_winH * S + 0.5f) };
    if (adj) adj(&r, style, FALSE, 0, (UINT)(g_dpiScale * 96));
    else AdjustWindowRectEx(&r, style, FALSE, 0);
    int w = r.right - r.left, h = r.bottom - r.top;
    if (center) {                                        /* 2.9.151: a first window no taller than 3/4 of the screen (the page scales to fit) */
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int maxH = (wa.bottom - wa.top) * 3 / 4, maxW = (wa.right - wa.left) * 3 / 4;
        if (h > maxH) { w = w * maxH / h; h = maxH; }
        if (w > maxW) { h = h * maxW / w; w = maxW; }
    }
    if (center) {
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int y = wa.top + (wa.bottom - wa.top - h) / 2;
        if (y < wa.top) y = wa.top;
        SetWindowPos(hwnd, NULL, wa.left + (wa.right - wa.left - w) / 2, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        SetWindowPos(hwnd, NULL, 0, 0, w, h, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    }
    g_cacheOk = 0;
}

/* window frame size around the client area, at the current DPI */
static void frameSize(HWND hwnd, int *fw, int *fh)
{
    PFN_AdjustForDpi adj = (PFN_AdjustForDpi)(void *)GetProcAddress(GetModuleHandleW(L"user32"), "AdjustWindowRectExForDpi");
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    RECT r = { 0, 0, 100, 100 };
    if (adj) adj(&r, style, FALSE, 0, (UINT)(g_dpiScale * 96));
    else AdjustWindowRectEx(&r, style, FALSE, 0);
    *fw = r.right - r.left - 100;
    *fh = r.bottom - r.top - 100;
}

/* the smallest the window may get: the base layout at the current zoom, but never more than the screen's work area */
static void minTrack(HWND hwnd, int *mw, int *mh)
{
    int fw, fh;
    frameSize(hwnd, &fw, &fh);
    float sb = g_dpiScale * g_zoom * 0.5f;              /* 2.9.142: down to half size; below the base size the page scales down */
    *mw = (int)(WIN_W_BASE * sb + 0.5f) + fw;
    *mh = (int)(g_winHBase * sb + 0.5f) + fh;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    if (*mw > wa.right - wa.left) *mw = wa.right - wa.left;
    if (*mh > wa.bottom - wa.top) *mh = wa.bottom - wa.top;
}
/* the logical canvas from the client size: at least the base layout; the two columns share any extra width */
static void canvasFromClient(int cw, int ch)
{
    /* bigger than the base layout: more room at the same text size. Smaller: the whole page scales down to fit */
    float sb = g_dpiScale * g_zoom, fw = cw / (WIN_W_BASE * sb), fh = ch / (g_winHBase * sb), f = fw < fh ? fw : fh;
    S = f < 1 ? sb * f : sb;
    int w = (int)(cw / S), h = (int)(ch / S);
    g_winW = w > WIN_W_BASE ? w : WIN_W_BASE;
    g_winH = h > g_winHBase ? h : g_winHBase;
    g_colW = (g_winW - LCOL - RMARG - 18) / 2;
    if (g_colW < COLW_BASE) g_colW = COLW_BASE;
}
#define ZOOM_MIN 0.7f
#define ZOOM_MAX 1.6f
static void setZoom(HWND hwnd, float z)
{
    if (z < ZOOM_MIN) z = ZOOM_MIN;
    if (z > ZOOM_MAX) z = ZOOM_MAX;
    if (fabsf(z - g_zoom) < 0.001f) return;
    if (g_edit) closeNameEdit(1);
    if (g_rpmEdit) closeRpmEdit(1);
    g_zoom = z;
    S = g_dpiScale * g_zoom;
    regSet(L"Zoom2", (DWORD)(g_zoom * 100 + 0.5f));
    RECT rc;
    GetClientRect(hwnd, &rc);
    int mw, mh;
    minTrack(hwnd, &mw, &mh);
    RECT wr;
    GetWindowRect(hwnd, &wr);
    if (!IsZoomed(hwnd) && (wr.right - wr.left < mw || wr.bottom - wr.top < mh))   /* grow to fit the bigger text */
        SetWindowPos(hwnd, NULL, 0, 0, wr.right - wr.left < mw ? mw : wr.right - wr.left, wr.bottom - wr.top < mh ? mh : wr.bottom - wr.top,
                     SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
    GetClientRect(hwnd, &rc);
    canvasFromClient(rc.right, rc.bottom);
    g_cacheOk = 0;
    redraw();
}

static void relayout(void)
{
    /* the client size is fixed at the reserved height; a tab switch or a new sensor row must not resize.
     * WM_DPICHANGED calls sizeWindow directly (same g_winH, new scale). */
}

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

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_wmTaskbarCreated && msg == g_wmTaskbarCreated) { g_trayOk = 0; trayEnsure(hwnd); return 0; }   /* Explorer (re)started */
    if (msg == g_msgShow && g_msgShow) { showWin(hwnd); return 0; }
    switch (msg) {
    case WM_MEASUREITEM: if (menuMeasure(hwnd, (MEASUREITEMSTRUCT *)lp)) return TRUE; break;
    case WM_DRAWITEM: if (menuDraw((DRAWITEMSTRUCT *)lp)) return TRUE; break;
    case WM_PAINT: {
        RECT ur, pr = pulseRect(), both;
        GetUpdateRect(hwnd, &ur, FALSE);
        UnionRect(&both, &ur, &pr);
        int pulseOnly = EqualRect(&both, &pr);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        paint(hdc, pulseOnly);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DPICHANGED:
        if (g_edit) closeNameEdit(0);
        g_dpiScale = HIWORD(wp) / 96.0f;
        sizeWindow(hwnd, 0);
        redraw();
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {                         /* read-only edits (a locked curve's table) ask with CTLCOLORSTATIC */
        HDC dc = (HDC)wp;
        int id = GetDlgCtrlID((HWND)lp);
        SetTextColor(dc, msg == WM_CTLCOLORSTATIC && id >= 300 ? (COLORREF)(T.dark ? RGB(0x98, 0x98, 0x9F) : RGB(0x67, 0x5F, 0x51)) : T.textRGB);
        SetBkColor(dc, id >= 300 ? T.trackRGB : T.bgRGB);
        return (LRESULT)(id >= 300 ? g_cellBrush : g_editBrush);
    }
    case WM_X_EDIT:
        closeNameEdit((int)wp);
        return 0;
    case WM_X_RPM:
        closeRpmEdit((int)wp);
        return 0;
    case WM_X_TABLE:
        tableCommit();
        if (wp == 1) {
            int idx = (int)lp, row = idx / 2, col = idx % 2;
            if (row < LK_MAXPTS && g_cell[row][col]) { SetFocus(g_cell[row][col]); SendMessageW(g_cell[row][col], EM_SETSEL, 0, -1); }
        }
        return 0;
    case WM_X_TUNE:
        tcUpdate();
        if (g_tcSignIn && tcView()->ok) {                 /* started with Windows: a minute later, show it only if something changed */
            g_tcSignIn = 0;
            if (tcView()->tracked && tcView()->bad) { g_tab = 1; g_hot = H_NONE; showWin(hwnd); return 0; }
        }
        if (g_tab == 1 && IsWindowVisible(hwnd)) redraw();
        return 0;
    case WM_X_FAULT:
        faultMsg(wp, lp);
        if (g_tab == 7) redraw();
        return 0;
    case WM_X_LINK:
        if (lp) { linkScanDone((LinkScan *)lp); free((void *)lp); redraw(); }
        return 0;
    case WM_X_EVT:
        if (lp) { evtNote((EvtNote *)lp); free((void *)lp); }
        return 0;
    case WM_X_UPD: {
        if (wp == 1) {                                   /* the version list arrived: the menu at "Versions" */
            if (!g_verListBusy) { redraw(); return 0; }  /* Settings: the list is on the page */
            g_verListBusy = 0;
            redraw();
            UpdItem it[UPD_LISTMAX];
            int n = updList(it, UPD_LISTMAX);
            if (n <= 0) { logAdd(LG_WARN, L"Couldn't load the version list"); MessageBeep(MB_ICONWARNING); return 0; }
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Install a version (the last releases):");
            AppendMenuW(m, MF_SEPARATOR, 0, NULL);
            for (int i = 0; i < n; i++) {
                wchar_t lb[64];
                int cur = !lstrcmpW(it[i].ver, PANEL_VERSION);
                swprintf(lb, 64, L"%ls%ls%ls", VSHOW(it[i].ver), i == 0 ? L"  (latest)" : L"", cur ? L"  \x2014 installed" : L"");
                AppendMenuW(m, MF_STRING | (cur ? MF_CHECKED | MF_GRAYED : 0), 100 + i, lb);
            }
            POINT pt = { (LONG)(g_verMenuX * S), (LONG)(g_verMenuY * S) };   /* opens upwards, above "Versions" */
            ClientToScreen(hwnd, &pt);
            SetForegroundWindow(hwnd);
            int c = TrackMenuOD(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(m);
            if (c >= 100 && c < 100 + n) {
                logAdd(LG_INFO, L"Installing %ls by hand (now %ls)", VSHOW(it[c - 100].ver), VSHOW(PANEL_VERSION));
                updInstallItem(&it[c - 100]);
                redraw();
            }
            return 0;
        }
        static int lastSt = UPD_NONE;
        wchar_t uv[24], uw[96];
        int us = updState(uv, 24, uw, 96);
        if (us != lastSt) {
            if (us == UPD_AVAILABLE) {
                logAdd(LG_INFO, L"Update available: %ls (now %ls)", VSHOW(uv), VSHOW(PANEL_VERSION));
                if (g_updNow) {                             /* "Check for updates" was clicked: no second click */
                    g_updNow = 0;
                    logAdd(LG_INFO, L"Updating to %ls: downloading", VSHOW(uv));
                    updInstall();
                }
                if (!IsWindowVisible(hwnd)) {               /* in the tray: say so once per version */
                    g_nid.uFlags = NIF_INFO;
                    swprintf(g_nid.szInfoTitle, 64, L"Flux %ls is available", VSHOW(uv));
                    lstrcpyW(g_nid.szInfo, L"Open Flux and click \"Update\" at the bottom.");
                    g_nid.dwInfoFlags = NIIF_INFO;
                    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                }
            }
            if (us == UPD_LATEST || us == UPD_CHECKFAIL) g_updNow = 0;
            if (us == UPD_LATEST) logAdd(LG_INFO, L"Checked for updates: %ls is the latest", VSHOW(PANEL_VERSION));
            else if (us == UPD_CHECKFAIL) logAdd(LG_WARN, L"Couldn't check for updates: %ls", uw);
            else if (us == UPD_FAILED) logAdd(LG_WARN, L"Update to %ls failed: %ls", VSHOW(uv), uw);
            lastSt = us;
        }
        if (us == UPD_READY) {
            /* the new exe is in place: start it (it waits for this one to exit), then exit, giving the fans and the
             * GPU back to BIOS / driver on the way out as on any exit */
            logAdd(LG_INFO, L"Updated to %ls: restarting", VSHOW(uv));
            wchar_t ra[80];
            RECT wr;
            GetWindowRect(hwnd, &wr);
            if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) swprintf(ra, 80, L"--updated --tab=%d --at=%ld,%ld", g_tab, wr.left, wr.top);   /* same page, same place */
            else lstrcpyW(ra, L"--tray --updated");
            if (updRelaunch(ra)) { DestroyWindow(hwnd); return 0; }
            logAdd(LG_WARN, L"Updated to %ls, but it couldn't be started: start Flux again", VSHOW(uv));
        }
        if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) redraw();
        return 0;
    }
    case WM_X_OSD:
        osdUpdate();
        if (g_tab == 4 && IsWindowVisible(hwnd) && !IsIconic(hwnd)) redraw();
        return 0;
    case WM_X_GT:
        gtSetVisible(g_tab == 3 && IsWindowVisible(hwnd) && !IsIconic(hwnd));   /* GPU tab on screen */
        gtUpdate();
        gtEditSync();
        {   /* 1.1.15: a profile Flux applied and the card now has becomes the saved GPU setup on the Volts tab */
            static GtValues pushed;
            const GtView *gv = gtView();
            if (gv->ok && gv->armed && gv->matches && (gv->state == GT_APPLIED || gv->state == GT_REAPPLIED) &&
                memcmp(&pushed, &gv->applied, sizeof pushed)) {
                const GtValues *a = &gv->applied;
                unsigned f = 0;
                if (a->mask >> GK_VOLT & 1) f |= GPU_VOLT;
                if (a->mask >> GK_FMAX & 1) f |= GPU_CLK;
                if (a->mask >> GK_POWER & 1) f |= GPU_POWER;
                if (a->mask >> GK_VRAM & 1) f |= GPU_VRAM;
                pushed = *a;
                tcGpuApplied(f, a->val[GK_VOLT], a->val[GK_FMAX], a->val[GK_POWER], a->val[GK_VRAM]);
            }
        }
        if (g_tab == 3 && IsWindowVisible(hwnd) && !IsIconic(hwnd) && !g_dragSlider) redraw();
        return 0;
    case WM_X_FANS:
        fanUpdate();
        osdSetCpu(fanView()->src[FSRC_CPU]);
        {   /* 1.1.17: the NVMe boost starting and ending goes to the log */
            static int was;
            const FanView *bv = fanView();
            if (bv->ok && !!bv->nvmeBoost != was) {
                was = !!bv->nvmeBoost;
                wchar_t dt[16], ct[16];
                fmtTemp(bv->nvmeSrc >= 0 ? bv->src[bv->nvmeSrc] : NAN, dt);
                fmtTemp(bv->src[FSRC_CPU], ct);
                if (was) logAdd(LG_INFO, L"Front fans +%d%%: %ls is at %ls while the CPU is cool (%ls)", bv->nvmeBoost,
                                bv->nvmeSrc >= 0 ? bv->srcName[bv->nvmeSrc] : L"an NVMe drive", dt, ct);
                else logAdd(LG_INFO, L"Front fans back to their curve (CPU %ls)", ct);
            }
        }
        {   /* 1.1.21: GPU hotspot over 98 C, or more than 30 C over the edge: the alarm and a voice. Held 5 s, so a single odd reading
             * or the first seconds of a load don't set it off; again only after it has been 3 C below for a minute, and at most
             * every 5 min. A stuck or missing reading never sets it off. */
            static ULONGLONG since[2], okSince[2], last[2];
            static int armed[2] = { 1, 1 };
            const FanView *hv = fanView();
            ULONGLONG nowT = GetTickCount64();
            float hs = hv->ok && hv->srcShow[FSRC_GHOT] && !hv->srcStuck[FSRC_GHOT] ? hv->src[FSRC_GHOT] : NAN;
            float ed = hv->ok && hv->srcShow[FSRC_GEDGE] && !hv->srcStuck[FSRC_GEDGE] ? hv->src[FSRC_GEDGE] : NAN;
            float val[2] = { hs, isnan(hs) || isnan(ed) ? NAN : hs - ed };
            static const float lim[2] = { 98.0f, 30.0f };
            for (int k = 0; k < 2; k++) {
                if (isnan(val[k])) { since[k] = okSince[k] = 0; continue; }
                if (val[k] > lim[k]) {
                    okSince[k] = 0;
                    if (!since[k]) since[k] = nowT;
                    if (armed[k] && nowT - since[k] >= 5000 && (!last[k] || nowT - last[k] >= 300000)) {
                        wchar_t m[160], h[16], e[16];
                        fmtTemp(hs, h); fmtTemp(ed, e);
                        if (k == 0) swprintf(m, 160, L"GPU hotspot is at %ls (over 98\x00B0). Edge %ls", h, e);
                        else swprintf(m, 160, L"GPU hotspot is %.0f\x00B0 over the edge (%ls vs %ls, over 30\x00B0)", val[1], h, e);
                        logAdd(LG_WARN, L"%ls", m);
                        faultSoundSay(k == 0 ? L"G P U hotspot is too hot. Check logs." : L"G P U hotspot delta is too high. Check logs.");
                        faultAlarm(2, k == 0 ? L"GPU hotspot too hot" : L"GPU hotspot gap too big", m);
                        armed[k] = 0; last[k] = nowT;
                    }
                } else {
                    since[k] = 0;
                    if (val[k] <= lim[k] - 3.0f) { if (!okSince[k]) okSince[k] = nowT; if (nowT - okSince[k] >= 60000) armed[k] = 1; }
                    else okSince[k] = 0;
                }
            }
        }
        if (g_tab == 2 && IsWindowVisible(hwnd) && !IsIconic(hwnd)) { relayout(); if (g_drag < 0 && !g_dragSlider) redraw(); }
        else if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
            /* the header's GPU temperature: other tabs redraw only when the shown value changes */
            static wchar_t lastG[24];
            const FanView *fv = fanView();
            wchar_t g[24];
            fmtTemp(fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN, g);
            if ((g_tab == 1 || lstrcmpW(g, lastG)) && !g_dragSlider && g_drag < 0) { lstrcpyW(lastG, g); redraw(); }
        }
        return 0;
    case WM_X_AUTOST:
        g_autostart = (int)wp;
        if (lp) MessageBoxW(hwnd, L"Windows Task Scheduler didn't accept the start-up task, so this is still off.\n\n"
                                  L"Make sure the app runs as administrator (it asks when it starts) and try again.",
                            L"Flux", MB_OK | MB_ICONWARNING);
        redraw();
        return 0;
    case WM_X_STATUS: {
        int oldN = g_ntgt;
        lkGetStatus(&g_st);
        fanSetExternal(g_st.cpu, g_st.state == LK_OK ? g_st.liquid : NAN);
        {                                                /* LED heat test: keep the result, log every step and how it ended */
            static int lastCal = -1, lastDone = 0, resumeChecked = 0;
            static const wchar_t *const stepName[7] = { L"LEDs off", L"Red", L"Green", L"Blue", L"White 50%", L"White 100%", L"LEDs off again" };
            LkCalStatus cs;
            if (!resumeChecked && g_st.state == LK_OK) {  /* a test cut short (an update, a crash): carry on by itself */
                int st = 0, age = 0;
                resumeChecked = 1;
                if (lkCalSaved(&st, &age)) {
                    lkCalResume();
                    logAdd(LG_INFO, L"LED heat: carrying on with the test from step %d (%d min since it was cut short)", st + 1, age);
                }
            }
            lkCalGet(&cs);
            if (cs.done > lastDone && cs.done <= 7) {
                for (int i = lastDone; i < cs.done; i++)
                    logAdd(LG_INFO, L"LED heat: step %d (%ls) %.2f\x00B0%ls", i + 1, stepName[i], cs.val[i], cs.estimated[i] ? L" (from its curve)" : L"");
            }
            lastDone = cs.state == CAL_RUNNING || cs.done > lastDone ? cs.done : lastDone;
            if (cs.state != CAL_RUNNING && cs.state != lastCal && lastCal == CAL_RUNNING) lastDone = 0;
            if (cs.state != lastCal) {
                if (lastCal == CAL_RUNNING && cs.state == CAL_DONE) {
                    LedCal lc;
                    lkGetLedCal(&lc);
                    ledCalSave(&lc);
                }
                if (lastCal == CAL_RUNNING && cs.state != CAL_RUNNING) logAdd(cs.state == CAL_DONE ? LG_INFO : LG_WARN, L"LED heat: %ls", cs.msg);
                lastCal = cs.state;
            }
        }
        buildTargets();
        trayTip();
        if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
            relayout();
            if (g_drag < 0 && !g_dragSlider) redraw();
            else if (oldN != g_ntgt) redraw();
        }
        return 0;
    }
    case WM_X_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) showWin(hwnd);
        else if (LOWORD(lp) == WM_RBUTTONUP) trayMenu(hwnd);
        return 0;

    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / S, y = GET_Y_LPARAM(lp) / S;
        if (g_drag >= 0) { dragPoint(g_drag, x, y); return 0; }
        if (gtDragKey() >= 0) { gtSlider(gtDragKey(), x); return 0; }
        if (g_dragSlider) { setSlider(g_dragSlider, x); return 0; }
        int val, h = hitTest(x, y, &val);
        if (h != g_hot || val != g_hotSeg) {
            g_hot = h; g_hotSeg = val;
            g_cacheOk = 0;
            InvalidateRect(hwnd, NULL, FALSE);
            TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&t);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hot && g_drag < 0 && !g_dragSlider) { g_hot = H_NONE; g_hotSeg = -1; g_cacheOk = 0; InvalidateRect(hwnd, NULL, FALSE); }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            LPCWSTR c = IDC_ARROW;
            if ((g_hot == H_POINT && g_cvEdit) || g_drag >= 0) c = IDC_SIZEALL;
            else if (g_hot == H_GRAPH && g_cvEdit) c = IDC_CROSS;
            else if (g_hot) c = IDC_HAND;
            SetCursor(LoadCursorW(NULL, c));
            return TRUE;
        }
        break;
    case WM_LBUTTONDBLCLK: {
        float x = GET_X_LPARAM(lp) / S, y = GET_Y_LPARAM(lp) / S;
        int val, h = hitTest(x, y, &val);
        if (h == H_GRAPH && g_view == 0 && g_cvEdit) {
            int t = (int)floorf(x2t(x) + 0.5f), v = (int)((PY1 - y) / (PY1 - PY0) * 100 + 0.5f);
            addPoint(t, v);
            return 0;
        }
        if (h == H_POINT || h == H_GRAPH) return 0;
    }   /* fall through: a double click elsewhere acts as a click */
    /* FALLTHRU */
    case WM_LBUTTONDOWN: {
        if (g_edit || g_rpmEdit) SetFocus(hwnd);
        float x = GET_X_LPARAM(lp) / S, y = GET_Y_LPARAM(lp) / S;
        int val, h = hitTest(x, y, &val);
        if (h != H_NONE && GetFocus() != hwnd) SetFocus(hwnd);   /* commits a table box */
        if (gtLocked() && (h == H_GTSLIDER || h == H_GTSTEP || h == H_GTSTART || h == H_GTCUR || h == H_GTSLOT ||
                           h == H_GTSAVE || h == H_GTCLEAR || h == H_GTAPPLY || h == H_GTRESET || h == H_GTAUTO)) return 0;   /* the GPU tab's lock */
        if (g_tab == 0 && g_curveTab == 1 && curProf()->pumpMode != PUMP_CURVE &&
            (h == H_POINT || h == H_GRAPH || h == H_ADDPT || h == H_DELPT)) return 0;
        if (!g_cvEdit && (h == H_POINT || h == H_GRAPH || h == H_ADDPT || h == H_DELPT)) return 0;   /* the curve is locked */
        Light *L = curLight();
        Profile *p = curProf();
        switch (h) {
        case H_THEME: applyTheme(!T.dark); regSet(L"Theme", (DWORD)T.dark); break;   /* the footer switch: light <-> dark */
        case H_TAB:
            if (val == 5 && g_tab != 5) updLoadList();      /* Settings lists the last releases */
            if (val >= 0 && val < 5) val = kTabOrder[val];
            if (val == 7) { if (g_hotAlert) { g_hotAlert = 0; regSet(L"HotAlertOn", 0); } g_logUnseen = 0; }
            if (val >= 0 && val != g_tab) {
                cvStop();
                if (g_edit) closeNameEdit(1); if (g_rpmEdit) closeRpmEdit(1);
                g_tab = val;
                g_hot = H_NONE;
                redraw();
            }
            break;
        case H_TCSAVE:
            if (tcView()->bad && tcView()->tracked &&
                MessageBoxW(hwnd, L"Some values are different from what you saved before.\n\n"
                                  L"Save what is applied right now as your setup instead?",
                            L"Flux", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
            tcSaveBaseline();
            g_tcSavedAt = GetTickCount();
            if (!g_tcSavedAt) g_tcSavedAt = 1;
            SetTimer(hwnd, TIMER_TCSAVED, 1900, NULL);
            redraw();
            break;
        case H_TCCHECK: tcRecheck(); break;
        case H_TCINFO:
            MessageBoxW(hwnd, L"The CPU/RAM tab reads the Curve Optimizer values straight from the CPU through PawnIO, "
                              L"the small signed driver LibreHardwareMonitor installs.\n\n"
                              L"\x2022 Install LibreHardwareMonitor once (it sets up PawnIO), and\n"
                              L"\x2022 run Flux as administrator (it asks when it starts).",
                        L"Flux", MB_OK | MB_ICONINFORMATION);
            break;
        case H_FMASTER:                                  /* in Settings since 2.9.8x: changed() only reached the fans from the Fans tab */
            g_fcfg.master = !g_fcfg.master;
            fanSetCfg(&g_fcfg);
            saveFanCfg();
            logAdd(LG_INFO, L"Fan control: %ls", g_fcfg.master ? L"on" : L"off");
            redraw();
            break;
        case H_FGQUIET:
            if ((val == 0 || val == 1) && val != g_gpuQuiet) { gpuQuietSet(val); logAdd(LG_INFO, L"GPU fan curve: %ls", g_gpuQuiet ? L"Quiet" : L"Normal"); redraw(); }
            break;
        case H_FRPM: openRpmEdit((val >= 0 && val <= FAN_NT ? val : FT_CHASSIS)); break;
        case H_FSLIDER: {
            int t = (val >= 0 && val <= FAN_NT ? val : FT_CHASSIS);
            rpmStop(t);
            g_dragSlider = FDRAG(t); g_fmanDrag = -1; g_fmanT = t; SetCapture(hwnd); setSlider(g_dragSlider, x);
            break;
        }
        case H_FAUTO:
            rpmStop((val >= 0 && val <= FAN_NT ? val : FT_CHASSIS));
            if (val == FT_AIO) lkSetFanManual(-1); else fanSetManual(val >= 0 && val < FAN_NT ? val : FT_CHASSIS, -1);
            g_fmanDrag = -1; redraw(); break;
        case H_GTLOCK: gtLocked(); g_gtLock = !g_gtLock; redraw(); break;
        case H_GTSLIDER: if (val >= 0 && val < GK_N) { gtEditSync(); g_dragSlider = GT_DRAG0 + val; SetCapture(hwnd); gtSlider(val, x); } break;
        case H_GTSTEP:
            if (val >= 0 && val < 2 * GK_N) { gtEditSync(); int k = val / 2; gtSetVal(k, gtShown(k) + (val % 2 ? 1 : -1) * kGtStep[k], 1); }
            break;
        case H_GTSTART:
            gtEditSync();
            if (!g_gtEdit.atStartup && MessageBoxW(hwnd, L"Apply this profile every time Flux starts (and after sleep)?\n\n"
                                                        L"Turn this on only after the values held up in a stress test and in games. "
                                                        L"If the driver crashes, Flux stops applying until you press Apply again.",
                                                  L"Flux", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
            g_gtEdit.atStartup = !g_gtEdit.atStartup; gtSetProfile(&g_gtEdit); redraw();
            break;
        case H_GTCUR: {
            const GtView *gv = gtView();
            gtEditSync();
            /* the card's current values for the keys already in the profile and for any key that is not at stock */
            for (int k = 0; k < GK_N; k++)
                if (gv->cur.has[k] && (gtSet(k) || !gv->cur.hasDef[k] || gv->cur.val[k] != gv->cur.def[k])) {
                    g_gtEdit.cur.val[k] = gv->cur.val[k]; g_gtEdit.cur.mask |= 1u << k;
                }
            gtSetProfile(&g_gtEdit); redraw();
            break;
        }
        case H_GTSLOT:
            if (val >= 0 && val < GT_SLOTS) {
                gtEditSync();
                g_gtEdit.slot = val;
                if (g_gtEdit.slots[val].mask) g_gtEdit.cur = g_gtEdit.slots[val];   /* exactly the slot's keys */
                gtSetProfile(&g_gtEdit); redraw();
            }
            break;
        case H_GTSAVE: gtEditSync(); g_gtEdit.slots[g_gtEdit.slot] = g_gtEdit.cur; gtSetProfile(&g_gtEdit); redraw(); break;
        case H_GTCLEAR: gtEditSync(); memset(&g_gtEdit.slots[g_gtEdit.slot], 0, sizeof g_gtEdit.slots[0]); gtSetProfile(&g_gtEdit); redraw(); break;
        case H_GTAPPLY: gtEditSync(); gtSetProfile(&g_gtEdit); gtApplyNow(); break;
        case H_GTAUTO: if (val >= 0 && val < GK_N) { gtEditSync(); g_gtEdit.cur.mask &= ~(1u << val); gtSetProfile(&g_gtEdit); redraw(); } break;
        case H_RTSSSTART: osdStartRtss(); break;
        case H_LOGS:                                     /* the Logs page (2.9.130); the old window stays for the full text */
            if (g_hotAlert) { g_hotAlert = 0; regSet(L"HotAlertOn", 0); }
            g_logUnseen = 0;
            if (g_tab != 7) { cvStop(); if (g_edit) closeNameEdit(1); if (g_rpmEdit) closeRpmEdit(1); g_tab = 7; g_hot = H_NONE; }
            redraw();
            break;
        case H_LOGFULL: logShow(); break;
        case H_LOGCLEAR:                                 /* 1.1.13: a problem that is dealt with (a dead USB drive taken out) can go */
            if (MessageBoxW(hwnd, L"Clear the log, and count the Windows log's problems only from now on?\n\nThe warranty report keeps its history.",
                            L"Flux", MB_YESNO | MB_ICONQUESTION) == IDYES) logClearAll();
            break;
        case H_REPORT: reportMake(); break;
        case H_FCHECK: {
            wchar_t sp[8];
            if (faultCheckBusy(sp, 8)) { faultCheckStop(); redraw(); break; }
            const FanView *fv = fanView();
            if (recOn() || (fv->ok && fv->gUse >= 60)) {
                MessageBoxW(hwnd, L"The full check loads the CPU, the memory and the drives for about a minute. Close the game (or stop the recording) first.", L"Flux", MB_OK | MB_ICONINFORMATION);
                break;
            }
            faultCheckStart(); redraw();
            break;
        }
        case H_FSOUND: faultSoundSet(!faultSoundOn()); redraw(); break;
        case H_FTEST: faultSoundDrive(); faultSound(2, 1); break;   /* with the voice, as for a drive */
        case H_FACCEPT: faultAccept(); logAdd(LG_INFO, L"The values of today are the new normal"); redraw(); break;
        case H_LOGFILT: if (val == 0 || val == 1) { g_logFilt = val; redraw(); } break;
        case H_UPDCHECK: g_updNow = 1; updCheckNow(); redraw(); break;   /* found: install at once (asked for by this click) */
        case H_UPDLOCK: {
            int on = !updLocked();
            updSetLocked(on);
            regSet(L"UpdLocked", (DWORD)on);
            logAdd(LG_INFO, on ? L"Updates locked to %ls (no checks)" : L"Updates unlocked (checks every 6 hours)", VSHOW(PANEL_VERSION));
            if (!on) updCheckNow();
            redraw();
            break;
        }
        case H_UPDVERS:
            g_verListBusy = 1;
            updLoadList();
            redraw();
            break;
        case H_UPDATE: {
            wchar_t uv[24];
            updState(uv, 24, NULL, 0);
            logAdd(LG_INFO, L"Updating to %ls: downloading", VSHOW(uv));
            updInstall();
            redraw();
            break;
        }
        case H_CVEDIT: g_cvSnapPtr = curCurve(); g_cvSnap = *g_cvSnapPtr; g_cvEdit = 1; syncTable(); redraw(); break;
        case H_CVDONE: cvStop(); redraw(); break;
        case H_CVREVERT:
            if (g_cvEdit && g_cvSnapPtr) { *g_cvSnapPtr = g_cvSnap; changed(); fillCells(); redraw(); }
            break;
        case H_STATUS: if (val >= 0 && val <= 4 && val != g_tab) { if (g_edit) closeNameEdit(1); if (g_rpmEdit) closeRpmEdit(1); g_tab = val; g_hot = H_NONE; redraw(); } break;
        case H_OSDON: g_osd.on = !g_osd.on; saveOsd(); redraw(); break;
        case H_OSDITEM: if (val >= 0 && val < OI_N) { g_osd.mask ^= 1u << val; saveOsd(); redraw(); } break;
        case H_GTRESET:
            if (MessageBoxW(hwnd, L"Set the values Flux changes (the profile's) back to the card's stock values?",
                            L"Flux", MB_OKCANCEL | MB_ICONQUESTION) == IDOK) gtResetStock();
            break;
        case H_FEN: if (val >= 0 && val < FAN_NT) { g_fcfg.en[val] = !g_fcfg.en[val]; changed(); } break;
        case H_FCURVE: if (val >= 0 && val < 4 && ((curveMask() >> val) & 1)) val = kCurveOrder[val]; else break;
            if (val >= 0 && val <= FC_PUMP && val != g_fcurve) { SetFocus(hwnd); g_fcurve = val; redraw(); } break;
        case H_FSENSOR: fanSensorMenu(hwnd); break;
        case H_HDR: {                                    /* what a board header follows (2.9.156) */
            const FanView *fv = fanView();
            if (val < 0 || val >= FAN_MAXCH || !fv->canRole) break;
            HMENU m = CreatePopupMenu();
            wchar_t b[80];
            swprintf(b, 80, L"%ls curve", g_fcfg.c[FT_CPU].name); AppendMenuW(m, MF_STRING | (fv->role[val] == HR_CPU ? MF_CHECKED : 0), 1 + HR_CPU, b);
            swprintf(b, 80, L"%ls curve", g_fcfg.c[FT_CHASSIS].name); AppendMenuW(m, MF_STRING | (fv->role[val] == HR_CASE ? MF_CHECKED : 0), 1 + HR_CASE, b);
            AppendMenuW(m, MF_STRING | (fv->role[val] == HR_FULL ? MF_CHECKED : 0), 1 + HR_FULL, L"Always full speed (choose this for a pump)");
            AppendMenuW(m, MF_SEPARATOR, 0, NULL);
            AppendMenuW(m, MF_STRING | (fv->role[val] == HR_BIOS ? MF_CHECKED : 0), 1 + HR_BIOS, L"Leave it to the BIOS");
            POINT pt;
            GetCursorPos(&pt);
            int c = TrackMenuOD(m, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL) - 1;
            DestroyMenu(m);
            if (c < 0 || c >= HR_N || c == fv->role[val]) break;
            if ((c == HR_CASE || c == HR_CPU) && fv->ch[val].rpm > 2400 &&
                MessageBoxW(hwnd, L"This one turns very fast: it looks like a pump. A pump must not be slowed down by a fan curve.\n\nGive it the curve anyway?", L"Flux", MB_OKCANCEL | MB_ICONWARNING) != IDOK) break;
            unsigned char ro[FAN_MAXCH];
            for (int i = 0; i < FAN_MAXCH; i++) ro[i] = (unsigned char)fv->role[i];
            ro[val] = (unsigned char)c;
            fanSetRoles(ro);
            HKEY k;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, L"HdrRole", 0, REG_BINARY, ro, sizeof ro);
                RegCloseKey(k);
            }
            static const wchar_t *const rn[HR_N] = { L"the BIOS", L"the case curve", L"the CPU curve", L"full speed" };
            logAdd(LG_INFO, L"%ls: now on %ls%ls", fv->ch[val].name, rn[c], g_fcfg.master ? L"" : L" (once Fan control is on in Settings)");
            redraw();
            break;
        }
        case H_AIOGONE:
            g_hwCache[0] = 0; regSet(L"AioSeen", 0);
            logAdd(LG_INFO, L"The AIO page is put away; it comes back by itself if the hub is connected again");
            tabFix(); redraw();
            break;
        case H_FADV: {                                   /* hysteresis, response, max, start delay */
            if (g_fcurve >= FAN_NT) break;
            FanCurve *f = &g_fcfg.c[g_fcurve];
            static const int hv[6] = { 0, 1, 2, 3, 5, 8 }, rv[6] = { 0, 1, 3, 5, 10, 20 }, mv[6] = { 50, 60, 70, 80, 90, 100 }, dv[6] = { 0, 10, 20, 30, 60, 120 };
            HMENU m = CreatePopupMenu(), mh = CreatePopupMenu(), mr = CreatePopupMenu(), mm = CreatePopupMenu(), md = CreatePopupMenu();
            wchar_t b[48];
            for (int i = 0; i < 6; i++) {
                swprintf(b, 48, L"%d\x00B0" L"C", hv[i]); AppendMenuW(mh, MF_STRING | (f->hyst == hv[i] ? MF_CHECKED : 0), 100 + i, b);
                swprintf(b, 48, L"%d s", rv[i]); AppendMenuW(mr, MF_STRING | (f->resp == rv[i] ? MF_CHECKED : 0), 200 + i, b);
                swprintf(b, 48, L"%d%%", mv[i]); AppendMenuW(mm, MF_STRING | (f->maxSpd == mv[i] ? MF_CHECKED : 0), 300 + i, b);
                swprintf(b, 48, L"%d s", dv[i]); AppendMenuW(md, MF_STRING | (g_fcfg.delay == dv[i] ? MF_CHECKED : 0), 400 + i, b);
            }
            AppendMenuW(m, MF_POPUP, (UINT_PTR)mh, L"Hysteresis (change only past this)");
            AppendMenuW(m, MF_POPUP, (UINT_PTR)mr, L"Response (wait this long)");
            AppendMenuW(m, MF_POPUP, (UINT_PTR)mm, L"Max speed");
            AppendMenuW(m, MF_POPUP, (UINT_PTR)md, L"Start delay (all fans, after Windows starts)");
            POINT pt;
            GetCursorPos(&pt);
            int c = TrackMenuOD(m, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(m);
            if (c >= 100 && c < 106) f->hyst = hv[c - 100];
            else if (c >= 200 && c < 206) f->resp = rv[c - 200];
            else if (c >= 300 && c < 306) f->maxSpd = mv[c - 300];
            else if (c >= 400 && c < 406) g_fcfg.delay = dv[c - 400];
            else break;
            changed();
            break;
        }
        case H_FSTEP: if (val >= 0) fanStep(val / 2, val % 2); break;
        case H_FCOPY: {
            static wchar_t dg[24576];
            fanDiag(dg, 24576);
            { wchar_t fd[3000]; faultDiag(fd, 3000); StringCchCatW(dg, 24576, L"\r\n"); StringCchCatW(dg, 24576, fd); }
            copyWide(hwnd, dg);
            break;
        }
        case H_TESTCOPY: testCopy(hwnd, val); redraw(); break;
        case H_SIMBOX: if (val == 0 || val == 1) openSimEdit(val); break;
        case H_SIMAPPLY: {
            if (g_rpmEdit && g_rpmEditT >= 100) closeRpmEdit(1);
            wchar_t m[80] = L"";
            for (int i = 0; i < 2; i++) {
                g_simOn[i] = g_simVal[i] >= 0;
                if (g_simOn[i]) { wchar_t p[32]; swprintf(p, 32, L"%ls%ls %d\x00B0", m[0] ? L", " : L"", i ? L"liquid" : L"GPU", g_simVal[i]); lstrcatW(m, p); }
            }
            simPush();
            if (m[0]) logAdd(LG_INFO, L"Simulator: %ls", m);
            redraw();
            break;
        }
        case H_SIMRESET:
            if (g_rpmEdit && g_rpmEditT >= 100) closeRpmEdit(0);
            if (g_simOn[0] || g_simOn[1]) logAdd(LG_INFO, L"Simulator: reset, the fans follow the real temperatures");
            g_simOn[0] = g_simOn[1] = 0;
            g_simVal[0] = g_simVal[1] = -1;                  /* the fields empty again */
            simPush();
            redraw();
            break;
        case H_GTCOPY: {
            static wchar_t dg[2560];
            gpuTuneDiag(dg, 2048);
            copyWide(hwnd, dg);
            break;
        }
        case H_TARGET: if (val >= 0 && val < g_ntgt) { g_tgtSel = val; redraw(); } break;
        case H_SIZESEG:
            if (val >= 0 && val < 5) { static const float zv[5] = { 0.8f, 0.9f, 1.0f, 1.1f, 1.25f }; setZoom(hwnd, zv[val]); }
            break;
        case H_THEMESEG:
            if (val >= 0 && val <= 6) {                  /* Line, List, Ink, Dark, Light, Grid, Cards */
                int mode = val == 0 ? 5 : val == 1 ? 4 : val == 2 ? 3 : val == 3 ? 1 : val == 4 ? 0 : val == 5 ? 6 : 7;
                applyTheme(mode);
                regSet(L"Theme", (DWORD)mode);
            }
            break;
        case H_VERINST: {
            UpdItem it[UPD_LISTMAX];
            int n = updList(it, UPD_LISTMAX);
            if (val < 0 || val >= n) break;
            wchar_t q[160];
            swprintf(q, 160, L"Install Flux %ls now? Flux restarts with it.", VSHOW(it[val].ver));
            if (MessageBoxW(hwnd, q, L"Flux", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
            logAdd(LG_INFO, L"Installing %ls from Settings (now %ls)", VSHOW(it[val].ver), VSHOW(PANEL_VERSION));
            updInstallItem(&it[val]);
            redraw();
            break;
        }
        case H_RADROW: {                                 /* name / how many */
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, 1, L"Name them\x2026");
            AppendMenuW(m, MF_SEPARATOR, 0, NULL);
            AppendMenuW(m, MF_STRING | (g_radCount == 1 ? MF_CHECKED : 0), 11, L"1 fan on the header");
            AppendMenuW(m, MF_STRING | (g_radCount == 2 ? MF_CHECKED : 0), 12, L"2 fans (Y-splitter)");
            AppendMenuW(m, MF_STRING | (g_radCount == 3 ? MF_CHECKED : 0), 13, L"3 fans");
            if (g_radName[0]) { AppendMenuW(m, MF_SEPARATOR, 0, NULL); AppendMenuW(m, MF_STRING, 2, L"Back to \"Radiator fans\""); }
            POINT pt;
            GetCursorPos(&pt);
            int c = TrackMenuOD(m, TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(m);
            if (c == 1) openNameEditAt(1);
            else if (c == 2) { g_radName[0] = 0; regStr(L"RadName", NULL, 0, L""); }
            else if (c >= 11 && c <= 13) { g_radCount = c - 10; regSet(L"RadCount", (DWORD)g_radCount); }
            redraw();
            break;
        }
        case H_REC:
            if (val == 9) recStop(L"stopped by you");
            else if (val >= 1 && val <= TEST_N && !g_rec.on) {
                if (g_tr[val - 1].valid && MessageBoxW(hwnd, L"Run this test again? Its earlier result is replaced.", L"Tests",
                                                       MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
                recStart(val - 1);
            }
            redraw();
            break;
        case H_LEDCORR: {
            int on = !g_st.ledCorr;
            lkSetLedCorr(on);
            g_st.ledCorr = on;
            regSet(L"LedCorr", (DWORD)on);
            logAdd(LG_INFO, L"LED heat: taken off the liquid %ls", on ? L"on" : L"off");
            redraw();
            break;
        }
        case H_LEDCAL: {
            LkCalStatus cs;
            lkCalGet(&cs);
            if (cs.state == CAL_RUNNING) lkCalCancel();
            else if (MessageBoxW(hwnd, L"Flux will measure how much the pump's LEDs warm the liquid sensor.\n\n"
                                 L"Leave the PC idle for about 60\x2013" L"90 minutes (no games, no heavy work); each step waits until the liquid has settled. Flux turns the LEDs off, "
                                 L"then red, green, blue, white 50% and white 100%, waiting each time for the liquid to settle, "
                                 L"and holds the pump and fans steady meanwhile. Your lighting comes back at the end.\n\nStart now?",
                                 L"Calibrate LED heat", MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) {
                lkCalStart();
                logAdd(LG_INFO, L"LED heat calibration started");
            }
            redraw();
            break;
        }
        case H_GOCURVES:
            cvStop();
            g_tab = 2;
            g_fcurve = curProf()->pumpMode == PUMP_CURVE ? FC_PUMP : FT_CPU;
            g_hot = H_NONE;
            relayout();
            redraw();
            break;
        case H_RGBON:                                    /* RGB on / off: off keeps the last effect to come back to */
            if (L->fx != FX_OFF) { regSet(L"LastFx", L->fx); L->fx = FX_OFF; }
            else {
                int f = (int)regGet(L"LastFx", FX_STATIC);
                L->fx = (unsigned char)(f >= 0 && f < FX_OFF ? f : FX_STATIC);
            }
            g_slot = 0;
            relayout();
            changed();
            break;
        case H_FX: case H_FX2: case H_FX3: case H_FX4: {
            if (val < 0) break;
            int idx = val + (h == H_FX2 ? 4 : h == H_FX3 ? 8 : h == H_FX4 ? 12 : 0);
            int fx = FXORDER[idx < FX_COUNT ? idx : 0];
            if (L->fx != fx) {
                int wasBg = lkFxBackground(L->fx);
                if (lkFxBackground(fx) && !wasBg) L->color2 = 0x000000;          /* new background starts dark */
                else if (!lkFxBackground(fx) && wasBg && L->color2 == 0) L->color2 = 0x2F6BFF;
                L->fx = (unsigned char)fx;
                L->palette = PAL_DEFAULT;
                g_slot = 0;
                relayout();
                changed();
            }
            break;
        }
        case H_GROUP: {
            int mode = g_set.sync ? 2 : g_set.linkFans ? 1 : 0;
            if (val < 0 || val == mode) break;
            Light here = *curLight();
            if (mode == 2) {                             /* leaving "All same": everyone starts from it */
                for (int i = 0; i < LK_MAXCH; i++) g_set.ch[i] = g_set.all;
                g_set.fans = g_set.all;
            } else if (mode == 1) {                      /* leaving "Link fans": each fan starts from it */
                for (int i = 0; i < g_st.ndev; i++)
                    if (devIsFan(&g_st.dev[i]) && g_st.dev[i].channel > 0 && g_st.dev[i].channel < LK_MAXCH) g_set.ch[g_st.dev[i].channel] = g_set.fans;
            }
            if (val == 2) { g_set.all = here; g_set.sync = 1; }
            else {
                g_set.sync = 0;
                if (val == 1) {
                    /* start the linked fans from the fan you're on, or the first fan */
                    Light f = g_set.fans;
                    int found = 0;
                    if (g_ntgt && g_tgtSel < g_ntgt && g_tgtCh[g_tgtSel] > 0)
                        for (int i = 0; i < g_st.ndev; i++)
                            if (g_st.dev[i].channel == g_tgtCh[g_tgtSel] && devIsFan(&g_st.dev[i])) { f = here; found = 1; }
                    for (int i = 0; !found && i < g_st.ndev; i++)
                        if (devIsFan(&g_st.dev[i]) && g_st.dev[i].leds && g_st.dev[i].channel > 0 && g_st.dev[i].channel < LK_MAXCH) { f = g_set.ch[g_st.dev[i].channel]; found = 1; }
                    if (mode == 2) f = here;
                    g_set.fans = f;
                }
                g_set.linkFans = (unsigned char)(val == 1);
            }
            buildTargets();
            for (int i = 0; i < g_ntgt; i++) if (g_tgtCh[i] < 0) g_tgtSel = i;   /* jump to "Fans" when linking */
            changed();
            break;
        }
        case H_SLOT: if (val >= 0) { g_slot = val; redraw(); } break;
        case H_SPEED: g_dragSlider = 2; SetCapture(hwnd); setSlider(2, x); break;
        case H_PALETTE: if (val > 0 && val < PAL_COUNT) {
                if (val == PAL_CUSTOM && L->color == L->color2) L->color2 = L->color == 0x2F6BFF ? 0xA855F7 : 0x2F6BFF;
                L->palette = (unsigned char)val;
                g_slot = 0;
                relayout();
                changed();
            }
            break;
        case H_SWATCH:
            if (val == 8) pickCustomColor(hwnd);
            else if (val >= 0) {
                unsigned c = (g_slot == 1 && lkFxBackground(L->fx) && val == 0) ? 0x000000u : SWATCH[val];
                if (g_slot) L->color2 = c; else L->color = c;
                changed();
            }
            break;
        case H_BRIGHT: g_dragSlider = 1; SetCapture(hwnd); setSlider(1, x); break;
        case H_PROFILE: profileMenu(hwnd); break;
        case H_COPY: copySetup(hwnd); break;
        case H_SENSORDD: {
            static const wchar_t *it[2] = { L"Liquid (coolant)", L"CPU" };
            val = popupPick(hwnd, it, 2, p->sensor);
            if (val < 0) break;
        }
        /* fall through */
        case H_SENSOR: if (val >= 0 && p->sensor != val) {
                /* move the points into the new sensor's range, keeping their shape */
                int ol = LK_RANGE[p->sensor][0], oh = LK_RANGE[p->sensor][1];
                int nl = LK_RANGE[val][0], nh = LK_RANGE[val][1];
                for (int k = 0; k < 2; k++) {
                    Curve *c = k ? &p->pump : &p->fan;
                    for (int i = 0; i < c->n; i++) {
                        int xi = c->x[i] < ol ? ol : c->x[i] > oh ? oh : c->x[i];
                        c->x[i] = (unsigned char)(nl + (xi - ol) * (nh - nl) / (oh - ol));
                    }
                    normalizeCurve(c, nl, nh, k ? LK_PUMP_MIN : LK_FAN_MIN);
                }
                p->sensor = (unsigned char)val;
                changed();
            }
            break;
        case H_VIEW: if (val >= 0) { g_view = val; redraw(); } break;
        case H_CURVE: if (val >= 0) { g_curveTab = val; redraw(); } break;
        case H_POINT: g_drag = val; SetCapture(hwnd); redraw(); break;
        case H_GRAPH: {                                 /* click in the graph: move the nearest dot up/down */
            const Curve *c = curCurve();
            int best = 0;
            for (int i = 1; i < c->n; i++) if (fabsf(t2x(c->x[i]) - x) < fabsf(t2x(c->x[best]) - x)) best = i;
            g_drag = best;
            SetCapture(hwnd);
            dragPoint(best, t2x(c->x[best]), y);
            break;
        }
        case H_PUMPDD: {
            static const wchar_t *it[4] = { L"Quiet", L"Balanced", L"Extreme", L"Curve (follows the pump curve)" };
            val = popupPick(hwnd, it, 4, p->pumpMode >= 1 && p->pumpMode <= 3 ? p->pumpMode - 1 : 3);
            if (val < 0) break;
        }
        /* fall through */
        case H_PUMPMODE: if (val >= 0) {
                int m = val == 3 ? PUMP_CURVE : val + 1;
                if (p->pumpMode != m) { p->pumpMode = (unsigned char)m; changed(); }
            }
            break;
        case H_ADDPT: addPoint(-1, 0); break;
        case H_DELPT: delPoint(val); break;
        case H_AUTOSTART: if (g_autostart >= 0) { autostartAsync(g_autostart == 1 ? 2 : 1); g_autostart = -1; redraw(); } break;
        case H_QUITICUE:
            if (MessageBoxW(hwnd, L"Close iCUE now? Flux will take over the lighting and the fan curves.\n\n"
                                  L"To keep it that way, uninstall iCUE (or turn off its \"Start with Windows\").",
                            L"Flux", MB_OKCANCEL | MB_ICONINFORMATION) == IDOK) quitIcue();
            break;
        case H_CPUINFO:
            MessageBoxW(hwnd, L"Flux reads the CPU temperature directly through PawnIO, the small driver "
                              L"LibreHardwareMonitor installs. It shows up when:\n\n"
                              L"\x2022 PawnIO is installed (Settings \x2192 Apps should list it), and\n"
                              L"\x2022 Flux runs as administrator (it asks for this when it starts).\n\n"
                              L"If PawnIO isn't there, LibreHardwareMonitor's Remote Web Server (port 8085) works as a fallback.",
                        L"Flux", MB_OK | MB_ICONINFORMATION);
            break;
        default:
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            break;
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (gtDragKey() >= 0) gtSetProfile(&g_gtEdit);   /* saved when the knob is let go */
        if (g_drag >= 0 || g_dragSlider) {
            g_drag = -1;
            g_dragSlider = 0;
            ReleaseCapture();
            redraw();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if ((HWND)lp != hwnd && gtDragKey() >= 0) gtSetProfile(&g_gtEdit);
        if ((HWND)lp != hwnd && (g_drag >= 0 || g_dragSlider)) { g_drag = -1; g_dragSlider = 0; redraw(); }
        return 0;
    case WM_RBUTTONUP: {
        float x = GET_X_LPARAM(lp) / S, y = GET_Y_LPARAM(lp) / S;
        int val, h = hitTest(x, y, &val);
        if (h == H_POINT) { if (g_cvEdit) delPoint(val); return 0; }
        trayMenu(hwnd);
        return 0;
    }
    case WM_COMMAND:
        return 0;
    case WM_TIMER:
        if (wp == TIMER_PULSE) {
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) { KillTimer(hwnd, TIMER_PULSE); return 0; }
            wchar_t sm[80];
            int st = statusEval(sm, 80);
            static unsigned ticks;
            int loading = g_tab == 0 && !g_set.sync && g_ntgt == 0 && (++ticks % 5 == 0);   /* the "Connecting" dots, ~5 fps */
            static int blinkLast = -1;                    /* the amber Logs pill: repaint when it flips */
            int blink = g_hotAlert ? (int)((GetTickCount() / 600) & 1) : -1;
            if (blink != blinkLast) { blinkLast = blink; redraw(); }
            if (loading || st != g_stLast || lstrcmpW(sm, g_stMsg)) { g_stLast = st; lstrcpynW(g_stMsg, sm, 80); redraw(); }   /* the text / colour next to the dot changed */
            else if (!g_inMove) { RECT pr = pulseRect(); InvalidateRect(hwnd, &pr, FALSE); }
        } else if (wp == TIMER_RING) {                 /* the next frame of a moving fan ring; stops once none moves */
            if (!g_gaugeMoving || g_tab != 2 || !IsWindowVisible(hwnd) || IsIconic(hwnd)) { KillTimer(hwnd, TIMER_RING); g_gaugeMoving = 0; }
            else { g_gaugeMoving = 0; redrawArea(LCOL, G_Y, 96, fansCards(fanView()) * FROW_H); }   /* only the meters (2.9.142) */
        } else if (wp == TIMER_STATUS) {
            selfTick();
            aioPresence();
            faultFeedTick();
            {   /* a tuning applied and kept: noted once a minute (gtLiveSet) */
                static unsigned tick;
                const GtView *gv = gtView();
                int live = gv->ok && gv->armed && (gv->state == GT_APPLIED || gv->state == GT_REAPPLIED);
                if (!live) gtLiveSet(0);
                else if (tick++ % 60 == 0) gtLiveSet(1);
            }
            recTick();
            if (g_tab == 6 && IsWindowVisible(hwnd) && !IsIconic(hwnd)) redraw();
            rpmTick();
            cpuFansCheck();
            statusTick();
            trayEnsure(hwnd);
            static int updLast = -1;                     /* "Up to date" goes back to "Check for updates" after 5 s */
            int us = updState(NULL, 0, NULL, 0);
            if (us != updLast) { updLast = us; if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) redraw(); }
        } else if (wp == TIMER_SAVE) {
            KillTimer(hwnd, TIMER_SAVE);
            saveSettings();
        } else if (wp == TIMER_COPY) {
            KillTimer(hwnd, TIMER_COPY);
            g_copiedAt = 0;
            redraw();
        } else if (wp == TIMER_TCSAVED) {
            KillTimer(hwnd, TIMER_TCSAVED);
            g_tcSavedAt = 0;
            redraw();
        } else if (wp == TIMER_FSAVE) {
            KillTimer(hwnd, TIMER_FSAVE);
            saveFanCfg();
        } else if (wp == TIMER_TCSIGNIN) {
            KillTimer(hwnd, TIMER_TCSIGNIN);
            g_tcSignIn = 1;
            tcRecheck();
        }
        return 0;
    case WM_GETMINMAXINFO: {
        if (g_dpiScale > 0 && g_winHBase > 0) {
            int mw, mh;
            minTrack(hwnd, &mw, &mh);
            ((MINMAXINFO *)lp)->ptMinTrackSize.x = mw;
            ((MINMAXINFO *)lp)->ptMinTrackSize.y = mh;
        }
        return 0;
    }
    case WM_SIZE:
        if ((wp == SIZE_MAXIMIZED || wp == SIZE_RESTORED) && !g_inMove) savePlace(hwnd);   /* maximized or back (not each drag step) */
        if (wp != SIZE_MINIMIZED) {
            SetTimer(hwnd, TIMER_PULSE, 40, NULL);
            int cw = LOWORD(lp), ch = HIWORD(lp);
            if (cw > 0 && ch > 0 && S > 0) {
                int ow = g_winW, oh = g_winH;
                canvasFromClient(cw, ch);
                if (ow != g_winW || oh != g_winH) {
                    if (g_edit) closeNameEdit(1);
                    if (g_rpmEdit) closeRpmEdit(1);
                }
                g_cacheOk = 0;
                g_dirtyOn = 0;
                InvalidateRect(hwnd, NULL, FALSE);              /* a resize draws at once, also during the drag */
            }
        }
        break;
    case WM_MOUSEWHEEL:
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {      /* Ctrl + wheel: text size, like a browser */
            setZoom(hwnd, g_zoom + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.1f : -0.1f));
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (GetKeyState(VK_CONTROL) < 0) {
            if (wp == VK_OEM_PLUS || wp == VK_ADD) { setZoom(hwnd, g_zoom + 0.1f); return 0; }
            if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) { setZoom(hwnd, g_zoom - 0.1f); return 0; }
            if (wp == '0' || wp == VK_NUMPAD0) { setZoom(hwnd, 1.0f); return 0; }
        }
        break;
    case WM_ENTERSIZEMOVE:
        g_inMove = 1;
        break;
    case WM_EXITSIZEMOVE:
        g_inMove = 0;
        savePlace(hwnd);
        if (g_movePending) { g_movePending = 0; redraw(); }
        if (!IsZoomed(hwnd)) { regSet(L"WinW", (DWORD)g_winW); regSet(L"WinH", (DWORD)g_winH); }
        break;
    case WM_SHOWWINDOW:
        PostMessageW(hwnd, WM_X_STATUS, 0, 0);
        break;
    case WM_CLOSE:
        if (g_edit) closeNameEdit(1); if (g_rpmEdit) closeRpmEdit(1);
        SetFocus(hwnd);
        savePlace(hwnd);
        ShowWindow(hwnd, SW_HIDE);
        syncTable();
        if (!regGet(L"TrayTipShown", 0)) {
            regSet(L"TrayTipShown", 1);
            g_nid.uFlags = NIF_INFO;
            lstrcpyW(g_nid.szInfoTitle, L"Flux is still running");
            lstrcpyW(g_nid.szInfo, L"It keeps your curves and lighting going from the tray. Right-click the icon to exit.");
            g_nid.dwInfoFlags = NIIF_INFO;
            Shell_NotifyIconW(NIM_MODIFY, &g_nid);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) { fanRestoreAll(1); lkSuspend(); }   /* board fans first (quick), then the hub (up to 3 s: else its watchdog runs the fans at 100% in sleep) */
        else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) { lkResume(); fanResumed(); gtResumed(); }
        return TRUE;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) { recStop(L"Windows shut down"); fanRestoreAll(1); gtStop(); gtLiveSet(0); osdStop(); saveSettings(); saveFanCfg(); lkStop(); }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_SAVE);
        recStop(L"Flux closed");
        fanRestoreAll(1);
        gtStop();
        gtLiveSet(0);
        osdStop();
        saveSettings();
        saveFanCfg();
        lkStop();
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* a crash: say where in the log, the board fans to the BIOS (on a helper thread, at most 2 s: the crashing thread may hold
 * a lock), no GPU auto-apply at the next start, then Panel starts again by itself and this one ends.
 * Before 2.9.101 the handler waited on a lock the crashing thread held: Panel stayed open with the fans locked. */
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter;
static volatile LONG g_crashing;
static DWORD WINAPI crashFans(LPVOID p) { (void)p; fanRestoreBoard(); fanRestoreGpu(); return 0; }
static DWORD WINAPI crashHub(LPVOID p) { if (g_prevFilter) g_prevFilter((EXCEPTION_POINTERS *)p); return 0; }   /* link.c: the hub back to its own mode */
static LONG WINAPI fanCrash(EXCEPTION_POINTERS *e)
{
    if (InterlockedExchange(&g_crashing, 1)) { Sleep(10000); TerminateProcess(GetCurrentProcess(), 1); }
    HANDLE t = CreateThread(NULL, 0, crashFans, NULL, 0, NULL), th = CreateThread(NULL, 0, crashHub, e, 0, NULL);
    {
        wchar_t mod[MAX_PATH] = L"?", line[400];
        void *at = e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionAddress : NULL;
        DWORD code = e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionCode : 0;
        HMODULE hm = NULL;
        ULONG_PTR off = 0;
        if (at && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)at, &hm) && hm) {
            GetModuleFileNameW(hm, mod, MAX_PATH);
            off = (ULONG_PTR)at - (ULONG_PTR)hm;
        }
        const wchar_t *base = mod;
        for (const wchar_t *q = mod; *q; q++) if (*q == L'\\') base = q + 1;
        SYSTEMTIME st;
        GetLocalTime(&st);
        swprintf(line, 400, L"%04d-%02d-%02d %02d:%02d:%02d  ERROR  Flux crashed: %08lX in %ls+0x%llX (thread %lu); restarting",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, (unsigned long)code, base, (unsigned long long)off,
                 (unsigned long)GetCurrentThreadId());
        logFile(line);
    }
    gtMarkCrash();
    if (t) { WaitForSingleObject(t, 2000); CloseHandle(t); }
    if (th) { WaitForSingleObject(th, 1500); CloseHandle(th); }
    wchar_t self[MAX_PATH], cl[MAX_PATH + 40];
    if (!healAllowed()) {                                /* crashing again and again (at start-up): stop after 3 in 30 min */
        logFile(L"Flux crashed 3 times in 30 minutes: not restarting by itself. The fans are back with the BIOS and the driver.");
    } else if (GetModuleFileNameW(NULL, self, MAX_PATH)) {
        swprintf(cl, MAX_PATH + 40, L"\"%ls\" --tray --aftercrash", self);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessW(self, cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    TerminateProcess(GetCurrentProcess(), 1);
    return EXCEPTION_EXECUTE_HANDLER;
}
static BOOL WINAPI fanCtrl(DWORD type) { (void)type; fanRestoreBoard(); return FALSE; }

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmd, int nShow)
{
    (void)hPrev;
    g_inst = hInst;
    loadFonts();                                       /* before any font is created */
    g_msgShow = RegisterWindowMessageW(L"Panel_Show");
    {   /* 2.9.105: a copy outside Program Files (an old download, a desktop copy) only starts the installed Panel: an
         * older copy that ran on 13 Dec reset the fan settings. The installed one is the one the updates keep current. */
        wchar_t self[MAX_PATH], inst[MAX_PATH];
        updTarget(inst);
        if (GetModuleFileNameW(NULL, self, MAX_PATH) && lstrcmpiW(self, inst) && GetFileAttributesW(inst) != INVALID_FILE_ATTRIBUTES) {
            wchar_t cl[MAX_PATH + 300];
            swprintf(cl, MAX_PATH + 300, L"\"%ls\" %ls", inst, cmd ? cmd : L"");
            STARTUPINFOW si;
            PROCESS_INFORMATION pi;
            memset(&si, 0, sizeof si);
            si.cb = sizeof si;
            if (CreateProcessW(inst, cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return 0; }
        }
    }
    int updated = cmd && wcsstr(cmd, L"--updated") != NULL;
    int afterCrash = cmd && wcsstr(cmd, L"--aftercrash") != NULL;
    int healed = cmd && wcsstr(cmd, L"--healed") != NULL;
    HANDLE mtx = CreateMutexW(NULL, TRUE, L"Local\\Panel_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS && (updated || afterCrash || healed) && mtx) {
        DWORD w = WaitForSingleObject(mtx, 30000);       /* started by the old version: wait for it to exit */
        if (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED) SetLastError(0);
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        PostMessageW(HWND_BROADCAST, g_msgShow, 0, 0);
        return 0;
    }
    (void)mtx;
    int startHidden = cmd && wcsstr(cmd, L"--tray") != NULL;
    int startDelay = startHidden && !updated && !healed && !afterCrash;           /* after an update: take the fans back at once, no start delay */
    g_startAt = GetTickCount64();

    typedef BOOL (WINAPI *PFN_SetCtx)(HANDLE);
    PFN_SetCtx setCtx = (PFN_SetCtx)(void *)GetProcAddress(GetModuleHandleW(L"user32"), "SetProcessDpiAwarenessContext");
    if (!setCtx || !setCtx((HANDLE)-4)) SetProcessDPIAware();

    ULONG_PTR tok;
    GdiplusStartupInput si = { 1, NULL, FALSE, FALSE };
    GdiplusStartup(&tok, &si, NULL);
    g_st.liquid = g_st.cpu = g_st.sensorUsed = NAN;
    g_st.fanManual = -1;
    {
        /* 2.9.140: a new install (a friend's PC: no fan settings at all). The one-off changes made over time for the first
         * PC (its curves, its fan names) never run here; it starts from plain defaults. */
        HKEY k;
        DWORD type, sz = 0;
        int had = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
            had = RegQueryValueExW(k, L"FanCfg", NULL, &type, NULL, &sz) == ERROR_SUCCESS ||
                  RegQueryValueExW(k, L"FanCfgBak", NULL, &type, NULL, &sz) == ERROR_SUCCESS;
            RegCloseKey(k);
        }
        if (!had) {
            static const wchar_t *once[] = { L"FanNames2", L"NoctuaNames1", L"NoctuaCurves1", L"NoctuaCurves2", L"NoctuaCurves3", L"NoctuaCurves4",
                                             L"TopCurveM4", L"TopCurveP2", L"RadCurve5", L"MoreAir163", L"MoreAir164", L"FrontM2_165", L"GpuQuiet2", L"FanFix104", L"FanFix100" };
            for (int i = 0; i < (int)ARRAYSIZE(once); i++) regSet(once[i], 1);
            g_freshInstall = 1;
        }
    }
    loadSettings();
    loadFanCfg();
    if (g_freshInstall) { g_fcurve = FT_GPU; saveFanCfg(); }
    if (!regGet(L"LineOnce", 0)) { regSet(L"Theme", 5); regSet(L"LineOnce", 1); }   /* 1.1.11, once: the user chose One line */
    applyTheme((int)regGet(L"Theme", (DWORD)defaultDark()));

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = L"PanelWnd";
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!wc.hIcon) wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN;   /* maximize box: Windows snap needs it */
    {
        DWORD zp = regGet(L"Zoom2", 0);                  /* the text size set with Ctrl + wheel or Settings > Size */
        if (!zp) { zp = regGet(L"Zoom", 100); if (zp > 160) zp = 160; regSet(L"Zoom2", zp); }   /* 2.9.150: the size you had before 2.9.139 */
        if (zp < 70 || zp > 160) zp = 100;
        g_zoom = zp / 100.0f;
    }
    g_winH = g_winHBase = layoutHeight();
    {
        int sw = (int)regGet(L"WinW", 0), sh = (int)regGet(L"WinH", 0);   /* the size it was left at */
        if (sw > WIN_W_BASE && sw < 4000) g_winW = sw;
        if (sh > g_winH && sh < 3000) g_winH = sh;
        g_colW = (g_winW - LCOL - RMARG - 18) / 2;
    }
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Flux", style, CW_USEDEFAULT, CW_USEDEFAULT,
                             WIN_W, g_winH, NULL, NULL, hInst, NULL);
    typedef BOOL (WINAPI *PFN_MsgFilter)(HWND, UINT, DWORD, void *);
    PFN_MsgFilter mf = (PFN_MsgFilter)(void *)GetProcAddress(GetModuleHandleW(L"user32"), "ChangeWindowMessageFilterEx");
    if (mf) { mf(g_hwnd, g_msgShow, 1, NULL); mf(g_hwnd, WM_X_TRAY, 1, NULL); }
    typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
    PFN_GetDpiForWindow gdw = (PFN_GetDpiForWindow)(void *)GetProcAddress(GetModuleHandleW(L"user32"), "GetDpiForWindow");
    if (gdw) g_dpiScale = gdw(g_hwnd) / 96.0f;
    else { HDC dc = GetDC(NULL); g_dpiScale = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f; ReleaseDC(NULL, dc); }
    sizeWindow(g_hwnd, 1);
    loadPlace(g_hwnd);                                   /* where it was last time (2.9.150) */
    applyTheme(themeId());
    /* Explorer broadcasts "TaskbarCreated" when the taskbar comes up (or back after a restart); Panel runs as admin,
     * so the message has to be let through UIPI explicitly */
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_hwnd, g_wmTaskbarCreated, MSGFLT_ALLOW, NULL);
    trayAdd(g_hwnd);

    lkSetSettings(&g_set);
    lkStart(g_hwnd, WM_X_STATUS);
    ledCalLoad();                                        /* after lkStart: it sets up the lock */
    lkSetLedCorr(regGet(L"LedCorr", 0) != 0);           /* off unless the user turned it on */
    testLoad();
    tcStart(g_hwnd, WM_X_TUNE);
    g_prevFilter = SetUnhandledExceptionFilter(fanCrash);   /* after lkStart: chains to its filter */
    CloseHandle(CreateThread(NULL, 0, evtThread, NULL, 0, NULL));
    faultStart(g_hwnd, WM_X_FAULT, faultRaise);                         /* the fault watch (2.9.154) */
    CloseHandle(CreateThread(NULL, 0, linkThread, NULL, 0, NULL));   /* the drive-link watch (2.9.153) */   /* hardware events from the Windows log (2.9.130) */
    SetConsoleCtrlHandler(fanCtrl, TRUE);
    fanSetCfg(&g_fcfg);
    fanStart(g_hwnd, WM_X_FANS, startDelay);           /* started with Windows: wait the start delay first */
    {
        wchar_t when[24] = L"?";
        if (gtWentDownLive(when, 24)) {
            gtMarkCrash();                               /* 1.1.22: counts toward "3 starts in a row after a crash" only */
            logWhy(LG_WARN, L"Why: Windows recorded that the PC restarted without shutting down cleanly (Kernel-Power 41) while the GPU tuning was "
                            L"applied. A freeze, a black screen or a sudden reboot in a game is the classic sign of an undervolt that is a little too much; "
                            L"it can also be a power cut or the reset button. You chose to keep your profile after a crash, so it is applied at start as usual; "
                            L"after 3 such starts in a row Flux waits for Apply.",
                   L"GPU tuning: the PC went down without shutting down (%ls) while it was applied; the profile is applied again at start", when);
            tlCrash();
        }
        gtLiveSet(0);
    }
    gtStart(g_hwnd, WM_X_GT, startDelay, g_fcfg.delay);   /* 9070XT profile: the same start delay */
    loadOsd();
    osdStart(g_hwnd, WM_X_OSD);
    /* the status dot: red until the start delay (started with Windows) or a few seconds of readings have passed */
    g_checksAt = g_startAt + (ULONGLONG)(startDelay ? (g_fcfg.delay > 5 ? g_fcfg.delay : 5) : 5) * 1000;
    if (updated) logAdd(LG_INFO, L"Flux %ls started after an update", VSHOW(PANEL_VERSION));
    else if (healed) logAdd(LG_WARN, L"Flux %ls started again by itself (self-healing): the fan loop had stopped", VSHOW(PANEL_VERSION));
    else if (afterCrash) logAdd(LG_WARN, L"Flux %ls started again after a crash (GPU tuning: not applied by itself; Apply when ready)", VSHOW(PANEL_VERSION));
    else logAdd(LG_INFO, L"Flux %ls started%ls", VSHOW(PANEL_VERSION), startHidden ? L" with Windows" : L"");
    updStart(g_hwnd, WM_X_UPD);
    updSetLocked(regGet(L"UpdLocked", 0) != 0);
    g_cpuFansUi = regGet(L"CpuFansOnBoard", 0) != 0;
    regStr(L"RadName", g_radName, 48, NULL);
    g_radCount = (int)regGet(L"RadCount", 1);
    if (g_radCount < 1 || g_radCount > 3) g_radCount = 1;
    if (!regGet(L"FanNames2", 0)) {                      /* 2.9.91, once: plain names (the user's wish) */
        lstrcpyW(g_fcfg.c[FT_CHASSIS].name, L"Top Fans");
        lstrcpyW(g_fcfg.c[FT_CPU].name, L"Front Fans");
        lstrcpyW(g_radName, L"Front Fans"); g_radCount = 1;
        regStr(L"RadName", NULL, 0, g_radName); regSet(L"RadCount", 1);
        saveFanCfg();
        regSet(L"FanNames2", 1);
        regSet(L"NoctuaNames1", 1);
    }
    if (!regGet(L"NoctuaNames1", 0)) {                   /* 2.9.85, once: the user's fans by name (2x NF-A14x25 G2 front on the
                                                          * radiator, CPU_FAN; 2x NF-A12x25 G2 top, CHA_FAN). Renamable as before. */
        lstrcpyW(g_radName, L"Noctua NF-A14x25 G2"); g_radCount = 2;
        regStr(L"RadName", NULL, 0, g_radName); regSet(L"RadCount", 2);
        lstrcpyW(g_fcfg.c[FT_CHASSIS].name, L"Top \x00B7 2\x00D7 NF-A12x25 G2");
        lstrcpyW(g_fcfg.c[FT_CPU].name, L"Front \x00B7 2\x00D7 NF-A14x25 G2");
        saveFanCfg();
        regSet(L"NoctuaNames1", 1);
    }
    if (!regGet(L"NoctuaCurves1", 0)) {                  /* 2.9.49, once: curves for the Noctua G2 fans (asked for by the user) */
        static const unsigned char tx[6] = { 40, 55, 65, 72, 80, 86 }, ty[6] = { 28, 33, 42, 52, 72, 100 };
        static const unsigned char rx[6] = { 28, 32, 35, 38, 41, 44 }, ry[6] = { 28, 33, 42, 52, 72, 100 };
        wchar_t was[120] = L"", p[16];
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        logAdd(LG_INFO, L"Noctua curves: Top Intake was %ls", was);
        c->n = 6; memcpy(c->x, tx, 6); memcpy(c->y, ty, 6);
        c = &curProf()->fan;
        was[0] = 0;
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        logAdd(LG_INFO, L"Noctua curves: AIO / Radiator fan curve of profile %d was %ls", g_set.active + 1, was);
        c->n = 6; memcpy(c->x, rx, 6); memcpy(c->y, ry, 6);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        lkSetSettings(&g_set);
        saveSettings();
        regSet(L"NoctuaCurves1", 1);
    }
    if (!regGet(L"NoctuaCurves2", 0)) {                  /* 2.9.52, once: one step more (the user asked): +4..6% in the middle */
        static const unsigned char tx[6] = { 40, 55, 65, 72, 80, 86 }, ty[6] = { 32, 38, 48, 58, 78, 100 };
        static const unsigned char rx[6] = { 28, 32, 35, 38, 41, 44 }, ry[6] = { 32, 38, 48, 58, 78, 100 };
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        c->n = 6; memcpy(c->x, tx, 6); memcpy(c->y, ty, 6);
        c = &curProf()->fan;
        c->n = 6; memcpy(c->x, rx, 6); memcpy(c->y, ry, 6);
        logAdd(LG_INFO, L"Curves one step up: Top Intake 40/32 55/38 65/48 72/58 80/78 86/100, Radiator (profile %d) 28/32 32/38 35/48 38/58 41/78 44/100",
               g_set.active + 1);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        lkSetSettings(&g_set);
        saveSettings();
        regSet(L"NoctuaCurves2", 1);
    }
    if (!regGet(L"NoctuaCurves3", 0)) {                  /* 2.9.53, once: both around 900 RPM in games (the user asked) */
        static const unsigned char tx[6] = { 40, 55, 65, 72, 80, 86 }, ty[6] = { 34, 42, 52, 62, 80, 100 };
        static const unsigned char rx[6] = { 28, 32, 35, 38, 41, 44 }, ry[6] = { 36, 44, 58, 68, 85, 100 };
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        c->n = 6; memcpy(c->x, tx, 6); memcpy(c->y, ty, 6);
        c = &curProf()->fan;
        c->n = 6; memcpy(c->x, rx, 6); memcpy(c->y, ry, 6);
        logAdd(LG_INFO, L"Curves for ~900 RPM in games: Top Intake 40/34 55/42 65/52 72/62 80/80 86/100, Radiator (profile %d) 28/36 32/44 35/58 38/68 41/85 44/100",
               g_set.active + 1);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        lkSetSettings(&g_set);
        saveSettings();
        regSet(L"NoctuaCurves3", 1);
    }
    if (!regGet(L"NoctuaCurves4", 0)) {                  /* 2.9.56, once: the coolant reads ~35 C at idle (the Titan's LED heat), so the
                                                          * radiator curve starts low there: ~580 RPM idle, ~670 in games */
        static const unsigned char rx[6] = { 30, 34, 36, 38, 41, 44 }, ry[6] = { 30, 35, 45, 58, 80, 100 };
        Curve *c = &curProf()->fan;
        c->n = 6; memcpy(c->x, rx, 6); memcpy(c->y, ry, 6);
        logAdd(LG_INFO, L"Radiator curve (profile %d) for a quiet idle: 30/30 34/35 36/45 38/58 41/80 44/100", g_set.active + 1);
        lkSetSettings(&g_set);
        saveSettings();
        regSet(L"NoctuaCurves4", 1);
    }
    if (!regGet(L"TopCurveM4", 0)) {                    /* 2.9.120, once: the top fans 4% quieter at every point under 100% (asked for) */
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        wchar_t was[120] = L"", now[120] = L"", p[16];
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        for (int i = 0; i < c->n; i++) if (c->y[i] < 100) c->y[i] = (unsigned char)(c->y[i] > 24 ? c->y[i] - 4 : 20);
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
        logAdd(LG_INFO, L"Top fans curve -4%%: was %ls\x2192 now %ls", was, now);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        regSet(L"TopCurveM4", 1);
    }
    if (!regGet(L"TopCurveP2", 0)) {                    /* 2.9.123, once: the top fans +2% at every point under 100% (after the -4%: net -2%) */
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        wchar_t was[120] = L"", now[120] = L"", p[16];
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        for (int i = 0; i < c->n; i++) if (c->y[i] < 100) c->y[i] = (unsigned char)(c->y[i] + 2 > 100 ? 100 : c->y[i] + 2);
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
        logAdd(LG_INFO, L"Top fans curve +2%%: was %ls\x2192 now %ls", was, now);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        regSet(L"TopCurveP2", 1);
    }
    if (!regGet(L"RadCurve5", 0)) {                     /* 2.9.115, once: the front fans (radiator curve) +5% at every point under 100%
                                                          * (the user asked: a bit more air into the case, for the SSDs too) */
        Curve *c = &curProf()->fan;
        wchar_t was[120] = L"", now[120] = L"", p[16];
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        for (int i = 0; i < c->n; i++) if (c->y[i] < 100) c->y[i] = (unsigned char)(c->y[i] + 5 > 100 ? 100 : c->y[i] + 5);
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
        logAdd(LG_INFO, L"Radiator curve (profile %d) +5%%: was %ls\x2192 now %ls", g_set.active + 1, was, now);
        lkSetSettings(&g_set);
        saveSettings();
        regSet(L"RadCurve5", 1);
    }
    if (!regGet(L"MoreAir163", 0)) {                    /* 2.9.163, once: more air from the front and the top while gaming (the user asked, for the two SSDs).
                                                          * At least +5% at every point */
        static const Curve top = { 6, { 40, 55, 65, 72, 80, 86 }, { 36, 48, 60, 70, 86, 100 } },
                           front = { 6, { 30, 34, 36, 38, 41, 44 }, { 38, 50, 60, 70, 88, 100 } };
        for (int k = 0; k < 2; k++) {
            Curve *c = k ? &curProf()->fan : &g_fcfg.c[FT_CHASSIS].cv;
            const Curve *w = k ? &front : &top;
            wchar_t was[160] = L"", now[160] = L"", p[16];
            int aim = k ? curProf()->sensor == SENS_LIQUID : g_fcfg.c[FT_CHASSIS].mix == FMIX_ONE && g_fcfg.c[FT_CHASSIS].src == FSRC_GEDGE;   /* on another sensor: only the +5 */
            for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
            for (int i = 0; i < c->n; i++) {
                int x = c->x[i], y = w->y[0];
                for (int j = 0; j < w->n; j++) {
                    if (x >= w->x[j]) y = w->y[j];
                    if (j + 1 < w->n && x > w->x[j] && x < w->x[j + 1]) { y = w->y[j] + (w->y[j + 1] - w->y[j]) * (x - w->x[j]) / (w->x[j + 1] - w->x[j]); break; }
                }
                if (!aim || y < c->y[i] + 5) y = c->y[i] + 5;
                c->y[i] = (unsigned char)(y > 100 ? 100 : y);
            }
            for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
            logAdd(LG_INFO, L"%ls fans, more air: was %ls\x2192 now %ls", k ? L"Front" : L"Top", was, now);
        }
        lkSetSettings(&g_set);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        saveSettings();
        regSet(L"MoreAir163", 1);
    }
    if (!regGet(L"MoreAir164", 0)) {                    /* 2.9.164, once: top and front fans +3% more at every point under 100% (the user asked) */
        for (int k = 0; k < 2; k++) {
            Curve *c = k ? &curProf()->fan : &g_fcfg.c[FT_CHASSIS].cv;
            wchar_t was[160] = L"", now[160] = L"", p[16];
            for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
            for (int i = 0; i < c->n; i++) if (c->y[i] < 100) c->y[i] = (unsigned char)(c->y[i] + 3 > 100 ? 100 : c->y[i] + 3);
            for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
            logAdd(LG_INFO, L"%ls fans +3%%: was %ls\x2192 now %ls", k ? L"Front" : L"Top", was, now);
        }
        lkSetSettings(&g_set);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        saveSettings();
        regSet(L"MoreAir164", 1);
    }
    if (!regGet(L"FrontM2_165", 0)) {                   /* 2.9.165, once: front fans -2% at every point under 100% (the user asked) */
        Curve *c = &curProf()->fan;
        wchar_t was[160] = L"", now[160] = L"", p[16];
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(was, p); }
        for (int i = 0; i < c->n; i++) if (c->y[i] < 100 && c->y[i] > 22) c->y[i] = (unsigned char)(c->y[i] - 2);
        for (int i = 0; i < c->n; i++) { swprintf(p, 16, L"%d/%d ", c->x[i], c->y[i]); lstrcatW(now, p); }
        logAdd(LG_INFO, L"Front fans -2%%: was %ls\x2192 now %ls", was, now);
        lkSetSettings(&g_set);
        fanSetCfg(&g_fcfg);
        saveSettings();
        regSet(L"FrontM2_165", 1);
    }
    g_gpuQuiet = regGet(L"GpuQuiet", 0) != 0;
    {
        FanCurve alt;
        if (!gpuAltLoad(&alt)) {                         /* 2.9.54: the Quiet GPU curve, made once from the one in use (kept as Normal) */
            static const unsigned char qx[8] = { 30, 56, 60, 65, 71, 76, 81, 86 }, qy[8] = { 18, 24, 26, 29, 35, 44, 62, 100 };
            alt = g_fcfg.c[FT_GPU];
            if (g_gpuQuiet) { g_gpuQuiet = 0; regSet(L"GpuQuiet", 0); }
            lstrcpyW(alt.name, g_fcfg.c[FT_GPU].name);
            alt.cv.n = 8; memcpy(alt.cv.x, qx, 8); memcpy(alt.cv.y, qy, 8);
            gpuAltSave(&alt);
            logAdd(LG_INFO, L"GPU fan: Quiet curve added (30/18 56/24 60/26 65/29 71/35 76/44 81/62 86/100); Normal is the one you had");
        }
    }
    if (!regGet(L"GpuQuiet2", 0)) {                      /* 2.9.98, once: a quieter Quiet curve, for ~1,400-1,450 rpm while gaming
                                                          * (GPU ~68-70 C, hotspot ~92 C with the top fans as exhaust). The curve in use
                                                          * until now stays as Normal; Quiet becomes the one in use. */
        static const unsigned char qx[8] = { 30, 56, 63, 68, 72, 77, 82, 87 }, qy[8] = { 18, 24, 27, 29, 31, 38, 55, 100 };
        FanCurve q = g_fcfg.c[FT_GPU];
        if (!g_gpuQuiet) {                                /* Normal in use: it stays; the new Quiet goes in its place */
            FanCurve normal = g_fcfg.c[FT_GPU];
            q.cv.n = 8; memcpy(q.cv.x, qx, 8); memcpy(q.cv.y, qy, 8);
            g_fcfg.c[FT_GPU] = q;
            gpuAltSave(&normal);
        } else {                                          /* Quiet in use already: Normal (in GpuCurveAlt) stays */
            g_fcfg.c[FT_GPU].cv.n = 8; memcpy(g_fcfg.c[FT_GPU].cv.x, qx, 8); memcpy(g_fcfg.c[FT_GPU].cv.y, qy, 8);
        }
        g_gpuQuiet = 1;
        regSet(L"GpuQuiet", 1);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        regSet(L"GpuQuiet2", 1);
        logAdd(LG_INFO, L"GPU fan: new Quiet curve in use (30/18 56/24 63/27 68/29 72/31 77/38 82/55 87/100); Normal kept as it was");
    }
    if (g_fanCfgFromBak) { logAdd(LG_WARN, L"Fan settings were unreadable (an older Flux ran?): restored from the backup copy"); saveFanCfg(); }
    if (!regGet(L"FanFix104", 0)) {                      /* 2.9.104, once: the rest of what the old Panel 2.9.7 reset on 13 Dec:
                                                          * the names and the top fans' curve (the last one set: 2.9.53) */
        static const unsigned char dx[5] = { 40, 55, 65, 72, 80 }, dy[5] = { 30, 35, 45, 60, 100 };
        static const unsigned char tx[6] = { 40, 55, 65, 72, 80, 86 }, ty[6] = { 34, 42, 52, 62, 80, 100 };
        Curve *c = &g_fcfg.c[FT_CHASSIS].cv;
        if (c->n == 5 && !memcmp(c->x, dx, 5) && !memcmp(c->y, dy, 5)) {
            c->n = 6; memcpy(c->x, tx, 6); memcpy(c->y, ty, 6);
            logAdd(LG_INFO, L"Top fans: your curve is back (40/34 55/42 65/52 72/62 80/80 86/100)");
        }
        if (!lstrcmpW(g_fcfg.c[FT_CHASSIS].name, L"Top Intake")) lstrcpyW(g_fcfg.c[FT_CHASSIS].name, L"Top Fans");
        if (!lstrcmpW(g_fcfg.c[FT_CPU].name, L"Radiator Fans")) lstrcpyW(g_fcfg.c[FT_CPU].name, L"Front Fans");
        if (!g_radName[0] || !lstrcmpW(g_radName, L"Radiator Fans") || !lstrcmpW(g_radName, L"Radiator fans")) {
            lstrcpyW(g_radName, L"Front Fans"); g_radCount = 1;
            regStr(L"RadName", NULL, 0, g_radName); regSet(L"RadCount", 1);
        }
        fanSetCfg(&g_fcfg);
        saveFanCfg();
        regSet(L"FanFix104", 1);
    }
    if (!regGet(L"FanFix100", 0)) {                      /* 2.9.100, once: an old Panel 2.9.7 ran on 13 Dec and the fan settings went back
                                                          * to the defaults. The GPU curve in use was the Quiet one: put it back. */
        static const unsigned char gx[8] = { 30, 56, 60, 65, 71, 76, 81, 86 }, gy[8] = { 21, 30, 33, 38, 45, 55, 70, 100 };
        static const unsigned char qx[8] = { 30, 56, 63, 68, 72, 77, 82, 87 }, qy[8] = { 18, 24, 27, 29, 31, 38, 55, 100 };
        Curve *g = &g_fcfg.c[FT_GPU].cv;
        if (g_gpuQuiet && g->n == 8 && !memcmp(g->x, gx, 8) && !memcmp(g->y, gy, 8)) {
            memcpy(g->x, qx, 8); memcpy(g->y, qy, 8);
            fanSetCfg(&g_fcfg);
            logAdd(LG_INFO, L"GPU fan: the Quiet curve is back (the fan settings had gone back to the defaults)");
        }
        saveFanCfg();                                    /* also writes the first backup copy */
        regSet(L"FanFix100", 1);
    }
    fanSetCpuFans(g_cpuFansUi);
    {
        unsigned char ro[FAN_MAXCH];
        DWORD sz = sizeof ro, ty = 0;
        HKEY k;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"HdrRole", NULL, &ty, ro, &sz) == ERROR_SUCCESS && ty == REG_BINARY && sz == sizeof ro) { fanSetRoles(ro); }
            RegCloseKey(k);
        }
    }
    pushAioCurve();
    SetTimer(g_hwnd, TIMER_STATUS, 1000, NULL);
    osdSetCfg(&g_osd);
    if (startDelay) SetTimer(g_hwnd, TIMER_TCSIGNIN, 60000, NULL);   /* Tune Check's "one minute after sign-in" check */
    autostartAsync(0);

    if (updated && cmd) {                                /* after an update: the page and the place it was on */
        const wchar_t *p = wcsstr(cmd, L"--tab=");
        if (p) { int tb = _wtoi(p + 6); if (tb >= 0 && tb <= 6) g_tab = tb; }
        p = wcsstr(cmd, L"--at=");
        if (p) {
            int ax = 0, ay = 0;
            if (swscanf(p + 5, L"%d,%d", &ax, &ay) == 2) {
                POINT pt = { ax + 40, ay + 20 };
                if (MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) SetWindowPos(g_hwnd, NULL, ax, ay, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
    }
    if (!startHidden) {
        ShowWindow(g_hwnd, g_placeMax && (nShow == SW_SHOWNORMAL || nShow == SW_SHOWDEFAULT || nShow == SW_SHOW) ? SW_SHOWMAXIMIZED : nShow);
        UpdateWindow(g_hwnd);
        SetTimer(g_hwnd, TIMER_PULSE, 40, NULL);
    }

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    GdiplusShutdown(tok);
    return 0;
}
