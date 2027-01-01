/* The four-lane forms of vaddfp, vsubfp, vmaddfp and vnmsubfp (runtime/ppu/ppu_vmx.h) against the lane-by-lane
 * ones, bit for bit, NaNs included, with and without VSCR[NJ]. The inputs mix zeros, denormals, the smallest and
 * largest normals, infinities, NaNs, ordinary values and products that nearly cancel the addend.
 * Build once with -msse4.1 and once with -mavx2 -mfma: the two take different paths.
 *
 *   gcc -O2 -msse4.1 -ffp-contract=off test_vmx_vector.c -o test_vmx_vector
 *   test_vmx_vector [count]     default 5 million vectors of each
 */
#include <stdio.h>
#include <stdlib.h>
#include "../runtime/ppu/ppu_vmx.h"

static uint64_t st = 88172645463325252ull;
static uint32_t rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return (uint32_t)(st >> 16); }
static uint32_t mid(uint32_t r) { return (r & 0x80FFFFFFu) | (0x60u + rnd() % 0x40u) << 23; }
static uint32_t val(void)
{
    const uint32_t r = rnd(), s = r & 0x80000000u;
    switch (rnd() % 24) {
    case 0: case 1: return s;                                  /* zero */
    case 2: return r & 0x807FFFFFu;                            /* denormal */
    case 3: return (r & 0x80FFFFFFu) | 0x00800000u;            /* small */
    case 4: return (r & 0x807FFFFFu) | 0x7F000000u;            /* large */
    case 5: return s | 0x7F800000u;                            /* infinity */
    case 6: return r | 0x7F800000u;                            /* NaN */
    case 7: case 8: return r;
    default: return mid(r);
    }
}

int main(int argc, char** argv)
{
    static const char* const names[4] = { "vaddfp", "vsubfp", "vmaddfp", "vnmsubfp" };
    const long count = argc > 1 ? atol(argv[1]) : 5000000L;
    unsigned long long bad[4] = { 0 };
    for (long i = 0; i < count; i++) {
        uint8_t a[16], b[16], c[16], x[4][16], y[4][16];
        for (int l = 0; l < 4; l++) {
            /* half of the vectors hold ordinary values only, so that the fast path decides them */
            uint32_t p = i & 2 ? val() : mid(rnd()), q = i & 2 ? val() : mid(rnd()), r = i & 2 ? val() : mid(rnd());
            if (i & 4) r = vmx_u(-vmx_f(p) * vmx_f(q)) ^ (rnd() & 15u);
            if ((i & 24) == 24) p &= 0xFFFFF000u, q &= 0xFFFFF000u;      /* exact products: ties */
            vmx_sw(a, l, p); vmx_sw(c, l, q); vmx_sw(b, l, r);
        }
        const uint32_t nj = i & 1 ? VMX_NJ : 0;
        vmx_vaddfp(x[0], a, b, nj);      vmx_vaddfp_lanes(y[0], a, b, nj);
        vmx_vsubfp(x[1], a, b, nj);      vmx_vsubfp_lanes(y[1], a, b, nj);
        vmx_vmaddfp(x[2], a, b, c, nj);  vmx_vmaddfp_lanes(y[2], a, b, c, nj);
        vmx_vnmsubfp(x[3], a, b, c, nj); vmx_vnmsubfp_lanes(y[3], a, b, c, nj);
        for (int k = 0; k < 4; k++)
            if (memcmp(x[k], y[k], 16) && bad[k]++ < 3)
                for (int l = 0; l < 4; l++)
                    if (vmx_w(x[k], l) != vmx_w(y[k], l))
                        printf("%s nj %d: a %08x b %08x c %08x: %08x, lane by lane %08x\n", names[k], nj != 0,
                               vmx_w(a, l), vmx_w(b, l), vmx_w(c, l), vmx_w(x[k], l), vmx_w(y[k], l));
    }
    /* in place, as the lifter emits it */
    uint8_t v[16]; for (int l = 0; l < 4; l++) vmx_sw(v, l, vmx_u(1.5f + l));
    vmx_vmaddfp(v, v, v, v, 0);
    for (int l = 0; l < 4; l++) bad[2] += vmx_f(vmx_w(v, l)) != (1.5f + l) * (1.5f + l) + (1.5f + l);
    unsigned long long all = 0;
    for (int k = 0; k < 4; k++) { printf("%-9s %ld vectors, %llu differ\n", names[k], count, bad[k]); all += bad[k]; }
    puts(all ? "FAILED" : "PASS");
    return all != 0;
}
