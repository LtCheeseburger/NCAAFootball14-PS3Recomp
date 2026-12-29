/* rsx_d3d12_jobs.h: every piece of every set is done once, with the function and the number of its own set, also when helpers fell asleep in
 * between, when the graphics thread waits for single pieces, and without helpers. Windows only. */
#include <stdio.h>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
typedef uint32_t u32; typedef uint8_t u8; typedef uint64_t u64;
#ifdef __MINGW32__          /* its headers lack these */
#define align aligned
#define ReadAcquire(p)     __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define ReadAcquire64(p)   __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define WriteRelease(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#endif
#include "../rsx_d3d12_jobs.h"
#define N 300
static volatile LONG s_hit[N], s_ready[N]; static u32 s_out[N], s_set; static volatile LONG s_wrong, s_helped; static DWORD s_main;
static void work(u32 i, u32 salt)
{
    if (i >= N) { InterlockedIncrement(&s_wrong); return; }
    for (volatile u32 k = 0; k < (i * 7u + salt) % 90u; k++) { }
    if (GetCurrentThreadId() != s_main) InterlockedIncrement(&s_helped);
    s_out[i] = s_set * 1000u + i + salt; InterlockedIncrement(&s_hit[i]); WriteRelease(&s_ready[i], 1);
}
static void piece_a(u32 i) { work(i, 1); }
static void piece_b(u32 i) { work(i, 2); }
static int run(u32 sets)
{
    u32 r = 12345, bad = 0;
    for (u32 k = 0; k < sets; k++) {
        r = r * 1664525u + 1013904223u; const u32 n = (r >> 8) % N, salt = 1u + (k & 1u);
        jobs_join();
        s_set = k; for (u32 i = 0; i < N; i++) { s_hit[i] = 0; s_ready[i] = 0; s_out[i] = 0; }
        jobs_start(salt == 1 ? piece_a : piece_b, n);
        if (k % 3u) for (u32 i = 0; i < n; i += 1u + (r >> 20) % 9u) { jobs_until(&s_ready[i]); if (s_out[i] != k * 1000u + i + salt) bad++; }
        jobs_join();
        for (u32 i = 0; i < N; i++) if (s_hit[i] != (i < n ? 1 : 0) || (i < n && s_out[i] != k * 1000u + i + salt)) bad++;
        if (k % 400u == 399u) Sleep(2);             /* the helpers go to sleep */
    }
    return (int)bad + (int)s_wrong;
}
static DWORD WINAPI limit(LPVOID u) { (void)u; Sleep(30000); printf("FAILED: not done after 30 s, a piece was lost or done twice\n"); fflush(stdout); ExitProcess(1); }
int main(void)
{
    CreateThread(NULL, 0, limit, NULL, 0, NULL); s_main = GetCurrentThreadId();
    _putenv("RSX_JOBS=0"); if (jobs_on()) { printf("FAILED: helpers although none were asked for\n"); return 1; }
    int bad = run(2000); if (bad || s_helped) { printf("FAILED: %d wrong without helpers\n", bad); return 1; }
    s_jobs.threads = -1; _putenv("RSX_JOBS=3"); if (!jobs_on()) { printf("FAILED: no helpers\n"); return 1; }
    bad = run(40000); if (bad || !s_helped) { printf("FAILED: %d wrong, %ld pieces done by helpers\n", bad, (long)s_helped); return 1; }
    printf("PASS (%ld pieces done by helpers)\n", (long)s_helped); return 0;
}
#else
int main(void) { printf("PASS (Windows only)\n"); return 0; }
#endif
