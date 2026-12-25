/* game/dll/include/fma_exact.h against the processor's fma instruction, bit for bit.
 *   clang -O2 -ffp-contract=off -o test_fma_exact.exe tools/test_fma_exact.c && test_fma_exact.exe */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../game/dll/include/fma_exact.h"

static uint64_t st = 88172645463325252ull;
static uint64_t rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return st; }
static double d(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }
static uint64_t bits(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static double single(void)
{
    const uint32_t r = (uint32_t)(rnd() >> 16);
    float f; uint32_t u;
    switch (rnd() >> 60) {
    case 0: u = r & 0x80000000u; break;
    case 1: u = r & 0x807FFFFFu; break;
    case 2: u = r; break;
    default: u = (r & 0x80FFFFFFu) | (0x60u + (uint32_t)(rnd() >> 58)) << 23;
    }
    memcpy(&f, &u, 4);
    return f;
}
__attribute__((target("fma"))) static double hard(double a, double c, double b) { return __builtin_fma(a, c, b); }

int main(void)
{
    unsigned long long bad = 0; const long n = 60000000;
    for (long i = 0; i < n; i++) {
        double a = single(), c = single(), b = single();
        if ((i & 7) == 1) b = d(rnd());
        if ((i & 7) == 2) b = -(a * c) * (1 + (double)((int)(rnd() >> 61) - 4) * 0x1p-52);
        if ((i & 7) == 3) { a = d(rnd() & ~0x7FFFFFFull); c = d(rnd() & ~0x7FFFFFFull); b = d(rnd()); }
        if ((i & 63) == 4) { a = d(rnd()); c = d(rnd()); b = d(rnd()); }
        const double x = ncaa_fma(a, c, b), y = hard(a, c, b);
        if (bits(x) != bits(y) && !(x != x && y != y) && bad++ < 5)
            printf("%016llx * %016llx + %016llx: %016llx, instruction %016llx\n", (unsigned long long)bits(a), (unsigned long long)bits(c),
                   (unsigned long long)bits(b), (unsigned long long)bits(x), (unsigned long long)bits(y));
    }
    printf("%ld cases, %llu differ\n", n, bad);
    puts(bad ? "FAILED" : "PASS");
    return bad != 0;
}
