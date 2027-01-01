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

/* ------------------------------------------------------------------ themes */
#define ARGBC(rgb) ((ARGB)(0xFF000000u | (rgb)))

typedef struct {
    int dark;                     /* 1 for Dark and Ocean */
    ARGB bg, group, line, text, sub, faint, track, sel, selText, hover, segLine, tile, knob;
    COLORREF bgRGB, groupRGB, textRGB, capRGB, borderRGB, trackRGB;
    int ocean;                    /* 2.9.132: the Ocean look (soft colour light behind, round glass cards, pill buttons) */
    int ink;                      /* 2.9.133: the Ink look (grey, a fine diagonal hatch, square cards with corner marks, Manrope + JetBrains Mono) */
    int oneline;                  /* 1.1.11: the One line look (no sidebar, tabs as words, one sentence that says how the PC is) */
    int list;                     /* 1.1.10: the List look (Windows 11 Settings: flat grey page, cards with a fine rim, bright captions, Segoe UI Variable) */
    int grid;                     /* 1.1.12: Telemetry Grid (jet black, top tabs, KPI strip, Manrope + JetBrains Mono) */
    int cards;                    /* 1.1.12: Sidebar Cards (left rail with live badges, elevated cards on a near-black canvas) */
    int early;                    /* 1.1.13: Early in the Sidebar Cards colours and cards (the user liked them) */
} Theme;

/* light: a warm cream (darker than before, for an OLED), no pure white anywhere. Cards sit a shade warmer/darker than the page.
 * text is a warm near-black. dark theme is unchanged (except the accent, below). */
static const Theme LIGHT = { 0,
    ARGBC(0xE6DDCC), ARGBC(0xDBD1BD), ARGBC(0xC6B9A1), ARGBC(0x2A251C), ARGBC(0x675F51), ARGBC(0xA89C86),
    ARGBC(0xCFC4AE), ARGBC(0x2A251C), ARGBC(0xE6DDCC), ARGBC(0xC6B9A1), ARGBC(0xBBAD93), ARGBC(0xCFC4AE), ARGBC(0xF1EADC),
    RGB(0xE6, 0xDD, 0xCC), RGB(0xDB, 0xD1, 0xBD), RGB(0x2A, 0x25, 0x1C), RGB(0x2A, 0x25, 0x1C), RGB(0xC6, 0xB9, 0xA1),
    RGB(0xCF, 0xC4, 0xAE), 0, 0, 0, 0, 0, 0 };

/* dark (2.9.65): a deep blue-grey page with soft colour light behind (paintMesh), glass cards (white at a few
 * percent, so the light shows through), cool off-white text and a light blue accent */
/* 1.1.13: Early takes the Sidebar Cards colours (near-black canvas, elevated cards with a #1b2028 rim, sky-blue accent,
 * Manrope + JetBrains Mono) and keeps its own layout */
static const Theme DARK = { 1,
    ARGBC(0x060709), ARGBC(0x0C0F13), ARGBC(0x1B2028), ARGBC(0xF2F4F8), ARGBC(0x8C96A6), ARGBC(0x6B7485),
    ARGBC(0x181D25), ARGBC(0xF2F4F8), ARGBC(0x090B0E), ARGBC(0x14181F), ARGBC(0x242A35), ARGBC(0x10141A), ARGBC(0xFFFFFF),
    RGB(0x06, 0x07, 0x09), RGB(0x0C, 0x0F, 0x13), RGB(0xF2, 0xF4, 0xF8), RGB(0x8C, 0x96, 0xA6), RGB(0x1B, 0x20, 0x28),
    RGB(0x18, 0x1D, 0x25), 0, 0, 0, 0, 0, 0, 1 };

/* Ink (2.9.133, after the "Ink Orbit" features section): greys only, a fine diagonal hatch on the page, square cards
 * lit a little from the top, corner marks like on a drawing, Manrope for words and JetBrains Mono for the figures */
static const Theme INK = { 1,
    ARGBC(0x0B0B0B), ARGBC(0x181818), ARGBC(0x262626), ARGBC(0xEEEEEE), ARGBC(0x8D8D8D), ARGBC(0x5D5D5D),
    ARGBC(0x232323), ARGBC(0xEEEEEE), ARGBC(0x121212), ARGBC(0x2C2C2C), ARGBC(0x363636), ARGBC(0x1E1E1E), ARGBC(0xEEEEEE),
    RGB(0x0B, 0x0B, 0x0B), RGB(0x18, 0x18, 0x18), RGB(0xEE, 0xEE, 0xEE), RGB(0x8D, 0x8D, 0x8D), RGB(0x26, 0x26, 0x26),
    RGB(0x23, 0x23, 0x23), 0, 1, 0, 0, 0, 0 };

/* List (1.1.10, after the Windows 11 Settings app): made to read easily. A flat dark grey page, cards a step lighter with a
 * fine rim, captions much brighter than in the other dark looks, the Windows sky-blue accent, no sidebar card */
static const Theme LIST = { 1,
    ARGBC(0x202020), ARGBC(0x2B2B2B), ARGBC(0x3A3A3A), ARGBC(0xF5F5F5), ARGBC(0xC8C8C8), ARGBC(0x9C9C9C),
    ARGBC(0x3A3A3A), ARGBC(0xF5F5F5), ARGBC(0x202020), ARGBC(0x353535), ARGBC(0x4A4A4A), ARGBC(0x333333), ARGBC(0xFFFFFF),
    RGB(0x20, 0x20, 0x20), RGB(0x2B, 0x2B, 0x2B), RGB(0xF5, 0xF5, 0xF5), RGB(0xC8, 0xC8, 0xC8), RGB(0x3A, 0x3A, 0x3A),
    RGB(0x3A, 0x3A, 0x3A), 0, 0, 0, 1, 0, 0 };

/* One line (1.1.11): as little as can be. A near-black page, no card backgrounds (a hairline above and below a group),
 * white words, grey for everything secondary, no accent colour but white; colour only for what wants a look */
static const Theme LINE = { 1,
    ARGBC(0x111113), ARGBC(0x111113), ARGBC(0x222225), ARGBC(0xF2F2F2), ARGBC(0x8A8A90), ARGBC(0x5C5C62),
    ARGBC(0x1D1D20), ARGBC(0xF2F2F2), ARGBC(0x111113), ARGBC(0x29292D), ARGBC(0x333337), ARGBC(0x1A1A1D), ARGBC(0xFFFFFF),
    RGB(0x11, 0x11, 0x13), RGB(0x11, 0x11, 0x13), RGB(0xF2, 0xF2, 0xF2), RGB(0x8A, 0x8A, 0x90), RGB(0x22, 0x22, 0x25),
    RGB(0x1D, 0x1D, 0x20), 0, 0, 1, 0, 0, 0 };

/* Telemetry Grid (1.1.12): a jet-black page, hairline rules, uppercase micro-labels, Manrope for words and
 * JetBrains Mono for the figures. No sidebar: the pages sit across the top, with a strip of live readings under them. */
static const Theme GRID = { 1,
    ARGBC(0x07080A), ARGBC(0x0C0E12), ARGBC(0x1C1E23), ARGBC(0xF2F3F5), ARGBC(0x8A8D95), ARGBC(0x6F727A),
    ARGBC(0x23262C), ARGBC(0xF2F3F5), ARGBC(0x07080A), ARGBC(0x16181D), ARGBC(0x33363D), ARGBC(0x101217), ARGBC(0xFFFFFF),
    RGB(0x07, 0x08, 0x0A), RGB(0x0C, 0x0E, 0x12), RGB(0xF2, 0xF3, 0xF5), RGB(0x8A, 0x8D, 0x95), RGB(0x1C, 0x1E, 0x23),
    RGB(0x23, 0x26, 0x2C), 0, 0, 0, 0, 1, 0 };

/* Sidebar Cards (1.1.12): a left rail with live badges, elevated cards (#0c0f13, rim #1b2028) on a #060709 canvas,
 * Manrope + JetBrains Mono, a sky-blue live accent */
static const Theme CARDS = { 1,
    ARGBC(0x060709), ARGBC(0x0C0F13), ARGBC(0x1B2028), ARGBC(0xF2F4F8), ARGBC(0x8C96A6), ARGBC(0x6B7485),
    ARGBC(0x181D25), ARGBC(0xF2F4F8), ARGBC(0x090B0E), ARGBC(0x14181F), ARGBC(0x242A35), ARGBC(0x10141A), ARGBC(0xFFFFFF),
    RGB(0x06, 0x07, 0x09), RGB(0x0C, 0x0F, 0x13), RGB(0xF2, 0xF4, 0xF8), RGB(0x8C, 0x96, 0xA6), RGB(0x1B, 0x20, 0x28),
    RGB(0x18, 0x1D, 0x25), 0, 0, 0, 0, 0, 1 };

static Theme T;
static int TrackMenuOD(HMENU m, UINT f, int x, int y, int r, HWND h, const RECT *rc);
#define TOGGLE_ON() (T.ink || T.oneline ? ARGBC(0x34C759) : C_ACCENT())   /* 2.9.147: an "on" switch (and a tick) in Ink is green, as on an iPhone */
#define KNOB_C() (T.dark ? ARGBC(0xFFFFFF) : T.knob)   /* switch and slider knobs: cream, not white, in the light theme */
#define C_AMBER (T.ocean ? ARGBC(0xE8BD62) : ARGBC(0xFF9F0A))
#define C_RED   (T.ocean ? ARGBC(0xF2937C) : ARGBC(0xFF3B30))
#define ACCENT_LIGHT 0x2563EB      /* a deeper blue on cream */
#define ACCENT_DARK  0x3B82F6      /* a brighter blue on dark (the 2.9.64 look, back in 2.9.69) */
#define NEON_2       0x8E8E8A      /* the other end of the dark theme's rims: a mid grey */
#define GROUP_SOLID() (T.group)   /* where the card colour must cover what is under it */
#define ACCENT_OCEAN 0x79B6E3      /* sky blue on the ocean page */
#define ACCENT_INK   0xD6D6D6      /* Ink: the ink itself, a light grey */
#define ACCENT_LIST  0x60CDFF      /* List: the Windows 11 dark-mode accent */
#define ACCENT_LINE  0xF2F2F2      /* One line: white */
#define ACCENT_GRID  0x8EC5FF      /* Telemetry Grid: the live operating point */
#define ACCENT_CARDS 0x5AA8FF      /* Sidebar Cards: the live accent */
static ARGB  C_ACCENT(void) { return ARGBC(T.cards || T.early ? ACCENT_CARDS : T.grid ? ACCENT_GRID : T.oneline ? ACCENT_LINE : T.list ? ACCENT_LIST : T.ink ? ACCENT_INK : T.ocean ? ACCENT_OCEAN : T.dark ? ACCENT_DARK : ACCENT_LIGHT); }
static unsigned accentRgb(void) { return T.cards || T.early ? ACCENT_CARDS : T.grid ? ACCENT_GRID : T.oneline ? ACCENT_LINE : T.list ? ACCENT_LIST : T.ink ? ACCENT_INK : T.ocean ? ACCENT_OCEAN : T.dark ? ACCENT_DARK : ACCENT_LIGHT; }
static int themeMono(void) { return T.ink || T.grid || T.cards || T.early; }
static int themeId(void) { return T.cards ? 7 : T.grid ? 6 : T.oneline ? 5 : T.list ? 4 : T.ink ? 3 : T.dark ? 1 : 0; }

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

/* ------------------------------------------------------------------ settings */
static DWORD regGet(const wchar_t *name, DWORD def)
{
    HKEY k;
    DWORD v = def, sz = sizeof v, type;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)&v, &sz) != ERROR_SUCCESS || type != REG_DWORD) v = def;
        RegCloseKey(k);
    }
    return v;
}

static wchar_t g_radName[48];                    /* the radiator fans' name, set by the user ("" = "Radiator fans") */
static int g_radCount = 1;                        /* how many fans on the header (a Y-splitter shows one tach) */
static float g_radEditY;                         /* where the radiator fans' row is (the name box opens over it) */
static int titanFans(int *rpm, int *pct);
static int g_editMode;                            /* the inline name box: 0 the profile name, 1 the radiator fans */
static void regSetStr(const wchar_t *name, const wchar_t *v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)v, (DWORD)((lstrlenW(v) + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
    }
}
static void regSet(const wchar_t *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
        RegCloseKey(k);
    }
}

/* the first release's settings layout, converted on load */
typedef struct { unsigned char fx, speed, bright, pad; unsigned color; } LightV1;
typedef struct { wchar_t name[32]; unsigned char sensor; unsigned char fan[6], pump[6]; } ProfileV1;
typedef struct { unsigned version; LightV1 light[2]; unsigned char sync, nprof, active, pad; ProfileV1 prof[16]; } SettingsV1;

static void migrateV1(const SettingsV1 *o)
{
    static const unsigned char fxMap[5] = { FX_STATIC, FX_BREATHE, FX_RAINBOW, FX_WAVE, FX_OFF };
    static const unsigned char X[2][6] = { { 25, 30, 35, 40, 45, 50 }, { 40, 50, 60, 70, 80, 90 } };
    Settings d;
    lkDefaults(&d);
    Light L = d.all;
    const LightV1 *f = &o->light[1];
    L.fx = fxMap[f->fx < 5 ? f->fx : 0];
    L.speed = (unsigned char)(f->speed == 0 ? 15 : f->speed == 2 ? 85 : 50);
    L.bright = f->bright;
    L.color = f->color;
    g_set = d;
    g_set.all = L;
    for (int i = 0; i < LK_MAXCH; i++) g_set.ch[i] = L;
    g_set.sync = o->sync;
    g_set.nprof = 0;
    int mine = 0;
    for (int i = 0; i < o->nprof && i < LK_MAXPROF; i++) {
        Profile *p = &g_set.prof[g_set.nprof++];
        memset(p, 0, sizeof *p);
        wchar_t nm[32];
        memcpy(nm, o->prof[i].name, sizeof nm);
        nm[31] = 0;
        lstrcpynW(p->name, nm, 32);
        p->sensor = o->prof[i].sensor ? SENS_CPU : SENS_LIQUID;
        lkMkCurve(&p->fan, 6, X[p->sensor], o->prof[i].fan);
        lkMkCurve(&p->pump, 6, X[p->sensor], o->prof[i].pump);
        if (!lstrcmpW(p->name, L"My curve")) mine = 1;
    }
    if (!g_set.nprof) { lkDefaults(&g_set); return; }
    g_set.active = o->active < g_set.nprof ? o->active : 0;
    if (!mine && g_set.nprof < LK_MAXPROF)
        for (int i = 0; i < d.nprof; i++)
            if (!lstrcmpW(d.prof[i].name, L"My curve")) g_set.prof[g_set.nprof++] = d.prof[i];
}

/* clamp a curve into range: 2..8 points, temperatures inside [lo, hi], strictly
 * rising, percentages between the minimum and 100 */
static void normalizeCurve(Curve *c, int lo, int hi, int mn)
{
    if (c->n < 2) { c->n = 2; c->x[0] = (unsigned char)lo; c->x[1] = (unsigned char)hi; c->y[0] = c->y[1] = 100; }
    if (c->n > LK_MAXPTS) c->n = LK_MAXPTS;
    for (int i = 0; i < c->n; i++) {
        if (c->x[i] < lo) c->x[i] = (unsigned char)lo;
        if (c->x[i] > hi) c->x[i] = (unsigned char)hi;
        if (c->y[i] < mn) c->y[i] = (unsigned char)mn;
        if (c->y[i] > 100) c->y[i] = 100;
    }
    for (int i = 1; i < c->n; i++)                     /* insertion sort by temperature */
        for (int j = i; j > 0 && c->x[j] < c->x[j - 1]; j--) {
            unsigned char tx = c->x[j], ty = c->y[j];
            c->x[j] = c->x[j - 1]; c->y[j] = c->y[j - 1];
            c->x[j - 1] = tx; c->y[j - 1] = ty;
        }
    for (int i = 1; i < c->n; i++) if (c->x[i] <= c->x[i - 1]) c->x[i] = (unsigned char)(c->x[i - 1] + 1);
    for (int i = c->n - 1; i >= 0; i--) {               /* pushed past hi: pull back down */
        int cap = i == c->n - 1 ? hi : c->x[i + 1] - 1;
        if (c->x[i] > cap) c->x[i] = (unsigned char)cap;
    }
    /* still not strictly rising (more points than degrees): drop the extras */
    int k = 1;
    for (int i = 1; i < c->n; i++) if (c->x[i] > c->x[k - 1]) { c->x[k] = c->x[i]; c->y[k] = c->y[i]; k++; }
    c->n = (unsigned char)(k < 2 ? 2 : k);
    if (k < 2) { c->x[0] = (unsigned char)lo; c->x[1] = (unsigned char)hi; }
}

static void sanitizeLight(Light *L)
{
    if (L->fx >= FX_COUNT) L->fx = FX_STATIC;
    if (L->speed > 100) L->speed = 50;
    if (L->palette >= PAL_COUNT) L->palette = PAL_DEFAULT;
    if (L->bright > 100) L->bright = 100;
    L->color &= 0xFFFFFF;
    L->color2 &= 0xFFFFFF;
}

/* every field checked, whatever is in the registry */
static void sanitizeSettings(Settings *s)
{
    if (s->nprof < 1 || s->nprof > LK_MAXPROF) { lkDefaults(s); return; }
    sanitizeLight(&s->all);
    sanitizeLight(&s->fans);
    for (int i = 0; i < LK_MAXCH; i++) sanitizeLight(&s->ch[i]);
    s->sync = s->sync ? 1 : 0;
    s->linkFans = s->linkFans ? 1 : 0;
    if (s->active >= s->nprof) s->active = 0;
    for (int i = 0; i < s->nprof; i++) {
        Profile *p = &s->prof[i];
        p->name[31] = 0;
        if (!p->name[0]) wsprintfW(p->name, L"Profile %d", i + 1);
        if (p->sensor > SENS_CPU) p->sensor = SENS_LIQUID;
        if (p->pumpMode > PUMP_EXTREME) p->pumpMode = PUMP_CURVE;
        normalizeCurve(&p->fan, LK_RANGE[p->sensor][0], LK_RANGE[p->sensor][1], LK_FAN_MIN);
        normalizeCurve(&p->pump, LK_RANGE[p->sensor][0], LK_RANGE[p->sensor][1], LK_PUMP_MIN);
    }
    s->version = 5;
}

/* before 1.4 speed was 0 / 1 / 2 (slow / normal / fast) and there were no palettes */
static void upgradeLight(Light *L)
{
    L->speed = (unsigned char)(L->speed == 0 ? 15 : L->speed == 2 ? 85 : 50);
    L->palette = PAL_DEFAULT;
    if (lkFxBackground(L->fx)) L->color2 = 0x000000;
}

static void upgradeSpeeds(Settings *s)
{
    upgradeLight(&s->all);
    upgradeLight(&s->fans);
    for (int i = 0; i < LK_MAXCH; i++) upgradeLight(&s->ch[i]);
    s->version = 5;
}

static void loadSettings(void)
{
    static BYTE raw[sizeof(Settings) > sizeof(SettingsV1) ? sizeof(Settings) : sizeof(SettingsV1)];
    HKEY k;
    DWORD sz = sizeof raw, type = 0;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"Settings", NULL, &type, raw, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz >= 4) {
            unsigned ver = *(unsigned *)raw;
            if (ver == 5 && sz == sizeof(Settings)) { memcpy(&g_set, raw, sizeof g_set); ok = 1; }
            else if (ver == 4 && sz == sizeof(Settings)) { memcpy(&g_set, raw, sizeof g_set); upgradeSpeeds(&g_set); ok = 1; }
            else if (ver == 3 && sz == offsetof(Settings, fans)) {       /* v1.1: no linked fans yet */
                memcpy(&g_set, raw, sz);
                g_set.fans = g_set.all;
                g_set.linkFans = 0;
                upgradeSpeeds(&g_set);
                ok = 1;
            }
            else if (ver == 1 && sz == sizeof(SettingsV1)) { migrateV1((const SettingsV1 *)raw); ok = 1; }
        }
        RegCloseKey(k);
    }
    if (!ok) lkDefaults(&g_set);
    sanitizeSettings(&g_set);
}

static void saveSettings(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"Settings", 0, REG_BINARY, (const BYTE *)&g_set, sizeof g_set);
        RegCloseKey(k);
    }
}

/* Fans tab settings: HKCU\Software\TitanControl\FanCfg (binary FanCfg), and the same in FanCfgBak (2.9.100) */
static int g_fanCfgFromBak;
static void loadFanCfg(void)
{
    HKEY k;
    DWORD sz = sizeof g_fcfg, type = 0;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExW(k, L"FanCfg", NULL, &type, (BYTE *)&g_fcfg, &sz) == ERROR_SUCCESS && type == REG_BINARY &&
             sz == sizeof g_fcfg && g_fcfg.version == FANCFG_VERSION && g_fcfg.size == sizeof g_fcfg;
        if (!ok) {                                       /* 2.9.100: the copy kept beside it (an older Panel that ran once may have overwritten FanCfg) */
            sz = sizeof g_fcfg;
            ok = RegQueryValueExW(k, L"FanCfgBak", NULL, &type, (BYTE *)&g_fcfg, &sz) == ERROR_SUCCESS && type == REG_BINARY &&
                 sz == sizeof g_fcfg && g_fcfg.version == FANCFG_VERSION && g_fcfg.size == sizeof g_fcfg;
            if (ok) g_fanCfgFromBak = 1;
        }
        if (!ok) {                                       /* before 2.9.47: two outputs; carry them over, CPU_FAN gets its default */
            FanCfgV1 o;
            DWORD s1 = sizeof o;
            if (RegQueryValueExW(k, L"FanCfg", NULL, &type, (BYTE *)&o, &s1) == ERROR_SUCCESS && type == REG_BINARY &&
                s1 == sizeof o && o.version == 1 && o.size == sizeof o) {
                fanDefaults(&g_fcfg);
                g_fcfg.master = o.master; g_fcfg.delay = o.delay;
                g_fcfg.c[FT_CHASSIS] = o.c[0]; g_fcfg.c[FT_GPU] = o.c[1];
                ok = 1;
            }
        }
        RegCloseKey(k);
    }
    if (!ok) fanDefaults(&g_fcfg);
    g_fcfg.cpuSync = 1;                                  /* always for now: the board's radiator fans follow the AIO curve */
    g_fcfg.master = !!g_fcfg.master;
    if (g_fcfg.delay < 0 || g_fcfg.delay > 300) g_fcfg.delay = 30;
    for (int t = 0; t < FAN_NT; t++) {
        FanCurve *f = &g_fcfg.c[t];
        g_fcfg.en[t] = 1;                               /* per-fan off switches were removed (v2.9.13): always on */
        f->name[23] = 0;
        if (!lstrcmpW(f->name, L"Top Exhaust")) lstrcpyW(f->name, L"Top Intake");   /* the top fans pull air in now (v2.9.7) */
        if (f->src < 0 || f->src >= FSRC_N) f->src = FSRC_GEDGE;
        if (f->mix < FMIX_ONE || f->mix > FMIX_AVG) f->mix = FMIX_ONE;
        f->mask &= (1u << FSRC_N) - 1;
        if (f->mix != FMIX_ONE && !f->mask) f->mix = FMIX_ONE;
        if (f->hyst < 0 || f->hyst > 10) f->hyst = 3;
        if (f->resp < 0 || f->resp > 30) f->resp = 3;
        if (f->maxSpd < 20 || f->maxSpd > 100) f->maxSpd = 100;
        if (f->tMin < 0 || f->tMax > 125 || f->tMax - f->tMin < 20) { f->tMin = 20; f->tMax = 120; }
        normalizeCurve(&f->cv, f->tMin, f->tMax, 0);
    }
}

static void saveFanCfg(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"FanCfg", 0, REG_BINARY, (const BYTE *)&g_fcfg, sizeof g_fcfg);
        RegSetValueExW(k, L"FanCfgBak", 0, REG_BINARY, (const BYTE *)&g_fcfg, sizeof g_fcfg);
        RegCloseKey(k);
    }
}

static void redraw(void);
static void savePlace(HWND hwnd);
static RECT g_dirty;                                   /* 2.9.142: an area to repaint while the rest of the page stays */
static int g_dirtyOn;
static int g_inMove, g_movePending;                    /* 2.9.144: the window is being dragged: hold repaints until it stops */

/* push to the hub now, write to the registry a moment later */
static void titanChanged(void);
/* GPU fan: Normal / Quiet. The curve in use lives in g_fcfg.c[FT_GPU]; the other one in the registry (GpuCurveAlt). */
static void gpuAltSave(const FanCurve *alt)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, L"GpuCurveAlt", 0, REG_BINARY, (const BYTE *)alt, sizeof *alt);
    RegCloseKey(k);
}

static int gpuAltLoad(FanCurve *alt)
{
    HKEY k;
    DWORD type, sz = sizeof *alt;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    ok = RegQueryValueExW(k, L"GpuCurveAlt", NULL, &type, (BYTE *)alt, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof *alt &&
         alt->cv.n >= 2 && alt->cv.n <= LK_MAXPTS;
    RegCloseKey(k);
    if (ok) {                                            /* the same bounds as loadFanCfg (2.9.155) */
        alt->name[23] = 0;
        if (alt->src < 0 || alt->src >= FSRC_N) alt->src = FSRC_GEDGE;
        if (alt->mix < FMIX_ONE || alt->mix > FMIX_AVG) alt->mix = FMIX_ONE;
        alt->mask &= (1u << FSRC_N) - 1;
        if (alt->mix != FMIX_ONE && !alt->mask) alt->mix = FMIX_ONE;
        if (alt->hyst < 0 || alt->hyst > 10) alt->hyst = 3;
        if (alt->resp < 0 || alt->resp > 30) alt->resp = 3;
        if (alt->maxSpd < 20 || alt->maxSpd > 100) alt->maxSpd = 100;
        if (alt->tMin < 0 || alt->tMax > 125 || alt->tMax - alt->tMin < 20) { alt->tMin = 20; alt->tMax = 120; }
        normalizeCurve(&alt->cv, alt->tMin, alt->tMax, 0);
    }
    return ok;
}

/* the LED heat calibration (2.9.92), kept in the registry */
static void ledCalSave(const LedCal *c)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, L"LedCal", 0, REG_BINARY, (const BYTE *)c, sizeof *c);
    RegCloseKey(k);
}

static void ledCalLoad(void)
{
    HKEY k;
    LedCal c;
    DWORD type, sz = sizeof c;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(k, L"LedCal", NULL, &type, (BYTE *)&c, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof c && c.valid &&
        c.ver == 2 && c.k[0] >= 0 && c.k[0] < 25 && c.k[1] >= 0 && c.k[1] < 25 && c.k[2] >= 0 && c.k[2] < 25 &&
        c.h50 >= 0 && c.h50 < 30 && c.h100 >= 0 && c.h100 < 30)
        lkSetLedCal(&c);
    RegCloseKey(k);
}

static void saveFanCfg(void);
static void gpuQuietSet(int on)
{
    if (on == g_gpuQuiet) return;
    FanCurve alt;
    if (!gpuAltLoad(&alt)) return;
    FanCurve cur = g_fcfg.c[FT_GPU];
    g_fcfg.c[FT_GPU] = alt;
    gpuAltSave(&cur);
    g_gpuQuiet = on;
    regSet(L"GpuQuiet", (DWORD)on);
    fanSetCfg(&g_fcfg);
    saveFanCfg();
}

static Profile *curProf(void);
static int g_noAio;                                /* 2.9.156: no iCUE LINK cooler in this run: CPU_FAN follows the CPU's temperature */
static int cpuSyncActive(void) { return !g_noAio && g_fcfg.cpuSync && curProf()->sensor == SENS_LIQUID; }
static void pushAioCurve(void) { fanSetAioCurve(&curProf()->fan, !g_noAio && curProf()->sensor == SENS_LIQUID); }

static void changed(void)
{
    if (aioSel()) {                                      /* the AIO profile's fan / pump curve */
        pushAioCurve();
        titanChanged();
        return;
    }
    if (g_tab == 2) {                                  /* the Fans tab's curves use the same editor */
        fanSetCfg(&g_fcfg);
        SetTimer(g_hwnd, TIMER_FSAVE, 700, NULL);
        redraw();
        return;
    }
    titanChanged();
}

static void titanChanged(void)
{
    lkSetSettings(&g_set);
    pushAioCurve();
    SetTimer(g_hwnd, TIMER_SAVE, 700, NULL);
    redraw();
}

/* ------------------------------------------------------------------ start with Windows (Task Scheduler,
 * because an app that runs as administrator can't start from the Run key) */
static int runHidden(const wchar_t *cmdline)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t buf[2048];
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    lstrcpynW(buf, cmdline, 2048);
    if (!CreateProcessW(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

/* schtasks by full path, never through the search path */
static void schtasks(const wchar_t *args, int *rc)
{
    wchar_t sys[MAX_PATH], cmd[MAX_PATH * 3];
    GetSystemDirectoryW(sys, MAX_PATH);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"\"%ls\\schtasks.exe\" %ls", sys, args);
    int r = runHidden(cmd);
    if (rc) *rc = r;
}

static int taskExists(void) { int rc = -1; schtasks(L"/query /tn \"Flux\"", &rc); return rc == 0; }

/* the installed copy: %ProgramFiles%\Panel\Panel.exe (only administrators can change it) */
static void installDir(wchar_t *dir)              /* dir: MAX_PATH */
{
    wchar_t pf[MAX_PATH];
    updProgramFiles(pf);                             /* 1.1.23: the known folder, not environment variables */
    StringCchPrintfW(dir, MAX_PATH, L"%ls\\Panel", pf);
}

static int sameFile(const wchar_t *a, const wchar_t *b)
{
    wchar_t fa[MAX_PATH], fb[MAX_PATH];
    if (!GetFullPathNameW(a, MAX_PATH, fa, NULL) || !GetFullPathNameW(b, MAX_PATH, fb, NULL)) return 0;
    return !lstrcmpiW(fa, fb);
}

/* copies this exe into Program Files (if it is newer there, or not there yet); returns the installed path */
static int installSelf(wchar_t *dst)                /* dst: MAX_PATH */
{
    wchar_t self[MAX_PATH], dir[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    installDir(dir);
    if (FAILED(StringCchPrintfW(dst, MAX_PATH, L"%ls\\Panel.exe", dir))) return 0;
    if (sameFile(self, dst)) return 1;
    CreateDirectoryW(dir, NULL);
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    /* only a newer file replaces the installed one: an old download run again must not undo an update */
    if (GetFileAttributesExW(dst, GetFileExInfoStandard, &b) && GetFileAttributesExW(self, GetFileExInfoStandard, &a) &&
        CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) <= 0) return 1;
    return CopyFileW(self, dst, FALSE) != 0;
}

static void xmlEsc(const wchar_t *s, wchar_t *out, int cap)
{
    int n = 0;
    for (; *s && n < cap - 7; s++) {
        const wchar_t *r = *s == L'&' ? L"&amp;" : *s == L'<' ? L"&lt;" : *s == L'>' ? L"&gt;" : NULL;
        if (r) { lstrcpyW(out + n, r); n += lstrlenW(r); }
        else out[n++] = *s;
    }
    out[n] = 0;
}

static int createTask(void)
{
    wchar_t exe[MAX_PATH], exeX[MAX_PATH * 2], dom[128] = L"", usr[128] = L"", user[260], userX[600], dir[MAX_PATH], path[MAX_PATH];
    static wchar_t xml[8192];
    if (!installSelf(exe)) return 0;                   /* never register a path others could change */
    GetEnvironmentVariableW(L"USERDOMAIN", dom, 128);
    GetEnvironmentVariableW(L"USERNAME", usr, 128);
    if (dom[0]) StringCchPrintfW(user, ARRAYSIZE(user), L"%ls\\%ls", dom, usr); else StringCchCopyW(user, ARRAYSIZE(user), usr);
    xmlEsc(exe, exeX, MAX_PATH * 2);
    xmlEsc(user, userX, 600);
    swprintf(xml, 8192,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>Starts Flux at sign-in</Description></RegistrationInfo>\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>%ls</UserId></LogonTrigger></Triggers>\r\n"
        L"<Principals><Principal id=\"Author\"><UserId>%ls</UserId><LogonType>InteractiveToken</LogonType>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<AllowHardTerminate>true</AllowHardTerminate><StartWhenAvailable>false</StartWhenAvailable>"
        L"<RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>"
        L"<IdleSettings><StopOnIdleEnd>false</StopOnIdleEnd><RestartOnIdle>false</RestartOnIdle></IdleSettings>"
        L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled><Hidden>false</Hidden>"
        L"<RunOnlyIfIdle>false</RunOnlyIfIdle><WakeToRun>false</WakeToRun>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
        L"<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure>"
        L"<Priority>4</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>%ls</Command><Arguments>--tray</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n", userX, userX, exeX);
    /* the task definition goes next to the installed exe (admin-only folder), not %TEMP% */
    installDir(dir);
    StringCchPrintfW(path, ARRAYSIZE(path), L"%ls\\task.xml", dir);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD w;
    WORD bom = 0xFEFF;
    WriteFile(f, &bom, 2, &w, NULL);
    WriteFile(f, xml, (DWORD)(lstrlenW(xml) * sizeof(wchar_t)), &w, NULL);
    CloseHandle(f);                                    /* closed first: schtasks can't read a file we still hold for writing */
    wchar_t args[MAX_PATH + 80];
    StringCchPrintfW(args, ARRAYSIZE(args), L"/create /tn \"Flux\" /xml \"%ls\" /f", path);
    int rc = -1;
    schtasks(args, &rc);
    DeleteFileW(path);
    return rc == 0;
}

static void removeRunKey(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, L"TitanControl");
    RegCloseKey(k);
}

static int runKeyPresent(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    LONG r = RegQueryValueExW(k, L"TitanControl", NULL, NULL, NULL, NULL);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

/* lParam: 0 = just check, 1 = turn on, 2 = turn off */
static DWORD WINAPI autostartThread(LPVOID arg)
{
    int what = (int)(INT_PTR)arg;
    int oldRc = -1;
    schtasks(L"/query /tn \"TitanControl\"", &oldRc);         /* the task from when the app was called Titan Control */
    int aioRc = -1;
    schtasks(L"/query /tn \"AIOControl\"", &aioRc);            /* the task from when the app was called AIO Control */
    if (what == 0 && oldRc == 0) { schtasks(L"/delete /tn \"TitanControl\" /f", NULL); createTask(); }
    else if (what == 0 && aioRc == 0) { schtasks(L"/delete /tn \"AIOControl\" /f", NULL); createTask(); }
    else if (what == 0 && !taskExists()) {             /* 2.9.154: the task from when the app was called Alfred or Panel */
        int a = -1, p = -1;
        schtasks(L"/query /tn \"Alfred\"", &a);
        schtasks(L"/query /tn \"Panel\"", &p);
        if ((a == 0 || p == 0) && createTask()) {
            if (a == 0) schtasks(L"/delete /tn \"Alfred\" /f", NULL);
            if (p == 0) schtasks(L"/delete /tn \"Panel\" /f", NULL);
        } else if (a != 0 && p != 0 && runKeyPresent()) { removeRunKey(); createTask(); }
    }
    else if (what == 0 && runKeyPresent()) { removeRunKey(); createTask(); }   /* upgrade from the first release */
    else if (what == 0 && taskExists()) createTask();  /* keep the installed copy and the task up to date */
    int failed = 0;
    if (what == 1) { removeRunKey(); failed = !createTask(); }
    if (what == 2) {
        removeRunKey();
        schtasks(L"/delete /tn \"Flux\" /f", NULL);
        schtasks(L"/delete /tn \"Alfred\" /f", NULL);
        schtasks(L"/delete /tn \"Panel\" /f", NULL);
        schtasks(L"/delete /tn \"AIOControl\" /f", NULL);
        schtasks(L"/delete /tn \"TitanControl\" /f", NULL);
    }
    PostMessageW(g_hwnd, WM_X_AUTOST, (WPARAM)taskExists(), (LPARAM)failed);
    return 0;
}

static void autostartAsync(int what) { CloseHandle(CreateThread(NULL, 0, autostartThread, (LPVOID)(INT_PTR)what, 0, NULL)); }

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

/* ------------------------------------------------------------------ Fans tab */
#define FC_H   112
#define FC_GAP 10
#define FS_ROW 38
#define FS_PAD 6                         /* space above the first and below the last sensor row */
#define FR_BOT (GR_TOP + GR_H + 44 + ROW)             /* bottom of the curve group */

static const wchar_t *FSRC_DEF[FSRC_N] = { L"CPU", L"GPU", L"GPU hotspot", L"GPU memory", L"Coolant", L"Motherboard",
                                           L"SSD 1", L"SSD 2", L"SSD 3", L"SSD 4" };
static const wchar_t *srcLabel(const FanView *v, int i) { return v->srcName[i][0] ? v->srcName[i] : FSRC_DEF[i]; }
static int srcExists(const FanView *v, int i) { return i < FSRC_SSD0 || i - FSRC_SSD0 < v->nssd; }

/* the green marker in the graph: the temperature the curve is read at, and what Panel asks for */
/* the curve's value at t, as fans.c evaluates it (above the last point: 100%), capped by Max */
static int fanCurveAt(const FanCurve *f, float t)
{
    const Curve *c = &f->cv;
    int n = c->n < 1 ? 1 : c->n, p;
    if (t <= c->x[0]) p = c->y[0];
    else if (t > c->x[n - 1]) p = 100;
    else {
        p = c->y[n - 1];
        for (int i = 1; i < n; i++)
            if (t <= c->x[i]) {
                float a = (t - c->x[i - 1]) / (float)(c->x[i] - c->x[i - 1]);
                p = (int)lroundf(c->y[i - 1] + a * (c->y[i] - c->y[i - 1]));
                break;
            }
    }
    return p > f->maxSpd ? f->maxSpd : p;
}

/* the graph's markers: the blue one always sits on the curve (the temperature it is read at and the curve's %);
 * a manual override is a second, amber marker at the manual % (GPU: only when it is above the curve) */
static void fanLive(float *t, int *pct, int *live, int *man)
{
    const FanView *v = fanView();
    if (aioSel()) {                                      /* the AIO's curves: read on the hub's sensor */
        *t = g_st.state == LK_OK ? g_st.sensorUsed : NAN;
        *live = g_st.state == LK_OK && !isnan(*t);
        *pct = !*live ? -1 : aioSel() == 2 ? g_st.pumpPct : g_cpuFansUi ? v->outPct[FT_CPU] : g_st.fanPct;
        *man = -1;
        return;
    }
    const FanCurve *f = &g_fcfg.c[g_fcurve];
    FanCurve tmp;
    if (g_fcurve == FT_CPU && cpuSyncActive()) { tmp = *f; tmp.cv = curProf()->fan; tmp.src = FSRC_COOL; tmp.mix = FMIX_ONE; f = &tmp; }
    *t = v->inT[g_fcurve];
    if (isnan(*t) && f->mix == FMIX_ONE) *t = v->src[f->src];
    *live = v->ok && !isnan(*t);
    *pct = *live ? fanCurveAt(f, *t) : -1;
    *man = -1;
    int m = v->manual[g_fcurve];
    if (*live && m >= 0 && v->ctl[g_fcurve] == FCTL_ON && (g_fcurve == FT_GPU ? m > *pct : m != *pct)) *man = m;
}

static int fansCards(const FanView *v)
{
    int n = 1;                                            /* the Radeon */
    if (v->sio == SIO_OK) { for (int i = 0; i < v->nch; i++) if (v->ch[i].shown) n++; }
    else if (v->ok) n++;                                  /* one card that says why the board is not readable */
    return n;
}

/* one row per visible sensor, in the same order paintFans draws them (the card is sized from this) */
static int fansSensorRows(const FanView *v)
{
    int n = 0;
    if (!T.grid && !T.cards) {                           /* Grid / Cards already show these in the KPI strip or hero cards */
        if (v->srcShow[FSRC_CPU]) n++;
        if (v->srcShow[FSRC_COOL]) n++;
        if (v->srcShow[FSRC_GEDGE]) n++;
        if (v->srcShow[FSRC_GHOT]) n++;
        if (v->srcShow[FSRC_GMEM]) n++;
    }
    n += v->nsen;                                                 /* motherboard Super I/O, already 30 s held */
    for (int i = 0; i < v->nssd; i++) if (v->srcShow[FSRC_SSD0 + i]) n++;
    return n;
}

static int rolesHint(const FanView *v)              /* the board can be driven, and no header has a role yet */
{
    if (!v->ok || !v->canRole) return 0;
    int any = 0;
    for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) { if (v->role[i]) return 0; if (v->ch[i].shown) any = 1; }
    return any;
}
static int fansWarnLines(const FanView *v) { return rolesHint(v) + (v->fanControlRunning ? 1 : 0) + (v->warn[0] ? 1 : 0); }
static float fansSensTop(const FanView *v)
{
    return G_Y + fansCards(v) * FROW_H + 8 + fansWarnLines(v) * 18 + 22;
}

/* reserved Fans height: enough cards and sensors that showing or hiding a row never resizes the window */
#define FAN_RESERVE_CARDS 3
#define FAN_RESERVE_WARN  2
#define FAN_RESERVE_SENS  11        /* CPU, coolant, GPU x3, motherboard (+ optional), 4 NVMe */
/* ---- the simulator (2.9.118; typed values and Apply / Reset since 2.9.119): to hear the fans as they would run at a
 * GPU / liquid temperature. Type a temperature (either or both), Apply: the curves see it, if above the real one
 * (never slower than real). Reset: back to the real temperatures. The readings stay real. */
static int g_simOn[2], g_simVal[2] = { -1, -1 };    /* 0: GPU, 1: liquid; -1: blank */
static float g_simBox[2][4];                         /* the typed fields (x0, y0, x1, y1) */
static void simPush(void)
{
    float g = g_simOn[0] ? (float)g_simVal[0] : NAN, l = g_simOn[1] ? (float)g_simVal[1] : NAN;
    fanSimulate(g, l);
    lkSimulateLiquid(l);
}
#define SIM_H (28 + 3 * ROW + 34)
static HWND g_rpmEdit;
static int g_rpmEditT = -1;
static void paintSim(float x, float y)
{
    float R = x + COLW - 16;
    sectionTitle(L"Simulate", x, y);
    y += 28;
    group(x, y, 3 * ROW);
    static const wchar_t *lab[2] = { L"GPU temp", L"Liquid temp" };
    static const wchar_t *sub[2] = { L"Top fans and GPU fans", L"Front fans and pump" };
    for (int i = 0; i < 2; i++) {
        float ry = y + i * ROW;
        if (i) sep(x, ry);
        wchar_t sb[96], vs[16];
        if (g_simOn[i]) swprintf(sb, 96, L"Running as at %d\x00B0", g_simVal[i]);
        else lstrcpyW(sb, sub[i]);
        rowLabel(x, ry, ROW, lab[i], sb, COLW - 32 - 110);
        float bx = R - 96, by = ry + ROW / 2.0f - 15;
        g_simBox[i][0] = bx; g_simBox[i][1] = by; g_simBox[i][2] = bx + 96; g_simBox[i][3] = by + 30;
        fillRR(bx, by, 96, 30, 8, g_hot == H_SIMBOX && g_hotSeg == i ? T.hover : T.track);
        if (!(g_rpmEdit && g_rpmEditT == 100 + i)) {
            if (g_simVal[i] >= 0) swprintf(vs, 16, L"%d \x00B0C", g_simVal[i]); else lstrcpyW(vs, L"\x2013");
            text(vs, bx, by, g_simVal[i] >= 0 ? 96 - 12 : 96, 30, 12.5f, g_simVal[i] >= 0, g_simVal[i] >= 0 ? (g_simOn[i] ? C_ACCENT() : T.text) : T.faint, g_simVal[i] >= 0 ? 2 : 1);
        }
        zone(H_SIMBOX, bx, by, 96, 30, 0, i);
    }
    float ry = y + 2 * ROW;
    sep(x, ry);
    int on = g_simOn[0] || g_simOn[1];
    text(on ? L"Simulating" : L"Off: the fans follow the real temperatures", x + 16, ry, COLW - 32 - 2 * 96 - 20, ROW, 12, on, on ? C_ACCENT() : T.sub, 0);
    button(H_SIMRESET, R - 96, ry + (ROW - 30) / 2.0f, 96, 30, L"Reset");
    button(H_SIMAPPLY, R - 2 * 96 - 10, ry + (ROW - 30) / 2.0f, 96, 30, L"Apply");
    textWrap(L"Type a temperature, Apply, and listen. The fans never run slower than the real temperature needs. Reset: back to the curves.",
             x + 16, y + 3 * ROW + 4, COLW - 32, 30, 11, T.sub);
}

static float fansBottomReserved(void)
{
    float left = G_Y + FAN_RESERVE_CARDS * FROW_H + 8 + FAN_RESERVE_WARN * 18 + 22 + 28 + FAN_RESERVE_SENS * FS_ROW + 2 * FS_PAD;
    float right = FR_BOT + 22 + SIM_H;                   /* the simulator under the curves */
    if (right > left) left = right;
    return left > FR_BOT ? left : FR_BOT;
}

/* Tune Checker: processor block (16 cores = 2 rows of chips) + save buttons + note, and
 * graphics (4 rows + the Fans check row). */
static float tuneBottomReserved(void)
{
    const float CH = 46;
    int crow = (16 + 7) / 8;                                  /* MAXCORES in two rows */
    float gh = ROW + crow * (CH + 8) + 6 + ROW;
    float left = G_Y + gh + 16 + 36 + 50 + 80;                /* buttons + the read-only note */
    float right = G_Y + 4 * ROW + 16 + ROW;                   /* graphics + Fans row */
    return left > right ? left : right;
}

static void ftoggle(int id, int val, float right, float cy, int on)
{
    int hot = g_hot == id && g_hotSeg == val;
    if (T.ink) {
        float w = 64, h = 22, x = right - w, y = cy - h / 2;
        inkSwitch(x, y, w, h, on, hot);
        zone(id, x - 4, y - 4, w + 8, h + 8, 0, val);
        return;
    }
    float w = 36, h = 21, x = right - w, y = cy - h / 2;
    fillRR(x, y, w, h, h / 2, on ? TOGGLE_ON() : (hot ? T.hover : T.track));
    float kx = on ? x + w - h / 2 : x + h / 2;
    circle(kx, cy + 0.6f, h / 2 - 2.2f, 0x22000000);
    circle(kx, cy, h / 2 - 2.5f, KNOB_C());
    zone(id, x - 4, y - 4, w + 8, h + 8, 0, val);
}

#define FT_AIO FAN_NT                               /* the Titan's radiator fans: a third manual slider (link.c, not fans.c) */
static float g_fsx0[FAN_NT + 1], g_fsx1[FAN_NT + 1]; /* the manual sliders (Top Intake, GPU Fan, AIO Fans), as last drawn */
static int g_fmanDrag = -1, g_fmanT;               /* the value being dragged, and which output */
static DWORD g_fmanAt;
#define FDRAG(t) ((t) == FT_GPU ? 6 : (t) == FT_AIO ? 7 : (t) == FT_CPU ? 8 : 3)   /* g_dragSlider while a fan slider is held */

/* a typed RPM target (click the RPM figure): Panel moves the manual % until the fans run at it (rpmTick, every second) */
static int g_rpmTgt[FAN_NT + 1], g_rpmCmd[FAN_NT + 1], g_rpmP0[FAN_NT + 1], g_rpmR0[FAN_NT + 1];   /* P0/R0: the last settled point */
static ULONGLONG g_rpmAt[FAN_NT + 1];
static float g_rpmBox[FAN_NT + 1][4];              /* where each card's RPM figure is, as last drawn */
static int rpmNow(int t);
static WNDPROC g_rpmEditOld;

/* slider: -1 a plain bar; else the knob's %, and the card gets the manual override slider (Titan style) */
/* titanLines: the CPU Fan card shows the Titan 280 RX's two fans as two fixed rows (no board PWM, no bar). */
static int titanFans(int rpm[2], int pct[2])
{
    int n = 0;
    if (g_st.state != LK_OK) return 0;
    for (int i = 0; i < g_st.ndev && n < 2; i++)
        if (devIsFan(&g_st.dev[i])) { rpm[n] = g_st.dev[i].rpm; pct[n] = g_st.dev[i].pct; n++; }
    return n;
}
/* the first header that follows a curve: its RPM stands for the curve's fans */
static int boardCh(int t)
{
    const FanView *v = fanView();
    int want = t == FT_CPU ? HR_CPU : HR_CASE;
    for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) if (v->role[i] == want && v->ch[i].shown) return i;
    return t == FT_CPU ? 1 : 0;
}
/* an AIO that isn't there (an air cooler now, or a different one): after half a minute without a hub the CPU fans follow the
 * CPU's temperature; the hub coming back turns it round (2.9.156) */
static void cpuCurveKeep(int back)                  /* the curve that follows the liquid: kept while there is no AIO, put back with it */
{
    HKEY k;
    FanCurve c;
    DWORD sz = sizeof c, ty = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (!back) RegSetValueExW(k, L"CpuCurveAio", 0, REG_BINARY, (const BYTE *)&g_fcfg.c[FT_CPU], sizeof c);
    else if (RegQueryValueExW(k, L"CpuCurveAio", NULL, &ty, (BYTE *)&c, &sz) == ERROR_SUCCESS) {
        if (ty == REG_BINARY && sz == sizeof c && c.src == FSRC_COOL) {
            c.name[ARRAYSIZE(c.name) - 1] = 0;
            g_fcfg.c[FT_CPU] = c;
            fanSetCfg(&g_fcfg);
            saveFanCfg();
        }
        RegDeleteValueW(k, L"CpuCurveAio");
    }
    RegCloseKey(k);
}
static void aioPresence(void)
{
    static int had; static ULONGLONG goneAt;
    ULONGLONG now = GetTickCount64();
    static int back;
    if (g_st.state == LK_OK || g_st.state == LK_ICUE) { had = 1; goneAt = 0; if (!back) { back = 1; cpuCurveKeep(1); } }
    else if (g_st.state == LK_NOTFOUND && !goneAt) goneAt = now;
    int no = goneAt && now - goneAt > (had ? 120000u : 30000u);
    if (no == g_noAio) return;
    g_noAio = no;
    if (no && g_fcfg.c[FT_CPU].src == FSRC_COOL && g_fcfg.c[FT_CPU].mix == FMIX_ONE) {
        wchar_t nm[24];
        cpuCurveKeep(0);
        back = 0;
        lstrcpynW(nm, g_fcfg.c[FT_CPU].name, 24);
        fanDefaultAir(&g_fcfg.c[FT_CPU]);
        if (nm[0]) lstrcpynW(g_fcfg.c[FT_CPU].name, nm, 24);
        fanSetCfg(&g_fcfg);
        saveFanCfg();
    }
    pushAioCurve();
    logWhy(LG_INFO, no ? L"Why: without the AIO's hub there is no liquid temperature to follow. An air cooler's fans, or another maker's cooler, belong on the CPU's own temperature."
                       : L"Why: the hub answers again, so the radiator fans follow the liquid as before.",
           no ? L"No iCUE LINK cooler: the CPU fans follow the CPU temperature" : L"The iCUE LINK cooler is here: the CPU fans follow the liquid");
    redraw();
}
/* fans on the board's CPU_FAN instead of the AIO hub: the hub reports no fans of its own and CPU_FAN turns.
 * Decided only when both are readable; otherwise the last verdict (registry) stands. */
static void cpuFansCheck(void)
{
    const FanView *v = fanView();
    if (v->ok && v->canRole) {                           /* 2.9.156: a header given to the CPU curve by hand, or no AIO at all and CPU_FAN turns */
        int by = 0, mine = !lstrcmpiW(v->board, L"ROG STRIX B850-I GAMING WIFI");   /* there CPU_FAN may hold only the AIO's tach lead: judged below */
        for (int i = 0; i < v->nch && i < FAN_MAXCH; i++) if (v->role[i] == HR_CPU && (i != 1 || !mine)) by = 1;
        if (g_noAio && v->role[1] == HR_CPU && v->ch[1].rpm >= 150) by = 1;
        if (by) {
            if (!g_cpuFansUi) { g_cpuFansUi = 1; regSet(L"CpuFansOnBoard", 1); redraw(); }
            fanSetCpuFans(1);
            return;
        }
    }
    if (g_noAio) return;
    if (g_st.state != LK_OK || !v->ok || v->sio != SIO_OK || v->nch < 2) return;
    int tr[2] = { -1, -1 }, tp[2], hubFans = titanFans(tr, tp), on, r = v->ch[1].rpm;
    static int pend = -1, seen;                          /* the same verdict 3 seconds running before it changes */
    if (hubFans > 0) on = 0;
    else if (r >= 150 && r <= 10000) on = 1;             /* a real reading, not a Super I/O glitch */
    else return;
    if (on == g_cpuFansUi) { pend = -1; return; }
    if (on != pend) { pend = on; seen = 1; return; }
    if (++seen < 3) return;
    pend = -1;
    g_cpuFansUi = on;
    fanSetCpuFans(on);
    regSet(L"CpuFansOnBoard", (DWORD)on);
    logAdd(LG_INFO, on ? L"Fans found on the board's CPU_FAN and none on the AIO hub: Flux controls them as Radiator Fans (AIO fan curve)"
                       : L"The AIO hub has its own fans again: CPU_FAN goes back to BIOS");
    if (!on && g_fcurve == FT_CPU) g_fcurve = FT_CHASSIS;
    redraw();
}

/* 2.9.91: the fans as full-width rows in one card (was a 2 + 1 grid): a coloured ring with the % inside, the name and
 * "following -> what" on the top line, the manual slider under it with the RPM at its right end */
static int g_rowHdr = -1, g_rowKey;                /* set before a row: its board header (a menu on what it follows), and its own ring animation */
static void fanRow(float x, float y, float w, const wchar_t *name, const wchar_t *tag, ARGB tagC, int pct, int rpm, int dim, int tgt,
                   int slider, int manual, int titanLines)
{
    float R = x + w - 18, cy = y + FROW_H / 2.0f;
    wchar_t ttb[64], pv[16], rv[48];
    if (slider >= 0 && tgt >= 0 && tgt <= FAN_NT && g_rpmTgt[tgt] > 0) {   /* a typed RPM target says so */
        if (g_rpmCmd[tgt] >= 100 && rpmNow(tgt) >= 0 && rpmNow(tgt) < g_rpmTgt[tgt] * 97 / 100) swprintf(ttb, 64, L"Max \x00B7 the fans top out below %d RPM", g_rpmTgt[tgt]);
        else swprintf(ttb, 64, L"Manual \x00B7 target %d RPM", g_rpmTgt[tgt]);
        tag = ttb; tagC = C_AMBER;
    }
    /* the ring (green, amber from 70%, red from 90%) with the % inside; it fills smoothly to a new value (~0.4 s) */
    {
        /* 2.9.124: from where it was to the new value over 0.45 s (ease-out), timed from when the value changed:
         * before, the time since the last repaint (~1 s) made the first frame do nearly all of it */
        static float from[16], to[16] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }, shown[16];
        static ULONGLONG at[16];
        int k = tgt >= 0 && tgt < 7 ? tgt : 7 + g_rowKey % 8;
        float want = pct >= 0 ? (float)pct : 0;
        ULONGLONG now = GetTickCount64();
        if (to[k] < 0) { from[k] = to[k] = shown[k] = want; at[k] = now; }
        else if (want != to[k]) { from[k] = shown[k]; to[k] = want; at[k] = now; }
        float t = (float)(now - at[k]) / 450.0f;
        if (t >= 1) shown[k] = to[k];
        else {
            float e = 1 - (1 - t) * (1 - t) * (1 - t);   /* ease-out cubic */
            shown[k] = from[k] + (to[k] - from[k]) * e;
            if (!g_gaugeMoving) SetTimer(g_hwnd, TIMER_RING, 16, NULL);
            g_gaugeMoving = 1;
        }
        g_gaugeF = shown[k];
    }
    if (pct >= 0) wsprintfW(pv, L"%d%%", pct); else lstrcpyW(pv, L"\x2013");
    if (T.ink) {                                         /* 2.9.135 Ink: the % large in mono over a 10-segment bar */
        float pf = g_gaugeF >= 0 ? g_gaugeF : (float)(pct > 0 ? pct : 0);
        g_gaugeF = -1;
        if (pf > 100) pf = 100;
        if (pf < 0) pf = 0;
        ARGB on = dim ? T.faint : ARGBC(pct >= 90 ? 0xEF4444 : pct >= 70 ? 0xF59E0B : ACCENT_INK);
        text(pv, x + 14, cy - 24, 72, 26, 20, 1, dim ? T.faint : T.text, 0);
        float bx = x + 15, by = cy + 7, sw = 5.4f, gap = 1.35f, bh = 10;
        for (int i = 0; i < 10; i++) {
            float sx = bx + i * (sw + gap), lit = pf / 10.0f - i;    /* how much of this segment is lit, 0..1 */
            if (lit >= 1) fillRect(sx, by, sw, bh, on);
            else {
                fillRect(sx, by, sw, bh, T.hover);
                if (lit > 0.02f) fillRect(sx, by, sw * lit, bh, on);   /* the segment it is filling, smoothly */
            }
        }
    } else {
        gauge(x + 46, cy, 27, 4, pct, dim ? T.faint : C_ACCENT());
        text(pv, x + 16, cy - 12, 60, 24, pct >= 100 ? 13 : 14.5f, 2, dim ? T.faint : T.text, 1);
    }

    float nx = x + 92, ty = y + 15, sy = y + FROW_H - 22;
    /* the RPM, at the right end of the slider's line (click it to type a target) */
    int typable = slider >= 0 && tgt >= 0 && tgt <= FAN_NT;
    if (titanLines || tgt == FT_AIO) {
        int tr[2] = { -1, -1 }, tp[2] = { -1, -1 };
        int n = titanFans(tr, tp);
        if (typable && g_rpmTgt[tgt] > 0 && tr[0] >= 0) wsprintfW(rv, L"%d / %d RPM", tr[0], g_rpmTgt[tgt]);
        else if (n == 2) wsprintfW(rv, L"%d \x00B7 %d RPM", tr[0], tr[1]);
        else if (tr[0] >= 0) fmtRpm(tr[0], rv);
        else lstrcpyW(rv, L"\x2013 RPM");
    } else if (typable && g_rpmTgt[tgt] > 0) {
        if (rpm >= 0) wsprintfW(rv, L"%d / %d RPM", rpm, g_rpmTgt[tgt]); else wsprintfW(rv, L"\x2013 / %d RPM", g_rpmTgt[tgt]);
    } else if (rpm >= 0) fmtRpm(rpm, rv); else lstrcpyW(rv, L"\x2013 RPM");
    float rw = textW(rv, 13, 1) + 6;
    if (rw < 76) rw = 76;
    int hot = typable && g_hot == H_FRPM && g_hotSeg == tgt;
    float ry = sy - 12;
    if (!(typable && g_rpmEdit && g_rpmEditT == tgt))
        text(rv, R - rw, ry, rw, 24, 13, 1, hot ? T.text : typable && g_rpmTgt[tgt] > 0 ? C_AMBER : dim ? T.faint : T.sub, 2);
    if (typable) {
        if (hot) fillRR(R - rw, ry + 21, rw, 1.5f, 0.75f, T.sub);
        zone(H_FRPM, R - rw - 4, ry, rw + 8, 24, 0, tgt);
        g_rpmBox[tgt][0] = R - rw - 4; g_rpmBox[tgt][1] = ry; g_rpmBox[tgt][2] = R; g_rpmBox[tgt][3] = ry + 24;
    }
    /* Auto (back to the curve) at the right of the top line when manual */
    float right = R;
    int ft = tgt >= 0 ? tgt : FT_CHASSIS;
    if (slider >= 0 && manual) {
        float aw = 50, ax = R - aw;
        fillRR(ax, ty, aw, 24, 7, g_hot == H_FAUTO && g_hotSeg == ft ? T.hover : T.track);
        text(L"Auto", ax, ty, aw, 24, 11.5f, 1, T.text, 1);
        zone(H_FAUTO, ax, ty, aw, 24, 0, ft);
        right = ax - 12;
    }
    /* the name, then "following -> what" (or the manual / other state) */
    float nw = textW(name, 14, 1);
    if (nw > right - nx) nw = right - nx;
    text(name, nx, ty, nw + 2, 24, 14, 1, dim ? T.faint : T.text, 0);
    float tx = nx + nw + 16, tagEnd = tx;
    if (tag && tag[0] && tx + 40 < right) {
        if (!wcsncmp(tag, L"Following ", 10)) {
            float fw2 = textW(L"following", 12, 0);
            text(L"following", tx, ty + 1, fw2 + 2, 24, 12, 0, T.sub, 0);
            float ax = tx + fw2 + 8, ay = ty + 13;
            line(ax, ay, ax + 12, ay, 1.4f, T.sub);
            line(ax + 8, ay - 3.5f, ax + 12, ay, 1.4f, T.sub);
            line(ax + 8, ay + 3.5f, ax + 12, ay, 1.4f, T.sub);
            text(tag + 10, ax + 20, ty + 1, right - ax - 20, 24, 12, 1, tagC, 0);
            tagEnd = ax + 20 + textW(tag + 10, 12, 1);
        } else { text(tag, tx, ty + 1, right - tx, 24, 12, 0, tagC, 0); tagEnd = tx + textW(tag, 12, 0); }
        if (g_rowHdr >= 0) {                             /* what this header follows: a menu */
            if (tagEnd > right - 4) tagEnd = right - 4;
            /* 1.1.18: no chevron (the user didn't like it): the text itself still opens the menu */
            zone(H_HDR, tx - 4, ty, tagEnd + 8 - tx, 24, 0, g_rowHdr);
        }
    }
    /* the slider (or a bar when Panel doesn't control it) */
    float sx0 = nx + 9, sx1 = R - rw - 18;
    if (titanLines) {
    } else if (slider < 0) {
        fillRR(sx0, sy - 2, sx1 - sx0, 4, 2, T.track);
        if (pct > 0) fillRR(sx0, sy - 2, (sx1 - sx0) * (pct > 100 ? 100 : pct) / 100.0f, 4, 2, dim ? T.faint : C_ACCENT());
    } else {
        float kx = sx0 + (sx1 - sx0) * (slider > 100 ? 100 : slider) / 100.0f;
        fillRR(sx0, sy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
        fillRR(sx0, sy - 2.5f, kx - sx0, 5, 2.5f, manual ? C_AMBER : C_ACCENT());
        circle(kx, sy + 0.6f, 9.5f, 0x26000000);
        circle(kx, sy, 9, KNOB_C());
        if (!T.dark) ring(kx, sy, 9, 1, T.line);
        zone(H_FSLIDER, sx0 - 12, sy - 12, sx1 - sx0 + 24, 24, 0, ft);
        g_fsx0[ft] = sx0; g_fsx1[ft] = sx1;
    }
}

static void fanCard(float x, float y, float w, const wchar_t *name, const wchar_t *tag, ARGB tagC, int pct, int rpm, int dim, int tgt, int en,
                    int slider, int manual, int titanLines)
{
    (void)en;
    fanRow(x, y, w, name, tag, tagC, pct, rpm, dim, tgt, slider, manual, titanLines);
}

/* the Titan 280 RX's two fans, from the same readings the Titan tab already shows (g_st; link.c is not touched) */

/* the Titan 280 RX's radiator fans in the Fans tab: what the AIO tab's curve gives them, and a manual override that can
 * only make them faster (link.c ends it by itself if the liquid reaches 50 C) */
static void aioCard(float x, float y, float w)
{
    wchar_t tb[64], lv[16];
    ARGB tc = T.faint;
    const wchar_t *tag;
    int ok = g_st.state == LK_OK, sl = -1, man = 0;
    int pct = ok ? g_st.fanPct : -1, m = ok ? g_st.fanManual : -1, cur = ok ? g_st.fanCurvePct : -1;
    if (!ok) tag = L"Titan not connected";
    else {
        man = m >= 0;
        sl = man ? m : pct;
        if (g_fmanT == FT_AIO && g_fmanDrag >= 0 && (g_dragSlider == 7 || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; m = g_fmanDrag; }
        if (man) {
            tc = C_AMBER;
            if (cur > m) swprintf(tb, 64, L"Manual %d%% \x00B7 curve is higher: %d%%", m, cur);
            else swprintf(tb, 64, L"Manual %d%%", m);
        } else {
            fmtTemp(g_st.sensorUsed, lv);
            swprintf(tb, 64, L"Following %ls %ls", g_st.sensorFallback || curProf()->sensor == SENS_LIQUID ? L"Liquid" : L"CPU", lv);
            tc = C_ACCENT();
        }
        tag = tb;
    }
    fanCard(x, y, w, L"AIO Fans", tag, tc, pct, -1, !ok, ok ? FT_AIO : -1, 0, sl, man, 0);
}

static void fanSourceText(const FanView *v, const FanCurve *f, wchar_t *out);

/* what a controllable fan's card says under its name */
#ifndef C_GREEN
#define C_GREEN (T.ocean ? ARGBC(0x6FD3B0) : ARGBC(0x10B981))
#endif
static const wchar_t *ctlTag(const FanView *v, int t, ARGB *c, wchar_t *buf)
{
    *c = T.faint;
    switch (v->ctl[t]) {
    case FCTL_ON:
        if (v->manual[t] >= 0) { *c = C_AMBER; swprintf(buf, 48, L"Manual %d%%", v->manual[t]); return buf; }
        else {
            wchar_t sn[48], tv[16];
            FanCurve onLiq;
            const FanCurve *fc = &g_fcfg.c[t];
            if (t == FT_CPU && v->nvmeBoost && v->nvmeSrc >= FSRC_SSD0 && v->nvmeSrc < FSRC_N) {
                /* 1.1.17: the NVMe boost is on: shown in green, so it reads as for a while */
                fmtTemp(v->src[v->nvmeSrc], tv);
                const wchar_t *dn = v->srcName[v->nvmeSrc];   /* "SSD D:" */
                swprintf(buf, 48, L"Following NVMe %ls %ls", !wcsncmp(dn, L"SSD ", 4) ? dn + 4 : dn, tv);
                *c = C_GREEN;
                return buf;
            }
            if (t == FT_CPU && cpuSyncActive()) { onLiq = *fc; onLiq.src = FSRC_COOL; onLiq.mix = FMIX_ONE; onLiq.mask = 1u << FSRC_COOL; fc = &onLiq; }
            fanSourceText(v, fc, sn);
            /* the live reading, as in the header (2.9.104): the curve itself works on the held value (hysteresis), shown under the graph */
            float live = fc->mix == FMIX_ONE && fc->src >= 0 && fc->src < FSRC_N && !isnan(v->src[fc->src]) ? v->src[fc->src] : v->inT[t];
            fmtTemp(live, tv);
            *c = C_ACCENT();
            swprintf(buf, 48, L"Following %ls %ls", sn, tv);
            return buf;
        }
    case FCTL_SAFE: *c = C_AMBER; return L"Sensor lost \x00B7 100%";
    case FCTL_WAIT: if (v->waitS > 0) { swprintf(buf, 48, L"Flux in %d s", v->waitS); return buf; } return L"Waiting for the sensor";
    case FCTL_BLOCKED: *c = C_AMBER; return L"Fan Control is running";
    case FCTL_ERR: *c = C_RED; return L"Write failed";
    default: return t == FT_GPU ? L"Driver" : L"BIOS";
    }
}

static void sensorRow(float x, float y, const wchar_t *label, const wchar_t *sub, float t, int first)
{
    float R = x + COLW - 16;
    if (!first) sep(x, y);
    if (sub && sub[0]) {
        text(label, x + 16, y + FS_ROW / 2.0f - 17, 250, 17, 12.5f, 0, T.text, 0);
        text(sub, x + 16, y + FS_ROW / 2.0f + 1, 270, 15, 10.5f, 0, T.faint, 0);
    } else text(label, x + 16, y, 250, FS_ROW, 12.5f, 0, T.text, 0);
    wchar_t v[16];
    fmtTemp(t, v);
    text(v, R - 120, y, 120, FS_ROW, 13.5f, 1, T.text, 2);
}

static const wchar_t *sioHint(int s)
{
    switch (s) {
    case SIO_NO_PAWNIO: return L"Install LibreHardwareMonitor once (it sets up PawnIO)";
    case SIO_NO_ACCESS: return L"Run Flux as administrator";
    case SIO_NO_MODULE: return L"PawnIO refused the LpcIO module";
    case SIO_BUSY: return L"Another program holds the ISA bus; retrying";
    case SIO_NOT_FOUND: return L"No Nuvoton Super I/O at 0x2E / 0x4E";
    case SIO_DENIED: return L"PawnIO refused the hardware-monitor ports";
    case SIO_BADVENDOR: return L"The chip did not answer as Nuvoton";
    case SIO_UNKNOWN: return L"Unsupported chip or base address";
    default: return L"Looking for the Super I/O\x2026";
    }
}

/* [ - value + ] right-aligned at `right`; code: 0 hysteresis, 1 response time, 2 max speed, 3 start delay */
static void stepperW(int id, int code, float right, float cy, const wchar_t *val, float w)
{
    float h = 28, x = right - w, y = cy - h / 2;
    fillRR(x, y, w, h, 8, T.track);
    for (int k = 0; k < 2; k++) {
        float bx = k ? x + w - 28 : x;
        if (g_hot == id && g_hotSeg == code * 2 + k) fillRR(bx + 2, y + 2, 24, h - 4, 6, T.hover);
        text(k ? L"+" : L"\x2212", bx, y, 28, h, 14, 0, T.text, 1);
        zone(id, bx, y, 28, h, 0, code * 2 + k);
    }
    text(val, x + 28, y, w - 56, h, 12.5f, 1, T.text, 1);
}
static void stepperId(int id, int code, float right, float cy, const wchar_t *val) { stepperW(id, code, right, cy, val, 104); }
static void stepper(int code, float right, float cy, const wchar_t *val) { stepperId(H_FSTEP, code, right, cy, val); }

static void fanSourceText(const FanView *v, const FanCurve *f, wchar_t *out)
{
    int n = 0;
    for (int i = 0; i < FSRC_N; i++) if (f->mask & (1u << i)) n++;
    if (f->mix == FMIX_MAX) swprintf(out, 48, L"Highest of %d", n);
    else if (f->mix == FMIX_AVG) swprintf(out, 48, L"Average of %d", n);
    else lstrcpynW(out, srcLabel(v, f->src), 48);
}

/* the curve tabs that apply here (by position: Front/AIO, Top, GPU, Pump): no AIO, no AIO or pump curve (2.9.140) */
static unsigned curveMask(void)
{
    if (tabShown(0)) return 0xF;
    return g_cpuFansUi ? 0x7 : 0x6;
}
static void paintFans(void)
{
    const FanView *v = fanView();
    if (!((curveMask() >> (g_fcurve == 2 ? 0 : g_fcurve == 0 ? 1 : g_fcurve == 1 ? 2 : 3)) & 1)) g_fcurve = FT_GPU;
    float x = LCOL, R = x + COLW - 16;

    /* controls */
    sectionTitle(T.grid ? L"Fans" : T.cards ? L"Cooling Channels" : L"Controls", x, SEC_Y);
    float cw = COLW;
    group(x, G_Y, fansCards(v) * FROW_H);            /* one card, a row per fan */
    int k = 0;
    wchar_t tb[48];
    ARGB tc;
    if (v->sio == SIO_OK) {
        /* order: the CPU's (Titan) fans first, top left; Top Intake right of them; the GPU card follows the rest */
        int ord[FAN_MAXCH], no = 0;
        for (int i = 0; i < v->nch; i++) if (i == 1 && !lstrcmpW(v->ch[i].name, L"CPU Fan")) ord[no++] = i;
        for (int i = 0; i < v->nch; i++) if (!(i == 1 && !lstrcmpW(v->ch[i].name, L"CPU Fan"))) ord[no++] = i;
        for (int oi = 0; oi < no; oi++) {
            int i = ord[oi];
            const FanCh *c = &v->ch[i];
            if (!c->shown) continue;
            float cx = x, cy = G_Y + k * FROW_H;
            if (k) sep(x, cy);
            int pct = c->pwm >= 0 ? (c->pwm * 100 + 127) / 255 : -1;
            int role = v->role[i], ft = role == HR_CPU ? FT_CPU : FT_CHASSIS;
            int ctl = (role == HR_CPU || role == HR_CASE) && v->canCtl[ft], lead = ctl && boardCh(ft) == i;
            int titan = i == 1 && !lstrcmpW(c->name, L"CPU Fan") && !g_cpuFansUi && tabShown(0); /* CPU_FAN with the Titan's tach lead only: the AIO card */
            g_rowKey = i;
            g_rowHdr = v->canRole && !titan ? i : -1;
            if (titan) {                                  /* the Titan's radiator fans: curve in the AIO tab, override here */
                aioCard(cx, cy, cw);
                k++;
                continue;
            }
            const wchar_t *tag = ctl ? ctlTag(v, ft, &tc, tb) : role == HR_FULL ? (g_fcfg.master ? L"Full speed (pump)" : L"BIOS") : L"BIOS";
            if (!ctl) tc = T.faint;
            int sl = -1, man = 0;
            if (lead && v->ctl[ft] == FCTL_ON) {                 /* manual override slider while Panel controls it */
                man = v->manual[ft] >= 0;
                sl = v->outPct[ft] >= 0 ? v->outPct[ft] : pct;
                if (g_fmanT == ft && g_fmanDrag >= 0 && (g_dragSlider == FDRAG(ft) || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; }
                if (man && g_fmanT == ft && g_fmanDrag >= 0 && g_dragSlider == FDRAG(ft)) { swprintf(tb, 48, L"Manual %d%%", g_fmanDrag); tag = tb; tc = C_AMBER; }
            }
            fanCard(cx, cy, cw, lead ? g_fcfg.c[ft].name : c->name, tag, tc, pct, c->rpm, 0, lead ? ft : -1,
                    g_fcfg.en[ft], sl, man, 0);
            g_rowHdr = -1;
            k++;
        }
    } else if (v->ok) {
        float cx = x, cy = G_Y;
        text(L"Motherboard fans", cx + 14, cy + 9, cw - 28, 20, 12.5f, 1, T.text, 0);
        textWrap(sioHint(v->sio), cx + 14, cy + 32, cw - 28, FC_H - 40, 11, C_AMBER);
        k++;
    }
    {
        float cx = x, cy = G_Y + k * FROW_H;
        if (k) sep(x, cy);
        int ctl = v->canCtl[FT_GPU];
        const wchar_t *tag = ctl ? ctlTag(v, FT_GPU, &tc, tb) : L"Driver";
        if (!ctl) tc = T.faint;
        int sl = -1, man = 0;
        if (ctl && v->ctl[FT_GPU] == FCTL_ON) {            /* manual slider: below the curve only for 10 minutes and under 70 C (fans.c) */
            man = v->manual[FT_GPU] >= 0;
            sl = man ? v->manual[FT_GPU] : v->outPct[FT_GPU] >= 0 ? v->outPct[FT_GPU] : v->gPct;
            if (g_fmanT == FT_GPU && g_fmanDrag >= 0 && (g_dragSlider == 6 || GetTickCount() - g_fmanAt < 1500)) { sl = g_fmanDrag; man = 1; }
            if (man) {
                int m2 = sl;
                swprintf(tb, 48, L"Manual %d%%", m2);
                if (m2 < v->gMin) swprintf(tb, 48, L"Manual %d%% \x00B7 the card\x2019s minimum is %d%%", m2, v->gMin);
                else if (v->curvePct[FT_GPU] > m2 + 1) swprintf(tb, 48, L"Manual %d%% \x00B7 below the curve, for 10 min", m2);
                tag = tb; tc = C_AMBER;
            }
        }
        fanCard(cx, cy, cw, L"GPU Fans", tag, tc, v->gPct, v->gRpm, !v->gpuOk || v->gRpm <= 0, ctl ? FT_GPU : -1, g_fcfg.en[FT_GPU], sl, man, 0);
        k++;
    }
    float wy = G_Y + k * FROW_H + 8;
    if (rolesHint(v)) { text(L"Click BIOS on a fan to choose the curve it follows", x + 4, wy, COLW, 18, 11, 0, T.sub, 0); wy += 18; }
    if (v->fanControlRunning) { text(L"Fan Control is running \x2014 close it to let Flux control the fans", x + 4, wy, COLW, 18, 11, 0, C_AMBER, 0); wy += 18; }
    if (v->warn[0]) { text(v->warn, x + 4, wy, COLW, 18, 11, 0, C_AMBER, 0); wy += 18; }

    /* sensors */
    float sy = fansSensTop(v);
    sectionTitle(T.grid ? L"Drives" : T.cards ? L"Storage & Board" : L"Sensors", x, sy);
    int copied = g_copiedAt && GetTickCount() - g_copiedAt < 1600;
    fillRR(R - 110, sy - 3, 110, 26, 7, g_hot == H_FCOPY ? T.hover : T.track);
    text(copied ? L"Copied \x2713" : L"Copy diagnostics", R - 110, sy - 3, 110, 26, 11, 0, copied ? C_ACCENT() : T.sub, 1);
    zone(H_FCOPY, R - 110, sy - 3, 110, 26, 0, 0);
    int n = fansSensorRows(v);
    float y = sy + 28;
    if (n) group(x, y, n * FS_ROW + 2 * FS_PAD);
    y += FS_PAD;
    int first = 1;
#define SROW(lab, sub, show, val) do { if (show) { sensorRow(x, y, lab, sub, val, first); first = 0; y += FS_ROW; } } while (0)
    if (!T.grid && !T.cards) {
        SROW(L"CPU", L"Tctl/Tdie", v->srcShow[FSRC_CPU], v->srcHold[FSRC_CPU]);
        SROW(L"Coolant", L"Titan 280 RX", v->srcShow[FSRC_COOL], v->srcHold[FSRC_COOL]);
        SROW(L"GPU", v->gpuName, v->srcShow[FSRC_GEDGE], v->srcHold[FSRC_GEDGE]);
        SROW(L"GPU hotspot", NULL, v->srcShow[FSRC_GHOT], v->srcHold[FSRC_GHOT]);
        SROW(L"GPU memory", NULL, v->srcShow[FSRC_GMEM], v->srcHold[FSRC_GMEM]);
    }
    for (int i = 0; i < v->nsen; i++) SROW(v->sen[i].name, NULL, 1, v->sen[i].t);
    for (int i = 0; i < v->nssd; i++) SROW(v->srcName[FSRC_SSD0 + i], v->srcSub[FSRC_SSD0 + i], v->srcShow[FSRC_SSD0 + i], v->srcHold[FSRC_SSD0 + i]);
#undef SROW

    /* curves: the Titan tab's editor */
    x = RCOL; R = x + COLW - 16;
    int sel = aioSel();                                  /* 1: the AIO's fan curve, 2: the pump curve */
    FanCurve *f = &g_fcfg.c[g_fcurve < FAN_NT ? g_fcurve : FT_CPU];
    sectionTitle(T.grid ? L"Curve" : T.cards ? L"Active Curve" : L"Curves", x, SEC_Y);
    group(x, G_Y, FR_BOT - G_Y);
    y = G_Y;
    /* 1: whose curve is shown: the two board / GPU fans, the radiator (or the hub's own) fans, the pump */
    rowLabel(x, y, ROW, L"Curve", NULL, 60);
    {
        /* shown as Front, Top, GPU, Pump (2.9.117); g_fcurve keeps its values (0 top, 1 GPU, 2 front/AIO, 3 pump) */
        const wchar_t *c4[4] = { g_cpuFansUi ? g_fcfg.c[FT_CPU].name : L"AIO Fans", g_fcfg.c[FT_CHASSIS].name, L"GPU Fans", L"Pump" };
        int shown = 0;
        for (int i = 0; i < 4; i++) if (kCurveOrder[i] == g_fcurve) shown = i;
        seg(H_FCURVE, R, y + ROW / 2.0f, 80, c4, 4, shown, curveMask());
    }

    /* 2: the temperature it follows; for the GPU fan also Normal / Quiet */
    y += ROW; sep(x, y);
    rowLabel(x, y, ROW, L"Follow", NULL, 70);
    wchar_t sname[48];
    int synced = sel != 0;                               /* the AIO's curves follow the profile's sensor */
    if (synced) lstrcpyW(sname, curProf()->sensor ? L"CPU" : L"Liquid");
    else fanSourceText(v, f, sname);
    float pw = textW(sname, 12.5f, 1) + 40, px = x + 16 + 76;
    float pmax = g_fcurve == FT_GPU ? R - 2 * 72 - 12 - px : R - px;
    if (pw > pmax) pw = pmax;
    fillRR(px, y + ROW / 2.0f - 15, pw, 30, 8, g_hot == H_FSENSOR ? T.hover : T.track);
    text(sname, px + 12, y + ROW / 2.0f - 15, pw - 34, 30, 12.5f, 1, T.text, 0);
    chevron(px + pw - 15, y + ROW / 2.0f, T.sub);
    if (!synced) zone(H_FSENSOR, px, y + ROW / 2.0f - 15, pw, 30, 0, 0);
    else if (!(sel == 1 && g_cpuFansUi)) zone(H_SENSORDD, px, y + ROW / 2.0f - 15, pw, 30, 0, 0);   /* the profile's sensor */
    if (g_fcurve == FT_GPU) {
        static const wchar_t *gq[2] = { L"Normal", L"Quiet" };
        seg(H_FGQUIET, R, y + ROW / 2.0f, 72, gq, 2, g_gpuQuiet, 3);
    }

    y += ROW; sep(x, y);
    if (sel) {                                           /* the AIO's curves belong to the profile */
        rowLabel(x, y, ROW, L"Profile", sel == 2 ? L"pump mode is on the AIO page" : NULL, 200);
        dropBox(H_PROFILE, R, y + ROW / 2.0f, curProf()->name);
    } else {                                             /* the rarely changed settings, behind one box */
        wchar_t adv[96];
        swprintf(adv, 96, L"%d\x00B0" L"C \x00B7 %d s \x00B7 max %d%% \x00B7 delay %d s", f->hyst, f->resp, f->maxSpd, g_fcfg.delay);
        rowLabel(x, y, ROW, L"Advanced", NULL, 90);
        dropBox(H_FADV, R, y + ROW / 2.0f, adv);
    }

    y += ROW; sep(x, y);
    const Curve *c = curCurve();
    if (pumpFixedShown()) {                              /* a fixed pump mode: the curve is kept but not used */
        wchar_t msg[96];
        static const wchar_t *mn[4] = { L"", L"Quiet", L"Balanced", L"Extreme" };
        int pm = curProf()->pumpMode;
        swprintf(msg, 96, L"The pump runs %ls \x2014 a steady %d%%", mn[pm >= 1 && pm <= 3 ? pm : 2], LK_PUMP_FIXED[pm >= 1 && pm <= 3 ? pm : 2]);
        text(msg, x + 16, GR_TOP + GR_H / 2.0f - 22, COLW - 32, 24, 14, 1, T.text, 1);
        text(L"Set the pump to Curve on the AIO page to use this curve", x + 16, GR_TOP + GR_H / 2.0f + 6, COLW - 32, 20, 12, 0, T.sub, 1);
    } else {
        if (g_view == 0) paintGraph(c);
        else paintTable(c);
    }
    if (g_view == 0 && !pumpFixedShown()) {              /* what this graph is */
        static const wchar_t *fn[4] = { L"Top fan", L"GPU fan", L"Radiator fan", L"Pump" };
        wchar_t cap[96];
        swprintf(cap, 96, L"%ls speed by %ls", g_fcurve == FT_CPU && !g_cpuFansUi ? L"AIO fan" : fn[g_fcurve], sname);
        text(cap, PX0, GR_TOP + 6, PX1 - PX0, 18, 11.5f, 1, T.sub, 1);   /* midway between the row line above and the 100% line */
    }

    y = GR_TOP + GR_H;
    sep(x, y);
    wchar_t nowS[120], tv[16];
    ARGB nc = T.sub;
    int t = g_fcurve < FAN_NT ? g_fcurve : FT_CPU;
    if (sel) {                                           /* the AIO's curves: what the hub runs now */
        float lt; int lp, ll, lm;
        fanLive(&lt, &lp, &ll, &lm);
        if (ll) { fmtTemp(lt, tv); swprintf(nowS, 120, L"Now %ls \x2192 %d%%", tv, lp); }
        else lstrcpyW(nowS, L"The curve applies once the hub is connected");
    } else switch (v->ctl[t]) {
    case FCTL_ON: fmtTemp(v->inT[t], tv); swprintf(nowS, 120, L"Now %ls \x2192 %d%%", tv, v->outPct[t]); break;
    case FCTL_SAFE: nc = C_AMBER; lstrcpyW(nowS, L"Sensor lost \x2014 running at 100%"); break;
    case FCTL_WAIT: if (v->waitS > 0) swprintf(nowS, 120, L"Flux takes over in %d s", v->waitS); else lstrcpyW(nowS, L"Waiting for the sensor"); break;
    case FCTL_BLOCKED: nc = C_AMBER; lstrcpyW(nowS, L"Close Fan Control to let Flux control the fans"); break;
    case FCTL_ERR: nc = C_RED; lstrcpyW(nowS, L"Couldn't write the fan setting"); break;
    case FCTL_NA: lstrcpyW(nowS, t == FT_GPU ? L"The Radeon's fan tuning isn't available" : L"This fan can't be controlled here"); break;
    default:
        if (!g_fcfg.master) lstrcpyW(nowS, L"Turn on Flux control to use the curves");
        else lstrcpyW(nowS, t == FT_GPU ? L"Off for the GPU \x2014 the driver keeps control" : L"Off for this fan \x2014 BIOS keeps control");
    }
    float bw = pumpFixedShown() ? 0 : cvButtons(x, y);
    if (!pumpFixedShown()) {                             /* Graph / Table, next to Edit curve */
        static const wchar_t *vw[2] = { L"Graph", L"Table" };
        seg(H_VIEW, x + COLW - 16 - bw + 4, y + 22, 56, vw, 2, g_view, 3);
        bw += 2 * 56 + 8;
    }
    text(nowS, x + 16, y, COLW - 32 - bw, 44, 12.5f, 0, nc, 0);
    paintSim(x, FR_BOT + 22);
}

static void fanStep(int code, int plus)
{
    FanCurve *f = &g_fcfg.c[g_fcurve];
    int d = plus ? 1 : -1;
    switch (code) {
    case 0: f->hyst += d; if (f->hyst < 0) f->hyst = 0; if (f->hyst > 10) f->hyst = 10; break;
    case 1: f->resp += d; if (f->resp < 0) f->resp = 0; if (f->resp > 30) f->resp = 30; break;
    case 2: f->maxSpd += 5 * d; if (f->maxSpd < 30) f->maxSpd = 30; if (f->maxSpd > 100) f->maxSpd = 100; break;
    case 3: g_fcfg.delay += 5 * d; if (g_fcfg.delay < 0) g_fcfg.delay = 0; if (g_fcfg.delay > 300) g_fcfg.delay = 300; break;
    }
    changed();
}

static void fanSensorMenu(HWND hwnd)
{
    const FanView *v = fanView();
    FanCurve *f = &g_fcfg.c[g_fcurve];
    POINT pt = { (LONG)((RCOL + 16 + 76) * S), (LONG)((G_Y + ROW + ROW / 2.0f + 16) * S) };   /* under the Follow box (row 2) */
    ClientToScreen(hwnd, &pt);
    HMENU m = CreatePopupMenu(), mx = CreatePopupMenu(), av = CreatePopupMenu();
    for (int i = 0; i < FSRC_N; i++) {
        if (!srcExists(v, i)) continue;
        wchar_t lab[96];
        if (v->srcSub[i][0] && i >= FSRC_SSD0) swprintf(lab, 96, L"%ls  %ls", srcLabel(v, i), v->srcSub[i]);
        else lstrcpynW(lab, srcLabel(v, i), 96);
        AppendMenuW(m, MF_STRING | (f->mix == FMIX_ONE && f->src == i ? MF_CHECKED : 0), 100 + i, lab);
        AppendMenuW(mx, MF_STRING | (f->mix == FMIX_MAX && (f->mask & (1u << i)) ? MF_CHECKED : 0), 200 + i, lab);
        AppendMenuW(av, MF_STRING | (f->mix == FMIX_AVG && (f->mask & (1u << i)) ? MF_CHECKED : 0), 300 + i, lab);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_POPUP | (f->mix == FMIX_MAX ? MF_CHECKED : 0), (UINT_PTR)mx, L"Highest of");
    AppendMenuW(m, MF_POPUP | (f->mix == FMIX_AVG ? MF_CHECKED : 0), (UINT_PTR)av, L"Average of");
    int cmd = TrackMenuOD(m, TPM_RETURNCMD | TPM_LEFTALIGN, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);                                     /* destroys the submenus too */
    if (cmd >= 100 && cmd < 100 + FSRC_N) { f->mix = FMIX_ONE; f->src = cmd - 100; f->mask = 1u << f->src; changed(); }
    else if (cmd >= 200 && cmd < 400) {
        int mode = cmd < 300 ? FMIX_MAX : FMIX_AVG, i = cmd % 100;
        if (f->mix != mode) { f->mask = f->mix == FMIX_ONE ? 1u << f->src : f->mask; f->mix = mode; }
        f->mask ^= 1u << i;
        if (!f->mask) { f->mix = FMIX_ONE; f->src = i; f->mask = 1u << i; }
        changed();
    }
}


/* ------------------------------------------------------------------ 9070XT tab (gputune.c) */
static GtProfile g_gtEdit;                       /* the profile as edited here */
static int g_gtEditOk;
static float g_gsx0[GK_N], g_gsx1[GK_N];         /* the sliders, as last drawn */
#define GT_DRAG0 20                              /* g_dragSlider = GT_DRAG0 + key while a 9070XT slider is held */
#define GT_CH    64                              /* one control's height */
static int g_gtLock = -1;                        /* the GPU tab's lock: 1 = its controls ignore clicks. Not saved: locked at every
                                                    start. It locks the editor only; Apply at startup and the
                                                    background enforcement still write the saved profile. */
static int gtLocked(void) { if (g_gtLock < 0) g_gtLock = 1; return g_gtLock; }   /* locked every time Panel starts */

/* a padlock in outline (a 24-unit icon grid scaled to `size`): body, shackle, keyhole; open = the shackle's right leg lifted out */
static void padlock(float cx, float cy, int closed, ARGB c)
{
    const float size = 26, k = size / 24, ox = cx - size / 2, oy = cy - size / 2, pw = 2.0f * k;
#define PX(v) ((ox + (v) * k) * S)
#define PY(v) ((oy + (v) * k) * S)
    strokeRR(ox + 5 * k, oy + 11 * k, 14 * k, 10 * k, 2 * k, pw, c);
    GpPen *pen = NULL;
    GdipCreatePen1(c, pw * S, UnitPixel, &pen);
    GdipSetPenStartCap(pen, LineCapRound);
    GdipSetPenEndCap(pen, LineCapRound);
    float top = closed ? 7 : 5;                                       /* open: the shackle sits 2 units higher */
    GdipDrawLine(G, pen, PX(8), PY(11), PX(8), PY(top));
    GdipDrawArc(G, pen, PX(8), PY(top - 4), 8 * k * S, 8 * k * S, 180, 180);
    if (closed) GdipDrawLine(G, pen, PX(16), PY(top), PX(16), PY(11));
    else GdipDrawLine(G, pen, PX(16), PY(top), PX(16), PY(top + 1.5f));
    GdipDeletePen(pen);
    circle(ox + 12 * k, oy + 16 * k, 1.3f * k, c);
#undef PX
#undef PY
}

static int gtDragKey(void) { return g_dragSlider >= GT_DRAG0 && g_dragSlider < GT_DRAG0 + GK_N ? g_dragSlider - GT_DRAG0 : -1; }

static const wchar_t *const kGtName[GK_N] = { L"Core voltage offset", L"Power limit", L"Max core clock", L"Min core clock",
                                              L"VRAM clock", L"TDC limit" };
static const wchar_t *const kGtUnit[GK_N] = { L"mV", L"%", L"MHz", L"MHz", L"MHz", L"%" };
static const int kGtStep[GK_N] = { 5, 1, 10, 10, 10, 1 };       /* stepper; the slider snaps to the same step */

static float gpuBottomReserved(void)
{
    float gpu = SEC_Y + 28 + GK_N * (GT_CH + 8) + 52 + 20;   /* controls, the lock row, the ADLX note */
    float osd = G_Y + 3 * ROW + 12 + 68 + 6 * 44.0f + 14;     /* Game Overlay: status, RTSS banner, six rows */
    return gpu > osd ? gpu : osd;
}

/* signed for offsets and percentages, plain for absolute clocks */
static void gtFmt(int k, int v, int sign, wchar_t *out, int n)
{
    const wchar_t *unit = kGtUnit[k];
    if (!sign) swprintf(out, n, L"%d %ls", v, unit);
    else if (v < 0) swprintf(out, n, L"\x2212%d %ls", -v, unit);
    else if (v > 0) swprintf(out, n, L"+%d %ls", v, unit);
    else swprintf(out, n, L"0 %ls", unit);
}
static int gtSigned(int k) { const GpuTune *t = &gtView()->cur; return k == GK_VOLT || k == GK_POWER || k == GK_TDC || t->min[k] < 0; }

static const wchar_t *gtStatus(const GtView *v, ARGB *c)
{
    *c = T.faint;
    if (!v->ok) return L"Reading\x2026";
    if (v->resetWaitS > 0 && v->armed) {                 /* 1.1.22 */
        static wchar_t b[64];
        *c = C_AMBER;
        swprintf(b, 64, L"Driver reset \x00B7 re-applying in %d s", v->resetWaitS);
        return b;
    }
    switch (v->state) {
    case GT_NA: return L"No Radeon with manual tuning";
    case GT_WAIT: { static wchar_t b[48]; swprintf(b, 48, L"Applying in %d s", v->waitS); return b; }
    case GT_APPLIED: *c = C_ACCENT(); return v->matches ? L"Applied by Flux" : L"Applying\x2026";
    case GT_REAPPLIED: *c = C_ACCENT(); return L"Re-applied (changed externally)";
    case GT_BLOCKED: *c = C_AMBER; return L"Close MSI Afterburner to let Flux apply";
    case GT_CRASH: *c = C_AMBER; return L"Crashed again and again \x00B7 Apply again?";
    case GT_PAUSED: *c = C_AMBER; return L"Changed externally 3 times in a minute \x00B7 paused";
    case GT_ERROR: *c = C_RED; return L"Apply failed \x00B7 see Copy diagnostics";
    case GT_REJECTED: {
        static wchar_t b[96];
        static const wchar_t *const kn[GK_N] = { L"Core voltage", L"Power limit", L"Max core clock", L"Min core clock", L"VRAM clock", L"TDC" };
        *c = C_AMBER;
        if (v->rejKey == GK_FMAX && v->rejHave > v->rejWant) swprintf(b, 96, L"Max core clock: %+d is the lowest Flux can set (Adrenalin goes lower)", v->rejHave);
        else if (v->rejKey >= 0 && v->rejKey < GK_N) swprintf(b, 96, L"The card didn't take %ls %+d (kept %+d)", kn[v->rejKey], v->rejWant, v->rejHave);
        else lstrcpyW(b, L"The card didn't take the profile");
        return b;
    }
    default: return L"Not applied";
    }
}

static void gtRange(int k, int *lo, int *hi, int *def)
{
    const GpuTune *t = &gtView()->cur;
    *lo = t->min[k]; *hi = t->max[k];
    *def = t->hasDef[k] ? t->def[k] : t->val[k];
    if (k == GK_FMAX) {                                  /* 2.9.114: below what stays when Panel writes it (-400 on a 9070 XT): not offered */
        static int floorV = 0x7FFFFFFF;
        static ULONGLONG at;
        if (!at || GetTickCount64() - at > 5000) { floorV = gpuFmaxFloor(); at = GetTickCount64(); }
        if (floorV != 0x7FFFFFFF && floorV > *lo && floorV < *hi) *lo = floorV;
    }
}

static void gtEditSync(void)
{
    const GtProfile *p = &gtView()->prof;
    if (!g_gtEditOk && p->version) { g_gtEdit = *p; g_gtEditOk = 1; }
}

/* a key the profile sets shows the profile's value; any other key shows what the card has (and is not written) */
static int gtSet(int k) { return (g_gtEdit.cur.mask >> k) & 1; }
static int gtShown(int k) { return gtSet(k) ? g_gtEdit.cur.val[k] : gtView()->cur.val[k]; }

static void gtSetVal(int k, int v, int save)
{
    int lo, hi, def;
    gtRange(k, &lo, &hi, &def);
    if (hi > lo) { if (v < lo) v = lo; if (v > hi) v = hi; }
    g_gtEdit.cur.val[k] = v;
    g_gtEdit.cur.mask |= 1u << k;
    if (save) gtSetProfile(&g_gtEdit);
    redraw();
}

static void gtSlider(int k, float x)
{
    int lo, hi, def;
    gtRange(k, &lo, &hi, &def);
    if (hi <= lo) return;
    float f = g_gsx1[k] > g_gsx0[k] ? (x - g_gsx0[k]) / (g_gsx1[k] - g_gsx0[k]) : 0;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    int v = lo + (int)floorf(f * (hi - lo) + 0.5f);
    int st = kGtStep[k];
    if (v != lo && v != hi && st > 1) v = def + (int)floorf((v - def) / (float)st + 0.5f) * st;   /* steps around stock */
    gtSetVal(k, v, 0);
}

static float gtControl(int k, float x, float y)
{
    const GtView *v = gtView();
    float R = x + COLW - 16;
    int lo, hi, def, val = gtShown(k), sg = gtSigned(k);
    gtRange(k, &lo, &hi, &def);
    wchar_t pv[24], cv[24], sv[24], sub[128];
    gtFmt(k, val, sg, pv, 24);
    gtFmt(k, def, sg, sv, 24);
    gtFmt(k, v->cur.val[k], sg, cv, 24);
    group(x, y, GT_CH);
    text(kGtName[k], x + 16, y + 6, gtSet(k) ? 165 : 220, 20, 13.5f, 0, T.text, 0);
    int differs = gtSet(k) && v->cur.val[k] != val;
    if (gtSet(k)) swprintf(sub, 128, L"Now %ls \x00B7 stock %ls", cv, sv);
    else swprintf(sub, 128, L"Now %ls \x00B7 left to the driver", cv);
    float tw = R - 128 - 8 - x - 16 - (gtSet(k) ? 58 : 0);
    text(sub, x + 16, y + 25, tw, 16, 11, differs ? 1 : 0, differs ? C_AMBER : T.sub, 0);
    if (gtSet(k)) {                                   /* back to "not set by Panel" */
        float bx = R - 128 - 8 - 50;
        fillRR(bx, y + 10, 50, 24, 7, g_hot == H_GTAUTO && g_hotSeg == k ? T.hover : T.track);
        text(L"Auto", bx, y + 10, 50, 24, 11, 0, T.sub, 1);
        zone(H_GTAUTO, bx, y + 10, 50, 24, 0, k);
    }
    stepperW(H_GTSTEP, k, R, y + 22, pv, 128);
    float sx0 = x + 16 + 9, sx1 = R - 9, cy = y + 50;
    float f = hi > lo ? (float)(val - lo) / (hi - lo) : 0;
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    float kx = sx0 + (sx1 - sx0) * f;
    float dx = hi > lo ? sx0 + (sx1 - sx0) * (float)(def - lo) / (hi - lo) : sx0;
    fillRR(sx0, cy - 2.5f, sx1 - sx0, 5, 2.5f, T.track);
    if (dx >= sx0 && dx <= sx1) {
        fillRR(kx < dx ? kx : dx, cy - 2.5f, fabsf(kx - dx), 5, 2.5f, C_ACCENT());
        if (dx > sx0 + 1 && dx < sx1 - 1) line(dx, cy - 6, dx, cy + 6, 1, T.faint);   /* the stock mark, unless it is an end of the range */
    }
    circle(kx, cy + 0.6f, 8.5f, 0x26000000);
    circle(kx, cy, 8, KNOB_C());
    if (!T.dark) ring(kx, cy, 8, 1, T.line);
    zone(H_GTSLIDER, sx0 - 12, cy - 11, sx1 - sx0 + 24, 22, 0, k);
    g_gsx0[k] = sx0; g_gsx1[k] = sx1;
    return y + GT_CH;
}

/* "-60 mV · -10 % · 3100 MHz" for a slot or the applied values */
static void gtSummary(const GtValues *g, wchar_t *out, int n)
{
    out[0] = 0;
    for (int k = 0; k < GK_N; k++) {
        if (!(g->mask & (1u << k)) || !gtView()->cur.has[k]) continue;
        const GpuTune *t = &gtView()->cur;
        if (k != GK_VOLT && k != GK_POWER && t->hasDef[k] && g->val[k] == t->def[k]) continue;   /* stock: left out */
        wchar_t e[32];
        gtFmt(k, g->val[k], gtSigned(k), e, 32);
        if (out[0]) wcsncat(out, L" \x00B7 ", (size_t)(n - lstrlenW(out) - 1));
        wcsncat(out, e, (size_t)(n - lstrlenW(out) - 1));
    }
    if (!out[0]) lstrcpynW(out, L"Stock", n);
}

/* ---- GPU hotspot gap watch (2.9.127). The gap hotspot - GPU grows when the paste / pads under the cooler age (reported
 * on Gigabyte RX 9070 XT cards). Each day, once the card has run 200 W+ for 4 minutes, every second of it adds to that
 * day's average gap, scaled to 250 W (the gap grows with power, so days of different games compare). The first days
 * are the reference; a day 5 degrees above it, or 30+, is logged as a warning and Logs pulses amber until opened.
 * Nothing extra is read: the same readings the fans and overlay already have. */
typedef struct {
    DWORD day; short volt, fmax, pwr, has;              /* has: the tuning was known */
    float sumD, sumP; DWORD n;                          /* the hotspot gap, the power */
    float sumGm, sumLm, sumGr, sumFr; DWORD nC;         /* 2.9.129, cooling: GPU - board, liquid - board, GPU fan rpm, front fans rpm */
} HdDay;
#define HD_N 120
#define HD_MIN 180                                       /* seconds under load before a day counts */
static HdDay g_hd[HD_N];
static int g_hdN = -1;
static float g_hdLive = NAN;
static DWORD hdToday(void)
{
    SYSTEMTIME st; FILETIME ft; ULARGE_INTEGER u;
    GetLocalTime(&st);
    st.wHour = st.wMinute = st.wSecond = st.wMilliseconds = 0;
    SystemTimeToFileTime(&st, &ft);
    u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (DWORD)(u.QuadPart / 864000000000ULL);
}
static void hdLoad(void)
{
    HKEY k;
    g_hdN = 0;
    DWORD type = 0, sz = sizeof g_hd;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"HotDelta3", NULL, &type, (BYTE *)g_hd, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz % sizeof(HdDay) == 0)
            g_hdN = (int)(sz / sizeof(HdDay));
        RegCloseKey(k);
    }
    g_hotAlert = regGet(L"HotAlertOn", 0) != 0;
}
static void hdSave(void)
{
    HKEY k;
    if (g_hdN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"HotDelta3", 0, REG_BINARY, (const BYTE *)g_hd, g_hdN * (DWORD)sizeof(HdDay));
        RegCloseKey(k);
    }
}
static float hdNorm(const HdDay *d) { return d->n && d->sumP > 0 ? (d->sumD / d->n) * 250.0f / (d->sumP / d->n) : NAN; }
/* the GPU tuning now (2.9.128: each entry keeps the tuning it ran with: a day's entry is per day and per tuning) */
static void hdTuning(short *volt, short *fmax, short *pwr, short *has)
{
    const GtView *gv = gtView();
    *volt = *fmax = *pwr = 0; *has = 0;
    if (gv->ok && gv->cur.ok) {
        *has = 1;
        if (gv->cur.has[GK_VOLT]) *volt = (short)gv->cur.val[GK_VOLT];
        if (gv->cur.has[GK_FMAX]) *fmax = (short)gv->cur.val[GK_FMAX];
        if (gv->cur.has[GK_POWER]) *pwr = (short)gv->cur.val[GK_POWER];
    }
}
static int hdSame(const HdDay *a, const HdDay *b) { return a->has && b->has && a->volt == b->volt && a->fmax == b->fmax && a->pwr == b->pwr; }
static void hdTuneText(const HdDay *d, wchar_t *o, int n)
{
    if (d->has) swprintf(o, n, L"%+d mV \x00B7 %+d MHz \x00B7 %+d%%", d->volt, d->fmax, d->pwr); else lstrcpynW(o, L"tuning unknown", n);
}
/* the reference for an entry: the first three days that counted with the same tuning (not today). Different tunings
 * are never compared: a month at stock and a month at -400 MHz each get their own reference. */
static float hdBaseFor(const HdDay *ref, int *same)
{
    DWORD today = hdToday();
    float s = 0; int n = 0;
    for (int i = 0; i < g_hdN && n < 3; i++)
        if (g_hd[i].n >= HD_MIN && g_hd[i].day != today && ref && hdSame(&g_hd[i], ref)) { s += hdNorm(&g_hd[i]); n++; }
    if (same) *same = n > 0;
    return n ? s / n : NAN;
}
static void hdCheck(const HdDay *t)
{
    int same = 0;
    float now = hdNorm(t), base = hdBaseFor(t, &same);
    if (isnan(now)) return;
    wchar_t tt[64];
    hdTuneText(t, tt, 64);
    int high = now >= 30.0f, up = same && !isnan(base) && now >= base + 5.0f;
    if ((high || up) && regGet(L"HotAlertDay", 0) != t->day) {
        regSet(L"HotAlertDay", t->day);
        g_hotAlert = 1;
        regSet(L"HotAlertOn", 1);
        g_logDetail = up ? L"Why: the gap between the hottest spot and the GPU temperature depends on the power (scaled away to 250 W) and on how well the chip touches the cooler. "
                           L"With the same tuning, a 5+ degree rise points at the paste / putty under the cooler ageing (reported on Gigabyte RX 9070 XT cards). "
                           L"Not proof: watch a few more days; if it keeps rising, a repaste or the warranty."
                         : L"Why: above 30 degrees the gap is large for this card at 250 W. Watch whether it keeps rising; the GPU page shows the days.";
        if (up) logAdd(LG_WARN, L"GPU hotspot: %.1f\x00B0 above the GPU today (at 250 W, %ls), %.1f\x00B0 more than the first days with the same tuning (%.1f\x00B0). The paste under the cooler may be ageing",
                       now, tt, now - base, base);
        else logAdd(LG_WARN, L"GPU hotspot: %.1f\x00B0 above the GPU today (at 250 W, %ls): high", now, tt);
        if (g_hwnd) redraw();
    }
}
/* ---- cooling watch (2.9.129): dust in the filters, the radiator or the GPU cooler shows as the GPU and the liquid
 * sitting further above the case air at the same power and the same fan speeds. Compared, per tuning, with the first
 * days; once a week at most it says so. */
static float hdCool(const HdDay *d, int which) { return d->nC ? (which ? d->sumLm : d->sumGm) / d->nC : NAN; }
static int hdCoolRef(const HdDay *ref, float *g, float *l, float *gr, float *fr)
{
    float sg = 0, sl = 0, sgr = 0, sfr = 0; int n = 0;
    DWORD today = hdToday();
    for (int i = 0; i < g_hdN && n < 3; i++)
        if (g_hd[i].nC >= HD_MIN && g_hd[i].day != today && hdSame(&g_hd[i], ref)) {
            sg += hdCool(&g_hd[i], 0); sl += hdCool(&g_hd[i], 1); sgr += g_hd[i].sumGr / g_hd[i].nC; sfr += g_hd[i].sumFr / g_hd[i].nC; n++;
        }
    if (!n) return 0;
    *g = sg / n; *l = sl / n; *gr = sgr / n; *fr = sfr / n;
    return 1;
}
static void coolCheck(const HdDay *t)
{
    float g, l, gr, fr;
    if (t->nC < HD_MIN || !hdCoolRef(t, &g, &l, &gr, &fr)) return;
    float tg = hdCool(t, 0), tl = hdCool(t, 1), tgr = t->sumGr / t->nC, tfr = t->sumFr / t->nC;
    DWORD wk = t->day / 7;
    if (regGet(L"DustWeek", 0) == wk) return;
    /* same fans (within 10%): warmer means the air does not get through as well */
    int gpuDust = tg >= g + 4.0f && fabsf(tgr - gr) <= gr * 0.10f;
    int radDust = tl >= l + 3.0f && fabsf(tfr - fr) <= fr * 0.10f;
    if (!gpuDust && !radDust) return;
    regSet(L"DustWeek", wk);
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
    g_logDetail = L"Why: the board sensor stands in for the case air; at the same power and the same fan speeds as the first days, a warmer GPU / liquid means "
                  L"the air gets through less well. Most often dust on the filters, the radiator or the GPU cooler. Not proof: the board sensor also warms with the board itself.";
    if (gpuDust) logAdd(LG_WARN, L"Cooling: the GPU runs %.1f\x00B0 warmer over the case air than in the first days (same power, same fan speed). Dust on the GPU cooler or the case filters?", tg - g);
    if (radDust) { g_logDetail = L"Why: at the same front fan speed, the liquid sits higher above the case air than in the first days: the radiator passes heat less well. Check the front filter and the radiator fins."; }
    if (radDust) logAdd(LG_WARN, L"Cooling: the liquid runs %.1f\x00B0 warmer over the case air than in the first days (same fan speed). Dust on the radiator or the front filter?", tl - l);
}

/* ---- stability per GPU tuning (2.9.129): hours played with it, and its crashes (a driver reset to stock, seen by
 * Panel). Two crashes with one tuning: the log suggests 10 mV less undervolt. */
typedef struct { short volt, fmax, pwr, has; DWORD playS, firstDay, lastCrashDay; WORD crashes, pad; } TlRec;
#define TL_N 16
static TlRec g_tl[TL_N];
static int g_tlN = -1;
static void tlLoad(void)
{
    HKEY k;
    DWORD type = 0, sz = sizeof g_tl;
    g_tlN = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"TuneLog", NULL, &type, (BYTE *)g_tl, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz % sizeof(TlRec) == 0)
            g_tlN = (int)(sz / sizeof(TlRec));
        RegCloseKey(k);
    }
}
static void tlSave(void)
{
    HKEY k;
    if (g_tlN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"TuneLog", 0, REG_BINARY, (const BYTE *)g_tl, g_tlN * (DWORD)sizeof(TlRec));
        RegCloseKey(k);
    }
}
/* the tuning in force: what Panel applied last (after a driver reset the card itself reads stock), else what it reads */
static void tlTuning(short *volt, short *fmax, short *pwr, short *has)
{
    const GtView *gv = gtView();
    if (gv->ok && gv->applied.mask) {
        *has = 1;
        *volt = gv->applied.mask & (1u << GK_VOLT) ? (short)gv->applied.val[GK_VOLT] : 0;
        *fmax = gv->applied.mask & (1u << GK_FMAX) ? (short)gv->applied.val[GK_FMAX] : 0;
        *pwr = gv->applied.mask & (1u << GK_POWER) ? (short)gv->applied.val[GK_POWER] : 0;
    } else hdTuning(volt, fmax, pwr, has);
}
static TlRec *tlCur(void)
{
    if (g_tlN < 0) tlLoad();
    TlRec c;
    memset(&c, 0, sizeof c);
    tlTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
    if (!c.has) return NULL;
    for (int i = 0; i < g_tlN; i++) if (g_tl[i].volt == c.volt && g_tl[i].fmax == c.fmax && g_tl[i].pwr == c.pwr) return &g_tl[i];
    if (g_tlN == TL_N) { memmove(g_tl, g_tl + 1, (TL_N - 1) * sizeof(TlRec)); g_tlN--; }
    c.firstDay = hdToday();
    g_tl[g_tlN] = c;
    return &g_tl[g_tlN++];
}
static void weekCrash(void);
static void tlCrash(void)
{
    static ULONGLONG lastAt;                             /* one event seen twice (driver reset + Windows' timeout record): once */
    ULONGLONG nowT = GetTickCount64();
    if (lastAt && nowT - lastAt < 180000) return;
    lastAt = nowT;
    TlRec *r = tlCur();
    weekCrash();
    if (!r) return;
    r->crashes++;
    r->lastCrashDay = hdToday();
    tlSave();
    g_logDetail = L"Why: the driver reset the GPU (or Windows reported a display driver timeout). With an undervolt, the usual cause is too little voltage at some clock. "
                  L"One crash can be the game; two with the same tuning point at the tuning.";
    logAdd(LG_WARN, L"GPU tuning %+d mV \x00B7 %+d MHz \x00B7 %+d%%: a driver crash, #%u with it, after %.1f h of play with it",
           r->volt, r->fmax, r->pwr, r->crashes, r->playS / 3600.0f);
    if (r->crashes >= 2 && r->volt < 0)
        logAdd(LG_WARN, L"GPU tuning: it crashed %u times with %+d mV. Try %+d mV (10 less undervolt), the rest the same", r->crashes, r->volt, r->volt + 10 > 0 ? 0 : r->volt + 10);
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
}

/* ---- the week in one line (2.9.129): at the first second of a new week, last week's play time, temperatures,
 * hotspot gap and crashes go to the log */
typedef struct { DWORD start, playS, n, nD; float sumG, sumH, sumL, sumC, sumD, maxG, maxH, maxL, maxC, maxS; WORD crashes, pad; } WkSum;
static WkSum g_wk;
static int g_wkLoaded;
static DWORD weekOf(DWORD day) { return day - (day + 0) % 7; }   /* day 0 (1 Jan 1601) was a Monday: weeks from Monday */
static void wkSave(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"WeekSum", 0, REG_BINARY, (const BYTE *)&g_wk, sizeof g_wk);
        RegCloseKey(k);
    }
}
static void wkLoad(void)
{
    HKEY k;
    DWORD type = 0, sz = sizeof g_wk;
    g_wkLoaded = 1;
    memset(&g_wk, 0, sizeof g_wk);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"WeekSum", NULL, &type, (BYTE *)&g_wk, &sz) != ERROR_SUCCESS || type != REG_BINARY || sz != sizeof g_wk) memset(&g_wk, 0, sizeof g_wk);
        RegCloseKey(k);
    }
}
static void wkDate(DWORD day, wchar_t *o)
{
    ULARGE_INTEGER u; FILETIME ft; SYSTEMTIME st;
    u.QuadPart = (ULONGLONG)day * 864000000000ULL;
    ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    swprintf(o, 8, L"%02d/%02d", st.wDay, st.wMonth);
}
static void wkRoll(DWORD today)
{
    if (!g_wkLoaded) wkLoad();
    DWORD ws = weekOf(today);
    if (g_wk.start == ws) return;
    if (g_wk.start && g_wk.n) {
        wchar_t a[8], b[8], l[640];
        wkDate(g_wk.start, a);
        wkDate(g_wk.start + 6, b);
        float n = (float)g_wk.n;
        swprintf(l, 640, L"Week %ls\x2013%ls: %.1f h played \x00B7 GPU avg %.0f\x00B0 max %.0f\x00B0 \x00B7 hotspot avg %.0f\x00B0 max %.0f\x00B0",
                 a, b, g_wk.playS / 3600.0f, g_wk.sumG / n, g_wk.maxG, g_wk.sumH / n, g_wk.maxH);
        wchar_t m[240], gp[40] = L"";
        if (g_wk.nD) swprintf(gp, 40, L" \x00B7 hotspot gap %.1f\x00B0 (at 250 W)", g_wk.sumD / g_wk.nD);
        swprintf(m, 240, L"%ls \x00B7 liquid avg %.1f\x00B0 max %.1f\x00B0 \x00B7 CPU avg %.0f\x00B0 max %.0f\x00B0 \x00B7 SSD max %.0f\x00B0 \x00B7 %u crash%ls",
                 gp, g_wk.sumL / n, g_wk.maxL, g_wk.sumC / n, g_wk.maxC, g_wk.maxS, g_wk.crashes, g_wk.crashes == 1 ? L"" : L"es");
        lstrcatW(l, m);
        logAdd(LG_INFO, L"%ls", l);
    }
    memset(&g_wk, 0, sizeof g_wk);
    g_wk.start = ws;
    g_wk.maxG = g_wk.maxH = g_wk.maxL = g_wk.maxC = g_wk.maxS = -1000;
    wkSave();
}
static void weekCrash(void) { wkRoll(hdToday()); g_wk.crashes++; wkSave(); }

/* every second (from hdTick): play time per tuning, and the week's numbers while playing (GPU at 120 W+) */
static void playTick(float p, float gEdge, float gHot)
{
    static int sinceSave;
    DWORD today = hdToday();
    wkRoll(today);
    if (isnan(p) || p < 120.0f) return;
    TlRec *r = tlCur();
    if (r) r->playS++;
    const FanView *fv = fanView();
    float lq = g_st.state == LK_OK ? (isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw) : NAN;
    float cpu = !isnan(g_st.cpu) ? g_st.cpu : fv->ok && fv->srcShow[FSRC_CPU] ? fv->srcHold[FSRC_CPU] : NAN;
    g_wk.playS++;
    if (!isnan(gEdge) && !isnan(gHot) && !isnan(lq) && !isnan(cpu)) {
        g_wk.n++;
        g_wk.sumG += gEdge; g_wk.sumH += gHot; g_wk.sumL += lq; g_wk.sumC += cpu;
        if (gEdge > g_wk.maxG) g_wk.maxG = gEdge;
        if (gHot > g_wk.maxH) g_wk.maxH = gHot;
        if (lq > g_wk.maxL) g_wk.maxL = lq;
        if (cpu > g_wk.maxC) g_wk.maxC = cpu;
    }
    for (int i = 0; i < 4 && i < fv->nssd; i++)
        if (fv->srcShow[FSRC_SSD0 + i] && fv->srcHold[FSRC_SSD0 + i] > g_wk.maxS) g_wk.maxS = fv->srcHold[FSRC_SSD0 + i];
    if (++sinceSave >= 300) { sinceSave = 0; tlSave(); wkSave(); }
}

/* ---- 1.1.22 the month, like for like. How much someone plays changes how many readings a month has, not what they say:
 * only like-for-like ones count. The GPU numbers come from the days above (the hotspot gap and the GPU over the case air,
 * both scaled to 250 W, the liquid over the case air), each day against the first days with the same tuning. The drives
 * are read at rest: no game or load, GPU under 60 W, CPU under 55 C, for 10 minutes in a row; then each second adds
 * drive minus case air (the board sensor), so the room's temperature drops out. At the first second of a new month, last
 * month goes to the log against the first month; Health shows the drives' row. */
typedef struct { DWORD month; float sum[FAN_MAXSSD]; DWORD n[FAN_MAXSSD]; } DrvMon;
#define DM_N 24
static DrvMon g_dm[DM_N];
static int g_dmN = -1;
static DWORD monthOfDay(DWORD day)                       /* days since 1601 -> year * 12 + month - 1 */
{
    ULARGE_INTEGER u; u.QuadPart = (ULONGLONG)day * 864000000000ULL;
    FILETIME ft; ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME st; FileTimeToSystemTime(&ft, &st);
    return (DWORD)st.wYear * 12 + st.wMonth - 1;
}
static void dmSave(void)
{
    HKEY k;
    if (g_dmN > 0 && RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"DrvIdle", 0, REG_BINARY, (const BYTE *)g_dm, g_dmN * (DWORD)sizeof(DrvMon));
        RegCloseKey(k);
    }
}
static void dmLoad(void)
{
    HKEY k; DWORD ty = 0, sz = sizeof g_dm;
    g_dmN = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"DrvIdle", NULL, &ty, (BYTE *)g_dm, &sz) == ERROR_SUCCESS && ty == REG_BINARY && sz % sizeof(DrvMon) == 0) g_dmN = (int)(sz / sizeof(DrvMon));
        RegCloseKey(k);
    }
}
static float dmRef(int i, DWORD notMonth)               /* the first month with an hour of rest readings for drive i */
{
    for (int m = 0; m < g_dmN; m++) if (g_dm[m].month != notMonth && g_dm[m].n[i] >= 3600) return g_dm[m].sum[i] / g_dm[m].n[i];
    return NAN;
}
static const wchar_t *monthName(DWORD m)
{
    static const wchar_t *const nm[12] = { L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December" };
    return nm[m % 12];
}
static void monthReport(DWORD m)
{
    float sg = 0, sc = 0, sl = 0; DWORD wg = 0, wc = 0; int days = 0;
    for (int i = 0; i < g_hdN; i++) {
        const HdDay *d = &g_hd[i];
        if (monthOfDay(d->day) != m) continue;
        if (d->n >= HD_MIN) {
            int same = 0; float b = hdBaseFor(d, &same), v = hdNorm(d);
            if (!isnan(b) && !isnan(v)) { sg += (v - b) * d->n; wg += d->n; days++; }
        }
        float g, l, gr, fr;
        if (d->nC >= HD_MIN && hdCoolRef(d, &g, &l, &gr, &fr)) { sc += (hdCool(d, 0) - g) * d->nC; sl += (hdCool(d, 1) - l) * d->nC; wc += d->nC; }
    }
    wchar_t line[480], part[120];
    swprintf(line, 480, L"%ls, like for like:", monthName(m));
    int warn = 0, any = 0;
    if (days >= 3 && wg) {
        float dg = sg / wg;
        swprintf(part, 120, L" hotspot gap %+.1f\x00B0 against the first days (%d days of play)", dg, days);
        StringCchCatW(line, 480, part); any = 1; if (dg >= 4) warn = 1;
    } else StringCchCatW(line, 480, L" too few days of play for the GPU"), any = 1;
    if (days >= 3 && wc) {
        float dc = sc / wc, dl = sl / wc;
        swprintf(part, 120, L" \x00B7 GPU over case air %+.1f\x00B0, liquid %+.1f\x00B0", dc, dl);
        StringCchCatW(line, 480, part); if (dc >= 4 || dl >= 3) warn = 1;
    }
    const FanView *fv = fanView();
    for (int k = 0; k < g_dmN; k++) if (g_dm[k].month == m) {
        for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
            if (g_dm[k].n[i] < 3600) continue;
            float v = g_dm[k].sum[i] / g_dm[k].n[i], r = dmRef(i, m);
            if (isnan(r)) swprintf(part, 120, L" \x00B7 %ls at rest %.1f\x00B0 over case air (the first month)", fv->srcName[FSRC_SSD0 + i], v);
            else { swprintf(part, 120, L" \x00B7 %ls at rest %+.1f\x00B0", fv->srcName[FSRC_SSD0 + i], v - r); if (v - r >= 5) warn = 1; }
            StringCchCatW(line, 480, part);
        }
    }
    if (!any) return;
    g_logDetail = L"Why: each number compares readings taken in the same conditions (the GPU at the same power, the drives at rest, all against the case air), "
                  L"so a month with little play shows fewer readings, not different ones. A few degrees up over months: dust in the filters, paste ageing, a tired pump.";
    logAdd(warn ? LG_WARN : LG_INFO, L"%ls", line);
}
static int thrOn(void);
static void monthTick(void)
{
    if (g_dmN < 0) dmLoad();
    DWORD m = monthOfDay(hdToday());
    DWORD last = (DWORD)regGet(L"MonthLast", 0);
    if (!last) regSet(L"MonthLast", (int)m);
    else if (last != m) { monthReport(last); regSet(L"MonthLast", (int)m); }
    /* the drives at rest */
    static int restS, sinceSave;
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    float mb = fv->ok && fv->srcShow[FSRC_MB] && !fv->srcStuck[FSRC_MB] ? fv->src[FSRC_MB] : NAN;
    float cpu = fv->ok && fv->srcShow[FSRC_CPU] ? fv->src[FSRC_CPU] : NAN;
    float p = ov->ok && ov->gpuOk && (ov->gHas & GO_PWR) ? (float)ov->gPwr : NAN;
    int rest = !isnan(mb) && !isnan(cpu) && cpu < 55.0f && !isnan(p) && p < 60.0f && !osdGame() && !thrOn();
    restS = rest ? restS + 1 : 0;
    if (restS < 600) return;
    if (!g_dmN || g_dm[g_dmN - 1].month != m) {
        if (g_dmN == DM_N) { memmove(g_dm + 1, g_dm + 2, (DM_N - 2) * sizeof(DrvMon)); g_dmN--; }   /* full: keep the first (the reference) */
        memset(&g_dm[g_dmN], 0, sizeof(DrvMon));
        g_dm[g_dmN++].month = m;
    }
    DrvMon *d = &g_dm[g_dmN - 1];
    for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
        int k = FSRC_SSD0 + i;
        if (!fv->srcShow[k] || fv->srcStuck[k] || isnan(fv->src[k])) continue;
        d->sum[i] += fv->src[k] - mb; d->n[i]++;
    }
    if (++sinceSave >= 300) { sinceSave = 0; dmSave(); }
}

static void hdTick(void)
{
    if (g_hdN < 0) hdLoad();
    monthTick();
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    float e = fv->ok && fv->srcShow[FSRC_GEDGE] ? fv->srcHold[FSRC_GEDGE] : NAN;
    float h = fv->ok && fv->srcShow[FSRC_GHOT] ? fv->srcHold[FSRC_GHOT] : NAN;
    g_hdLive = !isnan(e) && !isnan(h) ? h - e : NAN;
    float p = ov->ok && ov->gpuOk && (ov->gHas & GO_PWR) ? (float)ov->gPwr : NAN;
    playTick(p, e, h);
    static int loadS, sinceSave;
    if (!isnan(p) && p >= 200.0f && !isnan(g_hdLive)) loadS++; else loadS = 0;
    if (loadS < 240) return;
    DWORD d = hdToday();
    HdDay cur;
    memset(&cur, 0, sizeof cur);
    cur.day = d;
    hdTuning(&cur.volt, &cur.fmax, &cur.pwr, &cur.has);
    if (!g_hdN || g_hd[g_hdN - 1].day != d || !(hdSame(&g_hd[g_hdN - 1], &cur) || (!cur.has && !g_hd[g_hdN - 1].has))) {
        if (g_hdN == HD_N) { memmove(g_hd + 3, g_hd + 4, (HD_N - 4) * sizeof(HdDay)); g_hdN--; }   /* full: keep the first 3 (the reference) */
        g_hd[g_hdN++] = cur;                             /* a new day, or a new tuning the same day: its own entry */
        if (g_hdN > 1 && g_hd[g_hdN - 2].day == d) { wchar_t tt[64]; hdTuneText(&cur, tt, 64); logAdd(LG_INFO, L"GPU hotspot: new tuning (%ls), counted on its own", tt); }
    }
    HdDay *t = &g_hd[g_hdN - 1];
    t->sumD += g_hdLive; t->sumP += p; t->n++;
    {   /* cooling: how far above the case air (the board sensor) the GPU and the liquid sit, and at what fan speeds */
        float mb = fv->ok && fv->srcShow[FSRC_MB] ? fv->srcHold[FSRC_MB] : NAN;
        float lq = g_st.state == LK_OK ? (isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw) : NAN;
        int gr = fv->gpuOk ? fv->gRpm : -1, fr = rpmNow(FT_CPU);
        if (!isnan(mb) && !isnan(lq) && gr >= 0 && fr >= 0) {
            t->sumGm += (e - mb) * 250.0f / p; t->sumLm += lq - mb; t->sumGr += (float)gr; t->sumFr += (float)fr; t->nC++;
        }
    }
    if (++sinceSave >= 60) { sinceSave = 0; hdSave(); }
    if (t->n == HD_MIN) { wchar_t tt[64]; hdTuneText(t, tt, 64); logAdd(LG_INFO, L"GPU hotspot today: %.1f\x00B0 above the GPU (at 250 W, %ls)", hdNorm(t), tt); }
    if (t->n == HD_MIN || (t->n > HD_MIN && t->n % 600 == 0)) { hdCheck(t); coolCheck(t); }
    if (p > 0) { g_wk.sumD += g_hdLive * 250.0f / p; g_wk.nD++; }
}

/* the GPU page's Hotspot section: the gap now, today's (at 250 W), the reference, and the days as a line */
static float g_gtLeftBottom;
static __attribute__((unused)) void paintHotspot(float y)
{
    if (g_hdN < 0) hdLoad();
    float x = LCOL, W = WIN_W - LCOL - RMARG;
    {
        wchar_t st[120], tt[64];
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        hdTuneText(&c, tt, 64);
        swprintf(st, 120, L"hotspot minus GPU \x00B7 each tuning on its own \x00B7 now: %ls", tt);
        sectionTitleSub(L"Hotspot", st, x, y);
    }
    y += 28;
    fillRR(x, y, W, 262, 12, T.group);
    {   /* 2.9.129: stability of this tuning and cooling against its first days, one line at the bottom */
        TlRec *r = tlCur();
        wchar_t ln[220] = L"", part[120];
        if (r) {
            swprintf(part, 120, L"This tuning: %.1f h played \x00B7 %u crash%ls", r->playS / 3600.0f, r->crashes, r->crashes == 1 ? L"" : L"es");
            lstrcatW(ln, part);
        }
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        float g, l, gr, fr;
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].nC >= HD_MIN) { last = &g_hd[i]; break; }
        if (last && hdCoolRef(last, &g, &l, &gr, &fr) && last->day != g_hd[0].day) {
            swprintf(part, 120, L"   \x00B7   Cooling vs first days: GPU %+.1f\x00B0, liquid %+.1f\x00B0", hdCool(last, 0) - g, hdCool(last, 1) - l);
            lstrcatW(ln, part);
        } else lstrcatW(ln, L"   \x00B7   Cooling: compared once there are days to compare");
        ARGB lc = r && r->crashes >= 2 ? C_AMBER : T.sub;
        text(ln, x + 16, y + 232, W - 32, 20, 11.5f, 0, lc, 0);
    }
    DWORD today = hdToday();
    const HdDay *td = NULL;                              /* today's entry with the tuning in use now, if any */
    {
        HdDay c;
        memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        for (int i = g_hdN - 1; i >= 0 && g_hd[i].day == today; i--) if (hdSame(&g_hd[i], &c) || (!c.has && !g_hd[i].has)) { td = &g_hd[i]; break; }
    }
    int same = 0;
    HdDay curT;
    memset(&curT, 0, sizeof curT);
    hdTuning(&curT.volt, &curT.fmax, &curT.pwr, &curT.has);
    float tv = td && td->n >= 60 ? hdNorm(td) : NAN, base = hdBaseFor(td ? td : &curT, &same);
    (void)same;
    /* four figures */
    const wchar_t *lab[4] = { L"Now", L"Today, under load", L"At the start", L"Change" };
    wchar_t val[4][24], sub[4][48];
    ARGB vc[4] = { T.text, T.text, T.text, T.text };
    if (!isnan(g_hdLive)) swprintf(val[0], 24, L"%.1f\x00B0", g_hdLive); else lstrcpyW(val[0], L"\x2013");
    lstrcpyW(sub[0], L"hotspot \x2212 GPU");
    if (!isnan(tv)) { swprintf(val[1], 24, L"%.1f\x00B0", tv); swprintf(sub[1], 48, L"at 250 W \x00B7 %u min", td->n / 60); }
    else { lstrcpyW(val[1], L"\x2013"); lstrcpyW(sub[1], L"after 4 min at 200 W+"); }
    if (!isnan(base)) { swprintf(val[2], 24, L"%.1f\x00B0", base); lstrcpyW(sub[2], L"first days with this tuning"); }
    else { lstrcpyW(val[2], L"\x2013"); lstrcpyW(sub[2], L"set by the first days of play"); }
    if (!isnan(tv) && !isnan(base)) {
        float d = tv - base;
        swprintf(val[3], 24, L"%+.1f\x00B0", d);
        lstrcpyW(sub[3], tv >= 30 ? L"high" : d >= 5 ? L"going up: worth a look" : d >= 3 ? L"a little higher" : L"steady");
        vc[3] = tv >= 30 || d >= 5 ? C_RED : d >= 3 ? C_AMBER : ARGBC(0x10B981);
    } else { lstrcpyW(val[3], L"\x2013"); lstrcpyW(sub[3], L"from the second day on"); }
    if (!isnan(g_hdLive)) vc[0] = g_hdLive >= 30 ? C_AMBER : T.text;
    float tw = (W - 32) / 4;
    for (int i = 0; i < 4; i++) {
        float tx = x + 16 + i * tw;
        text(lab[i], tx, y + 12, tw - 8, 16, 11, 0, T.sub, 0);
        text(val[i], tx, y + 28, tw - 8, 30, 22, 1, vc[i], 0);
        text(sub[i], tx, y + 58, tw - 8, 16, 10.5f, 0, T.faint, 0);
    }
    /* the days: one point per day that counted, the reference dashed, 30 degrees in red */
    float gx = x + 16 + 30, gy = y + 86, gw = W - 32 - 30, gh = 120;
    const float lo = 10, hi = 40;
    for (int t = 10; t <= 40; t += 10) {
        float ly = gy + gh - (t - lo) / (hi - lo) * gh;
        line(gx, ly, gx + gw, ly, 1, t == 30 ? alpha(C_RED, 0x80) : T.line);
        wchar_t l[8];
        swprintf(l, 8, L"%d\x00B0", t);
        text(l, x + 16, ly - 8, 28, 16, 10, 0, t == 30 ? C_RED : T.faint, 0);
    }
    int idx[30], n = 0;                                  /* only the days with the tuning in use now */
    for (int i = g_hdN - 1; i >= 0 && n < 30; i--) if (g_hd[i].n >= 60 && (hdSame(&g_hd[i], &curT) || (!curT.has && !g_hd[i].has))) idx[n++] = i;
    if (!isnan(base)) {
        float by = gy + gh - (base - lo) / (hi - lo) * gh;
        for (float dx = 0; dx < gw; dx += 10) line(gx + dx, by, gx + (dx + 5 < gw ? dx + 5 : gw), by, 1, T.sub);
    }
    if (!n) text(L"No days with this tuning yet: it fills in as you play (each day once the GPU has run 200 W+ for 4 minutes)", gx, gy, gw, gh, 11.5f, 0, T.faint, 1);
    else {
        float px = 0, py = 0;
        for (int j = n - 1, k = 0; j >= 0; j--, k++) {
            float v = hdNorm(&g_hd[idx[j]]);
            if (v < lo) v = lo;
            if (v > hi) v = hi;
            float cx = n == 1 ? gx + gw / 2 : gx + 6 + k * (gw - 12) / (n - 1), cy = gy + gh - (v - lo) / (hi - lo) * gh;
            if (k) line(px, py, cx, cy, 2, C_ACCENT());
            fillRR(cx - 3.5f, cy - 3.5f, 7, 7, 3.5f, v >= 30 || (!isnan(base) && v >= base + 5) ? C_RED : C_ACCENT());
            px = cx; py = cy;
        }
        /* the first and last day under the line */
        for (int e = 0; e < 2 && n; e++) {
            const HdDay *dd = &g_hd[idx[e ? 0 : n - 1]];
            ULARGE_INTEGER u; FILETIME ft; SYSTEMTIME st;
            u.QuadPart = (ULONGLONG)dd->day * 864000000000ULL;
            ft.dwLowDateTime = u.LowPart; ft.dwHighDateTime = u.HighPart;
            FileTimeToSystemTime(&ft, &st);
            wchar_t l[16];
            swprintf(l, 16, L"%02d/%02d", st.wDay, st.wMonth);
            text(l, e ? gx + gw - 60 : gx, gy + gh + 4, 60, 14, 10, 0, T.faint, e ? 2 : 0);
            if (n == 1) break;
        }
    }
}

static void paintGpuTune(void)
{
    const GtView *v = gtView();
    gtEditSync();
    float x = LCOL;
    float ty = SEC_Y;
    sectionTitleSub(L"Tuning", L"undervolt, clocks, power", x, ty);
    float y = ty + 28;
    int shown = 0;
    if (v->ok && g_gtEditOk)
        for (int k = 0; k < GK_N; k++) {
            if (!v->cur.has[k]) continue;
            y = gtControl(k, x, y) + 8;
            shown++;
        }
    if (!shown) text(v->ok ? L"The driver reports no adjustable values" : L"Reading\x2026", x + 16, y, COLW - 32, 20, 12.5f, 0, T.sub, 0);
    else {
        int lk = gtLocked();
        if (lk) fillRR(x, ty + 28, COLW, y - 8 - (ty + 28), 12, alpha(T.bg, 0x8C));   /* locked: the controls dimmed */
        group(x, y, 44);
        padlock(x + 30, y + 24, lk, lk ? C_ACCENT() : T.sub);
        text(lk ? L"Locked" : L"Unlocked", x + 52, y + 5, 120, 20, 13, 1, T.text, 0);
        text(lk ? L"Tuning and profiles can't be changed" : L"Lock to keep these values from being changed",
             x + 52, y + 23, COLW - 52 - 112, 16, 11, 0, T.sub, 0);
        float lbx = x + COLW - 16 - 86;
        fillRR(lbx, y + 9, 86, 26, 8, lk || g_hot == H_GTLOCK ? T.hover : T.track);
        if (lk) segRaised(lbx, y + 9, 86, 26);
        text(lk ? L"Unlock" : L"Lock", lbx, y + 9, 86, 26, 12, 1, T.text, 1);
        zone(H_GTLOCK, x, y, COLW, 44, 0, 0);
        y += 44 + 8;
        if (!v->cur.viaAdl) text(L"Through ADLX (AMD's driver API, as Adrenalin)", x + 16, y, COLW - 32, 18, 11, 0, T.faint, 0);
        y += 20;
    }
    g_gtLeftBottom = y;

    x = RCOL;
    float R = x + COLW - 16;
    sectionTitleSub(L"Profiles", L"saved GPU setups", x, SEC_Y);
    ARGB sc;
    const wchar_t *st = gtStatus(v, &sc);
    group(x, G_Y, 4 * ROW);
    /* slots 1..5: a click loads a saved slot into the editor (Apply writes it), like Afterburner's profile buttons */
    static const wchar_t *slotLab[GT_SLOTS] = { L"1", L"2", L"3", L"4", L"5" };
    rowLabel(x, G_Y, ROW, L"Slot", NULL, 120);
    seg(H_GTSLOT, R, G_Y + ROW / 2.0f, 44, slotLab, GT_SLOTS, g_gtEdit.slot, 0x1F);
    for (int i = 0; i < GT_SLOTS; i++)
        if (g_gtEdit.slots[i].mask) circle(R - 44 * (GT_SLOTS - i) + 34, G_Y + ROW / 2.0f - 8, 2.5f, C_ACCENT());
    sep(x, G_Y + ROW);
    {
        const GtValues *sl = &g_gtEdit.slots[g_gtEdit.slot];
        wchar_t sum[96], lab[24];
        if (sl->mask) gtSummary(sl, sum, 96); else lstrcpyW(sum, L"Empty");
        swprintf(lab, 24, L"Slot %d", g_gtEdit.slot + 1);
        rowLabel(x, G_Y + ROW, ROW, lab, sum, COLW - 32 - 170);
        button(H_GTSAVE, R - 80, G_Y + ROW + 10, 80, 28, L"Save");
        if (sl->mask) button(H_GTCLEAR, R - 166, G_Y + ROW + 10, 80, 28, L"Clear");
    }
    sep(x, G_Y + 2 * ROW);
    rowLabel(x, G_Y + 2 * ROW, ROW, L"Apply at startup", L"Only once the values are proven stable", 240);
    toggle(H_GTSTART, R, G_Y + 2 * ROW + ROW / 2.0f, g_gtEdit.atStartup);
    sep(x, G_Y + 3 * ROW);
    text(L"Status", x + 16, G_Y + 3 * ROW, 80, ROW, 13.5f, 0, T.text, 0);
    text(st, x + 96, G_Y + 3 * ROW, COLW - 112, ROW, 12, 1, sc, 2);

    float by = G_Y + 4 * ROW + 16;
    int crash = v->state == GT_CRASH;
    int canWrite = v->ok && v->state != GT_NA && !v->afterburner;
    ARGB pc = crash ? C_AMBER : T.text;
    fillRR(x, by, 120, 36, 10, canWrite ? (g_hot == H_GTAPPLY ? alpha(pc, 0xD0) : pc) : T.track);
    text(crash ? L"Apply again" : L"Apply", x, by, 120, 36, 13, 1, canWrite ? T.bg : T.faint, 1);
    if (canWrite) zone(H_GTAPPLY, x, by, 120, 36, 0, 0);
    button(H_GTCUR, x + 130, by + 4, 150, 28, L"Use current values");
    if (canWrite) button(H_GTRESET, x + 290, by + 4, COLW - 290, 28, L"Reset to stock");
    else { fillRR(x + 290, by + 4, COLW - 290, 28, 8, T.track); text(L"Reset to stock", x + 290, by + 4, COLW - 290, 28, 12.5f, 0, T.faint, 1); }

    if (gtLocked()) fillRR(x - 2, G_Y, COLW + 4, by + 36 + 12 - G_Y, 12, alpha(T.bg, 0x8C));   /* past the buttons: its rounded corner left Apply's corner undimmed */
    float ny = by + 50;
    {
        const OsdView *ov = osdView();
        wchar_t cl[160];
        cl[0] = 0;
        for (int i = 0; i < ov->ncf; i++)
            if (ov->cf[i].what & CF_GPU) { if (cl[0]) wcsncat(cl, L", ", 159 - wcslen(cl)); wcsncat(cl, ov->cf[i].name, 159 - wcslen(cl)); }
        if (cl[0]) {
            wchar_t t2[200];
            swprintf(t2, 200, L"Also tuning the GPU: %ls%ls", cl, v->afterburner ? L" (Flux waits until it closes)" : L"");
            text(t2, x + 16, ny, COLW - 32, 18, 11.5f, 1, C_AMBER, 0);
            ny += 22;
        } else if (v->afterburner) { text(L"MSI Afterburner is running", x + 16, ny, COLW - 32, 18, 11.5f, 1, C_AMBER, 0); ny += 22; }
    }
    if (v->armed) {
        int edited = 0;
        for (int k = 0; k < GK_N; k++)
            if (((v->applied.mask ^ g_gtEdit.cur.mask) >> k & 1) || ((v->applied.mask >> k & 1) && v->applied.val[k] != g_gtEdit.cur.val[k])) edited = 1;
        wchar_t a[96], t[128];
        gtSummary(&v->applied, a, 96);
        swprintf(t, 128, edited ? L"Keeping %ls until Apply" : L"Keeping %ls", a);
        text(t, x + 16, ny, COLW - 32, 18, 11.5f, 0, T.sub, 0);
        ny += 22;
    }
    textWrap(L"Test new values with a stress test and games before turning on Apply at startup. "
             L"If the driver crashes, Flux applies the same profile again 10 s later; 3 crashes in 15 minutes stop it.",
             x + 16, ny, COLW - 32 - 124, 64, 11, T.faint);
    {
        int copied = g_copiedAt && GetTickCount() - g_copiedAt < 1600;
        fillRR(R - 110, ny, 110, 26, 7, g_hot == H_GTCOPY ? T.hover : T.track);
        text(copied ? L"Copied \x2713" : L"Copy diagnostics", R - 110, ny, 110, 26, 11, 0, copied ? C_ACCENT() : T.sub, 1);
        zone(H_GTCOPY, R - 110, ny, 110, 26, 0, 0);
    }
    /* 1.1.15: no Hotspot section on the GPU page any more (the gap watch still runs and logs) */
}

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
/* ------------------------------------------------------------------ Tests (2.9.98; three slots since 2.9.106)
 * Three recordings to compare, for any change worth judging (an undervolt, a fan curve, the fans' direction): Start, then
 * play. Every second every reading goes to a CSV in %LOCALAPPDATA%\Panel\tests; it stops by itself 20 s after the game
 * closes (or with Stop, or after 4 h). Each test keeps the GPU tuning and fan curve it ran with. The table shows, per
 * reading and test: the average under load (GPU load 90%+ in a game), the last 4 minutes under load (the steady state,
 * what to compare), and the highest; the best of the tests is green. */
enum { RC_CPU, RC_LIQ, RC_GEDGE, RC_GHOT, RC_GMEM, RC_GUSE, RC_GPWR, RC_GCLK, RC_MB, RC_SSD0, RC_SSD1, RC_SSD2, RC_SSD3,
       RC_FRONT, RC_FRONTP, RC_TOP, RC_TOPP, RC_GFAN, RC_GFANP, RC_PUMP, RC_PUMPP, RC_FPS, RC_N };
static const wchar_t *const kRcName[RC_N] = { L"CPU", L"Liquid", L"GPU", L"GPU hotspot", L"GPU memory", L"GPU load", L"GPU power",
    L"GPU clock", L"Motherboard", L"SSD 1", L"SSD 2", L"SSD 3", L"SSD 4", L"Front fans", L"Front fans %", L"Top fans", L"Top fans %",
    L"GPU fan", L"GPU fan %", L"Pump", L"Pump %", L"FPS" };
enum { RU_TEMP, RU_PCT, RU_W, RU_MHZ, RU_RPM, RU_FPS };
static const unsigned char kRcUnit[RC_N] = { RU_TEMP, RU_TEMP, RU_TEMP, RU_TEMP, RU_TEMP, RU_PCT, RU_W, RU_MHZ, RU_TEMP, RU_TEMP,
    RU_TEMP, RU_TEMP, RU_TEMP, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_FPS };
#define TEST_N 3
#define STEADY_N 240                                      /* the last 4 minutes under load */
typedef struct {
    unsigned ver;                                         /* 2 */
    int valid;
    SYSTEMTIME at;                                        /* when it started (local) */
    int secs, gameSecs, loadSecs;
    float first[RC_N], last[RC_N];                        /* the first and last reading of each value */
    float sumA[RC_N], maxA[RC_N]; int cntA[RC_N];         /* the whole test */
    float sumG[RC_N], maxG[RC_N]; int cntG[RC_N];         /* while a game ran */
    float sumL[RC_N], maxL[RC_N]; int cntL[RC_N];         /* under load: a game with the GPU at 90%+ */
    float steady[RC_N];                                   /* the average of the last STEADY_N seconds under load */
    wchar_t ssd[4][32];
    wchar_t setup[96];                                    /* the GPU tuning and GPU fan curve it ran with */
    wchar_t file[200];
} TestRes;
static TestRes g_tr[TEST_N];
static struct { int on, which, gameSeen; ULONGLONG at, noGameAt; HANDLE f; TestRes r; float ring[STEADY_N][RC_N]; int ringN, ringPos; } g_rec;

static void recRead(float *v, int *game)
{
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    for (int i = 0; i < RC_N; i++) v[i] = NAN;
    v[RC_CPU] = g_st.cpu;
    if (isnan(v[RC_CPU]) && fv->ok && fv->srcShow[FSRC_CPU]) v[RC_CPU] = fv->srcHold[FSRC_CPU];
    if (g_st.state == LK_OK) v[RC_LIQ] = isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw;   /* as the sensor reads it */
    if (fv->ok) {
        if (fv->srcShow[FSRC_GEDGE]) v[RC_GEDGE] = fv->srcHold[FSRC_GEDGE];
        if (fv->srcShow[FSRC_GHOT]) v[RC_GHOT] = fv->srcHold[FSRC_GHOT];
        if (fv->srcShow[FSRC_GMEM]) v[RC_GMEM] = fv->srcHold[FSRC_GMEM];
        if (fv->srcShow[FSRC_MB]) v[RC_MB] = fv->srcHold[FSRC_MB];
        for (int i = 0; i < 4 && i < fv->nssd; i++) if (fv->srcShow[FSRC_SSD0 + i]) v[RC_SSD0 + i] = fv->srcHold[FSRC_SSD0 + i];
        if (fv->gpuOk && fv->gRpm >= 0) v[RC_GFAN] = (float)fv->gRpm;
    }
    if (ov->ok && ov->gpuOk) {
        if (ov->gHas & GO_USE) v[RC_GUSE] = (float)ov->gUse;
        if (ov->gHas & GO_PWR) v[RC_GPWR] = (float)ov->gPwr;
        if (ov->gHas & GO_CLK) v[RC_GCLK] = (float)ov->gClk;
    }
    int r;
    if ((r = rpmNow(FT_CPU)) >= 0) v[RC_FRONT] = (float)r;
    if ((r = pctNow(FT_CPU)) >= 0) v[RC_FRONTP] = (float)r;
    if ((r = rpmNow(FT_CHASSIS)) >= 0) v[RC_TOP] = (float)r;
    if ((r = pctNow(FT_CHASSIS)) >= 0) v[RC_TOPP] = (float)r;
    if ((r = pctNow(FT_GPU)) >= 0) v[RC_GFANP] = (float)r;
    if ((r = pumpRpm()) >= 0) v[RC_PUMP] = (float)r;
    if (g_st.state == LK_OK) v[RC_PUMPP] = (float)g_st.pumpPct;
    *game = ov->ok && ov->apps3d > 0;
    if (*game && ov->ftMs > 0.5f) v[RC_FPS] = 1000.0f / ov->ftMs;
}

static void recPath(wchar_t *out, int n, const wchar_t *name)
{
    wchar_t dir[MAX_PATH];
    DWORD k = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!k || k >= MAX_PATH - 40) lstrcpyW(dir, L".");
    swprintf(out, n, L"%ls\\Panel", dir); CreateDirectoryW(out, NULL);
    swprintf(out, n, L"%ls\\Panel\\tests", dir); CreateDirectoryW(out, NULL);
    swprintf(out, n, L"%ls\\Panel\\tests\\%ls", dir, name);
}

static void recWrite(HANDLE f, const wchar_t *s)
{
    char b[2048];
    int k = WideCharToMultiByte(CP_UTF8, 0, s, -1, b, sizeof b, NULL, NULL);
    DWORD w;
    if (k > 1) WriteFile(f, b, (DWORD)(k - 1), &w, NULL);
}

static const wchar_t *recLabel(int which) { static const wchar_t *const n[TEST_N] = { L"Test 1", L"Test 2", L"Test 3" }; return n[which]; }

/* what the test ran with: the GPU tuning the card has now (the keys Panel sets) and the GPU fan curve */
static void recSetup(wchar_t *o, int n)
{
    const GtView *gv = gtView();
    o[0] = 0;
    if (gv->ok && gv->cur.ok) {
        const GpuTune *t = &gv->cur;
        wchar_t p[40];
        if (t->has[GK_VOLT]) { swprintf(p, 40, L"%+d mV", t->val[GK_VOLT]); StringCchCatW(o, n, p); }
        if (t->has[GK_FMAX]) { swprintf(p, 40, gtSigned(GK_FMAX) ? L" \x00B7 %+d MHz" : L" \x00B7 max %d MHz", t->val[GK_FMAX]); StringCchCatW(o, n, p); }
        if (t->has[GK_POWER]) { swprintf(p, 40, L" \x00B7 %+d%%", t->val[GK_POWER]); StringCchCatW(o, n, p); }
    }
    if (o[0]) StringCchCatW(o, n, L" \x00B7 ");
    StringCchCatW(o, n, g_gpuQuiet ? L"GPU fan Quiet" : L"GPU fan Normal");
}

static void recStart(int which)
{
    memset(&g_rec, 0, sizeof g_rec);
    g_rec.on = 1; g_rec.which = which; g_rec.at = GetTickCount64();
    TestRes *r = &g_rec.r;
    r->ver = 2;
    GetLocalTime(&r->at);
    for (int i = 0; i < RC_N; i++) { r->first[i] = r->last[i] = r->steady[i] = NAN; r->maxA[i] = r->maxG[i] = r->maxL[i] = -1e9f; }
    const FanView *fv = fanView();
    for (int i = 0; i < 4; i++) lstrcpynW(r->ssd[i], i < fv->nssd ? fv->srcName[FSRC_SSD0 + i] : L"", 32);
    recSetup(r->setup, 96);
    wchar_t nm[80];
    swprintf(nm, 80, L"%04d-%02d-%02d_%02d-%02d_test%d.csv", r->at.wYear, r->at.wMonth, r->at.wDay, r->at.wHour, r->at.wMinute, which + 1);
    recPath(r->file, 200, nm);
    g_rec.f = CreateFileW(r->file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_rec.f != INVALID_HANDLE_VALUE) {
        wchar_t h[1024];
        int l = swprintf(h, 1024, L"\xFEFF# %ls (%ls), started %04d-%02d-%02d %02d:%02d:%02d\r\nseconds,game,load", recLabel(which), r->setup,
                         r->at.wYear, r->at.wMonth, r->at.wDay, r->at.wHour, r->at.wMinute, r->at.wSecond);
        for (int i = 0; i < RC_N; i++) {
            const wchar_t *nm2 = i >= RC_SSD0 && i <= RC_SSD3 && r->ssd[i - RC_SSD0][0] ? r->ssd[i - RC_SSD0] : kRcName[i];
            int k = l >= 0 && l < 1020 ? swprintf(h + l, 1020 - l, L",%ls", nm2) : -1;   /* -1 on truncation: never step back */
            if (k > 0) l += k;
        }
        if (l < 0) l = 0;
        if (l > 1020) l = 1020;
        swprintf(h + l, 1024 - l, L"\r\n");
        recWrite(g_rec.f, h);
    }
    logAdd(LG_INFO, L"Test: %ls started (%ls) \x00B7 %ls", recLabel(which), r->setup, r->file);
}

static void fmtRc(int i, float v, wchar_t *o, int n)
{
    if (isnan(v) || v < -1e8f) { lstrcpynW(o, L"\x2013", n); return; }
    switch (kRcUnit[i]) {
    case RU_TEMP: swprintf(o, n, L"%.1f\x00B0", v); break;
    case RU_PCT: swprintf(o, n, L"%.0f%%", v); break;
    case RU_W: swprintf(o, n, L"%.0f W", v); break;
    case RU_MHZ: swprintf(o, n, L"%.0f", v); break;
    case RU_RPM: swprintf(o, n, L"%.0f", v); break;
    default: swprintf(o, n, L"%.0f", v); break;
    }
}

static void testSave(int which)
{
    HKEY k;
    wchar_t nm[16];
    swprintf(nm, 16, L"TestR%d", which + 1);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, nm, 0, REG_BINARY, (const BYTE *)&g_tr[which], sizeof g_tr[which]);
    RegCloseKey(k);
}
static void testLoad(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, L"Test1");                         /* the two-slot results of 2.9.97-2.9.105 (another layout) */
    RegDeleteValueW(k, L"Test2");
    for (int w = 0; w < TEST_N; w++) {
        wchar_t nm[16];
        swprintf(nm, 16, L"TestR%d", w + 1);
        DWORD type, sz = sizeof g_tr[w];
        if (RegQueryValueExW(k, nm, NULL, &type, (BYTE *)&g_tr[w], &sz) != ERROR_SUCCESS || type != REG_BINARY ||
            sz != sizeof g_tr[w] || g_tr[w].ver != 2) memset(&g_tr[w], 0, sizeof g_tr[w]);
    }
    RegCloseKey(k);
}

/* which numbers a test is judged on: under load if it had a minute of it, else while the game ran, else all of it */
static int testBasis(const TestRes *r) { return r->loadSecs >= 60 ? 2 : r->gameSecs >= 30 ? 1 : 0; }
static float testAvg(const TestRes *r, int c)
{
    int b = testBasis(r), n = b == 2 ? r->cntL[c] : b == 1 ? r->cntG[c] : r->cntA[c];
    return n ? (b == 2 ? r->sumL[c] : b == 1 ? r->sumG[c] : r->sumA[c]) / n : NAN;
}
static float testMax(const TestRes *r, int c)
{
    int b = testBasis(r), n = b == 2 ? r->cntL[c] : b == 1 ? r->cntG[c] : r->cntA[c];
    return n ? (b == 2 ? r->maxL[c] : b == 1 ? r->maxG[c] : r->maxA[c]) : NAN;
}

static void recStop(const wchar_t *why)
{
    if (!g_rec.on) return;
    TestRes *r = &g_rec.r;
    r->valid = r->secs >= 10;
    int w = g_rec.which;
    for (int i = 0; i < RC_N; i++) {                      /* the steady state: the last minutes under load */
        float sum = 0; int n = 0;
        for (int j = 0; j < g_rec.ringN; j++) if (!isnan(g_rec.ring[j][i])) { sum += g_rec.ring[j][i]; n++; }
        r->steady[i] = n ? sum / n : NAN;
    }
    if (g_rec.f != INVALID_HANDLE_VALUE && g_rec.f) {
        /* the summary at the end of the CSV too, for reading it anywhere */
        wchar_t s[512];
        int b = testBasis(r);
        swprintf(s, 512, L"# %ls (%ls) \x00B7 %d s, %d s with a game, %d s under load \x00B7 %ls\r\n# reading,start,end,average (%ls),last %d min under load,highest\r\n",
                 recLabel(w), r->setup, r->secs, r->gameSecs, r->loadSecs, why, b == 2 ? L"under load" : b == 1 ? L"while the game ran" : L"whole test",
                 g_rec.ringN / 60);
        recWrite(g_rec.f, s);
        for (int i = 0; i < RC_N; i++) {
            if (!r->cntA[i]) continue;
            const wchar_t *nm = i >= RC_SSD0 && i <= RC_SSD3 && r->ssd[i - RC_SSD0][0] ? r->ssd[i - RC_SSD0] : kRcName[i];
            swprintf(s, 512, L"# %ls,%.1f,%.1f,%.1f,%.1f,%.1f\r\n", nm, r->first[i], r->last[i], testAvg(r, i), r->steady[i], testMax(r, i));
            recWrite(g_rec.f, s);
        }
        CloseHandle(g_rec.f);
    }
    g_rec.on = 0;
    if (r->valid) { g_tr[w] = *r; testSave(w); }
    logAdd(LG_INFO, L"Test: %ls ended (%ls) \x00B7 %d min, %d min under load", recLabel(w), why, r->secs / 60, r->loadSecs / 60);
}

/* every second (TIMER_STATUS) */
static void recTick(void)
{
    if (!g_rec.on) return;
    float v[RC_N];
    int game;
    recRead(v, &game);
    TestRes *r = &g_rec.r;
    r->secs = (int)((GetTickCount64() - g_rec.at) / 1000);
    int load = game && (isnan(v[RC_GUSE]) || v[RC_GUSE] >= 90.0f);
    if (game) { r->gameSecs++; g_rec.gameSeen = 1; g_rec.noGameAt = 0; }
    else if (g_rec.gameSeen && !g_rec.noGameAt) g_rec.noGameAt = GetTickCount64();
    if (load) r->loadSecs++;
    for (int i = 0; i < RC_N; i++) {
        if (isnan(v[i])) continue;
        if (isnan(r->first[i])) r->first[i] = v[i];
        r->last[i] = v[i];
        r->sumA[i] += v[i]; r->cntA[i]++; if (v[i] > r->maxA[i]) r->maxA[i] = v[i];
        if (game) { r->sumG[i] += v[i]; r->cntG[i]++; if (v[i] > r->maxG[i]) r->maxG[i] = v[i]; }
        if (load) { r->sumL[i] += v[i]; r->cntL[i]++; if (v[i] > r->maxL[i]) r->maxL[i] = v[i]; }
    }
    if (load) {
        memcpy(g_rec.ring[g_rec.ringPos], v, sizeof v);
        g_rec.ringPos = (g_rec.ringPos + 1) % STEADY_N;
        if (g_rec.ringN < STEADY_N) g_rec.ringN++;
    }
    if (g_rec.f != INVALID_HANDLE_VALUE && g_rec.f) {
        wchar_t s[1024];
        int l = swprintf(s, 1024, L"%d,%d,%d", r->secs, game, load);
        for (int i = 0; i < RC_N; i++) l += isnan(v[i]) ? swprintf(s + l, 1024 - l, L",") : swprintf(s + l, 1024 - l, L",%.1f", v[i]);
        swprintf(s + l, 1024 - l, L"\r\n");
        recWrite(g_rec.f, s);
    }
    if (g_rec.noGameAt && GetTickCount64() - g_rec.noGameAt >= 20000) recStop(L"the game closed");
    else if (r->secs >= 4 * 3600) recStop(L"4 h reached");
}

static void copyWide(HWND hwnd, const wchar_t *text);
static const unsigned char kRcRows[] = { RC_CPU, RC_LIQ, RC_GEDGE, RC_GHOT, RC_GMEM, RC_GUSE, RC_GPWR, RC_GCLK, RC_MB, RC_SSD0, RC_SSD1,
                                         RC_SSD2, RC_SSD3, RC_FRONT, RC_TOP, RC_GFAN, RC_PUMP, RC_FPS };
static int g_copiedTest = -1;                     /* the test whose Copy shows "Copied" */
/* "Copy" on a test's row: that test alone as tidy plain text (setup, how long, then a reading per line) */
static void testCopy(HWND hwnd, int w)
{
    static wchar_t out[4096];
    if (w < 0 || w >= TEST_N || !g_tr[w].valid) return;
    const TestRes *r = &g_tr[w];
    int l = 0, b = testBasis(r);
    l += swprintf(out + l, 4096 - l, L"%ls \x00B7 %02d/%02d/%04d %02d:%02d\r\n", recLabel(w), r->at.wDay, r->at.wMonth, r->at.wYear, r->at.wHour, r->at.wMinute);
    l += swprintf(out + l, 4096 - l, L"Setup: %ls\r\n", r->setup);
    l += swprintf(out + l, 4096 - l, L"Length: %d:%02d \x00B7 in game %d:%02d \x00B7 under load %d:%02d\r\n", r->secs / 60, r->secs % 60,
                  r->gameSecs / 60, r->gameSecs % 60, r->loadSecs / 60, r->loadSecs % 60);
    l += swprintf(out + l, 4096 - l, L"(avg = %ls; last 4 min = the steady state under load)\r\n\r\n",
                  b == 2 ? L"under load" : b == 1 ? L"while the game ran" : L"whole test");
    l += swprintf(out + l, 4096 - l, L"%-20ls %10ls %12ls %10ls\r\n", L"Reading", L"avg", L"last 4 min", L"high");
    for (unsigned i = 0; i < sizeof kRcRows && l < 3800; i++) {
        int c = kRcRows[i];
        if (!r->cntA[c]) continue;
        wchar_t nm[40], a1[24], st[24], h[24];
        const wchar_t *n0 = c >= RC_SSD0 && c <= RC_SSD3 && r->ssd[c - RC_SSD0][0] ? r->ssd[c - RC_SSD0] : kRcName[c];
        swprintf(nm, 40, L"%ls%ls", n0, c == RC_FRONT || c == RC_TOP || c == RC_GFAN || c == RC_PUMP ? L" (rpm)" : L"");
        fmtRc(c, testAvg(r, c), a1, 24);
        fmtRc(c, r->steady[c], st, 24);
        if (c == RC_FPS) lstrcpyW(h, L"\x2013"); else fmtRc(c, testMax(r, c), h, 24);
        l += swprintf(out + l, 4096 - l, L"%-20ls %10ls %12ls %10ls\r\n", nm, a1, st, h);
    }
    copyWide(hwnd, out);
    g_copiedTest = w;
    logAdd(LG_INFO, L"Tests: %ls copied", recLabel(w));
}

/* the Tests page: three rows to run them, then a table with a column group per test */
static void paintTests(void)
{
    float x = LCOL, W = WIN_W - LCOL - RMARG, R = x + W - 16;
    sectionTitle(L"Run", x, SEC_Y);
    fillRR(x, G_Y, W, TEST_N * ROW, 12, T.group);
    for (int w = 0; w < TEST_N; w++) {
        float y = G_Y + w * ROW;
        if (w) line(x + 16, y, x + W - 16, y, 1, T.line);
        int running = g_rec.on && g_rec.which == w;
        wchar_t sb[200];
        const TestRes *r = &g_tr[w];
        if (running) {
            const OsdView *ov = osdView();
            swprintf(sb, 200, L"Recording %d:%02d \x00B7 %ls \x00B7 %ls", g_rec.r.secs / 60, g_rec.r.secs % 60,
                     ov->ok && ov->apps3d > 0 ? L"game running" : g_rec.gameSeen ? L"game closed, stopping" : L"waiting for a game", g_rec.r.setup);
        } else if (r->valid)
            swprintf(sb, 200, L"%02d/%02d %02d:%02d \x00B7 %d min under load \x00B7 %ls", r->at.wDay, r->at.wMonth, r->at.wHour, r->at.wMinute,
                     r->loadSecs / 60, r->setup);
        else lstrcpyW(sb, L"empty");
        rowLabel(x, y, ROW, recLabel(w), sb, W - 16 - 240);
        if (running) text(L"\x25CF", R - 120 - 22, y, 16, ROW, 12, 1, C_RED, 1);
        if (!g_rec.on || running) {
            button(H_REC, R - 120, y + (ROW - 30) / 2.0f, 120, 30, running ? L"Stop" : r->valid ? L"Run again" : L"Start");
            g_z[g_nz - 1].val = running ? 9 : w + 1;
        }
        if (r->valid && !running) {                      /* this test's results, on their own */
            int copied = g_copiedTest == w && g_copiedAt && GetTickCount() - g_copiedAt < 1700;
            button(H_TESTCOPY, R - 120 - 10 - 90, y + (ROW - 30) / 2.0f, 90, 30, copied ? L"Copied" : L"Copy");
            g_z[g_nz - 1].val = w;
        }
    }
    textWrap(L"Start, then play for 15 minutes or more. It records every second and stops by itself 20 s after the game closes. "
             L"Compare \"last 4 min\": the steady state under load. Green: the best of the tests. Files: %LOCALAPPDATA%\\Panel\\tests",
             x + 16, G_Y + TEST_N * ROW + 6, W - 32, 30, 11, T.sub);

    /* the table (roomier since 2.9.126): the readings in four blocks (temperatures, GPU work, board and drives,
     * fans, FPS), then a band per test with its time and setup over avg / last 4 min / high */
    float ty = G_Y + TEST_N * ROW + 68;
    sectionTitle(L"Results", x, ty - 30);
    const FanView *fv = fanView();
    int rows = 0, gaps = 0;
    for (unsigned i = 0; i < sizeof kRcRows; i++) {
        int c = kRcRows[i];
        if (c >= RC_SSD0 && c <= RC_SSD3 && c - RC_SSD0 >= (fv->nssd > 0 ? fv->nssd : 2)) continue;
        rows++;
    }
    gaps = 4;
    const float rh = 25, hh = 66, gapH = 8;
    float th = hh + rows * rh + gaps * gapH + 14;
    fillRR(x, ty, W, th, 12, T.group);
    float c0 = x + 20, nameW = 150, gap = 12, gw = (W - 40 - nameW - (TEST_N - 1) * gap) / TEST_N, cw = gw / 3.0f;
    static const wchar_t *sub[3] = { L"avg", L"last 4 min", L"high" };
    for (int w = 0; w < TEST_N; w++) {
        float gx = c0 + nameW + w * (gw + gap);
        const TestRes *r = &g_tr[w];
        fillRR(gx - 6, ty + 8, gw + 12, th - 16, 10, alpha(T.text, r->valid ? 0x08 : 0x04));   /* each test its own band */
        wchar_t hd[40];
        if (r->valid) swprintf(hd, 40, L"%ls \x00B7 %02d/%02d %02d:%02d", recLabel(w), r->at.wDay, r->at.wMonth, r->at.wHour, r->at.wMinute);
        else swprintf(hd, 40, L"%ls", recLabel(w));
        text(hd, gx, ty + 12, gw, 20, 12.5f, 1, r->valid ? T.text : T.faint, 1);
        text(r->valid ? r->setup : L"empty", gx + 4, ty + 31, gw - 8, 16, 10.5f, 0, T.faint, 1);
        if (r->valid) for (int k = 0; k < 3; k++) text(sub[k], gx + k * cw, ty + 46, cw - 8, 16, 10.5f, k == 1, k == 1 ? T.sub : T.faint, 2);
    }
    line(x + 16, ty + hh, x + W - 16, ty + hh, 1, T.line);
    float y = ty + hh + 6;
    int nValid = 0, zebra = 0;
    for (int w = 0; w < TEST_N; w++) nValid += g_tr[w].valid;
    for (unsigned i = 0; i < sizeof kRcRows; i++) {
        int c = kRcRows[i];
        if (c >= RC_SSD0 && c <= RC_SSD3 && c - RC_SSD0 >= (fv->nssd > 0 ? fv->nssd : 2)) continue;
        if (c == RC_GUSE || c == RC_MB || c == RC_FRONT || c == RC_FPS) { y += gapH; zebra = 0; }   /* a new block */
        if (zebra++ & 1) fillRR(x + 10, y, W - 20, rh, 6, alpha(T.text, 0x05));
        const wchar_t *nm = kRcName[c];
        if (c >= RC_SSD0 && c <= RC_SSD3) {
            nm = NULL;
            for (int w = 0; w < TEST_N && !nm; w++) if (g_tr[w].valid && g_tr[w].ssd[c - RC_SSD0][0]) nm = g_tr[w].ssd[c - RC_SSD0];
            if (!nm) nm = c - RC_SSD0 < fv->nssd ? fv->srcName[FSRC_SSD0 + c - RC_SSD0] : kRcName[c];
        }
        if (c == RC_FRONT || c == RC_TOP || c == RC_GFAN || c == RC_PUMP) {
            wchar_t nb[40];
            swprintf(nb, 40, L"%ls", nm);
            text(nb, c0, y, nameW, rh, 12.5f, 0, T.text, 0);
            text(L"rpm", c0 + textW(nb, 12.5f, 0) + 6, y, 40, rh, 10.5f, 0, T.faint, 0);
        } else text(nm, c0, y, nameW, rh, 12.5f, 0, T.text, 0);
        /* the best "last 4 min" (else avg) of the tests: lowest temperature / power, highest FPS */
        int better = kRcUnit[c] == RU_TEMP || c == RC_GPWR ? -1 : c == RC_FPS ? 1 : 0;
        float key[TEST_N];
        int best = -1;
        for (int w = 0; w < TEST_N; w++) {
            key[w] = NAN;
            if (!g_tr[w].valid) continue;
            key[w] = !isnan(g_tr[w].steady[c]) ? g_tr[w].steady[c] : testAvg(&g_tr[w], c);
            if (isnan(key[w])) continue;
            if (best < 0 || (better < 0 ? key[w] < key[best] : key[w] > key[best])) best = w;
        }
        if (better && nValid >= 2 && best >= 0) {             /* only a real difference counts (more than reading noise) */
            float thr = c == RC_FPS ? 1.0f : c == RC_GPWR ? 3.0f : 0.3f;
            int clear = 1;
            for (int w = 0; w < TEST_N; w++) if (w != best && !isnan(key[w]) && fabsf(key[w] - key[best]) < thr) clear = 0;
            if (!clear) best = -1;
        } else best = -1;
        for (int w = 0; w < TEST_N; w++) {
            const TestRes *r = &g_tr[w];
            if (!r->valid) continue;
            float gx = c0 + nameW + w * (gw + gap);
            float vv[3] = { testAvg(r, c), r->steady[c], testMax(r, c) };
            if (c == RC_FPS) vv[2] = NAN;                 /* the highest FPS is a menu or a loading screen: meaningless */
            for (int k = 0; k < 3; k++) {
                wchar_t o[24];
                fmtRc(c, vv[k], o, 24);
                ARGB col = k == 1 ? (w == best ? C_GREEN : T.text) : k == 0 ? T.sub : T.faint;
                text(o, gx + k * cw, y, cw - 8, rh, k == 1 ? 13 : 12, k == 1, col, 2);
            }
        }
        y += rh;
    }
}

/* ---- the Logs page (2.9.130): on the left what Panel watches and how each stands, on the right the log, newest first,
 * each line with the reasoning under it */
static int g_logFilt;                                 /* 0 all, 1 warnings and errors */
static volatile LONG g_stoN30 = -1, g_bootN30 = -1;
static volatile LONG g_evtRecount;                     /* 1.1.13: Logs > Clear: count the 30 days again now, from the clear on */     /* 2.9.154: storage problems; blue screens and unclean restarts */
static volatile LONG g_wheaN30, g_tdrN30;            /* defined with the hardware-event thread below */
static int g_ssdNew[4];
/* ---- Flux's own use of the PC (2.9.144): memory, CPU, GDI objects, handles, threads, every 10 s. Over a limit, or memory
 * that keeps growing, goes to the log once with the numbers (a leak shows long before anything goes wrong). */
static struct { ULONGLONG at; float mb, cpu, base; DWORD gdi, user, handles, threads; int bad; } g_self;
static void selfTick(void)
{
    static ULONGLONG lastAt, lastCpu, startAt;
    static unsigned warned;                           /* bit per kind, once per run */
    static float cpuAvg = -1;
    ULONGLONG now = GetTickCount64();
    if (!startAt) startAt = now;
    if (lastAt && now - lastAt < 10000) return;
    PROCESS_MEMORY_COUNTERS_EX pm;
    memset(&pm, 0, sizeof pm);
    pm.cb = sizeof pm;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof pm)) g_self.mb = pm.PrivateUsage / 1048576.0f;
    FILETIME c, e, k, u;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        ULONGLONG cpu = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        if (lastAt && now > lastAt) {
            float p = (float)(cpu - lastCpu) / 10000.0f / (float)(now - lastAt) * 100.0f / (si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1);
            g_self.cpu = p;
            cpuAvg = cpuAvg < 0 ? p : cpuAvg * 0.95f + p * 0.05f;   /* ~3 minutes */
        }
        lastCpu = cpu;
    }
    g_self.gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    g_self.user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    DWORD hc = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &hc)) g_self.handles = hc;
    {
        HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (sn != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te;
            te.dwSize = sizeof te;
            DWORD n = 0, me = GetCurrentProcessId();
            if (Thread32First(sn, &te)) do { if (te.th32OwnerProcessID == me) n++; } while (Thread32Next(sn, &te));
            CloseHandle(sn);
            g_self.threads = n;
        }
    }
    lastAt = now;
    g_self.at = now;
    if (!g_self.base && now - startAt > 600000) g_self.base = g_self.mb;   /* settled, 10 minutes in */
    int bad = 0;
#define SELFWARN(bit, cond, why, ...) do { if (cond) { bad = 1; if (!(warned & (bit))) { warned |= (bit); logWhy(LG_WARN, why, __VA_ARGS__); } } } while (0)
    SELFWARN(1, g_self.mb > 100, L"Why: Flux normally needs 20-40 MB. More than 100 MB means something inside keeps memory it should give back. "
             L"Restarting Flux frees it; the numbers help find the cause.", L"Flux itself: %.0f MB of memory (normal: 20-40 MB)", g_self.mb);
    SELFWARN(2, g_self.base > 0 && g_self.mb > g_self.base + 40, L"Why: the memory Flux uses grows steadily instead of staying level: the sign of a leak, long "
             L"before it gets big.", L"Flux itself: memory grew from %.0f to %.0f MB since start", g_self.base, g_self.mb);
    SELFWARN(4, g_self.gdi > 3000, L"Why: GDI objects are fonts, pens and bitmaps for drawing; Windows stops a program at 10,000. Growing ones are a drawing leak.",
             L"Flux itself: %lu GDI objects (normal: under 1,000)", g_self.gdi);
    SELFWARN(8, g_self.handles > 3000, L"Why: handles are files, threads and events Flux holds open; a growing count is a leak.",
             L"Flux itself: %lu handles (normal: under 1,500)", g_self.handles);
    SELFWARN(16, cpuAvg > 2.0f && now - startAt > 300000, L"Why: Flux reads its sensors once a second and should stay well under 1% of the CPU; more on average "
             L"for minutes means a loop is spinning (or the window is repainting all the time).", L"Flux itself: %.1f%% CPU on average for the last minutes", cpuAvg);
    SELFWARN(32, g_self.threads > 60, L"Why: Flux runs about 10-20 threads; many more means threads are started and never end.",
             L"Flux itself: %lu threads (normal: 10-20)", g_self.threads);
#undef SELFWARN
    g_self.bad = bad;
}
#define HRH HRH_                                       /* a Health row: thirteen fit since 2.9.154 */
/* small words with real spaces between them: at this size Manrope's own space is two or three pixels and the words run together.
 * Returns the width; draws when c isn't 0 (2.9.161) */
static float wordsText(const wchar_t *s, float x, float y, float h, ARGB c)
{
    float at = 0, gap = typeSize(11) * 0.34f;
    g_words = 1;
    while (*s) {
        while (*s == L' ') s++;
        wchar_t w[120];
        int n = 0;
        while (s[n] && s[n] != L' ' && n < 119) { w[n] = s[n]; n++; }
        if (!n) break;
        w[n] = 0;
        s += n;
        float ww = textW(w, 11, 0);
        if (at > 0) at += gap;
        if (c) text(w, x + at, y, ww + 6, h, 11, 0, c, 0);
        at += ww;
    }
    g_words = 0;
    return at;
}
static void healthRow(float x, float y, const wchar_t *name, const wchar_t *state, ARGB dot, int first)
{
    if (!first) sep(x, y);
    fillRR(x + 16, y + HRH / 2.0f - 4, 8, 8, 4, dot);
    text(name, x + 32, y, 106, HRH, 12.5f, 1, T.text, 0);
    float sx = x + 142, w = COLW - 142 - 12;
    if (wordsText(state, 0, 0, 0, 0) <= w) { wordsText(state, sx, y, HRH, T.sub); return; }
    /* a longer one: two lines, broken at a middle dot where one fits */
    wchar_t a[240];
    const wchar_t *b = NULL;
    lstrcpynW(a, state, 240);
    for (int pass = 0; pass < 2 && !b; pass++)
        for (int i = lstrlenW(a) - 1; i > 0 && !b; i--) {
            if (a[i] != L' ' || (!pass && a[i + 1] != 0xB7)) continue;
            a[i] = 0;
            if (wordsText(a, 0, 0, 0, 0) <= w && (pass || i * 3 > lstrlenW(state))) b = state + i + 1; else a[i] = L' ';
        }
    if (b && b[0] == 0xB7 && b[1] == L' ') b += 2;
    wordsText(a, sx, y + 2.5f, 17, T.sub);
    if (b) wordsText(b, sx, y + 19.5f, 17, T.sub);
}
static void logClearAll(void)
{
    g_logCount = 0; g_logHead = 0; g_logUnseen = 0;
    g_hotAlert = 0; regSet(L"HotAlertOn", 0);
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    ULONGLONG now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"EvtClearedAt", 0, REG_QWORD, (const BYTE *)&now, sizeof now);
        RegCloseKey(k);
    }
    InterlockedExchange(&g_wheaN30, 0); InterlockedExchange(&g_tdrN30, 0);
    InterlockedExchange(&g_stoN30, 0); InterlockedExchange(&g_bootN30, 0);
    InterlockedExchange(&g_evtRecount, 1);
    faultEventsClear();
    logAdd(LG_INFO, L"Log cleared: the Windows log counts from now on");
    logRefresh();
    redraw();
}

static void paintLogs(void)
{
    float x = LCOL;
    const ARGB OK = ARGBC(0x10B981), WARN = C_AMBER, NONE = T.faint, BAD = C_RED;
    sectionTitleSub(L"Health", L"what Flux watches", x, SEC_Y);
    const float rh = HRH;
    int nrows = 16;                                      /* 1.1.22: + drives at rest */
    group(x, G_Y, nrows * rh);
    float y = G_Y;
    wchar_t st[240];
    /* the fault watch (faults.c, 2.9.154): what is wrong now, against what this PC normally is */
    {
        static const wchar_t *const fn[FR_N] = { L"GPU", L"CPU", L"Memory", L"Drive health", L"Fans and pump", L"PC" };
        for (int i = 0; i < FR_N; i++) {
            const FaultRow *f = faultRow(i);
            healthRow(x, y, fn[i], f->text, f->st == FS_BAD ? BAD : f->st == FS_WARN ? WARN : f->st == FS_OK ? OK : NONE, i == 0);
            y += rh;
        }
    }
    /* 1 the GPU tuning in use */
    {
        TlRec *r = tlCur();
        if (r) swprintf(st, 160, L"%+d mV \x00B7 %+d MHz \x00B7 %+d%% \x00B7 %.1f h played \x00B7 %u crash%ls", r->volt, r->fmax, r->pwr,
                         r->playS / 3600.0f, r->crashes, r->crashes == 1 ? L"" : L"es");
        else lstrcpyW(st, L"Reading the tuning\x2026");
        healthRow(x, y, L"GPU tuning", st, !r ? NONE : r->crashes >= 2 ? WARN : r->playS < 5 * 3600 ? NONE : OK, 0);
        y += rh;
    }
    /* 2 the hotspot gap */
    {
        HdDay c; memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].n >= 60) { last = &g_hd[i]; break; }
        int same = 0;
        float base = last ? hdBaseFor(last, &same) : NAN, v = last ? hdNorm(last) : NAN;
        ARGB d = NONE;
        if (isnan(v)) lstrcpyW(st, L"Collecting: 4 min at 200 W+ a day");
        else if (isnan(base)) { swprintf(st, 160, L"%.1f\x00B0 at 250 W \x00B7 learning the first 3 days", v); d = OK; }
        else { swprintf(st, 160, L"%.1f\x00B0 at 250 W \x00B7 %+.1f\x00B0 against the first days", v, v - base); d = v >= 30 || v - base >= 5 ? WARN : OK; }
        healthRow(x, y, L"GPU hotspot", st, d, 0);
        y += rh;
    }
    /* 3 cooling */
    {
        HdDay c; memset(&c, 0, sizeof c);
        hdTuning(&c.volt, &c.fmax, &c.pwr, &c.has);
        const HdDay *last = NULL;
        for (int i = g_hdN - 1; i >= 0; i--) if (hdSame(&g_hd[i], &c) && g_hd[i].nC >= HD_MIN) { last = &g_hd[i]; break; }
        float g, l, gr, fr;
        ARGB d = NONE;
        if (last && hdCoolRef(last, &g, &l, &gr, &fr)) {
            float dg = hdCool(last, 0) - g, dl = hdCool(last, 1) - l;
            swprintf(st, 160, L"GPU %+.1f\x00B0, liquid %+.1f\x00B0 against the first days", dg, dl);
            d = dg >= 4 || dl >= 3 ? WARN : OK;
        } else lstrcpyW(st, L"Collecting days to compare");
        healthRow(x, y, L"Dust, cooling", st, d, 0);
        y += rh;
    }
    /* 3b the drives at rest, over the case air (1.1.22) */
    {
        const FanView *fv = fanView();
        ARGB d = NONE;
        st[0] = 0;
        int any = 0, hasRef = 0;
        if (g_dmN > 0) {
            const DrvMon *m = &g_dm[g_dmN - 1];
            for (int i = 0; i < FAN_MAXSSD && i < fv->nssd; i++) {
                if (m->n[i] < 600) continue;
                float v = m->sum[i] / m->n[i], r = dmRef(i, m->month);
                wchar_t p[70];
                if (isnan(r)) swprintf(p, 70, L"%ls%ls %.1f\x00B0 over case air", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], v);
                else { swprintf(p, 70, L"%ls%ls %+.1f\x00B0", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], v - r); hasRef = 1; if (v - r >= 5) d = WARN; }
                StringCchCatW(st, ARRAYSIZE(st), p);
                any = 1;
            }
        }
        if (!any) lstrcpyW(st, L"Collecting: 10 min at rest at a time");
        else { if (d == NONE) d = OK; StringCchCatW(st, ARRAYSIZE(st), hasRef ? L" against the first month" : L" \x00B7 learning the first month"); }
        healthRow(x, y, L"Drives at rest", st, d, 0);
        y += rh;
    }
    /* 4 fans */
    {
        const FanView *fv = fanView();
        int stalled = fv->ok && GetTickCount64() - fv->at > 8000;
        int trips = fanWatchdogTrips();
        if (!fv->ok) lstrcpyW(st, L"Reading\x2026");
        else if (stalled) swprintf(st, 160, L"The fan loop is stuck in: %ls", fanLoopStep());
        else if (trips) swprintf(st, 160, L"Running \x00B7 handed to the BIOS %d time%ls since start", trips, trips == 1 ? L"" : L"s");
        else lstrcpyW(st, L"Running: every fan answering");
        healthRow(x, y, L"Fan control", st, !fv->ok ? NONE : stalled || trips ? WARN : OK, 0);
        y += rh;
    }
    /* 5 drives */
    {
        const FanView *fv = fanView();
        int any = 0, news = 0;
        st[0] = 0;
        for (int i = 0; i < fv->nssd && i < 4; i++) {
            if (!fv->ssdHealth[i]) continue;
            wchar_t p[60];
            swprintf(p, 60, L"%ls%ls %u slow-downs", any ? L" \x00B7 " : L"", fv->srcName[FSRC_SSD0 + i], fv->ssdTmt1Cnt[i] + fv->ssdTmt2Cnt[i]);
            StringCchCatW(st, ARRAYSIZE(st), p);
            any = 1;
            news += g_ssdNew[i];
        }
        if (!any) lstrcpyW(st, fv->nssd ? L"Reading the drives' heat counters\x2026" : L"No NVMe drives");
        else if (news) { wchar_t p[40]; swprintf(p, 40, L" \x00B7 %d new", news); StringCchCatW(st, ARRAYSIZE(st), p); }
        healthRow(x, y, L"Drive heat", st, !any ? NONE : news ? WARN : OK, 0);
        y += rh;
    }
    /* 6 hardware errors */
    {
        LONG w = g_wheaN30, t = g_tdrN30, d = g_stoN30, bt = g_bootN30;
        if (w < 0) lstrcpyW(st, L"Reading the Windows log\x2026");
        else if (!w && !t && d <= 0 && bt <= 0) lstrcpyW(st, L"None in the last 30 days");
        else {
            st[0] = 0;
            const LONG v[4] = { w, t, d, bt };
            static const wchar_t *const nm[4] = { L"hardware", L"driver reset", L"drive", L"bad restart" };
            for (int i = 0; i < 4; i++) if (v[i] > 0) { wchar_t p[50]; swprintf(p, 50, L"%ls%ld %ls", st[0] ? L" \x00B7 " : L"30 days: ", v[i], i == 3 && v[i] != 1 ? L"bad restarts" : i == 1 && v[i] != 1 ? L"driver resets" : nm[i]); StringCchCatW(st, ARRAYSIZE(st), p); }
        }
        healthRow(x, y, L"Windows log", st, w < 0 ? NONE : w > 0 || t > 0 || d > 0 || bt > 0 ? WARN : OK, 0);
        y += rh;
    }
    /* 7 sensors */
    {
        const FanView *fv = fanView();
        st[0] = 0;
        int bad = 0;
        for (int i = 0; i < FSRC_N; i++) if (fv->srcStuck[i]) { if (bad++) StringCchCatW(st, ARRAYSIZE(st), L", "); StringCchCatW(st, ARRAYSIZE(st), fv->srcName[i]); }
        if (bad) StringCchCatW(st, ARRAYSIZE(st), L": not moving, not trusted");
        else lstrcpyW(st, fv->ok ? L"All readings moving and in range" : L"Reading\x2026");
        healthRow(x, y, L"Sensors", st, !fv->ok ? NONE : bad ? WARN : OK, 0);
        y += rh;
    }
    /* 9 the drives' PCIe links (2.9.153) */
    {
        int bad = 0;
        st[0] = 0;
        if (!g_linksAt) lstrcpyW(st, L"Checking\x2026");
        else if (!g_links.n) lstrcpyW(st, L"No NVMe drives");
        else for (int i = 0; i < g_links.n; i++) {
            wchar_t p[96];
            const wchar_t *nm = g_links.l[i].name;
            swprintf(p, 96, L"%ls%.18ls x%d", i ? L" \x00B7 " : L"", nm, g_links.l[i].curW);
            if (g_links.l[i].degraded) {
                swprintf(p, 96, L"%ls%.18ls x%d (should be x%d)", i ? L" \x00B7 " : L"", nm, g_links.l[i].curW, g_links.l[i].expectW);
                bad = 1;
            }
            StringCchCatW(st, ARRAYSIZE(st), p);
        }
        healthRow(x, y, L"Drive links", st, !g_linksAt ? NONE : bad ? BAD : OK, 0);
        y += rh;
    }
    /* 8 Flux itself (2.9.144) */
    {
        if (g_self.at) swprintf(st, 160, L"%.0f MB RAM \x00B7 %.1f%% CPU \x00B7 %lu threads", g_self.mb, g_self.cpu, g_self.threads);
        else lstrcpyW(st, L"Measuring\x2026");
        healthRow(x, y, L"Flux itself", st, !g_self.at ? NONE : g_self.bad ? WARN : OK, 0);
        y += rh;
    }
    textWrap(L"Green fine, amber worth a look, red a fault, grey learning.",
             x + 16, y + 6, COLW - 32, 18, 11, T.faint);
    /* the full check, the sound, and "this is normal" after a change on purpose */
    {
        wchar_t step[80];
        int busy = faultCheckBusy(step, 80), cs = 0;
        const wchar_t *last = faultCheckLast(&cs);
        float by = y + 30, R0 = x + COLW;
        button(H_FCHECK, x, by, 104, 30, busy ? L"Stop" : L"Full check");
        button(H_FTEST, x + 112, by, 90, 30, L"Test sound");
        if (faultCanAccept()) button(H_FACCEPT, x + 210, by, 112, 30, L"This is normal");
        else text(L"Alarms", R0 - 84 - 110, by, 100, 30, 11.5f, 0, T.sub, 2);
        toggle(H_FSOUND, R0, by + 15, faultSoundOn());
        textWrap(busy ? step : last[0] ? last : L"Full check: every drive, CPU core and the memory, about a minute. Not while you play.",
                 x + 16, by + 37, COLW - 32, 34, 11, busy ? T.text : cs == FS_BAD ? C_RED : cs == FS_WARN ? C_AMBER : T.faint);
    }

    /* the log, newest first, with its reasoning */
    x = RCOL;
    float R = x + COLW - 16;
    sectionTitleSub(L"Log", L"newest first", x, SEC_Y);
    static const wchar_t *fl[2] = { L"All", L"Warnings" };
    seg(H_LOGFILT, R, SEC_Y + 12, 76, fl, 2, g_logFilt, 0x3);
    float bottom = g_winH - 18 - 60, ly = G_Y;
    fillRR(x, G_Y, COLW, bottom - G_Y, 12, T.group);
    ly += 10;
    int shown = 0;
    for (int k = g_logCount - 1; k >= 0; k--) {
        int i = (g_logHead + k) % LOG_N;
        if (g_logFilt && g_log[i].lvl == LG_INFO) continue;
        float tw = COLW - 32 - 62;
        int l1 = (int)(textW(g_log[i].s, 12, 0) / (tw - 8)) + 1, l2 = g_log[i].d[0] ? (int)(textW(g_log[i].d, 11, 0) / (tw - 20)) + 1 : 0;
        if (l1 > 3) l1 = 3;
        if (l2 > 8) l2 = 8;                              /* the reason in full (2.9.154) */
        float h = l1 * 17 + (l2 ? l2 * 17 + 4 : 0) + 10;
        if (ly + h > bottom - 8) break;
        if (shown) line(x + 16, ly - 5, R, ly - 5, 1, T.line);
        wchar_t tm[12];
        swprintf(tm, 12, L"%02d:%02d", g_log[i].t.wHour, g_log[i].t.wMinute);
        ARGB lc = g_log[i].lvl == LG_ERR ? C_RED : g_log[i].lvl == LG_WARN ? C_AMBER : T.faint;
        text(tm, x + 16, ly, 44, 17, 11, 0, T.faint, 0);
        fillRR(x + 56, ly + 5, 6, 6, 3, lc);
        textWrap(g_log[i].s, x + 70, ly, tw, l1 * 17 + 2, 12, g_log[i].lvl == LG_INFO ? T.sub : T.text);
        if (l2) textWrap(g_log[i].d, x + 70, ly + l1 * 17 + 3, tw, l2 * 17 + 2, 11, T.faint);
        ly += h + 6;
        shown++;
    }
    if (!shown) text(g_logFilt ? L"No warnings." : L"Nothing logged yet.", x, G_Y, COLW, 60, 12, 0, T.faint, 1);
    button(H_LOGFULL, R - 140, bottom + 10, 140, 30, L"Open full log");
    button(H_REPORT, R - 290, bottom + 10, 140, 30, L"Warranty report");
    button(H_LOGCLEAR, x + 16, bottom + 10, 72, 30, L"Clear");   /* 1.1.13 */
}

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

/* ---- hardware events (2.9.130): Windows' own records of hardware errors (WHEA-Logger: CPU, memory, PCIe) and of display
 * driver timeouts (Display 4101). A thread reads the System event log once a minute (wevtapi, loaded on demand) for
 * records newer than the last one seen; the first time, the last 30 days are counted once. */
#include <winevt.h>
/* 2.9.154: also the storage drivers, the file system, blue screens, unclean restarts and the firmware holding the CPU back;
 * the same event many times in a minute is one note with a count */
enum { EV_WHEA, EV_TDR, EV_DISK, EV_NTFS, EV_BUGCHECK, EV_UNCLEAN, EV_CPULIMIT };
typedef struct { int kind, id, n; wchar_t when[24]; wchar_t det[120]; int core, bank; } EvtNote;
static volatile LONG g_wheaN30 = -1;                 /* WHEA records in the last 30 days (-1: not read) */
static volatile LONG g_tdrN30 = -1;
/* <Data Name='X'>value</Data> */
static int evtData(const wchar_t *xml, const wchar_t *name, wchar_t *out, int n)
{
    wchar_t a[60];
    out[0] = 0;
    swprintf(a, 60, L"Name='%ls'>", name);
    const wchar_t *p = wcsstr(xml, a);
    if (!p) { swprintf(a, 60, L"Name=\"%ls\">", name); p = wcsstr(xml, a); }
    if (!p) return 0;
    p += wcslen(a);
    int i = 0;
    while (*p && *p != L'<' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return i > 0;
}
static int evtNum(const wchar_t *xml, const wchar_t *name) { wchar_t v[40]; return evtData(xml, name, v, 40) ? (int)wcstoul(v, NULL, 0) : -1; }
static int evtKind(const wchar_t *xml, int id)
{
    if (wcsstr(xml, L"WHEA-Logger")) return EV_WHEA;
    if (wcsstr(xml, L"Kernel-Processor-Power")) return EV_CPULIMIT;
    if (wcsstr(xml, L"WER-SystemErrorReporting")) return EV_BUGCHECK;
    if (id == 41) return EV_UNCLEAN;
    if (id == 4101) return EV_TDR;
    if (id == 55) return EV_NTFS;
    return EV_DISK;
}
static int evtTag(const wchar_t *xml, const wchar_t *tag, wchar_t *out, int n)
{
    wchar_t open[40];
    swprintf(open, 40, L"<%ls", tag);
    const wchar_t *p = wcsstr(xml, open);
    if (!p) return 0;
    p = wcschr(p, L'>');
    if (!p) return 0;
    p++;
    int i = 0;
    while (*p && *p != L'<' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return 1;
}
/* 2.9.141: a GPU tuning that takes the whole PC down (a freeze, a black screen, a reboot) leaves no driver reset behind,
 * so the next start would apply it again. While a tuning is applied and kept, GtLiveAt holds the time (every minute);
 * a clean exit clears it. At the next start, a Kernel-Power 41 (Windows: "the system rebooted without cleanly shutting
 * down") newer than that time means the PC went down with the tuning on: treated as a crash (no auto-apply). */
static void gtLiveSet(int on)
{
    static int was = -1;
    if (!on && was == 0) return;
    ULONGLONG ft = 0;
    if (on) GetSystemTimeAsFileTime((FILETIME *)&ft);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"GtLiveAt", 0, REG_QWORD, (const BYTE *)&ft, sizeof ft);
        RegCloseKey(k);
        was = on;
    }
}
static int gtWentDownLive(wchar_t *when, int n)
{
    ULONGLONG ft = 0;
    HKEY k; DWORD type, sz = sizeof ft;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    if (RegQueryValueExW(k, L"GtLiveAt", NULL, &type, (BYTE *)&ft, &sz) != ERROR_SUCCESS || type != REG_QWORD) ft = 0;
    RegCloseKey(k);
    if (!ft) return 0;
    SYSTEMTIME st;
    if (!FileTimeToSystemTime((FILETIME *)&ft, &st)) return 0;
    HMODULE m = LoadLibraryExW(L"wevtapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return 0;
    EVT_HANDLE (WINAPI *q)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD) = (void *)GetProcAddress(m, "EvtQuery");
    BOOL (WINAPI *nx)(EVT_HANDLE, DWORD, EVT_HANDLE *, DWORD, DWORD, PDWORD) = (void *)GetProcAddress(m, "EvtNext");
    BOOL (WINAPI *cl)(EVT_HANDLE) = (void *)GetProcAddress(m, "EvtClose");
    int found = 0;
    if (q && nx && cl) {
        wchar_t qq[300];
        swprintf(qq, 300, L"*[System[Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41 and "
                          L"TimeCreated[@SystemTime>='%04d-%02d-%02dT%02d:%02d:%02d.000Z']]]",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
        if (r) {
            EVT_HANDLE ev[1]; DWORD got = 0;
            if (nx(r, 1, ev, 2000, 0, &got) && got) { found = 1; cl(ev[0]); }
            cl(r);
        }
    }
    FreeLibrary(m);
    SYSTEMTIME lt;
    if (found && SystemTimeToTzSpecificLocalTime(NULL, &st, &lt)) swprintf(when, n, L"%02d/%02d %02d:%02d", lt.wDay, lt.wMonth, lt.wHour, lt.wMinute);
    return found;
}

/* ---- 2.9.153 drive-link watch. Every NVMe drive's PCIe link, every minute: a drive running on fewer lanes than it and its
 * slot can do (x2 instead of x4: half the speed, and the first sign of a bad M.2 slot), or a drive that has gone, sounds an
 * alarm, shows a notification and goes to the log with the reason. It happened: the first B850-I's M.2_1 ran a Corsair at x2
 * for weeks and then stopped seeing drives at all, and nothing said so. */
static DWORD WINAPI linkThread(LPVOID unused)
{
    (void)unused;
    Sleep(20000);                         /* after start-up: drives and Windows settled */
    for (;;) {
        LinkScan *s = (LinkScan *)calloc(1, sizeof *s);
        if (s) {
            s->n = pciNvmeLinks(s->l, 8);
            int low = 0;
            for (int i = 0; i < s->n; i++) if (s->l[i].degraded || s->l[i].slow) low = 1;
            if (low) { Sleep(5000); s->n = pciNvmeLinks(s->l, 8); }      /* never on one reading (2.9.154) */
            if (s->n < 0 || !PostMessageW(g_hwnd, WM_X_LINK, 0, (LPARAM)s)) free(s);
        }
        Sleep(60000);
    }
    return 0;
}
/* a drive's fault also gets a window that stays until it is closed (2.9.158): only drives do. On its own thread, on top, and
 * without taking the keyboard from a game */
static volatile LONG g_popN;
static DWORD WINAPI popThread(LPVOID p)
{
    wchar_t *t = p;                                      /* title, then text */
    MessageBoxW(NULL, t + 100, t, MB_OK | MB_ICONWARNING | MB_TOPMOST);
    free(t);
    InterlockedDecrement(&g_popN);
    return 0;
}
static void drivePopup(const wchar_t *title, const wchar_t *msg)
{
    if (g_popN >= 4) return;
    wchar_t *t = calloc(900, sizeof(wchar_t));
    if (!t) return;
    int slot = wcsstr(title, L"lanes") || wcsstr(title, L"gone") || wcsstr(title, L"slower") || wcsstr(title, L"disappeared");
    SYSTEMTIME n;
    GetLocalTime(&n);
    swprintf(t, 100, L"Flux: %ls", title);
    swprintf(t + 100, 800, L"%ls\n\n%ls\n\n%02d/%02d/%04d %02d:%02d", msg,
             slot ? L"What to do: save your work. At the next start open the BIOS and check that the drive is listed and that its M.2 slot's Link Mode is still set by hand "
                    L"(Gen4 for a Gen4 drive): a BIOS update or reset puts it back to Auto. If it is set and this comes again, write to the shop: the Warranty report in Logs has the dates."
                  : L"What to do: back up what matters from this drive first. Logs says why this was reported.",
             n.wDay, n.wMonth, n.wYear, n.wHour, n.wMinute);
    InterlockedIncrement(&g_popN);
    HANDLE h = CreateThread(NULL, 0, popThread, t, 0, NULL);
    if (h) CloseHandle(h); else { InterlockedDecrement(&g_popN); free(t); }
}
/* a fault: the sound (faults.c), a notification with its text, the amber Logs tab. sev 1 soft, 2 the alarm */
static ULONGLONG g_gpuResetAt;                           /* 1.1.22: when the last GPU driver reset was seen (any source) */
static void faultAlarm(int sev, const wchar_t *title, const wchar_t *msg)
{
    int drive = !wcsncmp(title, L"A drive", 7) || !wcsncmp(title, L"A volume", 8);
    if (drive) faultSoundDrive();
    faultSound(sev, 0);
    if (drive) drivePopup(title, msg);
    repEvent(sev, title, msg);                           /* the history for the warranty report (2.9.156) */
    if (g_trayOk) {
        g_nid.uFlags = NIF_INFO;
        swprintf(g_nid.szInfoTitle, ARRAYSIZE(g_nid.szInfoTitle), L"Flux: %ls", title);
        StringCchCopyW(g_nid.szInfo, ARRAYSIZE(g_nid.szInfo), msg);
        g_nid.dwInfoFlags = (sev >= 2 ? NIIF_ERROR : NIIF_WARNING) | NIIF_NOSOUND;   /* Flux makes its own sound */
        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    }
    g_hotAlert = 1;
    regSet(L"HotAlertOn", 1);
}
static void faultRaise(int sev, const wchar_t *title, const wchar_t *msg, const wchar_t *why)      /* from faults.c, on the UI thread */
{
    logWhy(sev >= 2 ? LG_ERR : sev == 1 ? LG_WARN : LG_INFO, why, L"%ls", msg);
    if (sev >= 1) faultAlarm(sev, title, msg);
}
static const wchar_t *genName(int s)
{
    static const wchar_t *g[] = { L"?", L"Gen1", L"Gen2", L"Gen3", L"Gen4", L"Gen5", L"Gen6" };
    return s >= 1 && s <= 6 ? g[s] : g[0];
}
static void linkScanDone(LinkScan *s)
{
    static struct { wchar_t inst[200]; int w, s; } told[8];   /* a degraded drive alarms once per run; by its controller (2.9.154) */
    static int first = 1;
    /* a drive that was here last time and isn't now: by name, kept between runs */
    wchar_t now[600] = L"", seen[600] = L"";
    for (int i = 0; i < s->n; i++) { StringCchCatW(now, ARRAYSIZE(now), s->l[i].name); StringCchCatW(now, ARRAYSIZE(now), L"|"); }
    {
        HKEY k; DWORD type, sz = sizeof seen - sizeof(wchar_t);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"NvmeSeen", NULL, &type, (BYTE *)seen, &sz) != ERROR_SUCCESS || type != REG_SZ) seen[0] = 0;
            seen[ARRAYSIZE(seen) - 1] = 0;
            RegCloseKey(k);
        }
    }
    const wchar_t *prev = first ? seen : NULL;
    static wchar_t last[600];
    if (!first) prev = last;
    if (prev && prev[0]) {
        const wchar_t *p = prev;
        while (*p) {
            const wchar_t *e = wcschr(p, L'|');
            if (!e) break;
            wchar_t nm[100];
            int len = (int)(e - p) < 99 ? (int)(e - p) : 99;
            memcpy(nm, p, len * sizeof(wchar_t)); nm[len] = 0;
            int found = 0;
            for (int i = 0; i < s->n; i++) if (!lstrcmpW(s->l[i].name, nm)) found = 1;
            if (!found && nm[0]) {
                wchar_t m[200];
                swprintf(m, 200, L"%ls is no longer seen by Windows. A drive that drops out is a loose M.2 slot or a failing drive.", nm);
                faultAlarm(2, L"A drive has gone", m);
                logWhy(LG_ERR, L"Why: this drive was there before and Windows no longer lists it. If you didn't remove it, the M.2 slot is losing "
                               L"contact or the drive is failing: save your work, and check it in the BIOS at the next start.",
                       first ? L"Drive missing since last start: %ls" : L"Drive dropped out: %ls", nm);
            }
            p = e + 1;
        }
    }
    StringCchCopyW(last, ARRAYSIZE(last), now);
    if (lstrcmpW(seen, now)) regSetStr(L"NvmeSeen", now);
    for (int i = 0; i < s->n && i < (int)ARRAYSIZE(s->l); i++) {
        PciLink *l = &s->l[i];
        repLink(l);
        int k = 0;
        while (k < 7 && told[k].inst[0] && lstrcmpiW(told[k].inst, l->inst)) k++;
        if (lstrcmpiW(told[k].inst, l->inst)) { memset(&told[k], 0, sizeof told[k]); lstrcpynW(told[k].inst, l->inst, 200); }
        if (l->slow && !told[k].s) {
            told[k].s = 1;
            int es = l->portS < l->maxS ? l->portS : l->maxS;
            wchar_t m[200];
            swprintf(m, 200, L"%ls runs at PCIe %ls; drive and slot can both do %ls.", l->name, genName(l->curS), genName(es));
            faultAlarm(1, L"A drive's link is slower", m);
            logWhy(LG_WARN, L"Why: the link fell back to a slower generation. Either the slot's Link Mode is set lower in the BIOS, or the signal is too weak for the full speed: "
                            L"a drive that isn't fully in, dirt on the contacts, or a slot that is failing.",
                   L"%ls: PCIe %ls, should be %ls", l->name, genName(l->curS), genName(es));
        } else if (!l->slow) told[k].s = 0;
        if (l->degraded && !told[k].w) {
            told[k].w = 1;
            wchar_t m[200];
            swprintf(m, 200, L"%ls runs on PCIe %ls x%d; it should be x%d. Half the lanes: half the speed, and often a bad M.2 slot.",
                     l->name, genName(l->curS), l->curW, l->expectW);
            faultAlarm(2, L"A drive is on fewer PCIe lanes", m);
            logWhy(LG_ERR, L"Why: an NVMe drive and its slot can do more lanes than they are using. It is how the first B850-I's M.2_1 failed: "
                           L"x2 for weeks, then no drive at all. Reseat the drive once, carefully; if it stays below, the slot (or the drive) is faulty.",
                   L"%ls: PCIe link x%d (%ls), should be x%d (%ls)", l->name, l->curW, genName(l->curS), l->expectW, genName(l->maxS));
        } else if (!l->degraded && told[k].w) {
            told[k].w = 0;
            logAdd(LG_INFO, L"%ls: PCIe link back to x%d", l->name, l->curW);
        }
        wchar_t slot[24] = L"";                          /* not every board tells what the slot can do */
        if (l->portW > 0) swprintf(slot, 24, L", slot x%d", l->portW);
        if (first) logAdd(LG_INFO, L"Drive link: %ls PCIe %ls x%d (can do %ls x%d%ls)", l->name, genName(l->curS), l->curW,
                          genName(l->maxS), l->maxW, slot);
    }
    first = 0;
    g_links = *s;
    g_linksAt = 1;
}

static DWORD WINAPI evtThread(LPVOID unused)
{
    (void)unused;
    HMODULE m = LoadLibraryExW(L"wevtapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) return 0;
    EVT_HANDLE (WINAPI *q)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD) = (void *)GetProcAddress(m, "EvtQuery");
    BOOL (WINAPI *nx)(EVT_HANDLE, DWORD, EVT_HANDLE *, DWORD, DWORD, PDWORD) = (void *)GetProcAddress(m, "EvtNext");
    BOOL (WINAPI *rd)(EVT_HANDLE, EVT_HANDLE, DWORD, DWORD, PVOID, PDWORD, PDWORD) = (void *)GetProcAddress(m, "EvtRender");
    BOOL (WINAPI *cl)(EVT_HANDLE) = (void *)GetProcAddress(m, "EvtClose");
    if (!q || !nx || !rd || !cl) return 0;
    /* Level 1-3: critical, error, warning (WHEA also logs that it started) */
    static const wchar_t *kSel = L"(Level=1 or Level=2 or Level=3) and (Provider[@Name='Microsoft-Windows-WHEA-Logger'] or (Provider[@Name='Display'] and EventID=4101) or "
        L"(Provider[@Name='disk'] and (EventID=7 or EventID=11 or EventID=51 or EventID=52 or EventID=153 or EventID=157)) or "
        L"((Provider[@Name='stornvme'] or Provider[@Name='storahci']) and (EventID=11 or EventID=129)) or "
        L"((Provider[@Name='Ntfs'] or Provider[@Name='Microsoft-Windows-Ntfs']) and EventID=55) or "
        L"(Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting'] and EventID=1001) or "
        L"(Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41) or "
        L"(Provider[@Name='Microsoft-Windows-Kernel-Processor-Power'] and EventID=37))";
    Sleep(20000);                                        /* not during start-up */
    ULONGLONG last = 0;
    {
        HKEY k; DWORD type, sz = sizeof last;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"EvtLastRec", NULL, &type, (BYTE *)&last, &sz) != ERROR_SUCCESS || type != REG_QWORD) last = 0;
            RegCloseKey(k);
        }
    }
    static wchar_t xml[16384];
    for (;;) {
        /* the last 30 days, counted again every hour (for the Logs page) */
        static ULONGLONG countAt;
        if (InterlockedExchange(&g_evtRecount, 0)) countAt = 0;
        if (!countAt || GetTickCount64() - countAt > 3600000) {
            countAt = GetTickCount64();
            static wchar_t qq[1600];
            LONG nw = 0, nt = 0, ns = 0, nb = 0;
            ULONGLONG clr = 0;                           /* 1.1.13: after Logs > Clear only what came later counts */
            {
                HKEY k; DWORD type, sz = sizeof clr;
                if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
                    if (RegQueryValueExW(k, L"EvtClearedAt", NULL, &type, (BYTE *)&clr, &sz) != ERROR_SUCCESS || type != REG_QWORD) clr = 0;
                    RegCloseKey(k);
                }
            }
            if (clr) {
                FILETIME ft; SYSTEMTIME s;
                ft.dwLowDateTime = (DWORD)clr; ft.dwHighDateTime = (DWORD)(clr >> 32);
                FileTimeToSystemTime(&ft, &s);
                swprintf(qq, 1600, L"*[System[%ls and TimeCreated[timediff(@SystemTime) <= 2592000000] and TimeCreated[@SystemTime >= '%04d-%02d-%02dT%02d:%02d:%02d.000Z']]]",
                         kSel, s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
            } else swprintf(qq, 1600, L"*[System[%ls and TimeCreated[timediff(@SystemTime) <= 2592000000]]]", kSel);
            EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
            if (r) {
                EVT_HANDLE ev[16]; DWORD got = 0;
                while (nx(r, 16, ev, 2000, 0, &got) && got) {
                    for (DWORD i = 0; i < got; i++) {
                        DWORD used = 0, props = 0;
                        if (rd(NULL, ev[i], EvtRenderEventXml, sizeof xml, xml, &used, &props)) {
                            wchar_t id[16] = L"";
                            evtTag(xml, L"EventID", id, 16);
                            switch (evtKind(xml, _wtoi(id))) {
                            case EV_WHEA: nw++; break; case EV_TDR: nt++; break;
                            case EV_DISK: case EV_NTFS: ns++; break; case EV_BUGCHECK: case EV_UNCLEAN: nb++; break;
                            }
                        }
                        cl(ev[i]);
                    }
                }
                cl(r);
                InterlockedExchange(&g_wheaN30, nw);
                InterlockedExchange(&g_tdrN30, nt);
                InterlockedExchange(&g_stoN30, ns);
                InterlockedExchange(&g_bootN30, nb);
            }
        }
        /* new records since the last one seen */
        static wchar_t qq[1600];
        if (last) swprintf(qq, 1600, L"*[System[%ls and EventRecordID > %llu]]", kSel, (unsigned long long)last);
        else swprintf(qq, 1600, L"*[System[%ls]]", kSel);
        EvtNote *pend[24];
        int np = 0;
        EVT_HANDLE r = q(NULL, L"System", qq, EvtQueryChannelPath);
        ULONGLONG maxRec = last;
        int first = last == 0;
        if (r) {
            EVT_HANDLE ev[16]; DWORD got = 0;
            while (nx(r, 16, ev, 2000, 0, &got) && got) {
                for (DWORD i = 0; i < got; i++) {
                    DWORD used = 0, props = 0;
                    if (rd(NULL, ev[i], EvtRenderEventXml, sizeof xml, xml, &used, &props)) {
                        wchar_t id[16] = L"", rec[32] = L"", tm[40] = L"";
                        evtTag(xml, L"EventID", id, 16);
                        evtTag(xml, L"EventRecordID", rec, 32);
                        const wchar_t *tp = wcsstr(xml, L"SystemTime='");
                        if (!tp) tp = wcsstr(xml, L"SystemTime=\"");
                        if (tp) { lstrcpynW(tm, tp + 12, 20); }
                        ULONGLONG rn = _wcstoui64(rec, NULL, 10);
                        if (rn > maxRec) maxRec = rn;
                        if (!first && rn > last) {           /* the first run only learns where the log is */
                            EvtNote t;
                            memset(&t, 0, sizeof t);
                            t.id = _wtoi(id);
                            t.kind = evtKind(xml, t.id);
                            t.n = 1; t.core = t.bank = -1;
                            lstrcpynW(t.when, tm, 24);
                            if (t.kind == EV_WHEA) {
                                int apic = evtNum(xml, L"ApicId"), bus = evtNum(xml, L"Bus");
                                t.bank = evtNum(xml, L"MCABank");
                                if (t.id != 17 && apic >= 0) t.core = apic;
                                if (bus >= 0) {
                                    int sb = evtNum(xml, L"SecondaryBus");
                                    if (!pciBehind(bus, evtNum(xml, L"Device"), evtNum(xml, L"Function"), t.det, 120) && sb > 0) pciBehind(sb, 0, 0, t.det, 120);
                                }
                            } else if (t.kind == EV_BUGCHECK) evtData(xml, L"param1", t.det, 120);
                            else if (t.kind == EV_UNCLEAN) { int c = evtNum(xml, L"BugcheckCode"); if (c > 0) swprintf(t.det, 120, L"0x%X", c); }
                            else if (t.kind == EV_DISK) {                /* the first data: \Device\Harddisk1\DR1 */
                                const wchar_t *hd = wcsstr(xml, L"Harddisk");
                                if (hd) { int dn = _wtoi(hd + 8); swprintf(t.det, 120, L"disk %d", dn); }
                                else if (wcsstr(xml, L"stornvme")) lstrcpyW(t.det, L"an NVMe drive");
                            }
                            int k = 0;
                            while (k < np && !(pend[k]->kind == t.kind && pend[k]->id == t.id && pend[k]->core == t.core && !lstrcmpW(pend[k]->det, t.det))) k++;
                            if (k < np) { pend[k]->n++; lstrcpyW(pend[k]->when, t.when); }
                            else if (np < 24) { pend[np] = (EvtNote *)malloc(sizeof t); if (pend[np]) *pend[np++] = t; }
                        }
                    }
                    cl(ev[i]);
                }
            }
            cl(r);
        }
        for (int k = 0; k < np; k++) if (!PostMessageW(g_hwnd, WM_X_EVT, 0, (LPARAM)pend[k])) free(pend[k]);
        if (maxRec != last) {
            last = maxRec;
            HKEY k;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
                RegSetValueExW(k, L"EvtLastRec", 0, REG_QWORD, (const BYTE *)&last, sizeof last);
                RegCloseKey(k);
            }
        }
        Sleep(60000);
    }
}
static void tlCrash(void);
static void evtNote(EvtNote *e)                       /* on the UI thread */
{
    wchar_t m[240], tms[24] = L"", at[24], c[60] = L"";
    const wchar_t *why, *title;
    int sev = 1, row = -1;
    {   /* the event's own time, in local time */
        SYSTEMTIME u, l;
        memset(&u, 0, sizeof u);
        int y, mo, d, h, mi, sc;
        lstrcpyW(at, e->when);
        if (swscanf(e->when, L"%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) == 6) {
            u.wYear = (WORD)y; u.wMonth = (WORD)mo; u.wDay = (WORD)d; u.wHour = (WORD)h; u.wMinute = (WORD)mi; u.wSecond = (WORD)sc;
            if (SystemTimeToTzSpecificLocalTime(NULL, &u, &l)) swprintf(at, 24, L"%02d/%02d %02d:%02d", l.wDay, l.wMonth, l.wHour, l.wMinute);
        }
    }
    if (e->n > 1) swprintf(tms, 24, L" \x00D7%d", e->n);
    switch (e->kind) {
    case EV_TDR:
        row = FR_GPU; title = L"The display driver was reset";
        why = L"Why: Windows restarts the display driver when the GPU stops answering for ~2 s (a TDR). With an undervolt this is the classic sign "
              L"of too little voltage; it can also be the game or the driver. It counts as a crash for the tuning in use.";
        swprintf(m, 240, L"The display driver stopped responding and was recovered%ls (%ls)", tms, at);
        break;
    case EV_DISK:
        row = FR_DRIVE;
        sev = e->id == 7 || e->id == 52 || e->id == 157 ? 2 : 1;
        title = e->id == 157 ? L"A drive disappeared" : L"A drive had a problem";
        why = e->id == 7 ? L"Why: Windows found a bad block. Back up what matters now, then look at the drive's health on this page."
            : e->id == 52 ? L"Why: the drive itself predicts that it will fail. Back up now and replace it."
            : e->id == 157 ? L"Why: Windows lost the drive while running. For an M.2 drive: the slot or its contact, or the drive. For a USB drive: the cable."
            : e->id == 129 ? L"Why: the drive did not answer in time and Windows reset it (a short freeze). Once is little; repeated ones point at the drive, its slot, its firmware or an unstable CPU / memory setting."
            : L"Why: a read or write had to be repeated or failed. Repeated ones point at the drive, its slot or cable.";
        swprintf(m, 240, L"Windows: %ls on %ls%ls (event %d, %ls)", e->id == 7 ? L"a bad block" : e->id == 52 ? L"a failure predicted" : e->id == 157 ? L"the drive was removed without warning" :
                 e->id == 129 ? L"the drive had to be reset" : L"a read / write problem", e->det[0] ? e->det : L"a drive", tms, e->id, at);
        break;
    case EV_NTFS:
        row = FR_DRIVE; sev = 2; title = L"A volume is damaged";
        why = L"Why: the file system's own structure doesn't add up: after a hard power-off, or a drive or memory that returns wrong data. Run: chkdsk C: /scan (the letter of the volume), and check the memory with the full check.";
        swprintf(m, 240, L"Windows: the file system on a volume is damaged%ls (event 55, %ls)", tms, at);
        break;
    case EV_BUGCHECK:
        title = L"There was a blue screen";
        why = L"Why: Windows stopped itself to protect the data. The first number is the kind: 0x124 is hardware (CPU, voltage), 0x1A / 0x50 often memory, 0x116 / 0x119 the graphics card or its driver.";
        swprintf(m, 240, L"Blue screen%ls: %.60ls (%ls)", tms, e->det[0] ? e->det : L"code unknown", at);
        break;
    case EV_UNCLEAN:
        title = L"The PC went down without shutting down";
        why = L"Why: a power cut, the reset or power button, a freeze, or a protection that switched the PC off (heat, power supply). If you didn't do it, look at what ran then: load on the GPU points at power, idle at the CPU's undervolt.";
        swprintf(m, 240, L"The PC restarted without shutting down%ls%ls%ls (%ls)", tms, e->det[0] ? L", blue screen " : L"", e->det, at);
        break;
    case EV_CPULIMIT:
        row = FR_CPU; title = L"The CPU is being held back";
        why = L"Why: the board's firmware limits the CPU's speed: heat (its own or the voltage regulators'), a power limit, or a BIOS setting.";
        swprintf(m, 240, L"The board's firmware limited the CPU's speed%ls (%ls)", tms, at);
        break;
    default: {
        int mem = e->id == 47 || e->bank >= 19;          /* memory controller banks sit high on Ryzen; 47 is memory by itself */
        int pci = e->id == 17 || e->det[0];
        int cpu = !pci && !mem;
        row = pci ? FR_SYS : mem ? FR_MEM : FR_CPU;
        if (pci && wcsstr(e->det, L"Radeon")) row = FR_GPU;
        if (pci && wcsstr(e->det, L"GeForce")) row = FR_GPU;
        sev = e->id == 18 || e->id == 20 ? 2 : 1;
        title = pci ? L"A PCIe error was corrected" : mem ? L"A memory error" : L"A CPU error";
        if (pci && sev == 2) title = L"A PCIe error";
        if (cpu && e->core >= 0) {                        /* APIC ids: two per core with SMT on */
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            const TcView *tv = tcView();
            int smt = tv->cpu.ncores > 0 && (int)si.dwNumberOfProcessors > tv->cpu.ncores ? 2 : tv->cpu.ncores > 0 ? 1 : 2;
            swprintf(c, 60, L" on core %d", e->core / smt);
        }
        why = pci ? L"Why: the PCIe link had to repeat data. Once is harmless; many point at a riser, a card or drive that isn't fully seated, or a link speed (Gen 5 / 4) the slot can't hold."
            : mem ? L"Why: a wrong bit in memory. The early sign of a memory profile (EXPO) that is a little too tight, before any crash."
            : L"Why: the core reported a wrong result to Windows. With Curve Optimizer on, that core's value is probably too low: raise it by 5. At stock settings, look at the memory profile first.";
        swprintf(m, 240, L"Hardware: %ls %ls%ls%ls%ls%ls (WHEA %d, %ls)", sev == 2 ? L"a fatal" : L"a corrected", pci ? L"PCIe error" : mem ? L"memory error" : L"CPU error", c,
                 e->det[0] ? L", " : L"", e->det, tms, e->id, at);
        InterlockedExchangeAdd(&g_wheaN30, e->n);
        break;
    }
    }
    faultEvent(row, e->n);
    /* a flood of the same corrected error: the sound once every ten minutes, the log every time */
    static ULONGLONG lastAt[8]; static int lastId[8];
    ULONGLONG now = GetTickCount64();
    int k = e->kind & 7, quiet = sev < 2 && lastAt[k] && lastId[k] == e->id && now - lastAt[k] < 600000;
    logWhy(sev >= 2 ? LG_ERR : LG_WARN, why, L"%ls", m);
    if (!quiet) { faultAlarm(sev, title, m); lastAt[k] = now; lastId[k] = e->id; }
    if (e->kind == EV_TDR) { tlCrash(); g_gpuResetAt = GetTickCount64(); }
}

/* what the fault watch looks at, once a second (2.9.154) */
static FaultFeed g_feed;
static void faultFeedTick(void)
{
#define f g_feed
    const FanView *fv = fanView();
    memset(&f, 0, sizeof f);
    f.cpu = !isnan(g_st.cpu) ? g_st.cpu : fv->ok ? fv->src[FSRC_CPU] : NAN;
    f.gpuOk = fv->ok && fv->gpuOk;
    f.gUse = f.gPow = f.gClk = f.gLanes = f.gThrT = -1;
    f.gHot = f.gMem = NAN;
    f.hub = g_st.state == LK_OK ? 1 : -1;
    static int hubSeen;
    if (g_st.state == LK_OK) hubSeen = 1;
    else if (hubSeen && (g_st.state == LK_ERROR || g_st.state == LK_NOTFOUND)) f.hub = 0;
#define FADD(nm, r, p, pu) do { if (f.nfan < 16) { FaultFan *q = &f.fan[f.nfan++]; lstrcpynW(q->name, nm, 40); q->rpm = r; q->pct = p; q->pump = pu; } } while (0)
    if (g_st.state == LK_OK) for (int i = 0; i < g_st.ndev; i++) {
        const LkDev *d = &g_st.dev[i];
        wchar_t nm[40];
        if (!d->hasSpeed) continue;
        if (d->isPump) swprintf(nm, 40, L"Pump"); else swprintf(nm, 40, L"%.28ls (hub %d)", d->name, d->channel);
        FADD(nm, d->rpm, d->pct, d->isPump);
    }
    if (fv->ok && GetTickCount64() - fv->at < 5000) {
        for (int i = 0; i < fv->nch && i < FAN_MAXCH; i++) {
            wchar_t nm[40];
            swprintf(nm, 40, L"%.30ls", fv->ch[i].name[0] ? fv->ch[i].name : L"Board fan");
            FADD(nm, fv->ch[i].rpm, fv->ch[i].pwm >= 0 ? (int)lroundf(fv->ch[i].pwm / 2.55f) : -1, 0);
        }
        if (f.gpuOk) FADD(L"GPU fans", fv->gRpm, fv->gPct, 0);
        f.gUse = fv->gUse; f.gPow = fv->gPow; f.gClk = fv->gClk; f.gLanes = fv->gLanes; f.gThrT = fv->gThrT;
        f.gHot = fv->gHot; f.gMem = fv->gMem;
        f.nssd = fv->nssd < 4 ? fv->nssd : 4;
        for (int i = 0; i < f.nssd; i++) {
            FaultSsd *d = &f.ssd[i];
            lstrcpynW(d->name, fv->srcSub[FSRC_SSD0 + i][0] ? fv->srcSub[FSRC_SSD0 + i] : fv->srcName[FSRC_SSD0 + i], 48);
            d->ok = fv->ssdHealth[i]; d->crit = fv->ssdCritWarn[i];
            d->spare = fv->ssdSpare[i]; d->spareMin = fv->ssdSpareMin[i]; d->used = fv->ssdUsed[i]; d->media = fv->ssdMedia[i];
        }
    }
#undef FADD
    faultTick(&f);
#undef f
}

/* the warranty report (2.9.156): one page in Documents, opened in the browser */
static void reportMake(void)
{
    static RepData d;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    int cs = 0;
    SYSTEMTIME t;
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    memset(&d, 0, sizeof d);
    d.nlink = pciNvmeLinks(d.link, 8);
    if (d.nlink < 0) { d.nlink = g_links.n > 0 ? g_links.n : 0; memcpy(d.link, g_links.l, sizeof d.link); }
    for (int i = 0; i < d.nlink; i++) repLink(&d.link[i]);
    d.feed = g_feed;
    d.whea = g_wheaN30; d.tdr = g_tdrN30; d.storage = g_stoN30; d.boots = g_bootN30;
    d.check = faultCheckLast(&cs);
    d.version = VSHOW(PANEL_VERSION);
    GetLocalTime(&t);
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, dir))) dir[0] = 0;
    swprintf(path, MAX_PATH, L"%ls\\Flux report %04d-%02d-%02d %02d%02d.html", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    int ok = dir[0] && repWrite(path, &d);
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
    if (!ok) { logAdd(LG_WARN, L"The warranty report couldn't be written to Documents"); redraw(); return; }
    logWhy(LG_INFO, L"Why: it holds the parts with their serial numbers, the drives' PCIe links over time, their health and every fault recorded, for the shop or the maker. Ctrl+P in the browser saves it as PDF.",
           L"Warranty report saved in Documents: %ls", wcsrchr(path, L'\\') + 1);
    /* through Explorer, so the browser doesn't run with Flux's administrator rights */
    wchar_t ex[MAX_PATH], cmd[2 * MAX_PATH + 8];
    GetWindowsDirectoryW(ex, MAX_PATH - 14);
    lstrcatW(ex, L"\\explorer.exe");
    swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" \"%ls\"", ex, path);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(ex, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    redraw();
}

/* ---- SSD heat (2.9.130): each NVMe drive counts by itself how often and how long it slowed down from heat. Panel keeps
 * the counts it last saw per drive; new ones while you use the PC are reported with the temperature then. */
typedef struct { unsigned t1c, t2c, t1s, t2s, wm, cm; } SsdSeen;
static int g_ssdNew[4];                              /* throttle events seen since Panel started, per drive */
static void ssdWatch(void)
{
    const FanView *fv = fanView();
    if (!fv->ok) return;
    for (int i = 0; i < fv->nssd && i < 4; i++) {
        if (!fv->ssdHealth[i]) continue;
        wchar_t key[80];
        swprintf(key, 80, L"Ssd_%ls", fv->srcSub[FSRC_SSD0 + i]);
        SsdSeen now = { fv->ssdTmt1Cnt[i], fv->ssdTmt2Cnt[i], fv->ssdTmt1S[i], fv->ssdTmt2S[i], fv->ssdWarnMin[i], fv->ssdCritMin[i] }, was;
        HKEY k; DWORD type, sz = sizeof was; int have = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            have = RegQueryValueExW(k, key, NULL, &type, (BYTE *)&was, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof was;
            RegCloseKey(k);
        }
        if (have && !memcmp(&was, &now, sizeof now)) continue;
        const wchar_t *nm = fv->srcName[FSRC_SSD0 + i];
        float t = fv->srcShow[FSRC_SSD0 + i] ? fv->srcHold[FSRC_SSD0 + i] : NAN;
        if (!have) {
            if (now.t1c || now.t2c || now.wm || now.cm)
                logWhy(LG_INFO, L"Why: these are the drive's own counters since it was made, read once now so that from here on only new slow-downs are reported.",
                       L"%ls %ls: in its life it slowed itself down from heat %u + %u times (%u s light, %u s heavy); %u min above its warning temperature",
                       nm, fv->srcSub[FSRC_SSD0 + i], now.t1c, now.t2c, now.t1s, now.t2s, now.wm);
        } else if (now.t1c > was.t1c || now.t2c > was.t2c || now.wm > was.wm || now.cm > was.cm) {
            unsigned d1 = now.t1c - was.t1c, d2 = now.t2c - was.t2c, ds = (now.t1s - was.t1s) + (now.t2s - was.t2s);
            wchar_t ts[16];
            if (!isnan(t)) swprintf(ts, 16, L"%.0f\x00B0", t); else lstrcpyW(ts, L"?");
            g_ssdNew[i] += (int)(d1 + d2);
            logWhy(d2 || now.cm > was.cm ? LG_WARN : LG_WARN,
                   L"Why: an NVMe drive slows its own reads and writes when it gets too hot, to protect itself. In a mini-ITX case the drive on the back of the board "
                   L"gets almost no air. Short light slow-downs during big copies or game installs are normal; heavy ones or many while playing are worth a heatsink or a thermal pad to the case.",
                   L"%ls %ls slowed itself down from heat: %u light + %u heavy, %u s in all (now %ls)", nm, fv->srcSub[FSRC_SSD0 + i], d1, d2, ds, ts);
            if (d2 || d1 >= 3) { g_hotAlert = 1; regSet(L"HotAlertOn", 1); }
        }
        if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
            RegSetValueExW(k, key, 0, REG_BINARY, (const BYTE *)&now, sizeof now);
            RegCloseKey(k);
        }
    }
}

/* ---- stuck sensors (2.9.130): the fan loop stops believing a reading that has not moved while everything around it did */
static void sensorWatch(void)
{
    const FanView *fv = fanView();
    static int was[FSRC_N];
    if (!fv->ok) return;
    for (int i = 0; i < FSRC_N; i++) {
        if (fv->srcStuck[i] == was[i]) continue;
        was[i] = fv->srcStuck[i];
        const wchar_t *nm = fv->srcName[i][0] ? fv->srcName[i] : L"A sensor";
        int follow = 0;                                  /* 1.1.14: does a fan curve follow it? if none, it is only a note */
        for (int t = 0; t < FAN_NT; t++) {
            const FanCurve *c = &g_fcfg.c[t];
            if (c->mix == FMIX_ONE ? c->src == i : (c->mask >> i & 1)) follow = 1;
        }
        if (fv->srcStuck[i] && !follow) {
            logWhy(LG_INFO, L"Why: a real temperature always moves a little. No fan follows this reading, so nothing changes; Flux only notes it.",
                   L"%ls: its reading hasn't moved for a while (no fan follows it)", nm);
        } else if (fv->srcStuck[i]) {
            logWhy(LG_WARN, L"Why: a real temperature always moves a little, and the readings around it moved. A frozen value can be a sensor or driver that stopped updating; "
                            L"trusting it could leave the fans slow while things heat up, so the curves that follow it run at full speed until it moves again.",
                   L"%ls: its reading has not changed for a long time: not trusted (the fans following it run safe)", nm);
            g_hotAlert = 1; regSet(L"HotAlertOn", 1);
        } else logAdd(LG_INFO, L"%ls: its reading moves again: trusted again", nm);
    }
}

/* ---- 1.1.22: "the screen lost signal" vs "the GPU crashed". Every 5 s the active monitors (their names, as Windows gets
 * them from the monitor) are compared with the last list. A monitor that goes is judged a minute later, when every sign
 * of a GPU driver reset has had time to arrive (Flux's own GPU tuning seeing stock values, Windows' display timeout
 * event 4101, a new WATCHDOG report in C:\Windows\LiveKernelReports): with one within a minute of the loss, the screen
 * went dark because of the crash; without, the GPU kept running and it is the screen, its cable or its port (or it was
 * switched off, which outside a game is just noted). A monitor back within seconds is a link drop-out. */
#define MON_MAX 8
typedef struct { wchar_t name[64]; LUID ad; UINT32 id; } MonId;
typedef struct { MonId m; ULONGLONG at; int game, judged; } MonLost;
static MonId g_mon[MON_MAX];
static int g_monN = -1;
static MonLost g_monLost[MON_MAX];
static int g_monLostN;
static int monList(MonId *out, int max)
{
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np || np > 64 || nm > 128) return -1;
    DISPLAYCONFIG_PATH_INFO pa[64];
    DISPLAYCONFIG_MODE_INFO mo[128];
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, pa, &nm, mo, NULL) != ERROR_SUCCESS) return -1;
    int n = 0;
    for (UINT32 i = 0; i < np && n < max; i++) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME tn;
        memset(&tn, 0, sizeof tn);
        tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tn.header.size = sizeof tn;
        tn.header.adapterId = pa[i].targetInfo.adapterId;
        tn.header.id = pa[i].targetInfo.id;
        MonId *m = &out[n];
        memset(m, 0, sizeof *m);
        m->ad = pa[i].targetInfo.adapterId; m->id = pa[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tn.header) == ERROR_SUCCESS && tn.monitorFriendlyDeviceName[0]) lstrcpynW(m->name, tn.monitorFriendlyDeviceName, 64);
        else swprintf(m->name, 64, L"Screen %u", (unsigned)m->id);
        int dup = 0;
        for (int j = 0; j < n; j++) if (out[j].id == m->id && out[j].ad.LowPart == m->ad.LowPart && out[j].ad.HighPart == m->ad.HighPart) dup = 1;
        if (!dup) n++;
    }
    return n;
}
static int monSame(const MonId *a, const MonId *b) { return a->id == b->id && !lstrcmpW(a->name, b->name); }   /* adapter LUIDs change with a driver reset */
static void monDur(ULONGLONG ms, wchar_t *o, int n)
{
    ULONGLONG sN = ms / 1000;
    if (sN < 60) swprintf(o, n, L"%llu s", sN);
    else if (sN < 3600) swprintf(o, n, L"%llu min %llu s", sN / 60, sN % 60);
    else swprintf(o, n, L"%llu h %llu min", sN / 3600, sN / 60 % 60);
}
/* a new WATCHDOG report (a GPU driver timeout, LiveKernelEvent 141 / 117) since the last look: logged, and counted as a
 * reset. The first look only learns the newest one (older crashes were already seen, or not ours to report now). */
static void lkrScan(void)
{
    static ULONGLONG seen = (ULONGLONG)-1;
    if (seen == (ULONGLONG)-1) {
        HKEY k; DWORD ty, sz = sizeof seen;
        seen = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"LkrSeen", NULL, &ty, (BYTE *)&seen, &sz) != ERROR_SUCCESS || ty != REG_QWORD) seen = 0;
            RegCloseKey(k);
        }
        if (!seen) seen = 1;                             /* never looked: learn the newest without a log line */
    }
    wchar_t dir[MAX_PATH], pat[MAX_PATH];
    if (!GetWindowsDirectoryW(dir, MAX_PATH)) return;
    swprintf(pat, MAX_PATH, L"%ls\\LiveKernelReports\\WATCHDOG\\*.dmp", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { if (seen == 1) seen = 2; return; }
    ULONGLONG best = 0; wchar_t bestName[MAX_PATH] = L"";
    do {
        ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        if (t > best) { best = t; lstrcpynW(bestName, fd.cFileName, MAX_PATH); }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (!best || best <= seen) { if (seen == 1) seen = 2; return; }
    int first = seen == 1;                               /* never looked before: learn it, no line */
    seen = best;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"LkrSeen", 0, REG_QWORD, (const BYTE *)&seen, sizeof seen);
        RegCloseKey(k);
    }
    if (first) return;
    ULONGLONG nowT = GetTickCount64();
    int known = g_gpuResetAt && nowT - g_gpuResetAt < 180000;
    g_logDetail = L"Why: Windows writes a WATCHDOG report when the display driver stops answering (LiveKernelEvent 141: the GPU hung; 117: "
                  L"Windows reset the driver). In a game with an undervolt this is the classic sign of a little too little voltage.";
    logAdd(known ? LG_INFO : LG_WARN, known ? L"Windows' report of that GPU driver reset: %ls" : L"GPU driver timeout recorded by Windows (%ls): the GPU hung and the driver was reset", bestName);
    if (!known) { g_gpuResetAt = nowT; tlCrash(); g_hotAlert = 1; regSet(L"HotAlertOn", 1); }
}
static void monJudge(MonLost *l, ULONGLONG nowT, int back)
{
    int crash = g_gpuResetAt && g_gpuResetAt + 60000 >= l->at && g_gpuResetAt <= nowT;
    wchar_t d[32];
    monDur(nowT - l->at, d, 32);
    if (crash) {
        g_logDetail = L"Why: when the GPU driver resets, every screen goes dark for a moment; a fast screen on DisplayPort with DSC (like 480 Hz) "
                      L"often stays on \"no signal\" afterwards, while a simpler one comes back. Win+Ctrl+Shift+B or switching the screen off and on usually brings it back.";
        logAdd(LG_WARN, back ? L"%ls lost signal for %ls because the GPU driver reset (see above)" : L"%ls lost signal because the GPU driver reset (see above)", l->m.name, d);
    } else if (back) {
        g_logDetail = L"Why: the screen disappeared from Windows and came back within seconds, and the GPU kept running (no driver reset). "
                      L"That is the link between the card and the screen: the cable (best a certified DP 2.1 one at 480 Hz), its plugs, the port, or the screen's firmware.";
        logAdd(l->game ? LG_WARN : LG_INFO, L"%ls dropped out for %ls and came back; the GPU was fine: the cable or the link%ls", l->m.name, d, l->game ? L" (during a game)" : L"");
    } else if (l->game) {
        g_logDetail = L"Why: the screen disappeared from Windows during a game, and nothing says the GPU crashed (no driver reset, no Windows timeout record). "
                      L"So it is the screen, its cable or its port, not the graphics card. Try another cable or port; check the screen's firmware.";
        logAdd(LG_WARN, L"%ls lost signal during a game while the GPU kept running: the screen, its cable or its port (not the graphics card)", l->m.name);
        g_hotAlert = 1; regSet(L"HotAlertOn", 1);
    } else logAdd(LG_INFO, L"%ls is off or disconnected (the GPU is fine)", l->m.name);
    l->judged = 1;
}
static void monTick(void)
{
    static unsigned n;
    ULONGLONG nowT = GetTickCount64();
    if (++n % 30 == 0) lkrScan();
    if (n % 5) return;
    MonId cur[MON_MAX];
    int cn = monList(cur, MON_MAX);
    if (cn < 0) return;
    if (g_monN < 0) { memcpy(g_mon, cur, sizeof cur); g_monN = cn; return; }
    if (cn == 0) return;                                 /* every screen gone at once: a mode change in progress, or all off */
    for (int i = 0; i < g_monN; i++) {                   /* gone */
        int still = 0;
        for (int j = 0; j < cn; j++) if (monSame(&g_mon[i], &cur[j])) still = 1;
        if (!still && g_monLostN < MON_MAX) {
            MonLost *l = &g_monLost[g_monLostN++];
            l->m = g_mon[i]; l->at = nowT; l->game = osdGame(); l->judged = 0;
        }
    }
    for (int j = 0; j < cn; j++) {                       /* back */
        for (int i = 0; i < g_monLostN; i++) if (monSame(&g_monLost[i].m, &cur[j])) {
            MonLost *l = &g_monLost[i];
            if (!l->judged) { lkrScan(); monJudge(l, nowT, 1); }
            else { wchar_t d[32]; monDur(nowT - l->at, d, 32); logAdd(LG_INFO, L"%ls is back (after %ls)", l->m.name, d); }
            g_monLost[i] = g_monLost[--g_monLostN];
            break;
        }
    }
    for (int i = 0; i < g_monLostN; i++)                 /* judged a minute after it went */
        if (!g_monLost[i].judged && nowT - g_monLost[i].at >= 60000) { lkrScan(); monJudge(&g_monLost[i], nowT, 0); }
    for (int i = g_monLostN - 1; i >= 0; i--)            /* gone for an hour: unplugged for good, not a loss any more */
        if (g_monLost[i].judged && nowT - g_monLost[i].at >= 3600000) g_monLost[i] = g_monLost[--g_monLostN];
    memcpy(g_mon, cur, sizeof cur); g_monN = cn;
    faultMonitorsGone(g_monLostN);
}

/* ---- 1.1.22 throttling: while the GPU is busy (90%+ in use, in a game or a load), its clock against the session's typical
 * clock. A dip under 85% of it for 5 s or more is put down to what held it back: heat (hotspot 105+ or GPU 95+), the power
 * limit (at the session's top power), or neither. Heat and unexplained dips go to the log when they happen (at most one line
 * per kind every 10 minutes); power-limit dips are normal with a lowered limit and are only counted. The CPU at its
 * limit (95 C on the 9800X3D) goes to the log too. When the session ends (30 s without load), one line sums it up.
 * Only the readings Flux already has (the overlay's GPU numbers every second). */
typedef struct {
    int on; ULONGLONG start, lastAct, lastTh, lastUnk, lastCpu;
    DWORD busyS, plS, thS, cpuS; int pwrPct, hasPct;
    unsigned clkH[160], pwH[300];
    int run, runTh, runPl; float runMinClk;
    int dPl, dTh, dUnk;
    float maxHot, maxEdge, maxCpu; int cpuRun;
} ThrSess;
static ThrSess g_thr;
static int thrOn(void) { return g_thr.on; }
static int thrPct(const unsigned *h, int nb, DWORD tot, float q)
{
    DWORD want = (DWORD)(tot * q), acc = 0;
    for (int i = 0; i < nb; i++) { acc += h[i]; if (acc > want) return i; }
    return nb - 1;
}
static void thrEnd(ULONGLONG nowT)
{
    ThrSess *t = &g_thr;
    if (t->busyS >= 300) {
        wchar_t d[32], pl[40] = L"", l[400];
        monDur(nowT - t->start, d, 32);
        int med = thrPct(t->clkH, 160, t->busyS, 0.5f) * 25 + 12, cap = thrPct(t->pwH, 300, t->busyS, 0.95f) * 2 + 1;
        if (t->hasPct) swprintf(pl, 40, L", power limit %+d%%", t->pwrPct);
        swprintf(l, 400, L"Game session %ls: GPU busy %lu min, at its power limit %.0f%% of it (about %d W%ls), typical clock %d MHz \x00B7 "
                         L"clock dips: %d at the power limit, %d from heat, %d unexplained \x00B7 hottest: hotspot %.0f\x00B0, GPU %.0f\x00B0, CPU %.0f\x00B0%ls",
                 d, (unsigned long)(t->busyS / 60), 100.0f * t->plS / t->busyS, cap, pl, med, t->dPl, t->dTh, t->dUnk,
                 t->maxHot, t->maxEdge, t->maxCpu, t->cpuS ? L" \x00B7 the CPU reached its limit" : L"");
        g_logDetail = L"Why: with a lowered power limit the GPU spends much of a game at that limit, and its clock moves with the scene: that is normal "
                      L"and costs only what the limit costs. Dips from heat mean the cooling can't keep up; unexplained ones are worth a look if they come with stutter.";
        logAdd(t->dTh || t->cpuS ? LG_WARN : LG_INFO, L"%ls", l);
    }
    memset(t, 0, sizeof *t);
}
static void thrTick(void)
{
    ThrSess *t = &g_thr;
    const OsdView *ov = osdView();
    const FanView *fv = fanView();
    ULONGLONG nowT = GetTickCount64();
    float hot = fv->ok && fv->srcShow[FSRC_GHOT] && !fv->srcStuck[FSRC_GHOT] ? fv->src[FSRC_GHOT] : NAN;
    float edge = fv->ok && fv->srcShow[FSRC_GEDGE] && !fv->srcStuck[FSRC_GEDGE] ? fv->src[FSRC_GEDGE] : NAN;
    float cpu = fv->ok && fv->srcShow[FSRC_CPU] && !fv->srcStuck[FSRC_CPU] ? fv->src[FSRC_CPU] : NAN;
    int have = ov->ok && ov->gpuOk && (ov->gHas & GO_CLK) && (ov->gHas & GO_USE) && (ov->gHas & GO_PWR);
    float p = have ? (float)ov->gPwr : NAN;
    int busy = have && ov->gUse >= 90 && ov->gClk > 0 && p > 0;
    int act = osdGame() || (busy && p >= 150);
    if (!t->on) {
        if (!act) return;
        memset(t, 0, sizeof *t);
        t->on = 1; t->start = nowT;
        t->maxHot = t->maxEdge = t->maxCpu = -1000;
    }
    if (act) t->lastAct = nowT;
    else if (nowT - t->lastAct > 30000) { thrEnd(nowT); return; }
    const GtView *gv = gtView();
    int pct = gv->ok && gv->cur.ok && gv->cur.has[GK_POWER] ? gv->cur.val[GK_POWER] : 0, hp = gv->ok && gv->cur.ok && gv->cur.has[GK_POWER];
    if (t->busyS && (hp != t->hasPct || pct != t->pwrPct)) {   /* the power limit changed: the old top power means nothing now */
        memset(t->clkH, 0, sizeof t->clkH); memset(t->pwH, 0, sizeof t->pwH); t->busyS = t->plS = 0; t->run = 0;
    }
    t->pwrPct = pct; t->hasPct = hp;
    if (!isnan(hot) && hot > t->maxHot) t->maxHot = hot;
    if (!isnan(edge) && edge > t->maxEdge) t->maxEdge = edge;
    if (!isnan(cpu) && cpu > t->maxCpu) t->maxCpu = cpu;
    if (!isnan(cpu) && cpu >= 95.0f) {                   /* the 9800X3D's limit: it lowers its clocks to stay there */
        t->cpuS++;
        if (++t->cpuRun == 3 && (!t->lastCpu || nowT - t->lastCpu >= 600000)) {
            t->lastCpu = nowT;
            g_logDetail = L"Why: the CPU holds itself at 95\x00B0 by lowering its clocks, so in a CPU-heavy game the FPS can drop. The cooler (pump, fans, liquid) is the place to look.";
            logAdd(LG_WARN, L"CPU reached its temperature limit (%.0f\x00B0): it lowers its clocks to stay there", cpu);
        }
    } else t->cpuRun = 0;
    if (!busy) { t->run = 0; return; }                   /* not busy (a menu, a loading screen): low clocks are not throttling */
    int ci = ov->gClk / 25, pi = (int)(p / 2);
    t->clkH[ci < 160 ? ci : 159]++; t->pwH[pi < 300 ? pi : 299]++; t->busyS++;
    if (t->busyS < 60) return;                           /* the typical clock needs a minute of load first */
    float med = thrPct(t->clkH, 160, t->busyS, 0.5f) * 25.0f + 12.0f, cap = thrPct(t->pwH, 300, t->busyS, 0.95f) * 2.0f + 1.0f;
    int atPl = p >= cap * 0.97f, heat = (!isnan(hot) && hot >= 105.0f) || (!isnan(edge) && edge >= 95.0f);
    if (atPl) t->plS++;
    if (heat) t->thS++;
    if (ov->gClk < med * 0.85f) {
        if (!t->run++) { t->runTh = t->runPl = 0; t->runMinClk = (float)ov->gClk; }
        if (heat) t->runTh = 1;
        if (atPl) t->runPl = 1;
        if (ov->gClk < t->runMinClk) t->runMinClk = (float)ov->gClk;
        return;
    }
    if (t->run >= 5) {                                   /* a dip of 5 s or more has ended: what held the clock back */
        if (t->runTh) {
            t->dTh++;
            if (!t->lastTh || nowT - t->lastTh >= 600000) {
                t->lastTh = nowT;
                g_logDetail = L"Why: the GPU lowers its clock when the hotspot nears its limit (about 110\x00B0) or the GPU itself gets very hot. More GPU fan, "
                              L"more case airflow, or a look at the paste helps.";
                logAdd(LG_WARN, L"GPU throttled from heat for %d s: clock down to %.0f MHz (typical %.0f), hotspot %.0f\x00B0", t->run, t->runMinClk, med, t->maxHot);
            }
        } else if (t->runPl) t->dPl++;
        else {
            t->dUnk++;
            if (!t->lastUnk || nowT - t->lastUnk >= 600000) {
                t->lastUnk = nowT;
                g_logDetail = L"Why: the clock fell while the GPU was busy, not hot and not at its power limit. It can be the game itself (a CPU-bound scene), "
                              L"the driver, or the voltage curve with an undervolt.";
                logAdd(LG_INFO, L"GPU clock dipped for %d s to %.0f MHz (typical %.0f) with no heat and not at the power limit", t->run, t->runMinClk, med);
            }
        }
    }
    t->run = 0;
}

/* once a second, shown or not: changes of state become log lines */
static void statusTick(void)
{
    thrTick();
    monTick();
    hdTick();
    { static int n; if (++n % 10 == 0) ssdWatch(); }
    sensorWatch();
    static int lastHub = -1, lastCtl[FAN_NT] = { -1, -1 }, lastGt = -1, lastTcBad = -1, lastRt = -1, lastNcf = -1, lastSt = -1, lastLoop = 0;
    static wchar_t lastMsg[80];
    const FanView *fv = fanView();
    const GtView *gv = gtView();
    const TcView *tv = tcView();
    const OsdView *ov = osdView();
    if (g_st.state != lastHub) {
        static const wchar_t *const hn[] = { L"connecting", L"connected", L"paused: iCUE is running", L"not found", L"not answering" };
        int s = g_st.state;
        const wchar_t *nm = s == LK_OK ? hn[1] : s == LK_ICUE ? hn[2] : s == LK_NOTFOUND ? hn[3] : s == LK_ERROR ? hn[4] : hn[0];
        logAdd(s == LK_OK || lastHub < 0 ? LG_INFO : s == LK_ERROR ? LG_ERR : LG_WARN, L"AIO hub: %ls", nm);
        lastHub = s;
    }
    if (fv->ok) {
        static const wchar_t *const fn[FAN_NT] = { L"Chassis fan", L"GPU fan", L"Radiator fans (CPU_FAN)" };
        for (int t = 0; t < FAN_NT; t++) {
            int c = fv->ctl[t];
            if (c == lastCtl[t]) continue;
            const wchar_t *d = c == FCTL_ON ? L"controlled by Flux" : c == FCTL_WAIT ? L"waiting (start delay)" : c == FCTL_SAFE ? L"SAFE MODE: sensor lost, 100%" :
                               c == FCTL_BLOCKED ? L"blocked: Fan Control is running" : c == FCTL_ERR ? L"write failed" : c == FCTL_NA ? L"not available" : L"BIOS / driver";
            logAdd(c == FCTL_SAFE || c == FCTL_ERR ? LG_ERR : c == FCTL_BLOCKED ? LG_WARN : LG_INFO, L"%ls: %ls", fn[t], d);
            lastCtl[t] = c;
        }
        static int lastGl;
        if (fv->gpuGlitch != lastGl) {
            if (fv->gpuGlitch > lastGl) logAdd(LG_WARN, L"GPU fan: a reading from the AMD driver failed; Flux kept control with the last reading (%d so far)", fv->gpuGlitch);
            lastGl = fv->gpuGlitch;
        }
        int stalled = GetTickCount64() - fv->at > 8000;
        static int healGaveUp;
        if (GetTickCount64() - fv->at > 20000 && !healGaveUp) {
            wchar_t why[120];
            swprintf(why, 120, L"Fan loop stuck for 20 s in: %ls", fanLoopStep());
            if (healAllowed()) selfRestart(why, L"--healed");
            healGaveUp = 1;
            logAdd(LG_ERR, L"%ls. Restarted 3 times in 30 minutes already: the front and top fans stay with the BIOS until Windows restarts", why);
        }
        if (stalled != lastLoop) {
            if (stalled) logAdd(LG_ERR, L"Fan loop stopped answering \x00B7 stuck in: %ls", fanLoopStep());
            else logAdd(LG_INFO, L"Fan loop running again");
            lastLoop = stalled;
        }
        static int lastWd;
        int wd = fanWatchdogTrips();
        if (wd != lastWd) { if (wd > lastWd) logAdd(LG_WARN, L"Front and top fans handed back to the BIOS until the fan loop runs again"); lastWd = wd; }
    }
    {   /* 1.1.22: a driver reset answered with a re-apply of the same profile */
        static int lastResets;
        if (gv->ok && gv->resets != lastResets) {
            if (gv->resets > lastResets) {
                wchar_t a[96];
                gtSummary(&gv->applied, a, 96);
                g_logDetail = L"Why: the driver reset the GPU (a TDR: it stopped answering for ~2 s), which puts the tuning back to stock. "
                              L"You chose to keep your profile after a crash, so Flux writes it again once the driver has settled. "
                              L"3 resets within 15 minutes stop that (a loop). If it keeps happening in one game, a little less undervolt helps.";
                logAdd(LG_WARN, gv->state == GT_CRASH ? L"GPU driver reset: the 3rd in 15 minutes, so the profile (%ls) is not applied again until Apply"
                                                     : L"GPU driver reset: the tuning went to stock; Flux applies the same profile again in 10 s (%ls)", a);
                tlCrash();
                g_gpuResetAt = GetTickCount64();
            }
            lastResets = gv->resets;
        }
    }
    if (gv->ok && gv->state != lastGt) {
        static const wchar_t *const gn[] = { L"not applied", L"waiting for the start delay", L"profile applied", L"re-applied after an outside change",
                                             L"blocked: MSI Afterburner is running", L"crashed again and again (3 driver resets in 15 minutes, or 3 starts in a row after a crash): not applied again until Apply",
                                             L"paused: changed from outside 3 times in a minute", L"apply failed (Copy diagnostics on the GPU tab)", L"no Radeon with manual tuning",
                                             L"not taken by the card (a value past what the driver allows): not applied again" };
        int s = gv->state;
        if (s == GT_CRASH && gv->resets) {              /* 1.1.22: the 3rd reset: already counted above */
        } else if (s == GT_CRASH) {                      /* 2.9.129: counted for the tuning that was in force */
            if (GetTickCount64() > 90000) { if (!regGet(L"TlCounted", 0)) { tlCrash(); regSet(L"TlCounted", 1); } }   /* seen live, once */
            else if (regGet(L"TlCounted", 0)) regSet(L"TlCounted", 0);              /* at start: counted when it happened */
            else tlCrash();                                                         /* at start, not seen then (the PC froze) */
        } else if (s == GT_APPLIED) regSet(L"TlCounted", 0);
        if (s == GT_REJECTED) { ARGB cc; logAdd(LG_WARN, L"GPU tuning: %ls", gtStatus(gv, &cc)); }
        else if (s >= 0 && s <= GT_NA)
            logAdd(s == GT_CRASH || s == GT_ERROR ? LG_ERR : s == GT_BLOCKED || s == GT_PAUSED || s == GT_REAPPLIED ? LG_WARN : LG_INFO, L"GPU tuning: %ls", gn[s]);
        lastGt = s;
    }
    if (tv->ok && tv->tracked) {
        int b = tv->bad != 0;
        if (b != lastTcBad) { logAdd(b ? LG_WARN : LG_INFO, b ? L"CPU/RAM: %d setting(s) differ from the saved setup" : L"CPU/RAM: matches the saved setup", tv->bad); lastTcBad = b; }
    }
    if (ov->ok) {
        int rt = g_osd.on ? ov->rtssProc : -2;
        if (rt != lastRt) {
            if (g_osd.on) logAdd(ov->rtssProc ? LG_INFO : LG_WARN, ov->rtssProc ? L"Game Overlay: RTSS is running" : L"Game Overlay: RTSS is not running");
            lastRt = rt;
        }
        if (ov->ncf != lastNcf) {
            if (ov->ncf) {
                wchar_t l[128];
                l[0] = 0;
                for (int i = 0; i < ov->ncf; i++) { if (i) wcsncat(l, L", ", 127 - wcslen(l)); wcsncat(l, ov->cf[i].name, 127 - wcslen(l)); }
                logAdd(LG_WARN, L"Other software running: %ls", l);
            } else if (lastNcf > 0) logAdd(LG_INFO, L"No other conflicting software running");
            lastNcf = ov->ncf;
        }
    }
    wchar_t sm[80];
    int st = statusEval(sm, 80);
    if (st != lastSt && st != ST_CHECKING) {
        if (st == ST_OK) logAdd(LG_INFO, lastSt == ST_CHECKING || lastSt < 0 ? L"Start-up checks passed" : L"All checks pass again");
        lastSt = st;
    } else if (st == ST_CHECKING && lastSt < 0) lastSt = ST_CHECKING;
    (void)lastMsg;
}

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
