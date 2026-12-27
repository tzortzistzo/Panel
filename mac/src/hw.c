/* hw.c: see hw.h */
#include "hw.h"
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <string.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/un.h>
#include <unistd.h>

int hw_procs(ProcS *out, int max)
{
    static pid_t pids[8192];
    static mach_timebase_info_data_t tb;
    static pid_t (*respOf)(pid_t);
    if (!tb.denom) { mach_timebase_info(&tb); *(void **)&respOf = dlsym(RTLD_DEFAULT, "responsibility_get_pid_responsible_for_pid"); }
    int n = proc_listallpids(pids, sizeof pids), k = 0;
    for (int i = 0; i < n && k < max; i++) {
        struct rusage_info_v6 r;
        if (pids[i] <= 0 || proc_pid_rusage(pids[i], RUSAGE_INFO_V6, (rusage_info_t *)&r)) continue;
        ProcS *p = &out[k++];
        memset(p, 0, sizeof *p);
        p->pid = pids[i];
        p->resp = respOf ? respOf(pids[i]) : pids[i];
        if (p->resp <= 0) p->resp = p->pid;
        p->cpu_ns = (r.ri_user_time + r.ri_system_time) * tb.numer / tb.denom;
        p->energy_nj = r.ri_energy_nj;
        p->mem = r.ri_phys_footprint;
        if (proc_name(pids[i], p->name, sizeof p->name) <= 0) strlcpy(p->name, "?", sizeof p->name);
    }
    return k;
}

/* the drive's own SMART log, through the NVMe driver's plug-in (as smartmontools reads it) */
#define kSmartUser CFUUIDGetConstantUUIDWithBytes(NULL, 0xAA, 0x0F, 0xA6, 0xF9, 0xC2, 0xD6, 0x45, 0x7F, 0xB1, 0x0B, 0x59, 0xA1, 0x32, 0x53, 0x29, 0x2F)
#define kSmartIf   CFUUIDGetConstantUUIDWithBytes(NULL, 0xCC, 0xD1, 0xDB, 0x19, 0xFD, 0x9A, 0x4D, 0xAF, 0xBF, 0x95, 0x12, 0x45, 0x4B, 0x23, 0x0A, 0xB6)
typedef struct {
    IUNKNOWN_C_GUTS;
    UInt16 version, revision;
    IOReturn (*SMARTReadData)(void *self, void *log);
} SmartIf;
static double u128(const uint8_t *b) { double x = 0; for (int i = 15; i >= 0; i--) x = x * 256 + b[i]; return x; }
void hw_ssd(SsdS *s)
{
    memset(s, 0, sizeof *s);
    CFMutableDictionaryRef m = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFMutableDictionaryRef p = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(p, CFSTR("NVMe SMART Capable"), kCFBooleanTrue);
    CFDictionarySetValue(m, CFSTR(kIOPropertyMatchKey), p);
    CFRelease(p);
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, m, &it) != KERN_SUCCESS) return;
    io_service_t sv;
    while (!s->ok && (sv = IOIteratorNext(it))) {
        IOCFPlugInInterface **pi = NULL;
        SInt32 score = 0;
        if (IOCreatePlugInInterfaceForService(sv, kSmartUser, kIOCFPlugInInterfaceID, &pi, &score) == KERN_SUCCESS && pi) {
            SmartIf **sm = NULL;
            if ((*pi)->QueryInterface(pi, CFUUIDGetUUIDBytes(kSmartIf), (LPVOID *)&sm) == S_OK && sm) {
                uint8_t b[512];
                memset(b, 0, sizeof b);
                if ((*sm)->SMARTReadData(sm, b) == kIOReturnSuccess) {
                    s->crit = b[0]; s->temp = (b[1] | b[2] << 8) - 273; s->spare = b[3]; s->spareMin = b[4]; s->used = b[5];
                    s->readTB = u128(b + 32) * 512000 / 1e12; s->writtenTB = u128(b + 48) * 512000 / 1e12;
                    s->hours = (uint64_t)u128(b + 128); s->unsafe = (uint64_t)u128(b + 144); s->media = (uint64_t)u128(b + 160);
                    s->ok = s->spare > 0 || s->writtenTB > 0;
                }
                (*sm)->Release(sm);
            }
            IODestroyPlugInInterface(pi);
        }
        IOObjectRelease(sv);
    }
    IOObjectRelease(it);
}

int hw_cores(double *busy, int max)
{
    static uint32_t was[64][4];
    natural_t n = 0;
    processor_info_array_t a = NULL;
    mach_msg_type_number_t c = 0;
    if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &n, &a, &c) != KERN_SUCCESS) return 0;
    int k = (int)n < max ? (int)n : max;
    if (k > 64) k = 64;
    for (int i = 0; i < k; i++) {
        uint32_t *t = (uint32_t *)a + i * CPU_STATE_MAX, all = 0, idle = t[CPU_STATE_IDLE] - was[i][CPU_STATE_IDLE];
        for (int j = 0; j < 4; j++) { all += t[j] - was[i][j]; was[i][j] = t[j]; }
        busy[i] = all ? 1.0 - (double)idle / all : 0;
    }
    vm_deallocate(mach_task_self(), (vm_address_t)a, c * sizeof(integer_t));
    return k;
}
int hw_mem(double *used, double *app, double *wired, double *compressed, double *cached, double *total)
{
    vm_statistics64_data_t v;
    mach_msg_type_number_t c = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&v, &c) != KERN_SUCCESS) return 0;
    double pg = (double)vm_kernel_page_size / 1073741824.0;
    uint64_t t = 0; size_t l = sizeof t;
    sysctlbyname("hw.memsize", &t, &l, NULL, 0);
    *total = (double)t / 1073741824.0;
    *app = ((double)v.internal_page_count - v.purgeable_count) * pg;
    *wired = v.wire_count * pg;
    *compressed = v.compressor_page_count * pg;
    *cached = ((double)v.external_page_count + v.purgeable_count) * pg;
    *used = *app + *wired + *compressed;
    return 1;
}
int hw_fand(const char *cmd, char *out, int cap)
{
    int s = socket(AF_UNIX, SOCK_STREAM, 0), one = 1, ok = 0;
    if (s < 0) return 0;
    struct sockaddr_un a;
    struct timeval tv = { 1, 0 };
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strlcpy(a.sun_path, "/var/run/com.flux.fand.sock", sizeof a.sun_path);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    if (!connect(s, (struct sockaddr *)&a, sizeof a) && send(s, cmd, strlen(cmd), 0) > 0) {
        ssize_t n = recv(s, out, (size_t)cap - 1, 0);
        if (n > 3 && !strncmp(out, "ok ", 3)) { out[n] = 0; ok = 1; }
    }
    close(s);
    return ok;
}
