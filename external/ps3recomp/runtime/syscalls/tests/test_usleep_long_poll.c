/* PS3_USLEEP_SPIN_US (sys_timer.c): a long poll with usleep(50) gives its core
 * back, while short waits and lone sleeps stay exact. Windows only.
 *
 * gcc -std=gnu17 -O2 -I include -I runtime/syscalls
 *   runtime/syscalls/tests/test_usleep_long_poll.c -ffunction-sections
 *   -fdata-sections -Wl,--gc-sections -lwinmm -o test_usleep_long_poll.exe
 * Argument "off" checks the default. The setting is read once per process. */
#include "../sys_timer.c"
#include <stdio.h>
#include <mmsystem.h>
uint8_t* vm_base;
/* lv2_guest_store.h: no SPU has reserved anything here. */
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
void spu_coh_notify_write(uint32_t addr) { (void)addr; }
sys_event_queue_info g_sys_event_queues[SYS_EVENT_QUEUE_MAX];
void ppu_log_host_chain(const char* why) { (void)why; }
void ppu_thread_note_block(uint64_t id) { (void)id; }
unsigned long long ps3_qpc_us(void) { return 1; }
static double now_us(void) { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return t.QuadPart * 1e6 / f.QuadPart; }
static double cpu_us(void)
{
    FILETIME c, e, k, u; GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u);
    return (((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 10.0;
}
static void work_us(double us) { double t = now_us(); while (now_us() - t < us) {} }
static int fails;
static void check(int ok, const char* what) { printf("[%s] %s\n", ok ? "PASS" : "FAIL", what); fails += !ok; }
int main(int argc, char** argv)
{
    const int off = argc > 1 && !strcmp(argv[1], "off");
    _putenv_s("PS3_USLEEP_SPIN_US", off ? "" : "200");
    timeBeginPeriod(1);
    static ppu_context c; c.gpr[3] = 50;
    /* The first 60 calls each print a line, which takes longer than the sleep. */
    for (int i = 0; i < 61; i++) { c.gpr[3] = 1; sys_timer_usleep(&c); }
    work_us(500);

    /* Waits that end within the limit: 3 sleeps, then real work. */
    double worst = 0, t;
    int late = 0;
    for (int i = 0; i < 200; i++) {
        t = now_us(); for (int k = 0; k < 3; k++) { c.gpr[3] = 50; sys_timer_usleep(&c); }
        t = now_us() - t; if (t > worst) worst = t; late += t > 250; work_us(300);
    }
    printf("       short waits of 150 us: worst %.0f us, %d of 200 over 250 us\n", worst, late);
    check(late <= 10, "short waits stay exact");

    /* One long poll of two seconds. */
    t = now_us(); double cpu = cpu_us(); int n = 0;
    while (now_us() - t < 2e6) { c.gpr[3] = 50; sys_timer_usleep(&c); n++; }
    const double load = (cpu_us() - cpu) / (now_us() - t);
    printf("       long poll: %d sleeps, %.0f us each, %.0f%% of a core\n", n, 2e6 / n, load * 100);
    if (off) check(load > 0.5, "default: a long poll holds its core");
    else { check(load < 0.2, "a long poll gives its core back"); check(2e6 / n < 1200, "and still looks about every half millisecond"); }
    puts(fails ? "FAILED" : "PASS");
    return fails != 0;
}
