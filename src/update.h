#pragma once
#include <windows.h>
#include <stdio.h>

/* Panel's own version: the update check compares it with version.txt in github.com/tzortzistzo/panel.
 * Keep it equal to FILEVERSION in app.rc and the version in app.manifest. */
#define PANEL_VERSION L"2.9.183"

/* 2.9.170 on: shown as 1.1.10, 1.1.11, ... The update check, versions.txt and the signatures keep the 2.9.N numbers, so
 * a Flux from before the change still sees each release as newer. Only what people read uses the new numbers. */
static inline void verShow(const wchar_t *v, wchar_t *out, int n)
{
    int a = 0, b = 0, c = 0;
    if (v && swscanf(v, L"%d.%d.%d", &a, &b, &c) == 3 && a == 2 && b == 9 && c >= 166) swprintf(out, n, L"1.1.%d", c - 156);
    else lstrcpynW(out, v ? v : L"", n);
}
/* a shown version in one of four rotating buffers: a function call, so two in one argument list get two buffers */
static inline const wchar_t *vshowFn(const wchar_t *v) { static wchar_t b[4][24]; static int i; i = (i + 1) & 3; verShow(v, b[i], 24); return b[i]; }
#define VSHOW(v) vshowFn(v)

enum { UPD_NONE, UPD_AVAILABLE, UPD_BUSY, UPD_FAILED, UPD_READY,
       UPD_CHECKING, UPD_LATEST, UPD_CHECKFAIL };   /* the last three only after "Check for updates" */

/* checks one minute after start, then every 6 hours, on its own thread; posts msg (wp 0) when the state changes */
void updStart(HWND hwnd, UINT msg);
/* the last releases (versions.txt), to install one by hand, older ones too */
#define UPD_LISTMAX 8
typedef struct { wchar_t ver[24]; char sha[65]; DWORD size; char sig[129]; } UpdItem;
void updLoadList(void);                    /* loads on its own thread; posts msg with wParam 1 when done */
int updList(UpdItem *out, int max);        /* the count, -1 if it couldn't be loaded */
void updInstallItem(const UpdItem *it);    /* as updInstall, for that version */
/* "Lock this version": no automatic or manual checks while on (kept in the registry by main.c) */
void updSetLocked(int on);
int updLocked(void);
/* "Check for updates": checks now, on the checker thread */
void updCheckNow(void);
/* the state, the version on offer and (UPD_FAILED) why */
int updState(wchar_t *ver, int nver, wchar_t *why, int nwhy);
/* only after the user clicks: downloads, checks size + SHA-256, swaps it into Program Files; posts msg when done */
void updInstall(void);
/* UPD_READY: starts the installed exe with the given arguments; returns 1 if it started (then Panel must exit) */
int updRelaunch(const wchar_t *args);
/* the installed exe's path (%ProgramFiles%\Panel\Panel.exe) */
void updProgramFiles(wchar_t *pf);              /* 1.1.23: Program Files from the known folder (MAX_PATH) */
void updTarget(wchar_t *path);
