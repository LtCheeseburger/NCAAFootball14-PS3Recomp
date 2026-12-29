/* Stress test for game/spu_idle.c: five workers share bursts of jobs, beside a
 * sixth with a queue of its own that is idle most of the time, like the sound's.
 * Every job must run once, and each must start soon after it was queued: with
 * one lookout for both queues, half of them waited for a sleep to end.
 * Runs twice: with ncaa_spu_lap (a lookout polls) and with ncaa_spu_rest (all
 * sleep until one of the words they read is written).
 *   gcc -O2 -o test_spu_idle.exe tools/test_spu_idle.c -lsynchronization -lwinmm
 *   test_spu_idle.exe          NCAA_SPU_IDLE=0 for the old polling */
#include "../game/spu_idle.c"
static uint32_t mem[256];
uint8_t* vm_base = (uint8_t*)mem;      /* the game's memory: the heads of the lists; no job here has a record */
/* The toolkit's part: one lock for the watched lines, and a call after each write to one (spu_coherency.c). */
static volatile LONG lines; static spu_coh_watch* watches;
void spu_lockline_lock(void) { while (InterlockedCompareExchange(&lines, 1, 0)) _mm_pause(); }
void spu_lockline_unlock(void) { InterlockedExchange(&lines, 0); }
void spu_coh_watch_add(spu_coh_watch* w, uint32_t ea, void (*wake)(void*), void* of) { w->line = ea & ~127u; w->wake = wake; w->opaque = of; w->next = watches; watches = w; }
static void put(uint32_t ea, uint32_t v)       /* with the lock held */
{
    *(volatile uint32_t*)(vm_base + ea) = v; MemoryBarrier();
    for (spu_coh_watch* w = watches; w; w = w->next) if (w->line == (ea & ~127u)) w->wake(w->opaque);
}
#define LIST  0x100u           /* the game's list, its second list, and the two flags in a line of their own */
#define SOUND 0x200u
static int rest;               /* 1: ncaa_spu_rest */
static void lap(uint32_t list) { if (rest) ncaa_spu_rest(list, list + 16, list + 0x80, list + 0x90); else ncaa_spu_lap(list == LIST ? 0x198FD180u : 0x19A00080u); }
#define JOBS 4000
static volatile LONG head, tail, stop, ran[JOBS];
static LONGLONG queued[JOBS], lat[JOBS];
static LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static DWORD WINAPI worker(LPVOID p)
{
    (void)p;
    while (!stop) {
        LONG h = -1;
        if (*(volatile uint32_t*)(vm_base + LIST + 4)) {
            spu_lockline_lock();
            if (head < tail) { h = head++; if (head == tail) put(LIST + 4, 0); }
            spu_lockline_unlock();
            if (h < 0) continue;
        }
        if (h >= 0) {
            ncaa_spu_busy(1);
            lat[h] = qpc() - queued[h];
            InterlockedIncrement(&ran[h]);
            for (int i = 0; i < 2000; i++) _mm_pause();   /* a short job */
        } else lap(LIST);
    }
    ncaa_spu_busy(0);
    return 0;
}
static LONGLONG late2;
static DWORD WINAPI sound(LPVOID p)
{
    (void)p;
    for (LONGLONG next = qpc(); !stop;) {
        LONGLONG now = qpc();
        if (now < next) { lap(SOUND); continue; }     /* rest: nobody writes, so this one runs into the limit of a sleep */
        ncaa_spu_busy(1);
        if (now - next > late2) late2 = now - next;
        for (int i = 0; i < 20000; i++) _mm_pause();
        next += 53333;                              /* 5.3 ms */
    }
    ncaa_spu_busy(0);
    return 0;
}
static int cmp(const void* a, const void* b) { LONGLONG d = *(LONGLONG*)a - *(LONGLONG*)b; return (d > 0) - (d < 0); }
static int run(int how)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    rest = how; head = tail = stop = 0; late2 = 0; memset((void*)ran, 0, sizeof ran);
    printf("%s: ", rest ? "all sleep" : "one lookout");
    HANDLE t[5]; for (int i = 0; i < 5; i++) t[i] = CreateThread(0, 0, worker, 0, 0, 0);
    HANDLE other = CreateThread(0, 0, sound, 0, 0, 0);
    LONGLONG t0 = qpc();
    for (int n = 0; n < JOBS;) {
        Sleep(2);
        int burst = 1 + (n * 7) % 12;
        for (; burst-- && n < JOBS; n++) { spu_lockline_lock(); queued[n] = qpc(); tail = n + 1; put(LIST + 4, 1); spu_lockline_unlock(); }
    }
    for (int i = 0; head < JOBS && i < 2000; i++) Sleep(1);
    Sleep(5); double wall = (double)(qpc() - t0) / f.QuadPart;
    double cpu = 0; for (int i = 0; i < 5; i++) { FILETIME c, e, k, u; GetThreadTimes(t[i], &c, &e, &k, &u);
        cpu += ((((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e7; }
    { FILETIME c, e, k, u; GetThreadTimes(other, &c, &e, &k, &u);
      printf("the other queue's worker: %.2f cores, slowest start %.0f us\n", ((((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) +
             (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime)) / 1e7 / wall, late2 * 1e6 / f.QuadPart); }
    stop = 1; WaitForMultipleObjects(5, t, TRUE, 5000); WaitForSingleObject(other, 5000);
    int bad = 0; for (int i = 0; i < JOBS; i++) bad += ran[i] != 1;
    qsort(lat, JOBS, sizeof *lat, cmp);
    double us = 1e6 / f.QuadPart;
    printf("jobs %d, wrong %d, start delay us p50 %.1f p99 %.1f max %.0f, cores busy %.2f of 5\n",
           JOBS, bad, lat[JOBS / 2] * us, lat[JOBS * 99 / 100] * us, lat[JOBS - 1] * us, cpu / wall);
    const int late = lat[JOBS * 99 / 100] * us > 1000;
    return bad || late;
}
int main(void)
{
    timeBeginPeriod(1);
    const int bad = run(0) | run(1);
    puts(bad ? "FAILED" : "PASS");
    return bad;
}
