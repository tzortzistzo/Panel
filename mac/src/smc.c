/* smc.c: see smc.h */
#include "smc.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <math.h>
#include <string.h>

typedef struct {
    uint32_t key;
    struct { uint8_t major, minor, build, reserved; uint16_t release; } vers;
    struct { uint16_t version, length; uint32_t cpu, gpu, mem; } limit;
    struct { uint32_t size, type; uint8_t attr; } info;
    uint8_t result, status, data8;
    uint32_t data32;
    uint8_t bytes[32];
} Smc;
_Static_assert(sizeof(Smc) == 80, "the SMC driver takes 80 bytes");

static io_connect_t g_c;
int smc_open(void)
{
    if (g_c) return 1;
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"));
    if (!s) return 0;
    kern_return_t r = IOServiceOpen(s, mach_task_self(), 0, &g_c);
    IOObjectRelease(s);
    if (r != KERN_SUCCESS) g_c = 0;
    return g_c != 0;
}
static int call(Smc *in, Smc *out)
{
    size_t n = sizeof *out;
    memset(out, 0, sizeof *out);
    return g_c && IOConnectCallStructMethod(g_c, 2, in, sizeof *in, out, &n) == KERN_SUCCESS && out->result == 0;
}
static uint32_t code(const char *k) { return (uint32_t)(uint8_t)k[0] << 24 | (uint32_t)(uint8_t)k[1] << 16 | (uint32_t)(uint8_t)k[2] << 8 | (uint8_t)k[3]; }
static void name(uint32_t c, char k[5]) { k[0] = (char)(c >> 24); k[1] = (char)(c >> 16); k[2] = (char)(c >> 8); k[3] = (char)c; k[4] = 0; }

static int info(const char *key, Smc *out)
{
    Smc in;
    memset(&in, 0, sizeof in);
    in.key = code(key); in.data8 = 9;
    return call(&in, out) && out->info.size > 0 && out->info.size <= 32;
}
int smc_get(const char *key, SmcVal *v)
{
    Smc in, i, o;
    if (!info(key, &i)) return 0;
    memset(&in, 0, sizeof in);
    in.key = code(key); in.info.size = i.info.size; in.data8 = 5;
    if (!call(&in, &o)) return 0;
    name(i.info.type, v->type);
    v->size = (int)i.info.size;
    memcpy(v->b, o.bytes, 32);
    return 1;
}
double smc_num(const char *key)
{
    SmcVal v;
    if (!smc_get(key, &v)) return NAN;
    if (!strcmp(v.type, "flt ") && v.size == 4) { float f; memcpy(&f, v.b, 4); return f; }
    if (!strcmp(v.type, "ioft") && v.size == 8) { uint64_t q; memcpy(&q, v.b, 8); return (double)q / 65536.0; }
    if (!strcmp(v.type, "ui8 ") || !strcmp(v.type, "flag") || !strcmp(v.type, "hex_")) return v.b[0];
    if (!strcmp(v.type, "si8 ")) return (int8_t)v.b[0];
    if (!strcmp(v.type, "ui16")) { uint16_t w; memcpy(&w, v.b, 2); return w; }
    if (!strcmp(v.type, "ui32")) { uint32_t w; memcpy(&w, v.b, 4); return w; }
    return NAN;
}
int smc_put(const char *key, double x)
{
    Smc in, i, o;
    if (!info(key, &i)) return 0;
    memset(&in, 0, sizeof in);
    in.key = code(key); in.info.size = i.info.size; in.data8 = 6;
    char t[5];
    name(i.info.type, t);
    if (!strcmp(t, "flt ") && i.info.size == 4) { float f = (float)x; memcpy(in.bytes, &f, 4); }
    else if (i.info.size == 1 && x >= 0 && x <= 255) in.bytes[0] = (uint8_t)x;
    else return 0;
    return call(&in, &o);
}
int smc_count(void)
{
    SmcVal v;
    if (!smc_get("#KEY", &v) || v.size != 4) return 0;
    uint32_t be = (uint32_t)v.b[0] << 24 | (uint32_t)v.b[1] << 16 | (uint32_t)v.b[2] << 8 | v.b[3], le;
    memcpy(&le, v.b, 4);
    uint32_t n = be < le ? be : le;              /* the byte order that gives a sensible count */
    return n < 20000 ? (int)n : 0;
}
int smc_key_at(int i, char key[5])
{
    Smc in, o;
    memset(&in, 0, sizeof in);
    in.data8 = 8; in.data32 = (uint32_t)i;
    if (!call(&in, &o) || !o.key) return 0;
    name(o.key, key);
    return 1;
}
