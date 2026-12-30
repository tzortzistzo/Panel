/* fans.c - the Fans tab: monitoring (phase 1) and control of the two confirmed outputs (phase 2).
 *
 * Motherboard: the Nuvoton Super I/O hardware monitor (an ASUS ROG STRIX B850-I GAMING WIFI has an NCT6701D,
 * chip ID 0xD8 revision 0x06; LibreHardwareMonitor SuperIOHardware.cs), reached through the PawnIO driver and
 * its signed LpcIO module (PawnIO.Modules 0.2.11 LpcIO.bin, embedded as resource 9), the same module and calls
 * LibreHardwareMonitor uses (PawnIo/LpcIO.cs: ioctl_select_slot, ioctl_find_bars, ioctl_pio_inb/outb,
 * ioctl_superio_inb/outb). Every access holds LibreHardwareMonitor's ISA bus mutex Global\Access_ISABUS.HTP.Method,
 * so Fan Control / LibreHardwareMonitor / HWiNFO-style tools that honour it never interleave with us.
 *
 * Reading writes only:
 *  - config mode: 0x87 0x87 to 0x2E (or 0x4E) to enter, 0xAA to exit (Winbond/Nuvoton standard sequence);
 *  - config register 0x07 (logical device select): ioctl_find_bars selects every logical device to read its base
 *    address (that is how the LpcIO module learns which ports we may read), then we select 0x0B (hardware monitor);
 *  - the hardware monitor's own index port (base+5) and its bank-select register 0x4E (base+6), which is how a
 *    banked register is read on these chips; the bank in use before is put back after each reading.
 * Config 0x28 (I/O space lock) and 0x30 (activate) are never written; LHM doesn't write them for the NCT6701D either.
 *
 * Control (only when "Panel control" is on, only Chassis Fan = channel 0 on the B850-I, and only as LHM's
 * Nct677X.SetControl does it): mode register 0x102 <- 0 (manual) and PWM command 0x109 <- duty, with both saved
 * before the first write and written back on release. CPU Fan, Extra Flow Fan and AIO Pump are never written.
 * Radeon: ADLX manual fan tuning (tunegpu.c: gpuFanSave / gpuFanApply / gpuFanRestore).
 *
 * Radeon readings: temperatures and fan RPM from ADLX GPU metrics (tunegpu.c), fan % from ADL's PMLog sensor
 * ADL_PMLOG_FAN_PERCENTAGE (what LibreHardwareMonitor's AmdGpu.cs, and so Fan Control, shows as the GPU fan). */
#include <windows.h>
#include <winioctl.h>
#include <tlhelp32.h>
#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include "fans.h"
#include "tune.h"

#define PIO_DEVTYPE   (41394u << 16)
#define PIO_LOAD      (PIO_DEVTYPE | (0x821u << 2))
#define PIO_EXECUTE   (PIO_DEVTYPE | (0x841u << 2))
#define RES_LPCIO     9

/* ---------------------------------------------------------------- PawnIO + LpcIO */
static HANDLE g_pio = INVALID_HANDLE_VALUE, g_isa;
static CRITICAL_SECTION g_pioCs;          /* the worker and Copy diagnostics share the module */

static int pioExec(const char *fn, const unsigned long long *in, int nin, unsigned long long *out, int nout)
{
    BYTE buf[32 + 8 * 4];
    unsigned long long o[2] = { 0, 0 };
    DWORD ret = 0;
    memset(buf, 0, sizeof buf);
    lstrcpynA((char *)buf, fn, 32);
    if (nin) memcpy(buf + 32, in, 8 * nin);
    BOOL ok = DeviceIoControl(g_pio, PIO_EXECUTE, buf, 32 + 8 * nin, nout ? o : NULL, 8 * nout, &ret, NULL);
    if (out && nout) memcpy(out, o, 8 * nout);
    return ok && (int)ret >= 8 * nout;
}

static int pioOpen(int *state)
{
    if (g_pio != INVALID_HANDLE_VALUE) return 1;
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(RES_LPCIO), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    const void *bin = g ? LockResource(g) : NULL;
    DWORD sz = r ? SizeofResource(NULL, r) : 0, ret = 0;
    if (!bin) { *state = SIO_NO_MODULE; return 0; }
    HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        *state = GetLastError() == ERROR_ACCESS_DENIED ? SIO_NO_ACCESS : SIO_NO_PAWNIO;
        return 0;
    }
    if (!DeviceIoControl(h, PIO_LOAD, (void *)bin, sz, NULL, 0, &ret, NULL)) {
        CloseHandle(h);
        *state = SIO_NO_MODULE;
        return 0;
    }
    g_pio = h;
    return 1;
}

static int isaLock(DWORD ms)
{
    if (!g_isa) g_isa = CreateMutexW(NULL, FALSE, L"Global\\Access_ISABUS.HTP.Method");
    if (!g_isa) return 1;
    DWORD w = WaitForSingleObject(g_isa, ms);
    return w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
}
static void isaUnlock(void) { if (g_isa) ReleaseMutex(g_isa); }

static int portOut(int port, int v) { unsigned long long in[2] = { (unsigned)port, (unsigned)v & 0xFF }; return pioExec("ioctl_pio_outb", in, 2, NULL, 0); }
static int portIn(int port, int *v) { unsigned long long in[1] = { (unsigned)port }, o[1] = { 0 }; int ok = pioExec("ioctl_pio_inb", in, 1, o, 1); *v = ok ? (int)(o[0] & 0xFF) : -1; return ok; }
static int cfgIn(int reg) { unsigned long long in[1] = { (unsigned)reg }, o[1] = { 0 }; return pioExec("ioctl_superio_inb", in, 1, o, 1) ? (int)(o[0] & 0xFF) : -1; }
static int cfgOut(int reg, int v) { unsigned long long in[2] = { (unsigned)reg, (unsigned)v & 0xFF }; return pioExec("ioctl_superio_outb", in, 2, NULL, 0); }
static int cfgInW(int reg) { int h = cfgIn(reg), l = cfgIn(reg + 1); return h < 0 || l < 0 ? -1 : (h << 8) | l; }

/* ---------------------------------------------------------------- the chip */
static int g_sio = SIO_WAIT, g_chipId, g_rev, g_slot = -1, g_base, g_baseRaw, g_baseAlt, g_ldnAct = -1, g_lock28 = -1, g_vendor;
static int g_kind;                        /* 1 NCT6701D, 2 NCT6799D/6798D/6797D/6796D-S (D4 2B, D8 02 ...), 3 other Nuvoton NCT67xx */
static wchar_t g_chip[32], g_board[64], g_detectLog[1024];
static int g_bank0 = -1;                  /* bank found before our first read */

/* LHM's map for NCT6701D (Nct677X.cs: else-branch PWM out registers) and Linux nct6775's NCT6775_REG_PWM_READ */
static const int PWM_OUT_LHM6701[FAN_MAXCH] = { 0x001, 0x003, 0x011, 0x013, 0x015, 0x017, 0x029 };
static const int PWM_OUT_LINUX[FAN_MAXCH]   = { 0x001, 0x003, 0x011, 0x013, 0x015, 0xA09, 0xB09 };
static const int FAN_BANK[FAN_MAXCH]        = { 0x100, 0x200, 0x300, 0x800, 0x900, 0xA00, 0xB00 };
static const int FAN_COUNT[FAN_MAXCH]       = { 0x4B0, 0x4B2, 0x4B4, 0x4B6, 0x4B8, 0x4BA, 0x4CC };   /* 13-bit counts (LHM) */
static const int FAN_RPM16[FAN_MAXCH]       = { 0x4C0, 0x4C2, 0x4C4, 0x4C6, 0x4C8, 0x4CA, 0x4CE };   /* 16-bit RPM (Linux NCT6779_REG_FAN) */

/* one banked hardware-monitor register: index 0x4E <- bank, index <- reg, read data */
static int hwm(int addr)
{
    int v = -1;
    if (!portOut(g_base + 5, 0x4E) || !portOut(g_base + 6, (addr >> 8) & 0xFF) ||
        !portOut(g_base + 5, addr & 0xFF) || !portIn(g_base + 6, &v)) return -1;
    return v;
}

static void hwmBegin(void)
{
    if (g_bank0 >= 0) return;
    int v = -1;
    if (portOut(g_base + 5, 0x4E) && portIn(g_base + 6, &v)) g_bank0 = v;   /* restored as it was */
}

static void hwmEnd(void)                  /* put the bank back the way the firmware left it */
{
    if (g_bank0 < 0) return;
    portOut(g_base + 5, 0x4E);
    portOut(g_base + 6, g_bank0);
}

static void boardName(void)
{
    HKEY k;
    wchar_t m[64] = L"", p[64] = L"";
    DWORD sz;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        sz = sizeof m; RegQueryValueExW(k, L"BaseBoardManufacturer", NULL, NULL, (BYTE *)m, &sz);
        sz = sizeof p; RegQueryValueExW(k, L"BaseBoardProduct", NULL, NULL, (BYTE *)p, &sz);
        RegCloseKey(k);
    }
    m[63] = p[63] = 0;
    lstrcpynW(g_board, p[0] ? p : L"Unknown board", 64);
    (void)m;
}

static int isB850I(void) { return !lstrcmpiW(g_board, L"ROG STRIX B850-I GAMING WIFI"); }

static void dlog(const wchar_t *fmt, ...)
{
    wchar_t t[200];
    va_list a;
    va_start(a, fmt);
    vswprintf(t, 200, fmt, a);
    va_end(a);
    if (lstrlenW(g_detectLog) + lstrlenW(t) + 3 < 1024) { lstrcatW(g_detectLog, t); lstrcatW(g_detectLog, L"\r\n"); }
}

/* LHM LpcIO.cs DetectWinbondFintek, Nuvoton part only, minus its two config writes (0x28 lock, 0x30 activate) */
static int detect(void)
{
    g_detectLog[0] = 0;
    for (int slot = 0; slot < 2; slot++) {
        int port = slot ? 0x4E : 0x2E;
        unsigned long long in[1] = { (unsigned)slot };
        if (!pioExec("ioctl_select_slot", in, 1, NULL, 0)) { dlog(L"slot %d (0x%02X): select failed", slot, port); continue; }
        portOut(port, 0x87);
        portOut(port, 0x87);
        int id = cfgIn(0x20), rev = cfgIn(0x21);
        dlog(L"slot %d (0x%02X): chip ID %02X, revision %02X", slot, port, id & 0xFF, rev & 0xFF);
        if (id < 0 || id == 0x00 || id == 0xFF) { portOut(port, 0xAA); continue; }
        int kind = 0;
        const wchar_t *nm = NULL;
        if (id == 0xD8 && rev == 0x06) { kind = 1; nm = L"Nuvoton NCT6701D"; }
        else if (id == 0xD8 && rev == 0x02) { kind = 2; nm = L"Nuvoton NCT6799D"; }
        else if (id == 0xD8 && rev == 0x01) { kind = 2; nm = L"Nuvoton NCT6796D-S"; }
        else if (id == 0xD4 && rev == 0x2B) { kind = 2; nm = L"Nuvoton NCT6798D"; }
        else if (id == 0xD4 && rev == 0x51) { kind = 2; nm = L"Nuvoton NCT6797D"; }
        else if (id == 0xC7 || id == 0xD5 || (id == 0xD4 && (rev & 0xF0) == 0x40)) dlog(L"  NCT668x (MSI): another register layout, not supported");
        else if (id >= 0xC5 && id <= 0xD8) { kind = 3; nm = L"Nuvoton NCT67xx"; }
        if (!kind) { dlog(L"  not a Nuvoton NCT67xx hardware monitor"); portOut(port, 0xAA); continue; }
        if (!pioExec("ioctl_find_bars", NULL, 0, NULL, 0)) dlog(L"  ioctl_find_bars failed");
        cfgOut(0x07, 0x0B);                                   /* logical device 0x0B: hardware monitor */
        g_ldnAct = cfgIn(0x30);
        int a = cfgInW(0x60);
        Sleep(1);
        int v = cfgInW(0x60);
        int alt = cfgInW(0x64);
        Sleep(1);
        int altv = cfgInW(0x64);
        g_lock28 = cfgIn(0x28);
        if (kind != 1 && g_lock28 >= 0 && (g_lock28 & 0x10)) {   /* 2.9.156: the "I/O space lock" some firmwares set hides the monitor (LHM and Linux clear it too) */
            cfgOut(0x28, g_lock28 & ~0x10);
            dlog(L"  I/O space lock cleared (config 0x28 was %02X)", g_lock28 & 0xFF);
        }
        portOut(port, 0xAA);
        dlog(L"  LDN 0x0B: active (0x30) = %02X, base 0x60/61 = %04X (again %04X), alternate 0x64/65 = %04X, config 0x28 = %02X",
             g_ldnAct & 0xFF, a & 0xFFFF, v & 0xFFFF, alt & 0xFFFF, g_lock28 & 0xFF);
        if (a != v || a < 0) { dlog(L"  base address verification failed"); continue; }
        int base = a & 0xFFF8;                                /* the low 3 bits are not part of it (Linux masks them) */
        if (base < 0x100 && kind == 1 && alt == altv && alt > 0) base = alt & 0xFFF8;   /* the D8 family may use 0x64/65 (LHM) */
        g_chipId = id; g_rev = rev; g_slot = slot; g_baseRaw = a; g_baseAlt = alt; g_base = base; g_kind = kind;
        lstrcpynW(g_chip, nm, 32);
        if (base < 0x100 || base > 0xFFF0) { dlog(L"  invalid base address %04X", base); return SIO_UNKNOWN; }
        int dummy;
        if (!portIn(base + 5, &dummy)) {
            dlog(L"  PawnIO refused port %04X: the BAR the LpcIO module found does not cover it (raw base %04X)", base + 5, a);
            return SIO_DENIED;
        }
        hwmBegin();
        int vh = hwm(0x804F), vl = hwm(0x004F);
        g_vendor = (vh << 8) | vl;
        dlog(L"  hardware monitor at %04X, bank before %d, vendor ID %04X (Nuvoton is 5CA3)", base, g_bank0, g_vendor & 0xFFFF);
        hwmEnd();
        if (kind != 1 && g_vendor != 0x5CA3) return SIO_BADVENDOR;
        return SIO_OK;
    }
    return SIO_NOT_FOUND;
}

static float t6701(int raw)                /* LHM DecodeNct6701Temperature */
{
    if (raw < 0 || raw == 0x00 || raw == 0xA0 || (raw >= 0x7E && raw <= 0x80)) return NAN;
    return (float)(signed char)raw;
}

static float tAlt(int raw)                 /* LHM alternate registers: signed byte, 0 or > 125 discarded */
{
    if (raw < 0) return NAN;
    int t = (signed char)raw;
    return t <= 0 || t > 125 ? NAN : (float)t;
}

/* ---------------------------------------------------------------- ADL PMLog (fan %), read-only */
#define ADL_MAX_PATH 256
typedef void *(__stdcall *ADL_MALLOC)(int);
typedef struct {
    int iSize, iAdapterIndex;
    char strUDID[ADL_MAX_PATH];
    int iBusNumber, iDeviceNumber, iFunctionNumber, iVendorID;
    char strAdapterName[ADL_MAX_PATH], strDisplayName[ADL_MAX_PATH];
    int iPresent, iExist;
    char strDriverPath[ADL_MAX_PATH], strDriverPathExt[ADL_MAX_PATH], strPNPString[ADL_MAX_PATH];
    int iOSDisplayIndex, iInfoMask, iInfoValue;
} AdlInfoX2;
typedef struct { int supported, value; } AdlSensor;
typedef struct { int size; AdlSensor sensors[256]; } AdlPmLog;
enum { PM_EDGE = 8, PM_MEM = 9, PM_FAN_RPM = 14, PM_FAN_PCT = 15, PM_HOTSPOT = 27,
       PM_GFXCLK = 1, PM_USE = 19, PM_POWER = 23, PM_LANES = 41, PM_THR_GFX = 52, PM_THR_MEM = 53, PM_THR_VR = 54, PM_BOARDPWR = 73 };   /* 2.9.154, adl_defines.h */
typedef int (*PFN_Create)(ADL_MALLOC, int, void **);
typedef int (*PFN_InfoX4)(void *, int, int *, AdlInfoX2 **);
typedef int (*PFN_PmLog)(void *, int, AdlPmLog *);
static PFN_PmLog pPmLog;
static void *g_adl;
static int g_adlAdapter = -1, g_adlTried;
static AdlPmLog g_pm;
static int g_pmOk;

static void *__stdcall adlAlloc(int n) { return malloc(n); }

static void adlInit(void)
{
    if (g_adlTried) return;
    g_adlTried = 1;
    HMODULE dll = LoadLibraryExW(L"atiadlxx.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return;
    PFN_Create cr = (PFN_Create)(void *)GetProcAddress(dll, "ADL2_Main_Control_Create");
    PFN_InfoX4 info = (PFN_InfoX4)(void *)GetProcAddress(dll, "ADL2_Adapter_AdapterInfoX4_Get");
    pPmLog = (PFN_PmLog)(void *)GetProcAddress(dll, "ADL2_New_QueryPMLogData_Get");
    if (!cr || !info || !pPmLog || cr(adlAlloc, 1, &g_adl) != 0) { pPmLog = NULL; return; }
    int n = 0;
    AdlInfoX2 *a = NULL;
    if (info(g_adl, -1, &n, &a) != 0 || !a) { pPmLog = NULL; return; }
    for (int i = 0; i < n && g_adlAdapter < 0; i++) {
        if (!strstr(a[i].strPNPString, "VEN_1002") || !a[i].iPresent) continue;
        memset(&g_pm, 0, sizeof g_pm);
        g_pm.size = sizeof g_pm;
        if (pPmLog(g_adl, a[i].iAdapterIndex, &g_pm) == 0 && g_pm.sensors[PM_FAN_RPM].supported) g_adlAdapter = a[i].iAdapterIndex;
    }
    free(a);
}

static void adlRead(void)
{
    adlInit();
    g_pmOk = 0;
    if (!pPmLog || g_adlAdapter < 0) return;
    memset(&g_pm, 0, sizeof g_pm);
    g_pm.size = sizeof g_pm;
    g_pmOk = pPmLog(g_adl, g_adlAdapter, &g_pm) == 0;
}

/* ---------------------------------------------------------------- shared view */
static CRITICAL_SECTION g_cs;
static FanView g_next, g_view;
static GpuFanInfo g_gpu;
static volatile LONG g_gpuGlitch;               /* GPU fan readings that failed and were bridged */
static HWND g_notify;
static UINT g_msg;

/* ---------------------------------------------------------------- other fan software */
enum { PR_FANCONTROL = 1, PR_ARMOURY = 2, PR_GCC = 4, PR_ICUE = 8 };
static int procScan(void)
{
    static const struct { const wchar_t *exe; int f; } P[] = {
        { L"FanControl.exe", PR_FANCONTROL },
        { L"ArmouryCrate.exe", PR_ARMOURY }, { L"ArmouryCrate.Service.exe", PR_ARMOURY }, { L"AsusFanControlService.exe", PR_ARMOURY },
        { L"GCC.exe", PR_GCC }, { L"GigabyteControlCenter.exe", PR_GCC }, { L"GCCService.exe", PR_GCC },
        { L"iCUE.exe", PR_ICUE },
    };
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    int found = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) if (!lstrcmpiW(pe.szExeFile, P[i].exe)) found |= P[i].f;
    CloseHandle(snap);
    return found;
}

/* ---------------------------------------------------------------- NVMe temperatures (read-only)
 * IOCTL_STORAGE_QUERY_PROPERTY: StorageDeviceTemperatureProperty (Windows 10+), else the NVMe SMART / health
 * log page 02h through StorageDeviceProtocolSpecificProperty (what LibreHardwareMonitor's WindowsNVMeSmart does). */
typedef struct {
    int disk; wchar_t letter; wchar_t model[48]; HANDLE h; float t; ULONGLONG at;
    int hOk; unsigned tmt1Cnt, tmt2Cnt, tmt1S, tmt2S, warnMin, critMin; int critWarn; ULONGLONG hAt;   /* the health log (2.9.130) */
    float tProp, tLog, sen[8];                    /* 2.9.151: Windows' temperature property, the drive's own health log, its sensors 1-8 */
    ULONGLONG changedAt;                          /* when the temperature last moved */
    int spare, spareMin, used; ULONGLONG media;   /* 2.9.154: spare blocks left %, the maker's limit, life used %, media errors */
    /* 2.9.152: what it wrote and its temperature, every 5 s for the last 15 minutes: a drive that wrote a lot and did not
     * warm up by even 2 degrees has a temperature that doesn't measure (a quiet drive that holds still is fine) */
    ULONGLONG wr[180]; float wt[180]; int wn, wi;
    float wGB, wSpan; int stuck;
} Ssd;
static Ssd g_ssd[FAN_MAXSSD];                   /* the SSD thread's own (ssdThread) */
static int g_nssd;
static Ssd g_ssdPub[FAN_MAXSSD];                /* what it last published, under g_ssdCs */
static int g_nssdPub;
static CRITICAL_SECTION g_ssdCs;

static int ssdScan(void)                        /* returns 1 if a drive is new (no reading yet) */
{
    Ssd old[FAN_MAXSSD];                        /* the last readings carry over to the same disk after a rescan */
    int nold = g_nssd;
    memcpy(old, g_ssd, sizeof old);
    for (int i = 0; i < g_nssd; i++) if (g_ssd[i].h != INVALID_HANDLE_VALUE) CloseHandle(g_ssd[i].h);
    g_nssd = 0;
    int seen[64] = { 0 };
    for (wchar_t L = 'C'; L <= 'Z' && g_nssd < FAN_MAXSSD; L++) {
        wchar_t root[4] = { L, ':', '\\', 0 }, vol[8] = { '\\', '\\', '.', '\\', L, ':', 0 };
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        HANDLE h = CreateFileW(vol, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        STORAGE_DEVICE_NUMBER dn;
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &dn, sizeof dn, &ret, NULL);
        CloseHandle(h);
        if (!ok || dn.DeviceType != FILE_DEVICE_DISK || dn.DeviceNumber >= 64 || seen[dn.DeviceNumber]) continue;
        seen[dn.DeviceNumber] = 1;
        wchar_t pd[32];
        swprintf(pd, 32, L"\\\\.\\PhysicalDrive%lu", dn.DeviceNumber);
        h = CreateFileW(pd, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) h = CreateFileW(pd, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        STORAGE_PROPERTY_QUERY q;
        memset(&q, 0, sizeof q);
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        BYTE buf[1024];
        memset(buf, 0, sizeof buf);
        if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf, &ret, NULL)) { CloseHandle(h); continue; }
        buf[sizeof buf - 1] = 0;                       /* the product id string below must end inside buf */
        STORAGE_DEVICE_DESCRIPTOR *d = (STORAGE_DEVICE_DESCRIPTOR *)buf;
        if (d->BusType != BusTypeNvme) { CloseHandle(h); continue; }
        Ssd *s = &g_ssd[g_nssd++];
        memset(s, 0, sizeof *s);
        s->h = h; s->disk = (int)dn.DeviceNumber; s->letter = L; s->t = NAN;
        char m[48] = "";
        if (d->ProductIdOffset && d->ProductIdOffset < sizeof buf) lstrcpynA(m, (char *)buf + d->ProductIdOffset, 48);
        for (int k = lstrlenA(m) - 1; k >= 0 && m[k] == ' '; k--) m[k] = 0;
        MultiByteToWideChar(CP_ACP, 0, m, -1, s->model, 48);
    }
    int fresh = 0;
    for (int i = 0; i < g_nssd; i++) {
        int k = 0;
        while (k < nold && old[k].disk != g_ssd[i].disk) k++;
        if (k < nold && old[k].at) {
            HANDLE h = g_ssd[i].h; wchar_t L = g_ssd[i].letter;
            g_ssd[i] = old[k];                         /* readings, health counters and the 15-minute window carry over */
            g_ssd[i].h = h; g_ssd[i].letter = L;
        }
        else fresh = 1;
    }
    return fresh;
}

static float ssdTempLog(HANDLE h, float *sen);
/* 2.9.151: the drive's own health log first (some drives / drivers answer Windows' temperature property with a value that
 * stops moving: a Corsair drive sat at 54 C with every fan at 100% while the one beside it cooled); the property after */
static float ssdTemp(HANDLE h, float *prop, float *log, float *sen)
{
    BYTE buf[1024];
    DWORD ret = 0;
    STORAGE_PROPERTY_QUERY q;
    *prop = NAN;
    memset(&q, 0, sizeof q);
    q.PropertyId = StorageDeviceTemperatureProperty;
    q.QueryType = PropertyStandardQuery;
    memset(buf, 0, sizeof buf);
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, buf, sizeof buf, &ret, NULL) &&
        ret >= sizeof(STORAGE_TEMPERATURE_DATA_DESCRIPTOR)) {
        STORAGE_TEMPERATURE_DATA_DESCRIPTOR *t = (STORAGE_TEMPERATURE_DATA_DESCRIPTOR *)buf;
        if (t->InfoCount > 0) *prop = (float)t->TemperatureInfo[0].Temperature;      /* index 0: the composite */
    }
    *log = ssdTempLog(h, sen);
    return !isnan(*log) ? *log : *prop;
}

/* the NVMe health log: bytes 1..2 = composite temperature in kelvin, 200..215 = temperature sensors 1-8 (0 = none) */
static float ssdTempLog(HANDLE h, float *sen)
{
    BYTE buf[1024];
    DWORD ret = 0;
    for (int i = 0; i < 8; i++) sen[i] = NAN;
    DWORD len = FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) + sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + 512;
    memset(buf, 0, sizeof buf);
    STORAGE_PROPERTY_QUERY *pq = (STORAGE_PROPERTY_QUERY *)buf;
    STORAGE_PROTOCOL_SPECIFIC_DATA *pd = (STORAGE_PROTOCOL_SPECIFIC_DATA *)pq->AdditionalParameters;
    pq->PropertyId = StorageDeviceProtocolSpecificProperty;
    pq->QueryType = PropertyStandardQuery;
    pd->ProtocolType = ProtocolTypeNvme;
    pd->DataType = NVMeDataTypeLogPage;
    pd->ProtocolDataRequestValue = 2;                 /* NVME_LOG_PAGE_HEALTH_INFO */
    pd->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
    pd->ProtocolDataLength = 512;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, buf, len, buf, len, &ret, NULL)) return NAN;
    STORAGE_PROTOCOL_DATA_DESCRIPTOR *dd = (STORAGE_PROTOCOL_DATA_DESCRIPTOR *)buf;
    BYTE *log = (BYTE *)&dd->ProtocolSpecificData + dd->ProtocolSpecificData.ProtocolDataOffset;
    if (dd->ProtocolSpecificData.ProtocolDataLength < 3 || log + 3 > buf + sizeof buf) return NAN;
    if (dd->ProtocolSpecificData.ProtocolDataLength >= 216 && log + 216 <= buf + sizeof buf)
        for (int i = 0; i < 8; i++) { int s = log[200 + 2 * i] | (log[201 + 2 * i] << 8); if (s > 0) sen[i] = (float)(s - 273); }
    int k = log[1] | (log[2] << 8);
    return k > 0 ? (float)(k - 273) : NAN;
}

/* the NVMe health log's heat counters (NVMe 1.3+): bytes 192..199 the minutes above the warning / critical
 * composite temperature, 216..231 how often and how long the drive slowed itself down (thermal management 1 / 2) */
static int ssdHealth(HANDLE h, Ssd *s)
{
    BYTE buf[1024];
    DWORD ret = 0;
    DWORD len = FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) + sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA) + 512;
    memset(buf, 0, sizeof buf);
    STORAGE_PROPERTY_QUERY *pq = (STORAGE_PROPERTY_QUERY *)buf;
    STORAGE_PROTOCOL_SPECIFIC_DATA *pd = (STORAGE_PROTOCOL_SPECIFIC_DATA *)pq->AdditionalParameters;
    pq->PropertyId = StorageDeviceProtocolSpecificProperty;
    pq->QueryType = PropertyStandardQuery;
    pd->ProtocolType = ProtocolTypeNvme;
    pd->DataType = NVMeDataTypeLogPage;
    pd->ProtocolDataRequestValue = 2;
    pd->ProtocolDataOffset = sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA);
    pd->ProtocolDataLength = 512;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, buf, len, buf, len, &ret, NULL)) return 0;
    STORAGE_PROTOCOL_DATA_DESCRIPTOR *dd = (STORAGE_PROTOCOL_DATA_DESCRIPTOR *)buf;
    BYTE *log = (BYTE *)&dd->ProtocolSpecificData + dd->ProtocolSpecificData.ProtocolDataOffset;
    if (dd->ProtocolSpecificData.ProtocolDataLength < 232 || log + 232 > buf + sizeof buf) return 0;
#define U32(o) ((unsigned)log[o] | ((unsigned)log[(o) + 1] << 8) | ((unsigned)log[(o) + 2] << 16) | ((unsigned)log[(o) + 3] << 24))
    s->critWarn = log[0];
    s->spare = log[3]; s->spareMin = log[4]; s->used = log[5];
    s->media = (ULONGLONG)U32(160) | ((ULONGLONG)U32(164) << 32);
    s->warnMin = U32(192); s->critMin = U32(196);
    s->tmt1Cnt = U32(216); s->tmt2Cnt = U32(220); s->tmt1S = U32(224); s->tmt2S = U32(228);
#undef U32
    s->hOk = 1;
    s->hAt = GetTickCount64();
    return 1;
}

static int plausible(float t)                  /* no probe / not wired: hidden and never used by a curve */
{
    if (isnan(t) || t <= -40 || t >= 125) return 0;
    int r = (int)lroundf(t);
    return r != -61 && r != -55 && r != 127;
}

/* UI hold: a value that has been valid stays on the Sensors list (and srcHold) for 30 s through a missed
 * read; curves see src[] as NAN once it is older than 6 s, then the failsafe's own 3 s run (100% after ~9 s lost).
 * A sensor that has never been valid (T-Sensor at -61) is never shown. */
#define HOLD_UI   30000ull
#define HOLD_CURVE 6000ull                      /* a value counts for the curves 6 s after its last good read */
static float g_holdT[FSRC_N];
static ULONGLONG g_holdAt[FSRC_N];
static float g_senHoldT[FAN_MAXSEN];
static ULONGLONG g_senHoldAt[FAN_MAXSEN];
static wchar_t g_senHoldName[FAN_MAXSEN][40];
static int g_senHoldN;
static int g_holdChRpm[FAN_MAXCH], g_holdChPwm[FAN_MAXCH], g_holdChMode[FAN_MAXCH];
static ULONGLONG g_holdChAt[FAN_MAXCH];
static int g_holdGpuRpm = -1, g_holdGpuPct = -1;
static ULONGLONG g_holdGpuAt;

static void holdSrc(int i, float t, ULONGLONG now, FanView *v)
{
    if (plausible(t)) { g_holdT[i] = t; g_holdAt[i] = now; }
    int fresh = g_holdAt[i] && now - g_holdAt[i] <= HOLD_CURVE;
    v->src[i] = fresh ? g_holdT[i] : NAN;                       /* curves / failsafe: lost after 6 s */
    v->srcHold[i] = g_holdAt[i] ? g_holdT[i] : NAN;
    v->srcShow[i] = g_holdAt[i] && now - g_holdAt[i] <= HOLD_UI; /* Sensors row: last value for 30 s */
}

static void addSen(FanView *v, const wchar_t *name, float t)
{
    if (v->nsen >= FAN_MAXSEN || !plausible(t)) return;
    lstrcpynW(v->sen[v->nsen].name, name, 40);
    v->sen[v->nsen].t = t;
    v->nsen++;
}

/* LHM Nct677X.cs for NCT6701D, "CPU" = index 22 (PECI_1_CAL): its own register 0x4F5 first; when that is not
 * valid, any source-selected register whose source byte is PECI_1_CAL (29) supplies it, as LHM's loop does. */
static float cpu6701(void)
{
    float t = t6701(hwm(0x4F5));
    if (!isnan(t)) return t;
    static const int sel[][2] = { { 0x073, 0x100 }, { 0x027, 0x621 }, { 0x672, 0xC27 }, { 0x674, 0xC28 }, { 0x676, 0xC29 },
                                  { 0x678, 0xC2A }, { 0x67A, 0xC2B }, { 0x150, 0x622 }, { 0x670, 0xC26 }, { 0x07B, 0x900 } };
    for (unsigned i = 0; i < sizeof sel / sizeof sel[0]; i++) {
        if (hwm(sel[i][1]) != 29) continue;
        t = t6701(hwm(sel[i][0]));
        if (!isnan(t)) return t;
    }
    return NAN;
}

static int g_chCmd[FAN_MAXCH] = { -1, -1, -1, -1, -1, -1, -1 };   /* the PWM command registers (0x109, 0x209 ...), read every second */

static int readBoard(FanView *v)
{
    static const wchar_t *b850i[FAN_MAXCH] = { L"Chassis Fan", L"CPU Fan", NULL, NULL, NULL, L"Extra Flow Fan", L"AIO Pump" };
    v->nch = FAN_MAXCH;
    v->src[FSRC_MB] = NAN;
    for (int i = 0; i < FAN_MAXCH; i++) {
        FanCh *c = &v->ch[i];
        c->rpm = c->pwm = c->mode = -1;
        c->shown = isB850I() ? b850i[i] != NULL : 1;
        if (isB850I() && b850i[i]) lstrcpyW(c->name, b850i[i]);
        else wsprintfW(c->name, i == 1 ? L"Fan #%d (CPU)" : L"Fan #%d", i + 1);   /* channel 1 is CPU_FAN on Nuvoton boards */
    }
    if (g_sio != SIO_OK) return 1;
    if (!isaLock(10)) return 0;                                /* someone else is on the bus: skip this second */
    EnterCriticalSection(&g_pioCs);
    hwmBegin();
    for (int i = 0; i < FAN_MAXCH; i++) {
        FanCh *c = &v->ch[i];
        int hi = hwm(FAN_COUNT[i]), lo = hwm(FAN_COUNT[i] + 1);
        if (hi >= 0 && lo >= 0) {
            int count = (hi << 5) | (lo & 0x1F);
            c->rpm = count >= 0x1FFF ? 0 : count >= 0x15 ? (int)(1.35e6 / count + 0.5) : -1;
        }
        c->pwm = hwm(g_kind == 2 ? PWM_OUT_LINUX[i] : PWM_OUT_LHM6701[i]);
        int m = hwm(FAN_BANK[i] + 2);
        c->mode = m < 0 ? -1 : (m >> 4) & 0x0F;
    }
    if (!isB850I()) {                                          /* 2.9.140, any other board: only the headers a fan has turned on (kept once seen) */
        static unsigned seen;
        for (int i = 0; i < FAN_MAXCH; i++) {
            if (v->ch[i].rpm > 100 && v->ch[i].rpm < 10000) seen |= 1u << i;
            v->ch[i].shown = (seen >> i) & 1;
        }
    }
    for (int i = 0; i < FAN_MAXCH; i++) g_chCmd[i] = hwm(FAN_BANK[i] + 9);
    if (g_kind == 1 && isB850I()) {                            /* LHM: CPU = index 22, Motherboard = SYSTIN, T-Sensor = AUXTIN3 */
        float mb = t6701(hwm(0x490));
        addSen(v, L"CPU (motherboard)", cpu6701());
        addSen(v, L"Motherboard", mb);
        addSen(v, L"T-Sensor", t6701(hwm(0x495)));
        if (plausible(mb)) v->src[FSRC_MB] = mb;
    } else if (g_kind == 1) {
        float mb = t6701(hwm(0x490));
        addSen(v, L"SYSTIN", mb);
        addSen(v, L"CPUTIN", t6701(hwm(0x491)));
        addSen(v, L"AUXTIN3", t6701(hwm(0x495)));
        if (plausible(mb)) v->src[FSRC_MB] = mb;
    } else {
        float mb = tAlt(hwm(0x490));
        addSen(v, L"SYSTIN", mb);
        addSen(v, L"CPUTIN", tAlt(hwm(0x491)));
        addSen(v, L"AUXTIN0", tAlt(hwm(0x492)));
        addSen(v, L"AUXTIN1", tAlt(hwm(0x493)));
        if (plausible(mb)) v->src[FSRC_MB] = mb;
    }
    hwmEnd();
    LeaveCriticalSection(&g_pioCs);
    isaUnlock();
    return 1;
}

/* ================================================================ control (phase 2)
 * Chassis Fan = NCT6701D channel 0, exactly as LibreHardwareMonitor's Nct677X.SetControl does for this chip:
 *   before the first write: read and keep the mode register 0x102 and the PWM command register 0x109;
 *   take:    0x102 <- 0x00 (manual), 0x109 <- PWM (0..255);
 *   restore: 0x102 <- saved mode, 0x109 <- saved command.
 * Each write is a banked write (index 0x4E <- 0x01, index <- 0x02 / 0x09, data <- value) inside the ISA bus mutex,
 * through PawnIO LpcIO ioctl_pio_outb. LHM writes no Super I/O config register for this (its I/O-space unlock
 * is skipped for the NCT6701D), so neither do we.
 * 2.9.156: the same registers exist for all seven channels and on the whole NCT6779D..NCT6799D / NCT6701D family (LHM's
 * FAN_CONTROL_MODE_REG / FAN_PWM_COMMAND_REG), so every header can be given a role: the case curve, the CPU curve, full
 * speed (a pump), or the BIOS. A header without a role is never written. On a board Flux doesn't know, none has one until
 * the user gives it. */
#define MARK_MAGIC 0x464E4150u                  /* "PANF" */
typedef struct { unsigned magic; int ch0, mode, cmd, gpu; GpuFanSave g; int ch1, mode1, cmd1;
                 unsigned mask; int modeN[FAN_MAXCH], cmdN[FAN_MAXCH]; } FanMarker;   /* ch0 / ch1: as before 2.9.156 wrote them; mask..: every header */

static CRITICAL_SECTION g_ctlCs;
static volatile LONG64 g_beat;                  /* the worker's last loop (GetTickCount64) */
static volatile LONG g_step;                    /* where the worker is now (FSTEP_*): main.c names it when the loop stalls */
static volatile LONG g_wdTrips;                 /* times the watchdog gave the board fans back to the BIOS */
static FanCfg g_cfg;
static volatile LONG g_halt;
static ULONGLONG g_delayUntil;
static int g_delayArm;                          /* started with --tray: arm the delay on the first loop */
static float g_extCpu = NAN, g_extCool = NAN;
static ULONGLONG g_extAt;
typedef struct { int taken, saved, lastPct, lastPwm, heldOk; float held; ULONGLONG pendSince, failSince, wroteAt; } Ctl;
static volatile LONG g_gpuNudge;
void fanNudgeGpu(void) { InterlockedExchange(&g_gpuNudge, 1); }
static Ctl g_c[FAN_NT];
static int g_modeS[FAN_MAXCH] = { -1, -1, -1, -1, -1, -1, -1 }, g_cmdS[FAN_MAXCH] = { -1, -1, -1, -1, -1, -1, -1 };   /* as found before Panel's first write */
typedef struct { int taken, saved, lastPwm; ULONGLONG wroteAt; } HdrCtl;
static HdrCtl g_h[FAN_MAXCH];                   /* the board's headers Flux drives now */
static volatile LONG g_role[FAN_MAXCH];         /* HR_* */
static volatile LONG g_roleSet;                 /* the user's own choice (else the board's defaults) */
static volatile LONG g_cpuFans;                 /* fanSetCpuFans */
static Curve g_aioCurve;
static volatile LONG g_aioCurveOk;              /* 1: g_aioCurve is on the coolant */
static int hdrRole(int ch)
{
    if (g_roleSet) return (int)g_role[ch];
    return !isB850I() ? HR_BIOS : ch == 0 ? HR_CASE : ch == 1 ? HR_CPU : HR_BIOS;
}
/* what drives a header now: FT_CHASSIS, FT_CPU, FT_FULL or -1 (the BIOS) */
#define FT_FULL FAN_NT
static int hdrT(int ch)
{
    int r = hdrRole(ch);
    /* CPU_FAN on the B850-I: only with fans on it; the AIO's tach lead alone is never driven */
    if (r == HR_CPU && ch == 1 && isB850I() && !g_cpuFans) return -1;
    return r == HR_CASE ? FT_CHASSIS : r == HR_CPU ? FT_CPU : r == HR_FULL ? FT_FULL : -1;
}
void fanSetRoles(const unsigned char *r)
{
    for (int i = 0; i < FAN_MAXCH; i++) InterlockedExchange(&g_role[i], r && r[i] < HR_N ? r[i] : HR_BIOS);
    InterlockedExchange(&g_roleSet, r != NULL);
}
static GpuFanSave g_gsave;
static FanMarker g_pend;                        /* left over from a run that was killed: restore it first */
static int g_procs;
static volatile LONG g_man[FAN_NT] = { -1, -1, -1 };
static ULONGLONG g_manAt[FAN_NT];                /* when the manual value was set */   /* manual override, never saved */
#define MANUAL_LIMIT 80.0f                      /* above this the curve takes over again */

static void hwmW(int addr, int v)
{
    portOut(g_base + 5, 0x4E);
    portOut(g_base + 6, (addr >> 8) & 0xFF);
    portOut(g_base + 5, addr & 0xFF);
    portOut(g_base + 6, v & 0xFF);
}

static int chWrite(int ch, int mode, int cmd, DWORD wait)
{
    if (g_sio != SIO_OK || ch < 0 || ch >= FAN_MAXCH || !isaLock(wait)) return 0;
    int got = 0;                                   /* never wait without end: the watchdog and the crash path call this */
    for (DWORD w = 0; !(got = TryEnterCriticalSection(&g_pioCs)) && w < wait; w += 10) Sleep(10);
    if (!got) { isaUnlock(); return 0; }
    hwmBegin();
    hwmW(FAN_BANK[ch] + 2, mode);
    hwmW(FAN_BANK[ch] + 9, cmd);
    int rb = hwm(FAN_BANK[ch] + 2), ok = rb >= 0 && (rb & 0xF0) == (mode & 0xF0);   /* the mode bits took */
    hwmEnd();
    LeaveCriticalSection(&g_pioCs);
    isaUnlock();
    return ok;
}

static int chSave(int ch)
{
    if (g_sio != SIO_OK || ch < 0 || ch >= FAN_MAXCH || !isaLock(200)) return 0;
    EnterCriticalSection(&g_pioCs);
    hwmBegin();
    g_modeS[ch] = hwm(FAN_BANK[ch] + 2);
    g_cmdS[ch] = hwm(FAN_BANK[ch] + 9);
    hwmEnd();
    LeaveCriticalSection(&g_pioCs);
    isaUnlock();
    return g_modeS[ch] >= 0 && g_cmdS[ch] >= 0;
}

static void markerWrite(void)
{
    FanMarker m;
    memset(&m, 0, sizeof m);
    m.magic = MARK_MAGIC;
    m.ch0 = g_h[0].saved; m.mode = g_modeS[0]; m.cmd = g_cmdS[0];
    m.gpu = g_c[FT_GPU].saved; m.g = g_gsave;
    m.ch1 = g_h[1].saved; m.mode1 = g_modeS[1]; m.cmd1 = g_cmdS[1];
    for (int i = 0; i < FAN_MAXCH; i++) { if (g_h[i].saved) m.mask |= 1u << i; m.modeN[i] = g_modeS[i]; m.cmdN[i] = g_cmdS[i]; }
    /* a header left by an earlier run and not put back yet stays on record */
    for (int i = 0; i < FAN_MAXCH; i++) if (!g_h[i].saved && (g_pend.mask >> i & 1)) { m.mask |= 1u << i; m.modeN[i] = g_pend.modeN[i]; m.cmdN[i] = g_pend.cmdN[i]; }
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\TitanControl", 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (m.mask || m.gpu) RegSetValueExW(k, L"FanRestore", 0, REG_BINARY, (const BYTE *)&m, sizeof m);
    else RegDeleteValueW(k, L"FanRestore");
    RegCloseKey(k);
}

static void markerRead(void)
{
    HKEY k;
    DWORD sz = sizeof g_pend, type = 0;
    memset(&g_pend, 0, sizeof g_pend);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\TitanControl", 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    /* before 2.9.47 the marker had no CPU_FAN fields (shorter): still read, ch1 stays 0 */
    if (RegQueryValueExW(k, L"FanRestore", NULL, &type, (BYTE *)&g_pend, &sz) != ERROR_SUCCESS || type != REG_BINARY ||
        (sz != sizeof g_pend && sz != offsetof(FanMarker, mask) && sz != offsetof(FanMarker, ch1)) || g_pend.magic != MARK_MAGIC) memset(&g_pend, 0, sizeof g_pend);
    else if (sz != sizeof g_pend) {              /* written by a version before 2.9.156: two headers at most */
        g_pend.mask = 0;
        if (g_pend.ch0) { g_pend.mask |= 1; g_pend.modeN[0] = g_pend.mode; g_pend.cmdN[0] = g_pend.cmd; }
        if (sz >= offsetof(FanMarker, mask) && g_pend.ch1) { g_pend.mask |= 2; g_pend.modeN[1] = g_pend.mode1; g_pend.cmdN[1] = g_pend.cmd1; }
    }
    g_pend.mask &= (1u << FAN_MAXCH) - 1;
    RegCloseKey(k);
}

static void releaseGpu(void)
{
    Ctl *c = &g_c[FT_GPU];
    if (!c->saved || gpuFanRestore(&g_gsave)) memset(c, 0, sizeof *c);
    else c->taken = 0;                          /* keep what to restore: tried again next second, or at the next start */
    markerWrite();
}
/* a header back to what the BIOS had on it */
static void releaseCh(int ch, DWORD wait)
{
    HdrCtl *h = &g_h[ch];
    if (!h->saved || chWrite(ch, g_modeS[ch], g_cmdS[ch], wait)) memset(h, 0, sizeof *h);
    else h->taken = 0;
    markerWrite();
}

static int evalCurve(const FanCurve *f, float t)
{
    const Curve *c = &f->cv;
    int n = c->n < 1 ? 1 : c->n;
    if (t <= c->x[0]) return c->y[0];
    if (t > c->x[n - 1]) return 100;
    for (int i = 1; i < n; i++)
        if (t <= c->x[i]) {
            float a = (t - c->x[i - 1]) / (float)(c->x[i] - c->x[i - 1]);
            return (int)lroundf(c->y[i - 1] + a * (c->y[i] - c->y[i - 1]));
        }
    return c->y[n - 1];
}

/* the simulator (2.9.118): the curves see the GPU / coolant at least at these (NAN: off); the readings stay real */
static volatile float g_simGpu = NAN, g_simCool = NAN;
void fanSimulate(float gpu, float coolant) { g_simGpu = gpu; g_simCool = coolant; }
static float simSrc(const FanView *v, int i)
{
    float r = v->src[i], sg = g_simGpu, sc = g_simCool;
    if (isnan(r)) return r;
    if (!isnan(sg) && (i == FSRC_GEDGE || i == FSRC_GHOT || i == FSRC_GMEM)) {
        float d = sg - v->src[FSRC_GEDGE];              /* the hotspot and memory move with the GPU, as they would */
        if (!isnan(d) && d > 0) r += d;
    }
    if (!isnan(sc) && i == FSRC_COOL && sc > r) r = sc;
    return r;
}

/* a sensor that is gone (or a mix with one of its sensors gone) is a failure: the fan goes to 100% after 3 s */
static float curveInput(const FanView *v, const FanCurve *f)
{
    if (f->mix == FMIX_ONE) return f->src >= 0 && f->src < FSRC_N ? simSrc(v, f->src) : NAN;
    float mx = -1000, sum = 0;
    int n = 0;
    for (int i = 0; i < FSRC_N; i++) {
        if (!(f->mask & (1u << i))) continue;
        float s = simSrc(v, i);
        if (isnan(s)) return NAN;
        if (s > mx) mx = s;
        sum += s;
        n++;
    }
    if (!n) return NAN;
    return f->mix == FMIX_MAX ? mx : sum / n;
}

/* one header at a PWM value: what the BIOS had is saved first; written when it changes or something else changed it */
static int driveCh(const FanView *v, int ch, int pwm, ULONGLONG now)
{
    HdrCtl *h = &g_h[ch];
    if (!h->saved) { if (!chSave(ch)) return 0; h->saved = 1; markerWrite(); }
    int drift = h->taken && now - h->wroteAt > 2000 && (v->ch[ch].mode > 0 || (g_chCmd[ch] >= 0 && g_chCmd[ch] != h->lastPwm));
    if (h->taken && pwm == h->lastPwm && !drift) return 1;
    InterlockedExchange(&g_step, 9);
    int ok = chWrite(ch, 0x00, pwm, 50);
    InterlockedExchange(&g_step, 8);
    if (ok) { h->taken = 1; h->lastPwm = pwm; h->wroteAt = now; }
    return ok;
}

#define NVME_BOOST_ON  65.0f
#define NVME_BOOST_OFF 62.0f
#define NVME_CPU_COOL  60.0f
#define NVME_CPU_WARM  65.0f
#define NVME_BOOST_PCT 7
static void control(FanView *v, const GpuFanInfo *gi, ULONGLONG now)
{
    EnterCriticalSection(&g_ctlCs);
    InterlockedExchange(&g_step, 8);
    FanCfg cfg = g_cfg;
    int board = g_sio == SIO_OK && g_kind != 0;
    v->canCtl[FT_CHASSIS] = v->canCtl[FT_CPU] = 0;
    for (int ch = 0; ch < FAN_MAXCH; ch++) {
        int ht = hdrT(ch);
        v->role[ch] = hdrRole(ch);
        if (board && (ht == FT_CHASSIS || ht == FT_CPU)) v->canCtl[ht] = 1;
    }
    v->canRole = board;
    v->canCtl[FT_GPU] = gi->ok && gi->mft;

    /* a killed run left a fan on Panel's value: put it back first */
    if (g_pend.mask && board)
        for (int ch = 0; ch < FAN_MAXCH; ch++)
            if ((g_pend.mask >> ch & 1) && chWrite(ch, g_pend.modeN[ch], g_pend.cmdN[ch], 200)) g_pend.mask &= ~(1u << ch);
    if (g_pend.gpu && v->canCtl[FT_GPU]) { if (gpuFanRestore(&g_pend.g)) g_pend.gpu = 0; }
    if (g_pend.magic && !g_pend.mask && !g_pend.gpu) { g_pend.magic = 0; markerWrite(); }

    if (g_delayArm) { g_delayArm = 0; g_delayUntil = now + (ULONGLONG)cfg.delay * 1000; }
    v->waitS = now < g_delayUntil ? (int)((g_delayUntil - now + 999) / 1000) : 0;
    int fc = (g_procs & PR_FANCONTROL) != 0;

    /* 1.1.17 NVMe boost: a game that barely warms the CPU keeps the front fans slow, and the drive on the back of the board
     * warms up. The hottest NVMe drive over 65 C while the CPU is under 60 C: the front fans +7% over their curve (1.1.19; was +4%). It ends
     * when the drive is back to 62 C or less for 30 s, or the CPU reaches 65 C. A stuck or missing reading never starts it. */
    {
        static int on, src = -1;
        static ULONGLONG coolSince;
        float hot = NAN; int hs = -1;
        for (int i = 0; i < v->nssd && i < FAN_MAXSSD; i++) {
            int k = FSRC_SSD0 + i;
            if (v->srcStuck[k] || isnan(v->src[k])) continue;
            if (isnan(hot) || v->src[k] > hot) { hot = v->src[k]; hs = k; }
        }
        float cpu = v->src[FSRC_CPU];
        if (!on) {
            if (!isnan(hot) && hot > NVME_BOOST_ON && !isnan(cpu) && cpu < NVME_CPU_COOL) { on = 1; src = hs; coolSince = 0; }
        } else {
            float d = src >= 0 && !v->srcStuck[src] ? v->src[src] : NAN;
            if (!isnan(hot) && hs != src && hot > (isnan(d) ? -1.0f : d)) { src = hs; d = hot; }   /* another drive is hotter */
            if (isnan(d) || isnan(cpu) || cpu >= NVME_CPU_WARM) on = 0;
            else if (d <= NVME_BOOST_OFF) { if (!coolSince) coolSince = now; if (now - coolSince >= 30000) on = 0; }
            else coolSince = 0;
        }
        v->nvmeBoost = on ? NVME_BOOST_PCT : 0;
        v->nvmeSrc = on ? src : -1;
    }

    for (int t = 0; t < FAN_NT; t++) {
        Ctl *c = &g_c[t];
        FanCurve fsync;
        const FanCurve *f = &cfg.c[t];
        if (t == FT_CPU && cfg.cpuSync && g_aioCurveOk) {   /* the radiator fans on the board follow the AIO tab's fan curve */
            fsync = cfg.c[t];
            fsync.cv = g_aioCurve;
            fsync.src = FSRC_COOL; fsync.mix = FMIX_ONE; fsync.mask = 1u << FSRC_COOL;
            f = &fsync;
        }
        int st;
        if (!cfg.master || !cfg.en[t] || g_halt) st = FCTL_OFF;
        else if (!v->canCtl[t]) st = FCTL_NA;
        else if (fc) st = FCTL_BLOCKED;
        else if (now < g_delayUntil) st = FCTL_WAIT;
        else if (t == FT_GPU ? g_pend.gpu : g_pend.mask) st = FCTL_WAIT;
        else st = FCTL_ON;
        v->outPct[t] = -1;
        v->inT[t] = NAN;
        v->manual[t] = -1;
        if (st != FCTL_ON) {                             /* the board's headers are let go below, one by one */
            if (t == FT_GPU) { if (c->taken || c->saved) releaseGpu(); } else memset(c, 0, sizeof *c);
            InterlockedExchange(&g_man[t], -1); v->ctl[t] = st; continue;
        }

        float in = curveInput(v, f);
        int pct;
        if (isnan(in)) {
            if (!c->taken) { v->ctl[t] = FCTL_WAIT; continue; }          /* not taken yet: wait for the sensor */
            if (!c->failSince) c->failSince = now;
            if (now - c->failSince > 3000) { pct = 100; st = FCTL_SAFE; }
            else pct = c->lastPct;
        } else {
            c->failSince = 0;
            if (!c->heldOk) { c->held = in; c->heldOk = 1; c->pendSince = 0; }
            /* rising by the hysteresis or more: at once (more cooling never waits). Falling by it: after the response
             * time, so the fans don't hunt. Smaller changes either way: ignored, as before. Before 2.9.71 a rise waited too. */
            else if (in - c->held >= (float)f->hyst && in - c->held > 0.05f) { c->held = in; c->pendSince = 0; }
            else if (c->held - in >= (float)f->hyst && c->held - in > 0.05f) {
                if (!c->pendSince) c->pendSince = now;
                if (now - c->pendSince >= (ULONGLONG)f->resp * 1000) { c->held = in; c->pendSince = 0; }
            } else c->pendSince = 0;
            pct = evalCurve(f, c->held);
            if (pct > f->maxSpd) pct = f->maxSpd;
            v->inT[t] = c->held;
            if (g_man[t] >= 0 && in > (t == FT_CPU && f->mix == FMIX_ONE && f->src == FSRC_COOL ? 50.0f : MANUAL_LIMIT))   /* coolant: as link.c */
                InterlockedExchange(&g_man[t], -1);
            v->curvePct[t] = pct;
            /* the GPU fans below their curve by hand: only for a while (10 minutes) and while the GPU is under 70 C */
            if (t == FT_GPU && g_man[t] >= 0 && g_man[t] < pct && (in > 70.0f || now - g_manAt[t] > 600000))
                InterlockedExchange(&g_man[t], -1);
            if (g_man[t] >= 0) {
                int m = (int)g_man[t];
                pct = m;
                v->manual[t] = m;
            } else if (t == FT_CPU && v->nvmeBoost) {
                pct += v->nvmeBoost;                     /* 1.1.17: the NVMe boost, on top of the curve */
                if (pct > 100) pct = 100;
            }
        }
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        if (t == FT_GPU && v->gMax > v->gMin) { if (pct < v->gMin) pct = v->gMin; if (pct > v->gMax) pct = v->gMax; }
        if (t == FT_CPU && pct < 20) pct = 20;          /* radiator fans never stop (Noctua G2 stop at 0%) */

        int ok = 1;
        if (t != FT_GPU) {
            int pwm = (pct * 255 + 50) / 100, some = 0;
            for (int ch = 0; ch < FAN_MAXCH; ch++) {
                if (hdrT(ch) != t) continue;
                if (driveCh(v, ch, pwm, now)) some = 1; else ok = 0;
            }
            c->taken = some;
            if (some) { c->lastPwm = pwm; c->wroteAt = now; }
        } else {
            /* the GPU writes never wait for ADLX either: busy = try again next second, nothing changes meanwhile */
            int busy = 0;
            if (!c->saved) {
                InterlockedExchange(&g_step, 10);
                int r = gpuFanSaveTry(&g_gsave);
                InterlockedExchange(&g_step, 8);
                if (r < 0) busy = 1;
                else if (!r) ok = 0;
                else { c->saved = 1; markerWrite(); }
            }
            int drift = c->taken && g_gpuNudge;   /* after a GPU tab write */
            if (c->taken && gi->nst && now - c->wroteAt > 4000)
                for (int i = 0; i < gi->nst; i++) if (abs(gi->stSpd[i] - c->lastPct) > 1) drift = 1;
            if (ok && !busy && (!c->taken || pct != c->lastPct || drift)) {
                InterlockedExchange(&g_step, 11);
                int r = gpuFanApplyTry(&g_gsave, pct);
                InterlockedExchange(&g_step, 8);
                if (r < 0) busy = 1;
                else { ok = r; if (ok) { c->taken = 1; c->wroteAt = now; InterlockedExchange(&g_gpuNudge, 0); } }
            }
            if (busy) {                                   /* keep the last state; this tick wrote nothing */
                v->outPct[t] = c->taken ? c->lastPct : -1;
                v->ctl[t] = c->taken ? st : FCTL_WAIT;
                continue;
            }
        }
        if (ok) c->lastPct = pct;
        v->outPct[t] = c->taken ? c->lastPct : -1;
        v->ctl[t] = ok ? st : FCTL_ERR;
    }

    /* headers at full speed (pumps), and every header nothing drives any more back to the BIOS */
    int fullOn = cfg.master && !g_halt && board && !fc && now >= g_delayUntil && !g_pend.mask;
    for (int ch = 0; ch < FAN_MAXCH; ch++) {
        int ht = hdrT(ch);
        if (ht == FT_FULL && fullOn) { driveCh(v, ch, 255, now); continue; }
        int on = ht >= 0 && ht < FAN_NT && (v->ctl[ht] == FCTL_ON || v->ctl[ht] == FCTL_SAFE || v->ctl[ht] == FCTL_ERR);
        if (!on && (g_h[ch].taken || g_h[ch].saved)) releaseCh(ch, 200);
    }

    /* the Tune Checker's "Fans" row: read back what the hardware has now */
    int any = 0;
    for (int ch = 0; ch < FAN_MAXCH; ch++) if (g_h[ch].taken) any = 1;
    wchar_t why[120] = L"";
    for (int t = 0; t < FAN_NT; t++) if (g_c[t].taken) any = 1;
    if (!any) { v->chkSt = 0; lstrcpyW(v->chk, L"BIOS / driver"); }
    else {
        Ctl *c;
        for (int ch = 0; ch < FAN_MAXCH && !why[0]; ch++) {
            const HdrCtl *h = &g_h[ch];
            const wchar_t *nm = v->ch[ch].name;
            if (h->taken && now - h->wroteAt > 2000) {
                if (v->ch[ch].mode > 0) swprintf(why, 120, L"%ls: %ls mode, not manual", nm, fanModeName(v->ch[ch].mode));
                else if (v->ch[ch].pwm >= 0 && abs(v->ch[ch].pwm - h->lastPwm) > 1) swprintf(why, 120, L"%ls: PWM %d, Flux wrote %d", nm, v->ch[ch].pwm, h->lastPwm);
            }
        }
        c = &g_c[FT_GPU];
        if (!why[0] && c->taken && gi->nst && now - c->wroteAt > 4000) {
            for (int i = 0; i < gi->nst && !why[0]; i++)
                if (abs(gi->stSpd[i] - c->lastPct) > 1) swprintf(why, 120, L"GPU: driver curve at %d%%, Flux set %d%%", gi->stSpd[i], c->lastPct);
            if (!why[0] && g_gsave.zeroSup && gi->zeroOn) lstrcpyW(why, L"GPU: zero RPM is on again");
        }
        if (!why[0] && (g_procs & PR_FANCONTROL)) lstrcpyW(why, L"Fan Control is running");
        if (!why[0] && (g_procs & PR_ARMOURY)) lstrcpyW(why, L"Armoury Crate is running");
        if (!why[0] && (g_procs & PR_GCC)) lstrcpyW(why, L"Gigabyte Control Center is running");
        if (!why[0] && (g_procs & PR_ICUE)) lstrcpyW(why, L"iCUE is running");
        for (int t = 0; t < FAN_NT && !why[0]; t++)
            if (v->ctl[t] == FCTL_SAFE) swprintf(why, 120, L"%ls: sensor lost, running at 100%%", t == FT_GPU ? L"GPU" : cfg.c[t].name);
            else if (v->ctl[t] == FCTL_ERR) swprintf(why, 120, L"%ls: the last write failed", t == FT_GPU ? L"GPU" : cfg.c[t].name);
        v->chkSt = why[0] ? 2 : 1;
        if (why[0]) lstrcpyW(v->chk, why);
        else if (v->manual[FT_CHASSIS] >= 0) swprintf(v->chk, 120, L"Controlled by Flux \x00B7 Manual %d%%", v->manual[FT_CHASSIS]);
        else if (v->manual[FT_CPU] >= 0) swprintf(v->chk, 120, L"Controlled by Flux \x00B7 CPU Fan manual %d%%", v->manual[FT_CPU]);
        else if (v->manual[FT_GPU] >= 0) swprintf(v->chk, 120, L"Controlled by Flux \x00B7 GPU manual %d%%", v->manual[FT_GPU]);
        else lstrcpyW(v->chk, L"Controlled by Flux");
    }
    LeaveCriticalSection(&g_ctlCs);
}

/* a crash (main.c): the board fans to the BIOS, nothing else. Never waits on g_ctlCs or the ADLX lock: the crashing
 * thread may hold either (before 2.9.101 the crash handler waited on the ADLX lock its own thread held, and the fans
 * stayed locked until Windows restarted). The GPU fans: the driver's own after a driver reset; else the next start puts them back. */
/* crash: the GPU fan back to the driver's own curve (on the crash helper thread; it may not finish in time) */
void fanRestoreGpu(void)
{
    if (g_c[FT_GPU].saved) gpuFanRestore(&g_gsave);
}

void fanRestoreBoard(void)
{
    InterlockedExchange(&g_halt, 1);
    for (int ch = 0; ch < FAN_MAXCH; ch++) if (g_h[ch].saved) chWrite(ch, g_modeS[ch], g_cmdS[ch], 300);
}

/* exit, sleep, end of session: back to BIOS / driver control now, on the calling thread */
static void initOnce(void);
void fanRestoreAll(int halt)
{
    initOnce();
    if (halt) InterlockedExchange(&g_halt, 1);
    int locked = 0;
    for (int i = 0; i < 100 && !locked; i++) { locked = TryEnterCriticalSection(&g_ctlCs); if (!locked) Sleep(20); }
    /* the board headers first (a few port writes), the GPU last (a driver call that can be slow) */
    for (int ch = 0; ch < FAN_MAXCH; ch++) if (g_h[ch].taken || g_h[ch].saved) releaseCh(ch, 1000);
    for (int t = 0; t < FAN_NT; t++) if (t != FT_GPU) memset(&g_c[t], 0, sizeof g_c[t]);
    if (g_c[FT_GPU].taken || g_c[FT_GPU].saved) releaseGpu();
    if (locked) LeaveCriticalSection(&g_ctlCs);
}

void fanSetCpuFans(int on) { InterlockedExchange(&g_cpuFans, on ? 1 : 0); }

void fanSetAioCurve(const Curve *cv, int onCoolant)
{
    initOnce();
    EnterCriticalSection(&g_ctlCs);
    if (cv) g_aioCurve = *cv;
    InterlockedExchange(&g_aioCurveOk, cv && onCoolant && cv->n >= 1);
    LeaveCriticalSection(&g_ctlCs);
}

void fanSetManual(int t, int pct)
{
    if (t < 0 || t >= FAN_NT) return;
    if (pct > 100) pct = 100;
    g_manAt[t] = GetTickCount64();
    InterlockedExchange(&g_man[t], pct < 0 ? -1 : pct);
}

void fanResumed(void)
{
    initOnce();
    EnterCriticalSection(&g_ctlCs);
    g_delayUntil = GetTickCount64() + (ULONGLONG)g_cfg.delay * 1000;
    InterlockedExchange(&g_halt, 0);
    LeaveCriticalSection(&g_ctlCs);
}

void fanSetExternal(float cpu, float coolant)
{
    initOnce();
    EnterCriticalSection(&g_cs);
    g_extCpu = cpu; g_extCool = coolant; g_extAt = GetTickCount64();
    LeaveCriticalSection(&g_cs);
}

/* fans on an air cooler (no AIO): on the CPU's temperature. A Ryzen jumps 15 degrees for a second when a program opens, so
 * it moves in steps of 5 and takes its time coming down (2.9.156) */
void fanDefaultAir(FanCurve *f)
{
    static const unsigned char cx[6] = { 45, 60, 70, 78, 85, 92 }, cy[6] = { 25, 38, 50, 65, 85, 100 };
    memset(f, 0, sizeof *f);
    lstrcpyW(f->name, L"CPU Fans");
    f->src = FSRC_CPU; f->mix = FMIX_ONE; f->mask = 1u << FSRC_CPU; f->hyst = 5; f->resp = 10; f->maxSpd = 100; f->tMin = 20; f->tMax = 100;
    f->cv.n = 6; memcpy(f->cv.x, cx, 6); memcpy(f->cv.y, cy, 6);
}

/* "Radiator Fans" on CPU_FAN: on the coolant, like the AIO tab's fan curve (used instead while cpuSync is on) */
void fanDefaultCpu(FanCurve *f)
{
    static const unsigned char cx[5] = { 25, 30, 34, 38, 42 }, cy[5] = { 25, 30, 40, 60, 100 };
    memset(f, 0, sizeof *f);
    lstrcpyW(f->name, L"CPU Fans");
    f->src = FSRC_COOL; f->mix = FMIX_ONE; f->mask = 1u << FSRC_COOL; f->hyst = 1; f->resp = 3; f->maxSpd = 100; f->tMin = 20; f->tMax = 60;
    f->cv.n = 5; memcpy(f->cv.x, cx, 5); memcpy(f->cv.y, cy, 5);
}

void fanDefaults(FanCfg *c)
{
    static const unsigned char tx[5] = { 40, 55, 65, 72, 80 }, ty[5] = { 30, 35, 45, 60, 100 };
    static const unsigned char gx[8] = { 30, 56, 60, 65, 71, 76, 81, 86 }, gy[8] = { 21, 30, 33, 38, 45, 55, 70, 100 };
    memset(c, 0, sizeof *c);
    c->version = FANCFG_VERSION; c->size = sizeof *c;
    c->master = 0;                              /* off until turned on */
    c->delay = 30;
    c->en[FT_CHASSIS] = c->en[FT_GPU] = c->en[FT_CPU] = 1;
    c->cpuSync = 1;
    FanCurve *f = &c->c[FT_CHASSIS];
    lstrcpyW(f->name, L"Case Fans");
    f->src = FSRC_GEDGE; f->mix = FMIX_ONE; f->mask = 1u << FSRC_GEDGE; f->hyst = 3; f->resp = 3; f->maxSpd = 100; f->tMin = 20; f->tMax = 120;
    f->cv.n = 5; memcpy(f->cv.x, tx, 5); memcpy(f->cv.y, ty, 5);
    f = &c->c[FT_GPU];
    lstrcpyW(f->name, L"GPU Fans");
    f->src = FSRC_GEDGE; f->mix = FMIX_ONE; f->mask = 1u << FSRC_GEDGE; f->hyst = 3; f->resp = 5; f->maxSpd = 100; f->tMin = 20; f->tMax = 120;
    f->cv.n = 8; memcpy(f->cv.x, gx, 8); memcpy(f->cv.y, gy, 8);
    fanDefaultCpu(&c->c[FT_CPU]);
}

static void initOnce(void)
{
    static LONG done;
    if (InterlockedCompareExchange(&done, 1, 0) == 0) {
        InitializeCriticalSection(&g_cs);
        InitializeCriticalSection(&g_pioCs);
        InitializeCriticalSection(&g_ctlCs);
        InitializeCriticalSection(&g_ssdCs);
    }
}

void fanSetCfg(const FanCfg *c)
{
    initOnce();
    EnterCriticalSection(&g_ctlCs);
    g_cfg = *c;
    LeaveCriticalSection(&g_ctlCs);
}

/* ---------------------------------------------------------------- worker */
static DWORD WINAPI worker(LPVOID unused)
{
    (void)unused;
    boardName();
    markerRead();
    for (int i = 0; i < FSRC_N; i++) g_holdT[i] = NAN;
    for (int i = 0; i < FAN_MAXSEN; i++) g_senHoldT[i] = NAN;
    for (int i = 0; i < FAN_MAXCH; i++) g_holdChRpm[i] = g_holdChPwm[i] = g_holdChMode[i] = -1;
    ULONGLONG nextDetect = 0, nextFull = 0, nextProc = 0, lastSpin[FAN_MAXCH] = { 0 };
    for (;;) {
        ULONGLONG now = GetTickCount64();
        InterlockedExchange64(&g_beat, (LONG64)now);
        InterlockedExchange(&g_step, 1);
        if (g_sio != SIO_OK && now >= nextDetect) {
            int st = SIO_WAIT;
            EnterCriticalSection(&g_pioCs);
            if (pioOpen(&st)) {
                if (isaLock(200)) { st = detect(); isaUnlock(); }
                else st = SIO_BUSY;
            }
            LeaveCriticalSection(&g_pioCs);
            g_sio = st;
            nextDetect = now + (st == SIO_BUSY ? 2000 : 30000);
        }
        FanView v;
        memset(&v, 0, sizeof v);
        v.ok = 1;
        v.at = now;
        v.sio = g_sio;
        for (int i = 0; i < FSRC_N; i++) v.src[i] = NAN;
        lstrcpynW(v.board, g_board, 64);
        lstrcpynW(v.chip, g_chip, 32);
        v.chipId = g_chipId; v.rev = g_rev; v.slot = g_slot; v.base = g_base; v.baseRaw = g_baseRaw;
        InterlockedExchange(&g_step, 2);
        int boardOk = readBoard(&v);
        if (!boardOk) {                                          /* bus busy this second: keep the last live snapshot */
            EnterCriticalSection(&g_cs);
            memcpy(v.ch, g_next.ch, sizeof v.ch);
            memcpy(v.sen, g_next.sen, sizeof v.sen);
            v.nsen = g_next.nsen;
            /* src[FSRC_MB] is filled by holdSrc below from g_holdT */
            LeaveCriticalSection(&g_cs);
        }
        /* motherboard Super I/O sensors: keep a row + last valid value for 30 s; never show one that was never valid */
        {
            FanSen live[FAN_MAXSEN];
            int nl = v.nsen;
            memcpy(live, v.sen, sizeof live);
            for (int i = 0; i < nl; i++) {
                int slot = -1;
                for (int j = 0; j < g_senHoldN; j++) if (!lstrcmpW(g_senHoldName[j], live[i].name)) { slot = j; break; }
                if (slot < 0 && g_senHoldN < FAN_MAXSEN && plausible(live[i].t)) {
                    slot = g_senHoldN++;
                    lstrcpynW(g_senHoldName[slot], live[i].name, 40);
                }
                if (slot >= 0 && plausible(live[i].t)) { g_senHoldT[slot] = live[i].t; g_senHoldAt[slot] = now; }
            }
            v.nsen = 0;
            for (int j = 0; j < g_senHoldN; j++) {
                if (!(g_senHoldAt[j] && now - g_senHoldAt[j] <= HOLD_UI)) continue;
                lstrcpynW(v.sen[v.nsen].name, g_senHoldName[j], 40);
                v.sen[v.nsen].t = g_senHoldT[j];
                v.senShow[v.nsen] = 1;
                v.nsen++;
            }
        }
        for (int i = 0; i < FAN_MAXCH; i++) {
            /* last known PWM / mode / RPM: only a missed read (rpm < 0) is held, never a real 0 RPM.
             * PWM alone is not "spinning": Extra Flow and the AIO Pump sit at 70%/100% with 0 RPM. */
            if (v.ch[i].rpm > 0) {
                lastSpin[i] = now;
                g_holdChRpm[i] = v.ch[i].rpm; g_holdChPwm[i] = v.ch[i].pwm; g_holdChMode[i] = v.ch[i].mode; g_holdChAt[i] = now;
            } else if (v.ch[i].rpm < 0 && g_holdChAt[i] && now - g_holdChAt[i] <= HOLD_UI) {
                v.ch[i].rpm = g_holdChRpm[i];
                if (v.ch[i].pwm < 0) v.ch[i].pwm = g_holdChPwm[i];
                if (v.ch[i].mode < 0) v.ch[i].mode = g_holdChMode[i];
            }
            int spinning = lastSpin[i] && now - lastSpin[i] < 5000;
            int taken = g_h[i].taken;
            /* the Chassis Fan header that Panel controls is always shown, even at 0 RPM: its card holds the on/off
             * switch, and a stopped fan on it is a fault to see, not an empty header to hide */
            int keep = i == 0 && g_kind == 1 && isB850I();
            /* other headers: never shown if they have not spun since start; hidden after 5 s at 0 RPM */
            if (!spinning && !taken && !keep) v.ch[i].shown = 0;
        }

        GpuFanInfo gi;
        int full = now >= nextFull;
        if (full) nextFull = now + (g_c[FT_GPU].taken ? 3000 : 10000);
        /* never wait on the ADLX lock (another part of Panel may be opening a session): if it is busy, the last reading
         * stands in, for up to 10 s; after that the GPU values count as lost as before */
        static GpuFanInfo lastGi;
        static ULONGLONG lastGiAt;
        /* the first reading waits for ADLX (it is starting up then, under its lock), so Panel takes the GPU fans
         * as soon as possible instead of leaving them on the driver's own curve for the first seconds */
        InterlockedExchange(&g_step, 3);
        int gr = lastGiAt ? gpuFanReadTry(&gi, full) : gpuFanRead(&gi, full);
        /* a failed read (the driver didn't answer for a moment), or a full read that suddenly says manual fan tuning
         * isn't there, counts as busy too: the last good reading stands in for up to 10 s. Before 2.9.51 one such
         * read let go of the GPU fans (the driver's own curve, a spin-up) and took them again 3 s later. */
        static int lastMft;                                      /* the last full reading's manual fan tuning flag */
        int bad = gr <= 0 || !gi.ok || (full && !gi.mft && lastMft);
        if (bad && lastGiAt && now - lastGiAt <= 10000) {
            if (gr >= 0) g_gpuGlitch++;                      /* main.c logs it */
            gi = lastGi;
            full = 0;                                            /* the curve / tuning fields: the last full reading's (below) */
            nextFull = now + 1000;                               /* and try a full reading again soon */
        } else if (gr < 0 || (bad && !lastGiAt)) memset(&gi, 0, sizeof gi);
        else if (!bad) { lastGi = gi; lastGiAt = now; if (full) lastMft = gi.mft; }
        if (!full) {                                             /* keep the last curve read for the check */
            EnterCriticalSection(&g_cs);
            GpuFanInfo o = g_gpu;
            LeaveCriticalSection(&g_cs);
            gi.mft = o.mft; gi.nst = o.nst; memcpy(gi.stSpd, o.stSpd, sizeof gi.stSpd); memcpy(gi.stTmp, o.stTmp, sizeof gi.stTmp);
            gi.zeroSup = o.zeroSup; gi.zeroOn = o.zeroOn; gi.spdMin = o.spdMin; gi.spdMax = o.spdMax;
        }
        InterlockedExchange(&g_step, 4);
        adlRead();
        InterlockedExchange(&g_step, 5);
        v.gEdge = v.gHot = v.gMem = NAN;
        v.gRpm = v.gPct = -1;
        v.gpuOk = gi.ok || g_pmOk;
        v.gpuGlitch = (int)g_gpuGlitch;
        lstrcpynW(v.gpuName, gi.name[0] ? gi.name : L"AMD Radeon", 64);
        if (gi.has & GF_EDGE) v.gEdge = (float)gi.edge;
        if (gi.has & GF_HOT) v.gHot = (float)gi.hot;
        if (gi.has & GF_MEM) v.gMem = (float)gi.mem;
        if (gi.has & GF_RPM) v.gRpm = gi.rpm;
        if (g_pmOk) {
            if (isnan(v.gEdge) && g_pm.sensors[PM_EDGE].supported) v.gEdge = (float)g_pm.sensors[PM_EDGE].value;
            if (isnan(v.gHot) && g_pm.sensors[PM_HOTSPOT].supported) v.gHot = (float)g_pm.sensors[PM_HOTSPOT].value;
            if (isnan(v.gMem) && g_pm.sensors[PM_MEM].supported) v.gMem = (float)g_pm.sensors[PM_MEM].value;
            if (v.gRpm < 0 && g_pm.sensors[PM_FAN_RPM].supported) v.gRpm = g_pm.sensors[PM_FAN_RPM].value;
            if (g_pm.sensors[PM_FAN_PCT].supported) v.gPct = g_pm.sensors[PM_FAN_PCT].value;
        }
        /* 2.9.154: what the fault watch needs from the same reading */
        v.gUse = v.gPow = v.gClk = v.gLanes = v.gThrT = -1;
        if (g_pmOk) {
#define PMV(i) (g_pm.sensors[i].supported ? g_pm.sensors[i].value : -1)
            v.gUse = PMV(PM_USE); v.gClk = PMV(PM_GFXCLK); v.gLanes = PMV(PM_LANES);
            v.gPow = PMV(PM_BOARDPWR) > 0 ? PMV(PM_BOARDPWR) : PMV(PM_POWER);
            for (int k = PM_THR_GFX; k <= PM_THR_VR; k++) if (PMV(k) > v.gThrT) v.gThrT = PMV(k);
#undef PMV
        }
        if (!plausible(v.gEdge)) v.gEdge = NAN;
        if (!plausible(v.gHot)) v.gHot = NAN;
        if (!plausible(v.gMem)) v.gMem = NAN;
        if (v.gRpm >= 0 || v.gPct >= 0) { if (v.gRpm >= 0) g_holdGpuRpm = v.gRpm; if (v.gPct >= 0) g_holdGpuPct = v.gPct; g_holdGpuAt = now; }
        else if (g_holdGpuAt && now - g_holdGpuAt <= HOLD_UI) {
            if (v.gRpm < 0) v.gRpm = g_holdGpuRpm;
            if (v.gPct < 0) v.gPct = g_holdGpuPct;
        }
        v.gMin = gi.spdMin; v.gMax = gi.spdMax;

        /* NVMe drives: list every minute, temperatures every 5 s (a new drive is read at once). A reading counts
         * for 15 s, so two missed reads change nothing; after that the drive's value is lost (curves: failsafe). */
        /* the drives are read on their own thread (ssdThread): a drive that hangs never stops the fan control */
        Ssd sp[FAN_MAXSSD];
        EnterCriticalSection(&g_ssdCs);
        int nsp = g_nssdPub;
        memcpy(sp, g_ssdPub, sizeof sp);
        LeaveCriticalSection(&g_ssdCs);
        v.nssd = nsp;
        for (int i = 0; i < nsp; i++) {
            swprintf(v.srcName[FSRC_SSD0 + i], 40, L"SSD %lc:", (wint_t)sp[i].letter);
            lstrcpynW(v.srcSub[FSRC_SSD0 + i], sp[i].model, 48);
            holdSrc(FSRC_SSD0 + i, sp[i].at && now - sp[i].at <= 15000 ? sp[i].t : NAN, now, &v);
            if (sp[i].stuck) v.srcStuck[FSRC_SSD0 + i] = 1;   /* wrote 8+ GB in 15 min without warming 2 degrees */
            if (i < 4) {
                v.ssdHealth[i] = sp[i].hOk;
                v.ssdTmt1Cnt[i] = sp[i].tmt1Cnt; v.ssdTmt2Cnt[i] = sp[i].tmt2Cnt; v.ssdTmt1S[i] = sp[i].tmt1S; v.ssdTmt2S[i] = sp[i].tmt2S;
                v.ssdWarnMin[i] = sp[i].warnMin; v.ssdCritMin[i] = sp[i].critMin; v.ssdCritWarn[i] = sp[i].critWarn;
                v.ssdSpare[i] = sp[i].spare; v.ssdSpareMin[i] = sp[i].spareMin; v.ssdUsed[i] = sp[i].used; v.ssdMedia[i] = sp[i].media;
            }
        }

        float cpuLive = NAN, coolLive = NAN;
        EnterCriticalSection(&g_cs);
        if (g_extAt && now - g_extAt <= 3000) {
            cpuLive = plausible(g_extCpu) ? g_extCpu : NAN;
            coolLive = plausible(g_extCool) ? g_extCool : NAN;
        }
        LeaveCriticalSection(&g_cs);
        holdSrc(FSRC_CPU, cpuLive, now, &v);
        holdSrc(FSRC_COOL, coolLive, now, &v);
        holdSrc(FSRC_GEDGE, v.gEdge, now, &v);
        holdSrc(FSRC_GHOT, v.gHot, now, &v);
        holdSrc(FSRC_GMEM, v.gMem, now, &v);
        holdSrc(FSRC_MB, v.src[FSRC_MB], now, &v);
        {   /* 2.9.130, stuck sensors: a reading that has not moved at all for a long time while the PC around it changed
             * is not believed: CPU 20 min; coolant 30 min while the CPU moved 5+ degrees; GPU 15 min while its hotspot moved
             * 5+ degrees. The curves then treat it as lost (the failsafe), until it moves again. */
            static const int ids[3] = { FSRC_CPU, FSRC_COOL, FSRC_GEDGE };
            static float last[3] = { NAN, NAN, NAN }, wLo[3], wHi[3];
            static ULONGLONG since[3];
            for (int k = 0; k < 3; k++) {
                int i = ids[k];
                float x = v.src[i], ref = k == 1 ? v.src[FSRC_CPU] : k == 2 ? v.src[FSRC_GHOT] : NAN;
                if (isnan(x)) { last[k] = NAN; continue; }
                if (isnan(last[k]) || x != last[k]) { last[k] = x; since[k] = now; wLo[k] = wHi[k] = isnan(ref) ? 0 : ref; continue; }
                if (!isnan(ref)) { if (ref < wLo[k]) wLo[k] = ref; if (ref > wHi[k]) wHi[k] = ref; }
                ULONGLONG lim = k == 0 ? 1200000ull : k == 1 ? 1800000ull : 900000ull;
                int moved = k == 0 || wHi[k] - wLo[k] >= (k == 2 ? 10.0f : 5.0f);   /* GPU: whole degrees; the hotspot must swing 10+ */
                if (now - since[k] >= lim && moved) { v.srcStuck[i] = 1; v.src[i] = NAN; }
            }
        }
        lstrcpyW(v.srcName[FSRC_CPU], L"CPU"); lstrcpyW(v.srcSub[FSRC_CPU], L"Tctl/Tdie");
        lstrcpyW(v.srcName[FSRC_GEDGE], L"GPU"); lstrcpynW(v.srcSub[FSRC_GEDGE], v.gpuName, 48);
        lstrcpyW(v.srcName[FSRC_GHOT], L"GPU hotspot");
        lstrcpyW(v.srcName[FSRC_GMEM], L"GPU memory");
        lstrcpyW(v.srcName[FSRC_COOL], L"Coolant"); lstrcpyW(v.srcSub[FSRC_COOL], L"Titan 280 RX");
        lstrcpyW(v.srcName[FSRC_MB], L"Motherboard"); lstrcpynW(v.srcSub[FSRC_MB], g_chip, 48);

        InterlockedExchange(&g_step, 6);
        if (now >= nextProc) { g_procs = procScan(); nextProc = now + 2000; }
        v.fanControlRunning = (g_procs & PR_FANCONTROL) != 0;
        v.warn[0] = 0;
        if (g_procs & PR_ARMOURY) lstrcpyW(v.warn, L"Armoury Crate is running and may change the fans");
        else if (g_procs & PR_GCC) lstrcpyW(v.warn, L"Gigabyte Control Center is running and may change the GPU fan");

        InterlockedExchange(&g_step, 7);
        control(&v, &gi, now);
        InterlockedExchange(&g_step, 0);

        EnterCriticalSection(&g_cs);
        g_next = v;
        g_gpu = gi;
        LeaveCriticalSection(&g_cs);
        if (g_notify) PostMessageW(g_notify, g_msg, 0, 0);
        Sleep(1000);
    }
    return 0;
}

/* NVMe temperatures on their own thread: list every minute, temperatures every 5 s (a new drive at once).
 * A drive that hangs in DeviceIoControl only stops this thread; the worker reads what was last published. */
static DWORD WINAPI ssdThread(LPVOID unused)
{
    (void)unused;
    ULONGLONG nextScan = 0, nextSsd = 0;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now >= nextScan) { if (ssdScan()) nextSsd = now; nextScan = now + 60000; }
        if (now >= nextSsd) {
            for (int i = 0; i < g_nssd; i++) {
                float t = ssdTemp(g_ssd[i].h, &g_ssd[i].tProp, &g_ssd[i].tLog, g_ssd[i].sen);
                {
                    Ssd *s = &g_ssd[i];
                    DISK_PERFORMANCE dp;
                    DWORD r2 = 0;
                    memset(&dp, 0, sizeof dp);
                    if (plausible(t) && DeviceIoControl(s->h, IOCTL_DISK_PERFORMANCE, NULL, 0, &dp, sizeof dp, &r2, NULL)) {
                        s->wr[s->wi] = (ULONGLONG)dp.BytesWritten.QuadPart; s->wt[s->wi] = t;
                        s->wi = (s->wi + 1) % 180;
                        if (s->wn < 180) s->wn++;
                        int old = (s->wi - s->wn + 180) % 180, last = (s->wi + 179) % 180;
                        float lo = 999, hi = -999;
                        for (int k = 0; k < s->wn; k++) { float x = s->wt[(old + k) % 180]; if (x < lo) lo = x; if (x > hi) hi = x; }
                        s->wGB = s->wr[last] >= s->wr[old] ? (float)(s->wr[last] - s->wr[old]) / 1e9f : 0;
                        s->wSpan = hi - lo;
                        /* 1.1.14: a drive under a big heatsink (the board's) can write a download's worth and stay within a
                         * degree; frozen now means not one degree in 15 min while writing 24+ GB */
                        s->stuck = s->wGB >= 24.0f && s->wSpan < 1.0f;
                    }
                }
                if (plausible(t)) {
                    if (t != g_ssd[i].t || !g_ssd[i].changedAt) g_ssd[i].changedAt = GetTickCount64();
                    g_ssd[i].t = t; g_ssd[i].at = GetTickCount64();
                }
                if (!g_ssd[i].hAt || GetTickCount64() - g_ssd[i].hAt >= 60000) { if (!ssdHealth(g_ssd[i].h, &g_ssd[i])) g_ssd[i].hAt = GetTickCount64(); }
            }
            nextSsd = now + 5000;
        }
        EnterCriticalSection(&g_ssdCs);
        memcpy(g_ssdPub, g_ssd, sizeof g_ssdPub);
        g_nssdPub = g_nssd;
        LeaveCriticalSection(&g_ssdCs);
        Sleep(1000);
    }
    return 0;
}

/* if the worker stops looping for 10 s (a driver call that never returns), the board fans go back to the BIOS's own
 * control instead of staying at their last speed. Once per stall; the worker takes them again when it runs again.
 * The GPU fans are not touched here: a stall is most likely inside the GPU driver, and the driver keeps its own limits. */
static DWORD WINAPI watchdog(LPVOID unused)
{
    (void)unused;
    int fired = 0;
    ULONGLONG tried = 0;
    for (;;) {
        Sleep(1000);
        ULONGLONG beat = (ULONGLONG)g_beat, now = GetTickCount64();
        if (!beat || now - beat < 10000) { fired = 0; continue; }
        if (g_halt) continue;
        if (fired) {                             /* 2.9.155: a header that could not be given back (the port was locked): again every 3 s */
            int left = 0;
            for (int ch = 0; ch < FAN_MAXCH; ch++) if (g_h[ch].taken || g_h[ch].saved) left = 1;
            if (!left || now - tried < 3000) continue;
        } else InterlockedIncrement(&g_wdTrips);
        fired = 1;
        tried = now;
        int locked = TryEnterCriticalSection(&g_ctlCs);
        for (int ch = 0; ch < FAN_MAXCH; ch++) if (g_h[ch].taken || g_h[ch].saved) releaseCh(ch, 1000);
        if (locked) LeaveCriticalSection(&g_ctlCs);
    }
    return 0;
}

int fanWatchdogTrips(void) { return (int)g_wdTrips; }

const wchar_t *fanLoopStep(void)
{
    static const wchar_t *const n[] = { L"publishing", L"Super I/O detect", L"motherboard sensors (PawnIO)", L"GPU fan read (ADLX)",
        L"GPU sensors (ADL)", L"sensor bookkeeping", L"process scan", L"waiting for the fan settings lock", L"fan control",
        L"motherboard fan write (PawnIO)", L"GPU fan save (ADLX)", L"GPU fan write (ADLX)" };
    LONG s = g_step;
    return s >= 0 && s < (LONG)(sizeof n / sizeof n[0]) ? n[s] : L"?";
}

void fanStart(HWND notify, UINT msg, int startDelayed)
{
    initOnce();
    g_notify = notify;
    g_msg = msg;
    g_delayArm = startDelayed;
    HANDLE t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(t); }
    t = CreateThread(NULL, 0, ssdThread, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
    t = CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(t); }
}

void fanUpdate(void)
{
    initOnce();
    EnterCriticalSection(&g_cs);
    g_view = g_next;
    LeaveCriticalSection(&g_cs);
}

const FanView *fanView(void) { return &g_view; }

const wchar_t *fanModeName(int mode)
{
    switch (mode) {
    case 0: return L"Manual";
    case 1: return L"Thermal Cruise";
    case 2: return L"Speed Cruise";
    case 3: return L"SmartFan III";
    case 4: return L"SmartFan IV";
    default: return mode < 0 ? L"\x2013" : L"Other";
    }
}

static const wchar_t *sioText(int s)
{
    switch (s) {
    case SIO_OK: return L"ok";
    case SIO_NO_PAWNIO: return L"PawnIO driver not installed";
    case SIO_NO_ACCESS: return L"no access to PawnIO (run as administrator)";
    case SIO_NO_MODULE: return L"PawnIO refused the LpcIO module";
    case SIO_BUSY: return L"ISA bus mutex busy";
    case SIO_NOT_FOUND: return L"no Super I/O at 0x2E/0x4E";
    case SIO_UNKNOWN: return L"unsupported chip or base";
    case SIO_DENIED: return L"PawnIO refused the hardware monitor ports";
    case SIO_BADVENDOR: return L"vendor ID is not Nuvoton";
    default: return L"starting";
    }
}

static void cat(wchar_t *out, int cap, const wchar_t *fmt, ...)
{
    wchar_t t[400];
    va_list a;
    va_start(a, fmt);
    vswprintf(t, 400, fmt, a);
    va_end(a);
    if (lstrlenW(out) + lstrlenW(t) + 3 < cap) { lstrcatW(out, t); lstrcatW(out, L"\r\n"); }
}

void fanDiag(wchar_t *out, int cap)
{
    initOnce();
    out[0] = 0;
    EnterCriticalSection(&g_cs);
    FanView v = g_next;
    GpuFanInfo gi = g_gpu;
    LeaveCriticalSection(&g_cs);

    cat(out, cap, L"Flux Fans diagnostics");
    cat(out, cap, L"Board: %ls", g_board);
    cat(out, cap, L"Super I/O: %ls (%ls)", g_chip[0] ? g_chip : L"\x2013", sioText(g_sio));
    cat(out, cap, L"Chip ID %02X revision %02X, config port %ls, HWM base %04X (raw %04X, alternate %04X), LDN 0x0B active %02X, config 0x28 %02X",
        g_chipId & 0xFF, g_rev & 0xFF, g_slot == 1 ? L"0x4E" : g_slot == 0 ? L"0x2E" : L"\x2013", g_base, g_baseRaw & 0xFFFF,
        g_baseAlt & 0xFFFF, g_ldnAct & 0xFF, g_lock28 & 0xFF);
    cat(out, cap, L"Detection log:");
    if (lstrlenW(out) + lstrlenW(g_detectLog) + 3 < cap) lstrcatW(out, g_detectLog);

    if (g_sio == SIO_OK && isaLock(200)) {
        EnterCriticalSection(&g_pioCs);
        hwmBegin();
        cat(out, cap, L"Vendor ID (0x804F/0x004F): %02X%02X, bank before reading: %d", hwm(0x804F) & 0xFF, hwm(0x004F) & 0xFF, g_bank0);
        cat(out, cap, L"Per channel (mode = bits 7:4 of 0x?02: 0 manual, 1 Thermal Cruise, 2 Speed Cruise, 4 SmartFan IV):");
        for (int i = 0; i < FAN_MAXCH; i++) {
            int b = FAN_BANK[i];
            int hi = hwm(FAN_COUNT[i]), lo = hwm(FAN_COUNT[i] + 1), rh = hwm(FAN_RPM16[i]), rl = hwm(FAN_RPM16[i] + 1);
            int pl = hwm(PWM_OUT_LHM6701[i]), px = hwm(PWM_OUT_LINUX[i]), md = hwm(b + 2), cmd = hwm(b + 9), sel = hwm(b);
            cat(out, cap, L"  ch%d %-15ls count %02X %02X (%d) rpm16 %02X%02X (%d) | pwm LHM[%03X]=%02X Linux[%03X]=%02X | mode[%03X]=%02X (%ls) cmd[%03X]=%02X tempsel[%03X]=%02X",
                i, v.ch[i].name, hi & 0xFF, lo & 0xFF, v.ch[i].rpm, rh & 0xFF, rl & 0xFF, (rh << 8) | (rl & 0xFF),
                PWM_OUT_LHM6701[i], pl & 0xFF, PWM_OUT_LINUX[i], px & 0xFF, b + 2, md & 0xFF, fanModeName(md < 0 ? -1 : (md >> 4) & 0xF),
                b + 9, cmd & 0xFF, b, sel & 0xFF);
            wchar_t row[200] = L"", t[8];
            for (int r = 0; r < 0x40; r++) { swprintf(t, 8, L"%02X ", hwm(b + r) & 0xFF); lstrcatW(row, t); if (r == 0x1F) { cat(out, cap, L"    %03X: %ls", b, row); row[0] = 0; } }
            cat(out, cap, L"    %03X: %ls", b + 0x20, row);
        }
        static const int temps[] = { 0x073, 0x075, 0x077, 0x079, 0x07B, 0x027, 0x150, 0x409, 0x490, 0x491, 0x492, 0x493, 0x494, 0x495, 0x496, 0x497,
                                     0x4A2, 0x4F4, 0x4F5, 0x621, 0x622, 0x670, 0x672, 0x674, 0x676, 0x678, 0x67A };
        wchar_t row[400] = L"", t[16];
        for (unsigned i = 0; i < sizeof temps / sizeof temps[0]; i++) { swprintf(t, 16, L"%03X=%02X ", temps[i], hwm(temps[i]) & 0xFF); lstrcatW(row, t); }
        cat(out, cap, L"Temperature registers (raw): %ls", row);
        row[0] = 0;
        for (int r = 0x480; r < 0x490; r++) { swprintf(t, 16, L"%02X ", hwm(r) & 0xFF); lstrcatW(row, t); }
        cat(out, cap, L"Voltage registers 0x480-0x48F (raw): %ls", row);
        hwmEnd();
        LeaveCriticalSection(&g_pioCs);
        isaUnlock();
    } else if (g_sio == SIO_OK) cat(out, cap, L"ISA bus mutex busy: no register dump this time");

    cat(out, cap, L"Sensors shown:");
    for (int i = 0; i < v.nsen; i++) cat(out, cap, L"  %ls = %.1f", v.sen[i].name, v.sen[i].t);
    cat(out, cap, L"GPU (ADLX): ok %d, %ls, edge %.1f, hotspot %.1f, memory %.1f, fan %d RPM (range %d-%d), has %X",
        gi.ok, gi.name, gi.edge, gi.hot, gi.mem, gi.rpm, gi.rpmMin, gi.rpmMax, gi.has);
    cat(out, cap, L"GPU fan speed: ADLX %d, sensor log %d rpm\r\n", gi.rpmAdlx, gi.rpmAdl);
    cat(out, cap, L"GPU manual fan tuning (read only): supported %d, speed range %d-%d step %d, temperature range %d-%d, zero RPM supported %d on %d, "
                 L"target fan speed supported %d value %d (%d-%d), min fan speed supported %d value %d",
        gi.mft, gi.spdMin, gi.spdMax, gi.spdStep, gi.tMin, gi.tMax, gi.zeroSup, gi.zeroOn, gi.tgtSup, gi.tgt, gi.tgtMin, gi.tgtMax, gi.minSup, gi.minSpd);
    {
        wchar_t row[200] = L"", t[24];
        for (int i = 0; i < gi.nst && i < 8; i++) { swprintf(t, 24, L"%d\x00B0/%d%% ", gi.stTmp[i], gi.stSpd[i]); lstrcatW(row, t); }
        cat(out, cap, L"GPU fan curve states: %ls", gi.nst ? row : L"\x2013");
    }
    cat(out, cap, L"GPU (ADL PMLog, adapter %d): ok %d, edge %d (%d), mem %d (%d), hotspot %d (%d), fan %d RPM (%d), fan %d%% (%d)",
        g_adlAdapter, g_pmOk, g_pm.sensors[PM_EDGE].value, g_pm.sensors[PM_EDGE].supported, g_pm.sensors[PM_MEM].value, g_pm.sensors[PM_MEM].supported,
        g_pm.sensors[PM_HOTSPOT].value, g_pm.sensors[PM_HOTSPOT].supported, g_pm.sensors[PM_FAN_RPM].value, g_pm.sensors[PM_FAN_RPM].supported,
        g_pm.sensors[PM_FAN_PCT].value, g_pm.sensors[PM_FAN_PCT].supported);
    cat(out, cap, L"Watchdog: board fans given back to the BIOS %d time(s)", (int)g_wdTrips);
    cat(out, cap, L"Other software: Fan Control %d, Armoury Crate %d, GCC %d, iCUE %d", (g_procs & PR_FANCONTROL) != 0,
        (g_procs & PR_ARMOURY) != 0, (g_procs & PR_GCC) != 0, (g_procs & PR_ICUE) != 0);
    {
        Ssd sp[FAN_MAXSSD];
        EnterCriticalSection(&g_ssdCs);
        int nsp = g_nssdPub;
        memcpy(sp, g_ssdPub, sizeof sp);
        LeaveCriticalSection(&g_ssdCs);
        for (int i = 0; i < nsp; i++) {
            wchar_t sn[120] = L"", p[16];
            for (int k = 0; k < 8; k++) if (!isnan(sp[i].sen[k])) { swprintf(p, 16, L" s%d=%.0f", k + 1, sp[i].sen[k]); lstrcatW(sn, p); }
            cat(out, cap, L"NVMe: PhysicalDrive%d %lc: %ls = %.0f (Windows property %.0f, drive health log %.0f;%ls) unchanged for %llu min; "
                          L"last 15 min: wrote %.1f GB, temperature moved %.0f\x00B0%ls",
                sp[i].disk, sp[i].letter, sp[i].model, sp[i].t, sp[i].tProp, sp[i].tLog, sn[0] ? sn : L" no extra sensors",
                sp[i].changedAt ? (GetTickCount64() - sp[i].changedAt) / 60000 : 0ull, sp[i].wGB, sp[i].wn ? sp[i].wSpan : 0.0f,
                sp[i].stuck ? L" (NOT RESPONDING)" : L"");
        }
    }
    {
        static const wchar_t *sn[] = { L"off", L"waiting", L"Flux", L"failsafe 100%", L"blocked (Fan Control)", L"not available", L"write failed" };
        EnterCriticalSection(&g_ctlCs);
        cat(out, cap, L"Control: master %d, start delay %d s, halted %d, left %d s", g_cfg.master, g_cfg.delay, (int)g_halt, v.waitS);
        for (int t = 0; t < FAN_NT; t++) {
            const FanCurve *f = &g_cfg.c[t];
            wchar_t pts[160] = L"", x[20];
            for (int i = 0; i < f->cv.n; i++) { swprintf(x, 20, L"%d/%d ", f->cv.x[i], f->cv.y[i]); lstrcatW(pts, x); }
            cat(out, cap, L"  %ls -> %ls: enabled %d, %ls, out %d%%, at %.1f, source %d mix %d mask %X, hysteresis %d C %d s, max %d%%, points %ls",
                f->name, t == FT_GPU ? L"GPU" : t == FT_CPU ? L"CPU headers" : L"case headers", g_cfg.en[t], sn[v.ctl[t] >= 0 && v.ctl[t] <= 6 ? v.ctl[t] : 0], v.outPct[t], v.inT[t],
                f->src, f->mix, f->mask, f->hyst, f->resp, f->maxSpd, pts);
        }
        for (int ch = 0; ch < FAN_MAXCH; ch++)
            cat(out, cap, L"  header %d %ls: role %d (drives %d), taken %d saved %d, mode %02X command %02X, last PWM written %d, command now %02X",
                ch, v.ch[ch].name, hdrRole(ch), hdrT(ch), g_h[ch].taken, g_h[ch].saved, g_modeS[ch] & 0xFF, g_cmdS[ch] & 0xFF, g_h[ch].lastPwm, g_chCmd[ch] & 0xFF);
        cat(out, cap, L"  roles chosen by hand %d, fans on CPU_FAN %d, AIO curve sync %d (curve on coolant %d)", (int)g_roleSet, (int)g_cpuFans, g_cfg.cpuSync, (int)g_aioCurveOk);
        wchar_t row[200] = L"", t2[24];
        for (int i = 0; i < g_gsave.n; i++) { swprintf(t2, 24, L"%d\x00B0/%d%% ", g_gsave.tmp[i], g_gsave.spd[i]); lstrcatW(row, t2); }
        cat(out, cap, L"  GPU saved: %d, points %ls, zero RPM %d/%d, range %d-%d", g_c[1].saved, row, g_gsave.zeroSup, g_gsave.zeroOn, g_gsave.spdMin, g_gsave.spdMax);
        cat(out, cap, L"  Restore marker from a previous run: headers %X, GPU %d", g_pend.mask, g_pend.gpu);
        cat(out, cap, L"  Tune Checker: %ls", v.chk);
        LeaveCriticalSection(&g_ctlCs);
    }
    {
        int n = lstrlenW(out);
        if (n && n + 4 < cap) { lstrcatW(out, L"\r\n"); n = lstrlenW(out); }
        if (n < cap) gpuTuneDiag(out + n, cap - n);
    }
}