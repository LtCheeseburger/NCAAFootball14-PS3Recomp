/*
 * ps3recomp - the ordinary part of a command list in one call
 *
 * rsx_fifo_fast walks command lists from header to header. Whatever it takes must have exactly the effects of the same
 * words handed over one by one: the same rsx_state, the same draws and clears with the same state at each, the same
 * writes to guest memory. It must leave alone what the walker has to see: zero words, jumps, calls and returns, methods
 * below 0x200, GET_REPORT, the back-end label writes, subchannels 2 to 7, and a run that is not whole.
 *
 *   gcc -std=gnu17 -O2 -I include -I libs/video -o /tmp/test_rsx_fifo_fast \
 *       libs/video/tests/test_rsx_fifo_fast.c libs/video/rsx_commands.c
 */
#include "rsx_commands.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t s_log = 14695981039346656037ull; static long s_events, s_draws;
static void put(const void* p, size_t n) { const u8* b = p; for (size_t i = 0; i < n; i++) s_log = (s_log ^ b[i]) * 1099511628211ull; }
static void event(u32 kind, u32 x, u32 y, u32 z) { const u32 v[4] = { kind, x, y, z }; put(v, sizeof v); s_events++; }

uint32_t ppu_hle_inject_base;
void vm_write32(uint32_t addr, uint32_t value) { event(1, addr, value, 0); }
void ps3_ms(const char* key) { (void)key; }
uint32_t gcm_io_offset_to_ea(uint32_t io) { return 0x10000000u + io; }
unsigned long long ps3_ms_now(void) { return 0; }

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 16); }

static rsx_state a, b, *cur;   /* a: through rsx_fifo_fast, b: word by word */
static void drawn(u32 kind, u32 prim, u32 first, u32 count)
{
    event(kind, prim, first, count); s_draws++;
    put(cur, sizeof *cur);
    if (cur->inline_active) put(cur->inline_buf, (size_t)cur->inline_stride * count);
}
static void on_arrays(void* u, u32 p, u32 f, u32 c) { (void)u; drawn(2, p, f, c); }
static void on_indexed(void* u, u32 p, u32 f, u32 c) { (void)u; drawn(3, p, f, c); }
static void on_clear(void* u, u32 f, u32 c, float d, u8 s) { (void)u; (void)d; (void)s; drawn(4, f, c, 0); }

enum { MAX = 4096 };
static u8 src[MAX * 4]; static u32 n_words;
static void word(u32 v) { src[n_words * 4] = (u8)(v >> 24); src[n_words * 4 + 1] = (u8)(v >> 16); src[n_words * 4 + 2] = (u8)(v >> 8); src[n_words * 4 + 3] = (u8)v; n_words++; }
static u32 at(u32 i) { return ((u32)src[i * 4] << 24) | ((u32)src[i * 4 + 1] << 16) | ((u32)src[i * 4 + 2] << 8) | src[i * 4 + 3]; }

/* One command the way the walker hands it over; returns its words. */
static u32 plain(rsx_state* st, u32 i)
{
    const u32 w = at(i), type = w >> 29, method = w & 0x1FFCu, count = (w >> 18) & 0x7FFu, sub = (w >> 13) & 7u;
    if (!w || (w & 3u) || (type != 0 && type != 2) || w == 0x00020000u) return 1;      /* the walker's own business */
    if (sub > 1u) return 1 + count;
    if (type == 0 && rsx_process_vp_run(st, method, src + (i + 1) * 4, count)) return 1 + count;
    for (u32 k = 0; k < count && i + 1 + k < n_words; k++) rsx_process_method(st, type == 0 ? method + k * 4 : method, at(i + 1 + k));
    return 1 + count;
}
static int ordinary(u32 i)
{
    const u32 w = at(i), method = w & 0x1FFCu, count = (w >> 18) & 0x7FFu, end = (w & 0x40000000u) ? method + 4 : method + count * 4;
    if (!w || (w & 0xA0000003u) || ((w >> 13) & 7u) > 1u || !count || method < 0x200u || i + 1 + count > n_words) return 0;
    for (u32 m = method; m < end; m += 4) if (m == 0x1800u || (m >= 0x1D6Cu && m <= 0x1D74u) || m >= 0x2000u) return 0;
    return 1;
}

static void command(void)
{
    static const u32 often[] = { 0x1808, 0x1814, 0x1824, 0x1818, 0x1818, 0x1A00, 0x1A20, 0x1A08, 0x1680, 0x1740, 0x0B40, 0x0B80, 0x1EFC, 0x1F00, 0x1E9C,
                                 0x1714, 0x1EF8, 0x08E4, 0x1D94, 0x0200, 0x0A00, 0x1C00, 0x17FC, 0x1800, 0x1D60, 0x1D70, 0x0180, 0x1FF0, 0x181C, 0x1FC0 };
    const u32 k = rnd() % 40;
    if (k == 0) { word(0); return; }
    if (k == 1) { static const u32 odd[] = { 0x20001000, 0x1001, 0x1002, 0x00020000, 0xFEAD0001, 0xE0000000 }; word(odd[rnd() % 6]); return; }
    const u32 method = k < 26 ? often[rnd() % (sizeof often / sizeof often[0])] + (rnd() % 4 == 0 ? (rnd() % 24) * 4 : 0) : (rnd() % 0x800) * 4;
    const u32 ni = method == 0x1818 ? rnd() % 8 != 0 : rnd() % 12 == 0, sub = rnd() % 30 == 0 ? rnd() % 8 : rnd() % 20 == 0;
    const u32 count = rnd() % 60 == 0 ? 0 : k % 3 == 0 ? 1 + rnd() % 34 : 1 + rnd() % 4;
    word((ni << 30) | (count << 18) | (sub << 13) | (method & 0x1FFCu));
    for (u32 i = 0; i < count; i++) {
        u32 v = rnd() % 3 ? rnd() % 64 : rnd();
        const u32 m = (ni ? method : method + i * 4) & 0x1FFCu;
        if (m == 0x1808) v = rnd() % 2 ? 0 : 1 + rnd() % 10;
        if (m == 0x1814 || m == 0x1824) v = ((rnd() % 200) << 24) | (rnd() % 4 * 256);
        if (m == 0x1E9C || m == 0x1EFC) v = rnd() % 540;
        word(v);
    }
}

int main(void)
{
    static rsx_backend be; be.draw_arrays = on_arrays; be.draw_indexed = on_indexed; be.clear = on_clear;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);          /* rsx_commands.c reports the first unknown methods */
    rsx_state_init(&a); rsx_state_init(&b); rsx_set_backend(&be);
    int fails = 0; long lists = 0, taken = 0, left = 0, wrong = 0, missed = 0;
    for (int it = 0; it < 30000 && !fails; it++, lists++) {
        n_words = 0;
        for (u32 c = 1 + rnd() % 40; c && n_words < MAX - 80; c--) command();
        if (rnd() % 4 == 0 && n_words > 2) n_words -= 1 + rnd() % 2;     /* `put` in the middle of a run */
        const u32 body = n_words;
        uint64_t log[2]; long ev[2];
        for (int side = 0; side < 2; side++) {
            cur = side ? &b : &a; n_words = body;
            /* rsx_commands.c keeps these three outside rsx_state: both sides start from the same */
            rsx_process_method(cur, 0x1D6C, 0x40); rsx_process_method(cur, 0x01A4, 0); rsx_process_method(cur, 0x0180, 0);
            s_log = 14695981039346656037ull; s_events = 0;
            for (u32 i = 0; i < n_words;) {
                u32 heads = 0, last = 0, n = side ? 0 : rsx_fifo_fast(&a, src + i * 4, n_words - i, 512, &heads, &last);
                if (n) {
                    u32 h = 0, j = i, l = 0; while (j < i + n) { wrong += !ordinary(j); l = j - i; j += 1 + ((at(j) >> 18) & 0x7FFu); h++; }
                    if (j != i + n || h != heads || l != last) wrong++;
                    taken += heads; i += n;
                } else { if (!side) { left++; missed += ordinary(i); } i += plain(cur, i); }
            }
            rsx_process_method(cur, NV4097_SET_BEGIN_END, 0);            /* nothing half done is left for the other side */
            log[side] = s_log; ev[side] = s_events;
        }
        if (log[0] != log[1] || ev[0] != ev[1]) { printf("[FAIL] list %d: draws or writes differ (%ld and %ld)\n", it, ev[0], ev[1]); fails++; }
        if (memcmp(&a, &b, sizeof a)) { size_t o = 0; while (((u8*)&a)[o] == ((u8*)&b)[o]) o++; printf("[FAIL] list %d: state differs at byte %zu\n", it, o); fails++; }
    }
    printf("[%s] %ld lists, %ld commands taken, %ld left to the walker, %ld draws and clears\n", wrong || missed ? "FAIL" : "PASS", lists, taken, left, s_draws);
    if (wrong) printf("[FAIL] %ld taken that belong to the walker\n", wrong);
    if (missed) printf("[FAIL] %ld ordinary commands left behind\n", missed);
    if (!taken || !s_draws) { puts("[FAIL] nothing tested"); fails++; }
    fails += wrong != 0 || missed != 0;
    puts(fails ? "test_rsx_fifo_fast: FAIL" : "test_rsx_fifo_fast: PASS");
    return fails ? 1 : 0;
}
