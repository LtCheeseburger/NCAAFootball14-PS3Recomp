/* Idle SPU job workers sleep instead of polling (game/spu_idle.c).
 *
 * EA's SPU job kernel (image job_util_job_memcpy) runs on six host threads:
 * five workers with the game's jobs, and one with the sound's.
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
 * Game and sound have a job queue each, and a lookout sees only its own. All
 * six once shared one lookout: while the sound's worker had the post, a job of
 * the game's waited for a sleeper to wake up by itself. At cuts, where the
 * game waits for dozens of small jobs one by one, that made 0.1 s and more.
 *
 * The sound's worker is alone on its queue, so it would be on lookout all the
 * time: a whole core for a job every 5.3 ms. A worker without colleagues polls
 * for ALONE_POLL_US after a job, then looks again every half millisecond.
 *
 * tools/spu_hotfix.py puts the two calls into the lifted kernel.
 * NCAA_SPU_IDLE=0 polls as before. NCAA_SPU_IDLE_LOG=1 prints counts every 10 s. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
void ncaa_spu_lap(uint32_t queue);
void ncaa_spu_busy(int job);
int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended);
#ifdef _WIN32
#include <windows.h>
#include <immintrin.h>
#pragma comment(lib, "synchronization.lib")

#define SLEEP_MS   2
#define SPIN_LAPS  32     /* laps a worker polls before its first sleep */
#define LAP_PAUSES 16     /* the lookout's pause between two laps */
#define ALONE_POLL_US 200
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

typedef struct {
    volatile LONG queue;           /* guest address of the job table, 0 = not in use */
    volatile LONG lookout;         /* a worker is on lookout */
    volatile LONG wake;            /* sleepers wait for this to change */
    volatile LONG sleepers;
    volatile LONG workers;         /* that ever came here */
    char apart[108];               /* on cache lines of its own */
} pool;
static pool s_pools[16];
static __thread pool* t_pool;
static __thread int t_lookout;
static __thread unsigned t_laps;
static volatile LONG s_jobs, s_sleeps, s_timeouts, s_laps;

/* The jobs taken last from each queue, for freeze reports (game/crash_report.cpp). Not in one list: the sound goes on in a
 * freeze, and its job every 5 ms would push the game's out. */
#define NOTES 32
typedef struct { uint32_t record, program, kind, run; volatile LONG64 ended; } job_note;
static job_note s_notes[16][NOTES];
static volatile LONG s_noted[16];
static __thread job_note* t_note;
extern uint8_t* vm_base;

static LONG64 ticks(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static uint32_t guest_word(uint32_t a) { return _byteswap_ulong(*(const uint32_t*)(vm_base + a)); }
static void note_end(void) { if (t_note) { t_note->ended = ticks(); t_note = NULL; } }
static void note_job(uint32_t record)
{
    note_end();
    if (!record || !t_pool) return;
    const int q = (int)(t_pool - s_pools);
    t_note = &s_notes[q][(uint32_t)InterlockedIncrement(&s_noted[q]) % NOTES];
    t_note->ended = 0; t_note->record = record; t_note->run = guest_word(record + 8);
    t_note->program = guest_word(record + 24); t_note->kind = guest_word(record + 28);
}

/* Place i of queue's list: a job's record, program, kind and run, and the performance counter when it ended (0: it has not).
 * Returns 0 if there is no such place, or nothing there. */
int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended)
{
    if (queue < 0 || queue >= 16 || i < 0 || i >= NOTES) return 0;
    const job_note n = s_notes[queue][i];
    if (!n.record) return 0;
    job[0] = n.record; job[1] = n.program; job[2] = n.kind; job[3] = n.run;
    *ended = n.ended;
    return 1;
}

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

/* The workers of one job queue. Out of places (the game has two queues): share one, which is only slower. */
static pool* pool_of(uint32_t queue)
{
    static __thread uint32_t t_queue;
    if (t_pool && t_queue == queue) return t_pool;
    if (t_pool) ncaa_spu_busy(0);           /* leaves the post it had there */
    t_queue = queue;
    enum { N = sizeof s_pools / sizeof *s_pools };
    for (int i = 0; i < N; i++) {
        const LONG q = InterlockedCompareExchange(&s_pools[i].queue, (LONG)queue, 0);
        if (q == 0 || q == (LONG)queue) { t_pool = &s_pools[i]; break; }
    }
    if (!t_pool) t_pool = &s_pools[(queue >> 7) % N];
    InterlockedIncrement(&t_pool->workers);
    return t_pool;
}

/* The lookout has no colleagues. Returns 1 if it slept, for about 0.5 ms (older Windows cannot: it polls). */
static int nap(void)
{
    static LONGLONG poll;
    static __thread LONGLONG t_since;
    static __thread HANDLE t_timer;          /* closed with the process */
    LARGE_INTEGER now;
    if (!poll) { QueryPerformanceFrequency(&now); poll = now.QuadPart * ALONE_POLL_US / 1000000; }
    QueryPerformanceCounter(&now);
    if (++t_laps == 1) t_since = now.QuadPart;
    if (now.QuadPart - t_since < poll) return 0;
    if (!t_timer) {
        t_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!t_timer) t_timer = INVALID_HANDLE_VALUE;
    }
    LARGE_INTEGER due; due.QuadPart = -4000; /* 0.4 ms */
    if (t_timer == INVALID_HANDLE_VALUE || !SetWaitableTimer(t_timer, &due, 0, NULL, NULL, FALSE)) return 0;
    WaitForSingleObject(t_timer, SLEEP_MS);
    InterlockedIncrement(&s_sleeps);
    return 1;
}

/* A lap over the job table at `queue` ended without a job. */
void ncaa_spu_lap(uint32_t queue)
{
    note_end();
    pool* p = pool_of(queue);
    if (!enabled()) return;
    if (!t_lookout) {
        /* Read before trying for the lookout: if the lookout leaves after we
         * fail, it changes this and the wait below returns at once. */
        LONG seen = p->wake;
        if (InterlockedCompareExchange(&p->lookout, 1, 0) == 0) t_lookout = 1;
        else if (++t_laps > SPIN_LAPS) {
            InterlockedIncrement(&p->sleepers);
            if (!WaitOnAddress(&p->wake, &seen, sizeof seen, SLEEP_MS)) InterlockedIncrement(&s_timeouts);
            InterlockedDecrement(&p->sleepers);
            InterlockedIncrement(&s_sleeps);
            return;
        }
    }
    if (t_lookout) {
        s_laps++; log_counts();
        if (p->workers == 1 && nap()) return;
    }
    for (int i = 0; i < LAP_PAUSES; i++) _mm_pause();
}

/* This worker has a job, or is leaving the kernel (0). job is its record's guest address with bit 0 set. A game.dll made
 * before December 27 passes 1. */
void ncaa_spu_busy(int job)
{
    note_job((uint32_t)job & ~1u);
    if (!enabled()) return;
    t_laps = 0;
    if (job) InterlockedIncrement(&s_jobs);
    pool* p = t_pool;
    if (!p) return;
    if (t_lookout) { t_lookout = 0; InterlockedExchange(&p->lookout, 0); }
    if (!p->lookout && p->sleepers) {
        InterlockedIncrement(&p->wake);
        WakeByAddressSingle((void*)&p->wake);
    }
}
#else
void ncaa_spu_lap(uint32_t queue) { (void)queue; }
void ncaa_spu_busy(int job) { (void)job; }
int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended) { (void)queue; (void)i; (void)job; (void)ended; return 0; }
#endif
