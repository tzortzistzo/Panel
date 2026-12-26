/* report.h (2.9.156): the warranty report. Every fault, and every change of a drive's or the graphics card's PCIe link, goes
 * to history.txt with its time; the report is one web page (print it to PDF) with the PC's parts and serial numbers, the links
 * now and over time, the drives' health, the faults, and the last full check. Greek when Windows is in Greek, else English. */
#pragma once
#include <windows.h>
#include "pciwatch.h"
#include "faults.h"

typedef struct {
    int nlink; PciLink link[8];
    FaultFeed feed;                                /* the drives' health */
    long whea, tdr, storage, boots;                /* Windows' log, the last 30 days (-1 not read) */
    const wchar_t *check;                          /* the last full check */
    const wchar_t *version;
} RepData;

void repEvent(int sev, const wchar_t *title, const wchar_t *text);     /* 0 note, 1 warning, 2 fault */
void repLink(const PciLink *l);                    /* once per start, and when it changes */
int  repWrite(const wchar_t *path, const RepData *d);
