#pragma once
#ifdef __cplusplus
extern "C" {
#endif
double sqrt(double);   float sqrtf(float);
double fabs(double);
double floor(double);  float floorf(float);
double ceil(double);   float ceilf(float);
double trunc(double);  float truncf(float);
double nearbyint(double); float nearbyintf(float);
double rint(double);   float rintf(float);
double fma(double, double, double); float fmaf(float, float, float);
double log2(double);   float log2f(float);
double exp2(double);   float exp2f(float);
double pow(double, double); float powf(float, float);
double ldexp(double, int);
#ifdef __cplusplus
}
#endif
#ifndef __FMA__
#include "fma_exact.h"
#define fma(a, c, b) ncaa_fma(a, c, b)
#endif
#define fabsf(x) __builtin_fabsf(x)
#define ldexpf(x, n) ((float)ldexp((double)(x), (n)))
#define NAN       __builtin_nanf("")
#define INFINITY  __builtin_inff()
#define HUGE_VAL  __builtin_inf()
#define isnan(x)  __builtin_isnan(x)
#define isinf(x)  __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define signbit(x) __builtin_signbit(x)
#define copysign(a, b) __builtin_copysign(a, b)
#define copysignf(a, b) __builtin_copysignf(a, b)
