/* Flux - updates from github.com/tzortzistzo/flux-updates (only the releases), or, while that one doesn't exist, /panel.
 *
 * version.txt has four lines: the version (2.9.7), the SHA-256 of the exe (64 hex digits), its size in bytes, and since
 * 2.9.156 the signature (128 hex digits). The signature is ECDSA P-256 over "Flux <version> <sha256> <size>", made with a
 * key that is not on GitHub; Flux holds the public half. So whoever gets into the GitHub account can put any file there,
 * and Flux still refuses it.
 * Both come from api.github.com over HTTPS (WinHTTP checks the certificate).
 *
 * Nothing is installed without a click. The check runs one minute after start and then every 6 hours, on its own
 * thread, and only reads version.txt (a few bytes). After a click: the exe is downloaded to memory, its size, "MZ"
 * header, SHA-256 and the signature must be right, then it is written next to the installed copy and swapped in:
 *   Panel.exe -> Panel.old (a running exe can be renamed, not overwritten), Panel.new -> Panel.exe.
 * If the second step fails the old one is put back. Panel.old is deleted at the next start. */
#include "update.h"
#include <shlobj.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <strsafe.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

/* GitHub's API (not raw.githubusercontent.com: that one serves a new file only minutes after a push, so a check right
 * after a release still saw the old version). "Accept: application/vnd.github.raw" returns the file itself. */
#define UPD_VER   L"version.txt"
#define UPD_LIST  L"versions.txt"
static const wchar_t *const UPD_REPO[] = { L"flux-updates", L"panel" };      /* tried in this order */

/* the public half of the signing key (x, y) */
static const BYTE UPD_KEY[64] = {
    0x49, 0x6d, 0x38, 0x1c, 0x7f, 0xf8, 0x72, 0x15, 0x86, 0xe3, 0xdb, 0x52, 0xe8, 0x99, 0xb5, 0x86,
    0xea, 0x04, 0x29, 0xd1, 0xb5, 0x97, 0x08, 0x00, 0x99, 0xfa, 0x5b, 0x5b, 0x98, 0xcc, 0xad, 0x7d,
    0xe2, 0x23, 0x35, 0x96, 0x20, 0xc3, 0xd1, 0x33, 0x28, 0x9a, 0x5c, 0x58, 0xa5, 0x90, 0xab, 0x29,
    0x26, 0xbf, 0x71, 0xa1, 0xea, 0x7c, 0x55, 0x8d, 0x6e, 0xa3, 0x00, 0xac, 0xe3, 0x9d, 0x3b, 0xce
};
#define UPD_MAX   (16u << 20)                     /* the exe is about 0.5 MB; anything over 16 MB is refused */

static CRITICAL_SECTION g_cs;
static HWND g_hwnd;
static UINT g_msg;
static int g_state = UPD_NONE;
static wchar_t g_ver[24], g_why[96];
static char g_sha[65], g_sig[129];
static DWORD g_size;
static HANDLE g_wake;                             /* set: check now */
static wchar_t g_exePath[160];                    /* what the installer downloads: releases/Panel-x.exe */
static UpdItem g_list[UPD_LISTMAX];               /* versions.txt: the last releases, newest first */
static volatile LONG g_listN = -1, g_listBusy;    /* -1: not loaded / failed */
static ULONGLONG g_noteAt;                        /* when "Up to date" / "Couldn't check" was set: shown for 2 s */

static void setState(int st, const wchar_t *why)
{
    EnterCriticalSection(&g_cs);
    g_state = st;
    g_noteAt = GetTickCount64();
    lstrcpynW(g_why, why ? why : L"", 96);
    LeaveCriticalSection(&g_cs);
    if (g_hwnd) PostMessageW(g_hwnd, g_msg, 0, 0);
}

int updState(wchar_t *ver, int nver, wchar_t *why, int nwhy)
{
    if (!g_hwnd) return UPD_NONE;
    EnterCriticalSection(&g_cs);
    if ((g_state == UPD_LATEST || g_state == UPD_CHECKFAIL) && GetTickCount64() - g_noteAt > 2000) g_state = UPD_NONE;
    int st = g_state;
    if (ver) lstrcpynW(ver, g_ver, nver);
    if (why) lstrcpynW(why, g_why, nwhy);
    LeaveCriticalSection(&g_cs);
    return st;
}

/* 1.1.23: Program Files from Windows' known folder, not from environment variables (a user can set those for their own
 * session, and the elevated Flux would then install to / start from a folder they can write) */
void updProgramFiles(wchar_t *pf)                /* MAX_PATH */
{
    PWSTR k = NULL;
    lstrcpyW(pf, L"C:\\Program Files");
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_ProgramFiles, 0, NULL, &k)) && k && k[0]) lstrcpynW(pf, k, MAX_PATH);
    if (k) CoTaskMemFree(k);
}
void updTarget(wchar_t *path)
{
    wchar_t pf[MAX_PATH];
    updProgramFiles(pf);
    StringCchPrintfW(path, MAX_PATH, L"%ls\\Panel\\Panel.exe", pf);
}

/* GET https://raw.githubusercontent.com<path> into a malloc'd buffer (NUL added); returns the byte count or -1 */
static int httpGetHost(const wchar_t *host, const wchar_t *path0, int api, char **out, DWORD max)
{
    *out = NULL;
    /* a unique query string as well, so no cache on the way can answer with an older copy */
    wchar_t path[200];
    StringCchPrintfW(path, ARRAYSIZE(path), wcschr(path0, L'?') ? L"%ls&t=%llu" : L"%ls?t=%llu", path0, (unsigned long long)GetTickCount64() ^ ((unsigned long long)GetCurrentProcessId() << 40));
    HINTERNET ses = WinHttpOpen(L"Panel/" PANEL_VERSION, 4 /* WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, 8.1+ */,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) ses = WinHttpOpen(L"Panel/" PANEL_VERSION, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return -1;
    WinHttpSetTimeouts(ses, 10000, 10000, 30000, 60000);
    int n = -1;
    char *buf = NULL;
    HINTERNET con = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH) : NULL;
    if (req && WinHttpSendRequest(req, api ? L"Accept: application/vnd.github.raw\r\nCache-Control: no-cache\r\nX-GitHub-Api-Version: 2022-11-28\r\n" : L"Cache-Control: no-cache\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, NULL)) {
        DWORD code = 0, cl = sizeof code;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &code, &cl, WINHTTP_NO_HEADER_INDEX);
        if (code == 200) {
            DWORD cap = 64 * 1024, len = 0;
            buf = malloc(cap + 1);
            for (int ok = buf != NULL; ok;) {
                DWORD avail = 0, got = 0;
                if (!WinHttpQueryDataAvailable(req, &avail)) { len = (DWORD)-1; break; }
                if (!avail) break;
                if (len + avail > max) { len = (DWORD)-1; break; }
                if (len + avail > cap) {
                    DWORD nc = cap * 2;
                    while (nc < len + avail) nc *= 2;
                    char *nb = realloc(buf, nc + 1);
                    if (!nb) { len = (DWORD)-1; break; }
                    buf = nb; cap = nc;
                }
                if (!WinHttpReadData(req, buf + len, avail, &got)) { len = (DWORD)-1; break; }
                if (!got) break;
                len += got;
            }
            if (buf && len != (DWORD)-1) { buf[len] = 0; n = (int)len; }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    if (n < 0) { free(buf); return -1; }
    *out = buf;
    return n;
}

/* the API first; it allows 60 unauthenticated requests an hour per address, so a busy hour of updates runs out
 * (it then answers 403, which looked like "no connection"). raw.githubusercontent.com is the fallback: it can lag a
 * few minutes after a release, which the size / SHA-256 check covers. */
static int httpGet(const wchar_t *file, char **out, DWORD max)
{
    for (int r = 0; r < (int)ARRAYSIZE(UPD_REPO); r++) {
        wchar_t p[200];
        StringCchPrintfW(p, ARRAYSIZE(p), L"/repos/tzortzistzo/%ls/contents/%ls?ref=main", UPD_REPO[r], file);
        int n = httpGetHost(L"api.github.com", p, 1, out, max);
        if (n < 0) {
            StringCchPrintfW(p, ARRAYSIZE(p), L"/tzortzistzo/%ls/main/%ls", UPD_REPO[r], file);
            n = httpGetHost(L"raw.githubusercontent.com", p, 0, out, max);
        }
        if (n > 0) return n;
        if (!n) { free(*out); *out = NULL; }     /* an empty file: as if it weren't there */
    }
    return -1;
}

/* "2.9.7" -> 2009007; 0 if malformed (digits and dots only: it becomes part of a download path) */
static long verNum(const wchar_t *v)
{
    int a = 0, b = 0, c = 0;
    for (const wchar_t *p = v; *p; p++) if (!((*p >= L'0' && *p <= L'9') || *p == L'.')) return 0;
    if (swscanf(v, L"%d.%d.%d", &a, &b, &c) < 2 || a < 0 || b < 0 || c < 0 || b > 999 || c > 999) return 0;
    return a * 1000000L + b * 1000L + c;
}

/* is this version, hash and size signed with the key? */
static int sha256Raw(const BYTE *p, DWORD n, BYTE d[32]);
static int sigOk(const wchar_t *ver, const char *sha, DWORD size, const char *sig)
{
    char m[160];
    BYTE d[32], s[64], kb[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    if (lstrlenA(sig) != 128) return 0;
    for (int i = 0; i < 64; i++) {
        unsigned b;
        char t[3] = { sig[i * 2], sig[i * 2 + 1], 0 };
        if (!strchr("0123456789abcdef", t[0]) || !strchr("0123456789abcdef", t[1]) || sscanf(t, "%x", &b) != 1) return 0;
        s[i] = (BYTE)b;
    }
    int n = snprintf(m, sizeof m, "Flux %ls %s %lu", ver, sha, (unsigned long)size);
    if (n <= 0 || n >= (int)sizeof m || !sha256Raw((const BYTE *)m, (DWORD)n, d)) return 0;
    BCRYPT_ECCKEY_BLOB hd = { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 };
    memcpy(kb, &hd, sizeof hd);
    memcpy(kb + sizeof hd, UPD_KEY, 64);
    BCRYPT_ALG_HANDLE a = NULL;
    BCRYPT_KEY_HANDLE k = NULL;
    int ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0) == 0 &&
             BCryptImportKeyPair(a, NULL, BCRYPT_ECCPUBLIC_BLOB, &k, kb, sizeof kb, 0) == 0 &&
             BCryptVerifySignature(k, NULL, d, 32, s, 64, 0) == 0;
    if (k) BCryptDestroyKey(k);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    return ok;
}

/* version.txt (over lines) and a line of versions.txt (over spaces) hold the same four fields; sig "" when it isn't there */
static int parseVersion(const char *txt, wchar_t *ver, char *sha, DWORD *size, char *sig)
{
    char v[24] = "", h[80] = "", g[140] = "";
    unsigned long sz = 0;
    if (sscanf(txt, "%23s %79s %lu %139s", v, h, &sz, g) < 3 || lstrlenA(h) != 64 || !sz || sz > UPD_MAX) return 0;
    for (int i = 0; i < 64; i++) {
        char ch = h[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return 0;
        sha[i] = (char)(ch >= 'A' && ch <= 'F' ? ch + 32 : ch);
    }
    sha[64] = 0;
    MultiByteToWideChar(CP_ACP, 0, v, -1, ver, 24);
    *size = sz;
    lstrcpynA(sig, lstrlenA(g) == 128 ? g : "", 129);
    return verNum(ver) != 0;
}

static int sha256Raw(const BYTE *p, DWORD n, BYTE d[32])
{
    HCRYPTPROV prov = 0;
    HCRYPTHASH h = 0;
    DWORD dl = 32;
    int ok = CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
             CryptCreateHash(prov, CALG_SHA_256, 0, 0, &h) && CryptHashData(h, p, n, 0) &&
             CryptGetHashParam(h, HP_HASHVAL, d, &dl, 0) && dl == 32;
    if (h) CryptDestroyHash(h);
    if (prov) CryptReleaseContext(prov, 0);
    return ok;
}
static int sha256Hex(const BYTE *p, DWORD n, char *hex)
{
    BYTE d[32];
    if (!sha256Raw(p, n, d)) return 0;
    for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", d[i]);
    hex[64] = 0;
    return 1;
}

static volatile LONG g_locked;                   /* "Lock this version": no checks, nothing offered */
static volatile LONG g_installing;               /* 1.1.23: an install is moving files (the checker leaves Panel.old alone) */
static volatile LONG g_manual;                   /* the running check was asked for: report "up to date" / failure */

static void check(void)
{
    int manual = InterlockedExchange(&g_manual, 0);
    ULONGLONG t0 = GetTickCount64();
    char *txt = NULL;
    int n = httpGet(UPD_VER, &txt, 4096);
    if (manual && GetTickCount64() - t0 < 800) Sleep((DWORD)(800 - (GetTickCount64() - t0)));   /* "Checking..." is seen */
    wchar_t ver[24];
    char sha[65], sig[129];
    DWORD size = 0;
    int good = n > 0 && parseVersion(txt, ver, sha, &size, sig), fake = good && !sigOk(ver, sha, size, sig);
    if (good && !fake) {
        EnterCriticalSection(&g_cs);
        int st = g_state, busy = st == UPD_BUSY || st == UPD_READY;
        int newer = verNum(ver) > verNum(PANEL_VERSION);
        if (!busy) {
            /* 2.9.125: the copy kept for this version (releases/Panel-x.exe), not Panel.exe: that one changes with every
             * release, and when the API is out of requests the fallback server can still hand out the previous one for
             * a few minutes (the SHA-256 check then failed: "Update failed"). A versioned file never changes. */
            StringCchPrintfW(g_exePath, ARRAYSIZE(g_exePath), L"releases/Panel-%ls.exe", ver);
            lstrcpyW(g_ver, ver);
            lstrcpyA(g_sha, sha);
            lstrcpyA(g_sig, sig);
            g_size = size;
        }
        LeaveCriticalSection(&g_cs);
        if (busy) ;
        else if (newer) { if (st != UPD_AVAILABLE) setState(UPD_AVAILABLE, NULL); }
        else if (manual || st == UPD_CHECKING) setState(UPD_LATEST, NULL);
    } else if (manual || g_state == UPD_CHECKING) setState(UPD_CHECKFAIL, n < 0 ? L"no connection" : fake ? L"not signed by Flux's key" : L"bad version file");
    free(txt);                                   /* an automatic check that fails says nothing: the next one tries again */
}

void updCheckNow(void)
{
    if (!g_hwnd) return;
    EnterCriticalSection(&g_cs);
    int st = g_state, can = st != UPD_BUSY && st != UPD_READY && st != UPD_CHECKING;
    LeaveCriticalSection(&g_cs);
    if (!can || g_locked) return;
    InterlockedExchange(&g_manual, 1);
    setState(UPD_CHECKING, NULL);
    SetEvent(g_wake);
}

static DWORD WINAPI checker(LPVOID unused)
{
    (void)unused;
    wchar_t old[MAX_PATH];
    updTarget(old);
    lstrcpyW(old + lstrlenW(old) - 4, L".old");
    DWORD wait = 60000;
    for (;;) {
        WaitForSingleObject(g_wake, wait);
        if (!g_installing) DeleteFileW(old);     /* left over from the last update (it was still running then); 1.1.23: never during an install */
        if (!g_locked) check();
        wait = 6 * 3600 * 1000;
    }
}

void updSetLocked(int on)
{
    InterlockedExchange(&g_locked, on ? 1 : 0);
    if (!g_hwnd) return;
    EnterCriticalSection(&g_cs);
    int st = g_state;
    LeaveCriticalSection(&g_cs);
    if (on && st != UPD_BUSY && st != UPD_READY && st != UPD_NONE) setState(UPD_NONE, NULL);   /* hide an offer / result */
}

int updLocked(void) { return g_locked != 0; }

void updStart(HWND hwnd, UINT msg)
{
    InitializeCriticalSection(&g_cs);
    g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_hwnd = hwnd;
    g_msg = msg;
    HANDLE t = CreateThread(NULL, 0, checker, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
}

static int writeAll(const wchar_t *path, const char *p, DWORD n)
{
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD w = 0;
    BOOL ok = WriteFile(f, p, n, &w, NULL) && w == n && FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    return ok;
}

static DWORD WINAPI installerBody(LPVOID unused)
{
    (void)unused;
    char sha[65], got[65], sig[129];
    wchar_t ver[24];
    DWORD size;
    EnterCriticalSection(&g_cs);
    lstrcpyA(sha, g_sha);
    lstrcpyA(sig, g_sig);
    lstrcpyW(ver, g_ver);
    size = g_size;
    wchar_t src[160];
    lstrcpyW(src, g_exePath);
    LeaveCriticalSection(&g_cs);

    if (!sigOk(ver, sha, size, sig)) { setState(UPD_FAILED, L"not signed by Flux's key: not installed"); return 0; }
    char *exe = NULL;
    int n = httpGet(src, &exe, UPD_MAX);
    if (n < 0) { setState(UPD_FAILED, L"download failed"); return 0; }
    if ((DWORD)n != size || n < 2 || exe[0] != 'M' || exe[1] != 'Z') {
        free(exe);
        setState(UPD_FAILED, L"the file isn't the one listed (size)");
        return 0;
    }
    if (!sha256Hex((const BYTE *)exe, (DWORD)n, got) || lstrcmpA(got, sha)) {
        free(exe);
        setState(UPD_FAILED, L"the file isn't the one listed (SHA-256)");
        return 0;
    }

    wchar_t target[MAX_PATH], dir[MAX_PATH], tmp[MAX_PATH], old[MAX_PATH];
    updTarget(target);
    lstrcpyW(dir, target);
    *wcsrchr(dir, L'\\') = 0;
    CreateDirectoryW(dir, NULL);
    StringCchPrintfW(tmp, MAX_PATH, L"%ls\\Panel.new", dir);
    StringCchPrintfW(old, MAX_PATH, L"%ls\\Panel.old", dir);
    int ok = writeAll(tmp, exe, (DWORD)n);
    free(exe);
    if (!ok) { setState(UPD_FAILED, L"couldn't write to Program Files"); return 0; }

    DeleteFileW(old);
    int had = GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES;
    if (had && !MoveFileExW(target, old, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp);
        setState(UPD_FAILED, L"couldn't move the old version aside");
        return 0;
    }
    if (!MoveFileExW(tmp, target, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (had) MoveFileExW(old, target, MOVEFILE_REPLACE_EXISTING);   /* put the old one back */
        DeleteFileW(tmp);
        setState(UPD_FAILED, L"couldn't put the new version in place");
        return 0;
    }
    setState(UPD_READY, NULL);
    return 0;
}

static DWORD WINAPI installer(LPVOID unused)   /* 1.1.23: marks the install, so the checker can't delete Panel.old in the middle of it */
{
    InterlockedExchange(&g_installing, 1);
    DWORD r = installerBody(unused);
    InterlockedExchange(&g_installing, 0);
    return r;
}

void updInstall(void)
{
    if (!g_hwnd) return;
    EnterCriticalSection(&g_cs);
    int can = (g_state == UPD_AVAILABLE || g_state == UPD_FAILED) && g_size;
    if (can) g_state = UPD_BUSY;
    LeaveCriticalSection(&g_cs);
    if (!can) return;
    PostMessageW(g_hwnd, g_msg, 0, 0);
    HANDLE t = CreateThread(NULL, 0, installer, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else setState(UPD_FAILED, L"couldn't start");
}

/* ---- the version list: versions.txt holds "2.9.42 <sha256> <size>" per line, newest first; the exes are in
 * releases/Panel-<version>.exe. Loaded on its own thread when the list is opened; posts msg with wParam 1. */
static DWORD WINAPI lister(LPVOID unused)
{
    (void)unused;
    char *txt = NULL;
    int n = httpGet(UPD_LIST, &txt, 1024 * 1024), cnt = 0;
    static UpdItem list[UPD_LISTMAX];            /* 1.1.23: built here, then copied under the lock (the UI reads g_list) */
    if (n > 0) {
        char *p = txt;
        while (*p && cnt < UPD_LISTMAX) {
            char *eol = strchr(p, '\n');
            if (eol) *eol = 0;
            UpdItem *it = &list[cnt];
            if (parseVersion(p, it->ver, it->sha, &it->size, it->sig) && sigOk(it->ver, it->sha, it->size, it->sig)) cnt++;
            if (!eol) break;
            p = eol + 1;
        }
    }
    free(txt);
    EnterCriticalSection(&g_cs);
    if (n > 0) memcpy(g_list, list, (size_t)cnt * sizeof *list);
    InterlockedExchange(&g_listN, n > 0 ? cnt : -1);
    LeaveCriticalSection(&g_cs);
    InterlockedExchange(&g_listBusy, 0);
    if (g_hwnd) PostMessageW(g_hwnd, g_msg, 1, 0);
    return 0;
}

void updLoadList(void)
{
    if (!g_hwnd || InterlockedExchange(&g_listBusy, 1)) return;
    HANDLE t = CreateThread(NULL, 0, lister, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&g_listBusy, 0); InterlockedExchange(&g_listN, -1); PostMessageW(g_hwnd, g_msg, 1, 0); }
}

int updList(UpdItem *out, int max)
{
    EnterCriticalSection(&g_cs);
    int n = (int)g_listN;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = g_list[i];
    LeaveCriticalSection(&g_cs);
    return n < 0 ? -1 : n;
}

void updInstallItem(const UpdItem *it)
{
    if (!g_hwnd) return;
    EnterCriticalSection(&g_cs);
    int can = g_state != UPD_BUSY && g_state != UPD_READY;
    if (can) {
        g_state = UPD_BUSY;
        lstrcpyW(g_ver, it->ver);
        lstrcpyA(g_sha, it->sha);
        lstrcpyA(g_sig, it->sig);
        g_size = it->size;
        StringCchPrintfW(g_exePath, ARRAYSIZE(g_exePath), L"releases/Panel-%ls.exe", it->ver);
    }
    LeaveCriticalSection(&g_cs);
    if (!can) return;
    PostMessageW(g_hwnd, g_msg, 0, 0);
    HANDLE t = CreateThread(NULL, 0, installer, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else setState(UPD_FAILED, L"couldn't start");
}

int updRelaunch(const wchar_t *args)
{
    wchar_t target[MAX_PATH], cmd[MAX_PATH + 64];
    updTarget(target);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"\"%ls\" %ls", target, args);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(target, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}
