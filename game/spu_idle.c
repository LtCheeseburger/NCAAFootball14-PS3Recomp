/* Idle SPU job workers sleep instead of polling (game/spu_idle.c).
 *
 * EA's SPU job kernel (image job_util_job_memcpy) runs on six host threads:
 * five workers with the game's jobs, and one with the sound's.
 * A worker that finds no eligible job starts over at once: LS 3F01C reads the
 * queue heads, scans the job table, and comes back through 3F120. On the
 * console that costs nothing, an SPU has nothing else to do. Here it is five
 * cores at full load, all on the same cache lines and the same lock.
 *
 * Since December 28 all idle workers sleep. Every lap reads the same few words:
 * the heads of the two job lists, "the job table has changed" and "stop". The
 * toolkit reports each write to their lines (spu_coh_watch), so a worker sleeps
 * until one of them changes, and is woken only when there is something to take.
 * A sleep lasts REST_MS at most, so nothing depends on a wake-up arriving.
 *
 * A game.dll made before that calls ncaa_spu_lap, which does not know the words:
 * one idle worker stays the lookout and keeps polling, and the others sleep.
 * Whoever takes a job while nobody is on lookout wakes one sleeper, which looks
 * for the next job. NCAA_SPU_IDLE=1 asks for this in a new one.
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
 * tools/spu_hotfix.py puts the calls into the lifted kernel.
 * NCAA_SPU_IDLE=0 polls as before. NCAA_SPU_IDLE_LOG=1 prints counts every 10 s.
 * NCAA_SPU_JOBS=<file> writes the start and end of every job (tools/spu_jobs.py). NCAA_SPU_IDLE=ab, for tests, polls and
 * sleeps in turns of 5 s, so that both are measured in one match. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
void ncaa_spu_lap(uint32_t queue);
void ncaa_spu_rest(uint32_t list0, uint32_t list1, uint32_t changed, uint32_t stop);
void ncaa_spu_busy(int job);
int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended);
#ifdef _WIN32
#include <windows.h>
#include <immintrin.h>
#pragma comment(lib, "synchronization.lib")

/* runtime/spu/spu_coherency.h, which needs the toolkit's folders: the test compiles this file alone. */
typedef struct spu_coh_watch { uint32_t line; void (*wake)(void*); void* opaque; struct spu_coh_watch* next; } spu_coh_watch;
void spu_lockline_lock(void); void spu_lockline_unlock(void);
void spu_coh_watch_add(spu_coh_watch* watch, uint32_t ea, void (*wake)(void*), void* opaque);

#define REST_MS    5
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
    volatile LONG events;          /* writes to the words below */
    volatile LONG watched;         /* 1: being set up, 2: the words are watched */
    volatile LONG idle2;           /* word[2] when a worker last found nothing to take: that value is not work */
    volatile LONG idle_ok;         /* ... for as long as the word has not been seen with another value. Both change under the toolkit's lock */
    uint32_t word[4];              /* the guest addresses that are 0 while there is nothing to do */
    char apart[76];                /* on cache lines of its own */
    spu_coh_watch watch[4];
} pool;
static pool s_pools[16];
static __thread pool* t_pool;
static __thread int t_lookout;
static __thread unsigned t_laps;
static __thread LONG t_seen;       /* events when this lap began */
static __thread int t_overslept;   /* the last sleep ended by its limit */
static volatile LONG s_jobs, s_sleeps, s_timeouts, s_laps, s_missed, s_futile, s_nonzero[4];
static __thread int t_woken;       /* woken from a sleep and no job taken since */

/* The jobs taken last from each queue, for freeze reports (game/crash_report.cpp). Not in one list: the sound goes on in a
 * freeze, and its job every 5 ms would push the game's out. */
#define NOTES 32
typedef struct { uint32_t record, program, kind, run; volatile LONG64 ended; } job_note;
typedef struct { LONG64 start, end; uint32_t program, record; uint16_t queue, worker; uint32_t polls; } job_time;     /* 32 bytes, as in the file */
#define TIMES (1 << 21)     /* about 11 minutes of a match */
static job_time* s_times; static volatile LONG s_ntimes, s_nworkers;
static __thread job_time t_time; static __thread int t_worker;
static int enabled(void);
static job_note s_notes[16][NOTES];
static volatile LONG s_noted[16];
static __thread job_note* t_note;
extern uint8_t* vm_base;

static LONG64 ticks(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static uint32_t guest_word(uint32_t a) { return _byteswap_ulong(*(const uint32_t*)(vm_base + a)); }
static DWORD WINAPI write_times(LPVOID file)
{
    FILE* f = fopen((const char*)file, "wb"); if (!f) { fprintf(stderr, "[spu-idle] cannot write %s\n", (const char*)file); return 0; }
    LARGE_INTEGER q; QueryPerformanceFrequency(&q); fwrite(&q.QuadPart, 8, 1, f);
    for (LONG done = 0; done < TIMES; ) {
        Sleep(1000);
        LONG n = s_ntimes; if (n > TIMES) n = TIMES;
        while (done < n && s_times[done].end) fwrite(&s_times[done++], sizeof *s_times, 1, f);       /* end is written last */
        fflush(f);
    }
    return 0;
}
static int timing(void)
{
    static volatile LONG on = -1;
    if (on < 0) {
        static volatile LONG first; if (InterlockedExchange(&first, 1)) return 0;
        static char file[MAX_PATH]; const char* e = getenv("NCAA_SPU_JOBS");
        if (e && *e) { strncpy(file, e, sizeof file - 1); s_times = VirtualAlloc(NULL, sizeof(job_time) * TIMES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
        if (s_times) { HANDLE h = CreateThread(NULL, 0, write_times, file, 0, NULL); if (h) CloseHandle(h); }
        on = s_times != NULL;
    }
    return on > 0;
}
static void note_end(void)
{
    if (!t_note) return;
    const LONG64 now = ticks(); t_note->ended = now; t_note = NULL;
    if (!t_time.start) return;
    const LONG i = InterlockedIncrement(&s_ntimes) - 1;
    if (i < TIMES) { job_time* t = &s_times[i]; t->start = t_time.start; t->program = t_time.program; t->record = t_time.record;
                     t->queue = t_time.queue; t->worker = (uint16_t)t_worker; t->polls = t_time.polls; MemoryBarrier(); t->end = now; }
    t_time.start = 0;
}
static void note_job(uint32_t record)
{
    note_end();
    if (!record || !t_pool) return;
    const int q = (int)(t_pool - s_pools);
    t_note = &s_notes[q][(uint32_t)InterlockedIncrement(&s_noted[q]) % NOTES];
    t_note->ended = 0; t_note->record = record; t_note->run = guest_word(record + 8);
    t_note->program = guest_word(record + 24); t_note->kind = guest_word(record + 28);
    if (timing()) {
        if (!t_worker) t_worker = (int)InterlockedIncrement(&s_nworkers);
        t_time.program = t_note->program ? t_note->program : t_note->kind; t_time.record = record; t_time.queue = (uint16_t)q; t_time.polls = !enabled(); t_time.start = ticks();
    }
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
    if (on < 0) { const char* e = getenv("NCAA_SPU_IDLE"); on = e && e[0] == 'a' ? 2 : !(e && e[0] == '0'); }
    return on == 2 ? (int)(GetTickCount64() / 5000 & 1) : on;
}
static int resting(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NCAA_SPU_IDLE"); on = !(e && (e[0] == '0' || e[0] == '1')); }
    return on;
}
/* Laps before a sleep, about 1 us each: a sleep and its wake-up take 10 to 30 us, and jobs come in rows. With few processors
 * the core is worth more to another thread. */
static unsigned rest_laps(void)
{
    static unsigned n;
    if (!n) { SYSTEM_INFO si; GetSystemInfo(&si); DWORD_PTR own = 0, all = 0; unsigned c = 0;
              if (GetProcessAffinityMask(GetCurrentProcess(), &own, &all)) for (; own; own &= own - 1) c++;
              n = (c ? c : si.dwNumberOfProcessors) <= 8 ? 4 : SPIN_LAPS; }
    return n;
}
static void log_counts(void)
{
    static int on = -1;
    static volatile LONG64 due;
    if (on < 0) { const char* e = getenv("NCAA_SPU_IDLE_LOG"); on = e && e[0] == '1'; }
    if (!on) return;
    const LONG64 now = (LONG64)GetTickCount64(), d = due;
    if (now < d || InterlockedCompareExchange64(&due, now + 10000, d) != d) return;
    fprintf(stderr, "[spu-idle] jobs %ld, lookout laps %ld, sleeps %ld, of which timed out %ld, found a job then %ld | woken for nothing %ld | at a sleep not 0: lists %ld %ld, table count %ld, stop %ld\n",
            InterlockedExchange(&s_jobs, 0), InterlockedExchange(&s_laps, 0),
            InterlockedExchange(&s_sleeps, 0), InterlockedExchange(&s_timeouts, 0), InterlockedExchange(&s_missed, 0), InterlockedExchange(&s_futile, 0),
            InterlockedExchange(&s_nonzero[0], 0), InterlockedExchange(&s_nonzero[1], 0), InterlockedExchange(&s_nonzero[2], 0), InterlockedExchange(&s_nonzero[3], 0));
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

/* NCAA_SPU_WAKE=old: every word that is not 0 counts as work, and a worker circles the table before it sleeps, as before
 * 2026-12-30. */
static int smart(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("NCAA_SPU_WAKE"); on = !(e && e[0] == 'o'); }
    return on;
}
/* Is there something to take? The third word counts the table's entries that can be claimed, and it stays above 0 while
 * the entries left are ones these workers do not take. Measured in a match: 6,500 sleeps a second for 3,900 jobs, because
 * every write to a watched line and every job taken woke a worker that found nothing. The value a worker saw when it found
 * nothing is not work; any other value is. */
static int work_waits(const pool* p)
{
    for (int i = 0; i < 4; i++) {
        if (!p->word[i]) continue;
        const uint32_t v = *(const volatile uint32_t*)(vm_base + p->word[i]);
        if (v && !(i == 2 && p->idle_ok && (LONG)v == p->idle2 && smart())) return 1;
    }
    return 0;
}
/* How long a worker watches the pool's counter before it sleeps, in counter ticks. A sleep and its wake-up cost 10 to 30 us,
 * and jobs come in rows; with few processors the core is worth more to another thread. */
static LONGLONG watch_ticks(void)
{
    static LONGLONG n = -1;
    if (n < 0) { LARGE_INTEGER f; DWORD_PTR own = 0, all = 0; unsigned c = 0; QueryPerformanceFrequency(&f);
                 if (GetProcessAffinityMask(GetCurrentProcess(), &own, &all)) for (; own; own &= own - 1) c++;
                 n = f.QuadPart * (c && c <= 4 ? 3 : c && c <= 8 ? 6 : 12) / 1000000; }
    return n;
}
/* One of the words was written. Called under the toolkit's lock, after the write. */
static void word_written(void* of)
{
    pool* p = (pool*)of;
    InterlockedIncrement(&p->events);          /* before sleepers is read: a worker counts itself, then looks at events */
    /* The count has another value than the one a worker found nothing with: from here on any value is work again, that
     * one too (1, then 0, then 1 is a new entry). */
    if (p->idle_ok && p->word[2] && (LONG)*(const volatile uint32_t*)(vm_base + p->word[2]) != p->idle2) p->idle_ok = 0;
    if (p->sleepers && work_waits(p)) WakeByAddressSingle((void*)&p->events);
}
static int watch_words(pool* p, uint32_t list0, uint32_t list1, uint32_t changed, uint32_t stop)
{
    if (p->watched == 2) return p->word[0] == list0 + 4u;
    if (!list0 || InterlockedCompareExchange(&p->watched, 1, 0) != 0) return 0;
    /* A list is a counter and, behind it, the first entry. */
    p->word[0] = list0 + 4u; p->word[1] = list1 ? list1 + 4u : 0; p->word[2] = changed; p->word[3] = stop;
    spu_lockline_lock();
    for (int i = 0; i < 4; i++) {
        int again = !p->word[i];
        for (int k = 0; k < i; k++) again |= p->word[k] >> 7 == p->word[i] >> 7;
        if (!again) spu_coh_watch_add(&p->watch[i], p->word[i], word_written, p);
    }
    spu_lockline_unlock();
    InterlockedExchange(&p->watched, 2);
    fprintf(stderr, "[spu-idle] the workers of queue 0x%08X sleep until there is a job\n", list0);
    return 1;
}

/* A lap ended without a job. The addresses are those the lap read. */
void ncaa_spu_rest(uint32_t list0, uint32_t list1, uint32_t changed, uint32_t stop)
{
    if (!enabled() || !resting()) { ncaa_spu_lap(list0); return; }
    note_end();
    pool* p = pool_of(list0);
    if (!watch_words(p, list0, list1, changed, stop)) { ncaa_spu_lap(list0); return; }
    log_counts();
    t_overslept = 0;
    const LONG seen = t_seen; t_seen = p->events;        /* read before the next lap reads the words */
    if (seen != t_seen && t_laps < 64) { t_laps++; _mm_pause(); return; }      /* something changed during the lap: once more */
    if (!smart()) { if (++t_laps <= rest_laps()) { for (int i = 0; i < LAP_PAUSES; i++) _mm_pause(); return; } }
    else {
        /* Nothing was written during the lap, so another lap would find the same. Watching the counter tells as much and
         * costs a read; the laps before a sleep were 21 to 27% of a worker's time. */
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        for (const LONGLONG until = t.QuadPart + watch_ticks(); t.QuadPart < until; QueryPerformanceCounter(&t)) {
            for (int i = 0; i < 8; i++) _mm_pause();
            if (p->events != t_seen) { t_laps++; return; }
        }
        if (p->word[2]) {
            /* The value the lap saw, and no other: under the lock no write stands between its store and its count in
             * events, so with events unchanged this is what the lap read. (Read without the lock, a count that had just
             * been raised was taken for the idle one, and the job behind it waited for a 5 ms sleep to end.) */
            spu_lockline_lock();
            const LONG e = p->events;
            if (e == t_seen) { p->idle2 = (LONG)*(const volatile uint32_t*)(vm_base + p->word[2]); p->idle_ok = 1; }
            spu_lockline_unlock();
            if (e != t_seen) { t_laps++; return; }
        }
    }
    for (int i = 0; i < 4; i++) if (p->word[i] && *(const volatile uint32_t*)(vm_base + p->word[i])) s_nonzero[i]++;
    if (t_woken) { t_woken = 0; s_futile++; }
    LONG now = t_seen;
    InterlockedIncrement(&p->sleepers);
    if (p->events != now) { InterlockedDecrement(&p->sleepers); return; }      /* written since the lap: look first */
    if (!WaitOnAddress(&p->events, &now, sizeof now, REST_MS)) { InterlockedIncrement(&s_timeouts); t_overslept = 1; } else t_woken = 1;
    InterlockedDecrement(&p->sleepers);
    InterlockedIncrement(&s_sleeps);
    t_seen = p->events;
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
    t_laps = 0; if (job) t_woken = 0;
    if (job) InterlockedIncrement(&s_jobs);
    if (job && t_overslept) { t_overslept = 0; InterlockedIncrement(&s_missed); }
    pool* p = t_pool;
    if (!p) return;
    if (p->watched == 2) {                  /* more than this one: the next sleeper takes it, and looks in turn */
        if (p->sleepers && work_waits(p)) { InterlockedIncrement(&p->events); WakeByAddressSingle((void*)&p->events); }
        return;
    }
    if (t_lookout) { t_lookout = 0; InterlockedExchange(&p->lookout, 0); }
    if (!p->lookout && p->sleepers) {
        InterlockedIncrement(&p->wake);
        WakeByAddressSingle((void*)&p->wake);
    }
}
#else
void ncaa_spu_lap(uint32_t queue) { (void)queue; }
void ncaa_spu_rest(uint32_t list0, uint32_t list1, uint32_t changed, uint32_t stop) { (void)list0; (void)list1; (void)changed; (void)stop; }
void ncaa_spu_busy(int job) { (void)job; }
int ncaa_spu_recent(int queue, int i, uint32_t job[4], long long* ended) { (void)queue; (void)i; (void)job; (void)ended; return 0; }
#endif
