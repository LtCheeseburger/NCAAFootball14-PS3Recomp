/*
 * ps3recomp - better grass for a title's own field (RSX_GRASS)
 *
 * No D3D12 here (rsx_d3d12_backend.c uses it). Two of NCAA Football 14's fragment programs are known by what they read:
 *
 *   the turf    the flat field: grass tile and its height, wear, paint, the players' and the stadium's shadows
 *   the blades  the strips of 3D grass, which the title draws while the camera is lower than about 5 yards
 *
 * Their inputs stay as they are and the colour they give is replaced. A program that is not recognised is not touched, so
 * another title keeps its picture. The shaders are given, in parts of b1 that are otherwise zero:
 *
 *   _rsx_b1_head[0].w         the camera's height: c[208].y (rsx_light.h)
 *   _rsx_b1_head[1..3].w      the direction to the sun: c[204].xyz, straight up when there is none
 */
#ifndef RSX_GRASS_H
#define RSX_GRASS_H

#include <stddef.h>
#include <string.h>
#include "rsx_enhance.h"

static const char rsx_grass_blade_hlsl[] =
"/* RSX_GRASS=on: blades drawn on the title's grass strips. tc0.x runs along a strip, 0.148 yard a unit; tc0.y is 0 at the\n"
" * tip and 1 at the root; tc1.xz is the point on the field; tc2 is the root on the screen; t0 is the lit field. */\n"
"static const float G_TALL = 0.95;\n"
"float3 g_hash(float2 p) { float3 q = frac(p.xyx * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yxz + 33.33); return frac((q.xxy + q.yzz) * q.zyx); }\n"
"float g_noise(float2 p) { float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f);\n"
"    return lerp(lerp(g_hash(i).x, g_hash(i + float2(1,0)).x, f.x), lerp(g_hash(i + float2(0,1)).x, g_hash(i + 1).x, f.x), f.y); }\n"
"/* One layer, n blades a yard: across the blade, up the blade, its own number, how much of the pixel it covers. */\n"
"float4 g_layer(float x, float h, float row, float n, float wide, float tall, float bend, float px, float ph, float seed) {\n"
"    float g = x * n - bend, c0 = floor(g), soft = max(px * n, 1e-4); float4 best = 0;\n"
"    [unroll] for (int k = -1; k <= 1; k++) {\n"
"        float c = c0 + k; float3 r = g_hash(float2(c, row * 7.3 + seed * 17.0));\n"
"        float H = tall * lerp(0.40, 1.0, r.x), t = saturate(h / H);\n"
"        float d = g - (c + 0.5 + (r.y - 0.5) * 0.9 + (r.z - 0.5) * 1.1 * t * t), w = wide * lerp(0.75, 1.2, r.y) * (1 - 0.92 * t * sqrt(t));\n"
"        float cov = saturate((w - abs(d)) / soft + 0.5) * saturate((H - h) / ph + 0.5) * min(1, w * 2 / soft);\n"
"        if (cov > best.w) best = float4(saturate(d / max(w, 1e-3) * 0.5 + 0.5), t, frac(r.x * 7.13 + r.z), cov);\n"
"    }\n"
"    return best;\n"
"}\n"
"float4 g_set(float x, float h, float row, float tall, float lean, float px, float ph, float s, float3 turf, float grass, float high) {\n"
"    static const float N[3] = { 95, 135, 195 }, W[3] = { 0.26, 0.28, 0.31 }, T[3] = { 1.0, 0.82, 0.60 };\n"
"    float3 sum = 0; float cover = 0, u = saturate(h / G_TALL);\n"
"    float deep = lerp(lerp(0.70, lerp(0.30, 0.62, high), grass), lerp(1.12, lerp(1.45, 1.30, high), grass), u);\n"
"    [unroll] for (int k = 0; k < 3; k++) {\n"
"        float4 b = g_layer(x + k * 0.37, h, row, N[k] * s, W[k], tall * T[k], lean * u * u, px, ph, k + 1);\n"
"        float side = lerp(0.82, 1.16, smoothstep(0.30, 0.70, b.x));\n"
"        float3 tint = lerp(float3(0.66, 0.76, 0.66), float3(1.18, 1.16, 1.08), b.z * b.z * b.z);\n"
"        tint = lerp(tint, float3(1.62, 1.50, 1.30), step(0.90, b.z) * 0.7);\n"
"        float a = b.w * (1 - cover); sum += turf * deep * side * (1 - k * 0.12) * lerp(1, tint, grass) * a; cover += a;\n"
"    }\n"
"    return float4(sum, cover);\n"
"}\n"
"float4 grass_blade(PSInput i) {\n"
"    float x = i.tc0.x * 0.148, h = 1 - saturate(i.tc0.y), eye = _rsx_b1_head[0].w;      /* the camera's height above the field */\n"
"    float2 P = i.tc1.xz, way = abs(ddx(P)) + abs(ddy(P));\n"
"    float px = max(length(float2(ddx(x), ddy(x))), 1e-5), ph = max(length(float2(ddx(h), ddy(h))), 1e-4);\n"
"    float show = 1 - smoothstep(4.0, 5.0, eye), edge = saturate((30 - abs(P.x)) * 4) * saturate((62.5 - abs(P.y)) * 4);\n"
"    if (show * edge <= 0) discard;\n"
"    float at = way.x < way.y ? P.x : P.y, row = floor(at * 40.0 + 0.5), high = smoothstep(1.5, 4.0, eye), u = saturate(h / G_TALL);\n"
"    float3 turf = rsx_tex[0].SampleLevel(rsx_samp[0], i.tc2.xy / i.tc2.w * float2(0.5, -0.5) + 0.5, 0).rgb;\n"
"    float grass = saturate((turf.g - max(turf.r, turf.b)) / max(turf.g, 1e-4) * 9);\n"
"    float tall = G_TALL * lerp(0.62, 1.0, g_noise(float2(x * 5, at * 5))), lean = (g_noise(float2(x * 2.3, row * 0.11)) * 1.7 - 0.45) * 3.0;\n"
"    /* Thinner than a pixel they would only shimmer: with distance there are half as many, twice as wide, again and again. */\n"
"    float lod = log2(max(px * 250, 1)), l0 = floor(lod), m = smoothstep(0.4, 0.6, lod - l0); float4 S = 0;\n"
"    [branch] if (m < 1) S += (1 - m) * g_set(x, h, row, tall, lean, px, ph, exp2(-l0), turf, grass, high);\n"
"    [branch] if (m > 0) S += m * g_set(x, h, row, tall, lean, px, ph, exp2(-l0 - 1), turf, grass, high);\n"
"    float cover = lerp(smoothstep(0.30, 0.70, S.a), S.a, high) * lerp(1, smoothstep(0.0, 0.35, u), high);      /* from above, the feet melt into the field: no rows */\n"
"    return float4(S.rgb / max(S.a, 1e-4), saturate(cover) * edge * show);\n"
"}\n";

static const char rsx_grass_turf_hlsl[] =
"/* RSX_GRASS: turf with depth between the blades, light through them, sheen and slow changes of colour. 1 unit is 1 yard:\n"
" * tc3 is from the point to the camera, tc1 the point on the field, tc0.zw the grass tile. */\n"
"static float2 T_shift = 0; static float T_h = 0.6, T_near = 0; static float3 T_V = float3(0,1,0), T_N = float3(0,1,0);\n"
"#define T_SUN  float3(_rsx_b1_head[1].w, _rsx_b1_head[2].w, _rsx_b1_head[3].w)\n"
"#define T_TALL 0.055          /* blade height, yards */\n"
"float t_hash(float2 p) { float3 q = frac(p.xyx * 0.1031); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }\n"
"float t_noise(float2 p) { float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f);\n"
"    return lerp(lerp(t_hash(i), t_hash(i + float2(1,0)), f.x), lerp(t_hash(i + float2(0,1)), t_hash(i + 1), f.x), f.y); }\n"
"void grass_turf_in(inout PSInput i) {\n"
"    T_V = normalize(i.tc3.xyz);\n"
"    float2 k = float2(40, 80), uv = i.tc0.zw * k, dx = ddx(uv), dy = ddy(uv);\n"
"    float foot = sqrt(max(1e-12, length(dx) * length(dy))) * 1024;      /* grass texels under a pixel */\n"
"    T_near = saturate(1.5 - foot * 0.22);\n"
"    if (T_near > 0) {\n"
"        float2 reach = -T_V.xz / max(T_V.y, 0.16) * T_TALL * 0.5;       /* the tile is 2 yards */\n"
"        const int n = 32; float2 at = uv, was = uv; float ray = 1, hw = 1, h = 1, rw = 1;\n"
"        [loop] for (int s = 0; s < n; s++) {\n"
"            h = saturate(rsx_tex[0].SampleGrad(rsx_samp[0], at, dx, dy).a * 1.7 - 0.45);\n"
"            if (h >= ray) break;\n"
"            was = at; hw = h; rw = ray; ray -= 1.0 / n; at = uv + reach * (1 - ray);\n"
"        }\n"
"        float a = h - ray, b = rw - hw, t = saturate(b / max(a + b, 1e-4));\n"
"        at = lerp(was, at, t); T_h = lerp(rw, ray, t);\n"
"        T_shift = (at - uv) * T_near; i.tc0.zw += T_shift / k;\n"
"    }\n"
"    float3 nm = rsx_tex[0].SampleGrad(rsx_samp[0], i.tc0.zw * k, dx, dy).xyz * 2 - 1;\n"
"    T_N = normalize(float3(nm.x, 0.55, nm.y));\n"
"}\n"
"float4 grass_turf(PSInput i, float4 o, float3 light) {\n"
"    float2 P = (i.tc1.xy - 0.5) * float2(100, 200); float3 S = T_SUN, V = T_V;\n"
"    float3 alb = o.rgb / max(light, 1e-4);\n"
"    float grass = saturate((alb.g - max(alb.r, alb.b)) / max(alb.g, 1e-4) * 9);\n"
"    float2 su = (i.tc2.xy / i.tc2.w) * 0.5 + 0.5; float sun = rsx_tex[5].Sample(rsx_samp[5], i.tc1.xy).a * rsx_tex[4].Sample(rsx_samp[4], su).x;\n"
"    float3 c = o.rgb;\n"
"    /* slow changes of colour, 1 to 25 yards */\n"
"    float m = t_noise(P * 0.045) * 0.5 + t_noise(P * 0.19 + 7) * 0.3 + t_noise(P * 0.9 + 31) * 0.2 - 0.5;\n"
"    c *= lerp(1, 1 + m * float3(0.55, 0.34, 0.16), grass);\n"
"    /* mowing bands: blades lean one way for 5 yards, then the other */\n"
"    float band = P.y / 5.0, e = abs(frac(band) - 0.5), way = (frac(band * 0.5) < 0.5 ? 1 : -1) * smoothstep(0.5, 0.46, e) ;\n"
"    float2 flat = V.xz / max(length(V.xz), 1e-3);\n"
"    c *= 1 + grass * way * 0.17 * (0.45 + 0.55 * abs(flat.x)) ;\n"
"    if (T_near > 0) {\n"
"        float open = lerp(0.16, 1.55, T_h * T_h * 0.5 + T_h * 0.5);                             /* less light between the blades */\n"
"        float d = saturate(dot(T_N, S) * 0.6 + 0.4) / (S.y * 0.6 + 0.4);\n"
"        float2 blade = i.tc0.zw * float2(40, 80) * 60; float one = t_noise(blade), two = t_noise(blade * 0.37 + 11);\n"
"        c *= lerp(1, 1.21 * open * lerp(1, d, 0.85 * sun), T_near);\n"
"        c *= lerp(1, lerp(float3(0.72, 0.86, 0.80), float3(1.27, 1.14, 0.98), one * 0.6 + two * 0.4), T_near * grass);\n"
"    }\n"
"    float3 H = normalize(S + V);\n"
"    float back = pow(saturate(dot(-V, S) * 0.5 + 0.5), 3), rim = pow(1 - saturate(V.y), 4);\n"
"    c += o.rgb * grass * sun * back * float3(0.85, 0.95, 0.20) * lerp(0.6, T_h * 1.3, T_near) * 0.55;   /* through the blades */\n"
"    float sp = pow(saturate(dot(lerp(float3(0,1,0), T_N, 0.6 * T_near), H)), 24) * (0.04 + 0.5 * rim);\n"
"    c += light * sun * sp * 0.30;\n"
"    return float4(c, o.a);\n"
"}\n";

/* Which of the two is it: RSX_GRASS_TURF, RSX_GRASS_ON for the blades, or 0. */
static int rsx_grass_kind(const char* hlsl)
{
    if (strstr(hlsl, "rsx_tex[5].Sample(rsx_samp[5], ((input.tc1).xyzw).xy)") && strstr(hlsl, "rsx_tex[4].Sample") &&
        !strstr(hlsl, "rsx_tex[6].Sample") && strstr(hlsl, "rsx_tex[1].Sample(rsx_samp[1], ((input.tc0).xyzw).xy)") &&
        strstr(hlsl, "rsx_tex[2].Sample(rsx_samp[2], ((input.tc0).zwzz).xy)")) return RSX_GRASS_TURF;
    if (strstr(hlsl, "rsx_tex[2].Sample") && !strstr(hlsl, "rsx_tex[3].Sample") && strstr(hlsl, "exp2(") &&
        (strstr(hlsl, "abs((r[2]).xzxz)") || strstr(hlsl, "abs((r[1]).xzzw)"))) return RSX_GRASS_ON;
    return 0;
}

/* Puts `with` in place of the only `what`. */
static int rsx_grass_put(char* hlsl, size_t cap, const char* what, const char* with)
{
    char* const at = strstr(hlsl, what);
    const size_t n = strlen(what), m = strlen(with), len = strlen(hlsl);
    if (!at || strstr(at + n, what) || len - n + m + 1 > cap) return 0;
    memmove(at + m, at + n, len - (size_t)(at + n - hlsl) + 1);
    memcpy(at, with, m);
    return 1;
}

/* want: RSX_GRASS_TURF or RSX_GRASS_ON. Returns what was replaced, 0 for a program that is neither, and -1, with the
 * program as it was, for one that is but has another shape than expected. */
static int rsx_grass_apply(char* hlsl, size_t cap, int want)
{
    const int kind = rsx_grass_kind(hlsl), turf = kind == RSX_GRASS_TURF;
    const char* const add = turf ? rsx_grass_turf_hlsl : rsx_grass_blade_hlsl;
    const char* const from[2] = { "float4 _o = h[0];", "float4 _o0 = h[0];" };
    const char* const to[2] = { turf ? "float4 _o = grass_turf(input, h[0], h[1].xyz);" : "float4 _o = grass_blade(input);",
                                turf ? "float4 _o0 = grass_turf(input, h[0], h[1].xyz);" : "float4 _o0 = grass_blade(input);" };
    static const char start[] = "float4 cc1 = (float4)0;", begin[] = "float4 cc1 = (float4)0; grass_turf_in(input);";
    if (!kind || kind > want) return 0;
    const char* const entry = strstr(hlsl, "main(PSInput input)");
    const int out = strstr(hlsl, from[1]) != NULL;
    const size_t len = strlen(hlsl), n = strlen(add);
    if (!entry || !strstr(hlsl, "_rsx_b1_head[5]") || !strstr(hlsl, from[out]) || (turf && !strstr(hlsl, start)) ||
        len + n + 200 > cap) return -1;
    size_t at = (size_t)(entry - hlsl);
    while (at && hlsl[at - 1] != '\n') at--;
    if (!rsx_grass_put(hlsl, cap, from[out], to[out])) return -1;
    if (turf && !rsx_grass_put(hlsl, cap, start, begin)) { rsx_grass_put(hlsl, cap, to[out], from[out]); return -1; }
    memmove(hlsl + at + n, hlsl + at, strlen(hlsl) - at + 1);
    memcpy(hlsl + at, add, n);
    return kind;
}

#endif
