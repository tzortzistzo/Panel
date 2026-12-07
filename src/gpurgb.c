/* gpurgb.c - the LEDs of Gigabyte Radeon RX 9070 / 9060 cards.
 *
 * Protocol from OpenRGB (Controllers/GigabyteRGBFusion2BlackwellGPUController, GPL-2.0-or-later; protocol facts only):
 *   controller at I2C address 0x75, AMD's OEM I2C line 1, 64-byte block writes through ADL2_Display_WriteAndReadI2C.
 *   probe:  write 10 01 00..00, read 4 bytes: 01 0x 01 xx (RX 9070 XT GAMING OC answers 01 02 01 00)
 *   mode:   12 01 MODE SPEED BRIGHT R G B 00 ZONE N 00 [R G B]xN   (MODE 01 static; BRIGHT 1..10; SPEED 1..6)
 *   On the RX 9070 XT GAMING OC mode 00 shows a light yellow, and static without a colour list shows black, so Panel
 *   sends static with the colour both at byte 5 and as a one-colour list; Off = static black.
 *   save:   13 01 00..00 (stores the current lighting in the card, so it starts that way)
 * The "gaming" cards take zones 0..5 (OpenRGB sends all six, as Gigabyte Control Center does); the RX 9070 XT
 * GAMING OC only reacts to zone 2 for effects, so zone 2 is written first. Register 0x12 takes at most ~9 writes a
 * second, so the writes are spaced 120 ms apart.
 *
 * Earlier versions of Panel talked to 0x71/0x73 with the older RGB Fusion 2 protocol and the colour never changed;
 * this is the controller the RX 9070 family actually has. */
#include "gpurgb.h"
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define GR_ADDR  0x75
#define GR_ADDR_OLD 0x73                           /* the older RGB Fusion 2 GPU controller on this card (OpenRGB MR !2918) */
#define GR_LINE  1                                  /* ADL_DL_I2C_LINE_OEM */
#define ADL_PATH 256

typedef struct {
    int iSize, iAdapterIndex;
    char strUDID[ADL_PATH];
    int iBusNumber, iDeviceNumber, iFunctionNumber, iVendorID;
    char strAdapterName[ADL_PATH], strDisplayName[ADL_PATH];
    int iPresent, iExist;
    char strDriverPath[ADL_PATH], strDriverPathExt[ADL_PATH], strPNPString[ADL_PATH];
    int iOSDisplayIndex;
} AdlAdapterInfo;

typedef struct { int iSize, iLine, iAddress, iOffset, iAction, iSpeed, iDataSize; char *pcData; } AdlI2C;

typedef void *(__stdcall *AdlMalloc)(int);
typedef int (*FnCreate)(AdlMalloc, int, void **);
typedef int (*FnNum)(void *, int *);
typedef int (*FnInfo)(void *, AdlAdapterInfo *, int);
typedef int (*FnI2C)(void *, int, AdlI2C *);
typedef struct { int iSize, iLine, iAddress, iOffset, iAction, iSpeed, iFlags, iDataSize; char *pcData; } AdlI2CLarge;
typedef int (*FnI2CLarge)(void *, int, AdlI2CLarge *);

static void *__stdcall adlAlloc(int n) { return malloc((size_t)n); }

static CRITICAL_SECTION g_cs;
static HANDLE g_ev, g_thread;
static GrView g_v;
static int g_on = -1, g_toCard, g_order, g_inv, g_proto;   /* proto: 0 Blackwell 64-byte (12 01..), 1 RGB Fusion 2 8-byte (88/40/B0/B1) */      /* order: 0 RGB 1 RBG 2 GRB 3 GBR 4 BRG 5 BGR; inv: 255 - value */                     /* what is asked for; -1 = nothing yet */
static unsigned g_rgb;
static LONG g_gen;
static volatile LONG g_saveReq;                       /* "Save to card": store the current lighting in the card */
static void *g_ctx;
static FnI2C pI2C;
static FnI2CLarge pI2CLarge;                         /* writes over 12 bytes (ADL_DL_I2C_MAXWRITEDATASIZE) */
static int g_large;                                  /* 1 = the large-payload call took the last write */
static int g_idx = -1;
static unsigned char g_probe[4], g_ab[4], g_ab73[4], g_lp[4][4];
static int g_ab73rc = 99;   /* g_lp: the Blackwell probe through the large-payload call, 4 variants */
static int g_lpRcW[4] = { 99, 99, 99, 99 }, g_lpRcR[4] = { 99, 99, 99, 99 };
static const int kLpAddr[4] = { 0x75, 0xEA, 0x75, 0xEA }, kLpFlags[4] = { 0, 0, 1, 1 };       /* g_ab: reply to the old RGB Fusion 2 probe (AB 00..) */
static int g_probeRc = 1, g_lastRc;
static wchar_t g_pnp[96];

static int i2c(int action, unsigned char *buf, int n)
{
    /* ADL_Display_WriteAndReadI2C carries at most 12 bytes per write (ADL_DL_I2C_MAXWRITEDATASIZE): a 64-byte packet
     * arrived cut short, which is why the card showed yellow / green instead of the colour. Longer writes go through
     * ADL2_Display_WriteAndReadI2CLargePayload when the driver has it. */
    if (action == 2 && n > 12 && pI2CLarge) {
        AdlI2CLarge L;
        memset(&L, 0, sizeof L);
        L.iSize = sizeof L;
        L.iLine = GR_LINE;
        L.iAddress = GR_ADDR << 1;                 /* shifted, like ADLI2C: measured in 2.9.31, 0x75 returns -1 and 0xEA
                                                     * reads back 01 02 01 00 (the SDK comment saying "7-bit" is wrong);
                                                     * was: ADLI2CLargePayload takes "the 7-bit address", ADLI2C
                                                     * takes it "shifted one bit to the left" (adl_structures.h). Up to
                                                     * 2.9.25 this sent 0xEA, i.e. to no device, and still returned 0 */
        L.iAction = action;
        L.iSpeed = 100;
        L.iDataSize = n;
        L.pcData = (char *)buf;
        g_lastRc = pI2CLarge(g_ctx, g_idx, &L);
        g_large = 1;
        if (g_lastRc == 0) return 0;
    }
    g_large = 0;
    AdlI2C q;
    memset(&q, 0, sizeof q);
    q.iSize = sizeof q;
    q.iLine = GR_LINE;
    q.iAddress = GR_ADDR << 1;
    q.iOffset = 0;
    q.iAction = action;                             /* 1 read, 2 write */
    q.iSpeed = 100;
    q.iDataSize = n;
    q.pcData = (char *)buf;
    return g_lastRc = pI2C(g_ctx, g_idx, &q);
}

static void setView(int st, const wchar_t *why)
{
    EnterCriticalSection(&g_cs);
    g_v.state = st;
    lstrcpynW(g_v.why, why ? why : L"", 120);
    LeaveCriticalSection(&g_cs);
}

static const wchar_t *cardName(unsigned sub)
{
    switch (sub) {
    case 0x2424: return L"RX 9070 XT GAMING OC";
    case 0x2437: return L"RX 9070 XT GAMING OC ICE";
    case 0x2431: return L"RX 9070 XT GAMING";
    case 0x2426: return L"AORUS RX 9070 XT ELITE";
    case 0x2425: return L"RX 9070 GAMING OC";
    case 0x242E: return L"RX 9070 GRE GAMING OC";
    case 0x2429: case 0x2430: case 0x2434: case 0x2438: return L"RX 9060 XT GAMING";
    default: return L"Gigabyte Radeon";
    }
}

static int short8at(int addr, unsigned char *p)
{
    AdlI2C q;
    memset(&q, 0, sizeof q);
    q.iSize = sizeof q; q.iLine = GR_LINE; q.iAddress = addr << 1; q.iAction = 2; q.iSpeed = 100;
    q.iDataSize = 8; q.pcData = (char *)p;
    return g_lastRc = pI2C(g_ctx, g_idx, &q);
}
static int read4at(int addr, unsigned char *p)
{
    AdlI2C q;
    memset(&q, 0, sizeof q);
    q.iSize = sizeof q; q.iLine = GR_LINE; q.iAddress = addr << 1; q.iAction = 1; q.iSpeed = 100;
    q.iDataSize = 4; q.pcData = (char *)p;
    return pI2C(g_ctx, g_idx, &q);
}
static int short8(unsigned char *p);
/* 0: not this time (retry), 1: found, -1: not here (stop) */
static int find(void)
{
    static HMODULE dll;
    if (!dll) dll = LoadLibraryExW(L"atiadlxx.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) { setView(GR_SEARCHING, L"the AMD driver isn't loaded yet"); return 0; }
    FnCreate pCreate = (FnCreate)(void *)GetProcAddress(dll, "ADL2_Main_Control_Create");
    FnNum pNum = (FnNum)(void *)GetProcAddress(dll, "ADL2_Adapter_NumberOfAdapters_Get");
    FnInfo pInfo = (FnInfo)(void *)GetProcAddress(dll, "ADL2_Adapter_AdapterInfo_Get");
    pI2C = (FnI2C)(void *)GetProcAddress(dll, "ADL2_Display_WriteAndReadI2C");
    pI2CLarge = (FnI2CLarge)(void *)GetProcAddress(dll, "ADL2_Display_WriteAndReadI2CLargePayload");
    if (!pCreate || !pNum || !pInfo || !pI2C) { setView(GR_NOTFOUND, L"the AMD driver has no I2C access (ADL)"); return -1; }
    if (!g_ctx && pCreate(adlAlloc, 1, &g_ctx) != 0) { g_ctx = NULL; setView(GR_SEARCHING, L"ADL didn't start yet"); return 0; }
    int n = 0;
    if (pNum(g_ctx, &n) != 0 || n <= 0 || n > 64) { setView(GR_SEARCHING, L"no Radeon listed yet"); return 0; }
    AdlAdapterInfo *a = calloc((size_t)n, sizeof *a);
    if (!a) return 0;
    for (int i = 0; i < n; i++) a[i].iSize = sizeof *a;
    int found = 0, gb = 0, lastBus = -1;
    if (pInfo(g_ctx, a, n * (int)sizeof *a) == 0) {
        for (int i = 0; i < n && !found; i++) {
            const char *p = a[i].strPNPString, *s = strstr(p, "SUBSYS_");
            if (!strstr(p, "VEN_1002") || !s || a[i].iBusNumber == lastBus) continue;
            lastBus = a[i].iBusNumber;
            unsigned sub = 0, ven = 0;
            if (sscanf(s + 7, "%4x%4x", &sub, &ven) != 2 || ven != 0x1458) continue;   /* Gigabyte cards only */
            gb = 1;
            g_idx = a[i].iAdapterIndex;
            MultiByteToWideChar(CP_ACP, 0, p, -1, g_pnp, 96);
            unsigned char pkt[64] = { 0x10, 0x01 }, rd[4] = { 0 };
            int w = i2c(2, pkt, 64);
            Sleep(20);
            int r = i2c(1, rd, 4);
            memcpy(g_probe, rd, 4);
            g_probeRc = w ? w : r;
            if (!w && !r && rd[0] == 0x01 && (rd[1] == 0x01 || rd[1] == 0x02) && rd[2] == 0x01) {
                EnterCriticalSection(&g_cs);
                lstrcpynW(g_v.name, cardName(sub), 64);
                LeaveCriticalSection(&g_cs);
                found = 1;
            }
        }
    }
    free(a);
    if (found) {
        /* the old RGB Fusion 2 GPU probe too (8 bytes AB 00.., read 4): the 8-byte protocol answers AB here */
        if (pI2CLarge)                             /* the same probe both ways through the large-payload call: address 0x75 /
                                                      * 0xEA x flags 0 / 1, to find the form this driver takes */
            for (int v = 0; v < 4; v++) {
                AdlI2CLarge L;
                unsigned char w[64] = { 0x10, 0x01 };
                memset(&L, 0, sizeof L);
                L.iSize = sizeof L; L.iLine = GR_LINE; L.iAddress = kLpAddr[v]; L.iFlags = kLpFlags[v];
                L.iAction = 2; L.iSpeed = 100; L.iDataSize = 64; L.pcData = (char *)w;
                g_lpRcW[v] = pI2CLarge(g_ctx, g_idx, &L);
                Sleep(20);
                memset(&L, 0, sizeof L);
                L.iSize = sizeof L; L.iLine = GR_LINE; L.iAddress = kLpAddr[v]; L.iFlags = kLpFlags[v];
                L.iAction = 1; L.iSpeed = 100; L.iDataSize = 4; L.pcData = (char *)g_lp[v];
                g_lpRcR[v] = pI2CLarge(g_ctx, g_idx, &L);
                Sleep(20);
            }
        unsigned char ab[8] = { 0xAB };
        short8at(0x75, ab);
        Sleep(20);
        read4at(0x75, g_ab);
        Sleep(20);
        unsigned char ab2[8] = { 0xAB };
        g_ab73rc = short8at(GR_ADDR_OLD, ab2);           /* the old controller's own address */
        Sleep(20);
        read4at(GR_ADDR_OLD, g_ab73);
        setView(GR_OK, NULL);
        return 1;
    }
    if (!gb) { setView(GR_NOTFOUND, L"not a Gigabyte Radeon"); return -1; }
    wchar_t why[120];
    swprintf(why, 120, L"the card's LED controller didn't answer (%02X %02X %02X %02X, rc %d)",
             g_probe[0], g_probe[1], g_probe[2], g_probe[3], g_probeRc);
    setView(GR_NOTFOUND, why);
    g_idx = -1;
    return 0;
}

static int writeMode(int on, unsigned rgb, int order, int inv)
{
    /* live colour as Ken Sanislo found on this card (OpenRGB MR !3011): direct mode (register 0x16, mode 00) to zone 2
     * only shows the colour cleanly; writing six zones flickers. 64 bytes through the large-payload call (0xEA). */
    unsigned c[3] = { on ? (rgb >> 16) & 0xFF : 0, on ? (rgb >> 8) & 0xFF : 0, on ? rgb & 0xFF : 0 };
    static const unsigned char perm[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    unsigned char o3[3];
    for (int i = 0; i < 3; i++) { unsigned v = c[perm[order][i]]; o3[i] = (unsigned char)(inv ? 255 - v : v); }
    unsigned char p[64] = { 0 };
    p[0] = 0x16; p[1] = 0x01; p[2] = 0x00; p[3] = 0x03; p[4] = 0x0A;
    p[5] = o3[0]; p[6] = o3[1]; p[7] = o3[2];
    p[9] = 0x02;
    return i2c(2, p, 64) == 0;
}

/* before "Save": the same colour as static (0x12, mode 01) to every zone 0..5, so all stored zones hold it */
static void writeStaticAll(int on, unsigned rgb)
{
    for (int z = 0; z < 6; z++) {
        unsigned char p[64] = { 0 };
        p[0] = 0x12; p[1] = 0x01; p[2] = 0x01; p[3] = 0x03; p[4] = 0x0A;
        p[5] = on ? (unsigned char)(rgb >> 16) : 0; p[6] = on ? (unsigned char)(rgb >> 8) : 0; p[7] = on ? (unsigned char)rgb : 0;
        p[9] = (unsigned char)z;
        i2c(2, p, 64);
        Sleep(120);
    }
}

/* Calibration: one raw colour (no order / inversion), written to all zones and then stored with 13 01 straight away,
 * because the card seems to show a new colour only when it is stored. Five steps; the user reports what each looks like. */
static const unsigned kCal[GR_NCAL] = { 0xFF0000, 0x00FF00, 0x0000FF, 0x000000, 0xFFFFFF };
static volatile LONG g_cal = -1;
unsigned grCalColor(int i) { return i >= 0 && i < GR_NCAL ? kCal[i] : 0; }
void grZoneTest(int zone)
{
    if (!g_ev || zone < 0 || zone > 5) return;
    InterlockedExchange(&g_cal, 100 + zone);
    SetEvent(g_ev);
}
void grCalibrate(int i)
{
    if (!g_ev || i < 0 || i >= GR_NCAL) return;
    InterlockedExchange(&g_cal, i);
    SetEvent(g_ev);
}
static void writeZoneTest(int zone)
{
    /* one direct (0x16) pure red packet to a single zone, nothing stored: which part of the card turns red */
    unsigned char p[64] = { 0 };
    p[0] = 0x16; p[1] = 0x01; p[2] = 0x00; p[3] = 0x03; p[4] = 0x0A; p[5] = 0xFF; p[9] = (unsigned char)zone;
    i2c(2, p, 64);
}
static void writeCal(unsigned rgb)
{
    unsigned char w[64] = { 0x10, 0x01 }, rd[4];
    i2c(2, w, 64); Sleep(20); i2c(1, rd, 4); Sleep(20);
    static const unsigned char zones[6] = { 2, 0, 1, 3, 4, 5 };
    for (int k = 0; k < 6; k++) {
        unsigned char p[64] = { 0 };
        p[0] = 0x12; p[1] = 0x01; p[2] = 0x01; p[3] = 0x03; p[4] = 0x0A;
        p[5] = (unsigned char)(rgb >> 16); p[6] = (unsigned char)(rgb >> 8); p[7] = (unsigned char)rgb;
        p[9] = zones[k];
        i2c(2, p, 64);
        Sleep(120);
    }
    Sleep(300);
    unsigned char sv[64] = { 0x13, 0x01 };
    i2c(2, sv, 64);
}

static int short8(unsigned char *p);
static int writeOld(int on, unsigned char r, unsigned char g, unsigned char b);
static void writeStaticAll(int on, unsigned rgb);
static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    int tries = 0, f;
    while ((f = find()) == 0 && ++tries < 12) Sleep(10000);   /* the driver can be late at sign-in */
    if (f != 1) return 0;
    LONG done = 0;
    ULONGLONG wroteAt = 0;
    int saveDue = 0;
    for (;;) {
        DWORD wait = saveDue ? 500 : INFINITE;
        WaitForSingleObject(g_ev, wait);
        EnterCriticalSection(&g_cs);
        LONG gen = g_gen;
        int on = g_on, toCard = g_toCard, order = g_order, inv = g_inv, proto = g_proto;
        unsigned rgb = g_rgb;
        LeaveCriticalSection(&g_cs);
        LONG cal = InterlockedExchange(&g_cal, -1);
        if (cal >= 100) { writeZoneTest((int)cal - 100); continue; }
        if (cal >= 0) { writeCal(kCal[cal]); continue; }
        if (gen != done && on >= 0) {
            int okw;
            if (proto == 2) { writeStaticAll(on, rgb); okw = 1; }
            else if (proto) {
                unsigned v = on ? rgb : 0;
                unsigned char r = (unsigned char)(v >> 16), g = (unsigned char)(v >> 8), b = (unsigned char)v;
                if (inv) { r = 255 - r; g = 255 - g; b = 255 - b; }
                okw = writeOld(on, r, g, b);
            } else okw = writeMode(on, rgb, order, inv);
            if (okw) setView(GR_OK, NULL);
            else { wchar_t why[120]; swprintf(why, 120, L"writing to the card failed (rc %d)", g_lastRc); setView(GR_ERROR, why); }
            done = gen;
            wroteAt = GetTickCount64();
            saveDue = 0;
            (void)toCard;                            /* never stored by itself: only "Save to card" does (see grSaveToCard) */
        }
        if (InterlockedExchange(&g_saveReq, 0)) { saveDue = 1; wroteAt = 0; }   /* only when asked for */
        if (saveDue && GetTickCount64() - wroteAt >= 3000) {
            if (g_proto == 1) { unsigned char a[8] = { 0xAA }; short8(a); saveDue = 0; continue; }
            EnterCriticalSection(&g_cs);
            int son = g_on; unsigned srgb = g_rgb;
            LeaveCriticalSection(&g_cs);
            writeStaticAll(son, srgb);
            Sleep(200);
            unsigned char p[64] = { 0x13, 0x01 };
            i2c(2, p, 64);
            saveDue = 0;
        }
    }
}

void grStart(void)
{
    InitializeCriticalSection(&g_cs);
    g_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_v.state = GR_SEARCHING;
    g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (g_thread) SetThreadPriority(g_thread, THREAD_PRIORITY_BELOW_NORMAL);
}

void grSetProto(int p)
{
    if (!g_ev) return;
    EnterCriticalSection(&g_cs);
    g_proto = p >= 0 && p <= 2 ? p : 0;
    g_gen++;
    LeaveCriticalSection(&g_cs);
    SetEvent(g_ev);
}

/* the older RGB Fusion 2 GPU protocol (OpenRGB GigabyteRGBFusion2GPUController): 8-byte writes, which fit ADL's
 * 12-byte write limit through the plain call. Per zone 0..3: 88 MODE SPEED BRIGHT FLAG ZONE+1 00 00, then the colour:
 * zones 0/1 "B0 MODE R G B R G B", zone 2 "B1 MODE R G B", zone 3 "40 R G B ZONE+1". Store: AA 00.. */
static int short8(unsigned char *p) { return short8at(GR_ADDR_OLD, p); }
static int writeOld(int on, unsigned char r, unsigned char g, unsigned char b)
{
    /* OpenRGB's RGB Fusion 2 GPU controller, as MR !2918 used it for this card at 0x73 (Windows, ADL): per zone
     * "88 MODE SPEED BRIGHT 00 ZONE+1 00 00", then the colour: zones 0/1 "B0 MODE R G B R G B", zone 2
     * "B1 MODE R G B 00 00 00", zone 3 "40 R G B ZONE+1 00 00 00" (silverspy18's captures: 40 CC 00 00 = red) */
    (void)on;                                       /* off = colour 00 00 00 */
    int bad = 0;
    for (int z = 0; z < 4; z++) {
        unsigned char m[8] = { 0x88, 0x01, 0x02, 0x63, 0x00, (unsigned char)(z + 1), 0, 0 };
        if (short8(m)) bad++;
        Sleep(40);
        unsigned char c[8] = { 0 };
        if (z < 2) { c[0] = 0xB0; c[1] = 0x01; c[2] = r; c[3] = g; c[4] = b; c[5] = r; c[6] = g; c[7] = b; }
        else if (z == 2) { c[0] = 0xB1; c[1] = 0x01; c[2] = r; c[3] = g; c[4] = b; }
        else { c[0] = 0x40; c[1] = r; c[2] = g; c[3] = b; c[4] = (unsigned char)(z + 1); }
        if (short8(c)) bad++;
        Sleep(40);
    }
    return bad < 8;
}

void grSetFormat(int order, int inv)
{
    if (!g_ev) return;
    EnterCriticalSection(&g_cs);
    g_order = order >= 0 && order < 6 ? order : 0;
    g_inv = !!inv;
    g_gen++;
    LeaveCriticalSection(&g_cs);
    SetEvent(g_ev);
}

void grSet(int on, unsigned rgb, int toCard)
{
    if (!g_ev) return;
    EnterCriticalSection(&g_cs);
    g_on = on ? 1 : 0;
    g_rgb = rgb & 0xFFFFFF;
    g_toCard = toCard;
    g_gen++;
    LeaveCriticalSection(&g_cs);
    SetEvent(g_ev);
}

void grSaveToCard(void)
{
    if (!g_ev) return;
    InterlockedExchange(&g_saveReq, 1);
    SetEvent(g_ev);
}

void grView(GrView *v)
{
    if (!g_ev) { memset(v, 0, sizeof *v); v->state = GR_SEARCHING; return; }
    EnterCriticalSection(&g_cs);
    *v = g_v;
    LeaveCriticalSection(&g_cs);
}

void grDiag(wchar_t *out, int cap)
{
    GrView v;
    grView(&v);
    static const wchar_t *st[4] = { L"searching", L"ok", L"not found", L"error" };
    swprintf(out, cap, L"GPU lighting: %ls %ls %ls | adapter %d | %ls | probe %02X %02X %02X %02X rc %d | large-payload probe (addr/flags: write rc, read rc: reply) 75/0: %d,%d: %02X %02X %02X %02X; EA/0: %d,%d: %02X %02X %02X %02X; 75/1: %d,%d: %02X %02X %02X %02X; EA/1: %d,%d: %02X %02X %02X %02X | AB probe 0x75 %02X %02X %02X %02X, 0x73 rc %d: %02X %02X %02X %02X | protocol %ls | last rc %d | large payload %ls, last write %ls",
             st[v.state & 3], v.name, v.why, g_idx, g_pnp, g_probe[0], g_probe[1], g_probe[2], g_probe[3], g_probeRc,
             g_lpRcW[0], g_lpRcR[0], g_lp[0][0], g_lp[0][1], g_lp[0][2], g_lp[0][3],
             g_lpRcW[1], g_lpRcR[1], g_lp[1][0], g_lp[1][1], g_lp[1][2], g_lp[1][3],
             g_lpRcW[2], g_lpRcR[2], g_lp[2][0], g_lp[2][1], g_lp[2][2], g_lp[2][3],
             g_lpRcW[3], g_lpRcR[3], g_lp[3][0], g_lp[3][1], g_lp[3][2], g_lp[3][3], g_ab[0], g_ab[1], g_ab[2], g_ab[3],
             g_ab73rc, g_ab73[0], g_ab73[1], g_ab73[2], g_ab73[3], g_proto == 1 ? L"8-byte" : g_proto == 2 ? L"static" : L"direct", g_lastRc,
             pI2CLarge ? L"available" : L"missing", g_large ? L"large" : L"12-byte");

}
