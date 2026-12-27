/* Stress test for game/spu_idle.c: five workers share bursts of jobs, beside a
 * sixth with a queue of its own that is idle most of the time, like the sound's.
 * Every job must run once, and each must start soon after it was queued: with
 * one lookout for both queues, half of them waited for a sleep to end.
 *   gcc -O2 -o test_spu_idle.exe tools/test_spu_idle.c -lsynchronization -lwinmm
 *   test_spu_idle.exe          NCAA_SPU_IDLE=0 for the old polling */
#include "../game/spu_idle.c"
uint8_t* vm_base;      /* the game's memory: not read, no job here has a record */
#define JOBS 4000
static volatile LONG head, tail, stop, ran[JOBS];
static LONGLONG queued[JOBS], lat[JOBS];
static LONGLONG qpc(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static DWORD WINAPI worker(LPVOID p)
{
    (void)p;
    while (!stop) {
        LONG h = head;
        if (h < tail && InterlockedCompareExchange(&head, h + 1, h) == h) {
            ncaa_spu_busy(1);
            lat[h] = qpc() - queued[h];
            InterlockedIncrement(&ran[h]);
            for (int i = 0; i < 2000; i++) _mm_pause();   /* a short job */
        } else if (h >= tail) ncaa_spu_lap(0x198FD180u);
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
        if (now < next) { ncaa_spu_lap(0x19A00080u); continue; }
        ncaa_spu_busy(1);
        if (now - next > late2) late2 = now - next;
        for (int i = 0; i < 20000; i++) _mm_pause();
        next += 53333;                              /* 5.3 ms */
    }
    ncaa_spu_busy(0);
    return 0;
}
static int cmp(const void* a, const void* b) { LONGLONG d = *(LONGLONG*)a - *(LONGLONG*)b; return (d > 0) - (d < 0); }
int main(void)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); timeBeginPeriod(1);
    HANDLE t[5]; for (int i = 0; i < 5; i++) t[i] = CreateThread(0, 0, worker, 0, 0, 0);
    HANDLE other = CreateThread(0, 0, sound, 0, 0, 0);
    LONGLONG t0 = qpc();
    for (int n = 0; n < JOBS;) {
        Sleep(2);
        int burst = 1 + (n * 7) % 12;
        for (; burst-- && n < JOBS; n++) { queued[n] = qpc(); InterlockedExchange(&tail, n + 1); }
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
    puts(bad || late ? "FAILED" : "PASS");
    return bad || late;
}
