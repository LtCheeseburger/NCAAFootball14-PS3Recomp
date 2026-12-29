/* The reservations of the real ppu_loader.cpp (patches 0093 to 0095), used the way lifted code uses them. Built and run by
 * tools/test_reservation.py. Every thread runs its work as a registered function through ps3_indirect_call. */
#include "ppu_recomp.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

/* What the loader takes from the rest of the program: no lifted functions, no imports. */
extern "C" {
uint8_t* vm_base; uint32_t ppu_hle_inject_base = 0x20000000; volatile int g_gcm_drain_tid;
extern const func_entry function_table[1] = {{0, nullptr, nullptr}}; extern const uint64_t function_table_count = 0;
uint32_t ps3_hle_count(void) { return 0; }
void (*g_ppu_thread_entry_trampoline)(uint32_t, uint64_t, uint32_t, uint64_t);
void ppu_register_function(uint64_t, void (*)(ppu_context*)); void ps3_indirect_call(ppu_context*);
void ppu_resv_break_line(uint32_t); void spu_coh_reserve(void*, uint32_t); void ppu_resv_register(ppu_context*);
}

/* The text of the lifter for lwarx/stwcx. and ldarx/stdcx., with the address in r4 and the value in r5. */
static void lwarx(ppu_context* ctx) { uint64_t ea = ctx->gpr[4]; ctx->reserve_ver = ppu_resv_ver(ea); ctx->gpr[5] = vm_read32(ea); ctx->reserve_addr = (uint32_t)ea; ctx->reserve_value = ctx->gpr[5]; }
static int stwcx(ppu_context* ctx) { uint64_t ea = ctx->gpr[4]; int sc = (ctx->reserve_addr == (uint32_t)ea) && ppu_stwcx32(ea, (uint32_t)ctx->reserve_value, (uint32_t)ctx->gpr[5]); ctx->reserve_addr = 0; return sc; }
static void ldarx(ppu_context* ctx) { uint64_t ea = ctx->gpr[4]; ctx->reserve_ver = ppu_resv_ver(ea); ctx->gpr[5] = vm_read64(ea); ctx->reserve_addr = (uint32_t)ea; ctx->reserve_value = ctx->gpr[5]; }
static int stdcx(ppu_context* ctx) { uint64_t ea = ctx->gpr[4]; int sc = (ctx->reserve_addr == (uint32_t)ea) && ppu_stdcx64(ea, ctx->reserve_value, ctx->gpr[5]); ctx->reserve_addr = 0; return sc; }

enum { THREADS = 8, NODES = 64 };
static const uint32_t COUNT32 = 0x20000, COUNT64 = 0x20100, SHARED = 0x20200, HEAD = 0x20300, NODE = 0x21000, STEP = 0x22000;
static int rounds = 200000, bad;
static volatile LONG owner[NODES], twice;
static void check(int ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "BAD ", what); if (!ok) bad++; }

/* r3: number of the thread. Counters that all threads add to, one word each in one line, and a stack whose nodes come back. */
static void work(ppu_context* ctx)
{
    const uint32_t me = (uint32_t)ctx->gpr[3];
    for (int i = 0; i < rounds; i++) {
        ctx->gpr[4] = COUNT32; do { lwarx(ctx); ctx->gpr[5]++; } while (!stwcx(ctx));
        ctx->gpr[4] = COUNT64; do { ldarx(ctx); ctx->gpr[5] += 0x100000001ull; } while (!stdcx(ctx));
        ctx->gpr[4] = SHARED + 4 * me; do { lwarx(ctx); ctx->gpr[5]++; } while (!stwcx(ctx));
        /* pop: between the read of the head and the commit another thread may take the node and put it back with a new next */
        uint32_t n, next;
        ctx->gpr[4] = HEAD;
        do { lwarx(ctx); n = (uint32_t)ctx->gpr[5]; if (!n) break; next = vm_read32(n); if ((i & 63) == 0) SwitchToThread(); ctx->gpr[5] = next; } while (!stwcx(ctx));
        if (!n) continue;
        if (InterlockedExchange(&owner[(n - NODE) / 16], 1)) InterlockedIncrement(&twice);
        InterlockedExchange(&owner[(n - NODE) / 16], 0);
        do { lwarx(ctx); vm_write32(n, (uint32_t)ctx->gpr[5]); ctx->gpr[5] = n; } while (!stwcx(ctx));
    }
}

/* One step on another thread, so that the first thread's reservation stays open meanwhile. r3: what to do. */
static void step(ppu_context* ctx)
{
    ctx->gpr[4] = STEP;
    switch (ctx->gpr[3]) {
    case 1: lwarx(ctx); ctx->gpr[5] = 2; stwcx(ctx); lwarx(ctx); ctx->gpr[5] = 1; stwcx(ctx); break;      /* 1 -> 2 -> 1 */
    case 2: ppu_resv_break_line(STEP + 64); break;                      /* an SPU's store to another word of the line */
    case 3: ctx->gpr[4] = STEP + 0x80; lwarx(ctx); ctx->gpr[5] = 7; stwcx(ctx); break;                    /* the next line */
    case 4: lwarx(ctx); break;                                          /* a reservation only */
    }
}
static DWORD WINAPI run(void* p) { ppu_context* c = (ppu_context*)p; ps3_indirect_call(c); return 0; }
static void other(int what) { static ppu_context c; static int once; if (!once++) ppu_resv_register(&c); memset(&c, 0, sizeof c); c.gpr[3] = what; c.ctr = 0x11000; HANDLE h = CreateThread(0, 0, run, &c, 0, 0); WaitForSingleObject(h, INFINITE); CloseHandle(h); }

static void steps(ppu_context* ctx)
{
    vm_write32(STEP, 1); vm_write32(STEP + 4, 0);
    ctx->gpr[4] = STEP;
    lwarx(ctx); check(stwcx(ctx) == 1, "a reservation nobody touched holds");
    lwarx(ctx); check(stwcx(ctx) == 1 && !stwcx(ctx), "and only once");
    lwarx(ctx); other(1); check(!stwcx(ctx), "the same value again, but written in between: lost");
    ldarx(ctx); other(1); check(!stdcx(ctx), "64 bits, one half written in between: lost");
    lwarx(ctx); other(2); check(!stwcx(ctx), "an SPU wrote to the line: lost");
    lwarx(ctx); other(4); check(stwcx(ctx) == 1, "another thread's lwarx: holds");
    lwarx(ctx); other(3); check(stwcx(ctx) == 1, "a commit to the next line: holds");
    lwarx(ctx); ppu_resv_break_line(STEP); check(stwcx(ctx) == 1, "this thread's own transfer to the line: holds");
    lwarx(ctx); other(2); ppu_resv_break_line(STEP); check(!stwcx(ctx), "an SPU's store, then this thread's own: lost");
}

int main(int argc, char** argv)
{
    if (argc > 1) rounds = atoi(argv[1]);
    vm_base = (uint8_t*)VirtualAlloc(0, 1ull << 32, MEM_RESERVE, PAGE_READWRITE);
    VirtualAlloc(vm_base, 0x100000, MEM_COMMIT, PAGE_READWRITE);
    ppu_register_function(0x10000, work); ppu_register_function(0x11000, step); ppu_register_function(0x12000, steps);
    if (getenv("TEST_MARKED")) for (uint32_t a = COUNT32; a < 0x24000; a += 128) spu_coh_reserve(0, a);    /* commits then take the SPUs' lock too */
    static ppu_context c[THREADS + 1]; HANDLE h[THREADS];
    ppu_resv_register(&c[THREADS]); c[THREADS].ctr = 0x12000; ps3_indirect_call(&c[THREADS]);
    for (int i = 0; i < NODES; i++) vm_write32(NODE + 16 * i, i + 1 < NODES ? NODE + 16 * (i + 1) : 0);
    vm_write32(HEAD, NODE);
    LARGE_INTEGER a, b, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    for (int i = 0; i < THREADS; i++) { ppu_resv_register(&c[i]); c[i].gpr[3] = i; c[i].ctr = 0x10000; h[i] = CreateThread(0, 0, run, &c[i], 0, 0); }
    if (WaitForMultipleObjects(THREADS, h, TRUE, 60000) != WAIT_OBJECT_0) { printf("BAD  the threads never finish\n"); fflush(stdout); TerminateProcess(GetCurrentProcess(), 2); }
    QueryPerformanceCounter(&b);
    const uint32_t all = THREADS * (uint32_t)rounds;
    check(vm_read32(COUNT32) == all, "one 32-bit counter, eight threads");
    check(vm_read64(COUNT64) == all * 0x100000001ull, "one 64-bit counter");
    int shared_ok = 1; for (int i = 0; i < THREADS; i++) shared_ok &= vm_read32(SHARED + 4 * i) == (uint32_t)rounds;
    check(shared_ok, "eight counters in one line");
    int n = 0, seen[NODES] = {0}, sound = 1; for (uint32_t p = vm_read32(HEAD); p && n <= NODES; p = vm_read32(p), n++) { const uint32_t k = (p - NODE) / 16; if (k >= NODES || seen[k]++) { sound = 0; break; } }
    check(sound && n == NODES && !twice, "a stack whose nodes come back: none lost, none given out twice");
    printf("time %.0f ms for %u rounds\n", 1e3 * (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart, all);
    return bad ? 1 : 0;
}
