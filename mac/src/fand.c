/* fand.c: Flux's fan helper, the only part that runs as root (a LaunchDaemon, com.flux.fand).
 *
 * It does one thing: hold the fans at the speed Flux asks for, and give them back to macOS. It listens on a Unix socket and
 * takes three one-line commands, from the person at the screen only:
 *     A             all fans back to macOS
 *     S r0 r1 ...   a speed for each fan in rpm; 0 leaves that fan to macOS
 *     Q             nothing changes; only the state
 * and answers one line: "ok <version> <n> then per fan <state> <rpm> <target> <min> <max>, then <hot> <note>".
 *
 * What keeps the Mac safe, whatever Flux does:
 *   - a speed is always held between the fan's own minimum and maximum;
 *   - no word from Flux for 10 seconds (it quit, crashed, the Mac slept): the fans go back to macOS;
 *   - the helper reads the temperatures itself: after 3 seconds at 100 deg C a held fan runs at its maximum, and with no reading it is let go;
 *   - ending in any way gives the fans back; if it is killed, launchd starts it again and it does so then (the marker file). */
#include "smc.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define VER    1
#define MAXFAN 4
#define MARK   "/var/db/com.flux.fand.held"
#ifndef SOCK
#define SOCK   "/var/run/com.flux.fand.sock"
#endif
#define HOT    100.0
#define QUIET_S 10.0

enum { ST_AUTO, ST_TAKING, ST_HELD, ST_FAILED };
static struct { int st; double want, min, max, since; char md[5]; } g_f[MAXFAN];
static int g_n, g_ftst, g_releasing, g_over;
static double g_last, g_hot = NAN;
static char g_key[96][5];
static int g_nkey;
static const char *g_note = "-";
static volatile sig_atomic_t g_end;

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static void k(char *o, int i, const char *s) { snprintf(o, 5, "F%d%s", i, s); }

static void find(void)
{
    double n = smc_num("FNum");
    g_n = isnan(n) || n < 0 ? 0 : n > MAXFAN ? MAXFAN : (int)n;
    for (int i = 0; i < g_n; i++) {
        char a[5];
        k(a, i, "Mn"); g_f[i].min = smc_num(a);
        k(a, i, "Mx"); g_f[i].max = smc_num(a);
        k(g_f[i].md, i, "Md");
        if (isnan(smc_num(g_f[i].md))) k(g_f[i].md, i, "md");             /* newer chips spell it so */
        if (isnan(smc_num(g_f[i].md)) || !(g_f[i].min > 0) || !(g_f[i].max > g_f[i].min) || g_f[i].max > 12000) g_f[i].st = ST_FAILED;
    }
    g_ftst = !isnan(smc_num("Ftst"));
    int c = smc_count();
    for (int i = 0; i < c && g_nkey < 96; i++) {
        char a[5];
        if (!smc_key_at(i, a) || a[0] != 'T' || (a[1] != 'p' && a[1] != 'e' && a[1] != 'g')) continue;
        double t = smc_num(a);
        if (t > 5 && t < 130) memcpy(g_key[g_nkey++], a, 5);
    }
}
static void heat(void)                                    /* the hottest of the chip's own sensors */
{
    double m = NAN;
    for (int i = 0; i < g_nkey; i++) { double t = smc_num(g_key[i]); if (t > 5 && t < 130 && !(t <= m)) m = t; }
    g_hot = m;
    static double since;                                  /* hot: for 3 seconds, not for one spike; over again below 93 */
    if (!(m >= HOT)) since = 0; else if (!since) since = now();
    if (since && now() - since >= 3) g_over = 1;
    if (g_over && m < 93) { g_over = 0; if (!strcmp(g_note, "hot")) g_note = "-"; }
}
static int manual(int i) { return smc_num(g_f[i].md) == 1; }

static void hold(int i)                                   /* once a tick: take the fan, or keep it */
{
    double rpm = g_f[i].want;
    if (g_over) { rpm = g_f[i].max; g_note = "hot"; }
    if (rpm < g_f[i].min) rpm = g_f[i].min;
    if (rpm > g_f[i].max) rpm = g_f[i].max;
    if (!manual(i)) {
        if (g_f[i].st != ST_TAKING) { g_f[i].st = ST_TAKING; g_f[i].since = now(); }
        smc_put(g_f[i].md, 1);
        if (!manual(i)) {                                 /* M3 and M4: macOS has to let go first; it takes some seconds */
            if (g_ftst) smc_put("Ftst", 1);
            if (now() - g_f[i].since > 25) { g_f[i].st = ST_FAILED; g_f[i].want = 0; g_releasing = 1; g_note = "refused"; }
            return;
        }
    }
    char a[5];
    k(a, i, "Tg");
    double is = smc_num(a);
    if (!(fabs(is - rpm) < 1)) smc_put(a, rpm);
    is = smc_num(a);
    g_f[i].st = fabs(is - rpm) < 25 ? ST_HELD : ST_TAKING;
    if (g_f[i].st == ST_HELD) g_f[i].since = now();
    else if (now() - g_f[i].since > 25) { g_f[i].st = ST_FAILED; g_f[i].want = 0; g_releasing = 1; g_note = "refused"; }
}
static int letgo(void)                                    /* every fan nobody asks for goes back to macOS; 1 when that is so */
{
    int ok = 1, held = 0;
    for (int i = 0; i < g_n; i++) {
        if (g_f[i].want > 0) { held = 1; continue; }
        if (manual(i)) { smc_put(g_f[i].md, 0); if (manual(i)) ok = 0; }
        if (g_f[i].st != ST_FAILED) g_f[i].st = ST_AUTO;
    }
    if (!held && g_ftst && smc_num("Ftst") != 0) { smc_put("Ftst", 0); if (smc_num("Ftst") != 0) ok = 0; }
    if (!held && ok) unlink(MARK);
    return ok;
}
static void allauto(void) { for (int i = 0; i < g_n; i++) g_f[i].want = 0; g_releasing = 1; }

static void tick(void)
{
    int any = 0;
    for (int i = 0; i < g_n; i++) if (g_f[i].want > 0) any = 1;
    if (any && now() - g_last > QUIET_S) { allauto(); g_note = "silent"; any = 0; }
    if (any) {
        heat();
        if (isnan(g_hot)) { allauto(); g_note = "nosensor"; any = 0; }
    }
    for (int i = 0; i < g_n; i++) if (g_f[i].want > 0) hold(i);
    int left = 0;
    for (int i = 0; i < g_n; i++) if (g_f[i].want <= 0 && g_f[i].st != ST_AUTO && g_f[i].st != ST_FAILED) left = 1;
    if (g_releasing || left) g_releasing = !letgo();
}
static int allowed(int fd)                                /* root, or whoever is logged in at the screen */
{
    uid_t u; gid_t g;
    struct stat s;
    if (getpeereid(fd, &u, &g)) return 0;
    return u == 0 || (!stat("/dev/console", &s) && s.st_uid == u);
}
static void serve(int s)
{
    int c = accept(s, NULL, NULL);
    if (c < 0) return;
    struct timeval tv = { 0, 300000 };
    int one = 1;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    char b[128];
    ssize_t n = allowed(c) ? recv(c, b, sizeof b - 1, 0) : -1;
    if (n > 0) {
        b[n] = 0;
        if (b[0] == 'A') { allauto(); g_note = "-"; g_last = now(); for (int i = 0; i < g_n; i++) if (g_f[i].max > g_f[i].min && g_f[i].max <= 12000) g_f[i].st = ST_AUTO; }
        else if (b[0] == 'S') {
            char *p = b + 1, *e;
            double r[MAXFAN];
            int m = 0, bad = 0;
            while (m < g_n) { r[m] = strtod(p, &e); if (e == p) break; if (!isfinite(r[m]) || r[m] < 0) bad = 1; p = e; m++; }
            if (m == g_n && !bad) {
                int any = 0;
                double top = 0;                           /* M3 and M4: once macOS has let go, it may look after neither fan. One that
                                                             isn't asked for then turns like the fastest that is */
                for (int i = 0; i < g_n; i++) if (r[i] > 0 && g_f[i].max > g_f[i].min) { double p1 = (r[i] - g_f[i].min) / (g_f[i].max - g_f[i].min); if (p1 > top) top = p1; any = 1; }
                if (any && g_ftst) for (int i = 0; i < g_n; i++) if (r[i] <= 0) r[i] = g_f[i].min + (g_f[i].max - g_f[i].min) * (top > 1 ? 1 : top);
                any = 0;
                for (int i = 0; i < g_n; i++) {
                    if (g_f[i].st == ST_FAILED) continue;   /* the same wish again doesn't try forever: A first */
                    g_f[i].want = r[i];
                    if (r[i] > 0) any = 1;
                }
                if (any && access(MARK, F_OK)) { FILE *f = fopen(MARK, "w"); if (f) fclose(f); }
                g_last = now();
                if (strcmp(g_note, "refused") && strcmp(g_note, "hot")) g_note = "-";
            }
        }
        char o[400];
        int l = snprintf(o, sizeof o, "ok %d %d", VER, g_n);
        for (int i = 0; i < g_n; i++) {
            char a[5], t[5];
            k(a, i, "Ac"); k(t, i, "Tg");
            l += snprintf(o + l, sizeof o - (size_t)l, " %d %.0f %.0f %.0f %.0f", g_f[i].st, smc_num(a), smc_num(t), g_f[i].min, g_f[i].max);
        }
        l += snprintf(o + l, sizeof o - (size_t)l, " %.1f %s\n", g_hot, g_note);
        send(c, o, (size_t)l, 0);
    }
    close(c);
}
static void onsig(int s) { (void)s; g_end = 1; }

int main(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onsig;
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    if (!smc_open()) { sleep(10); return 1; }
    find();
    if (!access(MARK, F_OK)) g_releasing = 1;             /* the last run ended with a fan held */
    unlink(SOCK);
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strlcpy(a.sun_path, SOCK, sizeof a.sun_path);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || chmod(SOCK, 0666) || listen(s, 8)) return 1;
    double next = 0;
    while (!g_end) {
        int any = g_releasing;
        for (int i = 0; i < g_n; i++) if (g_f[i].want > 0) any = 1;
        struct pollfd p = { s, POLLIN, 0 };
        int r = poll(&p, 1, any ? 250 : -1);              /* nothing held: it sleeps until Flux speaks */
        if (r > 0) serve(s);
        if (now() >= next) { if (any || r > 0) tick(); next = now() + 0.25; }
    }
    for (int i = 0; i < g_n; i++) g_f[i].want = 0;
    for (int t = 0; t < 20 && !letgo(); t++) usleep(100000);
    unlink(SOCK);
    return 0;
}
