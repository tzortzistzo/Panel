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
    int portS;             /* the most the slot's speed can be (-1 unknown) */
    int slow;              /* a slower generation than drive and slot can both do */
} PciLink;

/* every NVMe drive's PCIe link; returns how many (-1 if Windows wouldn't list devices) */
int pciNvmeLinks(PciLink *out, int max);

/* the graphics card's link to its slot (an AMD card has a small PCIe switch of its own: the link that counts is that switch's,
 * not the chip's). 1 found, 0 none, -1 Windows wouldn't list devices. Cards idle on a slower link: judge it under load. */
int pciGpuLink(PciLink *out);
/* what sits at (or behind) a PCIe address from a Windows hardware error: "Radeon RX 9070 XT"; 0 if it can't tell */
int pciBehind(int bus, int dev, int fn, wchar_t *out, int cch);
