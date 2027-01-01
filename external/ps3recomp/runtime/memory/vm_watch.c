/*
 * ps3recomp - Which pages of guest memory have been written (vm_watch.h)
 *
 * One lock guards every change of a page's protection. Reading the counts takes none: a write is counted BEFORE it happens
 * (the writer waits in the handler), so a reader that sees the old counts read the memory before the write.
 */
#include "vm_watch.h"

#ifndef _WIN32

int  vm_watch_start(void) { return 0; }
void vm_watch_tick(void) {}
int  vm_watch_protect(const vm_watch_span* s, int n) { (void)s; (void)n; return 0; }
int  vm_watch_mark_now(const vm_watch_span* s, int n, vm_watch_mark* m) { (void)s; (void)n; (void)m; return 0; }
int  vm_watch_unwritten(const vm_watch_span* s, int n, vm_watch_mark* m) { (void)s; (void)n; (void)m; return 0; }
int  vm_watch_epoch_same(const vm_watch_mark* m) { (void)m; return 0; }
void vm_watch_take_counts(vm_watch_counts* out) { vm_watch_counts z = {0}; *out = z; }

#else

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;

#define PAGES       (1u << 20)           /* of 4 KB: the 4 GB a guest address reaches */
#define BLOCK_SHIFT 4u                   /* 16 pages = 64 KB: what is committed at once */
#define BLOCK_PAGES (1u << BLOCK_SHIFT)
enum { NEVER = 0, WATCHED = 1, WRITTEN = 2 };

static volatile uint8_t*  s_state;       /* per page */
static volatile uint32_t* s_gen;         /* per page: times it went from watched to written */
static volatile uint32_t  s_block[PAGES >> BLOCK_SHIFT];      /* the same for any page of the block: a quicker first look */
static uint32_t *s_last, *s_until;       /* second of the last write to it while watched; not watched again before this one */
static uint8_t  *s_often, *s_aside;      /* such writes lately; times it was set aside, each time for twice as long */
static volatile LONG64 s_epoch = 1;      /* rises after any watched page is written */
static volatile uint32_t s_now;          /* seconds */
static SRWLOCK s_lock = SRWLOCK_INIT;
static struct { uint32_t first, last; } s_busy[64];           /* pages the kernel is writing: begin without its end yet */
static uint32_t s_nbusy, s_busy_more;    /* and how many found no room there: then nothing is watched */
static int s_on = -1;
static vm_watch_counts s_n;

static void protect(uint32_t page, uint32_t n, DWORD how)
{
    DWORD old; VirtualProtect(vm_base + ((uintptr_t)page << 12), (SIZE_T)n << 12, how, &old);
}
static void wrote(uint32_t q) { s_state[q] = WRITTEN; s_gen[q]++; s_block[q >> BLOCK_SHIFT]++; }

/* With the lock held: the watched pages of a..b become writable and count as written. Whether there were any. */
static int release(uint32_t a, uint32_t b)
{
    int any = 0;
    for (uint32_t q = a; q <= b; ) {
        if (s_state[q] != WATCHED) { q++; continue; }
        uint32_t r = q;
        while (r <= b && s_state[r] == WATCHED) wrote(r++);
        InterlockedIncrement64(&s_epoch);                     /* before the pages open: from then on other threads write to them unseen */
        protect(q, r - q, PAGE_READWRITE);
        q = r; any = 1;
    }
    return any;
}

static LONG WINAPI on_fault(EXCEPTION_POINTERS* ep)
{
    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2 || er->ExceptionInformation[0] > 1) return EXCEPTION_CONTINUE_SEARCH;
    const uintptr_t at = (uintptr_t)er->ExceptionInformation[1], base = (uintptr_t)vm_base;
    if (!base || at < base || at - base >= (uintptr_t)PAGES << 12) return EXCEPTION_CONTINUE_SEARCH;
    const uint32_t q = (uint32_t)((at - base) >> 12), b0 = q & ~(BLOCK_PAGES - 1u), b1 = b0 + BLOCK_PAGES - 1u;
    const int write = er->ExceptionInformation[0] == 1;
    LONG answer = EXCEPTION_CONTINUE_EXECUTION;
    const DWORD error = GetLastError();      /* the code that faulted may still want to read it */

    AcquireSRWLockExclusive(&s_lock);
    if (write && s_state[q] == WATCHED) {
        const uint32_t now = s_now;
        if (now - s_last[q] > 20u) s_often[q] = 0;
        s_last[q] = now;
        if (++s_often[q] >= 3u) {
            s_until[q] = now + (120u << (s_aside[q] < 5u ? s_aside[q] : 5u)); s_often[q] = 0;
            if (s_aside[q] < 255u) s_aside[q]++;
        }
        /* Writes mostly run on into the pages behind: those of this block with it, for one fault instead of many. */
        uint32_t r = q; while (r < b1 && s_state[r + 1u] == WATCHED) r++;
        release(q, r);
        s_n.faults++;
    } else {
        MEMORY_BASIC_INFORMATION m;
        if (!VirtualQuery((void*)at, &m, sizeof m)) answer = EXCEPTION_CONTINUE_SEARCH;
        else if (m.State == MEM_RESERVE) {
            /* First touch. Committing makes the whole block writable, its watched pages too, so it is done here and under the
             * lock: a later handler would do it behind this code's back. */
            release(b0, b1);
            if (!VirtualAlloc(vm_base + ((uintptr_t)b0 << 12), (SIZE_T)BLOCK_PAGES << 12, MEM_COMMIT, PAGE_READWRITE)) answer = EXCEPTION_CONTINUE_SEARCH;
            s_n.commits++;
        } else if (m.State != MEM_COMMIT || !(m.Protect == PAGE_READWRITE || m.Protect == PAGE_EXECUTE_READWRITE || (!write && m.Protect == PAGE_READONLY))) {
            answer = EXCEPTION_CONTINUE_SEARCH;               /* closed by someone else: a guard page, a debugging aid */
        }
        /* else another thread's fault on this page was handled first: the access works now */
    }
    ReleaseSRWLockExclusive(&s_lock);
    SetLastError(error);
    return answer;
}

static int range(void* host, size_t size, uint32_t* a, uint32_t* b)
{
    const uintptr_t base = (uintptr_t)vm_base, at = (uintptr_t)host, top = (uintptr_t)PAGES << 12;
    if (!base || !size || at < base || at - base >= top) return 0;
    const uintptr_t o = at - base;
    *a = (uint32_t)(o >> 12); *b = (uint32_t)((size > top - o ? top - 1u : o + size - 1u) >> 12);
    return 1;
}
static void write_begin(void* host, size_t size)
{
    uint32_t a, b; if (!range(host, size, &a, &b)) return;
    AcquireSRWLockExclusive(&s_lock);
    if (s_nbusy < 64u) { s_busy[s_nbusy].first = a; s_busy[s_nbusy++].last = b; } else s_busy_more++;
    if (release(a, b)) s_n.announced++;
    ReleaseSRWLockExclusive(&s_lock);
}
static void write_end(void* host, size_t size)
{
    uint32_t a, b; if (!range(host, size, &a, &b)) return;
    const DWORD error = GetLastError();      /* the caller's: recv has just failed, say */
    AcquireSRWLockExclusive(&s_lock);
    uint32_t i = 0; while (i < s_nbusy && (s_busy[i].first != a || s_busy[i].last != b)) i++;
    if (i < s_nbusy) s_busy[i] = s_busy[--s_nbusy]; else if (s_busy_more) s_busy_more--;
    ReleaseSRWLockExclusive(&s_lock);
    SetLastError(error);
}

int vm_watch_start(void)
{
    if (s_on >= 0) return s_on;
    s_on = 0;
    s_state = (volatile uint8_t*)calloc(PAGES, 1); s_gen = (volatile uint32_t*)calloc(PAGES, 4);
    s_last = (uint32_t*)calloc(PAGES, 4); s_until = (uint32_t*)calloc(PAGES, 4);
    s_often = (uint8_t*)calloc(PAGES, 1); s_aside = (uint8_t*)calloc(PAGES, 1);
    if (!s_state || !s_gen || !s_last || !s_until || !s_often || !s_aside) return 0;
    vm_watch_tick();
    if (!AddVectoredExceptionHandler(1, on_fault)) return 0;  /* ahead of the one that commits on first touch */
    g_vm_host_write_end = write_end; g_vm_host_write_begin = write_begin;
    return s_on = 1;
}
void vm_watch_tick(void) { s_now = (uint32_t)(GetTickCount64() / 1000u); }

int vm_watch_protect(const vm_watch_span* s, int n)
{
    int ok = s_on == 1;
    if (!ok) return 0;
    AcquireSRWLockExclusive(&s_lock);
    ok = !s_busy_more;
    for (int i = 0; i < n && ok; i++) {
        if (s[i].last >= PAGES || s[i].first > s[i].last) { ok = 0; break; }
        for (uint32_t k = 0; k < s_nbusy && ok; k++) ok = s_busy[k].last < s[i].first || s_busy[k].first > s[i].last;
        for (uint32_t q = s[i].first; q <= s[i].last && ok; q++) ok = s_until[q] <= s_now;
    }
    for (int i = 0; i < n && ok; i++) for (uint32_t q = s[i].first; q <= s[i].last; ) {
        if (s_state[q] == WATCHED) { q++; continue; }
        uint32_t r = q; while (r <= s[i].last && s_state[r] != WATCHED) r++;
        /* Only plain memory: neither what is not there yet nor what someone else has closed. */
        MEMORY_BASIC_INFORMATION m; DWORD old;
        uint8_t* const p = vm_base + ((uintptr_t)q << 12);
        if (!VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || m.Protect != PAGE_READWRITE) { ok = 0; break; }
        const uint32_t have = (uint32_t)(((uint8_t*)m.BaseAddress + m.RegionSize - p) >> 12);
        if (r - q > have) r = q + have;
        for (uint32_t k = q; k < r; k++) s_state[k] = WATCHED;
        if (!VirtualProtect(p, (SIZE_T)(r - q) << 12, PAGE_READONLY, &old)) { release(q, r - 1u); ok = 0; break; }
        s_n.pages += r - q;
        q = r;
    }
    if (ok) s_n.protects++; else s_n.refused++;
    ReleaseSRWLockExclusive(&s_lock);
    return ok;
}

static uint32_t blocks_sum(const vm_watch_span* s, int n)
{
    uint32_t sum = 0;
    for (int i = 0; i < n; i++) for (uint32_t k = s[i].first >> BLOCK_SHIFT; k <= s[i].last >> BLOCK_SHIFT; k++) sum += s_block[k];
    return sum;
}
static int pages_sum(const vm_watch_span* s, int n, uint32_t* sum)
{
    *sum = 0;
    for (int i = 0; i < n; i++) for (uint32_t q = s[i].first; q <= s[i].last; q++) {
        if (s_state[q] != WATCHED) return 0;
        *sum += s_gen[q];
    }
    return 1;
}
/* The epoch first and the pages last: a write in between leaves an old epoch in the mark, and the next call looks again. */
int vm_watch_mark_now(const vm_watch_span* s, int n, vm_watch_mark* m)
{
    m->epoch = (uint64_t)s_epoch; m->blocks = blocks_sum(s, n);
    return s_on == 1 && pages_sum(s, n, &m->pages);
}
int vm_watch_unwritten(const vm_watch_span* s, int n, vm_watch_mark* m)
{
    const uint64_t epoch = (uint64_t)s_epoch;
    if (epoch == m->epoch) return 1;
    const uint32_t blocks = blocks_sum(s, n); uint32_t pages;
    if (blocks != m->blocks) {
        if (!pages_sum(s, n, &pages) || pages != m->pages) return 0;
        m->blocks = blocks;
    }
    m->epoch = epoch;
    return 1;
}
int vm_watch_epoch_same(const vm_watch_mark* m) { return (uint64_t)s_epoch == m->epoch; }

void vm_watch_take_counts(vm_watch_counts* out)
{
    AcquireSRWLockExclusive(&s_lock);
    *out = s_n; memset(&s_n, 0, sizeof s_n);
    ReleaseSRWLockExclusive(&s_lock);
}
#endif
