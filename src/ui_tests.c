/* ui_tests.c - the Tests tab: three recordings to compare.
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ Tests (2.9.98; three slots since 2.9.106)
 * Three recordings to compare, for any change worth judging (an undervolt, a fan curve, the fans' direction): Start, then
 * play. Every second every reading goes to a CSV in %LOCALAPPDATA%\Panel\tests; it stops by itself 20 s after the game
 * closes (or with Stop, or after 4 h). Each test keeps the GPU tuning and fan curve it ran with. The table shows, per
 * reading and test: the average under load (GPU load 90%+ in a game), the last 4 minutes under load (the steady state,
 * what to compare), and the highest; the best of the tests is green. */
enum { RC_CPU, RC_LIQ, RC_GEDGE, RC_GHOT, RC_GMEM, RC_GUSE, RC_GPWR, RC_GCLK, RC_MB, RC_SSD0, RC_SSD1, RC_SSD2, RC_SSD3,
       RC_FRONT, RC_FRONTP, RC_TOP, RC_TOPP, RC_GFAN, RC_GFANP, RC_PUMP, RC_PUMPP, RC_FPS, RC_N };
static const wchar_t *const kRcName[RC_N] = { L"CPU", L"Liquid", L"GPU", L"GPU hotspot", L"GPU memory", L"GPU load", L"GPU power",
    L"GPU clock", L"Motherboard", L"SSD 1", L"SSD 2", L"SSD 3", L"SSD 4", L"Front fans", L"Front fans %", L"Top fans", L"Top fans %",
    L"GPU fan", L"GPU fan %", L"Pump", L"Pump %", L"FPS" };
enum { RU_TEMP, RU_PCT, RU_W, RU_MHZ, RU_RPM, RU_FPS };
static const unsigned char kRcUnit[RC_N] = { RU_TEMP, RU_TEMP, RU_TEMP, RU_TEMP, RU_TEMP, RU_PCT, RU_W, RU_MHZ, RU_TEMP, RU_TEMP,
    RU_TEMP, RU_TEMP, RU_TEMP, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_RPM, RU_PCT, RU_FPS };
#define TEST_N 3
#define STEADY_N 240                                      /* the last 4 minutes under load */
typedef struct {
    unsigned ver;                                         /* 2 */
    int valid;
    SYSTEMTIME at;                                        /* when it started (local) */
    int secs, gameSecs, loadSecs;
    float first[RC_N], last[RC_N];                        /* the first and last reading of each value */
    float sumA[RC_N], maxA[RC_N]; int cntA[RC_N];         /* the whole test */
    float sumG[RC_N], maxG[RC_N]; int cntG[RC_N];         /* while a game ran */
    float sumL[RC_N], maxL[RC_N]; int cntL[RC_N];         /* under load: a game with the GPU at 90%+ */
    float steady[RC_N];                                   /* the average of the last STEADY_N seconds under load */
    wchar_t ssd[4][32];
    wchar_t setup[96];                                    /* the GPU tuning and GPU fan curve it ran with */
    wchar_t file[200];
} TestRes;
static TestRes g_tr[TEST_N];
static struct { int on, which, gameSeen; ULONGLONG at, noGameAt; HANDLE f; TestRes r; float ring[STEADY_N][RC_N]; int ringN, ringPos; } g_rec;

static void recRead(float *v, int *game)
{
    const FanView *fv = fanView();
    const OsdView *ov = osdView();
    for (int i = 0; i < RC_N; i++) v[i] = NAN;
    v[RC_CPU] = g_st.cpu;
    if (isnan(v[RC_CPU]) && fv->ok && fv->srcShow[FSRC_CPU]) v[RC_CPU] = fv->srcHold[FSRC_CPU];
    if (g_st.state == LK_OK) v[RC_LIQ] = isnan(g_st.liquidRaw) ? g_st.liquid : g_st.liquidRaw;   /* as the sensor reads it */
    if (fv->ok) {
        if (fv->srcShow[FSRC_GEDGE]) v[RC_GEDGE] = fv->srcHold[FSRC_GEDGE];
        if (fv->srcShow[FSRC_GHOT]) v[RC_GHOT] = fv->srcHold[FSRC_GHOT];
        if (fv->srcShow[FSRC_GMEM]) v[RC_GMEM] = fv->srcHold[FSRC_GMEM];
        if (fv->srcShow[FSRC_MB]) v[RC_MB] = fv->srcHold[FSRC_MB];
        for (int i = 0; i < 4 && i < fv->nssd; i++) if (fv->srcShow[FSRC_SSD0 + i]) v[RC_SSD0 + i] = fv->srcHold[FSRC_SSD0 + i];
        if (fv->gpuOk && fv->gRpm >= 0) v[RC_GFAN] = (float)fv->gRpm;
    }
    if (ov->ok && ov->gpuOk) {
        if (ov->gHas & GO_USE) v[RC_GUSE] = (float)ov->gUse;
        if (ov->gHas & GO_PWR) v[RC_GPWR] = (float)ov->gPwr;
        if (ov->gHas & GO_CLK) v[RC_GCLK] = (float)ov->gClk;
    }
    int r;
    if ((r = rpmNow(FT_CPU)) >= 0) v[RC_FRONT] = (float)r;
    if ((r = pctNow(FT_CPU)) >= 0) v[RC_FRONTP] = (float)r;
    if ((r = rpmNow(FT_CHASSIS)) >= 0) v[RC_TOP] = (float)r;
    if ((r = pctNow(FT_CHASSIS)) >= 0) v[RC_TOPP] = (float)r;
    if ((r = pctNow(FT_GPU)) >= 0) v[RC_GFANP] = (float)r;
    if ((r = pumpRpm()) >= 0) v[RC_PUMP] = (float)r;
    if (g_st.state == LK_OK) v[RC_PUMPP] = (float)g_st.pumpPct;
    *game = ov->ok && ov->apps3d > 0;
    if (*game && ov->ftMs > 0.5f) v[RC_FPS] = 1000.0f / ov->ftMs;
}

static void recPath(wchar_t *out, int n, const wchar_t *name)
{
    wchar_t dir[MAX_PATH];
    DWORD k = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!k || k >= MAX_PATH - 40) lstrcpyW(dir, L".");
    swprintf(out, n, L"%ls\\Panel", dir); CreateDirectoryW(out, NULL);
    swprintf(out, n, L"%ls\\Panel\\tests", dir); CreateDirectoryW(out, NULL);
    swprintf(out, n, L"%ls\\Panel\\tests\\%ls", dir, name);
}

static void recWrite(HANDLE f, const wchar_t *s)
{
    char b[2048];
    int k = WideCharToMultiByte(CP_UTF8, 0, s, -1, b, sizeof b, NULL, NULL);
    DWORD w;
    if (k > 1) WriteFile(f, b, (DWORD)(k - 1), &w, NULL);
}

static const wchar_t *recLabel(int which) { static const wchar_t *const n[TEST_N] = { L"Test 1", L"Test 2", L"Test 3" }; return n[which]; }

/* what the test ran with: the GPU tuning the card has now (the keys Panel sets) and the GPU fan curve */
static void recSetup(wchar_t *o, int n)
{
    const GtView *gv = gtView();
    o[0] = 0;
    if (gv->ok && gv->cur.ok) {
        const GpuTune *t = &gv->cur;
        wchar_t p[40];
        if (t->has[GK_VOLT]) { swprintf(p, 40, L"%+d mV", t->val[GK_VOLT]); StringCchCatW(o, n, p); }
        if (t->has[GK_FMAX]) { swprintf(p, 40, gtSigned(GK_FMAX) ? L" \x00B7 %+d MHz" : L" \x00B7 max %d MHz", t->val[GK_FMAX]); StringCchCatW(o, n, p); }
        if (t->has[GK_POWER]) { swprintf(p, 40, L" \x00B7 %+d%%", t->val[GK_POWER]); StringCchCatW(o, n, p); }
    }
    if (o[0]) StringCchCatW(o, n, L" \x00B7 ");
    StringCchCatW(o, n, g_gpuQuiet ? L"GPU fan Quiet" : L"GPU fan Normal");
}

static void recStart(int which)
{
    memset(&g_rec, 0, sizeof g_rec);
    g_rec.on = 1; g_rec.which = which; g_rec.at = GetTickCount64();
    TestRes *r = &g_rec.r;
    r->ver = 2;
    GetLocalTime(&r->at);
    for (int i = 0; i < RC_N; i++) { r->first[i] = r->last[i] = r->steady[i] = NAN; r->maxA[i] = r->maxG[i] = r->maxL[i] = -1e9f; }
    const FanView *fv = fanView();
    for (int i = 0; i < 4; i++) lstrcpynW(r->ssd[i], i < fv->nssd ? fv->srcName[FSRC_SSD0 + i] : L"", 32);
    recSetup(r->setup, 96);
    wchar_t nm[80];
    swprintf(nm, 80, L"%04d-%02d-%02d_%02d-%02d_test%d.csv", r->at.wYear, r->at.wMonth, r->at.wDay, r->at.wHour, r->at.wMinute, which + 1);
    recPath(r->file, 200, nm);
    g_rec.f = CreateFileW(r->file, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_rec.f != INVALID_HANDLE_VALUE) {
        wchar_t h[1024];
        int l = swprintf(h, 1024, L"\xFEFF# %ls (%ls), started %04d-%02d-%02d %02d:%02d:%02d\r\nseconds,game,load", recLabel(which), r->setup,
                         r->at.wYear, r->at.wMonth, r->at.wDay, r->at.wHour, r->at.wMinute, r->at.wSecond);
        for (int i = 0; i < RC_N; i++) {
            const wchar_t *nm2 = i >= RC_SSD0 && i <= RC_SSD3 && r->ssd[i - RC_SSD0][0] ? r->ssd[i - RC_SSD0] : kRcName[i];
            int k = l >= 0 && l < 1020 ? swprintf(h + l, 1020 - l, L",%ls", nm2) : -1;   /* -1 on truncation: never step back */
            if (k > 0) l += k;
        }
        if (l < 0) l = 0;
        if (l > 1020) l = 1020;
        swprintf(h + l, 1024 - l, L"\r\n");
        recWrite(g_rec.f, h);
    }
    logAdd(LG_INFO, L"Test: %ls started (%ls) \x00B7 %ls", recLabel(which), r->setup, r->file);
}

static void fmtRc(int i, float v, wchar_t *o, int n)
{
    if (isnan(v) || v < -1e8f) { lstrcpynW(o, L"\x2013", n); return; }
    switch (kRcUnit[i]) {
    case RU_TEMP: swprintf(o, n, L"%.1f\x00B0", v); break;
    case RU_PCT: swprintf(o, n, L"%.0f%%", v); break;
    case RU_W: swprintf(o, n, L"%.0f W", v); break;
    case RU_MHZ: swprintf(o, n, L"%.0f", v); break;
    case RU_RPM: swprintf(o, n, L"%.0f", v); break;
    default: swprintf(o, n, L"%.0f", v); break;
    }
}

static void testSave(int which)
{
    HKEY k;
    wchar_t nm[16];
    swprintf(nm, 16, L"TestR%d", which + 1);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, nm, 0, REG_BINARY, (const BYTE *)&g_tr[which], sizeof g_tr[which]);
    RegCloseKey(k);
}
static void testLoad(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, L"Test1");                         /* the two-slot results of 2.9.97-2.9.105 (another layout) */
    RegDeleteValueW(k, L"Test2");
    for (int w = 0; w < TEST_N; w++) {
        wchar_t nm[16];
        swprintf(nm, 16, L"TestR%d", w + 1);
        DWORD type, sz = sizeof g_tr[w];
        if (RegQueryValueExW(k, nm, NULL, &type, (BYTE *)&g_tr[w], &sz) != ERROR_SUCCESS || type != REG_BINARY ||
            sz != sizeof g_tr[w] || g_tr[w].ver != 2) memset(&g_tr[w], 0, sizeof g_tr[w]);
    }
    RegCloseKey(k);
}

/* which numbers a test is judged on: under load if it had a minute of it, else while the game ran, else all of it */
static int testBasis(const TestRes *r) { return r->loadSecs >= 60 ? 2 : r->gameSecs >= 30 ? 1 : 0; }
static float testAvg(const TestRes *r, int c)
{
    int b = testBasis(r), n = b == 2 ? r->cntL[c] : b == 1 ? r->cntG[c] : r->cntA[c];
    return n ? (b == 2 ? r->sumL[c] : b == 1 ? r->sumG[c] : r->sumA[c]) / n : NAN;
}
static float testMax(const TestRes *r, int c)
{
    int b = testBasis(r), n = b == 2 ? r->cntL[c] : b == 1 ? r->cntG[c] : r->cntA[c];
    return n ? (b == 2 ? r->maxL[c] : b == 1 ? r->maxG[c] : r->maxA[c]) : NAN;
}

static void recStop(const wchar_t *why)
{
    if (!g_rec.on) return;
    TestRes *r = &g_rec.r;
    r->valid = r->secs >= 10;
    int w = g_rec.which;
    for (int i = 0; i < RC_N; i++) {                      /* the steady state: the last minutes under load */
        float sum = 0; int n = 0;
        for (int j = 0; j < g_rec.ringN; j++) if (!isnan(g_rec.ring[j][i])) { sum += g_rec.ring[j][i]; n++; }
        r->steady[i] = n ? sum / n : NAN;
    }
    if (g_rec.f != INVALID_HANDLE_VALUE && g_rec.f) {
        /* the summary at the end of the CSV too, for reading it anywhere */
        wchar_t s[512];
        int b = testBasis(r);
        swprintf(s, 512, L"# %ls (%ls) \x00B7 %d s, %d s with a game, %d s under load \x00B7 %ls\r\n# reading,start,end,average (%ls),last %d min under load,highest\r\n",
                 recLabel(w), r->setup, r->secs, r->gameSecs, r->loadSecs, why, b == 2 ? L"under load" : b == 1 ? L"while the game ran" : L"whole test",
                 g_rec.ringN / 60);
        recWrite(g_rec.f, s);
        for (int i = 0; i < RC_N; i++) {
            if (!r->cntA[i]) continue;
            const wchar_t *nm = i >= RC_SSD0 && i <= RC_SSD3 && r->ssd[i - RC_SSD0][0] ? r->ssd[i - RC_SSD0] : kRcName[i];
            swprintf(s, 512, L"# %ls,%.1f,%.1f,%.1f,%.1f,%.1f\r\n", nm, r->first[i], r->last[i], testAvg(r, i), r->steady[i], testMax(r, i));
            recWrite(g_rec.f, s);
        }
        CloseHandle(g_rec.f);
    }
    g_rec.on = 0;
    if (r->valid) { g_tr[w] = *r; testSave(w); }
    logAdd(LG_INFO, L"Test: %ls ended (%ls) \x00B7 %d min, %d min under load", recLabel(w), why, r->secs / 60, r->loadSecs / 60);
}

/* every second (TIMER_STATUS) */
static void recTick(void)
{
    if (!g_rec.on) return;
    float v[RC_N];
    int game;
    recRead(v, &game);
    TestRes *r = &g_rec.r;
    r->secs = (int)((GetTickCount64() - g_rec.at) / 1000);
    int load = game && (isnan(v[RC_GUSE]) || v[RC_GUSE] >= 90.0f);
    if (game) { r->gameSecs++; g_rec.gameSeen = 1; g_rec.noGameAt = 0; }
    else if (g_rec.gameSeen && !g_rec.noGameAt) g_rec.noGameAt = GetTickCount64();
    if (load) r->loadSecs++;
    for (int i = 0; i < RC_N; i++) {
        if (isnan(v[i])) continue;
        if (isnan(r->first[i])) r->first[i] = v[i];
        r->last[i] = v[i];
        r->sumA[i] += v[i]; r->cntA[i]++; if (v[i] > r->maxA[i]) r->maxA[i] = v[i];
        if (game) { r->sumG[i] += v[i]; r->cntG[i]++; if (v[i] > r->maxG[i]) r->maxG[i] = v[i]; }
        if (load) { r->sumL[i] += v[i]; r->cntL[i]++; if (v[i] > r->maxL[i]) r->maxL[i] = v[i]; }
    }
    if (load) {
        memcpy(g_rec.ring[g_rec.ringPos], v, sizeof v);
        g_rec.ringPos = (g_rec.ringPos + 1) % STEADY_N;
        if (g_rec.ringN < STEADY_N) g_rec.ringN++;
    }
    if (g_rec.f != INVALID_HANDLE_VALUE && g_rec.f) {
        wchar_t s[1024];
        int l = swprintf(s, 1024, L"%d,%d,%d", r->secs, game, load);
        for (int i = 0; i < RC_N; i++) l += isnan(v[i]) ? swprintf(s + l, 1024 - l, L",") : swprintf(s + l, 1024 - l, L",%.1f", v[i]);
        swprintf(s + l, 1024 - l, L"\r\n");
        recWrite(g_rec.f, s);
    }
    if (g_rec.noGameAt && GetTickCount64() - g_rec.noGameAt >= 20000) recStop(L"the game closed");
    else if (r->secs >= 4 * 3600) recStop(L"4 h reached");
}

static void copyWide(HWND hwnd, const wchar_t *text);
static const unsigned char kRcRows[] = { RC_CPU, RC_LIQ, RC_GEDGE, RC_GHOT, RC_GMEM, RC_GUSE, RC_GPWR, RC_GCLK, RC_MB, RC_SSD0, RC_SSD1,
                                         RC_SSD2, RC_SSD3, RC_FRONT, RC_TOP, RC_GFAN, RC_PUMP, RC_FPS };
static int g_copiedTest = -1;                     /* the test whose Copy shows "Copied" */
/* "Copy" on a test's row: that test alone as tidy plain text (setup, how long, then a reading per line) */
static void testCopy(HWND hwnd, int w)
{
    static wchar_t out[4096];
    if (w < 0 || w >= TEST_N || !g_tr[w].valid) return;
    const TestRes *r = &g_tr[w];
    int l = 0, b = testBasis(r);
    l += swprintf(out + l, 4096 - l, L"%ls \x00B7 %02d/%02d/%04d %02d:%02d\r\n", recLabel(w), r->at.wDay, r->at.wMonth, r->at.wYear, r->at.wHour, r->at.wMinute);
    l += swprintf(out + l, 4096 - l, L"Setup: %ls\r\n", r->setup);
    l += swprintf(out + l, 4096 - l, L"Length: %d:%02d \x00B7 in game %d:%02d \x00B7 under load %d:%02d\r\n", r->secs / 60, r->secs % 60,
                  r->gameSecs / 60, r->gameSecs % 60, r->loadSecs / 60, r->loadSecs % 60);
    l += swprintf(out + l, 4096 - l, L"(avg = %ls; last 4 min = the steady state under load)\r\n\r\n",
                  b == 2 ? L"under load" : b == 1 ? L"while the game ran" : L"whole test");
    l += swprintf(out + l, 4096 - l, L"%-20ls %10ls %12ls %10ls\r\n", L"Reading", L"avg", L"last 4 min", L"high");
    for (unsigned i = 0; i < sizeof kRcRows && l < 3800; i++) {
        int c = kRcRows[i];
        if (!r->cntA[c]) continue;
        wchar_t nm[40], a1[24], st[24], h[24];
        const wchar_t *n0 = c >= RC_SSD0 && c <= RC_SSD3 && r->ssd[c - RC_SSD0][0] ? r->ssd[c - RC_SSD0] : kRcName[c];
        swprintf(nm, 40, L"%ls%ls", n0, c == RC_FRONT || c == RC_TOP || c == RC_GFAN || c == RC_PUMP ? L" (rpm)" : L"");
        fmtRc(c, testAvg(r, c), a1, 24);
        fmtRc(c, r->steady[c], st, 24);
        if (c == RC_FPS) lstrcpyW(h, L"\x2013"); else fmtRc(c, testMax(r, c), h, 24);
        l += swprintf(out + l, 4096 - l, L"%-20ls %10ls %12ls %10ls\r\n", nm, a1, st, h);
    }
    copyWide(hwnd, out);
    g_copiedTest = w;
    logAdd(LG_INFO, L"Tests: %ls copied", recLabel(w));
}

/* the Tests page: three rows to run them, then a table with a column group per test */
static void paintTests(void)
{
    float x = LCOL, W = WIN_W - LCOL - RMARG, R = x + W - 16;
    sectionTitle(L"Run", x, SEC_Y);
    fillRR(x, G_Y, W, TEST_N * ROW, 12, T.group);
    for (int w = 0; w < TEST_N; w++) {
        float y = G_Y + w * ROW;
        if (w) line(x + 16, y, x + W - 16, y, 1, T.line);
        int running = g_rec.on && g_rec.which == w;
        wchar_t sb[200];
        const TestRes *r = &g_tr[w];
        if (running) {
            const OsdView *ov = osdView();
            swprintf(sb, 200, L"Recording %d:%02d \x00B7 %ls \x00B7 %ls", g_rec.r.secs / 60, g_rec.r.secs % 60,
                     ov->ok && ov->apps3d > 0 ? L"game running" : g_rec.gameSeen ? L"game closed, stopping" : L"waiting for a game", g_rec.r.setup);
        } else if (r->valid)
            swprintf(sb, 200, L"%02d/%02d %02d:%02d \x00B7 %d min under load \x00B7 %ls", r->at.wDay, r->at.wMonth, r->at.wHour, r->at.wMinute,
                     r->loadSecs / 60, r->setup);
        else lstrcpyW(sb, L"empty");
        rowLabel(x, y, ROW, recLabel(w), sb, W - 16 - 240);
        if (running) text(L"\x25CF", R - 120 - 22, y, 16, ROW, 12, 1, C_RED, 1);
        if (!g_rec.on || running) {
            button(H_REC, R - 120, y + (ROW - 30) / 2.0f, 120, 30, running ? L"Stop" : r->valid ? L"Run again" : L"Start");
            g_z[g_nz - 1].val = running ? 9 : w + 1;
        }
        if (r->valid && !running) {                      /* this test's results, on their own */
            int copied = g_copiedTest == w && g_copiedAt && GetTickCount() - g_copiedAt < 1700;
            button(H_TESTCOPY, R - 120 - 10 - 90, y + (ROW - 30) / 2.0f, 90, 30, copied ? L"Copied" : L"Copy");
            g_z[g_nz - 1].val = w;
        }
    }
    textWrap(L"Start, then play for 15 minutes or more. It records every second and stops by itself 20 s after the game closes. "
             L"Compare \"last 4 min\": the steady state under load. Green: the best of the tests. Files: %LOCALAPPDATA%\\Panel\\tests",
             x + 16, G_Y + TEST_N * ROW + 6, W - 32, 30, 11, T.sub);

    /* the table (roomier since 2.9.126): the readings in four blocks (temperatures, GPU work, board and drives,
     * fans, FPS), then a band per test with its time and setup over avg / last 4 min / high */
    float ty = G_Y + TEST_N * ROW + 68;
    sectionTitle(L"Results", x, ty - 30);
    const FanView *fv = fanView();
    int rows = 0, gaps = 0;
    for (unsigned i = 0; i < sizeof kRcRows; i++) {
        int c = kRcRows[i];
        if (c >= RC_SSD0 && c <= RC_SSD3 && c - RC_SSD0 >= (fv->nssd > 0 ? fv->nssd : 2)) continue;
        rows++;
    }
    gaps = 4;
    const float rh = 25, hh = 66, gapH = 8;
    float th = hh + rows * rh + gaps * gapH + 14;
    fillRR(x, ty, W, th, 12, T.group);
    float c0 = x + 20, nameW = 150, gap = 12, gw = (W - 40 - nameW - (TEST_N - 1) * gap) / TEST_N, cw = gw / 3.0f;
    static const wchar_t *sub[3] = { L"avg", L"last 4 min", L"high" };
    for (int w = 0; w < TEST_N; w++) {
        float gx = c0 + nameW + w * (gw + gap);
        const TestRes *r = &g_tr[w];
        fillRR(gx - 6, ty + 8, gw + 12, th - 16, 10, alpha(T.text, r->valid ? 0x08 : 0x04));   /* each test its own band */
        wchar_t hd[40];
        if (r->valid) swprintf(hd, 40, L"%ls \x00B7 %02d/%02d %02d:%02d", recLabel(w), r->at.wDay, r->at.wMonth, r->at.wHour, r->at.wMinute);
        else swprintf(hd, 40, L"%ls", recLabel(w));
        text(hd, gx, ty + 12, gw, 20, 12.5f, 1, r->valid ? T.text : T.faint, 1);
        text(r->valid ? r->setup : L"empty", gx + 4, ty + 31, gw - 8, 16, 10.5f, 0, T.faint, 1);
        if (r->valid) for (int k = 0; k < 3; k++) text(sub[k], gx + k * cw, ty + 46, cw - 8, 16, 10.5f, k == 1, k == 1 ? T.sub : T.faint, 2);
    }
    line(x + 16, ty + hh, x + W - 16, ty + hh, 1, T.line);
    float y = ty + hh + 6;
    int nValid = 0, zebra = 0;
    for (int w = 0; w < TEST_N; w++) nValid += g_tr[w].valid;
    for (unsigned i = 0; i < sizeof kRcRows; i++) {
        int c = kRcRows[i];
        if (c >= RC_SSD0 && c <= RC_SSD3 && c - RC_SSD0 >= (fv->nssd > 0 ? fv->nssd : 2)) continue;
        if (c == RC_GUSE || c == RC_MB || c == RC_FRONT || c == RC_FPS) { y += gapH; zebra = 0; }   /* a new block */
        if (zebra++ & 1) fillRR(x + 10, y, W - 20, rh, 6, alpha(T.text, 0x05));
        const wchar_t *nm = kRcName[c];
        if (c >= RC_SSD0 && c <= RC_SSD3) {
            nm = NULL;
            for (int w = 0; w < TEST_N && !nm; w++) if (g_tr[w].valid && g_tr[w].ssd[c - RC_SSD0][0]) nm = g_tr[w].ssd[c - RC_SSD0];
            if (!nm) nm = c - RC_SSD0 < fv->nssd ? fv->srcName[FSRC_SSD0 + c - RC_SSD0] : kRcName[c];
        }
        if (c == RC_FRONT || c == RC_TOP || c == RC_GFAN || c == RC_PUMP) {
            wchar_t nb[40];
            swprintf(nb, 40, L"%ls", nm);
            text(nb, c0, y, nameW, rh, 12.5f, 0, T.text, 0);
            text(L"rpm", c0 + textW(nb, 12.5f, 0) + 6, y, 40, rh, 10.5f, 0, T.faint, 0);
        } else text(nm, c0, y, nameW, rh, 12.5f, 0, T.text, 0);
        /* the best "last 4 min" (else avg) of the tests: lowest temperature / power, highest FPS */
        int better = kRcUnit[c] == RU_TEMP || c == RC_GPWR ? -1 : c == RC_FPS ? 1 : 0;
        float key[TEST_N];
        int best = -1;
        for (int w = 0; w < TEST_N; w++) {
            key[w] = NAN;
            if (!g_tr[w].valid) continue;
            key[w] = !isnan(g_tr[w].steady[c]) ? g_tr[w].steady[c] : testAvg(&g_tr[w], c);
            if (isnan(key[w])) continue;
            if (best < 0 || (better < 0 ? key[w] < key[best] : key[w] > key[best])) best = w;
        }
        if (better && nValid >= 2 && best >= 0) {             /* only a real difference counts (more than reading noise) */
            float thr = c == RC_FPS ? 1.0f : c == RC_GPWR ? 3.0f : 0.3f;
            int clear = 1;
            for (int w = 0; w < TEST_N; w++) if (w != best && !isnan(key[w]) && fabsf(key[w] - key[best]) < thr) clear = 0;
            if (!clear) best = -1;
        } else best = -1;
        for (int w = 0; w < TEST_N; w++) {
            const TestRes *r = &g_tr[w];
            if (!r->valid) continue;
            float gx = c0 + nameW + w * (gw + gap);
            float vv[3] = { testAvg(r, c), r->steady[c], testMax(r, c) };
            if (c == RC_FPS) vv[2] = NAN;                 /* the highest FPS is a menu or a loading screen: meaningless */
            for (int k = 0; k < 3; k++) {
                wchar_t o[24];
                fmtRc(c, vv[k], o, 24);
                ARGB col = k == 1 ? (w == best ? C_GREEN : T.text) : k == 0 ? T.sub : T.faint;
                text(o, gx + k * cw, y, cw - 8, rh, k == 1 ? 13 : 12, k == 1, col, 2);
            }
        }
        y += rh;
    }
}
