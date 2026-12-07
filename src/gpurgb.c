/* gpurgb.c - the LEDs of Gigabyte Radeon RX 9070 / 9060 cards.
 *
 * Protocol facts from OpenRGB (Controllers/GigabyteRGBFusion2BlackwellGPUController, GPL-2.0-or-later):
 *   controller at I2C 0x75, AMD OEM line 1. The RX 9070 XT GAMING OC answers the probe
 *   (write 10 01 .., read 4) with 01 02 01 00.
 *   A colour is static: register 0x12, mode 0x01, speed 0x03, brightness 0x0A, RGB at bytes 5-7,
 *   zone at byte 9, sent to hardware zones 0..5 (gaming layout: the fans and the side).
 *   Off is mode 0x00 on that same register. A black colour is not off, and direct mode (register 0x16,
 *   zone 2 only) lights one region and leaves the other on the stored colour.
 *   Save is one packet 13 01 .. after that static write has settled.
 *   Register 0x12 accepts about 9 writes a second, so the zone writes are 150 ms apart.
 *
 * ADL2_Display_WriteAndReadI2C carries at most 12 bytes. Every 64-byte packet goes through
 * ADL2_Display_WriteAndReadI2CLargePayload with the address shifted to 0xEA. A failed long write is not
 * handed to the 12-byte call: that call delivered a cut packet (yellow, green, or a washed-out colour).
 * Address 0x73 is not this card's controller and is not written. */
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
static int g_on = -1, g_toCard;                      /* g_on: -1 = nothing asked yet (Leave), 0 = off, 1 = colour */
static unsigned g_rgb;
static LONG g_gen;
static volatile LONG g_saveReq;                       /* "Save to card": store the current lighting after it has settled */
static volatile LONG g_saveCancel;                    /* Leave: drop a save that has not been sent yet */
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
    /* ADL_Display_WriteAndReadI2C carries at most 12 bytes (ADL_DL_I2C_MAXWRITEDATASIZE). A 64-byte packet
     * sent through it arrived cut short, and the card showed yellow, green, or a washed-out colour. Long
     * writes go only through ADL2_Display_WriteAndReadI2CLargePayload. A failure stays a failure. */
    if (n > 12) {
        if (action != 2 || !pI2CLarge) { g_large = 0; return g_lastRc = -1; }
        AdlI2CLarge L;
        memset(&L, 0, sizeof L);
        L.iSize = sizeof L;
        L.iLine = GR_LINE;
        L.iAddress = GR_ADDR << 1;                 /* shifted: measured, 0x75 returns -1 and 0xEA reads 01 02 01 00.
                                                     * The SDK comment that this field is the 7-bit address is wrong. */
        L.iAction = action;
        L.iSpeed = 100;
        L.iDataSize = n;
        L.pcData = (char *)buf;
        g_large = 1;
        return g_lastRc = pI2CLarge(g_ctx, g_idx, &L);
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

/* One colour, or off, on every hardware zone. 150 ms apart stays under the ~9 writes/second this register accepts.
 * A newer choice waits until these six packets have finished; the caller then sends only that latest choice.
 * Returns 1 when all six were accepted. Stops at the first failure so a cut packet is never substituted. */
static int writeLighting(int on, unsigned rgb)
{
    unsigned char r = 0, g = 0, b = 0, mode = 0x00;
    if (on) {
        mode = 0x01;
        r = (unsigned char)((rgb >> 16) & 0xFF);
        g = (unsigned char)((rgb >> 8) & 0xFF);
        b = (unsigned char)(rgb & 0xFF);
    }
    for (int z = 0; z < 6; z++) {
        unsigned char p[64] = { 0 };
        p[0] = 0x12; p[1] = 0x01; p[2] = mode; p[3] = 0x03; p[4] = 0x0A;
        p[5] = r; p[6] = g; p[7] = b; p[9] = (unsigned char)z;
        if (i2c(2, p, 64) != 0) return 0;
        Sleep(150);
    }
    return 1;
}

static void fail(const wchar_t *what)
{
    wchar_t why[120];
    swprintf(why, 120, L"%ls (rc %d)", what, g_lastRc);
    setView(GR_ERROR, why);
}

static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    for (;;) {
        int f = find();
        if (f == 1) break;
        if (f < 0) return 0;                         /* not a Gigabyte Radeon: nothing to drive */
        WaitForSingleObject(g_ev, 10000);           /* the driver can be late; a colour choice wakes this */
    }
    LONG done = 0;
    ULONGLONG wroteAt = 0;
    int saveDue = 0, retry = 0;
    for (;;) {
        WaitForSingleObject(g_ev, (saveDue || retry) ? 500 : INFINITE);
        if (InterlockedExchange(&g_saveReq, 0)) saveDue = 1;
        if (InterlockedExchange(&g_saveCancel, 0)) saveDue = 0;   /* Leave wins over a save not sent yet */
        EnterCriticalSection(&g_cs);
        LONG gen = g_gen;
        int on = g_on;
        unsigned rgb = g_rgb;
        (void)g_toCard;                              /* stored only by grSaveToCard, after the colour has settled */
        LeaveCriticalSection(&g_cs);
        retry = 0;
        if (gen != done && on >= 0) {
            if (writeLighting(on, rgb)) {
                setView(GR_OK, NULL);
                done = gen;
                wroteAt = GetTickCount64();
            } else {
                fail(L"writing to the card failed");
                retry = 1;                           /* same choice again; a newer one is picked up because done stays behind */
            }
        }
        if (retry || !saveDue || done != gen || on < 0 || !wroteAt || GetTickCount64() - wroteAt < 3000)
            continue;
        EnterCriticalSection(&g_cs);
        int same = g_gen == gen && g_on == on && g_rgb == rgb;
        LeaveCriticalSection(&g_cs);
        if (!same) continue;                         /* a newer colour is waiting; store only after that one has settled */
        if (InterlockedExchange(&g_saveCancel, 0)) { saveDue = 0; continue; }
        unsigned char sv[64] = { 0x13, 0x01 };
        if (i2c(2, sv, 64) != 0) {
            fail(L"saving to the card failed");
            wroteAt = GetTickCount64();             /* the colour is already on the card; try storing it again in 3 s */
        } else {
            saveDue = 0;
            setView(GR_OK, NULL);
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
    InterlockedExchange(&g_saveCancel, 0);
    InterlockedExchange(&g_saveReq, 1);
    SetEvent(g_ev);
}

void grCancelSave(void)
{
    if (!g_ev) return;
    EnterCriticalSection(&g_cs);
    g_on = -1;                                       /* drop a choice that has not been written yet */
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_saveReq, 0);
    InterlockedExchange(&g_saveCancel, 1);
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
             g_ab73rc, g_ab73[0], g_ab73[1], g_ab73[2], g_ab73[3], L"static", g_lastRc,
             pI2CLarge ? L"available" : L"missing", g_large ? L"large" : L"12-byte");

}
