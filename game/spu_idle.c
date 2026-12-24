/* Idle SPU job workers sleep instead of polling (game/spu_idle.c).
 *
 * EA's SPU job kernel (image job_util_job_memcpy) runs on five host threads.
 * A worker that finds no eligible job starts over at once: LS 3F01C reads the
 * queue heads, scans the job table, and comes back through 3F120. On the
 * console that costs nothing, an SPU has nothing else to do. Here it is five
 * cores at full load, all on the same cache lines and the same lock.
 *
 * One idle worker stays the lookout and keeps polling, so a new job is seen as
 * fast as before. The others sleep. Whoever takes a job while nobody is on
 * lookout wakes one sleeper, which looks for the next job. A sleep lasts
 * SLEEP_MS at most, so nothing depends on a wake-up arriving.
 *
 * tools/spu_hotfix.py puts the two calls into the lifted kernel.
 * NCAA_SPU_IDLE=0 polls as before. NCAA_SPU_IDLE_LOG=1 prints counts every 10 s. */
#include <stdio.h>
#include <stdlib.h>
void ncaa_spu_idle(void);
void ncaa_spu_busy(int job);
#ifdef _WIN32
#include <windows.h>
#include <immintrin.h>
#pragma comment(lib, "synchronization.lib")

#define SLEEP_MS   2
#define SPIN_LAPS  32     /* laps a worker polls before its first sleep */
#define LAP_PAUSES 16     /* the lookout's pause between two laps */

static volatile LONG s_lookout;    /* a worker is on lookout */
static volatile LONG s_wake;       /* sleepers wait for this to change */
static volatile LONG s_sleepers;
static __thread int t_lookout;
static __thread unsigned t_laps;
static volatile LONG s_jobs, s_sleeps, s_timeouts, s_laps;

static int enabled(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NCAA_SPU_IDLE"); on = !(e && e[0] == '0'); }
    return on;
}
static void log_counts(void)
{
    static int on = -1;
    static volatile LONG64 due;
    if (on < 0) { const char* e = getenv("NCAA_SPU_IDLE_LOG"); on = e && e[0] == '1'; }
    if (!on) return;
    const LONG64 now = (LONG64)GetTickCount64(), d = due;
    if (now < d || InterlockedCompareExchange64(&due, now + 10000, d) != d) return;
    fprintf(stderr, "[spu-idle] jobs %ld, lookout laps %ld, sleeps %ld, of which timed out %ld\n",
            InterlockedExchange(&s_jobs, 0), InterlockedExchange(&s_laps, 0),
            InterlockedExchange(&s_sleeps, 0), InterlockedExchange(&s_timeouts, 0));
}

/* A lap ended without a job. */
void ncaa_spu_idle(void)
{
    if (!enabled()) return;
    if (!t_lookout) {
        /* Read before trying for the lookout: if the lookout leaves after we
         * fail, it changes this and the wait below returns at once. */
        LONG seen = s_wake;
        if (InterlockedCompareExchange(&s_lookout, 1, 0) == 0) t_lookout = 1;
        else if (++t_laps > SPIN_LAPS) {
            InterlockedIncrement(&s_sleepers);
            if (!WaitOnAddress(&s_wake, &seen, sizeof seen, SLEEP_MS)) InterlockedIncrement(&s_timeouts);
            InterlockedDecrement(&s_sleepers);
            InterlockedIncrement(&s_sleeps);
            return;
        }
    }
    if (t_lookout) { s_laps++; log_counts(); }
    for (int i = 0; i < LAP_PAUSES; i++) _mm_pause();
}

/* This worker has a job, or is leaving the kernel. */
void ncaa_spu_busy(int job)
{
    if (!enabled()) return;
    t_laps = 0;
    if (job) InterlockedIncrement(&s_jobs);
    if (t_lookout) { t_lookout = 0; InterlockedExchange(&s_lookout, 0); }
    if (!s_lookout && s_sleepers) {
        InterlockedIncrement(&s_wake);
        WakeByAddressSingle((void*)&s_wake);
    }
}
#else
void ncaa_spu_idle(void) {}
void ncaa_spu_busy(int job) { (void)job; }
#endif
