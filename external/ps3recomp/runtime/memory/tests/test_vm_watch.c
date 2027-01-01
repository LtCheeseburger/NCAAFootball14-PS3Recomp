/* vm_watch.c: no write to a watched page may go unseen, whoever makes it, and no announced system call may fail.
 * gcc -O2 test_vm_watch.c -lws2_32 */
#include <winsock2.h>
#include <stdio.h>
/* Stops a thread right after it has opened pages again, on demand (between). */
static HANDLE s_opened, s_go_on; static volatile LONG s_stop_open;
static BOOL protect_and_stop(void* p, SIZE_T n, DWORD how, DWORD* old)
{
    const BOOL ok = VirtualProtect(p, n, how, old);
    if (how == PAGE_READWRITE && InterlockedExchange(&s_stop_open, 0)) { SetEvent(s_opened); WaitForSingleObject(s_go_on, 5000); }
    return ok;
}
#define VirtualProtect protect_and_stop
#include "../vm_watch.c"
#undef VirtualProtect

uint8_t* vm_base;
#define ARENA (64u << 20)
static unsigned bad;
#define OK(x) do { if (!(x)) { bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

/* What the game's program has: everything it touches first is committed, 64 KB at a time, writable. */
static LONG WINAPI commit_veh(EXCEPTION_POINTERS* ep)
{
    const uintptr_t a = ep->ExceptionRecord->ExceptionInformation[1], base = (uintptr_t)vm_base;
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || a < base || a - base >= ARENA) return EXCEPTION_CONTINUE_SEARCH;
    return VirtualAlloc((void*)(a & ~(uintptr_t)0xFFFF), 0x10000, MEM_COMMIT, PAGE_READWRITE) ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}
static uint8_t* pg(uint32_t q) { return vm_base + ((uintptr_t)q << 12); }
static vm_watch_span sp(uint32_t a, uint32_t b) { vm_watch_span s = { a, b }; return s; }
static void fresh(void) { AcquireSRWLockExclusive(&s_lock); memset(s_until, 0, PAGES * 4); memset(s_often, 0, PAGES); memset(s_aside, 0, PAGES); ReleaseSRWLockExclusive(&s_lock); }
static int watch(vm_watch_span s, vm_watch_mark* m) { return vm_watch_protect(&s, 1) && vm_watch_mark_now(&s, 1, m); }
static int clean(vm_watch_span s, vm_watch_mark* m) { return vm_watch_unwritten(&s, 1, m); }

static FILE* s_file; static char s_path[MAX_PATH];
#define FILE_BYTES (256u << 10)

static void one_by_one(void)
{
    vm_watch_mark m, m2; vm_watch_span s = sp(16, 19);
    memset(pg(16), 1, 0x10000);
    OK(watch(s, &m) && clean(s, &m) && vm_watch_epoch_same(&m));
    pg(17)[5] = 9;
    OK(pg(17)[5] == 9 && !clean(s, &m) && !vm_watch_epoch_same(&m));
    /* A page beside it, in the same 64 KB: the block's count changes, the mesh's pages did not. */
    OK(watch(s, &m) && watch(sp(25, 25), &m2)); pg(25)[0] = 3; OK(clean(s, &m) && !clean(sp(25, 25), &m2));
    /* Written and then watched again for something else: the count tells. */
    OK(watch(s, &m)); pg(16)[0] = 7; OK(watch(s, &m2)); OK(clean(s, &m2) && !clean(s, &m));
    /* Often written: left alone. */
    fresh();
    for (int i = 0; i < 3; i++) { OK(watch(s, &m)); pg(18)[i] = (uint8_t)(i + 50); }
    OK(!watch(s, &m)); OK(watch(sp(16, 17), &m));
    fresh();

    /* The kernel: fails unannounced, works announced. */
    static uint8_t want[FILE_BYTES]; const uint32_t n = FILE_BYTES >> 12; s = sp(64, 64 + n - 1);
    memset(pg(64), 0, FILE_BYTES); pg(40)[0] = 1; fseek(s_file, 0, SEEK_SET); OK(fread(want, 1, FILE_BYTES, s_file) == FILE_BYTES);
    OK(watch(s, &m)); fseek(s_file, 0, SEEK_SET);
    OK(fread(pg(64), 1, FILE_BYTES, s_file) < FILE_BYTES); clearerr(s_file);
    fseek(s_file, 0, SEEK_SET);
    vm_host_write_begin(pg(64), FILE_BYTES);
    OK(!clean(s, &m)); OK(!watch(sp(70, 70), &m2)); OK(watch(sp(40, 41), &m2));      /* nothing it is filling may be closed again */
    OK(fread(pg(64), 1, FILE_BYTES, s_file) == FILE_BYTES);
    vm_host_write_end(pg(64), FILE_BYTES);
    OK(!memcmp(want, pg(64), FILE_BYTES)); OK(watch(sp(70, 70), &m2));
    /* More of them at once than the list holds. */
    for (uint32_t i = 0; i < 80; i++) vm_host_write_begin(pg(200 + i), 1);
    OK(!watch(sp(300, 300), &m2));
    for (uint32_t i = 0; i < 80; i++) vm_host_write_end(pg(200 + i), 1);
    pg(300)[0] = 1; OK(watch(sp(300, 300), &m2) && !s_nbusy && !s_busy_more);

    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
    SOCKET a = socket(AF_INET, SOCK_DGRAM, 0); struct sockaddr_in to = {0}; int len = sizeof to;
    to.sin_family = AF_INET; to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); bind(a, (struct sockaddr*)&to, sizeof to); getsockname(a, (struct sockaddr*)&to, &len);
    s = sp(320, 320); memset(pg(320), 0, 4096); OK(watch(s, &m));
    sendto(a, "one", 3, 0, (struct sockaddr*)&to, sizeof to); OK(recv(a, (char*)pg(320), 100, 0) < 0);    /* Windows keeps the packet */
    vm_host_write_begin(pg(320), 100); int got = recv(a, (char*)pg(320), 100, 0); vm_host_write_end(pg(320), 100);
    OK(got == 3 && !memcmp(pg(320), "one", 3) && !clean(s, &m));
    u_long nb = 1; ioctlsocket(a, FIONBIO, &nb);              /* the error of a call in between stays readable */
    OK(watch(s, &m)); vm_host_write_begin(pg(320), 100); got = recv(a, (char*)pg(320), 100, 0); vm_host_write_end(pg(320), 100);
    OK(got < 0 && WSAGetLastError() == WSAEWOULDBLOCK); closesocket(a);

    /* First touch of a block of which a part is there and watched. */
    VirtualAlloc(pg(1600), 0x3000, MEM_COMMIT, PAGE_READWRITE); s = sp(1600, 1602);
    OK(watch(s, &m)); pg(1610)[0] = 1; pg(1601)[0] = 5; OK(!clean(s, &m));
    OK(!watch(sp(1700, 1700), &m) && !watch(sp(PAGES - 1u, PAGES), &m));             /* not there, not in guest memory */
    /* A commit makes pages writable that were there. */
    s = sp(1600, 1602); OK(watch(s, &m));
    vm_host_write_begin(pg(1600), 0x3000); VirtualAlloc(pg(1600), 0x3000, MEM_COMMIT, PAGE_READWRITE); vm_host_write_end(pg(1600), 0x3000);
    pg(1601)[0] = 6; OK(!clean(s, &m));
    /* Closed by someone else: not ours to open. */
    DWORD old; VirtualProtect(pg(1605), 4096, PAGE_READONLY, &old); OK(!watch(sp(1605, 1605), &m));
    VirtualProtect(pg(1605), 4096, PAGE_READWRITE, &old);
}

/* One thread's write opens two pages; before it gets any further, another thread writes to the second one, without a fault. */
static DWORD WINAPI open_both(void* p) { *(volatile uint8_t*)p = 1; return 0; }
static void between(void)
{
    vm_watch_mark m; vm_watch_span s = sp(80, 81); DWORD w;
    fresh(); memset(pg(80), 0, 0x2000); OK(watch(s, &m) && clean(s, &m));
    s_opened = CreateEventA(NULL, FALSE, FALSE, NULL); s_go_on = CreateEventA(NULL, FALSE, FALSE, NULL); s_stop_open = 1;
    HANDLE t = CreateThread(NULL, 0, open_both, pg(80), 0, NULL);
    w = WaitForSingleObject(s_opened, 5000); OK(w == WAIT_OBJECT_0);
    pg(81)[0] = 1; OK(!vm_watch_epoch_same(&m) && !clean(s, &m));
    SetEvent(s_go_on); WaitForSingleObject(t, INFINITE); CloseHandle(t); CloseHandle(s_opened); CloseHandle(s_go_on);
    fresh();
}

/* All at once: threads that write, one that has the kernel write, one that touches new memory; this one watches. */
#define LO 4096u
#define N  512u                          /* pages they share: 4096.. ; beyond: new memory */
static volatile LONG s_stop, s_short, s_reads, s_writes;
static uint32_t rnd(uint32_t* x) { *x ^= *x << 13; *x ^= *x >> 17; *x ^= *x << 5; return *x; }
static DWORD WINAPI writer(void* p)
{
    uint32_t x = 77u + (uint32_t)(uintptr_t)p * 1013u;
    while (!s_stop) {
        uint8_t* const at = pg(LO + rnd(&x) % N) + (rnd(&x) % 1000u) * 4u; const uint32_t k = rnd(&x) % 4u;
        if (k == 0) InterlockedIncrement((volatile LONG*)at);
        else if (k == 1) memset(at, (int)x, 96);
        else if (k == 2) InterlockedCompareExchange64((volatile LONG64*)((uintptr_t)at & ~(uintptr_t)7), x, 0);
        else *(volatile uint32_t*)at = x;
        InterlockedIncrement(&s_writes);
        for (uint32_t i = rnd(&x) % 3000u; i--;) YieldProcessor();
    }
    return 0;
}
static DWORD WINAPI reader(void* p)
{
    (void)p; uint32_t x = 5; FILE* f = fopen(s_path, "rb"); static uint8_t want[FILE_BYTES];
    if (!f || fread(want, 1, FILE_BYTES, f) != FILE_BYTES) { InterlockedIncrement(&s_short); return 0; }
    while (!s_stop) {
        const uint32_t n = 4096u * (1u + rnd(&x) % 40u), at = LO + rnd(&x) % (N - 41u), off = rnd(&x) % (FILE_BYTES - n);
        fseek(f, (long)off, SEEK_SET);
        vm_host_write_begin(pg(at) + 100, n);
        if (fread(pg(at) + 100, 1, n, f) != n) InterlockedIncrement(&s_short);
        vm_host_write_end(pg(at) + 100, n);
        InterlockedIncrement(&s_reads); if (rnd(&x) % 4u == 0) Sleep(0);
    }
    fclose(f); return 0;
}
static DWORD WINAPI toucher(void* p)
{
    (void)p;
    for (uint32_t b = (LO + N) >> 4; b < (ARENA >> 16) && !s_stop; b++) {            /* four pages first, watched below; then the rest */
        VirtualAlloc(pg(b << 4), 0x4000, MEM_COMMIT, PAGE_READWRITE); Sleep(1);
        pg((b << 4) + 9u)[1] = 1; pg((b << 4) + 1u)[2] = (uint8_t)b;
    }
    return 0;
}
static void together(void)
{
    enum { M = 64 };
    static struct { vm_watch_span s; vm_watch_mark m; int on; uint8_t* copy; } e[M];
    HANDLE t[5]; uint32_t x = 99; unsigned long long looks = 0, starts = 0, stops = 0, late = 0, missed = 0;
    for (uint32_t q = LO; q < LO + N; q++) pg(q)[0] = 1;
    for (int i = 0; i < M; i++) e[i].copy = malloc(8u << 12);
    for (int i = 0; i < 3; i++) t[i] = CreateThread(NULL, 0, writer, (void*)(uintptr_t)i, 0, NULL);
    t[3] = CreateThread(NULL, 0, reader, NULL, 0, NULL); t[4] = CreateThread(NULL, 0, toucher, NULL, 0, NULL);
    const ULONGLONG end = GetTickCount64() + 4000u;
    for (uint32_t round = 0; GetTickCount64() < end; round++) {
        if (round % 64u == 0) fresh();
        vm_watch_tick();
        for (int i = 0; i < M; i++) {
            const uint32_t n = e[i].s.last - e[i].s.first + 1u;
            if (!e[i].on) {
                /* A few of them in the memory the toucher is just opening. */
                const uint32_t first = i < 8 ? ((LO + N + rnd(&x) % ((ARENA >> 12) - LO - N)) & ~15u) : LO + rnd(&x) % (N - 8u);
                vm_watch_span s = sp(first, first + (i < 8 ? 3u : rnd(&x) % 8u));
                if (!vm_watch_protect(&s, 1)) continue;
                memcpy(e[i].copy, pg(s.first), (size_t)(s.last - s.first + 1u) << 12);
                if (!vm_watch_mark_now(&s, 1, &e[i].m)) { late++; continue; }
                e[i].s = s; e[i].on = 1; starts++; continue;
            }
            looks++;
            if (!clean(e[i].s, &e[i].m)) { e[i].on = 0; stops++; continue; }
            if (memcmp(e[i].copy, pg(e[i].s.first), (size_t)n << 12) && clean(e[i].s, &e[i].m)) { missed++; e[i].on = 0; }
        }
    }
    s_stop = 1; WaitForMultipleObjects(5, t, TRUE, INFINITE);
    vm_watch_counts c; vm_watch_take_counts(&c);
    printf("test_vm_watch: %llu looks, %llu started, %llu stopped, %llu written while starting; %ld writes, %llu faults, %ld file reads, %llu first touches; "
           "%llu MISSED, %ld short reads\n", looks, starts, stops, late, s_writes, c.faults, s_reads, c.commits, missed, s_short);
    OK(!missed && !s_short && starts > 1000 && stops > 1000 && s_reads > 100 && c.faults > 1000 && c.commits > 100);
}

int main(void)
{
    AddVectoredExceptionHandler(1, commit_veh);
    vm_base = VirtualAlloc(NULL, (size_t)PAGES << 12, MEM_RESERVE, PAGE_READWRITE);
    char dir[MAX_PATH]; GetTempPathA(sizeof dir, dir); GetTempFileNameA(dir, "vmw", 0, s_path);
    s_file = fopen(s_path, "wb+");
    for (uint32_t i = 0; i < FILE_BYTES / 4u; i++) { const uint32_t v = i * 2654435761u; fwrite(&v, 4, 1, s_file); }
    fflush(s_file); setvbuf(s_file, NULL, _IONBF, 0);
    if (!vm_base || !vm_watch_start()) { printf("no memory\n"); return 1; }
    one_by_one(); between(); together();
    fclose(s_file); DeleteFileA(s_path);
    printf("%u failures\n", bad);
    return bad != 0;
}
