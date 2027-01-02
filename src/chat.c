/* chat.c - the Chat tab (1.1.24): tell Flux what to change, or ask it why something happened.
 * Part of main.c: included by it (one translation unit), like the ui_*.c files. Not compiled on its own.
 *
 * Two ways in, one way out:
 *  - Quick commands ("top fans +2", "μπροστά -3", "profile 2") are read here in C, offline and at once.
 *  - Anything else goes to Google's Gemini (the user's own free key) with a closed list of functions it may call:
 *    shift_curve, set_curve, apply_gpu_profile. It cannot touch voltages or anything else; it can only answer.
 *  - Every change, from either, becomes a preview first (exactly what will change) and waits for Apply.
 * Safety: the key is kept with Windows DPAPI (CryptProtectData, this Windows user only) and sent in the
 * x-goog-api-key header, never in the URL. The request runs on its own thread with timeouts (10 s to connect and send,
 * 20 s for the answer), so the window never waits. Every value that comes back is clamped here before the preview:
 * a curve never goes under its safe minimum (front fans 20%, pump 50%, GPU fans the card's minimum) or over 100%,
 * one move shifts at most 15%, temperatures stay in the curve's range, at most LK_MAXPTS points.
 * Usage: Google does not say how much of the free quota is left, so Flux counts what it sent today; the free quota
 * resets at midnight Pacific time, shown in local time. A "quota exhausted" answer (429) is shown until then. */

#include <wincrypt.h>
#include <winhttp.h>

#define CHAT_HOST   L"generativelanguage.googleapis.com"
#define CHAT_MODEL  L"gemini-flash-latest"
#define CHAT_MAXMSG 60
#define CHAT_MAXACT 4
#define CHAT_SHIFT_MAX 15
#define CHAT_ID_INPUT 900                                  /* >= 300: drawn on the track colour (WM_CTLCOLOREDIT) */
#define CHAT_ID_KEY   901
#define WM_X_CHAT   (WM_APP + 43)

enum { CM_USER, CM_FLUX, CM_ACT, CM_ERR, CM_WAIT };
enum { CA_SHIFT, CA_SET, CA_GPU };
enum { CT_FRONT, CT_TOP, CT_GPU, CT_PUMP, CT_N };
typedef struct { int kind, tgt, delta, slot; Curve cv; } ChatAct;
/* state: 0 waiting, 1 applied, 2 cancelled, 3 undone. 1.1.26: what each change replaced is kept, to show "was" and to undo it */
typedef struct {
    int who; wchar_t *s; int nact, state; ChatAct act[CHAT_MAXACT];
    Curve before[CHAT_MAXACT];                    /* the curve each action replaced (at Apply) */
    GtValues gtPrev; int gtPrevArmed, gtPrevSlot; /* the GPU tuning before a profile was applied */
} ChatMsg;
typedef struct { int http; wchar_t *text; wchar_t err[240]; int nact; ChatAct act[CHAT_MAXACT]; int tokens; } ChatRes;

static ChatMsg g_chat[CHAT_MAXMSG];
static int g_chatN;
static volatile LONG g_chatBusy;
static HWND g_chatEdit, g_chatKeyEdit;
static WNDPROC g_chatEditOld, g_chatKeyOld;
static int g_chatKeyOpen;
static int g_chatKeyOk = -1;                          /* 1.1.25: whether a key is saved, cached (chatHasKey) */
static const wchar_t *const kChatTgt[CT_N] = { L"Front fans", L"Top fans", L"GPU fans", L"Pump" };
static const char *const kChatTgtId[CT_N] = { "front", "top", "gpu", "pump" };

/* ---------------------------------------------------------------- the key (DPAPI) */
static int chatKeyGet(wchar_t *out, int n)
{
    BYTE buf[2048]; DWORD ty = 0, sz = sizeof buf;
    HKEY k;
    out[0] = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    LONG r = RegQueryValueExW(k, L"ChatKey", NULL, &ty, buf, &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || ty != REG_BINARY || !sz) return 0;
    DATA_BLOB in = { sz, buf }, o = { 0, NULL };
    if (!CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o)) return 0;
    int ok = o.cbData >= sizeof(wchar_t) && o.cbData % sizeof(wchar_t) == 0 && o.cbData < (DWORD)n * sizeof(wchar_t);
    if (ok) { memcpy(out, o.pbData, o.cbData); out[o.cbData / sizeof(wchar_t)] = 0; }
    SecureZeroMemory(o.pbData, o.cbData);
    LocalFree(o.pbData);
    return ok && out[0];
}
static void chatKeySet(const wchar_t *key)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (!key || !key[0]) { RegDeleteValueW(k, L"ChatKey"); RegCloseKey(k); g_chatKeyOk = -1; return; }
    DATA_BLOB in = { (DWORD)(lstrlenW(key) * sizeof(wchar_t)), (BYTE *)key }, o = { 0, NULL };
    if (CryptProtectData(&in, L"Flux Gemini key", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &o)) {
        RegSetValueExW(k, L"ChatKey", 0, REG_BINARY, o.pbData, o.cbData);
        LocalFree(o.pbData);
    }
    RegCloseKey(k);
    g_chatKeyOk = -1;                                    /* read again at the next look */
}
/* 1.1.25: cached (the page asked DPAPI on every repaint); -1 = not read yet, set again whenever the key is saved */
static int chatHasKey(void)
{
    if (g_chatKeyOk < 0) { wchar_t k[256]; g_chatKeyOk = chatKeyGet(k, 256); SecureZeroMemory(k, sizeof k); }
    return g_chatKeyOk;
}

/* ---------------------------------------------------------------- today's use, by Pacific time */
static ULONGLONG ftOf(const SYSTEMTIME *st) { FILETIME f; SystemTimeToFileTime(st, &f); return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static SYSTEMTIME stOf(ULONGLONG t) { FILETIME f; f.dwLowDateTime = (DWORD)t; f.dwHighDateTime = (DWORD)(t >> 32); SYSTEMTIME s; FileTimeToSystemTime(&f, &s); return s; }
#define FT_HOUR 36000000000ULL
static ULONGLONG nthSunday(int y, int m, int nth, int hourUtc)   /* UTC time of that Sunday at hourUtc */
{
    SYSTEMTIME s; memset(&s, 0, sizeof s);
    s.wYear = (WORD)y; s.wMonth = (WORD)m; s.wDay = 1;
    ULONGLONG t = ftOf(&s);
    SYSTEMTIME d = stOf(t);
    int add = (7 - d.wDayOfWeek) % 7 + (nth - 1) * 7;
    return t + (ULONGLONG)add * 24 * FT_HOUR + (ULONGLONG)hourUtc * FT_HOUR;
}
static int ptOffsetH(ULONGLONG utc)                      /* -7 in summer time, -8 otherwise (US rules since 2007) */
{
    int y = stOf(utc).wYear;
    ULONGLONG a = nthSunday(y, 3, 2, 10), b = nthSunday(y, 11, 1, 9);
    return utc >= a && utc < b ? 7 : 8;
}
static DWORD chatPtDay(ULONGLONG *resetUtc)              /* today in Pacific time as yyyymmdd; when it ends, in UTC */
{
    SYSTEMTIME u; GetSystemTime(&u);
    ULONGLONG now = ftOf(&u);
    int off = ptOffsetH(now);
    SYSTEMTIME p = stOf(now - (ULONGLONG)off * FT_HOUR);
    if (resetUtc) {
        SYSTEMTIME m = p; m.wHour = m.wMinute = m.wSecond = m.wMilliseconds = 0;
        ULONGLONG mid = ftOf(&m) + 24 * FT_HOUR;         /* the next midnight, Pacific clock */
        *resetUtc = mid + (ULONGLONG)ptOffsetH(mid + 8 * FT_HOUR) * FT_HOUR;
    }
    return (DWORD)p.wYear * 10000 + p.wMonth * 100 + p.wDay;
}
static void chatUse(int *req, int *tok, int *hit)
{
    DWORD day = chatPtDay(NULL);
    if (regGet(L"ChatDay", 0) != day) { regSet(L"ChatDay", day); regSet(L"ChatReq", 0); regSet(L"ChatTok", 0); regSet(L"ChatHit", 0); }
    if (req) *req = (int)regGet(L"ChatReq", 0);
    if (tok) *tok = (int)regGet(L"ChatTok", 0);
    if (hit) *hit = (int)regGet(L"ChatHit", 0);
}

/* ---------------------------------------------------------------- the transcript */
static void chatFreeMsg(ChatMsg *m) { free(m->s); memset(m, 0, sizeof *m); }
static ChatMsg *chatAdd(int who, const wchar_t *s)
{
    if (g_chatN == CHAT_MAXMSG) { chatFreeMsg(&g_chat[0]); memmove(g_chat, g_chat + 1, (CHAT_MAXMSG - 1) * sizeof *g_chat); g_chatN--; memset(&g_chat[g_chatN], 0, sizeof *g_chat); }
    ChatMsg *m = &g_chat[g_chatN++];
    memset(m, 0, sizeof *m);
    m->who = who;
    m->s = _wcsdup(s ? s : L"");
    return m;
}
static void chatDropWait(void) { if (g_chatN && g_chat[g_chatN - 1].who == CM_WAIT) chatFreeMsg(&g_chat[--g_chatN]); }

/* ---------------------------------------------------------------- the curves a target means, and their limits */
static Curve *chatCurve(int tgt, int *aio, int *lo, int *tmin, int *tmax)
{
    const FanView *fv = fanView();
    *aio = 0; *lo = 0; *tmin = 0; *tmax = 120;
    switch (tgt) {
    case CT_FRONT:
        if (cpuSyncActive()) { *aio = 1; *lo = LK_FAN_MIN > 20 ? LK_FAN_MIN : 20; *tmin = LK_RANGE[curProf()->sensor][0]; *tmax = LK_RANGE[curProf()->sensor][1]; return &curProf()->fan; }
        *lo = 20; *tmin = g_fcfg.c[FT_CPU].tMin; *tmax = g_fcfg.c[FT_CPU].tMax; return &g_fcfg.c[FT_CPU].cv;
    case CT_TOP: *tmin = g_fcfg.c[FT_CHASSIS].tMin; *tmax = g_fcfg.c[FT_CHASSIS].tMax; return &g_fcfg.c[FT_CHASSIS].cv;
    case CT_GPU:
        *lo = fv->gMax > fv->gMin && fv->gMin > 0 ? fv->gMin : 0;
        *tmin = g_fcfg.c[FT_GPU].tMin; *tmax = g_fcfg.c[FT_GPU].tMax; return &g_fcfg.c[FT_GPU].cv;
    case CT_PUMP:
        if (!tabShown(0)) return NULL;                   /* no AIO: no pump curve */
        *aio = 1; *lo = LK_PUMP_MIN; *tmin = LK_RANGE[curProf()->sensor][0]; *tmax = LK_RANGE[curProf()->sensor][1]; return &curProf()->pump;
    }
    return NULL;
}
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
/* the hard limits: the finished curve every action would leave behind, worked out (and clamped) before the preview */
static int chatResolve(ChatAct *a, wchar_t *why, int n)
{
    int aio, lo, tmin, tmax;
    if (a->kind == CA_GPU) {
        const GtView *gv = gtView();
        if (a->slot < 1 || a->slot > GT_SLOTS) { swprintf(why, n, L"There is no GPU profile %d (1 to %d).", a->slot, GT_SLOTS); return 0; }
        if (!gv->ok || !gv->prof.slots[a->slot - 1].mask) { swprintf(why, n, L"GPU profile %d is empty.", a->slot); return 0; }
        return 1;
    }
    if (a->tgt < 0 || a->tgt >= CT_N) { swprintf(why, n, L"Unknown fan."); return 0; }
    Curve *c = chatCurve(a->tgt, &aio, &lo, &tmin, &tmax);
    if (!c) { swprintf(why, n, L"%ls: not on this PC.", kChatTgt[a->tgt]); return 0; }
    if (a->kind == CA_SHIFT) {
        a->delta = clampi(a->delta, -CHAT_SHIFT_MAX, CHAT_SHIFT_MAX);
        if (!a->delta) { swprintf(why, n, L"Nothing to change."); return 0; }
        a->cv = *c;
        for (int i = 0; i < a->cv.n; i++) a->cv.y[i] = (unsigned char)clampi(a->cv.y[i] + a->delta, lo, 100);
        return 1;
    }
    /* CA_SET: sort by temperature, drop duplicates, clamp, and no point may move more than CHAT_SHIFT_MAX from the
     * current curve at that temperature (a big change is done in steps the user sees) */
    Curve w = a->cv;
    if (w.n < 2 || w.n > LK_MAXPTS) { swprintf(why, n, L"A curve needs 2 to %d points.", LK_MAXPTS); return 0; }
    for (int i = 0; i < w.n; i++) for (int j = i + 1; j < w.n; j++)
        if (w.x[j] < w.x[i]) { unsigned char t = w.x[i]; w.x[i] = w.x[j]; w.x[j] = t; t = w.y[i]; w.y[i] = w.y[j]; w.y[j] = t; }
    Curve o; memset(&o, 0, sizeof o);
    for (int i = 0; i < w.n; i++) {
        int x = clampi(w.x[i], tmin, tmax);
        if (o.n && o.x[o.n - 1] >= x) continue;
        int cur = c->y[0];                               /* the current curve at x */
        for (int k = 0; k < c->n; k++) { if (c->x[k] <= x) cur = c->y[k]; if (k + 1 < c->n && c->x[k] <= x && x < c->x[k + 1]) cur = c->y[k] + (c->y[k + 1] - c->y[k]) * (x - c->x[k]) / (c->x[k + 1] - c->x[k] ? c->x[k + 1] - c->x[k] : 1); }
        int y = clampi(w.y[i], cur - CHAT_SHIFT_MAX, cur + CHAT_SHIFT_MAX);
        o.x[o.n] = (unsigned char)x; o.y[o.n] = (unsigned char)clampi(y, lo, 100); o.n++;
    }
    if (o.n < 2) { swprintf(why, n, L"The points given don't make a curve."); return 0; }
    a->cv = o;
    return 1;
}
static void curveText(const Curve *c, wchar_t *o, int n)   /* "40\x00B0 39%, 55\x00B0 51%, ..." */
{
    o[0] = 0;
    for (int i = 0; i < c->n; i++) { size_t l = wcslen(o); swprintf(o + l, n - l, L"%ls%d\x00B0 %d%%", i ? L", " : L"", c->x[i], c->y[i]); }
}
/* 1.1.26: two lines per change: "Was:" the curve as it stood (or stands, before Apply) and "Is:" / "Will be:" */
static void chatWasIs(const ChatMsg *m, int k, wchar_t *was, wchar_t *is, int n)
{
    const ChatAct *a = &m->act[k];
    was[0] = is[0] = 0;
    if (a->kind == CA_GPU) {
        const GtView *gv = gtView();
        wchar_t s1[96] = L"stock";
        if (m->state == 1 || m->state == 3) { if (m->gtPrevArmed) gtSummary(&m->gtPrev, s1, 96); }
        else if (gv->ok && gv->armed) gtSummary(&gv->applied, s1, 96);
        lstrcpynW(was, s1, n);
        wchar_t s2[96] = L"";
        if (gv->ok) gtSummary(&gv->prof.slots[a->slot - 1], s2, 96);
        swprintf(is, n, L"profile %d: %ls", a->slot, s2);
        return;
    }
    if (m->state == 1 || m->state == 3) curveText(&m->before[k], was, n);
    else { int aio, lo, tmin, tmax; const Curve *c = chatCurve(a->tgt, &aio, &lo, &tmin, &tmax); if (c) curveText(c, was, n); }
    curveText(&a->cv, is, n);
}
static void chatActText(const ChatAct *a, wchar_t *o, int n)
{
    if (a->kind == CA_GPU) {
        const GtView *gv = gtView();
        wchar_t s[96] = L"";
        if (gv->ok) gtSummary(&gv->prof.slots[a->slot - 1], s, 96);
        swprintf(o, n, L"GPU profile %d: %ls", a->slot, s);
        return;
    }
    int aio, lo, tmin, tmax;
    const Curve *c = chatCurve(a->tgt, &aio, &lo, &tmin, &tmax);
    swprintf(o, n, a->kind == CA_SHIFT ? L"%ls %+d%%: " : L"%ls, new curve: ", kChatTgt[a->tgt], a->delta);
    for (int i = 0; i < a->cv.n; i++) {
        size_t l = wcslen(o);
        int was = -1;
        if (c) for (int k = 0; k < c->n; k++) if (c->x[k] == a->cv.x[i]) was = c->y[k];
        if (was >= 0 && was != a->cv.y[i]) swprintf(o + l, n - l, L"%ls%d\x00B0 %d\x2192%d%%", i ? L", " : L"", a->cv.x[i], was, a->cv.y[i]);
        else swprintf(o + l, n - l, L"%ls%d\x00B0 %d%%", i ? L", " : L"", a->cv.x[i], a->cv.y[i]);
    }
}
static void chatApply(ChatMsg *m)
{
    int aioTouched = 0, fansTouched = 0;
    for (int i = 0; i < m->nact; i++) {
        ChatAct *a = &m->act[i];
        wchar_t why[120], t[400];
        if (!chatResolve(a, why, 120)) { logAdd(LG_WARN, L"Chat: not applied: %ls", why); continue; }   /* again: things may have changed since the preview */
        chatActText(a, t, 400);
        if (a->kind == CA_GPU) {
            const GtView *gv = gtView();                 /* 1.1.26: what was applied before, to undo it */
            m->gtPrev = gv->applied; m->gtPrevArmed = gv->ok && gv->armed; m->gtPrevSlot = gv->prof.slot;
            gtEditSync();
            g_gtEdit.slot = a->slot - 1;
            g_gtEdit.cur = g_gtEdit.slots[a->slot - 1];
            gtSetProfile(&g_gtEdit);
            gtApplyNow();
        } else {
            int aio, lo, tmin, tmax;
            Curve *c = chatCurve(a->tgt, &aio, &lo, &tmin, &tmax);
            if (!c) continue;
            m->before[i] = *c;                           /* 1.1.26: the curve it replaces */
            *c = a->cv;
            if (aio) aioTouched = 1; else fansTouched = 1;
        }
        logAdd(LG_INFO, L"Chat: %ls", t);
    }
    if (fansTouched) { fanSetCfg(&g_fcfg); saveFanCfg(); }
    if (aioTouched) titanChanged();
    m->state = 1;
    redraw();
}

/* 1.1.26 undo: the newest applied change goes back to what it replaced (each curve, the GPU tuning); again and again
 * goes further back. Only what Flux kept from its own Apply is restored, so it is the same safe values as before. */
static int chatUndo(void)
{
    for (int i = g_chatN - 1; i >= 0; i--) {
        ChatMsg *m = &g_chat[i];
        if (m->who != CM_ACT || m->state != 1) continue;
        int aioTouched = 0, fansTouched = 0;
        for (int k = m->nact - 1; k >= 0; k--) {
            ChatAct *a = &m->act[k];
            if (a->kind == CA_GPU) {
                gtEditSync();
                if (m->gtPrevArmed) {
                    g_gtEdit.slot = m->gtPrevSlot >= 0 && m->gtPrevSlot < GT_SLOTS ? m->gtPrevSlot : g_gtEdit.slot;
                    g_gtEdit.cur = m->gtPrev;
                    gtSetProfile(&g_gtEdit);
                    gtApplyNow();
                } else gtResetStock();                   /* it was at stock before */
                continue;
            }
            int aio, lo, tmin, tmax;
            Curve *c = chatCurve(a->tgt, &aio, &lo, &tmin, &tmax);
            if (!c || m->before[k].n < 2) continue;
            *c = m->before[k];
            if (aio) aioTouched = 1; else fansTouched = 1;
        }
        if (fansTouched) { fanSetCfg(&g_fcfg); saveFanCfg(); }
        if (aioTouched) titanChanged();
        m->state = 3;
        logAdd(LG_INFO, L"Chat: undone (%d change%ls back as they were)", m->nact, m->nact == 1 ? L"" : L"s");
        return 1;
    }
    return 0;
}
static int chatIsUndo(const wchar_t *in)
{
    wchar_t s[64];
    lstrcpynW(s, in, 64);
    CharLowerW(s);
    for (wchar_t *e = s + lstrlenW(s); e > s && (e[-1] == L' ' || e[-1] == L'.' || e[-1] == L'!'); ) *--e = 0;
    static const wchar_t *const w[] = { L"undo", L"revert", L"go back", L"put it back",
        L"\x03b1\x03bd\x03b1\x03af\x03c1\x03b5\x03c3\x03b7", L"\x03b1\x03bd\x03b1\x03b9\x03c1\x03b5\x03c3\x03b7",   /* αναίρεση, αναιρεση */
        L"\x03b1\x03bd\x03b1\x03af\x03c1\x03b5\x03c3\x03b5", L"\x03b1\x03bd\x03b1\x03b9\x03c1\x03b5\x03c3\x03b5",   /* αναίρεσε */
        L"\x03b3\x03cd\x03c1\x03bd\x03b1 \x03c0\x03af\x03c3\x03c9", L"\x03b3\x03c5\x03c1\x03bd\x03b1 \x03c0\x03b9\x03c3\x03c9",   /* γύρνα πίσω */
        L"\x03c6\x03ad\x03c1\x03c4\x03bf \x03c0\x03af\x03c3\x03c9", L"\x03c6\x03b5\x03c1\x03c4\x03bf \x03c0\x03b9\x03c3\x03c9",   /* φέρτο πίσω */
        L"\x03ac\x03ba\x03c5\x03c1\x03bf", L"\x03b1\x03ba\x03c5\x03c1\x03bf", NULL };                                                                  /* 1.1.27: άκυρο, ακυρο */
    for (int i = 0; w[i]; i++) if (!lstrcmpW(s, w[i])) return 1;
    return 0;
}

/* ---------------------------------------------------------------- quick commands, here in C */
/* 1.1.25: a keyword counts only at the start of a word ("top" is not in "hotspot", "up" not in "cpu"); English words
 * must also end there, Greek stems ("\x03bc\x03c0\x03c1\x03bf\x03c3\x03c4") may go on ("\x03bc\x03c0\x03c1\x03bf\x03c3\x03c4\x03ac") */
static int chatWordCh(wchar_t c) { return iswalnum(c) || c == L'_'; }
static int chatHas(const wchar_t *s, const wchar_t *const *w)
{
    for (; *w; w++) {
        size_t n = wcslen(*w);
        int latin = (*w)[0] < 0x80;
        for (const wchar_t *p = wcsstr(s, *w); p; p = wcsstr(p + 1, *w)) {
            if (p > s && chatWordCh(p[-1])) continue;
            if (latin && chatWordCh(p[n])) continue;
            return 1;
        }
    }
    return 0;
}
static int chatQuick(const wchar_t *in, ChatAct *a)
{
    wchar_t s[300];
    lstrcpynW(s, in, 300);
    CharLowerW(s);
    static const wchar_t *const wFront[] = { L"front", L"\x03bc\x03c0\x03c1\x03bf\x03c3\x03c4", L"\x03bc\x03c0\x03c1\x03bf\x03c3\x03c4\x03ac", L"intake", L"radiator", NULL };  /* μπροστ */
    static const wchar_t *const wTop[] = { L"top", L"\x03c0\x03ac\x03bd\x03c9", L"\x03c0\x03b1\x03bd\x03c9", L"exhaust", L"case fan", NULL };                                     /* πάνω, πανω */
    static const wchar_t *const wGpu[] = { L"gpu", L"\x03ba\x03ac\x03c1\x03c4", L"\x03ba\x03b1\x03c1\x03c4", L"\x03b3\x03c1\x03b1\x03c6\x03b9\x03ba", L"graphics", NULL };    /* κάρτ, καρτ, γραφικ */
    static const wchar_t *const wPump[] = { L"pump", L"\x03b1\x03bd\x03c4\x03bb\x03af", L"\x03b1\x03bd\x03c4\x03bb\x03b9", NULL };                                                  /* αντλί, αντλι */
    static const wchar_t *const wProf[] = { L"profile", L"\x03c0\x03c1\x03bf\x03c6\x03af\x03bb", L"\x03c0\x03c1\x03bf\x03c6\x03b9\x03bb", NULL };                                   /* προφίλ */
    static const wchar_t *const wUp[] = { L"increase", L"raise", L"more", L"up", L"\x03b1\x03cd\x03be", L"\x03b1\x03c5\x03be", L"\x03b1\x03bd\x03ad\x03b2", L"\x03b1\x03bd\x03b5\x03b2", NULL };   /* αύξ, αυξ, ανέβ, ανεβ */
    static const wchar_t *const wDown[] = { L"decrease", L"lower", L"less", L"down", L"\x03bc\x03b5\x03af\x03c9", L"\x03bc\x03b5\x03b9\x03c9", L"\x03ba\x03b1\x03c4\x03ad\x03b2", L"\x03ba\x03b1\x03c4\x03b5\x03b2", L"\x03bc\x03b5\x03af\x03bf\x03bd", NULL };
    if (wcschr(s, L'?') || wcschr(s, L';') || wcschr(s, L'\x037e') || wcslen(s) > 60) return 0;   /* 1.1.25, first: a question (Greek ';' too) or a long sentence goes to Gemini */
    static const wchar_t *const wAsk[] = { L"why", L"what", L"how", L"when", L"is", L"was", L"went", L"hotspot", L"temp", L"temps", L"temperature", L"\x00b0",
                                           L"\x03b3\x03b9\x03b1\x03c4\x03af", L"\x03b3\x03b9\x03b1\x03c4\x03b9", L"\x03c4\x03b9 ", L"\x03c0\x03ce\x03c2", L"\x03c0\x03c9\x03c2", L"\x03b8\x03b5\x03c1\x03bc", NULL };   /* γιατί, τι, πώς, θερμ */
    if (chatHas(s, wAsk) || wcschr(s, L'\x00b0')) return 0;   /* talks about a reading or asks something: Gemini */
    const wchar_t *d = s; int num = -1, sign = 0;
    for (; *d; d++) if (*d >= L'0' && *d <= L'9') { if (d > s && (d[-1] == L'-' || d[-1] == L'\x2212')) sign = -1; else if (d > s && d[-1] == L'+') sign = 1; num = _wtoi(d); break; }
    if (num < 0) return 0;
    for (const wchar_t *e = d; *e; e++) if (*e >= L'0' && *e <= L'9' && e > d && !(e[-1] >= L'0' && e[-1] <= L'9')) return 0;   /* two numbers: Gemini */
    memset(a, 0, sizeof *a);
    if (chatHas(s, wProf)) { a->kind = CA_GPU; a->slot = num; return 1; }
    int tgt = chatHas(s, wFront) ? CT_FRONT : chatHas(s, wTop) ? CT_TOP : chatHas(s, wPump) ? CT_PUMP : chatHas(s, wGpu) ? CT_GPU : -1;
    if (tgt < 0) return 0;
    if (!sign) sign = chatHas(s, wDown) ? -1 : chatHas(s, wUp) ? 1 : 0;
    if (!sign) return 0;                                 /* no direction: Gemini */
    a->kind = CA_SHIFT; a->tgt = tgt; a->delta = sign * num;
    return 1;
}

/* ---------------------------------------------------------------- JSON (just enough for Gemini's answers) */
typedef struct JNode { int type; wchar_t *key, *str; double num; struct JNode *kid, *next; } JNode;   /* type: 0 null 1 bool 2 num 3 str 4 arr 5 obj */
typedef struct { const wchar_t *p; JNode *pool; int used, cap; } JP;
static JNode *jnew(JP *j) { if (j->used >= j->cap) return NULL; JNode *n = &j->pool[j->used++]; memset(n, 0, sizeof *n); return n; }
static void jws(JP *j) { while (*j->p == L' ' || *j->p == L'\t' || *j->p == L'\r' || *j->p == L'\n') j->p++; }
static wchar_t *jstr(JP *j)
{
    if (*j->p != L'"') return NULL;
    const wchar_t *q = ++j->p;
    size_t cap = 16; for (const wchar_t *r = q; *r && *r != L'"'; r++) { cap++; if (*r == L'\\' && r[1]) r++; }
    wchar_t *o = malloc(cap * sizeof *o), *w = o;
    if (!o) return NULL;
    while (*j->p && *j->p != L'"') {
        wchar_t c = *j->p++;
        if (c == L'\\' && *j->p) {
            c = *j->p++;
            if (c == L'n') c = L'\n'; else if (c == L't') c = L'\t'; else if (c == L'r') c = L'\r'; else if (c == L'b' || c == L'f') c = L' ';
            else if (c == L'u') { wchar_t h[5] = { 0 }; for (int i = 0; i < 4 && *j->p; i++) h[i] = *j->p++; c = (wchar_t)wcstoul(h, NULL, 16); }
        }
        if ((size_t)(w - o) < cap - 1) *w++ = c;
    }
    *w = 0;
    if (*j->p == L'"') j->p++;
    return o;
}
static JNode *jval(JP *j, int depth)
{
    jws(j);
    if (depth > 40) return NULL;
    JNode *n = jnew(j);
    if (!n) return NULL;
    wchar_t c = *j->p;
    if (c == L'{' || c == L'[') {
        n->type = c == L'{' ? 5 : 4;
        j->p++;
        JNode **tail = &n->kid;
        for (;;) {
            jws(j);
            if (*j->p == (n->type == 5 ? L'}' : L']')) { j->p++; break; }
            wchar_t *key = NULL;
            if (n->type == 5) { key = jstr(j); jws(j); if (*j->p != L':') { free(key); return n; } j->p++; }
            JNode *v = jval(j, depth + 1);
            if (!v) { free(key); return n; }
            v->key = key; *tail = v; tail = &v->next;
            jws(j);
            if (*j->p == L',') j->p++;
            else if (*j->p != (n->type == 5 ? L'}' : L']')) return n;
        }
    } else if (c == L'"') { n->type = 3; n->str = jstr(j); }
    else if (c == L't' || c == L'f') { n->type = 1; n->num = c == L't'; while (iswalpha(*j->p)) j->p++; }
    else if (c == L'n') { n->type = 0; while (iswalpha(*j->p)) j->p++; }
    else { n->type = 2; wchar_t *e; n->num = wcstod(j->p, &e); if (e == j->p) return NULL; j->p = e; }
    return n;
}
static JNode *jget(const JNode *o, const wchar_t *key) { if (!o || o->type != 5) return NULL; for (JNode *k = o->kid; k; k = k->next) if (k->key && !lstrcmpW(k->key, key)) return k; return NULL; }
static JNode *jidx(const JNode *a, int i) { if (!a || a->type != 4) return NULL; for (JNode *k = a->kid; k; k = k->next) if (!i--) return k; return NULL; }
static void jfree(JP *j) { for (int i = 0; i < j->used; i++) { free(j->pool[i].key); free(j->pool[i].str); } free(j->pool); }

/* JSON out: wide text escaped into a growing buffer */
typedef struct { wchar_t *b; size_t n, cap; } WB;
static void wbAdd(WB *w, const wchar_t *s)
{
    size_t l = wcslen(s);
    if (w->n + l + 1 > w->cap) { size_t nc = (w->cap + l + 1) * 2; wchar_t *nb = realloc(w->b, nc * sizeof *nb); if (!nb) return; w->b = nb; w->cap = nc; }
    memcpy(w->b + w->n, s, l * sizeof *s); w->n += l; w->b[w->n] = 0;
}
static void wbStr(WB *w, const wchar_t *s)                /* a JSON string */
{
    wbAdd(w, L"\"");
    wchar_t t[8];
    for (; *s; s++) {
        if (*s == L'"') wbAdd(w, L"\\\""); else if (*s == L'\\') wbAdd(w, L"\\\\"); else if (*s == L'\n') wbAdd(w, L"\\n");
        else if (*s < 0x20) { swprintf(t, 8, L"\\u%04x", (unsigned)*s); wbAdd(w, t); }
        else { t[0] = *s; t[1] = 0; wbAdd(w, t); }
    }
    wbAdd(w, L"\"");
}
static void wbf(WB *w, const wchar_t *fmt, ...) { wchar_t t[600]; va_list a; va_start(a, fmt); StringCchVPrintfW(t, 600, fmt, a); va_end(a); wbAdd(w, t); }

/* ---------------------------------------------------------------- what Gemini is told */
static void chatState(WB *w)
{
    const FanView *fv = fanView();
    wbAdd(w, L"Current state of this PC (from Flux):\n");
    for (int t = 0; t < CT_N; t++) {
        int aio, lo, tmin, tmax;
        const Curve *c = chatCurve(t, &aio, &lo, &tmin, &tmax);
        if (!c) continue;
        wchar_t src[48] = L"liquid";
        if (!aio) fanSourceText(fv, t == CT_FRONT ? &g_fcfg.c[FT_CPU] : t == CT_TOP ? &g_fcfg.c[FT_CHASSIS] : &g_fcfg.c[FT_GPU], src);
        else if (curProf()->sensor) lstrcpyW(src, L"CPU");
        wbf(w, L"- %hs curve (%ls; follows %ls; safe minimum %d%%, range %d-%d C):", kChatTgtId[t], kChatTgt[t], src, lo, tmin, tmax);
        for (int i = 0; i < c->n; i++) wbf(w, L" %dC=%d%%", c->x[i], c->y[i]);
        wbAdd(w, L"\n");
    }
    static const struct { int s; const wchar_t *n; } rd[] = { { FSRC_CPU, L"CPU" }, { FSRC_GEDGE, L"GPU" }, { FSRC_GHOT, L"GPU hotspot" }, { FSRC_COOL, L"liquid" }, { FSRC_MB, L"motherboard" } };
    wbAdd(w, L"- Temperatures now:");
    for (int i = 0; i < 5; i++) if (fv->ok && fv->srcShow[rd[i].s] && !isnan(fv->src[rd[i].s])) wbf(w, L" %ls %.0fC,", rd[i].n, fv->src[rd[i].s]);
    for (int i = 0; i < fv->nssd && i < FAN_MAXSSD; i++) if (fv->srcShow[FSRC_SSD0 + i] && !isnan(fv->src[FSRC_SSD0 + i])) wbf(w, L" %ls %.0fC,", fv->srcName[FSRC_SSD0 + i], fv->src[FSRC_SSD0 + i]);
    wbAdd(w, L"\n- Fan speeds now:");
    for (int t = 0; t < FAN_NT; t++) if (fv->ok && fv->canCtl[t]) wbf(w, L" %ls %d%%,", g_fcfg.c[t].name, fv->outPct[t]);
    if (fv->nvmeBoost) wbf(w, L" (front fans +%d%% NVMe boost on)", fv->nvmeBoost);
    wbAdd(w, L"\n");
    const GtView *gv = gtView();
    if (gv->ok && gv->cur.ok) {
        wchar_t s[96];
        gtSummary(&gv->applied, s, 96);
        wbf(w, L"- GPU tuning applied now: %ls. Saved GPU profiles:", gv->armed ? s : L"none (stock)");
        for (int i = 0; i < GT_SLOTS; i++) if (gv->prof.slots[i].mask) { gtSummary(&gv->prof.slots[i], s, 96); wbf(w, L" [%d] %ls;", i + 1, s); }
        wbAdd(w, L"\n");
    }
    wbAdd(w, L"- Flux's log, newest last:\n");
    int shown = 0;
    for (int k = g_logCount < 30 ? g_logCount : 30; k > 0 && shown < 30; k--) {
        int i = (g_logHead - k + LOG_N) % LOG_N;
        wbf(w, L"  %02d/%02d %02d:%02d %ls %ls\n", g_log[i].t.wDay, g_log[i].t.wMonth, g_log[i].t.wHour, g_log[i].t.wMinute,
            g_log[i].lvl == LG_ERR ? L"ERROR" : g_log[i].lvl == LG_WARN ? L"WARN" : L"info", g_log[i].s);
        shown++;
    }
}
static wchar_t *chatBody(void)
{
    WB w = { 0 };
    wbAdd(&w, L"{\"systemInstruction\":{\"parts\":[{\"text\":");
    WB sys = { 0 };
    wbAdd(&sys, L"You are the assistant inside Flux, a Windows app that runs this PC's fans, AIO cooler pump and Radeon GPU tuning. "
                L"Reply in the language the user writes in (Greek or English), short and plain. "
                L"To change something, call a function; Flux shows the user a preview and they press Apply, so never claim a change is done. "
                L"The user can type \"undo\" to take back the last applied change; Flux handles that itself. Only change what was asked. If the request is unclear (which fans? how much?), ask one short question instead of calling a function. "
                L"Targets: front = front/radiator fans, top = top exhaust fans, gpu = graphics card fans, pump = AIO pump. "
                L"You cannot change voltages, undervolt, power limits or clocks; you may explain and suggest, and the user changes them on the GPU tab. "
                L"Curves are temperature (C) -> speed (%); Flux clamps every value to safe limits and moves at most 15% per point at a time. "
                L"For questions, use the state and the log below.\n\n");
    chatState(&sys);
    wbStr(&w, sys.b ? sys.b : L"");
    free(sys.b);
    wbAdd(&w, L"}]},\"contents\":[");
    int first = 1, from = g_chatN > 10 ? g_chatN - 10 : 0;
    for (int i = from; i < g_chatN; i++) {
        const ChatMsg *m = &g_chat[i];
        if (m->who == CM_WAIT || m->who == CM_ERR) continue;
        if (first && m->who != CM_USER) continue;        /* Gemini wants the conversation to start with the user */
        wchar_t act[600] = L"";
        if (m->who == CM_ACT) {
            lstrcpyW(act, L"(Proposed to the user: ");
            for (int k = 0; k < m->nact; k++) { wchar_t t[300]; chatActText(&m->act[k], t, 300); StringCchCatW(act, 600, t); StringCchCatW(act, 600, L"; "); }
            StringCchCatW(act, 600, m->state == 1 ? L"they applied it)" : m->state == 2 ? L"they cancelled it)" : m->state == 3 ? L"they applied it, then undid it)" : L"not answered yet)");
        }
        wbAdd(&w, first ? L"{\"role\":" : L",{\"role\":");
        first = 0;
        wbAdd(&w, m->who == CM_USER ? L"\"user\"" : L"\"model\"");
        wbAdd(&w, L",\"parts\":[{\"text\":");
        wbStr(&w, m->who == CM_ACT ? act : m->s);
        wbAdd(&w, L"}]}");
    }
    wbAdd(&w, L"],\"tools\":[{\"functionDeclarations\":["
              L"{\"name\":\"shift_curve\",\"description\":\"Move every point of one curve up or down by the same percent.\",\"parameters\":{\"type\":\"object\",\"properties\":"
              L"{\"target\":{\"type\":\"string\",\"enum\":[\"front\",\"top\",\"gpu\",\"pump\"]},\"delta\":{\"type\":\"integer\",\"description\":\"percent, -15 to 15\"}},\"required\":[\"target\",\"delta\"]}},"
              L"{\"name\":\"set_curve\",\"description\":\"Replace one curve with these points (temperature ascending).\",\"parameters\":{\"type\":\"object\",\"properties\":"
              L"{\"target\":{\"type\":\"string\",\"enum\":[\"front\",\"top\",\"gpu\",\"pump\"]},\"points\":{\"type\":\"array\",\"items\":{\"type\":\"object\",\"properties\":"
              L"{\"temp\":{\"type\":\"integer\"},\"speed\":{\"type\":\"integer\"}},\"required\":[\"temp\",\"speed\"]}}},\"required\":[\"target\",\"points\"]}},"
              L"{\"name\":\"apply_gpu_profile\",\"description\":\"Apply one of the saved GPU tuning profiles.\",\"parameters\":{\"type\":\"object\",\"properties\":"
              L"{\"slot\":{\"type\":\"integer\",\"description\":\"1 to 5\"}},\"required\":[\"slot\"]}}"
              L"]}],\"generationConfig\":{\"temperature\":0.2,\"maxOutputTokens\":1024}}");
    return w.b;
}

/* ---------------------------------------------------------------- the request, on its own thread */
static int chatTgtOf(const wchar_t *s) { if (!s) return -1; for (int i = 0; i < CT_N; i++) { wchar_t t[8]; MultiByteToWideChar(CP_UTF8, 0, kChatTgtId[i], -1, t, 8); if (!lstrcmpiW(s, t)) return i; } return -1; }
static void chatParse(ChatRes *r, const wchar_t *body)
{
    JP j = { body, calloc(8192, sizeof(JNode)), 0, 8192 };
    if (!j.pool) { lstrcpyW(r->err, L"Out of memory"); return; }
    JNode *root = jval(&j, 0);
    JNode *e = jget(root, L"error");
    if (e) {
        JNode *m = jget(e, L"message"), *st = jget(e, L"status");
        swprintf(r->err, 240, L"%ls", m && m->str ? m->str : st && st->str ? st->str : L"Gemini said no");
    }
    JNode *um = jget(root, L"usageMetadata"), *tt = jget(um, L"totalTokenCount");
    if (tt) r->tokens = (int)tt->num;
    JNode *parts = jget(jget(jidx(jget(root, L"candidates"), 0), L"content"), L"parts");
    WB tx = { 0 };
    for (JNode *p = parts ? parts->kid : NULL; p; p = p->next) {
        JNode *t = jget(p, L"text"), *fc = jget(p, L"functionCall");
        JNode *th = jget(p, L"thought");                /* 1.1.25: "thought": false is an ordinary answer part */
        if (t && t->str && !(th && th->num)) wbAdd(&tx, t->str);
        if (!fc || r->nact >= CHAT_MAXACT) continue;
        JNode *nm = jget(fc, L"name"), *ar = jget(fc, L"args");
        if (!nm || !nm->str) continue;
        ChatAct *a = &r->act[r->nact];
        memset(a, 0, sizeof *a);
        if (!lstrcmpW(nm->str, L"shift_curve")) {
            JNode *tg = jget(ar, L"target"), *d = jget(ar, L"delta");
            a->kind = CA_SHIFT; a->tgt = chatTgtOf(tg ? tg->str : NULL); a->delta = d ? (int)d->num : 0;
            if (a->tgt >= 0) r->nact++;
        } else if (!lstrcmpW(nm->str, L"set_curve")) {
            JNode *tg = jget(ar, L"target"), *pts = jget(ar, L"points");
            a->kind = CA_SET; a->tgt = chatTgtOf(tg ? tg->str : NULL);
            for (JNode *q = pts ? pts->kid : NULL; q && a->cv.n < LK_MAXPTS; q = q->next) {
                JNode *tm = jget(q, L"temp"), *sp = jget(q, L"speed");
                if (!tm || !sp) continue;
                a->cv.x[a->cv.n] = (unsigned char)clampi((int)tm->num, 0, 125); a->cv.y[a->cv.n] = (unsigned char)clampi((int)sp->num, 0, 100); a->cv.n++;
            }
            if (a->tgt >= 0) r->nact++;
        } else if (!lstrcmpW(nm->str, L"apply_gpu_profile")) {
            JNode *sl = jget(ar, L"slot");
            a->kind = CA_GPU; a->slot = sl ? (int)sl->num : 0;
            r->nact++;
        }
    }
    r->text = tx.b;
    jfree(&j);
}
static DWORD WINAPI chatThread(LPVOID p)
{
    wchar_t *body = p;
    ChatRes *r = calloc(1, sizeof *r);
    if (!r) { free(body); InterlockedExchange(&g_chatBusy, 0); return 0; }
    wchar_t key[256], model[64] = CHAT_MODEL, path[160];
    {
        HKEY k; DWORD ty, sz = sizeof model - sizeof(wchar_t);   /* 1.1.25: room for a NUL the registry may not store */
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"ChatModel", NULL, &ty, (BYTE *)model, &sz) != ERROR_SUCCESS || ty != REG_SZ) lstrcpyW(model, CHAT_MODEL);
            else model[sz / sizeof(wchar_t)] = 0;
            RegCloseKey(k);
        }
        if (!model[0]) lstrcpyW(model, CHAT_MODEL);
        for (wchar_t *c = model; *c; c++) if (!iswalnum(*c) && *c != L'-' && *c != L'.' && *c != L'_') { lstrcpyW(model, CHAT_MODEL); break; }
    }
    swprintf(path, 160, L"/v1beta/models/%ls:generateContent", model);
    int kn = chatKeyGet(key, 256);
    int u8n = WideCharToMultiByte(CP_UTF8, 0, body, -1, NULL, 0, NULL, NULL);
    char *u8 = u8n > 0 ? malloc((size_t)u8n) : NULL;
    if (u8) WideCharToMultiByte(CP_UTF8, 0, body, -1, u8, u8n, NULL, NULL);
    free(body);
    char *resp = NULL; DWORD rn = 0, rcap = 0;
    if (!kn) lstrcpyW(r->err, L"No Gemini key yet: set it on the right");
    else if (!u8) lstrcpyW(r->err, L"Out of memory");
    else {
        HINTERNET s = WinHttpOpen(L"Flux", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (s) WinHttpSetTimeouts(s, 10000, 10000, 10000, 20000);   /* resolve, connect, send: 10 s; the answer: 20 s */
        HINTERNET c = s ? WinHttpConnect(s, CHAT_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0) : NULL;
        HINTERNET q = c ? WinHttpOpenRequest(c, L"POST", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
        wchar_t hdr[400];
        swprintf(hdr, 400, L"Content-Type: application/json\r\nx-goog-api-key: %ls\r\n", key);
        BOOL ok = q && WinHttpSendRequest(q, hdr, (DWORD)-1L, u8, (DWORD)(u8n - 1), (DWORD)(u8n - 1), 0) && WinHttpReceiveResponse(q, NULL);
        SecureZeroMemory(hdr, sizeof hdr);
        if (ok) {
            DWORD code = 0, cs = sizeof code;
            WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &cs, WINHTTP_NO_HEADER_INDEX);
            r->http = (int)code;
            for (;;) {
                DWORD av = 0, got = 0;
                if (!WinHttpQueryDataAvailable(q, &av) || !av) break;
                if (rn + av + 1 > rcap) { DWORD nc = (rn + av + 1) * 2; if (nc > 4 * 1024 * 1024) break; char *nb = realloc(resp, nc); if (!nb) break; resp = nb; rcap = nc; }
                if (!WinHttpReadData(q, resp + rn, av, &got) || !got) break;
                rn += got;
            }
            if (resp) resp[rn] = 0;
        } else swprintf(r->err, 240, L"Couldn't reach Gemini (error %lu): check the internet connection", GetLastError());
        if (q) WinHttpCloseHandle(q);
        if (c) WinHttpCloseHandle(c);
        if (s) WinHttpCloseHandle(s);
    }
    SecureZeroMemory(key, sizeof key);
    free(u8);
    if (resp) {
        int wn = MultiByteToWideChar(CP_UTF8, 0, resp, -1, NULL, 0);
        wchar_t *wr = wn > 0 ? malloc((size_t)wn * sizeof *wr) : NULL;
        if (wr) { MultiByteToWideChar(CP_UTF8, 0, resp, -1, wr, wn); chatParse(r, wr); free(wr); }
        free(resp);
    }
    if (!PostMessageW(g_hwnd, WM_X_CHAT, 0, (LPARAM)r)) { free(r->text); free(r); InterlockedExchange(&g_chatBusy, 0); }
    return 0;
}
static void chatResult(ChatRes *r)                        /* on the UI thread */
{
    InterlockedExchange(&g_chatBusy, 0);
    chatDropWait();
    int req, tok, hit;
    chatUse(&req, &tok, &hit);
    if (r->http == 200) { regSet(L"ChatReq", (DWORD)(req + 1)); regSet(L"ChatTok", (DWORD)(tok + r->tokens)); }   /* 1.1.25: only answered requests count */
    if (r->http == 429) {
        regSet(L"ChatHit", 1);
        chatAdd(CM_ERR, L"Today's free Gemini limit is used up. Quick commands (like \"top fans +2\") still work.");
    } else if (r->err[0] && !r->nact && !r->text) {
        wchar_t m[320];
        if (r->http == 401 && wcsstr(r->err, L"ACCESS_TOKEN_TYPE")) swprintf(m, 320, L"Gemini didn't accept the key (401): %ls. New \"AQ.\" keys can take a few minutes to start working; if it stays, make a new key in AI Studio.", r->err);
        else if (r->http == 400 || r->http == 401 || r->http == 403) swprintf(m, 320, L"Gemini refused the request (%d): %ls. Check the key.", r->http, r->err);
        else if (r->http) swprintf(m, 320, L"Gemini: %ls (%d)", r->err, r->http);
        else lstrcpynW(m, r->err, 320);
        chatAdd(CM_ERR, m);
    } else {
        if (r->text && r->text[0]) chatAdd(CM_FLUX, r->text);
        ChatAct ok[CHAT_MAXACT]; int nok = 0;
        wchar_t why[160];
        for (int i = 0; i < r->nact; i++) {               /* clamped and checked before anything is shown; problems first, */
            ChatAct a = r->act[i];                       /* so the preview with its buttons is the last message */
            int dup = 0;                                 /* 1.1.25: one change per fan (and one GPU profile) per proposal: two moves */
            for (int k = 0; k < nok; k++)                /* on one curve would add up past the 15% limit */
                if ((a.kind == CA_GPU) == (ok[k].kind == CA_GPU) && (a.kind == CA_GPU || a.tgt == ok[k].tgt)) dup = 1;
            if (dup) continue;
            if (chatResolve(&a, why, 160)) ok[nok++] = a;
            else chatAdd(CM_ERR, why);
        }
        if (nok) { ChatMsg *m = chatAdd(CM_ACT, L""); memcpy(m->act, ok, (size_t)nok * sizeof *ok); m->nact = nok; }
        else if (!r->nact && (!r->text || !r->text[0])) chatAdd(CM_ERR, L"Gemini gave no answer. Try saying it another way.");
    }
    free(r->text);
    free(r);
    redraw();
}
static void chatSend(void)
{
    if (!g_chatEdit) return;
    wchar_t in[600];
    GetWindowTextW(g_chatEdit, in, 600);
    wchar_t *s = in; while (*s == L' ') s++;
    if (!*s || g_chatBusy) return;
    SetWindowTextW(g_chatEdit, L"");
    int undo = chatIsUndo(s), pending = 0;
    for (int i = 0; i < g_chatN; i++) if (g_chat[i].who == CM_ACT && !g_chat[i].state) { g_chat[i].state = 2; pending = 1; }   /* a new request: an older preview lapses */
    chatAdd(CM_USER, s);
    if (undo) {                                          /* 1.1.26: undo, here in C. 1.1.27: with a preview still waiting, */
        if (pending) chatAdd(CM_FLUX, L"Cancelled: nothing was changed.");   /* undo / άκυρο just cancels it */
        else if (!chatUndo()) chatAdd(CM_ERR, L"Nothing to undo.");
        redraw();
        return;
    }
    ChatAct a;
    if (chatQuick(s, &a)) {                              /* quick command: no Gemini */
        wchar_t why[160];
        if (chatResolve(&a, why, 160)) { ChatMsg *m = chatAdd(CM_ACT, L""); m->act[0] = a; m->nact = 1; }
        else chatAdd(CM_ERR, why);
        redraw();
        return;
    }
    int hit; chatUse(NULL, NULL, &hit);
    if (!chatHasKey()) { chatAdd(CM_ERR, L"For questions and free-form requests Flux needs your free Gemini key: press \"Set key\" on the right. Quick commands (\"top fans +2\", \"profile 2\") work without it."); redraw(); return; }
    if (hit) { chatAdd(CM_ERR, L"Today's free Gemini limit is used up (see the reset time on the right). Quick commands still work."); redraw(); return; }
    wchar_t *body = chatBody();
    if (!body) return;
    InterlockedExchange(&g_chatBusy, 1);
    chatAdd(CM_WAIT, L"Thinking\x2026");
    HANDLE t = CreateThread(NULL, 0, chatThread, body, 0, NULL);
    if (t) CloseHandle(t); else { free(body); InterlockedExchange(&g_chatBusy, 0); chatDropWait(); chatAdd(CM_ERR, L"Couldn't start the request"); }
    redraw();
}

/* ---------------------------------------------------------------- the page */
#define CH_PANEL 290
static float chatInputY(void) { return g_winH - 46 - 58; }
static void chatRects(float *tx, float *tw, float *px)
{
    float full = RCOL + COLW - LCOL;
    *tx = LCOL; *tw = full - CH_PANEL - 18; *px = LCOL + *tw + 18;
}
static void paintChat(void)
{
    float tx, tw, px;
    chatRects(&tx, &tw, &px);
    sectionTitleSub(L"Chat", L"tell Flux what to change, or ask why", tx, SEC_Y);
    float top = G_Y, iy = chatInputY(), bottom = iy - 12;
    fillRR(tx, top, tw, bottom - top, 12, T.group);
    /* the transcript, newest at the bottom */
    float y = bottom - 12, inner = tw - 32;
    for (int i = g_chatN - 1; i >= 0 && y > top + 16; i--) {
        ChatMsg *m = &g_chat[i];
        if (m->who == CM_ACT) {
            /* 1.1.26: per change a title ("Top fans +2%") and two lines: Was / Is (or Will be before Apply) */
            wchar_t ti[CHAT_MAXACT][160], was[CHAT_MAXACT][300], is[CHAT_MAXACT][300];
            int lw[CHAT_MAXACT], li[CHAT_MAXACT];
            float lab = 64, h = 40 + (m->state == 0 || m->state == 1 ? 40 : 0);
            for (int k = 0; k < m->nact; k++) {
                const ChatAct *a = &m->act[k];
                if (a->kind == CA_GPU) swprintf(ti[k], 160, L"GPU profile %d", a->slot);
                else swprintf(ti[k], 160, a->kind == CA_SHIFT ? L"%ls %+d%%" : L"%ls, new curve", kChatTgt[a->tgt], a->delta);
                chatWasIs(m, k, was[k], is[k], 300);
                lw[k] = (int)(textW(was[k], 12, 0) / (inner - 40 - lab)) + 1;
                li[k] = (int)(textW(is[k], 12, 0) / (inner - 40 - lab)) + 1;
                h += 22 + (lw[k] + li[k]) * 18 + 8;
            }
            if (y - h < top + 12) break;
            y -= h;
            fillRR(tx + 16, y, inner, h - 8, 10, T.track);
            text(m->state == 1 ? L"Applied" : m->state == 2 ? L"Cancelled" : m->state == 3 ? L"Undone" : L"Flux will change:", tx + 30, y + 8, inner - 28, 20, 12, 1,
                 m->state == 1 ? C_GREEN : m->state == 0 ? T.text : T.faint, 0);
            float ly = y + 34;
            int dim = m->state == 2 || m->state == 3;
            for (int k = 0; k < m->nact; k++) {
                text(ti[k], tx + 30, ly, inner - 40, 20, 12, 1, dim ? T.faint : T.text, 0);
                ly += 22;
                text(L"Was:", tx + 30, ly, lab, 18, 12, 0, T.faint, 0);
                textWrap(was[k], tx + 30 + lab, ly, inner - 40 - lab, lw[k] * 18 + 2, 12, T.faint);
                ly += lw[k] * 18;
                text(m->state == 0 || m->state == 2 ? L"Will be:" : m->state == 3 ? L"Had set:" : L"Is:", tx + 30, ly, lab, 18, 12, m->state == 1, m->state == 1 ? C_GREEN : T.faint, 0);
                textWrap(is[k], tx + 30 + lab, ly, inner - 40 - lab, li[k] * 18 + 2, 12, dim ? T.faint : T.text);
                ly += li[k] * 18 + 8;
            }
            if (m->state == 0 && i == g_chatN - 1) {    /* only the newest preview can be applied */
                button(H_CHATAPPLY, tx + 30, ly + 2, 92, 30, L"Apply");
                button(H_CHATCANCEL, tx + 130, ly + 2, 92, 30, L"Cancel");
            } else if (m->state == 1) {                  /* 1.1.26: any applied change can be undone from its card */
                int newest = 1;
                for (int k = i + 1; k < g_chatN; k++) if (g_chat[k].who == CM_ACT && g_chat[k].state == 1) newest = 0;
                if (newest) button(H_CHATUNDO, tx + 30, ly + 2, 92, 30, L"Undo");
                else text(L"Type \"undo\" to go back step by step", tx + 30, ly + 2, inner - 40, 30, 11, 0, T.faint, 0);
            }
            continue;
        }
        float size = 12.5f, w = inner * 0.78f;
        int l = (int)(textW(m->s, size, 0) / (w - 24)) + 1;
        for (const wchar_t *c = m->s; *c; c++) if (*c == L'\n') l++;
        float h = l * 19 + 18;
        if (y - h < top + 12) break;
        y -= h;
        int me = m->who == CM_USER;
        float bx = me ? tx + 16 + inner - w : tx + 16;
        float textWdt = textW(m->s, size, 0) + 26;
        if (me && l == 1 && textWdt < w) { bx = tx + 16 + inner - textWdt; w = textWdt; }
        fillRR(bx, y, w, h - 8, 10, me ? alpha(C_ACCENT(), 0x38) : m->who == CM_ERR ? alpha(C_AMBER, 0x22) : T.track);
        textWrap(m->s, bx + 12, y + 5, w - 24, h - 12, size, m->who == CM_ERR ? C_AMBER : m->who == CM_WAIT ? T.faint : T.text);
    }
    if (!g_chatN) {
        textWrap(L"Try: \"top fans +2\", \"\x03bc\x03c0\x03c1\x03bf\x03c3\x03c4\x03ac -3\", \"profile 2\", or ask \"why did my drive get hot yesterday?\". "
                 L"Every change is shown first (was / will be) and waits for Apply; \"undo\" takes the last one back.", tx + 24, top + 20, tw - 48, 60, 12, T.faint);
    }
    /* the input */
    fillRR(tx, iy, tw - 104, 42, 10, T.track);
    button(H_CHATSEND, tx + tw - 94, iy, 94, 42, g_chatBusy ? L"\x2026" : L"Send");

    /* the panel: today's use, the key */
    float py = top;
    int req, tok, hit;
    chatUse(&req, &tok, &hit);
    ULONGLONG rz; chatPtDay(&rz);
    SYSTEMTIME ru = stOf(rz), rl;
    SystemTimeToTzSpecificLocalTime(NULL, &ru, &rl);
    SYSTEMTIME nu; GetSystemTime(&nu);
    ULONGLONG left = rz > ftOf(&nu) ? (rz - ftOf(&nu)) / 600000000ULL : 0;   /* minutes */
    float ph = 252 + (g_chatKeyOpen ? 44 : 0);
    fillRR(px, py, CH_PANEL, ph, 12, T.group);
    text(L"Gemini today", px + 16, py + 12, CH_PANEL - 32, 20, 12, 1, T.text, 0);
    wchar_t b[120];
    swprintf(b, 120, L"%d", req);
    text(b, px + 16, py + 36, 90, 40, 28, 1, hit ? C_AMBER : T.text, 0);
    text(req == 1 ? L"request" : L"requests", px + 16 + textW(b, 28, 1) + 8, py + 50, 120, 20, 12, 0, T.sub, 0);
    swprintf(b, 120, tok >= 1000 ? L"%.1fk tokens" : L"%.0f tokens", tok >= 1000 ? tok / 1000.0 : (double)tok);
    text(b, px + 16, py + 80, CH_PANEL - 32, 18, 11.5f, 0, T.sub, 0);
    swprintf(b, 120, hit ? L"Limit reached \x00B7 back at %02d:%02d" : L"Resets at %02d:%02d (in %llu h %02llu min)", rl.wHour, rl.wMinute, left / 60, left % 60);
    text(b, px + 16, py + 100, CH_PANEL - 32, 18, 11.5f, 0, hit ? C_AMBER : T.sub, 0);
    textWrap(L"Google doesn't report what's left: Flux counts what it sent. Your exact free limit is in Google AI Studio.", px + 16, py + 122, CH_PANEL - 32, 50, 10.5f, T.faint);
    line(px + 16, py + 178, px + CH_PANEL - 16, py + 178, 1, T.line);
    int hk = chatHasKey();
    text(hk ? L"Key: set \x2713" : L"Key: not set", px + 16, py + 188, 150, 30, 12, 0, hk ? C_GREEN : C_AMBER, 0);
    button(H_CHATKEY, px + CH_PANEL - 16 - 96, py + 188, 96, 30, g_chatKeyOpen ? L"Close" : hk ? L"Change key" : L"Set key");
    if (g_chatKeyOpen) {
        fillRR(px + 16, py + 226, CH_PANEL - 32 - 70, 32, 8, T.track);
        button(H_CHATKEYSAVE, px + CH_PANEL - 16 - 62, py + 226, 62, 32, L"Save");
    }
    float ky = py + ph - 30;
    text(L"aistudio.google.com \x2192 Get API key (free)", px + 16, ky - 4, CH_PANEL - 32, 18, 10.5f, 0, T.faint, 0);
    float cy = py + ph + 14;
    fillRR(px, cy, CH_PANEL, 140, 12, T.group);
    textWrap(L"Sends the temperatures, the fan curves, the GPU profiles and Flux's recent log lines to Google with each question (not quick commands). "
             L"On the free tier Google may use them to improve its models.", px + 16, cy + 12, CH_PANEL - 32, 86, 10.5f, T.faint);
    button(H_CHATCLEAR, px + 16, cy + 100, 110, 28, L"Clear chat");
}
/* the two edit boxes: made while the Chat tab shows, placed over the boxes drawn above */
static LRESULT CALLBACK ChatEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    int key = h == g_chatKeyEdit;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { PostMessageW(g_hwnd, WM_X_CHAT, key ? 2 : 1, 0); return 0; }
    if (msg == WM_CHAR && (wp == L'\r' || wp == L'\n')) return 0;
    return CallWindowProcW(key ? g_chatKeyOld : g_chatEditOld, h, msg, wp, lp);
}
static void chatSync(void)
{
    int shown = g_hwnd && IsWindowVisible(g_hwnd) && g_tab == 8;
    float tx, tw, px;
    chatRects(&tx, &tw, &px);
    int eh = (int)(13 * S * 1.45f + 0.5f);
    HFONT f = uiFont((int)(13.5f * S + 0.5f), FW_NORMAL);
    if (shown && !g_chatEdit) {
        g_chatEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, g_hwnd, (HMENU)(INT_PTR)CHAT_ID_INPUT, g_inst, NULL);
        if (g_chatEdit) { SendMessageW(g_chatEdit, EM_SETLIMITTEXT, 500, 0); g_chatEditOld = (WNDPROC)SetWindowLongPtrW(g_chatEdit, GWLP_WNDPROC, (LONG_PTR)ChatEditProc); }
    }
    if (g_chatEdit) {
        if (shown) {
            float iy = chatInputY();
            SendMessageW(g_chatEdit, WM_SETFONT, (WPARAM)f, 0);
            SetWindowPos(g_chatEdit, NULL, (int)((tx + 14) * S), (int)((iy + 21) * S) - eh / 2, (int)((tw - 104 - 28) * S), eh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else ShowWindow(g_chatEdit, SW_HIDE);
    }
    int keyShown = shown && g_chatKeyOpen;
    if (keyShown && !g_chatKeyEdit) {
        g_chatKeyEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_PASSWORD, 0, 0, 10, 10, g_hwnd, (HMENU)(INT_PTR)CHAT_ID_KEY, g_inst, NULL);
        if (g_chatKeyEdit) { SendMessageW(g_chatKeyEdit, EM_SETLIMITTEXT, 200, 0); g_chatKeyOld = (WNDPROC)SetWindowLongPtrW(g_chatKeyEdit, GWLP_WNDPROC, (LONG_PTR)ChatEditProc); }
    }
    if (g_chatKeyEdit) {
        if (keyShown) {
            SendMessageW(g_chatKeyEdit, WM_SETFONT, (WPARAM)f, 0);
            SetWindowPos(g_chatKeyEdit, NULL, (int)((px + 26) * S), (int)((G_Y + 242) * S) - eh / 2, (int)((CH_PANEL - 32 - 70 - 20) * S), eh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else { SetWindowTextW(g_chatKeyEdit, L""); ShowWindow(g_chatKeyEdit, SW_HIDE); }
    }
}
static void chatKeySave(void)
{
    if (!g_chatKeyEdit) return;
    wchar_t k[256];
    GetWindowTextW(g_chatKeyEdit, k, 256);
    wchar_t *s = k; while (*s == L' ') s++;
    for (wchar_t *e = s + lstrlenW(s); e > s && (e[-1] == L' ' || e[-1] == L'\r' || e[-1] == L'\n'); ) *--e = 0;
    int ok = lstrlenW(s) >= 20;                          /* 1.1.28: the new AI Studio keys ("AQ.Ab8R...") have a dot; older ones are "AIza..." */
    for (wchar_t *c = s; *c; c++) if (!(*c < 0x80 && (iswalnum(*c) || *c == L'-' || *c == L'_' || *c == L'.'))) ok = 0;   /* nothing that could break the header */
    if (*s && ok) { chatKeySet(s); logAdd(LG_INFO, L"Chat: Gemini key saved (kept encrypted for this Windows user)"); g_chatKeyOpen = 0; }
    else if (*s) chatAdd(CM_ERR, L"That doesn't look like a Gemini key (letters, digits, dots, - and _; at least 20).");
    SecureZeroMemory(k, sizeof k);
    SetWindowTextW(g_chatKeyEdit, L"");
    redraw();
}
static void chatClick(int h, int val)
{
    (void)val;
    switch (h) {
    case H_CHATSEND: chatSend(); break;
    case H_CHATAPPLY: if (g_chatN && g_chat[g_chatN - 1].who == CM_ACT && !g_chat[g_chatN - 1].state) chatApply(&g_chat[g_chatN - 1]); break;
    case H_CHATUNDO: if (!chatUndo()) chatAdd(CM_ERR, L"Nothing to undo."); redraw(); break;   /* 1.1.26 */
    case H_CHATCANCEL: if (g_chatN && g_chat[g_chatN - 1].who == CM_ACT && !g_chat[g_chatN - 1].state) { g_chat[g_chatN - 1].state = 2; redraw(); } break;
    case H_CHATKEY: g_chatKeyOpen = !g_chatKeyOpen; redraw(); if (g_chatKeyOpen && g_chatKeyEdit) SetFocus(g_chatKeyEdit); break;
    case H_CHATKEYSAVE: chatKeySave(); break;
    case H_CHATCLEAR: if (!g_chatBusy) { for (int i = 0; i < g_chatN; i++) chatFreeMsg(&g_chat[i]); g_chatN = 0; redraw(); } break;
    }
}
static void chatMsg(WPARAM wp, LPARAM lp)                 /* WM_X_CHAT */
{
    if (wp == 1) chatSend();
    else if (wp == 2) chatKeySave();
    else if (lp) chatResult((ChatRes *)lp);
}
