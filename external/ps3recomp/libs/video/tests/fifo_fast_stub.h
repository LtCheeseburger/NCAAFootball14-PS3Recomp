/* For the tests that include cellGcmSys.c and bring their own rsx_process_method: rsx_fifo_fast (rsx_commands.c) with
 * the same rule for what is ordinary, handing every word to the test's rsx_process_method or rsx_process_vp_run.
 * FIFO_FAST=0 runs such a test without it. What the real one does to rsx_state: test_rsx_fifo_fast.c. */
int rsx_inline_array_run(rsx_state* state, const u8* src, u32 count) { (void)state; (void)src; (void)count; return 0; }
u32 rsx_fifo_fast(rsx_state* state, const u8* src, u32 words, u32 ahead, u32* headers, u32* last)
{
    u32 at = 0, n = 0, prev = 0; (void)ahead;
#define FF_WORD(k) (((u32)src[(k) * 4u] << 24) | ((u32)src[(k) * 4u + 1u] << 16) | ((u32)src[(k) * 4u + 2u] << 8) | src[(k) * 4u + 3u])
    while (at < words) {
        const u32 w = FF_WORD(at), method = w & 0x1FFCu, count = (w >> 18) & 0x7FFu, ni = w & 0x40000000u;
        const u32 end = ni ? method + 4u : method + count * 4u;
        if ((w & 0xA000C003u) || method < 0x200u || !count || count >= words - at || end > 0x2000u) break;
        if ((method <= 0x1800u && end > 0x1800u) || (method <= 0x1D74u && end > 0x1D6Cu)) break;
        if (ni || !rsx_process_vp_run(state, method, src + (at + 1u) * 4u, count))
            for (u32 i = 0; i < count; i++) rsx_process_method(state, ni ? method : method + i * 4u, FF_WORD(at + 1u + i));
        prev = at; at += 1u + count; n++;
    }
#undef FF_WORD
    *headers = n; *last = prev;
    return at;
}
