#pragma once
#include <windows.h>

/* Panel's own version: the update check compares it with version.txt in github.com/tzortzistzo/panel.
 * Keep it equal to FILEVERSION in app.rc and the version in app.manifest. */
#define PANEL_VERSION L"2.9.37"

enum { UPD_NONE, UPD_AVAILABLE, UPD_BUSY, UPD_FAILED, UPD_READY,
       UPD_CHECKING, UPD_LATEST, UPD_CHECKFAIL };   /* the last three only after "Check for updates" */

/* checks one minute after start, then every 6 hours, on its own thread; posts msg (wp 0) when the state changes */
void updStart(HWND hwnd, UINT msg);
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
