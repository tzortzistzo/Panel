#pragma once
#include <windows.h>

typedef struct {
    wchar_t name[96];      /* the drive's name (e.g. "Corsair MP600 PRO LPX") */
    wchar_t inst[200];     /* the controller's device instance id: the same drive across scans */
    int curW, maxW;        /* link width now / the most the drive can do (lanes) */
    int curS, maxS;        /* link speed now / most: 1 = Gen1 ... 4 = Gen4, 5 = Gen5 */
    int portW;             /* the most the slot it is in can do (-1 unknown) */
    int expectW;           /* the width it should run at: min(drive, slot) */
    int degraded;          /* running below that */
} PciLink;

/* every NVMe drive's PCIe link; returns how many (-1 if Windows wouldn't list devices) */
int pciNvmeLinks(PciLink *out, int max);
