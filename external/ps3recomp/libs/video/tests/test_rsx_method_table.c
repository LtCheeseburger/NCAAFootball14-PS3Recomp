/*
 * ps3recomp - METHOD_TABLE and TEX_SAME_WORD against the handlers
 *
 * The method table stores the word of an ordinary state method in its field without asking the handlers; with the table on,
 * the words of a draw go straight to their handlers. TEX_SAME_WORD leaves a texture unit alone when a register is written
 * with the word it holds. Both must leave what the handlers leave:
 *
 *  - every entry of the table against its handler, on an empty state and on one full of 0xA5;
 *  - random command lists run twice, with both switches on and with both off: the same state at every draw and clear,
 *    the same registers on every texture unit the backend was handed, the same draws, clears and writes to guest memory,
 *    the same results of rsx_process_method, the same state at the end. The marks "this unit changed" are what
 *    TEX_SAME_WORD is about and are left out of the comparison; the units the backend holds are compared instead.
 *
 *   gcc -std=gnu17 -O2 -I include -I libs/video -o /tmp/test_rsx_method_table \
 *       libs/video/tests/test_rsx_method_table.c libs/video/rsx_commands.c
 */
#include "rsx_commands.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t s_log; static long s_events, s_draws, s_binds[2];
static void put(const void* p, size_t n) { const u8* b = p; for (size_t i = 0; i < n; i++) s_log = (s_log ^ b[i]) * 1099511628211ull; }
static void event(u32 kind, u32 x, u32 y, u32 z) { const u32 v[4] = { kind, x, y, z }; put(v, sizeof v); s_events++; }

uint32_t ppu_hle_inject_base;
void vm_write32(uint32_t addr, uint32_t value) { event(1, addr, value, 0); }
void ps3_ms(const char* key) { (void)key; }
uint32_t gcm_io_offset_to_ea(uint32_t io) { return 0x10000000u + io; }
unsigned long long ps3_ms_now(void) { return 0; }

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 16); }

static rsx_state st[2], *cur; static int side;       /* 0: table and same-word on, 1: both off */
static rsx_texture_state bound[2][RSX_MAX_TEXTURES];   /* what the backend was last handed for a unit */
static void no_marks(rsx_state* s) { for (int i = 0; i < RSX_MAX_TEXTURES; i++) s->textures[i].dirty = 0; s->texture_dirty = 0; }
static void drawn(u32 kind, u32 prim, u32 first, u32 count)
{
    static rsx_state copy;
    event(kind, prim, first, count); s_draws++;
    copy = *cur; no_marks(&copy); put(&copy, sizeof copy);
    put(bound[side], sizeof bound[side]);
    if (cur->inline_active) put(cur->inline_buf, (size_t)cur->inline_stride * count);
}
static void on_arrays(void* u, u32 p, u32 f, u32 c) { (void)u; drawn(2, p, f, c); }
static void on_indexed(void* u, u32 p, u32 f, u32 c) { (void)u; drawn(3, p, f, c); }
static void on_clear(void* u, u32 f, u32 c, float d, u8 s) { (void)u; (void)d; (void)s; drawn(4, f, c, 0); }
static void on_bind(void* u, u32 unit, const rsx_texture_state* t) { (void)u; bound[side][unit] = *t; bound[side][unit].dirty = 0; s_binds[side]++; }

enum { MAX = 4096 };
static u8 src[MAX * 4]; static u32 n_words;
static void word(u32 v) { src[n_words * 4] = (u8)(v >> 24); src[n_words * 4 + 1] = (u8)(v >> 16); src[n_words * 4 + 2] = (u8)(v >> 8); src[n_words * 4 + 3] = (u8)v; n_words++; }
static u32 at(u32 i) { return ((u32)src[i * 4] << 24) | ((u32)src[i * 4 + 1] << 16) | ((u32)src[i * 4 + 2] << 8) | src[i * 4 + 3]; }

static long s_results;
/* One command the way the walker hands it over; returns its words. */
static u32 plain(rsx_state* s, u32 i)
{
    const u32 w = at(i), type = w >> 29, method = w & 0x1FFCu, count = (w >> 18) & 0x7FFu, sub = (w >> 13) & 7u;
    if (!w || (w & 3u) || (type != 0 && type != 2) || w == 0x00020000u) return 1;
    if (sub > 1u) return 1 + count;
    if (type == 0 && rsx_process_vp_run(s, method, src + (i + 1) * 4, count)) return 1 + count;
    for (u32 k = 0; k < count && i + 1 + k < n_words; k++) {
        const int r = rsx_process_method(s, type == 0 ? method + k * 4 : method, at(i + 1 + k));
        event(5, (u32)r, 0, 0); s_results++;
    }
    return 1 + count;
}

/* The state methods a title sends between draws, the words of a draw, the texture units, and any method at all. */
static void command(void)
{
    static const u32 state_methods[] = { 0x0A00, 0x0A04, 0x08C0, 0x08C4, 0x0A20, 0x0A24, 0x0A28, 0x0A2C, 0x0A30, 0x0A34, 0x0A38, 0x0A3C, 0x1FC0, 0x1EFC,
        0x0324, 0x0304, 0x0308, 0x030C, 0x1D90, 0x1D8C, 0x0310, 0x0314, 0x0318, 0x0320, 0x031C, 0x0A74, 0x1D78, 0x0A6C, 0x0A70, 0x0328, 0x0330,
        0x0334, 0x0338, 0x033C, 0x0340, 0x0344, 0x032C, 0x0348, 0x034C, 0x0350, 0x0354, 0x0358, 0x035C, 0x0360, 0x0364, 0x0A68, 0x0A78, 0x0A7C,
        0x183C, 0x1830, 0x1834, 0x1FF4, 0x1FF0, 0x1FF8, 0x1FEC, 0x1D60, 0x181C, 0x1820, 0x1FD8, 0x1714, 0x1EF8, 0x0B40, 0x0B5C, 0x1C00, 0x1C3C, 0x1CFC,
        0x0380, 0x0200, 0x0208, 0x020C, 0x0210, 0x0280, 0x1D94, 0x08E4, 0x17FC, 0x0180, 0x01A4, 0x1840, 0x187C, 0x0900, 0x090C };
    static const u32 draw_methods[] = { 0x1808, 0x1808, 0x1814, 0x1824, 0x1818, 0x08E4, 0x1E94, 0x1EA0, 0x1D94 };
    const u32 k = rnd() % 40;
    if (k == 0) { word(0); return; }
    u32 method, tex = 0;
    if (k < 14) method = state_methods[rnd() % (sizeof state_methods / sizeof state_methods[0])];
    else if (k < 22) method = draw_methods[rnd() % (sizeof draw_methods / sizeof draw_methods[0])];
    else if (k < 36) { method = 0x1A00 + (rnd() % 16) * 0x20 + (rnd() % 8) * 4; tex = 1; }
    else method = (rnd() % 0x800) * 4;
    const u32 ni = method == 0x1818 ? rnd() % 8 != 0 : rnd() % 12 == 0, sub = rnd() % 30 == 0 ? rnd() % 8 : 0;
    const u32 count = rnd() % 60 == 0 ? 0 : tex ? 1 + rnd() % 8 : k % 3 == 0 ? 1 + rnd() % 12 : 1 + rnd() % 3;
    word((ni << 30) | (count << 18) | (sub << 13) | (method & 0x1FFCu));
    for (u32 i = 0; i < count; i++) {
        u32 v = rnd() % 3 ? rnd() % 4 : rnd() % 5 ? rnd() % 64 * 0x01010101u : rnd() | rnd() << 16;      /* few values: many repeats */
        const u32 m = (ni ? method : method + i * 4) & 0x1FFCu;
        if (m == 0x1808) v = rnd() % 2 ? 0 : 1 + rnd() % 10;
        if (m == 0x1814 || m == 0x1824) v = ((rnd() % 200) << 24) | (rnd() % 4 * 256);
        if (m == 0x1E9C || m == 0x1EFC) v = rnd() % 540;
        if (m >= 0x1A00 && m < 0x1C00 && rnd() % 4 == 0) v |= 0x80000000u;
        word(v);
    }
}

int main(void)
{
    static rsx_backend be; be.draw_arrays = on_arrays; be.draw_indexed = on_indexed; be.clear = on_clear; be.bind_texture = on_bind;
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);          /* rsx_commands.c reports the first unknown methods */
    int fails = 0;
    const u32 bad = rsx_commands_switches(1, 1);
    if (bad) { printf("[FAIL] %u entries of the method table differ from their handlers (or the table is empty)\n", bad); fails++; }
    rsx_state_init(&st[0]); rsx_state_init(&st[1]); rsx_set_backend(&be);
    long lists = 0, taken = 0;
    for (int it = 0; it < 30000 && !fails; it++, lists++) {
        n_words = 0;
        for (u32 c = 1 + rnd() % 60; c && n_words < MAX - 80; c--) command();
        uint64_t log[2]; long ev[2];
        for (side = 0; side < 2; side++) {
            cur = &st[side];
            rsx_commands_switches(side ? 0 : 2, side ? 0 : 1);          /* 2: on, without the comparison of every entry again */
            rsx_process_method(cur, 0x1D6C, 0x40); rsx_process_method(cur, 0x01A4, 0); rsx_process_method(cur, 0x0180, 0);     /* kept outside rsx_state */
            s_log = 14695981039346656037ull; s_events = 0;
            for (u32 i = 0; i < n_words;) {
                u32 heads = 0, last = 0;
                const u32 n = (it & 1) ? rsx_fifo_fast(cur, src + i * 4, n_words - i, 512, &heads, &last) : 0;      /* both ways in */
                if (n) { taken += heads; i += n; } else i += plain(cur, i);
            }
            rsx_process_method(cur, NV4097_SET_BEGIN_END, 0);            /* nothing half done is left for the other side */
            log[side] = s_log; ev[side] = s_events;
        }
        if (log[0] != log[1] || ev[0] != ev[1]) { printf("[FAIL] list %d: draws, units, writes or results differ (%ld and %ld events)\n", it, ev[0], ev[1]); fails++; }
        static rsx_state x, y; x = st[0]; y = st[1]; no_marks(&x); no_marks(&y);
        if (memcmp(&x, &y, sizeof x)) { size_t o = 0; while (((u8*)&x)[o] == ((u8*)&y)[o]) o++; printf("[FAIL] list %d: state differs at byte %zu\n", it, o); fails++; }
        /* A unit that is marked has been handed over at the next draw; at the end of a list the marks may differ, and
         * then the side with fewer marks must already hold what the other is about to hand over. */
        for (int u = 0; u < RSX_MAX_TEXTURES && !fails; u++) {
            rsx_texture_state a = st[0].textures[u], b = bound[0][u]; a.dirty = 0;
            if (!st[0].textures[u].dirty && st[1].textures[u].dirty && memcmp(&a, &b, sizeof a)) { printf("[FAIL] list %d: unit %d was not handed over\n", it, u); fails++; }
        }
    }
    printf("[%s] %ld lists, %ld commands through the fast walk, %ld results, %ld draws and clears; units handed over: %ld with the switches, %ld without\n",
           fails ? "FAIL" : "PASS", lists, taken, s_results, s_draws, s_binds[0], s_binds[1]);
    if (!taken || !s_draws || !s_results || s_binds[0] >= s_binds[1] || !s_binds[0]) { puts("[FAIL] nothing tested"); fails++; }
    puts(fails ? "test_rsx_method_table: FAIL" : "test_rsx_method_table: PASS");
    return fails ? 1 : 0;
}
