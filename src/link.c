/* link.c - talks to the iCUE LINK System Hub over HID and runs the lighting
 * effects and fan / pump curves on a background thread. */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <winioctl.h>
#include <math.h>
#include <stdarg.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "link.h"

const unsigned char LK_RANGE[2][2] = { { 20, 70 }, { 30, 100 } };
const unsigned char LK_PUMP_FIXED[4] = { 0, 50, 70, 100 };

#define FAN_MIN   LK_FAN_MIN
#define PUMP_MIN  LK_PUMP_MIN
#define CRIT_LIQ  ((float)LK_CRIT_LIQ)

/* ------------------------------------------------------------------ shared state */
static volatile float g_simLiq = NAN;                 /* the simulator: the pump / AIO curves see the liquid at least at this (NAN: off) */
static CRITICAL_SECTION g_cs;
static Settings g_set;
static LkStatus g_st;
static HWND g_notify;
static UINT g_msg;
static HANDLE g_stop, g_thread, g_cpuThread;
static volatile LONG g_setDirty, g_speedDirty;
static float g_cpuTemp = NAN;          /* PawnIO (direct) or LibreHardwareMonitor */
static ULONGLONG g_cpuTime;            /* when g_cpuTemp was read */
static volatile LONG g_paused;         /* 1 while the PC sleeps */
static HANDLE g_pausedAck;
static ULONGLONG g_resumeAt;
static int g_cpuSrc;
static float g_liqForFx = NAN;         /* for the temperature lighting effect */

/* ------------------------------------------------------------------ defaults */
void lkMkCurve(Curve *c, int n, const unsigned char *x, const unsigned char *y)
{
    memset(c, 0, sizeof *c);
    c->n = (unsigned char)(n > LK_MAXPTS ? LK_MAXPTS : n);
    memcpy(c->x, x, c->n);
    memcpy(c->y, y, c->n);
}

static void mkProf(Profile *p, const wchar_t *name, int sensor, int n, const unsigned char *x,
                   const unsigned char *f, int pn, const unsigned char *px, const unsigned char *pu)
{
    memset(p, 0, sizeof *p);
    lstrcpynW(p->name, name, 32);
    p->sensor = (unsigned char)sensor;
    lkMkCurve(&p->fan, n, x, f);
    lkMkCurve(&p->pump, pn, px, pu);
}

void lkDefaults(Settings *s)
{
    static const unsigned char lx[] = { 25, 30, 35, 40, 45, 50 }, cx[] = { 40, 50, 60, 70, 80, 90 };
    static const unsigned char qf[] = { 20, 25, 35, 55, 80, 100 }, qp[] = { 50, 55, 65, 80, 100, 100 };
    static const unsigned char bf[] = { 25, 35, 50, 70, 90, 100 }, bp[] = { 70, 70, 80, 90, 100, 100 };
    static const unsigned char pf[] = { 45, 60, 75, 90, 100, 100 }, pp[] = { 100, 100, 100, 100, 100, 100 };
    static const unsigned char cf[] = { 25, 30, 45, 65, 85, 100 }, cp[] = { 70, 70, 80, 90, 100, 100 };
    static const unsigned char mx[] = { 35, 40, 44, 48, 52, 56, 70 }, mf[] = { 30, 48, 53, 60, 75, 100, 100 };
    memset(s, 0, sizeof *s);
    s->version = 5;
    s->all.fx = FX_STATIC; s->all.speed = 50; s->all.bright = 100; s->all.color = 0xFFFFFF; s->all.color2 = 0x2F6BFF;
    for (int i = 0; i < LK_MAXCH; i++) s->ch[i] = s->all;
    s->sync = 0;
    s->fans = s->all;
    s->linkFans = 0;
    mkProf(&s->prof[0], L"Quiet", SENS_LIQUID, 6, lx, qf, 6, lx, qp);
    mkProf(&s->prof[1], L"Balanced", SENS_LIQUID, 6, lx, bf, 6, lx, bp);
    mkProf(&s->prof[2], L"Performance", SENS_LIQUID, 6, lx, pf, 6, lx, pp);
    mkProf(&s->prof[3], L"CPU Balanced", SENS_CPU, 6, cx, cf, 6, cx, cp);
    mkProf(&s->prof[4], L"My curve", SENS_LIQUID, 7, mx, mf, 6, lx, bp);
    s->prof[0].pumpMode = PUMP_QUIET;
    s->prof[1].pumpMode = PUMP_BALANCED;
    s->prof[2].pumpMode = PUMP_EXTREME;
    s->prof[3].pumpMode = PUMP_BALANCED;
    s->prof[4].pumpMode = PUMP_BALANCED;
    s->nprof = 5;
    s->active = 1;
}

int lkCurve(const Curve *c, float t)
{
    int n = c->n < 1 ? 1 : c->n > LK_MAXPTS ? LK_MAXPTS : c->n;
    if (isnan(t)) return c->y[n - 1];
    if (t <= c->x[0]) return c->y[0];
    for (int i = 1; i < n; i++) {
        if (t <= c->x[i]) {
            int dx = c->x[i] - c->x[i - 1];
            float f = dx > 0 ? (t - c->x[i - 1]) / (float)dx : 1;
            return (int)(c->y[i - 1] + (c->y[i] - c->y[i - 1]) * f + 0.5f);
        }
    }
    return c->y[n - 1];
}

/* ------------------------------------------------------------------ known devices */
typedef struct { int type, model, leds, pump, speed; const wchar_t *name; } Known;
static const Known KNOWN[] = {
    { 0x11, 1, 20, 1, 1, L"Titan 280" }, { 0x11, 0, 20, 1, 1, L"Titan 240" }, { 0x11, 4, 20, 1, 1, L"Titan 240" },
    { 0x11, 2, 20, 1, 1, L"Titan 360" }, { 0x11, 5, 20, 1, 1, L"Titan 360" }, { 0x11, 3, 20, 1, 1, L"Titan 420" },
    { 0x07, 0, 20, 1, 1, L"H100i" }, { 0x07, 4, 20, 1, 1, L"H100i" }, { 0x07, 1, 20, 1, 1, L"H115i" },
    { 0x07, 2, 20, 1, 1, L"H150i" }, { 0x07, 5, 20, 1, 1, L"H150i" }, { 0x07, 3, 20, 1, 1, L"H170i" },
    { 0x0F, 0, 8, 0, 1, L"RX RGB fan" }, { 0x03, 0, 8, 0, 1, L"RX RGB MAX fan" },
    { 0x13, 0, 0, 0, 1, L"RX fan" }, { 0x04, 0, 0, 0, 1, L"RX MAX fan" },
    { 0x01, 0, 34, 0, 1, L"QX RGB fan" }, { 0x02, 0, 18, 0, 1, L"LX RGB fan" },
    { 0x06, 0, 24, 0, 0, L"Pump LCD" },
    { 0x0C, 0, 22, 1, 1, L"XD5 Elite" }, { 0x19, 0, 22, 1, 1, L"XD6 Elite" },
    { 0x09, 0, 24, 0, 0, L"XC7 Elite" }, { 0x09, 1, 24, 0, 0, L"XC7 Elite" }, { 0x0D, 0, 16, 0, 0, L"XG7 RGB" },
    { 0x0A, 0, 0, 0, 1, L"XG3 Hybrid" }, { 0x10, 0, 0, 0, 1, L"VRM cooler" },
};

/* ------------------------------------------------------------------ HID */
static HANDLE g_h = INVALID_HANDLE_VALUE;
static OVERLAPPED g_ovR, g_ovW;
static int g_inLen = 513;

static void hidClose(void)
{
    if (g_h != INVALID_HANDLE_VALUE) { CancelIo(g_h); CloseHandle(g_h); }
    g_h = INVALID_HANDLE_VALUE;
}

static int hidOpen(void)
{
    GUID hg;
    HidD_GetHidGuid(&hg);
    HDEVINFO set = SetupDiGetClassDevsW(&hg, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return 0;
    SP_DEVICE_INTERFACE_DATA ifd = { sizeof ifd };
    int found = 0;
    for (DWORD i = 0; !found && SetupDiEnumDeviceInterfaces(set, NULL, &hg, i, &ifd); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, NULL, 0, &need, NULL);
        if (!need) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *det = malloc(need);
        if (!det) continue;
        det->cbSize = sizeof *det;
        if (SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, NULL, NULL)) {
            wchar_t low[512];
            lstrcpynW(low, det->DevicePath, 512);
            CharLowerW(low);
            if (wcsstr(low, L"vid_1b1c&pid_0c3f")) {
                HANDLE h = CreateFileW(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                if (h != INVALID_HANDLE_VALUE) {
                    PHIDP_PREPARSED_DATA pp;
                    HIDP_CAPS caps;
                    int ok = 0;
                    if (HidD_GetPreparsedData(h, &pp)) {
                        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS && caps.OutputReportByteLength >= 513) {
                            ok = 1;
                            g_inLen = caps.InputReportByteLength ? caps.InputReportByteLength : 513;
                        }
                        HidD_FreePreparsedData(pp);
                    }
                    if (ok) { g_h = h; found = 1; HidD_FlushQueue(h); }
                    else CloseHandle(h);
                }
            }
        }
        free(det);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

static int hidWrite(const BYTE *buf)
{
    DWORD n = 0;
    ResetEvent(g_ovW.hEvent);
    if (!WriteFile(g_h, buf, 513, NULL, &g_ovW) && GetLastError() != ERROR_IO_PENDING) return 0;
    if (WaitForSingleObject(g_ovW.hEvent, 1000) != WAIT_OBJECT_0) {
        CancelIo(g_h);
        GetOverlappedResult(g_h, &g_ovW, &n, TRUE);    /* the buffer must outlive the cancelled I/O */
        return 0;
    }
    return GetOverlappedResult(g_h, &g_ovW, &n, FALSE) && n > 0;
}

/* reads one input report; out gets the 512 data bytes without the report id */
static int hidRead(BYTE *out, DWORD ms)
{
    BYTE buf[1100];
    DWORD n = 0;
    int len = g_inLen < (int)sizeof buf ? g_inLen : (int)sizeof buf;
    ResetEvent(g_ovR.hEvent);
    if (!ReadFile(g_h, buf, len, NULL, &g_ovR) && GetLastError() != ERROR_IO_PENDING) return 0;
    if (WaitForSingleObject(g_ovR.hEvent, ms) != WAIT_OBJECT_0) {
        CancelIo(g_h);
        GetOverlappedResult(g_h, &g_ovR, &n, TRUE);
        return 0;
    }
    if (!GetOverlappedResult(g_h, &g_ovR, &n, FALSE) || n < 2) return 0;
    memset(out, 0, 512);
    memcpy(out, buf + 1, n - 1 > 512 ? 512 : n - 1);
    return 1;
}

static int g_ioErr;

/* one request / response. r (512 bytes) may be NULL */
static int cmd(const BYTE *c, int cl, const BYTE *d, int dl, BYTE v2, BYTE *r)
{
    BYTE w[513], tmp[512];
    memset(w, 0, sizeof w);
    w[1] = v2;
    w[2] = 0x01;
    memcpy(w + 3, c, cl);
    if (d && dl) memcpy(w + 3 + cl, d, dl > 510 - cl ? 510 - cl : dl);
    if (!hidWrite(w) || !hidRead(r ? r : tmp, 1000)) {
        g_ioErr++;
        HidD_FlushQueue(g_h);                          /* a late answer must not be taken for the next one */
        return 0;
    }
    return 1;
}

static int sendModeSoftware(void) { static const BYTE c[] = { 0x01, 0x03, 0x00, 0x02 }; return cmd(c, 4, NULL, 0, 0, NULL); }
static int sendModeHardware(void) { static const BYTE c[] = { 0x01, 0x03, 0x00, 0x01 }; return cmd(c, 4, NULL, 0, 0, NULL); }

/* reads an endpoint; returns bytes in out (stripped packets: first packet whole,
 * continuation packets from byte 4) */
static int readEp(BYTE ep, const BYTE *type, BYTE v2, int pages, BYTE *out, int cap)
{
    BYTE cl[] = { 0x05, 0x01, 0x01, ep }, op[] = { 0x0d, 0x01, ep }, rd[] = { 0x08, 0x01 };
    BYTE r[512];
    int n = 0;
    cmd(cl, 4, NULL, 0, v2, NULL);
    if (!cmd(op, 3, NULL, 0, v2, NULL)) return 0;
    if (!cmd(rd, 2, NULL, 0, v2, r)) return 0;
    for (int tries = 0; type && (r[4] != type[0] || r[5] != type[1]) && tries < 5; tries++)
        if (!hidRead(r, 500)) break;
    if (type && (r[4] != type[0] || r[5] != type[1])) { cmd(cl, 4, NULL, 0, v2, NULL); return 0; }
    memcpy(out, r, 512 < cap ? 512 : cap);
    n = 512 < cap ? 512 : cap;
    for (int p = 1; p < pages && n + 508 <= cap; p++) {
        if (!cmd(rd, 2, NULL, 0, v2, r)) break;
        memcpy(out + n, r + 4, 508);
        n += 508;
    }
    cmd(cl, 4, NULL, 0, v2, NULL);
    return n;
}

static int writeEp(BYTE ep, BYTE t0, BYTE t1, const BYTE *data, int dl)
{
    BYTE cl[] = { 0x05, 0x01, 0x01, ep }, op[] = { 0x0d, 0x01, ep }, wr[] = { 0x06, 0x01 };
    BYTE buf[508], r[512];
    if (dl > 500) return 0;
    memset(buf, 0, sizeof buf);
    buf[0] = (BYTE)((dl + 2) & 0xFF);
    buf[1] = (BYTE)((dl + 2) >> 8);
    buf[4] = t0;
    buf[5] = t1;
    memcpy(buf + 6, data, dl);
    cmd(cl, 4, NULL, 0, 0, NULL);
    if (!cmd(op, 3, NULL, 0, 0, NULL)) return 0;
    int ok = cmd(wr, 2, buf, dl + 6, 0, r);
    cmd(cl, 4, NULL, 0, 0, NULL);
    return ok && r[3] == 0;
}

static void openColor(void)
{
    static const BYTE cl[] = { 0x05, 0x01, 0x01, 0x22 }, op[] = { 0x0d, 0x00, 0x22 };
    cmd(cl, 4, NULL, 0, 0, NULL);
    cmd(op, 3, NULL, 0, 0, NULL);
}

static void writeColor(const BYTE *rgb, int n)
{
    static BYTE buf[6 + 3 * LK_MAXLEDS];
    static const BYTE c0[] = { 0x06, 0x00 }, c1[] = { 0x07, 0x00 };
    if (n > 3 * LK_MAXLEDS) n = 3 * LK_MAXLEDS;
    int total = 6 + n;
    buf[0] = (BYTE)((n + 2) & 0xFF);
    buf[1] = (BYTE)((n + 2) >> 8);
    buf[2] = buf[3] = 0;
    buf[4] = 0x12;
    buf[5] = 0x00;
    memcpy(buf + 6, rgb, n);
    for (int off = 0, i = 0; off < total; off += 508, i++) {
        int len = total - off > 508 ? 508 : total - off;
        cmd(i ? c1 : c0, 2, buf + off, len, 0, NULL);
    }
}

/* ------------------------------------------------------------------ hub session */
static LkDev g_dev[LK_MAXDEV];
static int g_ndev, g_totalLeds;
static wchar_t g_fw[16], g_aio[40];

static int parseV2(const BYTE *d, LkDev *dev)
{
    int plen = d[8] | d[9] << 8, end = 10 + plen, gotLeds = 0;
    if (end > 512) return 0;
    for (int off = 10; off + 2 <= end;) {
        int id = d[off], len = d[off + 1];
        off += 2;
        if (off + len > end) break;
        if (id == 3) {
            char nm[40];
            int k = len < 39 ? len : 39;
            memcpy(nm, d + off, k);
            nm[k] = 0;
            MultiByteToWideChar(CP_UTF8, 0, nm, -1, dev->name, 40);
        } else if (id == 12) { dev->leds = len; gotLeds = 1; }
        off += len;
    }
    return gotLeds;
}

static int hubInit(void)
{
    BYTE r[512];
    static BYTE big[2048];
    static const BYTE fw[] = { 0x02, 0x13 }, tDev[] = { 0x21, 0x00 };
    if (!cmd(fw, 2, NULL, 0, 0, r)) return 0;
    wsprintfW(g_fw, L"%d.%d.%d", r[4], r[5], r[6] | r[7] << 8);
    sendModeSoftware();
    Sleep(500);
    int n = readEp(0x36, tDev, 0, 2, big, sizeof big);
    if (n < 8) return 0;
    int last = big[6], pos = 7;
    g_ndev = 0;
    g_totalLeds = 0;
    g_aio[0] = 0;
    int fanNo = 0;
    for (int ch = 1; ch <= last && pos + 8 <= n && g_ndev < LK_MAXDEV; ch++) {
        int idLen = big[pos + 7];
        if (!idLen) { pos += 8; continue; }
        int type = big[pos + 2], model = big[pos + 3];
        pos += 8 + idLen;
        if (ch >= LK_MAXCH) continue;                  /* outside what the settings can address */
        LkDev *d = &g_dev[g_ndev];
        memset(d, 0, sizeof *d);
        d->channel = ch;
        d->type = type;
        d->model = model;
        const Known *k = NULL;
        for (unsigned i = 0; i < sizeof KNOWN / sizeof KNOWN[0]; i++)
            if (KNOWN[i].type == type && KNOWN[i].model == model) { k = &KNOWN[i]; break; }
        if (k) {
            d->leds = k->leds;
            d->isPump = k->pump;
            d->hasSpeed = k->speed;
            lstrcpynW(d->name, k->name, 40);
        } else if (type == 0x1A) {                      /* newer devices describe themselves */
            BYTE m[512];
            d->hasSpeed = 1;
            d->isPump = model == 1;
            lstrcpyW(d->name, model == 1 ? L"AIO pump" : L"Fan");
            if (readEp(0x40, NULL, (BYTE)ch, 1, m, sizeof m) > 10) parseV2(m, d);
        } else {
            wsprintfW(d->name, L"Device %02X/%02X", type, model);
            d->hasSpeed = 1;
        }
        if (d->isPump && !g_aio[0]) lstrcpynW(g_aio, d->name, 40);
        if (!d->isPump && type != 0x06 && d->hasSpeed) {
            wchar_t nm[40];
            lstrcpynW(nm, d->name, 32);
            wsprintfW(d->name, L"%s %d", nm, ++fanNo);
        }
        if (d->leds > 64) d->leds = 64;
        if (g_totalLeds + d->leds > LK_MAXLEDS) d->leds = LK_MAXLEDS - g_totalLeds;
        g_totalLeds += d->leds;
        g_ndev++;
    }
    openColor();
    return 1;
}

static int readSensors(float *liquid)
{
    static const BYTE tSp[] = { 0x25, 0x00 }, tTe[] = { 0x10, 0x00 };
    BYTE r[600];
    int ok = 0;
    if (readEp(0x17, tSp, 0, 1, r, sizeof r) >= 512) {
        int cnt = r[6];
        for (int i = 0; i < g_ndev; i++) {
            int ch = g_dev[i].channel;
            if (ch < cnt && 7 + ch * 3 + 2 < 512 && r[7 + ch * 3] == 0)
                g_dev[i].rpm = r[8 + ch * 3] | r[9 + ch * 3] << 8;
        }
        ok = 1;
    }
    if (readEp(0x21, tTe, 0, 1, r, sizeof r) >= 512) {
        int cnt = r[6];
        *liquid = NAN;
        for (int i = 0; i < g_ndev; i++) {
            int ch = g_dev[i].channel;
            if (g_dev[i].isPump && ch < cnt && r[7 + ch * 3] == 0) {
                short t = (short)(r[8 + ch * 3] | r[9 + ch * 3] << 8);
                if (t > 10) { *liquid = t / 10.0f; break; }
            }
        }
    } else ok = 0;
    return ok;
}

static int writeSpeeds(void)
{
    BYTE d[1 + LK_MAXDEV * 4];
    int n = 0;
    memset(d, 0, sizeof d);
    for (int i = 0; i < g_ndev; i++) {
        if (!g_dev[i].hasSpeed) continue;
        d[1 + n * 4] = (BYTE)g_dev[i].channel;
        d[1 + n * 4 + 2] = (BYTE)g_dev[i].pct;
        n++;
    }
    if (!n) return 1;
    d[0] = (BYTE)n;
    return writeEp(0x18, 0x07, 0x00, d, 1 + n * 4);
}

/* ------------------------------------------------------------------ lighting */
static void hsv(float h, BYTE *rgb)
{
    h = h - floorf(h);
    float r, g, b, f = h * 6 - floorf(h * 6);
    switch ((int)(h * 6) % 6) {
    case 0: r = 1; g = f; b = 0; break;
    case 1: r = 1 - f; g = 1; b = 0; break;
    case 2: r = 0; g = 1; b = f; break;
    case 3: r = 0; g = 1 - f; b = 1; break;
    case 4: r = f; g = 0; b = 1; break;
    default: r = 1; g = 0; b = 1 - f; break;
    }
    rgb[0] = (BYTE)(r * 255); rgb[1] = (BYTE)(g * 255); rgb[2] = (BYTE)(b * 255);
}

int lkFxUsesColor(int fx)
{
    switch (fx) {
    case FX_STATIC: return 1;
    case FX_BREATHE: case FX_SPINNER: case FX_TWINKLE: case FX_PULSE: case FX_STROBE: case FX_RADAR:
    case FX_GRADIENT: case FX_FADE: case FX_POLICE: return 2;
    case FX_RAINBOW: case FX_WAVE: case FX_FIRE: case FX_AURORA: case FX_TEMP: return 3;
    default: return 0;
    }
}

int lkFxBackground(int fx)
{
    return fx == FX_BREATHE || fx == FX_SPINNER || fx == FX_TWINKLE || fx == FX_PULSE || fx == FX_STROBE || fx == FX_RADAR;
}

int lkFxDefaultPalette(int fx)
{
    switch (fx) {
    case FX_FIRE: return PAL_FIRE;
    case FX_AURORA: return PAL_AURORA;
    case FX_TEMP: return PAL_THERMAL;
    default: return PAL_SPECTRUM;
    }
}

int lkPalStops(int pal, const Light *L, unsigned *st)
{
    switch (pal) {
    case PAL_FIRE:    st[0] = 0xB01000; st[1] = 0xFF4A00; st[2] = 0xFFA020; return 3;
    case PAL_AURORA:  st[0] = 0x20E070; st[1] = 0x10C0C0; st[2] = 0x8A40FF; return 3;
    case PAL_OCEAN:   st[0] = 0x0A2AFF; st[1] = 0x0090FF; st[2] = 0x00E0E0; return 3;
    case PAL_SUNSET:  st[0] = 0xFF2A6A; st[1] = 0xFF6A00; st[2] = 0xFFC400; return 3;
    case PAL_ICE:     st[0] = 0xFFFFFF; st[1] = 0x7FE8FF; st[2] = 0x2F7BFF; return 3;
    case PAL_THERMAL: st[0] = 0x2F6BFF; st[1] = 0x30D158; st[2] = 0xFF8A00; st[3] = 0xFF2D2D; return 4;
    case PAL_CUSTOM:  st[0] = L->color; st[1] = L->color2; return 2;
    default: return 0;
    }
}

int lkFxAnimated(int fx)
{
    return fx == FX_BREATHE || fx == FX_SPINNER || fx == FX_GRADIENT || fx == FX_FADE ||
           fx == FX_RAINBOW || fx == FX_WAVE || fx == FX_TWINKLE || fx == FX_FIRE ||
           fx == FX_AURORA || fx == FX_PULSE || fx == FX_POLICE || fx == FX_STROBE || fx == FX_RADAR;
}

static int isFan(const LkDev *d) { return !d->isPump && d->type != 0x06 && d->hasSpeed; }

static const Light *lightFor(const Settings *s, const LkDev *d)
{
    if (s->sync) return &s->all;
    if (s->linkFans && isFan(d)) return &s->fans;
    return &s->ch[d->channel > 0 && d->channel < LK_MAXCH ? d->channel : 0];
}

static int animated(const Settings *s)
{
    for (int i = 0; i < g_ndev; i++)
        if (g_dev[i].leds && lkFxAnimated(lightFor(s, &g_dev[i])->fx)) return 1;
    return 0;
}

static void mixc(unsigned a, unsigned b, float f, float m, BYTE *out)
{
    for (int k = 0; k < 3; k++) {
        int sh = 16 - 8 * k;
        float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
        float v = (ca + (cb - ca) * f) * m;
        out[k] = (BYTE)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

static float frac(double v) { return (float)(v - floor(v)); }

/* speed 0..100 -> multiplier 0.33x .. 3x, 50 = 1x */
static float speedK(int sp)
{
    if (sp > 100) sp = 100;
    return 0.33f * powf(9.0f, sp / 100.0f);
}

static float smoothstep(float x) { return x * x * (3 - 2 * x); }

/* a colour from the light's palette; cyclic palettes loop back to the first stop */
static void palAt(const Light *L, float f, int cyclic, float m, BYTE *c)
{
    unsigned st[4];
    int pal = L->palette ? L->palette : lkFxDefaultPalette(L->fx);
    int n = lkPalStops(pal, L, st);
    if (n == 0) {                                      /* full spectrum */
        hsv(cyclic ? frac(f) : (f < 0 ? 0 : f > 1 ? 1 : f) * 0.83f, c);
        c[0] = (BYTE)(c[0] * m); c[1] = (BYTE)(c[1] * m); c[2] = (BYTE)(c[2] * m);
        return;
    }
    if (cyclic) {
        float u = frac(f) * n;
        int i = (int)u;
        if (i >= n) i = n - 1;
        mixc(st[i], st[(i + 1) % n], smoothstep(u - i), m, c);
    } else {
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        float u = f * (n - 1);
        int i = (int)u;
        if (i >= n - 1) { mixc(st[n - 1], st[n - 1], 0, m, c); return; }
        mixc(st[i], st[i + 1], u - i, m, c);
    }
}

static int buildColors(const Settings *s, double t, BYTE *out)
{
    int n = 0;
    for (int i = 0; i < g_ndev; i++) {
        const LkDev *d = &g_dev[i];
        const Light *L = lightFor(s, d);
        int nl = d->leds ? d->leds : 1;
        float br = L->bright / 100.0f, K = speedK(L->speed);
        double tk = t * K;                             /* time, scaled by the speed slider */
        unsigned fg = L->color, bg = L->color2;
        for (int k = 0; k < d->leds; k++, n += 3) {
            BYTE c[3] = { 0, 0, 0 };
            switch (L->fx) {
            case FX_STATIC: mixc(fg, fg, 0, br, c); break;
            case FX_BREATHE: {                         /* background <-> colour */
                float m = 0.5f - 0.5f * cosf((float)(tk * 6.2831853 / 4.0));
                mixc(bg, fg, m, br, c);
                break;
            }
            case FX_SPINNER: {                         /* a lit arc with a fading tail over the background */
                float head = frac(tk / 1.8) * nl, dist = head - k;
                if (dist < 0) dist += nl;
                float m = 1.0f - dist / (nl * 0.45f);
                mixc(bg, fg, m > 0 ? m * m : 0, br, c);
                break;
            }
            case FX_GRADIENT: {
                float f = 0.5f - 0.5f * cosf(6.2831853f * (frac((double)k / nl + tk / 6.0)));
                mixc(fg, bg, f, br, c);
                break;
            }
            case FX_FADE: {
                float f = 0.5f - 0.5f * cosf((float)(tk * 6.2831853 / 4.0));
                mixc(fg, bg, f, br, c);
                break;
            }
            case FX_RAINBOW: palAt(L, (float)(tk / 9.0), 1, br, c); break;
            case FX_WAVE: palAt(L, (float)(tk / 9.0) + (float)k / nl, 1, br, c); break;
            case FX_TWINKLE: {                         /* LEDs flash at their own rhythm over the background */
                unsigned hsh = (unsigned)(d->channel * 7919 + k * 104729);
                hsh ^= hsh >> 13; hsh *= 0x5bd1e995u; hsh ^= hsh >> 15;
                float ph = (hsh & 0xFFFF) / 65536.0f, rate = 1.1f * (0.6f + ((hsh >> 16) & 0xFF) / 255.0f);
                float w = sinf(6.2831853f * frac(tk * rate + ph));
                float m = 0.12f + 0.88f * (w > 0 ? powf(w, 12) : 0);
                mixc(bg, fg, m, br, c);
                break;
            }
            case FX_TEMP: {                            /* cold end of the palette at 25 C, hot end at 50 C */
                float f = isnan(g_liqForFx) ? 0.5f : (g_liqForFx - 25.0f) / 25.0f;
                palAt(L, f, 0, br, c);
                break;
            }
            case FX_FIRE: {                            /* flickering embers along the palette */
                float ph = (float)(d->channel * 1.7 + k * 2.39);
                float tt = (float)tk;
                float nz = 0.5f + 0.25f * sinf(tt * 6.1f + ph) + 0.15f * sinf(tt * 13.7f + ph * 2.3f) + 0.10f * sinf(tt * 23.3f + ph * 0.7f);
                if (nz < 0) nz = 0;
                if (nz > 1) nz = 1;
                palAt(L, nz, 0, br * (0.35f + 0.65f * nz), c);
                break;
            }
            case FX_AURORA: {                          /* slow curtains flowing through the palette */
                float u = (float)(tk / 9.0) + (float)k / nl * 0.6f + d->channel * 0.13f;
                float m = 0.45f + 0.55f * (0.5f + 0.5f * sinf(6.2831853f * (u * 1.7f + 0.3f)));
                palAt(L, u, 1, br * m, c);
                break;
            }
            case FX_PULSE: {                           /* heartbeat: two quick beats, then rest */
                float p = frac(tk / 1.15);
                float a = expf(-p * 18.0f), b = p > 0.22f ? expf(-(p - 0.22f) * 16.0f) * 0.75f : 0;
                mixc(bg, fg, a > b ? a : b, br, c);
                break;
            }
            case FX_POLICE: {                          /* halves flash in turn, three blinks each */
                float p = frac(tk / 1.0);
                int half = k < nl / 2, firstHalf = p < 0.5f;
                float q = frac(p * 6.0);
                float m = (half == firstHalf && q < 0.55f) ? 1.0f : 0.0f;
                unsigned col = half ? fg : bg;
                mixc(col, col, 0, br * m, c);
                break;
            }
            case FX_RADAR: {                           /* a sweep going round clockwise; what it passed fades slowly */
                /* every ring uses the same clock, so the pump and the fans sweep together */
                float head = frac(tk / 2.4) * nl;
                float dist = head - k;                 /* how far behind the sweep this LED is, in LEDs */
                if (dist < 0) dist += nl;
                float d = dist / nl;                   /* 0 = just lit, 1 = about to be lit again */
                float m = dist < 1.0f ? 1.0f : 0.10f + 0.80f * powf(1.0f - d, 2.2f);
                mixc(bg, fg, m, br, c);
                break;
            }
            case FX_STROBE: mixc(bg, fg, frac(tk / 0.5) < 0.12f ? 1.0f : 0.0f, br, c); break;
            default: break;
            }
            out[n] = c[0]; out[n + 1] = c[1]; out[n + 2] = c[2];
        }
    }
    return n;
}


/* ------------------------------------------------------------------ LED heat (2.9.92)
 * The pump cap's LEDs sit next to the liquid sensor and warm it by several degrees. Heat per LED is about the sum of its
 * three dies, each ~ (value/255)^gamma, so three measurements (red, green, blue alone at full) and a 50% white check
 * give the heat of any colour and brightness. Panel draws every effect itself, so it knows the colours at every frame. */
static LedCal g_cal;                           /* under g_cs */
static int g_started;                          /* lkStart ran (g_cs exists) */
static volatile LONG g_corrOn;                 /* take the LED heat off the liquid (the user's switch, off by default) */
static float g_duty[3] = { NAN, NAN, NAN };     /* the pump LEDs' mean value per channel (0..1), averaged over ~2 min */
static ULONGLONG g_dutyAt;

/* the pump devices' mean R, G, B (0..1) in a frame laid out like buildColors' */
static int pumpDuty(const BYTE *rgb, float *d)
{
    int n = 0, cnt = 0;
    double sum[3] = { 0, 0, 0 };
    for (int i = 0; i < g_ndev; i++) {
        const LkDev *dv = &g_dev[i];
        for (int k = 0; k < dv->leds; k++, n += 3)
            if (dv->isPump) { sum[0] += rgb[n]; sum[1] += rgb[n + 1]; sum[2] += rgb[n + 2]; cnt++; }
    }
    if (!cnt) return 0;
    for (int c = 0; c < 3; c++) d[c] = (float)(sum[c] / (255.0 * cnt));
    return cnt;
}

static void dutyUpdate(const BYTE *rgb, ULONGLONG tick)
{
    float d[3];
    if (!pumpDuty(rgb, d)) return;
    float dt = g_dutyAt ? (float)(tick - g_dutyAt) / 1000.0f : 0;
    g_dutyAt = tick;
    float a = dt > 0 ? 1.0f - expf(-dt / 120.0f) : 1.0f;   /* ~2 min, about how slowly the sensor follows */
    for (int c = 0; c < 3; c++) g_duty[c] = isnan(g_duty[c]) ? d[c] : g_duty[c] + (d[c] - g_duty[c]) * a;
}

static float ledHeat(void)
{
    LedCal c;
    EnterCriticalSection(&g_cs);
    c = g_cal;
    LeaveCriticalSection(&g_cs);
    if (!c.valid || c.ver != 2 || isnan(g_duty[0])) return 0;
    /* measured, not assumed: heat against the total light T = R + G + B (0..3, each 0..1), through the measured points
     * T 0 -> 0, T 1 -> one colour at full (the mean of the three), T 1.5 -> white 50%, T 3 -> white 100%, straight
     * lines between them. Then weighted by which colours are lit (the three measured within a few tenths of each other). */
    float T = g_duty[0] + g_duty[1] + g_duty[2];
    if (T < 0.003f) return 0;
    float km = (c.k[0] + c.k[1] + c.k[2]) / 3, t50 = 3 * 128.0f / 255.0f;
    float h;
    if (T <= 1) h = km * T;
    else if (T <= t50) h = km + (c.h50 - km) * (T - 1) / (t50 - 1);
    else h = c.h50 + (c.h100 - c.h50) * (T - t50) / (3 - t50);
    if (km > 0.2f) h *= (c.k[0] * g_duty[0] + c.k[1] * g_duty[1] + c.k[2] * g_duty[2]) / (km * T);
    return h > 0 ? h : 0;
}

/* the test: off, red, green, blue, white 50%, white 100%, off again (the two offs give the room's drift, taken off the others) */
#define CAL_N 7
static const BYTE kCalRGB[CAL_N][3] = { { 0, 0, 0 }, { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 128, 128, 128 }, { 255, 255, 255 }, { 0, 0, 0 } };
static const wchar_t *const kCalName[CAL_N] = { L"LEDs off", L"Red", L"Green", L"Blue", L"White 50%", L"White 100%", L"LEDs off again" };
#define CAL_MIN_S   300                        /* every step at least 5 min: the sensor warms with a long tail */
#define CAL_MAX_S   3600                       /* a step still moving after 60 min: its end worked out from its curve (2.9.97) */
#define CAL_WIN     240                        /* judged on the last 4 min: a least-squares line through every reading (2.9.96) */
static volatile LONG g_calReq;                 /* 1 start, 2 cancel */
static LkCalStatus g_calSt;                      /* under g_cs */
static struct {
    int on, step, unsettled;
    ULONGLONG stepAt, startAt;
    float ring[CAL_MAX_S + 8];
    int nring;
    float val[CAL_N];
    ULONGLONG at[CAL_N];                         /* wall clock, ms (so a test can carry on after Panel restarts) */
    int est[CAL_N];
    float pump, fan, cpu0, frozen, slope;
    int cpuHot;
} g_c;

static ULONGLONG wallMs(void)
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000;
}

/* where a step's reading is heading. A sensor warmed (or cooled) by a steady source approaches its end like
 * y = end - B e^(-t/tau): with three averages a fixed time apart, end = y3 + (y3 - y2)^2 / ((y2 - y1) - (y3 - y2)).
 * Used only on a clear, slowing curve; otherwise (or when it lands far off) the last minute as read. */
static float calFinal(const float *r, int n, int *est)
{
    int m = n < 60 ? n : 60;
    double last = 0;
    for (int i = n - m; i < n; i++) last += r[i];
    last /= m;
    *est = 0;
    if (n < 360) return (float)last;
    int p1 = 120, p3 = n - 60, p2 = (p1 + p3) / 2;
    double y[3] = { 0, 0, 0 };
    int ps[3] = { p1, p2, p3 };
    for (int k = 0; k < 3; k++) { for (int i = 0; i < 60; i++) y[k] += r[ps[k] + i]; y[k] /= 60; }
    double d1 = y[1] - y[0], d2 = y[2] - y[1];
    if (fabs(d1) < 0.15 || d1 * d2 <= 0 || fabs(d2) >= fabs(d1) * 0.75) return (float)last;   /* clearly slowing only */
    double extra = d2 * d2 / (d1 - d2), cap = fabs(y[2] - y[0]);
    if (cap > 1.5) cap = 1.5;                       /* never more than the step already moved (tested on noisy curves) */
    if (fabs(extra) > cap || extra * d2 < 0) return (float)last;
    if (fabs(extra) >= 0.05) *est = 1;
    return (float)(y[2] + extra);
}

/* an unfinished test, kept in the registry after each step so it can carry on after Panel restarts (an update, a crash) */
#define CAL_KEY L"Software\\TitanControl"
typedef struct { unsigned ver; int step; float val[CAL_N]; ULONGLONG at[CAL_N]; int est[CAL_N]; float pump, fan; ULONGLONG savedAt; } CalSave;
static void calSave(int keep)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, CAL_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (!keep) RegDeleteValueW(k, L"LedCalRun");
    else {
        CalSave c = { 2, g_c.step, { 0 }, { 0 }, { 0 }, g_c.pump, g_c.fan, wallMs() };
        memcpy(c.val, g_c.val, sizeof c.val); memcpy(c.at, g_c.at, sizeof c.at); memcpy(c.est, g_c.est, sizeof c.est);
        RegSetValueExW(k, L"LedCalRun", 0, REG_BINARY, (const BYTE *)&c, sizeof c);
    }
    RegCloseKey(k);
}
static int calLoad(CalSave *c)
{
    HKEY k;
    DWORD type, sz = sizeof *c;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CAL_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    ok = RegQueryValueExW(k, L"LedCalRun", NULL, &type, (BYTE *)c, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof *c &&
         c->ver == 2 && c->step >= 1 && c->step < CAL_N && wallMs() - c->savedAt < 3ull * 3600 * 1000;   /* at most 3 h old */
    RegCloseKey(k);
    return ok;
}

static void calMsg(int state, const wchar_t *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    EnterCriticalSection(&g_cs);
    g_calSt.state = state;
    vswprintf(g_calSt.msg, 120, fmt, ap);
    LeaveCriticalSection(&g_cs);
    va_end(ap);
}

static void calStop(int state, const wchar_t *why)
{
    if (state == CAL_DONE || state == CAL_IDLE) calSave(0);   /* finished or cancelled: nothing to carry on with */
    g_c.on = 0;
    calMsg(state, L"%ls", why);
    InterlockedExchange(&g_setDirty, 1);       /* the user's lighting back */
}

/* one second of the test, with the raw liquid reading; returns 1 while it runs */
static int calTick(ULONGLONG tick, float raw, float cpu)
{
    if (!g_c.on) return 0;
    if (isnan(raw)) { calStop(CAL_FAILED, L"Stopped: no liquid reading from the AIO"); return 0; }
    if (!isnan(cpu)) {
        if (isnan(g_c.cpu0)) g_c.cpu0 = cpu;
        g_c.cpuHot = cpu > g_c.cpu0 + 15 ? g_c.cpuHot + 1 : 0;
        if (g_c.cpuHot >= 10) { calStop(CAL_FAILED, L"Stopped: the PC got busy (CPU heating up). Run it again at idle."); return 0; }
    }
    if (g_c.nring < CAL_MAX_S + 8) g_c.ring[g_c.nring++] = raw;
    int secs = (int)((tick - g_c.stepAt) / 1000);
    float spread = 0;
    int settled = 0;
    if (g_c.nring >= CAL_WIN) {                   /* the slope of a straight line through the last 3 min, every reading */
        float mn = 1e9f, mx = -1e9f;
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (int i = 0; i < CAL_WIN; i++) {
            float v = g_c.ring[g_c.nring - CAL_WIN + i];
            mn = fminf(mn, v); mx = fmaxf(mx, v);
            sx += i; sy += v; sxx += (double)i * i; sxy += (double)i * v;
        }
        double den = CAL_WIN * sxx - sx * sx;
        double b1 = den > 0 ? (CAL_WIN * sxy - sx * sy) / den : 0, b0 = (sy - b1 * sx) / CAL_WIN;
        float slope = (float)b1 * 60.0f;              /* C per minute */
        double rss = 0;                               /* the sensor's own jitter around that line */
        for (int i = 0; i < CAL_WIN; i++) { double e = g_c.ring[g_c.nring - CAL_WIN + i] - (b0 + b1 * i); rss += e * e; }
        float noise = (float)sqrt(rss / CAL_WIN);
        spread = mx - mn;
        /* settled: no real trend left. The sensor jumps by a step or two (0.1-0.3 C) on its own: that is not a trend.
         * A slow drift of the room is fine too: the two "off" steps take it out. So: under 0.05 C/min, or, once a step has
         * run 10 min, under 0.08 C/min (what is left of the warming then is a few tenths at most). */
        settled = noise <= 0.2f && (fabsf(slope) <= 0.05f || (secs >= 600 && fabsf(slope) <= 0.08f));
        g_c.slope = slope;
    }
    EnterCriticalSection(&g_cs);
    g_calSt.step = g_c.step; g_calSt.nsteps = CAL_N; g_calSt.secs = (int)((tick - g_c.startAt) / 1000); g_calSt.stepSecs = secs;
    g_calSt.raw = raw; g_calSt.spread = spread;
    if (g_c.nring >= CAL_WIN)
        swprintf(g_calSt.msg, 120, L"Step %d of %d \x00B7 %ls \x00B7 sensor %.1f\x00B0, moving %+.2f\x00B0/min%ls", g_c.step + 1, CAL_N,
                 kCalName[g_c.step], raw, g_c.slope, secs < CAL_MIN_S ? L"" : settled ? L" \x00B7 settled" : L" \x00B7 waiting");
    else swprintf(g_calSt.msg, 120, L"Step %d of %d \x00B7 %ls \x00B7 sensor %.1f\x00B0", g_c.step + 1, CAL_N, kCalName[g_c.step], raw);
    LeaveCriticalSection(&g_cs);
    if (secs < CAL_MIN_S || (!settled && secs < CAL_MAX_S)) return 1;

    /* this step's value: where its curve was heading (the last minute when the curve is not clear) */
    g_c.val[g_c.step] = calFinal(g_c.ring, g_c.nring, &g_c.est[g_c.step]);
    g_c.at[g_c.step] = wallMs();
    if (!settled) g_c.unsettled++;
    EnterCriticalSection(&g_cs);
    g_calSt.done = g_c.step + 1;
    memcpy(g_calSt.val, g_c.val, sizeof g_calSt.val);
    memcpy(g_calSt.estimated, g_c.est, sizeof g_calSt.estimated);
    LeaveCriticalSection(&g_cs);
    if (++g_c.step < CAL_N) {
        calSave(1);
        g_c.stepAt = tick;
        g_c.nring = 0;
        InterlockedExchange(&g_setDirty, 1);
        return 1;
    }

    /* the result: each colour against the idle line between the two offs */
    double t0 = (double)g_c.at[0], t5 = (double)g_c.at[CAL_N - 1];
    float off0 = g_c.val[0], off5 = g_c.val[CAL_N - 1], k[3], w50, w100;
#define BASE(i) (off0 + (off5 - off0) * (float)(((double)g_c.at[i] - t0) / (t5 - t0)))
    for (int c = 0; c < 3; c++) k[c] = g_c.val[1 + c] - BASE(1 + c);
    w50 = g_c.val[4] - BASE(4);
    w100 = g_c.val[5] - BASE(5);
#undef BASE
    float drift = off5 - off0;
    if (k[0] < -0.6f || k[1] < -0.6f || k[2] < -0.6f || w50 < -0.6f || w100 < -0.6f || fabsf(drift) > 2.5f) {
        calStop(CAL_FAILED, L"Stopped: the readings drifted too much (room temperature changing?). Run it again later.");
        return 0;
    }
    for (int c = 0; c < 3; c++) if (k[c] < 0) k[c] = 0;
    if (w50 < 0) w50 = 0;
    if (w100 < 0) w100 = 0;
    LedCal c = { 2, { k[0], k[1], k[2] }, w50, w100, g_c.pump, drift, 1 };
    EnterCriticalSection(&g_cs);
    g_cal = c;
    LeaveCriticalSection(&g_cs);
    wchar_t r[120];
    swprintf(r, 120, L"Done: red +%.1f\x00B0, green +%.1f\x00B0, blue +%.1f\x00B0, white 50%% +%.1f\x00B0, white 100%% +%.1f\x00B0 \x00B7 room drift %+.1f\x00B0",
             k[0], k[1], k[2], w50, w100, drift);
    calStop(CAL_DONE, r);
    return 0;
}

/* during the test the pump's LEDs show the step's colour, everything else is dark */
static void calColors(BYTE *rgb)
{
    int n = 0;
    for (int i = 0; i < g_ndev; i++) {
        const LkDev *dv = &g_dev[i];
        for (int k = 0; k < dv->leds; k++, n += 3) {
            const BYTE *c = dv->isPump ? kCalRGB[g_c.step] : kCalRGB[0];
            rgb[n] = c[0]; rgb[n + 1] = c[1]; rgb[n + 2] = c[2];
        }
    }
}

/* ------------------------------------------------------------------ iCUE detection */
static int icueRunning(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = { sizeof pe };
    int found = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        if (!lstrcmpiW(pe.szExeFile, L"iCUE.exe") || !lstrcmpiW(pe.szExeFile, L"iCUEDevicePluginHost.exe")) found = 1;
    CloseHandle(snap);
    return found;
}

/* ------------------------------------------------------------------ CPU temperature (LibreHardwareMonitor) */
static float findSensor(const char *js, const char *name)
{
    char pat[64];
    wsprintfA(pat, "\"%s\"", name);
    const char *p = strstr(js, pat);
    if (!p) return NAN;
    const char *next = strstr(p + 1, "\"Text\"");
    const char *rv = strstr(p, "\"RawValue\"");
    if (!rv || (next && rv > next)) return NAN;
    rv = strchr(rv + 10, ':');
    if (!rv) return NAN;
    rv++;
    while (*rv == ' ' || *rv == '"') rv++;
    char nb[24];
    int k = 0;
    while (k < 23 && ((*rv >= '0' && *rv <= '9') || *rv == '.' || *rv == ',' || *rv == '-')) nb[k++] = *rv == ',' ? '.' : *rv, rv++;
    nb[k] = 0;
    char *end;
    float v = strtof(nb, &end);
    return end != nb && v > 0 && v < 130 ? v : NAN;
}

/* Direct CPU temperature via the PawnIO driver (the one LibreHardwareMonitor
 * installs) and its signed AMDFamily17 module, embedded as resource 2. Reads
 * THM_TCON_CUR_TMP over SMN, exactly like LibreHardwareMonitor. Needs admin. */
#define PIO_DEVTYPE   (41394u << 16)
#define PIO_LOAD      (PIO_DEVTYPE | (0x821u << 2))
#define PIO_EXECUTE   (PIO_DEVTYPE | (0x841u << 2))

static HANDLE g_pio = INVALID_HANDLE_VALUE, g_pciMutex;

static int pioOpen(void)
{
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(2), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    const void *bin = g ? LockResource(g) : NULL;
    DWORD sz = r ? SizeofResource(NULL, r) : 0, ret = 0;
    if (!bin || !sz) return 0;
    HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    if (!DeviceIoControl(h, PIO_LOAD, (void *)bin, sz, NULL, 0, &ret, NULL)) { CloseHandle(h); return 0; }
    g_pio = h;
    if (!g_pciMutex) g_pciMutex = CreateMutexW(NULL, FALSE, L"Global\\Access_PCI");
    return 1;
}

static int pioReadSmn(unsigned addr, unsigned *val)
{
    BYTE in[32 + 8];
    unsigned long long out = 0, a = addr;
    DWORD ret = 0;
    memset(in, 0, sizeof in);
    memcpy(in, "ioctl_read_smn", 14);
    memcpy(in + 32, &a, 8);
    DWORD w = g_pciMutex ? WaitForSingleObject(g_pciMutex, 20) : WAIT_OBJECT_0;
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) return 0;
    BOOL ok = DeviceIoControl(g_pio, PIO_EXECUTE, in, sizeof in, &out, sizeof out, &ret, NULL);
    if (g_pciMutex) ReleaseMutex(g_pciMutex);
    if (!ok || ret < 8) return 0;
    *val = (unsigned)out;
    return 1;
}

static float pioCpuTemp(void)
{
    unsigned v;
    if (g_pio == INVALID_HANDLE_VALUE || !pioReadSmn(0x00059800, &v)) return NAN;
    int off49 = (v & 0x80000) || (v & 0x30000) == 0x30000;
    float t = (v >> 21) * 0.125f;
    if (off49) t -= 49.0f;
    return t > 0 && t < 125 ? t : NAN;
}

static DWORD WINAPI cpuWorker(LPVOID unused)
{
    (void)unused;
    HINTERNET ses = NULL;
    char *buf = NULL;
    int cap = 0;
    ULONGLONG nextPio = GetTickCount64();
    while (WaitForSingleObject(g_stop, 1000) == WAIT_TIMEOUT) {
        float t = NAN;
        int src = CPU_NONE;
        if (g_pio == INVALID_HANDLE_VALUE && GetTickCount64() >= nextPio) {
            nextPio = GetTickCount64() + 30000;
            pioOpen();
        }
        if (g_pio != INVALID_HANDLE_VALUE) {
            t = pioCpuTemp();
            if (!isnan(t)) src = CPU_PAWNIO;
        }
        if (isnan(t)) {                                /* fall back to LibreHardwareMonitor's web server */
            if (!ses) {
                ses = WinHttpOpen(L"TitanControl/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
                if (ses) WinHttpSetTimeouts(ses, 500, 500, 500, 1000);
            }
            HINTERNET con = ses ? WinHttpConnect(ses, L"127.0.0.1", 8085, 0) : NULL;
            HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", L"/data.json", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : NULL;
            if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, NULL)) {
                int n = 0;
                for (;;) {
                    DWORD avail = 0, got = 0;
                    if (!WinHttpQueryDataAvailable(req, &avail) || !avail) break;
                    if (n + (int)avail + 1 > cap) {
                        int nc = (n + (int)avail + 1) * 2;
                        char *nb = realloc(buf, nc);
                        if (!nb) break;
                        buf = nb; cap = nc;
                    }
                    if (!WinHttpReadData(req, buf + n, avail, &got) || !got) break;
                    n += (int)got;
                    if (n > 8 * 1024 * 1024) break;
                }
                if (n > 2) {
                    buf[n] = 0;
                    t = findSensor(buf, "Core (Tctl/Tdie)");
                    if (isnan(t)) t = findSensor(buf, "CPU Package");
                    if (isnan(t)) t = findSensor(buf, "Core (Tctl)");
                    if (!isnan(t)) src = CPU_LHM;
                }
            }
            if (req) WinHttpCloseHandle(req);
            if (con) WinHttpCloseHandle(con);
        }
        EnterCriticalSection(&g_cs);
        g_cpuTemp = t;
        g_cpuSrc = src;
        g_cpuTime = GetTickCount64();
        LeaveCriticalSection(&g_cs);
    }
    free(buf);
    if (ses) WinHttpCloseHandle(ses);
    if (g_pio != INVALID_HANDLE_VALUE) CloseHandle(g_pio);
    return 0;
}

/* ------------------------------------------------------------------ control thread */
static volatile LONG g_fanMan = -1;            /* Fans tab: the radiator fans run at least this (-1 = off) */
#define FAN_MANUAL_LIMIT 50.0f                 /* liquid at/above this: the override ends, the curve has it alone */

void lkSetFanManual(int pct)
{
    if (pct > 100) pct = 100;
    InterlockedExchange(&g_fanMan, pct < 0 ? -1 : pct);
}

static void publish(int state)
{
    EnterCriticalSection(&g_cs);
    g_st.state = state;
    lstrcpyW(g_st.fw, g_fw);
    lstrcpyW(g_st.aioName, g_aio);
    g_st.ndev = state == LK_OK ? g_ndev : 0;
    memcpy(g_st.dev, g_dev, sizeof g_dev);
    g_st.cpu = GetTickCount64() - g_cpuTime <= 3000 ? g_cpuTemp : NAN;
    g_st.cpuSrc = g_cpuSrc;
    LeaveCriticalSection(&g_cs);
    if (g_notify) PostMessageW(g_notify, g_msg, 0, 0);
}

/* hand the hub back to its own (hardware) mode. Tried a few times: if it is left
 * in software mode with nobody talking to it, its watchdog runs every fan at
 * 100% until it gives up and reverts by itself. */
static void releaseHub(void)
{
    if (g_h == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < 3; i++) if (sendModeHardware()) break;
    hidClose();
}

static LONG WINAPI crashFilter(EXCEPTION_POINTERS *e)
{
    (void)e;
    releaseHub();
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    static BYTE rgb[3 * LK_MAXLEDS];
    Settings s;
    int open = 0, lastIcue = 0, crit = 0;
    ULONGLONG now0 = GetTickCount64();
    ULONGLONG nextSensors = now0, nextIcue = now0, nextColor = now0, nextRetry = now0, icueGoneAt = 0;
    float smooth = NAN, curFan = NAN, curPump = NAN;
    int lastSensor = -1;
    ULONGLONG cpuMissingSince = 0, liqMissingSince = 0;
    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    g_ovR.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ovW.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    for (;;) {
        EnterCriticalSection(&g_cs);
        s = g_set;
        LeaveCriticalSection(&g_cs);
        int anim = open && animated(&s);
        if (WaitForSingleObject(g_stop, open ? (anim ? 30 : 100) : 250) != WAIT_TIMEOUT) break;
        ULONGLONG tick = GetTickCount64();

        if (g_paused) {                               /* PC going to sleep */
            if (g_c.on) calStop(CAL_FAILED, L"Stopped: the PC went to sleep");
            if (open) { releaseHub(); open = 0; }
            SetEvent(g_pausedAck);
            continue;
        }
        if (g_resumeAt) {                             /* just woke up: start clean a moment later */
            if (open) { hidClose(); open = 0; }       /* the hub was reset by the sleep */
            nextRetry = g_resumeAt;
            g_resumeAt = 0;
        }

        if (tick >= nextIcue) {
            nextIcue = tick + 2000;
            int was = lastIcue;
            lastIcue = icueRunning();
            if (was && !lastIcue) icueGoneAt = tick;
        }
        if (lastIcue) {                               /* never fight iCUE */
            if (g_c.on) calStop(CAL_FAILED, L"Stopped: iCUE started");
            if (open) { releaseHub(); open = 0; }
            publish(LK_ICUE);
            continue;
        }
        if (!open) {
            if (tick < nextRetry) continue;
            if (icueGoneAt && tick - icueGoneAt < 3000) continue;   /* let iCUE let go first */
            nextRetry = tick + 2000;
            g_ioErr = 0;
            if (!hidOpen()) { publish(LK_NOTFOUND); continue; }
            if (!hubInit()) { releaseHub(); publish(LK_ERROR); continue; }
            open = 1;
            curFan = curPump = NAN;
            nextSensors = tick;
            nextColor = tick;
            InterlockedExchange(&g_setDirty, 1);
        }
        g_ioErr = 0;

        /* LED heat test: start / cancel */
        {
            LONG rq = InterlockedExchange(&g_calReq, 0);
            if (rq == 2 && g_c.on) calStop(CAL_IDLE, L"Cancelled");
            if (rq == 4) calSave(0);
            if (rq == 3 && !g_c.on) {
                CalSave cv;
                if (calLoad(&cv)) {
                    memset(&g_c, 0, sizeof g_c);
                    g_c.on = 1; g_c.startAt = g_c.stepAt = tick;
                    g_c.step = cv.step; g_c.pump = cv.pump; g_c.fan = cv.fan; g_c.cpu0 = NAN;
                    memcpy(g_c.val, cv.val, sizeof g_c.val); memcpy(g_c.at, cv.at, sizeof g_c.at); memcpy(g_c.est, cv.est, sizeof g_c.est);
                    g_c.frozen = g_st.liquid;
                    EnterCriticalSection(&g_cs);
                    g_calSt.done = cv.step;
                    memcpy(g_calSt.val, cv.val, sizeof g_calSt.val);
                    memcpy(g_calSt.estimated, cv.est, sizeof g_calSt.estimated);
                    LeaveCriticalSection(&g_cs);
                    calMsg(CAL_RUNNING, L"Step %d of %d \x00B7 %ls \x00B7 carrying on", cv.step + 1, CAL_N, kCalName[cv.step]);
                    InterlockedExchange(&g_setDirty, 1);
                }
            }
            if (rq == 1 && !g_c.on) {
                calSave(0);
                EnterCriticalSection(&g_cs);
                g_calSt.done = 0;
                LeaveCriticalSection(&g_cs);
                memset(&g_c, 0, sizeof g_c);
                g_c.on = 1; g_c.startAt = g_c.stepAt = tick;
                g_c.pump = isnan(curPump) ? 70.0f : curPump; g_c.fan = curFan; g_c.cpu0 = NAN;
                g_c.frozen = g_st.liquid;
                calMsg(CAL_RUNNING, L"Step 1 of %d \x00B7 LEDs off \x00B7 warming up", CAL_N);
                InterlockedExchange(&g_setDirty, 1);
            }
        }

        /* lighting: every frame when animated, else on change and once a second */
        QueryPerformanceCounter(&now);
        double t = (double)(now.QuadPart - t0.QuadPart) / freq.QuadPart;
        if (anim || InterlockedExchange(&g_setDirty, 0) || tick >= nextColor) {
            int n = buildColors(&s, t, rgb);
            if (g_c.on) calColors(rgb);
            if (n) { writeColor(rgb, n); dutyUpdate(rgb, tick); }
            nextColor = tick + 1000;
        }

        /* sensors and curves once a second, or right away after a curve edit */
        if (InterlockedExchange(&g_speedDirty, 0)) { nextSensors = tick; curFan = curPump = NAN; }
        if (tick >= nextSensors) {
            nextSensors = tick + 1000;
            float liquid = NAN;
            readSensors(&liquid);
            float raw = liquid;
            EnterCriticalSection(&g_cs);
            float cpu = tick - g_cpuTime <= 3000 ? g_cpuTemp : NAN;   /* a stale reading counts as none */
            LeaveCriticalSection(&g_cs);
            /* the LEDs' heat taken off (2.9.92); during the test the curves see the liquid as it was when it began */
            int calOn = calTick(tick, raw, cpu);
            float heat = calOn || isnan(raw) ? 0 : ledHeat();
            if (!isnan(raw)) liquid = g_corrOn ? raw - heat : raw;
            if (calOn && !isnan(g_c.frozen)) liquid = g_c.frozen;
            g_liqForFx = liquid;

            const Profile *p = &s.prof[s.active < s.nprof ? s.active : 0];
            int sensor = p->sensor ? SENS_CPU : SENS_LIQUID, fallback = 0;
            if (sensor != lastSensor) { smooth = NAN; lastSensor = sensor; }
            float src = sensor == SENS_CPU ? cpu : liquid;
            { float sl = g_simLiq; if (sensor == SENS_LIQUID && !isnan(sl) && !isnan(src) && sl > src) src = sl; }   /* the simulator (2.9.118) */
            if (sensor == SENS_CPU && isnan(cpu)) {
                if (!cpuMissingSince) cpuMissingSince = tick;
                if (tick - cpuMissingSince > 5000) fallback = 1;
            } else cpuMissingSince = 0;
            if (isnan(liquid)) { if (!liqMissingSince) liqMissingSince = tick; }
            else liqMissingSince = 0;

            int tf, tp;
            if (fallback) {                            /* CPU sensor gone: safe liquid curve */
                static const unsigned char lx[] = { 25, 30, 35, 40, 45, 50 };
                static const unsigned char ff[] = { 35, 45, 60, 80, 100, 100 }, fp[] = { 80, 80, 90, 100, 100, 100 };
                Curve cf, cpc;
                lkMkCurve(&cf, 6, lx, ff);
                lkMkCurve(&cpc, 6, lx, fp);
                tf = lkCurve(&cf, liquid);
                tp = lkCurve(&cpc, liquid);
                src = liquid;
                smooth = NAN;
            } else {
                if (!isnan(src)) smooth = isnan(smooth) ? src : smooth + (src - smooth) * (sensor == SENS_CPU ? 0.3f : 0.6f);
                tf = lkCurve(&p->fan, smooth);
                tp = p->pumpMode >= PUMP_QUIET && p->pumpMode <= PUMP_EXTREME ? LK_PUMP_FIXED[p->pumpMode]
                                                                              : lkCurve(&p->pump, smooth);
            }
            if (tf < FAN_MIN) tf = FAN_MIN;
            if (tf > 100) tf = 100;
            if (tp < PUMP_MIN) tp = PUMP_MIN;
            if (tp > 100) tp = 100;
            if (calOn) {                                /* the test: pump and hub fans held where they were */
                tp = (int)(g_c.pump + 0.5f);
                if (!isnan(g_c.fan)) tf = (int)(g_c.fan + 0.5f);
            }

            /* Fans tab override: only ever faster than the curve; never in the fallback, gone above 50 C liquid */
            int curveFan = tf;
            {
                LONG m = g_fanMan;
                if (m >= 0 && (fallback || isnan(liquid) || liquid >= FAN_MANUAL_LIMIT)) { InterlockedExchange(&g_fanMan, -1); m = -1; }
                if (m > tf) tf = (int)m;
            }

            /* safety: hot liquid (with hysteresis) or no liquid reading */
            if (!isnan(raw)) {                          /* on the sensor as read: never lower than the truth */
                if (raw >= CRIT_LIQ) crit = 1;
                else if (raw < (float)LK_CRIT_CLR) crit = 0;
            }
            if (crit) { tf = 100; tp = 100; }
            if (isnan(liquid)) {
                tp = 100;
                if (liqMissingSince && tick - liqMissingSince > 5000) tf = 100;
            }

            /* ramp: up fast, down gently, so fans don't hunt */
            if (isnan(curFan) || crit) curFan = (float)tf;
            else if (tf > curFan) curFan = fminf((float)tf, curFan + 10);
            else curFan = fmaxf((float)tf, curFan - 3);
            if (isnan(curPump) || crit) curPump = (float)tp;
            else if (tp > curPump) curPump = fminf((float)tp, curPump + 10);
            else curPump = fmaxf((float)tp, curPump - 3);

            for (int i = 0; i < g_ndev; i++)
                g_dev[i].pct = g_dev[i].isPump ? (int)(curPump + 0.5f) : (int)(curFan + 0.5f);
            if (!writeSpeeds()) { sendModeSoftware(); openColor(); InterlockedExchange(&g_setDirty, 1); }   /* hub dropped back to hardware mode */

            EnterCriticalSection(&g_cs);
            g_st.liquid = liquid;
            g_st.liquidRaw = raw;
            g_st.ledHeat = heat;
            g_st.ledCorr = (int)g_corrOn;
            g_st.fanPct = (int)(curFan + 0.5f);
            g_st.pumpPct = (int)(curPump + 0.5f);
            g_st.sensorUsed = isnan(smooth) ? src : smooth;
            g_st.sensorFallback = fallback;
            g_st.fanManual = (int)g_fanMan;
            g_st.fanCurvePct = curveFan;
            LeaveCriticalSection(&g_cs);
            publish(LK_OK);
        }
        if (g_ioErr > 3) {                            /* unplugged or not answering */
            if (g_c.on) calStop(CAL_FAILED, L"Stopped: the hub stopped answering");
            releaseHub();
            open = 0;
            nextRetry = tick + 2000;
            publish(LK_SEARCHING);
        }
    }
    if (open) releaseHub();                           /* straight back to the hub's own settings: no 100% spike */
    return 0;
}

/* ------------------------------------------------------------------ API */
void lkStart(HWND notify, UINT msg)
{
    InitializeCriticalSection(&g_cs);
    g_started = 1;
    g_notify = notify;
    g_msg = msg;
    g_st.liquid = g_st.cpu = g_st.sensorUsed = g_st.liquidRaw = NAN;
    g_st.fanManual = -1;
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_pausedAck = CreateEventW(NULL, TRUE, FALSE, NULL);
    SetUnhandledExceptionFilter(crashFilter);
    g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    g_cpuThread = CreateThread(NULL, 0, cpuWorker, NULL, 0, NULL);
}

void lkSetSettings(const Settings *s)
{
    if (!g_stop) { g_set = *s; return; }
    EnterCriticalSection(&g_cs);
    /* only a curve change restarts the speed ramp, not a colour change */
    int curves = s->active != g_set.active || s->nprof != g_set.nprof ||
                 (s->active < LK_MAXPROF && memcmp(&s->prof[s->active], &g_set.prof[s->active], sizeof(Profile)));
    g_set = *s;
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_setDirty, 1);
    if (curves) InterlockedExchange(&g_speedDirty, 1);
}

void lkSuspend(void)
{
    if (!g_stop) return;
    ResetEvent(g_pausedAck);
    InterlockedExchange(&g_paused, 1);
    WaitForSingleObject(g_pausedAck, 3000);
}

void lkResume(void)
{
    if (!g_stop) return;
    g_resumeAt = GetTickCount64() + 3000;
    InterlockedExchange(&g_paused, 0);
}

void lkSetLedCal(const LedCal *c) { if (!g_started) return; EnterCriticalSection(&g_cs); g_cal = *c; LeaveCriticalSection(&g_cs); }
void lkGetLedCal(LedCal *c)
{
    if (!g_started) { memset(c, 0, sizeof *c); return; }
    EnterCriticalSection(&g_cs); *c = g_cal; LeaveCriticalSection(&g_cs);
}
void lkCalStart(void) { InterlockedExchange(&g_calReq, 1); }
void lkSetLedCorr(int on) { InterlockedExchange(&g_corrOn, on ? 1 : 0); }
void lkSimulateLiquid(float t) { g_simLiq = t; }
void lkCalResume(void) { InterlockedExchange(&g_calReq, 3); }
void lkCalDiscard(void) { InterlockedExchange(&g_calReq, 4); }
int lkCalSaved(int *step, int *ageMin)
{
    CalSave c;
    if (g_c.on || !calLoad(&c)) return 0;
    if (step) *step = c.step;
    if (ageMin) *ageMin = (int)((wallMs() - c.savedAt) / 60000);
    return 1;
}
void lkCalCancel(void) { InterlockedExchange(&g_calReq, 2); }
void lkCalGet(LkCalStatus *st)
{
    if (!g_started) { memset(st, 0, sizeof *st); return; }
    EnterCriticalSection(&g_cs);
    *st = g_calSt;
    if (st->state == CAL_RUNNING && !g_c.on) st->state = CAL_IDLE;
    LeaveCriticalSection(&g_cs);
}

void lkGetStatus(LkStatus *st)
{
    EnterCriticalSection(&g_cs);
    *st = g_st;
    LeaveCriticalSection(&g_cs);
}

void lkStop(void)
{
    if (!g_stop) return;
    SetEvent(g_stop);
    if (g_thread) { WaitForSingleObject(g_thread, 5000); CloseHandle(g_thread); g_thread = NULL; }
    if (g_cpuThread) { WaitForSingleObject(g_cpuThread, 2500); CloseHandle(g_cpuThread); g_cpuThread = NULL; }
}
