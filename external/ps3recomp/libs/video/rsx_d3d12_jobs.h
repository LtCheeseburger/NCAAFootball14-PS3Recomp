/* rsx_d3d12_jobs.h: helpers for work of the graphics thread that falls into independent pieces. Part of rsx_d3d12_backend.c.
 *
 * jobs_start(fn, n) offers the pieces 0 to n-1 and returns at once. Up to three helper threads take them in order. The graphics
 * thread takes some itself whenever it has to wait (jobs_until, jobs_join), so nothing depends on a helper being awake. Only one
 * set is open at a time. A piece reads what the graphics thread has written before jobs_start and writes only its own result.
 *
 * RSX_JOBS=<n>: helper threads, 0 for none: every piece is then done where its result is used, as before. */
typedef void (*JobFn)(u32 piece);
static struct {
    JobFn fn; LONG count; int threads;
    __declspec(align(64)) volatile LONG64 ticket;     /* high half: the set's number. low half: the next piece; past count: none left */
    __declspec(align(64)) volatile LONG done;
    __declspec(align(64)) volatile LONG asleep; HANDLE wake;
} s_jobs = { NULL, 0, -1 };

static int jobs_take(void)
{
    const LONG64 t = ReadAcquire64(&s_jobs.ticket); const u32 i = (u32)t;
    /* fn and count belong to the set of t if the ticket is still t below: they change only after it was closed */
    const JobFn fn = s_jobs.fn; const u32 n = (u32)s_jobs.count;
    if (i >= n || !fn) return 0;
    if (InterlockedCompareExchange64(&s_jobs.ticket, t + 1, t) == t) { fn(i); InterlockedIncrement(&s_jobs.done); }
    return 1;
}
static DWORD WINAPI jobs_thread(LPVOID unused)
{
    (void)unused; SetThreadDescription(GetCurrentThread(), L"RSX helper");
    for (u32 idle = 0;;) {
        if (jobs_take()) { idle = 0; continue; }
        if (++idle < 4000u) { YieldProcessor(); continue; }
        idle = 0; InterlockedIncrement(&s_jobs.asleep);
        WaitForSingleObject(s_jobs.wake, INFINITE);           /* jobs_start counts it awake again */
    }
}
static int jobs_on(void)
{
    if (s_jobs.threads < 0) {
        const char* e = getenv("RSX_JOBS"); SYSTEM_INFO si; GetSystemInfo(&si);
        int n = e && *e ? atoi(e) : 0; s_jobs.threads = 0;
        if (n > 3) n = 3; if (n > (int)si.dwNumberOfProcessors - 2) n = (int)si.dwNumberOfProcessors - 2;
        if (n > 0 && (s_jobs.wake = CreateSemaphoreA(NULL, 0, 64, NULL)) != NULL)
            for (int i = 0; i < n; i++) { HANDLE t = CreateThread(NULL, 1 << 20, jobs_thread, NULL, 0, NULL); if (t) { CloseHandle(t); s_jobs.threads++; } }
        if (s_jobs.threads) fprintf(stderr, "[D3D12] %d helper threads\n", s_jobs.threads);
    }
    return s_jobs.threads;
}
static void jobs_join(void)
{
    while (jobs_take()) { }
    for (u32 n = 0; ReadAcquire(&s_jobs.done) != s_jobs.count; n++) if (n < 20000u) YieldProcessor(); else SwitchToThread();
}
/* Work along until *ready is set: by a piece of the open set. */
static void jobs_until(const volatile LONG* ready)
{
    for (u32 n = 0; !ReadAcquire(ready); ) if (!jobs_take()) { if (++n < 20000u) YieldProcessor(); else SwitchToThread(); }
}
static void jobs_start(JobFn fn, u32 count)
{
    jobs_join();
    const LONG64 set = (s_jobs.ticket >> 32) + 1;
    InterlockedExchange64(&s_jobs.ticket, (set << 32) - 1);   /* closed: no piece, and nobody's compare succeeds any more */
    s_jobs.fn = fn; s_jobs.count = (LONG)count; s_jobs.done = 0;
    InterlockedExchange64(&s_jobs.ticket, set << 32);
    const LONG a = InterlockedExchange(&s_jobs.asleep, 0);
    if (a > 0) ReleaseSemaphore(s_jobs.wake, a, NULL);
}
