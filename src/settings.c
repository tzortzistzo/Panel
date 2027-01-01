/* settings.c - the settings: the registry (regGet / regSet), loading and saving every setting, and starting with Windows (the Task Scheduler task, the installed copy).
 * Part of main.c: main.c includes this file at the place where this code used to be, so it is compiled with main.c as one
 * translation unit (the statics stay private to Flux, nothing changes in how it builds or runs). Not compiled on its
 * own: build.sh lists main.c, not this file. Split out in refactor step 3 as a pure move (no code changed). */

/* ------------------------------------------------------------------ settings */
static DWORD regGet(const wchar_t *name, DWORD def)
{
    HKEY k;
    DWORD v = def, sz = sizeof v, type;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)&v, &sz) != ERROR_SUCCESS || type != REG_DWORD) v = def;
        RegCloseKey(k);
    }
    return v;
}

static wchar_t g_radName[48];                    /* the radiator fans' name, set by the user ("" = "Radiator fans") */
static int g_radCount = 1;                        /* how many fans on the header (a Y-splitter shows one tach) */
static float g_radEditY;                         /* where the radiator fans' row is (the name box opens over it) */
static int titanFans(int *rpm, int *pct);
static int g_editMode;                            /* the inline name box: 0 the profile name, 1 the radiator fans */
static void regSetStr(const wchar_t *name, const wchar_t *v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_SZ, (const BYTE *)v, (DWORD)((lstrlenW(v) + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
    }
}
static void regSet(const wchar_t *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof v);
        RegCloseKey(k);
    }
}

/* the first release's settings layout, converted on load */
typedef struct { unsigned char fx, speed, bright, pad; unsigned color; } LightV1;
typedef struct { wchar_t name[32]; unsigned char sensor; unsigned char fan[6], pump[6]; } ProfileV1;
typedef struct { unsigned version; LightV1 light[2]; unsigned char sync, nprof, active, pad; ProfileV1 prof[16]; } SettingsV1;

static void migrateV1(const SettingsV1 *o)
{
    static const unsigned char fxMap[5] = { FX_STATIC, FX_BREATHE, FX_RAINBOW, FX_WAVE, FX_OFF };
    static const unsigned char X[2][6] = { { 25, 30, 35, 40, 45, 50 }, { 40, 50, 60, 70, 80, 90 } };
    Settings d;
    lkDefaults(&d);
    Light L = d.all;
    const LightV1 *f = &o->light[1];
    L.fx = fxMap[f->fx < 5 ? f->fx : 0];
    L.speed = (unsigned char)(f->speed == 0 ? 15 : f->speed == 2 ? 85 : 50);
    L.bright = f->bright;
    L.color = f->color;
    g_set = d;
    g_set.all = L;
    for (int i = 0; i < LK_MAXCH; i++) g_set.ch[i] = L;
    g_set.sync = o->sync;
    g_set.nprof = 0;
    int mine = 0;
    for (int i = 0; i < o->nprof && i < LK_MAXPROF; i++) {
        Profile *p = &g_set.prof[g_set.nprof++];
        memset(p, 0, sizeof *p);
        wchar_t nm[32];
        memcpy(nm, o->prof[i].name, sizeof nm);
        nm[31] = 0;
        lstrcpynW(p->name, nm, 32);
        p->sensor = o->prof[i].sensor ? SENS_CPU : SENS_LIQUID;
        lkMkCurve(&p->fan, 6, X[p->sensor], o->prof[i].fan);
        lkMkCurve(&p->pump, 6, X[p->sensor], o->prof[i].pump);
        if (!lstrcmpW(p->name, L"My curve")) mine = 1;
    }
    if (!g_set.nprof) { lkDefaults(&g_set); return; }
    g_set.active = o->active < g_set.nprof ? o->active : 0;
    if (!mine && g_set.nprof < LK_MAXPROF)
        for (int i = 0; i < d.nprof; i++)
            if (!lstrcmpW(d.prof[i].name, L"My curve")) g_set.prof[g_set.nprof++] = d.prof[i];
}

/* clamp a curve into range: 2..8 points, temperatures inside [lo, hi], strictly
 * rising, percentages between the minimum and 100 */
static void normalizeCurve(Curve *c, int lo, int hi, int mn)
{
    if (c->n < 2) { c->n = 2; c->x[0] = (unsigned char)lo; c->x[1] = (unsigned char)hi; c->y[0] = c->y[1] = 100; }
    if (c->n > LK_MAXPTS) c->n = LK_MAXPTS;
    for (int i = 0; i < c->n; i++) {
        if (c->x[i] < lo) c->x[i] = (unsigned char)lo;
        if (c->x[i] > hi) c->x[i] = (unsigned char)hi;
        if (c->y[i] < mn) c->y[i] = (unsigned char)mn;
        if (c->y[i] > 100) c->y[i] = 100;
    }
    for (int i = 1; i < c->n; i++)                     /* insertion sort by temperature */
        for (int j = i; j > 0 && c->x[j] < c->x[j - 1]; j--) {
            unsigned char tx = c->x[j], ty = c->y[j];
            c->x[j] = c->x[j - 1]; c->y[j] = c->y[j - 1];
            c->x[j - 1] = tx; c->y[j - 1] = ty;
        }
    for (int i = 1; i < c->n; i++) if (c->x[i] <= c->x[i - 1]) c->x[i] = (unsigned char)(c->x[i - 1] + 1);
    for (int i = c->n - 1; i >= 0; i--) {               /* pushed past hi: pull back down */
        int cap = i == c->n - 1 ? hi : c->x[i + 1] - 1;
        if (c->x[i] > cap) c->x[i] = (unsigned char)cap;
    }
    /* still not strictly rising (more points than degrees): drop the extras */
    int k = 1;
    for (int i = 1; i < c->n; i++) if (c->x[i] > c->x[k - 1]) { c->x[k] = c->x[i]; c->y[k] = c->y[i]; k++; }
    c->n = (unsigned char)(k < 2 ? 2 : k);
    if (k < 2) { c->x[0] = (unsigned char)lo; c->x[1] = (unsigned char)hi; }
}

static void sanitizeLight(Light *L)
{
    if (L->fx >= FX_COUNT) L->fx = FX_STATIC;
    if (L->speed > 100) L->speed = 50;
    if (L->palette >= PAL_COUNT) L->palette = PAL_DEFAULT;
    if (L->bright > 100) L->bright = 100;
    L->color &= 0xFFFFFF;
    L->color2 &= 0xFFFFFF;
}

/* every field checked, whatever is in the registry */
static void sanitizeSettings(Settings *s)
{
    if (s->nprof < 1 || s->nprof > LK_MAXPROF) { lkDefaults(s); return; }
    sanitizeLight(&s->all);
    sanitizeLight(&s->fans);
    for (int i = 0; i < LK_MAXCH; i++) sanitizeLight(&s->ch[i]);
    s->sync = s->sync ? 1 : 0;
    s->linkFans = s->linkFans ? 1 : 0;
    if (s->active >= s->nprof) s->active = 0;
    for (int i = 0; i < s->nprof; i++) {
        Profile *p = &s->prof[i];
        p->name[31] = 0;
        if (!p->name[0]) wsprintfW(p->name, L"Profile %d", i + 1);
        if (p->sensor > SENS_CPU) p->sensor = SENS_LIQUID;
        if (p->pumpMode > PUMP_EXTREME) p->pumpMode = PUMP_CURVE;
        normalizeCurve(&p->fan, LK_RANGE[p->sensor][0], LK_RANGE[p->sensor][1], LK_FAN_MIN);
        normalizeCurve(&p->pump, LK_RANGE[p->sensor][0], LK_RANGE[p->sensor][1], LK_PUMP_MIN);
    }
    s->version = 5;
}

/* before 1.4 speed was 0 / 1 / 2 (slow / normal / fast) and there were no palettes */
static void upgradeLight(Light *L)
{
    L->speed = (unsigned char)(L->speed == 0 ? 15 : L->speed == 2 ? 85 : 50);
    L->palette = PAL_DEFAULT;
    if (lkFxBackground(L->fx)) L->color2 = 0x000000;
}

static void upgradeSpeeds(Settings *s)
{
    upgradeLight(&s->all);
    upgradeLight(&s->fans);
    for (int i = 0; i < LK_MAXCH; i++) upgradeLight(&s->ch[i]);
    s->version = 5;
}

static void loadSettings(void)
{
    static BYTE raw[sizeof(Settings) > sizeof(SettingsV1) ? sizeof(Settings) : sizeof(SettingsV1)];
    HKEY k;
    DWORD sz = sizeof raw, type = 0;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"Settings", NULL, &type, raw, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz >= 4) {
            unsigned ver = *(unsigned *)raw;
            if (ver == 5 && sz == sizeof(Settings)) { memcpy(&g_set, raw, sizeof g_set); ok = 1; }
            else if (ver == 4 && sz == sizeof(Settings)) { memcpy(&g_set, raw, sizeof g_set); upgradeSpeeds(&g_set); ok = 1; }
            else if (ver == 3 && sz == offsetof(Settings, fans)) {       /* v1.1: no linked fans yet */
                memcpy(&g_set, raw, sz);
                g_set.fans = g_set.all;
                g_set.linkFans = 0;
                upgradeSpeeds(&g_set);
                ok = 1;
            }
            else if (ver == 1 && sz == sizeof(SettingsV1)) { migrateV1((const SettingsV1 *)raw); ok = 1; }
        }
        RegCloseKey(k);
    }
    if (!ok) lkDefaults(&g_set);
    sanitizeSettings(&g_set);
}

static void saveSettings(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"Settings", 0, REG_BINARY, (const BYTE *)&g_set, sizeof g_set);
        RegCloseKey(k);
    }
}

/* Fans tab settings: HKCU\Software\TitanControl\FanCfg (binary FanCfg), and the same in FanCfgBak (2.9.100) */
static int g_fanCfgFromBak;
static void loadFanCfg(void)
{
    HKEY k;
    DWORD sz = sizeof g_fcfg, type = 0;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExW(k, L"FanCfg", NULL, &type, (BYTE *)&g_fcfg, &sz) == ERROR_SUCCESS && type == REG_BINARY &&
             sz == sizeof g_fcfg && g_fcfg.version == FANCFG_VERSION && g_fcfg.size == sizeof g_fcfg;
        if (!ok) {                                       /* 2.9.100: the copy kept beside it (an older Panel that ran once may have overwritten FanCfg) */
            sz = sizeof g_fcfg;
            ok = RegQueryValueExW(k, L"FanCfgBak", NULL, &type, (BYTE *)&g_fcfg, &sz) == ERROR_SUCCESS && type == REG_BINARY &&
                 sz == sizeof g_fcfg && g_fcfg.version == FANCFG_VERSION && g_fcfg.size == sizeof g_fcfg;
            if (ok) g_fanCfgFromBak = 1;
        }
        if (!ok) {                                       /* before 2.9.47: two outputs; carry them over, CPU_FAN gets its default */
            FanCfgV1 o;
            DWORD s1 = sizeof o;
            if (RegQueryValueExW(k, L"FanCfg", NULL, &type, (BYTE *)&o, &s1) == ERROR_SUCCESS && type == REG_BINARY &&
                s1 == sizeof o && o.version == 1 && o.size == sizeof o) {
                fanDefaults(&g_fcfg);
                g_fcfg.master = o.master; g_fcfg.delay = o.delay;
                g_fcfg.c[FT_CHASSIS] = o.c[0]; g_fcfg.c[FT_GPU] = o.c[1];
                ok = 1;
            }
        }
        RegCloseKey(k);
    }
    if (!ok) fanDefaults(&g_fcfg);
    g_fcfg.cpuSync = 1;                                  /* always for now: the board's radiator fans follow the AIO curve */
    g_fcfg.master = !!g_fcfg.master;
    if (g_fcfg.delay < 0 || g_fcfg.delay > 300) g_fcfg.delay = 30;
    for (int t = 0; t < FAN_NT; t++) {
        FanCurve *f = &g_fcfg.c[t];
        g_fcfg.en[t] = 1;                               /* per-fan off switches were removed (v2.9.13): always on */
        f->name[23] = 0;
        if (!lstrcmpW(f->name, L"Top Exhaust")) lstrcpyW(f->name, L"Top Intake");   /* the top fans pull air in now (v2.9.7) */
        if (f->src < 0 || f->src >= FSRC_N) f->src = FSRC_GEDGE;
        if (f->mix < FMIX_ONE || f->mix > FMIX_AVG) f->mix = FMIX_ONE;
        f->mask &= (1u << FSRC_N) - 1;
        if (f->mix != FMIX_ONE && !f->mask) f->mix = FMIX_ONE;
        if (f->hyst < 0 || f->hyst > 10) f->hyst = 3;
        if (f->resp < 0 || f->resp > 30) f->resp = 3;
        if (f->maxSpd < 20 || f->maxSpd > 100) f->maxSpd = 100;
        if (f->tMin < 0 || f->tMax > 125 || f->tMax - f->tMin < 20) { f->tMin = 20; f->tMax = 120; }
        normalizeCurve(&f->cv, f->tMin, f->tMax, 0);
    }
}

static void saveFanCfg(void)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(k, L"FanCfg", 0, REG_BINARY, (const BYTE *)&g_fcfg, sizeof g_fcfg);
        RegSetValueExW(k, L"FanCfgBak", 0, REG_BINARY, (const BYTE *)&g_fcfg, sizeof g_fcfg);
        RegCloseKey(k);
    }
}

static void redraw(void);
static void savePlace(HWND hwnd);
static RECT g_dirty;                                   /* 2.9.142: an area to repaint while the rest of the page stays */
static int g_dirtyOn;
static int g_inMove, g_movePending;                    /* 2.9.144: the window is being dragged: hold repaints until it stops */

/* push to the hub now, write to the registry a moment later */
static void titanChanged(void);
/* GPU fan: Normal / Quiet. The curve in use lives in g_fcfg.c[FT_GPU]; the other one in the registry (GpuCurveAlt). */
static void gpuAltSave(const FanCurve *alt)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, L"GpuCurveAlt", 0, REG_BINARY, (const BYTE *)alt, sizeof *alt);
    RegCloseKey(k);
}

static int gpuAltLoad(FanCurve *alt)
{
    HKEY k;
    DWORD type, sz = sizeof *alt;
    int ok = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return 0;
    ok = RegQueryValueExW(k, L"GpuCurveAlt", NULL, &type, (BYTE *)alt, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof *alt &&
         alt->cv.n >= 2 && alt->cv.n <= LK_MAXPTS;
    RegCloseKey(k);
    if (ok) {                                            /* the same bounds as loadFanCfg (2.9.155) */
        alt->name[23] = 0;
        if (alt->src < 0 || alt->src >= FSRC_N) alt->src = FSRC_GEDGE;
        if (alt->mix < FMIX_ONE || alt->mix > FMIX_AVG) alt->mix = FMIX_ONE;
        alt->mask &= (1u << FSRC_N) - 1;
        if (alt->mix != FMIX_ONE && !alt->mask) alt->mix = FMIX_ONE;
        if (alt->hyst < 0 || alt->hyst > 10) alt->hyst = 3;
        if (alt->resp < 0 || alt->resp > 30) alt->resp = 3;
        if (alt->maxSpd < 20 || alt->maxSpd > 100) alt->maxSpd = 100;
        if (alt->tMin < 0 || alt->tMax > 125 || alt->tMax - alt->tMin < 20) { alt->tMin = 20; alt->tMax = 120; }
        normalizeCurve(&alt->cv, alt->tMin, alt->tMax, 0);
    }
    return ok;
}

/* the LED heat calibration (2.9.92), kept in the registry */
static void ledCalSave(const LedCal *c)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    RegSetValueExW(k, L"LedCal", 0, REG_BINARY, (const BYTE *)c, sizeof *c);
    RegCloseKey(k);
}

static void ledCalLoad(void)
{
    HKEY k;
    LedCal c;
    DWORD type, sz = sizeof c;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(k, L"LedCal", NULL, &type, (BYTE *)&c, &sz) == ERROR_SUCCESS && type == REG_BINARY && sz == sizeof c && c.valid &&
        c.ver == 2 && c.k[0] >= 0 && c.k[0] < 25 && c.k[1] >= 0 && c.k[1] < 25 && c.k[2] >= 0 && c.k[2] < 25 &&
        c.h50 >= 0 && c.h50 < 30 && c.h100 >= 0 && c.h100 < 30)
        lkSetLedCal(&c);
    RegCloseKey(k);
}

static void saveFanCfg(void);
static void gpuQuietSet(int on)
{
    if (on == g_gpuQuiet) return;
    FanCurve alt;
    if (!gpuAltLoad(&alt)) return;
    FanCurve cur = g_fcfg.c[FT_GPU];
    g_fcfg.c[FT_GPU] = alt;
    gpuAltSave(&cur);
    g_gpuQuiet = on;
    regSet(L"GpuQuiet", (DWORD)on);
    fanSetCfg(&g_fcfg);
    saveFanCfg();
}

static Profile *curProf(void);
static int g_noAio;                                /* 2.9.156: no iCUE LINK cooler in this run: CPU_FAN follows the CPU's temperature */
static int cpuSyncActive(void) { return !g_noAio && g_fcfg.cpuSync && curProf()->sensor == SENS_LIQUID; }
static void pushAioCurve(void) { fanSetAioCurve(&curProf()->fan, !g_noAio && curProf()->sensor == SENS_LIQUID); }

static void changed(void)
{
    if (aioSel()) {                                      /* the AIO profile's fan / pump curve */
        pushAioCurve();
        titanChanged();
        return;
    }
    if (g_tab == 2) {                                  /* the Fans tab's curves use the same editor */
        fanSetCfg(&g_fcfg);
        SetTimer(g_hwnd, TIMER_FSAVE, 700, NULL);
        redraw();
        return;
    }
    titanChanged();
}

static void titanChanged(void)
{
    lkSetSettings(&g_set);
    pushAioCurve();
    SetTimer(g_hwnd, TIMER_SAVE, 700, NULL);
    redraw();
}

/* ------------------------------------------------------------------ start with Windows (Task Scheduler,
 * because an app that runs as administrator can't start from the Run key) */
static int runHidden(const wchar_t *cmdline)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t buf[2048];
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    lstrcpynW(buf, cmdline, 2048);
    if (!CreateProcessW(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

/* schtasks by full path, never through the search path */
static void schtasks(const wchar_t *args, int *rc)
{
    wchar_t sys[MAX_PATH], cmd[MAX_PATH * 3];
    GetSystemDirectoryW(sys, MAX_PATH);
    StringCchPrintfW(cmd, ARRAYSIZE(cmd), L"\"%ls\\schtasks.exe\" %ls", sys, args);
    int r = runHidden(cmd);
    if (rc) *rc = r;
}

static int taskExists(void) { int rc = -1; schtasks(L"/query /tn \"Flux\"", &rc); return rc == 0; }

/* the installed copy: %ProgramFiles%\Panel\Panel.exe (only administrators can change it) */
static void installDir(wchar_t *dir)              /* dir: MAX_PATH */
{
    wchar_t pf[MAX_PATH];
    updProgramFiles(pf);                             /* 1.1.23: the known folder, not environment variables */
    StringCchPrintfW(dir, MAX_PATH, L"%ls\\Panel", pf);
}

static int sameFile(const wchar_t *a, const wchar_t *b)
{
    wchar_t fa[MAX_PATH], fb[MAX_PATH];
    if (!GetFullPathNameW(a, MAX_PATH, fa, NULL) || !GetFullPathNameW(b, MAX_PATH, fb, NULL)) return 0;
    return !lstrcmpiW(fa, fb);
}

/* copies this exe into Program Files (if it is newer there, or not there yet); returns the installed path */
static int installSelf(wchar_t *dst)                /* dst: MAX_PATH */
{
    wchar_t self[MAX_PATH], dir[MAX_PATH];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    installDir(dir);
    if (FAILED(StringCchPrintfW(dst, MAX_PATH, L"%ls\\Panel.exe", dir))) return 0;
    if (sameFile(self, dst)) return 1;
    CreateDirectoryW(dir, NULL);
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    /* only a newer file replaces the installed one: an old download run again must not undo an update */
    if (GetFileAttributesExW(dst, GetFileExInfoStandard, &b) && GetFileAttributesExW(self, GetFileExInfoStandard, &a) &&
        CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) <= 0) return 1;
    return CopyFileW(self, dst, FALSE) != 0;
}

static void xmlEsc(const wchar_t *s, wchar_t *out, int cap)
{
    int n = 0;
    for (; *s && n < cap - 7; s++) {
        const wchar_t *r = *s == L'&' ? L"&amp;" : *s == L'<' ? L"&lt;" : *s == L'>' ? L"&gt;" : NULL;
        if (r) { lstrcpyW(out + n, r); n += lstrlenW(r); }
        else out[n++] = *s;
    }
    out[n] = 0;
}

static int createTask(void)
{
    wchar_t exe[MAX_PATH], exeX[MAX_PATH * 2], dom[128] = L"", usr[128] = L"", user[260], userX[600], dir[MAX_PATH], path[MAX_PATH];
    static wchar_t xml[8192];
    if (!installSelf(exe)) return 0;                   /* never register a path others could change */
    GetEnvironmentVariableW(L"USERDOMAIN", dom, 128);
    GetEnvironmentVariableW(L"USERNAME", usr, 128);
    if (dom[0]) StringCchPrintfW(user, ARRAYSIZE(user), L"%ls\\%ls", dom, usr); else StringCchCopyW(user, ARRAYSIZE(user), usr);
    xmlEsc(exe, exeX, MAX_PATH * 2);
    xmlEsc(user, userX, 600);
    swprintf(xml, 8192,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>Starts Flux at sign-in</Description></RegistrationInfo>\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>%ls</UserId></LogonTrigger></Triggers>\r\n"
        L"<Principals><Principal id=\"Author\"><UserId>%ls</UserId><LogonType>InteractiveToken</LogonType>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<AllowHardTerminate>true</AllowHardTerminate><StartWhenAvailable>false</StartWhenAvailable>"
        L"<RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>"
        L"<IdleSettings><StopOnIdleEnd>false</StopOnIdleEnd><RestartOnIdle>false</RestartOnIdle></IdleSettings>"
        L"<AllowStartOnDemand>true</AllowStartOnDemand><Enabled>true</Enabled><Hidden>false</Hidden>"
        L"<RunOnlyIfIdle>false</RunOnlyIfIdle><WakeToRun>false</WakeToRun>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
        L"<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure>"
        L"<Priority>4</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>%ls</Command><Arguments>--tray</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n", userX, userX, exeX);
    /* the task definition goes next to the installed exe (admin-only folder), not %TEMP% */
    installDir(dir);
    StringCchPrintfW(path, ARRAYSIZE(path), L"%ls\\task.xml", dir);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD w;
    WORD bom = 0xFEFF;
    WriteFile(f, &bom, 2, &w, NULL);
    WriteFile(f, xml, (DWORD)(lstrlenW(xml) * sizeof(wchar_t)), &w, NULL);
    CloseHandle(f);                                    /* closed first: schtasks can't read a file we still hold for writing */
    wchar_t args[MAX_PATH + 80];
    StringCchPrintfW(args, ARRAYSIZE(args), L"/create /tn \"Flux\" /xml \"%ls\" /f", path);
    int rc = -1;
    schtasks(args, &rc);
    DeleteFileW(path);
    return rc == 0;
}

static void removeRunKey(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return;
    RegDeleteValueW(k, L"TitanControl");
    RegCloseKey(k);
}

static int runKeyPresent(void)
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    LONG r = RegQueryValueExW(k, L"TitanControl", NULL, NULL, NULL, NULL);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

/* lParam: 0 = just check, 1 = turn on, 2 = turn off */
static DWORD WINAPI autostartThread(LPVOID arg)
{
    int what = (int)(INT_PTR)arg;
    int oldRc = -1;
    schtasks(L"/query /tn \"TitanControl\"", &oldRc);         /* the task from when the app was called Titan Control */
    int aioRc = -1;
    schtasks(L"/query /tn \"AIOControl\"", &aioRc);            /* the task from when the app was called AIO Control */
    if (what == 0 && oldRc == 0) { schtasks(L"/delete /tn \"TitanControl\" /f", NULL); createTask(); }
    else if (what == 0 && aioRc == 0) { schtasks(L"/delete /tn \"AIOControl\" /f", NULL); createTask(); }
    else if (what == 0 && !taskExists()) {             /* 2.9.154: the task from when the app was called Alfred or Panel */
        int a = -1, p = -1;
        schtasks(L"/query /tn \"Alfred\"", &a);
        schtasks(L"/query /tn \"Panel\"", &p);
        if ((a == 0 || p == 0) && createTask()) {
            if (a == 0) schtasks(L"/delete /tn \"Alfred\" /f", NULL);
            if (p == 0) schtasks(L"/delete /tn \"Panel\" /f", NULL);
        } else if (a != 0 && p != 0 && runKeyPresent()) { removeRunKey(); createTask(); }
    }
    else if (what == 0 && runKeyPresent()) { removeRunKey(); createTask(); }   /* upgrade from the first release */
    else if (what == 0 && taskExists()) createTask();  /* keep the installed copy and the task up to date */
    int failed = 0;
    if (what == 1) { removeRunKey(); failed = !createTask(); }
    if (what == 2) {
        removeRunKey();
        schtasks(L"/delete /tn \"Flux\" /f", NULL);
        schtasks(L"/delete /tn \"Alfred\" /f", NULL);
        schtasks(L"/delete /tn \"Panel\" /f", NULL);
        schtasks(L"/delete /tn \"AIOControl\" /f", NULL);
        schtasks(L"/delete /tn \"TitanControl\" /f", NULL);
    }
    PostMessageW(g_hwnd, WM_X_AUTOST, (WPARAM)taskExists(), (LPARAM)failed);
    return 0;
}

static void autostartAsync(int what) { CloseHandle(CreateThread(NULL, 0, autostartThread, (LPVOID)(INT_PTR)what, 0, NULL)); }
