/* Stress test for game/spu_idle.c: five workers share bursts of jobs.
 * Every job must run once, and each must start soon after it was queued.
 *   gcc -O2 -o test_spu_idle.exe tools/test_spu_idle.c -lsynchronization -lwinmm
 *   test_spu_idle.exe          NCAA_SPU_IDLE=0 for the old polling */
#include "../game/spu_idle.c"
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
        } else if (h >= tail) ncaa_spu_idle();
    }
    ncaa_spu_busy(0);
    return 0;
}
static int cmp(const void* a, const void* b) { LONGLONG d = *(LONGLONG*)a - *(LONGLONG*)b; return (d > 0) - (d < 0); }
int main(void)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); timeBeginPeriod(1);
    HANDLE t[5]; for (int i = 0; i < 5; i++) t[i] = CreateThread(0, 0, worker, 0, 0, 0);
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
    stop = 1; WaitForMultipleObjects(5, t, TRUE, 5000);
    int bad = 0; for (int i = 0; i < JOBS; i++) bad += ran[i] != 1;
    qsort(lat, JOBS, sizeof *lat, cmp);
    double us = 1e6 / f.QuadPart;
    printf("jobs %d, wrong %d, start delay us p50 %.1f p99 %.1f max %.0f, cores busy %.2f of 5\n",
           JOBS, bad, lat[JOBS / 2] * us, lat[JOBS * 99 / 100] * us, lat[JOBS - 1] * us, cpu / wall);
    puts(bad ? "FAILED" : "PASS");
    return bad != 0;
}
