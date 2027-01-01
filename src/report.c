/* report.c (2.9.156): see report.h */
#include <windows.h>
#include <strsafe.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>
#include "report.h"

/* ---------------------------------------------------------------- the history file: time, kind, title, text (tabs between) */
static int histPath(wchar_t *p)
{
    wchar_t dir[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 30) return 0;
    StringCchCatW(dir, MAX_PATH, L"\\Panel");
    CreateDirectoryW(dir, NULL);
    return SUCCEEDED(StringCchPrintfW(p, MAX_PATH, L"%ls\\history.txt", dir));
}
static char *readAll(const wchar_t *path, DWORD *len)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    *len = 0;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD sz = GetFileSize(h, NULL), rd = 0;
    char *b = sz < (8u << 20) ? malloc(sz + 1) : NULL;
    if (b && !ReadFile(h, b, sz, &rd, NULL)) rd = 0;
    CloseHandle(h);
    if (b) { b[rd] = 0; *len = rd; }
    return b;
}
static void histAdd(wchar_t kind, const wchar_t *title, const wchar_t *text)
{
    wchar_t path[MAX_PATH], line[700];
    char u[2200];
    SYSTEMTIME t;
    if (!histPath(path)) return;
    GetLocalTime(&t);
    StringCchPrintfW(line, ARRAYSIZE(line), L"%04d-%02d-%02d %02d:%02d:%02d\t%lc\t%ls\t%ls", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, (wint_t)kind, title, text);
    int k = WideCharToMultiByte(CP_UTF8, 0, line, -1, u, sizeof u - 2, NULL, NULL);
    if (k <= 1) return;
    u[k - 1] = '\r'; u[k] = '\n';
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w, sz = GetFileSize(h, NULL);
    WriteFile(h, u, (DWORD)k + 1, &w, NULL);
    CloseHandle(h);
    if (sz != INVALID_FILE_SIZE && sz > (2u << 20)) {        /* years of it: keep the newer half */
        DWORD n; char *b = readAll(path, &n), *p = b ? strchr(b + n / 2, '\n') : NULL;
        if (p && (h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL)) != INVALID_HANDLE_VALUE) {
            WriteFile(h, p + 1, (DWORD)(b + n - p - 1), &w, NULL);
            CloseHandle(h);
        }
        free(b);
    }
}
void repEvent(int sev, const wchar_t *title, const wchar_t *text) { histAdd(sev >= 2 ? L'F' : sev == 1 ? L'W' : L'N', title, text); }
void repLink(const PciLink *l)
{
    static struct { wchar_t inst[200]; int w, s; } was[10];
    int k = 0;
    while (k < 9 && was[k].inst[0] && lstrcmpiW(was[k].inst, l->inst)) k++;
    if (!lstrcmpiW(was[k].inst, l->inst) && was[k].w == l->curW && was[k].s == l->curS) return;
    lstrcpynW(was[k].inst, l->inst, 200); was[k].w = l->curW; was[k].s = l->curS;
    wchar_t t[80];
    StringCchPrintfW(t, 80, L"%d|%d|%d|%d", l->curW, l->expectW, l->curS, l->maxS);
    histAdd(L'L', l->name, t);
}

/* ---------------------------------------------------------------- the PC's parts, from the BIOS's own table (SMBIOS) */
typedef struct {
    wchar_t biosVer[64], biosDate[32], bMaker[64], bName[64], bVer[32], bSer[64];
    int nm; struct { wchar_t slot[32], maker[48], part[48], ser[48]; int gb, mts; } m[8];
} Parts;
static void sm(const BYTE *p, const BYTE *end, int hl, int idx, wchar_t *out, int n)    /* string number idx after a structure */
{
    out[0] = 0;
    if (!idx) return;
    const char *q = (const char *)p + hl, *e = (const char *)end;
    while (--idx && q < e && *q) q += strnlen(q, (size_t)(e - q)) + 1;
    if (q >= e || !*q) return;
    char b[128];
    size_t l = strnlen(q, (size_t)(e - q));
    if (l > 127) l = 127;
    memcpy(b, q, l); b[l] = 0;
    while (l && b[l - 1] == ' ') b[--l] = 0;
    MultiByteToWideChar(CP_ACP, 0, b, -1, out, n);
    out[n - 1] = 0;
}
static void partsRead(Parts *o)
{
    memset(o, 0, sizeof *o);
    UINT sz = GetSystemFirmwareTable(0x52534D42u, 0, NULL, 0);
    BYTE *buf = sz > 8 ? malloc(sz) : NULL;
    if (!buf) return;
    if (GetSystemFirmwareTable(0x52534D42u, 0, buf, sz) == sz) {
        DWORD len = *(DWORD *)(buf + 4);
        BYTE *p = buf + 8, *end = buf + 8 + (len < sz - 8 ? len : sz - 8);
        while (p + 4 <= end) {
            int type = p[0], hl = p[1];
            if (hl < 4 || p + hl > end || type == 127) break;
            if (type == 0 && hl >= 9) { sm(p, end, hl, p[5], o->biosVer, 64); sm(p, end, hl, p[8], o->biosDate, 32); }
            if (type == 2 && hl >= 8 && !o->bName[0]) { sm(p, end, hl, p[4], o->bMaker, 64); sm(p, end, hl, p[5], o->bName, 64); sm(p, end, hl, p[6], o->bVer, 32); sm(p, end, hl, p[7], o->bSer, 64); }
            if (type == 17 && hl >= 0x22 && o->nm < 8) {
                WORD s = *(WORD *)(p + 0x0C);
                if (s && s != 0xFFFF) {
                    int k = o->nm++;
                    o->m[k].gb = s == 0x7FFF && hl >= 0x20 ? (int)(*(DWORD *)(p + 0x1C) >> 10) : (s & 0x7FFF) >> (s & 0x8000 ? 20 : 10);
                    o->m[k].mts = *(WORD *)(p + 0x20);
                    sm(p, end, hl, p[0x10], o->m[k].slot, 32); sm(p, end, hl, p[0x17], o->m[k].maker, 48);
                    sm(p, end, hl, p[0x18], o->m[k].ser, 48); sm(p, end, hl, p[0x1A], o->m[k].part, 48);
                }
            }
            BYTE *q = p + hl;
            while (q + 1 < end && (q[0] || q[1])) q++;
            p = q + 2;
        }
    }
    free(buf);
}
static void regText(HKEY root, const wchar_t *key, const wchar_t *val, wchar_t *out, DWORD n)
{
    HKEY k;
    DWORD sz = (n - 1) * 2, t = 0;
    out[0] = 0;
    if (RegOpenKeyExW(root, key, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(k, val, NULL, &t, (BYTE *)out, &sz) != ERROR_SUCCESS || t != REG_SZ) out[0] = 0; else out[sz / 2 < n ? sz / 2 : n - 1] = 0;
    RegCloseKey(k);
}
/* a drive's serial number and firmware, by its model */
#include <winioctl.h>
static void driveIds(const wchar_t *model, wchar_t *ser, wchar_t *fw, int skip)
{
    ser[0] = fw[0] = 0;
    for (int d = 0; d < 16; d++) {
        wchar_t p[40];
        StringCchPrintfW(p, 40, L"\\\\.\\PhysicalDrive%d", d);
        HANDLE h = CreateFileW(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        STORAGE_PROPERTY_QUERY q;
        BYTE b[1025];
        DWORD r = 0;
        memset(&q, 0, sizeof q); memset(b, 0, sizeof b);
        BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, b, 1024, &r, NULL);
        CloseHandle(h);
        if (!ok) continue;
        STORAGE_DEVICE_DESCRIPTOR *s = (STORAGE_DEVICE_DESCRIPTOR *)b;
#define STR(off, out) do { out[0] = 0; if ((off) && (off) < 1024) { char *c = (char *)b + (off); while (*c == ' ') c++; int l = lstrlenA(c); while (l && c[l - 1] == ' ') c[--l] = 0; MultiByteToWideChar(CP_ACP, 0, c, -1, out, 48); out[47] = 0; } } while (0)
        wchar_t m[48];
        STR(s->ProductIdOffset, m);
        if (lstrcmpiW(m, model) || skip-- > 0) continue;
        STR(s->SerialNumberOffset, ser);
        STR(s->ProductRevisionOffset, fw);
#undef STR
        return;
    }
}

/* ---------------------------------------------------------------- the page */
static int g_gr;
static const wchar_t *tr(const wchar_t *en, const wchar_t *gr) { return g_gr ? gr : en; }
/* the titles faults.c and main.c use, for a Greek report */
static const struct { const wchar_t *en, *gr; } kT[] = {
    { L"A drive is on fewer PCIe lanes", L"Δίσκος σε λιγότερα PCIe lanes" }, { L"A drive has gone", L"Δίσκος που χάθηκε" },
    { L"A drive's link is slower", L"Δίσκος σε πιο αργή γενιά PCIe" }, { L"The GPU is on fewer PCIe lanes", L"Κάρτα γραφικών σε λιγότερα PCIe lanes" },
    { L"The GPU's PCIe link is slower than before", L"Κάρτα γραφικών σε πιο αργή γενιά PCIe" }, { L"Resizable BAR is off", L"Το Resizable BAR είναι κλειστό" },
    { L"Some memory is missing", L"Λείπει μνήμη" }, { L"The memory runs slower than before", L"Η μνήμη τρέχει πιο αργά από πριν" },
    { L"The CPU shows fewer cores", L"Ο επεξεργαστής δείχνει λιγότερους πυρήνες" }, { L"The screen runs at a lower refresh rate", L"Η οθόνη τρέχει σε χαμηλότερη συχνότητα" },
    { L"The network cable links slower than before", L"Το καλώδιο δικτύου συνδέεται πιο αργά" }, { L"A device is not working", L"Συσκευή που δεν λειτουργεί" },
    { L"THE PUMP HAS STOPPED", L"Η αντλία σταμάτησε" }, { L"A fan has stopped", L"Ανεμιστήρας που σταμάτησε" },
    { L"A fan turns slower than it used to", L"Ανεμιστήρας πιο αργός από πριν" }, { L"A drive has media errors on record", L"Δίσκος με καταγεγραμμένα σφάλματα" },
    { L"A drive is losing data", L"Νέα σφάλματα ανάγνωσης σε δίσκο" }, { L"A drive is nearly worn out", L"Δίσκος κοντά στο όριο φθοράς" },
    { L"A drive is out of spare blocks", L"Δίσκος χωρίς εφεδρικά μπλοκ" }, { L"A drive reports a critical fault", L"Κρίσιμη βλάβη δίσκου" },
    { L"The GPU slows itself down from heat", L"Η κάρτα γραφικών ρίχνει ταχύτητα από θερμότητα" }, { L"The GPU is too hot", L"Υπερθέρμανση κάρτας γραφικών" },
    { L"The GPU is stuck at a low clock", L"Κάρτα γραφικών κολλημένη σε χαμηλό ρολόι" }, { L"The CPU is at its heat limit", L"Επεξεργαστής στο όριο θερμοκρασίας" },
    { L"The AIO hub stopped answering", L"Το hub της υδρόψυξης δεν απαντά" }, { L"The full check found a fault", L"Ο πλήρης έλεγχος βρήκε σφάλμα" },
    { L"The display driver was reset", L"Επανεκκίνηση του οδηγού γραφικών" }, { L"A drive disappeared", L"Δίσκος που αποσυνδέθηκε" },
    { L"A drive had a problem", L"Πρόβλημα δίσκου" }, { L"A volume is damaged", L"Κατεστραμμένο σύστημα αρχείων" },
    { L"There was a blue screen", L"Μπλε οθόνη" }, { L"The PC went down without shutting down", L"Απότομο σβήσιμο" },
    { L"The CPU is being held back", L"Το firmware περιορίζει τον επεξεργαστή" }, { L"A PCIe error was corrected", L"Διορθωμένο σφάλμα PCIe" },
    { L"A PCIe error", L"Σφάλμα PCIe" }, { L"A memory error", L"Σφάλμα μνήμης" }, { L"A CPU error", L"Σφάλμα επεξεργαστή" },
};

typedef struct { char *b; size_t n, cap; } Out;
static void raw(Out *o, const char *s, size_t l)
{
    if (o->n + l + 1 > o->cap) {
        size_t c = (o->cap ? o->cap * 2 : 32768) + l;
        char *nb = realloc(o->b, c);
        if (!nb) return;
        o->b = nb; o->cap = c;
    }
    memcpy(o->b + o->n, s, l); o->n += l; o->b[o->n] = 0;
}
static void H(Out *o, const char *s) { raw(o, s, strlen(s)); }
static void W(Out *o, const wchar_t *s)                      /* text, escaped */
{
    char u[4];
    for (; *s; s++) {
        if (*s == L'&') { H(o, "&amp;"); continue; }
        if (*s == L'<') { H(o, "&lt;"); continue; }
        if (*s == L'>') { H(o, "&gt;"); continue; }
        int k = WideCharToMultiByte(CP_UTF8, 0, s, *s >= 0xD800 && *s < 0xDC00 && s[1] ? 2 : 1, u, 4, NULL, NULL);
        if (k > 0) raw(o, u, (size_t)k);
        if (*s >= 0xD800 && *s < 0xDC00 && s[1]) s++;
    }
}
static void F(Out *o, const wchar_t *fmt, ...)
{
    wchar_t t[600];
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(t, ARRAYSIZE(t), fmt, a);
    va_end(a);
    W(o, t);
}
static void row(Out *o, const wchar_t *k, const wchar_t *v) { if (!v || !v[0]) return; H(o, "<tr><th>"); W(o, k); H(o, "</th><td>"); W(o, v); H(o, "</td></tr>"); }
static void head(Out *o, const wchar_t *t) { H(o, "<h2>"); W(o, t); H(o, "</h2>"); }

static int field(char **p, char *out, int n)                 /* the next tab-separated field of a line */
{
    char *s = *p;
    int i = 0;
    if (!s) return 0;
    while (*s && *s != '\t' && *s != '\r' && *s != '\n') { if (i < n - 1) out[i++] = *s; s++; }
    out[i] = 0;
    *p = *s == '\t' ? s + 1 : NULL;
    return 1;
}
/* 1.1.23: a text too long for w (a history line edited or damaged by hand) is cut, never left unterminated */
static void u8(const char *s, wchar_t *w, int n)
{
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) return;
    int len = (int)strlen(s);
    if (len > n - 1) len = n - 1;                        /* UTF-8 bytes >= UTF-16 units, so n-1 bytes always fit */
    while (len > 0 && ((unsigned char)s[len] & 0xC0) == 0x80) len--;   /* not in the middle of a character */
    int k = len ? MultiByteToWideChar(CP_UTF8, 0, s, len, w, n - 1) : 0;
    w[k > 0 && k < n ? k : 0] = 0;
}

int repWrite(const wchar_t *path, const RepData *d)
{
    Out o = { 0 };
    Parts *p = malloc(sizeof *p);
    if (!p) return 0;
    partsRead(p);
    g_gr = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GREEK || PRIMARYLANGID(GetUserDefaultLangID()) == LANG_GREEK;
    wchar_t t[300], a[128], b[128], c[64];
    SYSTEMTIME now;
    GetLocalTime(&now);
    H(&o, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>");
    W(&o, tr(L"Hardware report", L"Αναφορά υλικού"));
    H(&o, "</title><style>body{font:15px/1.5 'Segoe UI',Arial,sans-serif;color:#111;background:#fff;max-width:860px;margin:32px auto;padding:0 20px}"
          "h1{font-size:28px;margin:0 0 4px}h2{font-size:18px;margin:30px 0 8px;border-bottom:2px solid #111;padding-bottom:4px}p{margin:6px 0}.s{color:#555;font-size:13px}"
          "table{border-collapse:collapse;width:100%}th,td{text-align:left;vertical-align:top;padding:6px 10px 6px 0;border-bottom:1px solid #ddd}tr>th:first-child{width:200px;font-weight:600}"
          "thead th{font-size:13px;color:#555}.bad{color:#b00020;font-weight:700}.ok{color:#0a7a3f;font-weight:600}.sum{border:2px solid #b00020;padding:10px 14px;margin:16px 0}.fine{border-color:#0a7a3f}"
          "tr{break-inside:avoid}@media print{body{margin:0;max-width:none}}</style></head><body><h1>");
    W(&o, tr(L"Hardware report", L"Αναφορά υλικού"));
    H(&o, "</h1><p class=\"s\">");
    F(&o, tr(L"Made on %02d/%02d/%04d at %02d:%02d by Flux %ls", L"Δημιουργήθηκε στις %02d/%02d/%04d, %02d:%02d, από το Flux %ls"), now.wDay, now.wMonth, now.wYear, now.wHour, now.wMinute, d->version);
    H(&o, "</p>");

    /* what matters first */
    int bad = 0;
    for (int i = 0; i < d->nlink; i++) if (d->link[i].degraded) {
        if (!bad++) H(&o, "<div class=\"sum\">");
        H(&o, "<p class=\"bad\">");
        F(&o, tr(L"%ls runs on %d PCIe lanes. The drive and the slot both support %d.", L"Ο δίσκος %ls λειτουργεί με %d PCIe lanes. Ο δίσκος και η υποδοχή υποστηρίζουν %d."), d->link[i].name, d->link[i].curW, d->link[i].expectW);
        H(&o, "</p>");
    }
    for (int i = 0; i < FR_N; i++) { const FaultRow *f = faultRow(i); if (f->st == FS_BAD) { if (!bad++) H(&o, "<div class=\"sum\">"); H(&o, "<p class=\"bad\">"); W(&o, f->text); H(&o, "</p>"); } }
    if (!bad) { H(&o, "<div class=\"sum fine\"><p class=\"ok\">"); W(&o, tr(L"No fault at this moment. Earlier ones are listed below.", L"Καμία βλάβη αυτή τη στιγμή. Οι παλαιότερες αναφέρονται πιο κάτω.")); H(&o, "</p>"); }
    H(&o, "</div>");

    head(&o, tr(L"The PC", L"Ο υπολογιστής"));
    H(&o, "<table>");
    if (!p->bName[0]) {
        regText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardManufacturer", p->bMaker, 64);
        regText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardProduct", p->bName, 64);
    }
    StringCchPrintfW(t, 300, L"%ls %ls %ls", p->bMaker, p->bName, p->bVer); if (p->bName[0]) row(&o, tr(L"Motherboard", L"Μητρική"), t);
    row(&o, tr(L"Board serial number", L"Σειριακός αριθμός μητρικής"), p->bSer);
    StringCchPrintfW(t, 300, L"%ls (%ls)", p->biosVer, p->biosDate); if (p->biosVer[0]) row(&o, L"BIOS", t);
    regText(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", a, 128); row(&o, tr(L"Processor", L"Επεξεργαστής"), a);
    for (int i = 0; i < p->nm; i++) {
        StringCchPrintfW(t, 300, L"%ls: %ls %ls, %d GB, %d MT/s%ls%ls", p->m[i].slot, p->m[i].maker, p->m[i].part, p->m[i].gb, p->m[i].mts, p->m[i].ser[0] ? L", S/N " : L"", p->m[i].ser);
        row(&o, tr(L"Memory", L"Μνήμη"), t);
    }
    {
        PciLink g;
        if (pciGpuLink(&g) == 1) { StringCchPrintfW(t, 300, L"%ls (PCIe x%d)", g.name, g.curW); row(&o, tr(L"Graphics card", L"Κάρτα γραφικών"), t); }
        regText(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion", a, 128);
        regText(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", b, 128);
        StringCchPrintfW(t, 300, L"%ls (build %ls)", a, b); if (b[0]) row(&o, L"Windows", t);
    }
    H(&o, "</table>");

    head(&o, tr(L"Drives and their PCIe link", L"Δίσκοι και σύνδεση PCIe"));
    if (!d->nlink) { H(&o, "<p>"); W(&o, tr(L"Windows lists no NVMe drive.", L"Τα Windows δεν βλέπουν κανέναν δίσκο NVMe.")); H(&o, "</p>"); }
    else {
        H(&o, "<table><thead><tr><th>"); W(&o, tr(L"Drive", L"Δίσκος")); H(&o, "</th><th>"); W(&o, tr(L"Now", L"Τώρα")); H(&o, "</th><th>"); W(&o, tr(L"Should be", L"Θα έπρεπε"));
        H(&o, "</th><th>"); W(&o, tr(L"Health", L"Υγεία")); H(&o, "</th></tr></thead>");
        for (int i = 0; i < d->nlink; i++) {
            const PciLink *l = &d->link[i];
            int same = 0;
            for (int k = 0; k < i; k++) if (!lstrcmpiW(d->link[k].name, l->name)) same++;
            driveIds(l->name, a, c, same);
            H(&o, "<tr><th>"); W(&o, l->name);
            if (a[0]) { H(&o, "<br><span class=\"s\">S/N "); W(&o, a); if (c[0]) { H(&o, ", firmware "); W(&o, c); } H(&o, "</span>"); }
            H(&o, l->degraded || l->slow ? "</th><td class=\"bad\">" : "</th><td class=\"ok\">"); F(&o, L"PCIe Gen%d x%d", l->curS, l->curW);
            H(&o, "</td><td>"); F(&o, L"Gen%d x%d", l->portS > 0 && l->portS < l->maxS ? l->portS : l->maxS, l->expectW);
            H(&o, "</td><td>");
            int seen = 0;
            for (int k = 0; k < d->feed.nssd; k++) {
                const FaultSsd *s = &d->feed.ssd[k];
                if (!s->ok || lstrcmpiW(s->name, l->name) || seen) continue;
                seen = 1;
                F(&o, tr(L"%d%% of life left, %d%% spare, %llu media errors", L"Διάρκεια ζωής %d%%, εφεδρικά %d%%, σφάλματα ανάγνωσης %llu"), s->used > 100 ? 0 : 100 - s->used, s->spare, s->media);
            }
            if (!seen) W(&o, L"\x2013");
            H(&o, "</td></tr>");
        }
        H(&o, "</table>");
    }

    /* the history, newest first */
    wchar_t hp[MAX_PATH];
    DWORD n = 0;
    char *hist = histPath(hp) ? readAll(hp, &n) : NULL;
    for (int pass = 0; pass < 2; pass++) {
        int cnt = 0;
        for (char *e = hist ? hist + n : NULL; e && e > hist && cnt < 400;) {
            char *s = e - 1;
            while (s > hist && s[-1] != '\n') s--;
            char *q = s, f0[32], f1[8], f2[400], f3[1500];
            char stop = *e; *e = 0;
            int ok = field(&q, f0, sizeof f0) && field(&q, f1, sizeof f1) && field(&q, f2, sizeof f2) && field(&q, f3, sizeof f3);
            *e = stop;
            e = s;
            if (!ok) continue;
            int link = f1[0] == 'L';
            if (link != !pass || f1[0] == 'N') continue;
            wchar_t w0[32], w2[400], w3[1500];
            u8(f0, w0, 32); u8(f2, w2, 400); u8(f3, w3, 1000);
            if (!cnt++) {
                head(&o, pass ? tr(L"Faults and warnings", L"Βλάβες και προειδοποιήσεις") : tr(L"PCIe link over time", L"Η σύνδεση PCIe στον χρόνο"));
                H(&o, "<table><thead><tr><th>"); W(&o, tr(L"When", L"Πότε")); H(&o, "</th><th>"); W(&o, pass ? tr(L"What", L"Τι") : tr(L"Drive", L"Δίσκος")); H(&o, "</th><th>");
                W(&o, pass ? tr(L"Details", L"Λεπτομέρειες") : tr(L"Link", L"Σύνδεση")); H(&o, "</th></tr></thead>");
            }
            H(&o, "<tr><th>"); W(&o, w0);
            if (!pass) {
                int cw = 0, ew = 0, cs = 0, ms = 0;
                swscanf(w3, L"%d|%d|%d|%d", &cw, &ew, &cs, &ms);
                H(&o, "</th><td>"); W(&o, w2);
                H(&o, cw < ew ? "</td><td class=\"bad\">" : "</td><td>");
                F(&o, cw < ew ? tr(L"Gen%d x%d (should be x%d)", L"Gen%d x%d (θα έπρεπε x%d)") : L"Gen%d x%d", cs, cw, ew);
            } else {
                if (g_gr) for (int k = 0; k < (int)ARRAYSIZE(kT); k++) if (!lstrcmpW(kT[k].en, w2)) { lstrcpyW(w2, kT[k].gr); break; }
                H(&o, f1[0] == 'F' ? "</th><td class=\"bad\">" : "</th><td>"); W(&o, w2); H(&o, "</td><td>"); W(&o, w3);
            }
            H(&o, "</td></tr>");
        }
        if (cnt) H(&o, "</table>");
        else if (pass) { head(&o, tr(L"Faults and warnings", L"Βλάβες και προειδοποιήσεις")); H(&o, "<p>"); W(&o, tr(L"None recorded so far.", L"Καμία καταγραφή μέχρι τώρα.")); H(&o, "</p>"); }
    }
    free(hist);

    head(&o, tr(L"Checks", L"Έλεγχοι"));
    H(&o, "<table>");
    row(&o, tr(L"Last full check", L"Τελευταίος πλήρης έλεγχος"), d->check && d->check[0] ? d->check : tr(L"not run yet", L"δεν έχει γίνει"));
    if (d->whea >= 0) {
        StringCchPrintfW(t, 300, tr(L"%ld hardware errors, %ld display driver resets, %ld drive problems, %ld blue screens or unclean restarts",
                                    L"%ld σφάλματα υλικού, %ld επανεκκινήσεις οδηγού γραφικών, %ld προβλήματα δίσκων, %ld μπλε οθόνες ή απότομα σβησίματα"),
                         d->whea, d->tdr, d->storage < 0 ? 0 : d->storage, d->boots < 0 ? 0 : d->boots);
        row(&o, tr(L"Windows log, last 30 days", L"Αρχείο Windows, 30 ημέρες"), t);
    }
    H(&o, "</table><p class=\"s\">");
    W(&o, tr(L"The link width and speed are read from Windows' PCI device properties, the drive health from the drive's own NVMe log, the parts from the BIOS (SMBIOS). "
             L"The history begins when Flux 2.9.156 was first started on this PC. To save as PDF: Ctrl+P.",
             L"Το πλάτος και η ταχύτητα της σύνδεσης διαβάζονται από τις ιδιότητες PCI των Windows, η υγεία των δίσκων από το αρχείο NVMe του ίδιου του δίσκου και τα εξαρτήματα από το BIOS (SMBIOS). "
             L"Το ιστορικό ξεκινά από την πρώτη εκκίνηση του Flux 2.9.156 σε αυτόν τον υπολογιστή. Για αποθήκευση σε PDF: Ctrl+P."));
    H(&o, "</p></body></html>");
    free(p);
    if (!o.b) return 0;
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w = 0;
    BOOL ok = h != INVALID_HANDLE_VALUE && WriteFile(h, o.b, (DWORD)o.n, &w, NULL) && w == o.n;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    free(o.b);
    return ok;
}
