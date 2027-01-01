/*
 * Standalone unit test for the RSX vertex-program decompiler.
 *
 *   cc -std=c11 -Wall -Wextra -I../../../include \
 *       test_vp_decompiler.c ../rsx_vp_decompiler.c -o test_vp
 *
 * The instruction words are real ones, from NCAA Football 14's four-bone
 * skinning program: ARL A0 from the vertex's bone indices, ARL A1.x from a
 * constant, a palette fetch through A0.x and a constant fetch through A1.x.
 */
#include "../rsx_vp_decompiler.h"
#include <stdio.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;

static void check(const char* test, const char* hlsl, const char* needle, int want)
{
    const int got = strstr(hlsl, needle) != NULL;
    printf("[%s] %s -- %s \"%s\"\n", got == want ? "PASS" : "FAIL", test,
           got ? "found" : "no", needle);
    if (got == want) g_pass++; else { g_fail++; printf("%s\n", hlsl); }
}

int main(void)
{
    static const u32 prog[][4] = {
        { 0x00001c6c, 0x0340000d, 0x8486c083, 0x6041fffc },  /* ARL a0.xyzw, r2 */
        { 0x00009c6c, 0x03400000, 0x0486c083, 0x60411ffc },  /* ARL a1.x, r2.x */
        { 0x411f9c6c, 0x005cb000, 0x0186c083, 0x60403fb2 },  /* MOV o12.w, c[459+a1.x].x */
        { 0x00021c6c, 0x0100117f, 0x8106c0c3, 0x6221ffff },  /* MAD r4, v1.w, c[1+a0.x], r4; end */
    };
    static char out[64 * 1024];
    const int n = rsx_vp_decompile((const u8*)prog, sizeof prog, out, sizeof out);
    printf("%d instructions\n", n);
    if (n != 4) g_fail++;
    check("ARL A0", out, "a0.xyzw = _a.xyzw", 1);
    check("ARL A1", out, "a1.x = _a.x", 1);
    check("ARL A1 leaves the bone index alone", out, "a0.x = _a.x;", 0);
    check("palette fetch", out, "vp_c[(1u + a0.x) & 511u]", 1);
    check("constant fetch", out, "vp_c[(459u + a1.x) & 511u]", 1);
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail != 0;
}
