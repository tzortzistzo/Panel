/* pciwatch.c (2.9.153): the PCIe link of every NVMe drive, read from Windows' device properties.
 * For each NVMe controller (PCI class 01h/08h): its current and maximum link width and speed, the maximum width of
 * the port it sits on (a drive that can do x4 in a slot wired for x2 is not a fault), and the drive's name.
 * Read-only, SetupAPI only, no driver. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <devpropdef.h>
#include <setupapi.h>
#include <string.h>
#include "pciwatch.h"

DEFINE_DEVPROPKEY(PK_BaseClass,  0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 3);
DEFINE_DEVPROPKEY(PK_SubClass,   0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 4);
DEFINE_DEVPROPKEY(PK_CurSpeed,   0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 9);
DEFINE_DEVPROPKEY(PK_CurWidth,   0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 10);
DEFINE_DEVPROPKEY(PK_MaxSpeed,   0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 11);
DEFINE_DEVPROPKEY(PK_MaxWidth,   0x3ab22e31, 0x8264, 0x4b4e, 0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62, 12);
DEFINE_DEVPROPKEY(PK_Parent,     0x4340a6c5, 0x93fa, 0x4706, 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7, 8);
DEFINE_DEVPROPKEY(PK_Children,   0x4340a6c5, 0x93fa, 0x4706, 0x97, 0x2c, 0x7b, 0x64, 0x80, 0x08, 0xa5, 0xa7, 9);
DEFINE_DEVPROPKEY(PK_Friendly,   0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 14);
DEFINE_DEVPROPKEY(PK_DevDesc,    0xa45c254e, 0xdf1c, 0x4efd, 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0, 2);

static int propU(HDEVINFO s, SP_DEVINFO_DATA *d, const DEVPROPKEY *k)
{
    BYTE b[8] = { 0 };
    DEVPROPTYPE t = 0;
    DWORD n = 0;
    if (!SetupDiGetDevicePropertyW(s, d, k, &t, b, sizeof b, &n, 0) || n == 0) return -1;
    if (n == 1) return b[0];
    if (n == 2) return *(USHORT *)b;
    return (int)*(UINT32 *)b;
}

static int propStr(HDEVINFO s, SP_DEVINFO_DATA *d, const DEVPROPKEY *k, wchar_t *out, DWORD cch)
{
    DEVPROPTYPE t = 0;
    out[0] = 0;
    if (!SetupDiGetDevicePropertyW(s, d, k, &t, (BYTE *)out, (cch - 1) * sizeof(wchar_t), NULL, 0)) { out[0] = 0; return 0; }
    out[cch - 1] = 0;
    return out[0] != 0;
}

/* a device by its instance id, in its own small set */
static int openInst(const wchar_t *id, HDEVINFO *set, SP_DEVINFO_DATA *d)
{
    *set = SetupDiCreateDeviceInfoList(NULL, NULL);
    if (*set == INVALID_HANDLE_VALUE) return 0;
    d->cbSize = sizeof *d;
    if (!SetupDiOpenDeviceInfoW(*set, id, NULL, 0, d)) { SetupDiDestroyDeviceInfoList(*set); *set = INVALID_HANDLE_VALUE; return 0; }
    return 1;
}

int pciNvmeLinks(PciLink *out, int max)
{
    int n = 0;
    HDEVINFO s = SetupDiGetClassDevsW(NULL, L"PCI", NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (s == INVALID_HANDLE_VALUE) return -1;
    SP_DEVINFO_DATA d;
    d.cbSize = sizeof d;
    for (DWORD i = 0; n < max && SetupDiEnumDeviceInfo(s, i, &d); i++) {
        if (propU(s, &d, &PK_BaseClass) != 0x01 || propU(s, &d, &PK_SubClass) != 0x08) continue;   /* mass storage / NVM */
        PciLink *l = &out[n];
        memset(l, 0, sizeof *l);
        l->curW = propU(s, &d, &PK_CurWidth);
        l->maxW = propU(s, &d, &PK_MaxWidth);
        l->curS = propU(s, &d, &PK_CurSpeed);
        l->maxS = propU(s, &d, &PK_MaxSpeed);
        l->portW = -1;
        SetupDiGetDeviceInstanceIdW(s, &d, l->inst, ARRAYSIZE(l->inst), NULL);
        /* the port it is on: a slot wired for fewer lanes than the drive can do is expected, not a fault */
        wchar_t pid[256];
        if (propStr(s, &d, &PK_Parent, pid, ARRAYSIZE(pid))) {
            HDEVINFO ps; SP_DEVINFO_DATA pd;
            if (openInst(pid, &ps, &pd)) {
                l->portW = propU(ps, &pd, &PK_MaxWidth);
                SetupDiDestroyDeviceInfoList(ps);
            }
        }
        /* the drive's own name, from the disk under the controller */
        wchar_t kids[1024];
        if (propStr(s, &d, &PK_Children, kids, ARRAYSIZE(kids))) {
            HDEVINFO cs; SP_DEVINFO_DATA cd;
            if (openInst(kids, &cs, &cd)) {                  /* the first child */
                if (!propStr(cs, &cd, &PK_Friendly, l->name, ARRAYSIZE(l->name))) propStr(cs, &cd, &PK_DevDesc, l->name, ARRAYSIZE(l->name));
                SetupDiDestroyDeviceInfoList(cs);
            }
        }
        if (!l->name[0] && !propStr(s, &d, &PK_Friendly, l->name, ARRAYSIZE(l->name))) propStr(s, &d, &PK_DevDesc, l->name, ARRAYSIZE(l->name));
        if (!l->name[0]) lstrcpyW(l->name, L"NVMe drive");
        int exp = l->maxW;
        if (l->portW > 0 && l->portW < exp) exp = l->portW;
        l->expectW = exp;
        l->degraded = l->curW > 0 && exp > 0 && l->curW < exp;
        n++;
    }
    SetupDiDestroyDeviceInfoList(s);
    return n;
}
