/* fma for processors without the instruction. The library's takes far longer
 * than all the rest of a recompiled fmadds.
 *
 * The game computes almost everything in single precision. Where a and c have 26
 * significant bits or fewer, their product is exact in double precision, and
 * a * c + b is rounded once, as in fma. Everything else goes to the library:
 * longer factors, and products so small or large that they may not be exact.
 * Checked against the instruction by tools/test_fma_exact.c. */
#pragma once
static inline double ncaa_fma(double a, double c, double b)
{
    unsigned long long ua, uc;
    __builtin_memcpy(&ua, &a, 8); __builtin_memcpy(&uc, &c, 8);
    const double p = a * c, m = __builtin_fabs(p);
    if (((ua | uc) & 0x7FFFFFFull) == 0 && ((m >= 0x1p-900 && m <= 0x1p900) || a == 0 || c == 0)) return p + b;
    return fma(a, c, b);
}
