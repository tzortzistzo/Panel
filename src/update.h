#pragma once
#include <windows.h>

/* Panel's own version: the update check compares it with version.txt in github.com/tzortzistzo/panel.
 * Keep it equal to FILEVERSION in app.rc and the version in app.manifest. */
#define PANEL_VERSION L"2.9.165"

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
void updTarget(wchar_t *path);
