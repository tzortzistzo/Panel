/* tunecpu.c (Tune Check's cpu.c) - Curve Optimizer per core (Ryzen 7000 / 9000) through the PawnIO driver
 * and its signed RyzenSMU module (resource 3; resource 2 is AIO Control's AMDFamily17 module), plus memory speed from SMBIOS.
 * Read-only: the only SMU message sent is GetDldoPsmMargin (0xD5), and only on
 * the CPU families where that number means exactly that (as in ZenStates-Core). */
#include <windows.h>
#include <winioctl.h>
#include <string.h>
#include <stdint.h>
#include "tune.h"

#define PIO_DEVTYPE   (41394u << 16)
#define PIO_LOAD      (PIO_DEVTYPE | (0x821u << 2))
#define PIO_EXECUTE   (PIO_DEVTYPE | (0x841u << 2))

/* RyzenSMU code names (PawnIO.Modules RyzenSMU.p) */
#define CN_RAPHAEL      16
#define CN_GRANITERIDGE 17
#define CN_DRAGONRANGE  28
#define SMU_GET_DLDO_PSM_MARGIN 0xD5

static HANDLE g_pio = INVALID_HANDLE_VALUE, g_pci;

static int pioExec(const char *fn, const unsigned long long *in, int nin, unsigned long long *out, int nout)
{
    BYTE buf[32 + 8 * 8];
    DWORD ret = 0;
    if (nin < 0 || nin > 8 || nout < 0 || (nin && !in) || (nout && !out)) return 0;
    memset(buf, 0, sizeof buf);
    lstrcpynA((char *)buf, fn, 32);
    if (nin) memcpy(buf + 32, in, 8 * (size_t)nin);
    if (!g_pci) g_pci = CreateMutexW(NULL, FALSE, L"Global\\Access_PCI");
    DWORD w = g_pci ? WaitForSingleObject(g_pci, 200) : WAIT_OBJECT_0;
    if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) return 0;
    BOOL ok = DeviceIoControl(g_pio, PIO_EXECUTE, buf, 32 + 8 * nin, out, 8 * nout, &ret, NULL);
    if (g_pci) ReleaseMutex(g_pci);
    return ok && (int)ret >= 8 * nout;
}

static int pioOpen(int *state)
{
    if (g_pio != INVALID_HANDLE_VALUE) return 1;
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(3), (LPCWSTR)RT_RCDATA);
    HGLOBAL g = r ? LoadResource(NULL, r) : NULL;
    const void *bin = g ? LockResource(g) : NULL;
    DWORD sz = r ? SizeofResource(NULL, r) : 0, ret = 0;
    if (!bin) { *state = CPU_NO_PAWNIO; return 0; }
    HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        *state = GetLastError() == ERROR_ACCESS_DENIED ? CPU_NO_ACCESS : CPU_NO_PAWNIO;
        return 0;
    }
    if (!DeviceIoControl(h, PIO_LOAD, (void *)bin, sz, NULL, 0, &ret, NULL)) {
        CloseHandle(h);
        *state = CPU_UNSUPPORTED;
        return 0;
    }
    g_pio = h;
    return 1;
}

static int physicalCores(void)
{
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    BYTE *buf = len ? HeapAlloc(GetProcessHeap(), 0, len) : NULL;
    int n = 0;
    if (buf && GetLogicalProcessorInformationEx(RelationProcessorCore, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len))
        for (DWORD off = 0; off < len;) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
            if (e->Relationship == RelationProcessorCore) n++;
            off += e->Size;
        }
    if (buf) HeapFree(GetProcessHeap(), 0, buf);
    return n;
}

int cpuRead(CpuState *c)
{
    memset(c, 0, sizeof *c);
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD sz = sizeof c->name, type;
        RegQueryValueExW(k, L"ProcessorNameString", NULL, &type, (BYTE *)c->name, &sz);
        c->name[63] = 0;
        RegCloseKey(k);
    }
    if (!wcsstr(c->name, L"Ryzen")) { c->state = CPU_UNSUPPORTED; return 0; }   /* 2.9.140: Intel or an older AMD: no Volts tab */
    if (!pioOpen(&c->state)) return 0;

    unsigned long long cn = (unsigned long long)-1;
    if (!pioExec("ioctl_get_code_name", NULL, 0, &cn, 1) ||
        (cn != CN_RAPHAEL && cn != CN_GRANITERIDGE && cn != CN_DRAGONRANGE)) {
        c->state = CPU_UNSUPPORTED;
        return 0;
    }
    int cores = physicalCores();
    if (cores < 1 || cores > MAXCORES) cores = cores < 1 ? 8 : MAXCORES;
    /* core mask on Zen 4/5: CCD in bits 28+, core within the CCD in bits 20+ */
    for (int i = 0; i < cores; i++) {
        unsigned long long in[7] = { SMU_GET_DLDO_PSM_MARGIN, ((unsigned long long)(i / 8) << 28) | ((unsigned long long)(i % 8) << 20), 0, 0, 0, 0, 0 };
        unsigned long long out[6] = { 0 };
        if (!pioExec("ioctl_send_smu_command", in, 7, out, 6)) { c->state = CPU_SMU_FAIL; return 0; }
        c->co[i] = (int)(int32_t)(unsigned)out[0];
    }
    c->ncores = cores;
    c->state = CPU_OK;
    return 1;
}

/* SMBIOS type 17 (memory device): configured speed and JEDEC speed */
void memRead(MemState *m)
{
    memset(m, 0, sizeof *m);
    UINT sz = GetSystemFirmwareTable(0x52534D42u /* 'RSMB' */, 0, NULL, 0);
    if (!sz) return;
    BYTE *buf = HeapAlloc(GetProcessHeap(), 0, sz);
    if (!buf) return;
    if (GetSystemFirmwareTable(0x52534D42u /* 'RSMB' */, 0, buf, sz) == sz && sz > 8) {
        DWORD len = *(DWORD *)(buf + 4);
        BYTE *p = buf + 8, *end = buf + 8 + (len < sz - 8 ? len : sz - 8);
        while (p + 4 <= end) {
            BYTE type = p[0], hl = p[1];
            if (hl < 4 || p + hl > end) break;
            if (type == 17 && hl >= 0x22) {
                WORD size = *(WORD *)(p + 0x0C);
                if (size && size != 0xFFFF) {
                    int speed = *(WORD *)(p + 0x15), conf = *(WORD *)(p + 0x20);
                    if (speed == 0xFFFF && hl >= 0x5C) speed = (int)*(DWORD *)(p + 0x54);
                    if (conf == 0xFFFF && hl >= 0x5C) conf = (int)*(DWORD *)(p + 0x58);
                    m->dimms++;
                    if (conf > m->mts) m->mts = conf;
                    if (speed > m->rated) m->rated = speed;
                }
            }
            if (type == 127) break;
            BYTE *q = p + hl;                          /* skip the string set (ends with 00 00) */
            while (q + 1 < end && (q[0] || q[1])) q++;
            p = q + 2;
        }
        m->ok = m->dimms > 0 && m->mts > 0;
    }
    HeapFree(GetProcessHeap(), 0, buf);
}
